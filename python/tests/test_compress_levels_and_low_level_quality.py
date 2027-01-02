# Encoder.compress(): user-supplied mipmap levels (mip_levels=) and the C API's low-level float quality (low_level_quality=).
import ctypes

import numpy as np
import pytest

from basisu_py import BasisuEncodeError
from basisu_py.constants import BasisTexFormat as BTF, BasisFlags

from tests.conftest import skip_predates
from tests.helpers import make_swirl, make_hdr, psnr_rgb, LDR_FLAGS, HDR_FLAGS


def need_levels(encoder):
    b = encoder._native if encoder._native else encoder._wasm
    if (getattr(b, "set_image_level_rgba32", None) is None) or \
            ((encoder._wasm is not None) and ("bu_comp_params_set_image_level_rgba32" not in b.exports)):
        skip_predates(encoder.backend_name, f"backend predates user-supplied mipmap levels ({encoder.backend_name})")


def solid(w, h, c, dtype=np.uint8):
    img = np.zeros((h, w, 4), dtype)
    img[...] = c
    return img


COLOURS = [(200, 30, 30, 255), (30, 200, 30, 255), (30, 30, 200, 255), (200, 200, 30, 255), (30, 200, 200, 255), (200, 30, 200, 255)]


def test_mip_levels_ldr(encoder, transcoder):
    # 32x32 level 0 plus levels 1-5 (16x16 ... 1x1), each a different solid colour: every transcoded level must keep its colour.
    need_levels(encoder)
    levels = [solid(32 >> i, 32 >> i, COLOURS[i]) for i in range(1, 6)]
    data = encoder.compress(solid(32, 32, COLOURS[0]), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=BasisFlags.KTX2_OUTPUT,
                            mip_levels=levels)
    with transcoder.open(data) as h:
        assert transcoder.get_levels(h) == 6
        for lv in range(6):
            px = transcoder.decode_rgba_handle(h, lv)
            assert px.shape[:2] == (32 >> lv, 32 >> lv)
            assert np.abs(px.reshape(-1, 4).astype(int) - np.array(COLOURS[lv])).max() <= 2, lv


def test_mip_levels_partial_chain(encoder, transcoder):
    # A chain doesn't have to go down to 1x1: 20x12 plus two levels (10x6, 5x3) gives 3 levels.
    need_levels(encoder)
    data = encoder.compress(solid(20, 12, COLOURS[0]), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=BasisFlags.KTX2_OUTPUT,
                            mip_levels=[solid(10, 6, COLOURS[1]), solid(5, 3, COLOURS[2])])
    with transcoder.open(data) as h:
        assert transcoder.get_levels(h) == 3
        px = transcoder.decode_rgba_handle(h, 2)
        assert px.shape[:2] == (3, 5)
        assert np.abs(px.reshape(-1, 4).astype(int) - np.array(COLOURS[2])).max() <= 2


def test_mip_levels_hdr(encoder, transcoder):
    need_levels(encoder)
    cols = [(4.0, 0.5, 0.25, 1.0), (0.25, 8.0, 0.5, 1.0), (0.5, 0.25, 2.0, 1.0)]
    levels = [solid(16 >> i, 16 >> i, cols[i], np.float32) for i in range(1, 3)]
    data = encoder.compress(solid(16, 16, cols[0], np.float32), format=BTF.cUASTC_HDR_4x4, quality=100, effort=2, flags=HDR_FLAGS,
                            mip_levels=levels)
    with transcoder.open(data) as h:
        assert transcoder.get_levels(h) == 3
        for lv in range(3):
            px = transcoder.decode_rgba_hdr_handle(h, lv)
            assert px.shape[:2] == (16 >> lv, 16 >> lv)
            assert np.abs(px[..., :3].reshape(-1, 3) - np.array(cols[lv][:3])).max() <= 0.05 * max(cols[lv]), lv


def test_mip_levels_none_and_empty_match(encoder):
    # mip_levels=None and [] are the same as not passing it.
    img = make_swirl(32, 32)
    kw = dict(format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS)
    a = encoder.compress(img, **kw)
    assert encoder.compress(img, mip_levels=None, **kw) == a
    assert encoder.compress(img, mip_levels=[], **kw) == a


def test_mip_levels_kind_mismatch(encoder):
    with pytest.raises(ValueError):
        encoder.compress(solid(8, 8, COLOURS[0]), format=BTF.cUASTC_LDR_4x4, mip_levels=[solid(4, 4, (1.0, 1.0, 1.0, 1.0), np.float32)])
    with pytest.raises(ValueError):
        encoder.compress(solid(8, 8, (1.0, 1.0, 1.0, 1.0), np.float32), format=BTF.cUASTC_HDR_4x4, flags=HDR_FLAGS,
                         mip_levels=[solid(4, 4, COLOURS[0])])
    with pytest.raises(ValueError):
        encoder.compress(solid(1 << 16, 1, COLOURS[0]), format=BTF.cUASTC_LDR_4x4, mip_levels=[solid(1, 1, COLOURS[0])] * 16)


def test_mip_levels_bad_chain(encoder):
    # A level that isn't half the previous one: the library rejects the chain when compressing.
    need_levels(encoder)
    with pytest.raises(BasisuEncodeError):
        encoder.compress(solid(32, 32, COLOURS[0]), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=BasisFlags.KTX2_OUTPUT,
                         mip_levels=[solid(12, 12, COLOURS[1])])


def low_level_compress(encoder, img, fmt, flags, low_level_quality):
    # The same encode through the low-level backend calls, as a reference for compress(quality=-1, low_level_quality=...).
    b = encoder._native if encoder._native else encoder._wasm
    p = b.new_params()
    data = img.tobytes()
    ptr = b.alloc(len(data))
    try:
        if encoder._native:
            ctypes.memmove(ptr, data, len(data))
        else:
            b.write_bytes(ptr, data)
        h, w = img.shape[:2]
        assert b.set_image_rgba32(p, 0, ptr, w, h, w * 4)
        assert b.compress(p, fmt, -1, -1, flags, low_level_quality)
        rd = b.read_memory if encoder._native else b.read_bytes
        return rd(b.get_comp_data_ofs(p), b.get_comp_data_size(p))
    finally:
        b.delete_params(p)
        b.free(ptr)


def test_low_level_quality_xuastc_dct(encoder, transcoder):
    # XUASTC LDR, quality=-1: low_level_quality is the weight grid DCT quality (1-99 = DCT, 0 = none). Matches the low-level call.
    img = make_swirl(64, 64)
    flags = LDR_FLAGS | BasisFlags.XUASTC_LDR_FULL_ZSTD | 2   # low 8 bits: the XUASTC LDR effort level
    kw = dict(format=BTF.cXUASTC_LDR_6x6, quality=-1, effort=-1, flags=flags, compute_stats=False)
    no_dct = encoder.compress(img, **kw)
    dct = encoder.compress(img, low_level_quality=40.0, **kw)
    assert dct != no_dct
    assert len(dct) < len(no_dct)
    assert dct == low_level_compress(encoder, img, BTF.cXUASTC_LDR_6x6, flags, 40.0)
    assert no_dct == low_level_compress(encoder, img, BTF.cXUASTC_LDR_6x6, flags, 0.0)
    with transcoder.open(dct) as h:
        assert psnr_rgb(transcoder.decode_rgba_handle(h), img) > 25.0


def test_low_level_quality_uastc_rdo(encoder):
    # UASTC LDR 4x4, quality=-1: low_level_quality > 0 is the RDO quality scalar.
    img = make_swirl(64, 64)
    kw = dict(format=BTF.cUASTC_LDR_4x4, quality=-1, effort=-1, flags=LDR_FLAGS | 1, compute_stats=False)
    rdo = encoder.compress(img, low_level_quality=1.0, **kw)
    assert rdo != encoder.compress(img, **kw)
    assert rdo == low_level_compress(encoder, img, BTF.cUASTC_LDR_4x4, LDR_FLAGS | 1, 1.0)


def test_low_level_quality_needs_quality_minus_1(encoder):
    with pytest.raises(ValueError):
        encoder.compress(make_swirl(16, 16), format=BTF.cXUASTC_LDR_6x6, quality=75, low_level_quality=40.0)
    # 0.0 with a unified quality level is fine (the default)
    assert encoder.compress(make_swirl(16, 16), format=BTF.cXUASTC_LDR_6x6, quality=75, effort=2, flags=LDR_FLAGS, low_level_quality=0.0)
