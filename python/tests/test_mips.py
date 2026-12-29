# Mipmap control: BasisOption.MIP_* (filter, smallest dimension, renormalize, fast) and user-supplied levels for arrays, cubemaps and video
# (bu_comp_params_set_image_level_rgba32() / _float_rgba()).
import ctypes

import numpy as np
import pytest

from basisu_py.constants import BasisTexFormat as BTF, BasisFlags, BasisMipFilter, BasisOption

from tests.conftest import skip_predates
from tests.helpers import make_swirl, LDR_FLAGS

MIP_FLAGS = LDR_FLAGS | BasisFlags.GEN_MIPS_CLAMP


def backend_of(encoder):
    b = encoder._native if encoder._native else encoder._wasm
    has = getattr(b, "has_options", None)
    if (getattr(b, "set_image_level_rgba32", None) is None) or ((has is not None) and (not has())) or \
            ((encoder._wasm is not None) and ("bu_comp_params_set_image_level_rgba32" not in b.exports)):
        skip_predates(encoder.backend_name, f"backend predates the mipmap options ({encoder.backend_name})")
    return b


def levels_of(transcoder, data):
    h = transcoder.open(data)
    try:
        return transcoder.get_levels(h)
    finally:
        transcoder.close(h)


def test_mip_filter_names():
    assert BasisMipFilter.from_name("kaiser") == BasisMipFilter.KAISER == 10
    assert BasisMipFilter.from_name("lanczos3") == BasisMipFilter.LANCZOS3
    assert BasisMipFilter.from_name("b-spline") == BasisMipFilter.B_SPLINE
    assert BasisMipFilter.from_name(0) == BasisMipFilter.BOX
    assert BasisMipFilter.from_name(np.int64(4)) == BasisMipFilter.MITCHELL
    for bad in ("nope", "total", 16, -1, True):
        with pytest.raises(ValueError):
            BasisMipFilter.from_name(bad)


def test_mip_smallest_dim(encoder, transcoder):
    backend_of(encoder)
    img = make_swirl(64, 64)
    assert levels_of(transcoder, encoder.compress(img, format=BTF.cUASTC_LDR_4x4, quality=80, effort=2, flags=MIP_FLAGS)) == 7
    assert levels_of(transcoder, encoder.compress(img, format=BTF.cUASTC_LDR_4x4, quality=80, effort=2, flags=MIP_FLAGS, mip_smallest_dim=8)) == 4
    with pytest.raises(ValueError):
        encoder.compress(img, format=BTF.cUASTC_LDR_4x4, flags=MIP_FLAGS, mip_smallest_dim=0)


def test_mip_filter_and_flags_change_the_mips(encoder):
    backend_of(encoder)
    img = make_swirl(64, 64)
    kw = dict(format=BTF.cUASTC_LDR_4x4, quality=80, effort=2, flags=MIP_FLAGS, compute_stats=False)
    default = encoder.compress(img, **kw)
    assert encoder.compress(img, mip_filter=BasisMipFilter.BOX, **kw) != default
    assert encoder.compress(img, mip_filter="lanczos3", **kw) != default
    assert encoder.compress(img, mip_fast=False, **kw) != default
    # renormalize: a normal-map-like source (unit vectors in RGB)
    n = np.zeros((64, 64, 4), np.uint8)
    yy, xx = np.mgrid[0:64, 0:64]
    vx, vy = np.cos(xx / 5.0) * 0.6, np.sin(yy / 7.0) * 0.6
    vz = np.sqrt(np.clip(1 - vx * vx - vy * vy, 0, 1))
    n[..., 0], n[..., 1], n[..., 2], n[..., 3] = ((vx + 1) * 127.5), ((vy + 1) * 127.5), ((vz + 1) * 127.5), 255
    lin = dict(kw, flags=BasisFlags.KTX2_OUTPUT | BasisFlags.GEN_MIPS_CLAMP)
    assert encoder.compress(n, mip_renormalize=True, **lin) != encoder.compress(n, **lin)


class Params:
    def __init__(self, encoder, b):
        self.encoder, self.b, self.p, self.ptrs = encoder, b, b.new_params(), []

    def _buf(self, arr, dtype):
        data = np.ascontiguousarray(arr, dtype).tobytes()
        ptr = self.b.alloc(len(data))
        if self.encoder._native:
            ctypes.memmove(ptr, data, len(data))
        else:
            self.b.write_bytes(ptr, data)
        self.ptrs.append(ptr)
        return ptr

    def level0(self, index, rgba):
        h, w = rgba.shape[:2]
        return self.b.set_image_rgba32(self.p, index, self._buf(rgba, np.uint8), w, h, w * 4)

    def level(self, index, level, rgba):
        h, w = rgba.shape[:2]
        return self.b.set_image_level_rgba32(self.p, index, level, self._buf(rgba, np.uint8), w, h, w * 4)

    def level0f(self, index, rgbaf):
        h, w = rgbaf.shape[:2]
        return self.b.set_image_float_rgba(self.p, index, self._buf(rgbaf, np.float32), w, h, w * 16)

    def levelf(self, index, level, rgbaf):
        h, w = rgbaf.shape[:2]
        return self.b.set_image_level_float_rgba(self.p, index, level, self._buf(rgbaf, np.float32), w, h, w * 16)

    def compress(self, fmt, flags, quality=100):
        if not self.b.compress(self.p, fmt, quality, 2, flags, 0.0):
            return None
        rd = self.b.read_memory if self.encoder._native else self.b.read_bytes
        return rd(self.b.get_comp_data_ofs(self.p), self.b.get_comp_data_size(self.p))

    def close(self):
        self.b.delete_params(self.p)
        for ptr in self.ptrs:
            self.b.free(ptr)


def solid(w, h, c):
    img = np.zeros((h, w, 4), np.uint8)
    img[...] = c
    return img


def colour_of(index, level):
    return ((40 * index + 20) % 256, 30 * level + 10, 200 - 25 * level, 255)


def level_dims(w, h):
    dims = [(w, h)]
    while max(w, h) > 1:
        w, h = max(1, w >> 1), max(1, h >> 1)
        dims.append((w, h))
    return dims


@pytest.mark.parametrize("tex_type,num_images,w,h", [(BasisFlags.TEXTURE_TYPE_2D_ARRAY, 3, 32, 32), (BasisFlags.TEXTURE_TYPE_CUBEMAP_ARRAY, 6, 32, 32),
                                                     (BasisFlags.TEXTURE_TYPE_CUBEMAP_ARRAY, 12, 16, 16), (BasisFlags.TEXTURE_TYPE_VIDEO_FRAMES, 3, 20, 12),
                                                     (BasisFlags.TEXTURE_TYPE_2D, 1, 20, 12), (BasisFlags.TEXTURE_TYPE_2D_ARRAY, 2, 20, 12)],
                         ids=["array", "cubemap", "two_cubemaps", "video_20x12", "2d_20x12", "array_20x12"])
def test_user_mips(encoder, transcoder, tex_type, num_images, w, h):
    # Every image (layer/face/frame) gets its full chain of levels, each a different solid colour: the transcoded levels must keep them.
    b = backend_of(encoder)
    dims = level_dims(w, h)
    p = Params(encoder, b)
    try:
        for i in range(num_images):
            assert p.level0(i, solid(w, h, colour_of(i, 0)))
            for lv in range(1, len(dims)):
                assert p.level(i, lv, solid(dims[lv][0], dims[lv][1], colour_of(i, lv)))
        data = p.compress(BTF.cUASTC_LDR_4x4, BasisFlags.KTX2_OUTPUT | tex_type)
        assert data is not None
    finally:
        p.close()
    hd = transcoder.open(data)
    try:
        assert transcoder.get_levels(hd) == len(dims)
        faces = transcoder.get_faces(hd)
        layers = max(1, transcoder.get_layers(hd))
        assert faces * layers == num_images
        for i in range(num_images):
            layer, face = (i // faces, i % faces)
            for lv in range(len(dims)):
                px = transcoder.decode_rgba_handle(hd, lv, layer, face)
                assert px.shape[:2] == (dims[lv][1], dims[lv][0])
                assert np.abs(px.reshape(-1, 4).astype(int) - np.array(colour_of(i, lv))).max() <= 2, (i, lv)
    finally:
        transcoder.close(hd)


def test_user_mips_y_flip(encoder, transcoder):
    # BU_COMP_FLAGS_Y_FLIP flips the supplied levels like level 0: each level is top half A, bottom half B, so flipped its top row is B.
    b = backend_of(encoder)
    A, B = (250, 20, 20, 255), (20, 20, 250, 255)

    def halves(s):
        img = solid(s, s, A)
        img[s // 2:] = B
        return img
    p = Params(encoder, b)
    try:
        assert p.level0(0, halves(16))
        for lv, s in ((1, 8), (2, 4), (3, 2)):
            assert p.level(0, lv, halves(s))
        assert p.level(0, 4, solid(1, 1, A))
        data = p.compress(BTF.cUASTC_LDR_4x4, BasisFlags.KTX2_OUTPUT | BasisFlags.Y_FLIP | BasisFlags.TEXTURE_TYPE_2D_ARRAY)
        assert data is not None
    finally:
        p.close()
    hd = transcoder.open(data)
    try:
        for lv in range(4):
            px = transcoder.decode_rgba_handle(hd, lv).astype(int)
            assert np.abs(px[0, 0] - np.array(B)).max() <= 4 and np.abs(px[-1, 0] - np.array(A)).max() <= 4, lv
    finally:
        transcoder.close(hd)


def test_user_mips_hdr(encoder, transcoder):
    # Float levels (bu_comp_params_set_image_level_float_rgba) on a UASTC HDR 4x4 array.
    b = backend_of(encoder)

    def fsolid(s, c):
        img = np.zeros((s, s, 4), np.float32)
        img[...] = c
        return img
    cols = [(1.0 + i + lv, 0.5 * (lv + 1), 0.25, 1.0) for i in range(2) for lv in range(5)]
    p = Params(encoder, b)
    try:
        for i in range(2):
            assert p.level0f(i, fsolid(16, cols[i * 5]))
            for lv in range(1, 5):
                assert p.levelf(i, lv, fsolid(16 >> lv, cols[i * 5 + lv]))
        data = p.compress(BTF.cUASTC_HDR_4x4, BasisFlags.KTX2_OUTPUT | BasisFlags.TEXTURE_TYPE_2D_ARRAY)
        assert data is not None
    finally:
        p.close()
    hd = transcoder.open(data)
    try:
        assert transcoder.get_levels(hd) == 5
        for i in range(2):
            for lv in range(5):
                px = transcoder.decode_rgba_hdr_handle(hd, lv, i)
                want = np.array(cols[i * 5 + lv][:3], np.float32)
                assert np.abs(px.reshape(-1, 4)[:, :3] - want).max() <= 0.05 * want.max(), (i, lv)
    finally:
        transcoder.close(hd)


def test_mip_options_low_level_round_trip(encoder):
    b = backend_of(encoder)
    p = Params(encoder, b)
    try:
        assert b.get_option_u32(p.p, BasisOption.MIP_FILTER) == BasisMipFilter.KAISER
        assert b.get_option_u32(p.p, BasisOption.MIP_SMALLEST_DIM) == 1
        assert b.get_option_u32(p.p, BasisOption.MIP_RENORMALIZE) == 0 and b.get_option_u32(p.p, BasisOption.MIP_FAST) == 1
        for opt, val in ((BasisOption.MIP_FILTER, BasisMipFilter.LANCZOS3), (BasisOption.MIP_FILTER, BasisMipFilter.KAISER),
                         (BasisOption.MIP_SMALLEST_DIM, 16), (BasisOption.MIP_RENORMALIZE, 1), (BasisOption.MIP_FAST, 0)):
            assert b.set_option_u32(p.p, opt, val) and b.get_option_u32(p.p, opt) == val
        for opt, val in ((BasisOption.MIP_FILTER, BasisMipFilter.TOTAL), (BasisOption.MIP_SMALLEST_DIM, 0), (BasisOption.MIP_SMALLEST_DIM, 16385),
                         (BasisOption.MIP_RENORMALIZE, 2), (BasisOption.MIP_FAST, 2)):
            assert not b.set_option_u32(p.p, opt, val)
        assert b.params_clear(p.p) and b.get_option_u32(p.p, BasisOption.MIP_FILTER) == BasisMipFilter.KAISER
    finally:
        p.close()


def test_user_mips_must_be_consistent(encoder):
    b = backend_of(encoder)
    flags = BasisFlags.KTX2_OUTPUT | BasisFlags.TEXTURE_TYPE_2D_ARRAY
    # level index 0 and > 15 are rejected by the setter
    p = Params(encoder, b)
    try:
        assert not p.level(0, 0, solid(16, 16, (1, 2, 3, 255)))
        assert not p.level(0, 16, solid(1, 1, (1, 2, 3, 255)))
    finally:
        p.close()
    for case in ("layer_without_mips", "wrong_size", "gap", "past_1x1", "float_levels_on_ldr"):
        p = Params(encoder, b)
        try:
            for i in range(2):
                assert p.level0(i, solid(16, 16, colour_of(i, 0)))
            if case == "layer_without_mips":
                assert p.level(0, 1, solid(8, 8, colour_of(0, 1)))
            elif case == "wrong_size":
                assert p.level(0, 1, solid(8, 8, colour_of(0, 1))) and p.level(1, 1, solid(7, 8, colour_of(1, 1)))
            elif case == "gap":
                assert p.level(0, 1, solid(8, 8, colour_of(0, 1))) and p.level(0, 3, solid(2, 2, colour_of(0, 3)))
                assert p.level(1, 1, solid(8, 8, colour_of(1, 1))) and p.level(1, 3, solid(2, 2, colour_of(1, 3)))
            elif case == "past_1x1":
                for i in range(2):
                    for lv, sz in ((1, 8), (2, 4), (3, 2), (4, 1), (5, 1)):
                        assert p.level(i, lv, solid(sz, sz, colour_of(i, lv)))
            else:
                for i in range(2):
                    assert p.levelf(i, 1, np.ones((8, 8, 4), np.float32))
            assert p.compress(BTF.cUASTC_LDR_4x4, flags) is None, case
        finally:
            p.close()
