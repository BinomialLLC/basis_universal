# .DDS transcoding tests: Transcoder.open_dds() / get_dds_info() / transcode_dds_tfmt*() / decode_dds_rgba*() (basist::dds_transcoder through
# the C API's bt_dds_*), on both backends.
#
# The DDS files are built here (tests/dds_build.py): BC1/BC3/BC4/BC5/BC7 blocks from Transcoder.rt_encode(), BC2 from BC1 color blocks plus
# 4-bit alpha, BC6H from a UASTC HDR 4x4 KTX2 transcoded to BC6H, and every uncompressed layout packed with numpy; plus the repository's
# test_files/kodim01.dds and texarray_alpha_0.dds. A backend whose library predates DDS transcoding skips (a backend in
# BASISU_PY_REQUIRE_BACKENDS fails instead). Every library call gets valid arguments (the Python layer checks them first), so a run with
# a Debug native module (BASISU_PY_DEBUG_MODULE=1, see README.md) must pass without asserting.
import os
import random

import numpy as np
import pytest

import basisu_py
from basisu_py import (BasisuTranscodeError, DDSFormat, DDSHandle, DDSInfo, DDSLevelInfo, KTX2Handle, RTEncodeFlags as RF, Transcoder,
                       TranscodeDecodeFlags as DF, TranscoderCaps, TranscoderTextureFormat as TF)
from basisu_py.constants import BasisTexFormat as BTF
from basisu_py.transcoder import TranscoderBackend

from tests import dds_build as db
from tests import rt_ref
from tests.conftest import BACKENDS, REPO, get_backend, log, missing_env_file, skip_predates
from tests.helpers import HDR_FLAGS, LDR_FLAGS, log2_rgb_error, make_hdr, make_natural, make_swirl

LDR_TARGETS = [TF.TF_ETC1_RGB, TF.TF_ETC2_RGBA, TF.TF_BC1_RGB, TF.TF_BC3_RGBA, TF.TF_BC4_R, TF.TF_BC5_RG, TF.TF_BC7_RGBA,
               TF.TF_PVRTC1_4_RGB, TF.TF_PVRTC1_4_RGBA, TF.TF_ASTC_LDR_4X4_RGBA, TF.TF_RGBA32, TF.TF_RGB565, TF.TF_RGBA4444,
               TF.TF_BGR565, TF.TF_ETC2_EAC_R11, TF.TF_ETC2_EAC_RG11, TF.TF_ETC2_RGB]
HDR_TARGETS = [TF.TF_BC6H, TF.TF_ASTC_HDR_4X4_RGBA, TF.TF_RGB_HALF, TF.TF_RGBA_HALF, TF.TF_RGB_9E5]
PVRTC1 = (TF.TF_PVRTC1_4_RGB, TF.TF_PVRTC1_4_RGBA)


def debug_module():
    return os.environ.get("BASISU_PY_DEBUG_MODULE", "") not in ("", "0")


def dds_or_skip(tr):
    if not tr.is_dds_supported():
        skip_predates(tr.backend_name, f"{tr.backend_name} transcoder backend predates DDS transcoding")
    return tr


@pytest.fixture
def dds(transcoder):
    return dds_or_skip(transcoder)


@pytest.fixture
def native():
    return dds_or_skip(get_backend("tr", "native"))


@pytest.fixture
def native_encoder():
    return get_backend("enc", "native")


# ---------------------------------------------------------------------------------------------------------------------------------
# Test content. rt_encode() output is the same on every backend (tests/test_rt_encode.py), so the files are built once.
# ---------------------------------------------------------------------------------------------------------------------------------
def image(w, h, seed=0):
    """A distinct RGBA image per seed (the faces/layers of a file differ): natural colors, swirl alpha."""
    a = np.roll(make_natural(w, h), seed * 5, axis=1).copy()
    a[..., 3] = np.roll(make_swirl(w, h, alpha=True)[..., 3], seed * 3, axis=0)
    return a


BC_KINDS = {   # kind -> (DXGI format, DX9 FourCC, stored tfmt, DDSFormat)
    "bc1": (db.DXGI.BC1_UNORM, "DXT1", TF.TF_BC1_RGB, DDSFormat.BC1),
    "bc2": (db.DXGI.BC2_UNORM, "DXT3", TF.TF_BC3_RGBA, DDSFormat.BC2),
    "bc3": (db.DXGI.BC3_UNORM, "DXT5", TF.TF_BC3_RGBA, DDSFormat.BC3),
    "bc4": (db.DXGI.BC4_UNORM, "ATI1", TF.TF_BC4_R, DDSFormat.BC4),
    "bc5": (db.DXGI.BC5_UNORM, "ATI2", TF.TF_BC5_RG, DDSFormat.BC5),
    "bc7": (db.DXGI.BC7_UNORM, None, TF.TF_BC7_RGBA, DDSFormat.BC7),
}

_cache = {}


def bc_blocks(tr, kind, img):
    if kind == "bc1":
        return tr.rt_encode(img, TF.TF_BC1_RGB)
    if kind == "bc2":
        return db.bc2_from_bc1(tr.rt_encode(img, TF.TF_BC1_RGB), img[..., 3])
    if kind == "bc3":
        return tr.rt_encode(img, TF.TF_BC3_RGBA)
    if kind == "bc4":
        return tr.rt_encode(img, TF.TF_BC4_R)
    if kind == "bc5":
        return tr.rt_encode(img, TF.TF_BC5_RG, swizzle="rgbg")   # BC5 R,G (explicit swizzle; 4-comp default is also R,G)
    return tr.rt_encode(img, TF.TF_BC7_RGBA)


class Built:
    """A built DDS file: data, the per-slice source images and stored bytes, in (layer, face, level) order."""
    def __init__(self, data, w, h, levels, layers, faces, images, stored):
        self.data, self.w, self.h, self.levels, self.layers, self.faces = data, w, h, levels, layers, faces
        self.images, self.stored = images, stored   # dicts keyed by (layer, face, level)


def build_bc(tr, kind, w, h, levels=1, layers=1, faces=1, dx9=False):
    """A BC file (DX10 by default; dx9: the FourCC header, which has no arrays). layers > 1: a DX10 array; faces 6: a cubemap."""
    key = ("bc", kind, w, h, levels, layers, faces, dx9)
    if key not in _cache:
        dxgi, fcc, _, _ = BC_KINDS[kind]
        images, stored, slices = {}, {}, []
        for (y, f, l) in db.slice_order(layers, faces, levels):
            img = db.box_mips(image(w, h, y * faces + f), levels)[l]
            images[(y, f, l)] = img
            stored[(y, f, l)] = bc_blocks(tr, kind, img)
            slices.append(stored[(y, f, l)])
        if dx9:
            data = db.build_dds(w, h, slices, levels=levels, fourcc_s=fcc, dx9_cube=(faces == 6))
        else:
            data = db.build_dds(w, h, slices, levels=levels, dxgi=dxgi, cube=(faces == 6), array_size=layers)
        _cache[key] = Built(data, w, h, levels, layers, faces, images, stored)
    return _cache[key]


def build_unc(layout, w, h, levels=1, dword_pitch=False, faces=1):
    key = ("unc", layout, w, h, levels, dword_pitch, faces)
    if key not in _cache:
        images, stored, slices = {}, {}, []
        for (y, f, l) in db.slice_order(1, faces, levels):
            img = db.box_mips(image(w, h, f), levels)[l]
            images[(y, f, l)] = img
            stored[(y, f, l)] = db.pack_uncompressed(img, layout, dword_pitch)
            slices.append(stored[(y, f, l)])
        data = db.build_dds(w, h, slices, levels=levels, layout=layout, dword_pitch=dword_pitch, dx9_cube=(faces == 6))
        _cache[key] = Built(data, w, h, levels, 1, faces, images, stored)
    return _cache[key]


def build_bc6h(encoder, tr, w, h, levels=1, faces=1):
    """BC6H (DX10 BC6H_UF16): each image encoded as UASTC HDR 4x4, transcoded to BC6H. images: the float source images; .ktx2: the
    KTX2 file of each image."""
    key = ("bc6h", w, h, levels, faces)
    if key not in _cache:
        images, stored, slices, ktx2s = {}, {}, [], {}
        for (y, f, l) in db.slice_order(1, faces, levels):
            lw, lh = db.mip_dims(w, h, l)
            img = make_hdr(lw, lh, peak=8.0 + 4.0 * f)
            ktx2 = encoder.compress(img, format=BTF.cUASTC_HDR_4x4, quality=100, effort=2, flags=HDR_FLAGS)
            images[(y, f, l)] = img
            ktx2s[(y, f, l)] = ktx2
            stored[(y, f, l)] = tr.transcode_tfmt(ktx2, TF.TF_BC6H)
            slices.append(stored[(y, f, l)])
        data = db.build_dds(w, h, slices, levels=levels, dxgi=db.DXGI.BC6H_UF16, cube=(faces == 6))
        _cache[key] = Built(data, w, h, levels, 1, faces, images, stored)
        _cache[key].ktx2 = ktx2s
    return _cache[key]


def repo_file(name):
    p = REPO / "test_files" / name
    if not p.is_file():
        missing_env_file("BASISU_PY_REPO_DIR", f"{p} not found")
    return p.read_bytes()


def all_slices(info):
    return db.slice_order(max(info.layers, 1), info.faces, info.levels)


# ---------------------------------------------------------------------------------------------------------------------------------
# 1. Capabilities, header information
# ---------------------------------------------------------------------------------------------------------------------------------
def test_dds_capability(dds):
    assert dds.get_capabilities() & TranscoderCaps.DDS
    assert dds.is_dds_supported() is True


def _info(tr, data):
    with tr.open_dds(data) as h:
        return tr.get_dds_info(h)


def test_dds_info_bc(dds):
    # kind, header -> (DDSFormat, stored tfmt, has_alpha, is_srgb)
    cases = [
        (db.build_dds(8, 8, [bytes(32)], fourcc_s="DXT1"), DDSFormat.BC1, TF.TF_BC1_RGB, True, True),
        (db.build_dds(8, 8, [bytes(32)], dxgi=db.DXGI.BC1_UNORM), DDSFormat.BC1, TF.TF_BC1_RGB, True, False),
        (db.build_dds(8, 8, [bytes(32)], dxgi=db.DXGI.BC1_UNORM_SRGB), DDSFormat.BC1, TF.TF_BC1_RGB, True, True),
        (db.build_dds(8, 8, [bytes(64)], fourcc_s="DXT3"), DDSFormat.BC2, TF.TF_BC3_RGBA, True, True),
        (db.build_dds(8, 8, [bytes(64)], fourcc_s="DXT2"), DDSFormat.BC2, TF.TF_BC3_RGBA, True, True),
        (db.build_dds(8, 8, [bytes(64)], fourcc_s="DXT5"), DDSFormat.BC3, TF.TF_BC3_RGBA, True, True),
        (db.build_dds(8, 8, [bytes(64)], fourcc_s="DXT4"), DDSFormat.BC3, TF.TF_BC3_RGBA, True, True),
        (db.build_dds(8, 8, [bytes(32)], fourcc_s="ATI1"), DDSFormat.BC4, TF.TF_BC4_R, False, False),
        (db.build_dds(8, 8, [bytes(32)], fourcc_s="BC4U"), DDSFormat.BC4, TF.TF_BC4_R, False, False),
        (db.build_dds(8, 8, [bytes(32)], dxgi=db.DXGI.BC4_UNORM), DDSFormat.BC4, TF.TF_BC4_R, False, False),
        (db.build_dds(8, 8, [bytes(64)], fourcc_s="ATI2"), DDSFormat.BC5, TF.TF_BC5_RG, False, False),
        (db.build_dds(8, 8, [bytes(64)], fourcc_s="BC5U"), DDSFormat.BC5, TF.TF_BC5_RG, False, False),
        (db.build_dds(8, 8, [bytes(64)], dxgi=db.DXGI.BC5_UNORM), DDSFormat.BC5, TF.TF_BC5_RG, False, False),
        (db.build_dds(8, 8, [bytes(64)], dxgi=db.DXGI.BC7_UNORM), DDSFormat.BC7, TF.TF_BC7_RGBA, True, False),
        (db.build_dds(8, 8, [bytes(64)], dxgi=db.DXGI.BC7_UNORM_SRGB), DDSFormat.BC7, TF.TF_BC7_RGBA, True, True),
        (db.build_dds(8, 8, [bytes(64)], dxgi=db.DXGI.BC6H_UF16), DDSFormat.BC6H, TF.TF_BC6H, False, False),
        (db.build_dds(4, 4, [bytes(64)], dxgi=db.DXGI.R8G8B8A8_UNORM), DDSFormat.A8B8G8R8, TF.TF_RGBA32, True, False),
        (db.build_dds(4, 4, [bytes(16)], dxgi=db.DXGI.R8_UNORM), DDSFormat.R8, TF.TF_RGBA32, False, False),
        (db.build_dds(4, 4, [bytes(32)], dxgi=db.DXGI.R8G8_UNORM), DDSFormat.R8G8, TF.TF_RGBA32, False, False),
        (db.build_dds(4, 4, [bytes(64)], dxgi=db.DXGI.B8G8R8X8_UNORM), DDSFormat.X8R8G8B8, TF.TF_RGBA32, False, False),
        (db.build_dds(4, 4, [bytes(32)], dxgi=db.DXGI.B5G6R5_UNORM), DDSFormat.R5G6B5, TF.TF_RGB565, False, True),
    ]
    for data, fmt, tfmt, alpha, srgb in cases:
        i = _info(dds, data)
        assert (i.dds_format, i.tfmt, i.has_alpha, i.is_srgb) == (fmt, tfmt, alpha, srgb), (DDSFormat.name(fmt), i)
        assert i.dds_format_name == DDSFormat.name(fmt)
        assert i.is_hdr == (fmt == DDSFormat.BC6H)
        assert (i.layers, i.faces, i.levels, i.is_cubemap) == (0, 1, 1, False)
        assert i.tfmt_is_passthrough == (fmt not in (DDSFormat.BC2, DDSFormat.R8, DDSFormat.R8G8, DDSFormat.X8R8G8B8, DDSFormat.R5G6B5))


@pytest.mark.parametrize("layout", list(db.LAYOUTS))
def test_dds_info_uncompressed(dds, layout):
    expect_fmt = getattr(DDSFormat, layout)
    i = _info(dds, build_unc(layout, 5, 3).data)
    assert i.dds_format == expect_fmt and i.dds_format_name == layout
    assert i.has_alpha == (layout in ("A1R5G5B5", "A4R4G4B4", "A8R8G8B8", "A8B8G8R8", "A8L8", "A8"))
    assert i.tfmt == {"R5G6B5": TF.TF_RGB565, "A1R5G5B5": TF.TF_RGBA4444, "X1R5G5B5": TF.TF_RGBA4444, "A4R4G4B4": TF.TF_RGBA4444,
                      "X4R4G4B4": TF.TF_RGBA4444}.get(layout, TF.TF_RGBA32)
    assert i.is_srgb == (layout not in ("A8", "R8", "R8G8"))   # DX9: no colorspace signal, sRGB assumed (A8: linear; R8/R8G8: DX10 UNORM)


@pytest.mark.parametrize("layout", list(db.LAYOUTS))
def test_dds_tfmt_is_passthrough_uncompressed(dds, layout):
    # Only A8B8G8R8 (R,G,B,A in memory) is copied to its tfmt; the other layouts are converted, even to their own tfmt.
    b = build_unc(layout, 5, 3)
    with dds.open_dds(b.data) as h:
        i = dds.get_dds_info(h)
        out = dds.transcode_dds_tfmt_handle(h, i.tfmt)
    assert i.tfmt_is_passthrough == (layout == "A8B8G8R8")
    stored = b.stored[(0, 0, 0)]
    if i.tfmt_is_passthrough:
        assert out == stored
    elif len(out) == len(stored) and layout != "R5G6B5":   # R5G6B5 -> RGB565 is converted, but losslessly
        assert out != stored


def test_dds_info_layouts(dds):
    # DX10 cube, arraySize 1: not an array (layers 0), 6 faces
    i = _info(dds, db.build_dds(8, 8, [bytes(32)] * 6, dxgi=db.DXGI.BC1_UNORM, cube=True))
    assert (i.layers, i.faces, i.is_cubemap) == (0, 6, True)
    # DX10 cube array of 2 cubes: 2 layers, 6 faces
    i = _info(dds, db.build_dds(8, 8, [bytes(32)] * 12, dxgi=db.DXGI.BC1_UNORM, cube=True, array_size=2))
    assert (i.layers, i.faces) == (2, 6)
    # DX10 array of 3
    i = _info(dds, db.build_dds(8, 8, [bytes(32)] * 3, dxgi=db.DXGI.BC1_UNORM, array_size=3))
    assert (i.layers, i.faces) == (3, 1)
    # DX10 arraySize 0 is read as 1
    i = _info(dds, db.build_dds(8, 8, [bytes(32)], dxgi=db.DXGI.BC1_UNORM, array_size=0))
    assert (i.layers, i.faces) == (0, 1)
    # DX9 cube
    i = _info(dds, db.build_dds(8, 8, [bytes(32)] * 6, fourcc_s="DXT1", dx9_cube=True))
    assert (i.layers, i.faces) == (0, 6)
    # mips: max(1, dim >> level), incl. odd sizes
    b = build_bc(dds, "bc1", 13, 7, levels=4)
    with dds.open_dds(b.data) as h:
        i = dds.get_dds_info(h)
        assert (i.width, i.height, i.levels) == (13, 7, 4)
        for l in range(4):
            li = dds.get_dds_level_info(h, l)
            assert isinstance(li, DDSLevelInfo) and (li.width, li.height) == db.mip_dims(13, 7, l)


# ---------------------------------------------------------------------------------------------------------------------------------
# 2. Passthrough: the stored format is a block copy of every slice
# ---------------------------------------------------------------------------------------------------------------------------------
def _check_passthrough(tr, b, tfmt):
    with tr.open_dds(b.data) as h:
        i = tr.get_dds_info(h)
        assert i.tfmt == tfmt
        for (y, f, l) in all_slices(i):
            assert tr.transcode_dds_tfmt_handle(h, tfmt, l, y, f) == b.stored[(y, f, l)], (y, f, l)


@pytest.mark.parametrize("kind", ["bc1", "bc3", "bc4", "bc5", "bc7"])
def test_dds_passthrough_bc(dds, kind):
    tfmt = BC_KINDS[kind][2]
    _check_passthrough(dds, build_bc(dds, kind, 64, 48, levels=4), tfmt)
    _check_passthrough(dds, build_bc(dds, kind, 13, 7, levels=4), tfmt)
    _check_passthrough(dds, build_bc(dds, kind, 16, 16, levels=2, layers=2), tfmt)
    _check_passthrough(dds, build_bc(dds, kind, 8, 8, levels=2, faces=6), tfmt)
    if BC_KINDS[kind][1]:
        _check_passthrough(dds, build_bc(dds, kind, 13, 7, levels=2, dx9=True), tfmt)
        _check_passthrough(dds, build_bc(dds, kind, 8, 8, levels=1, faces=6, dx9=True), tfmt)


def test_dds_passthrough_bc6h(dds, encoder):
    b = build_bc6h(encoder, dds, 16, 12, levels=3)
    _check_passthrough(dds, b, TF.TF_BC6H)


def test_dds_passthrough_rgba8(dds):
    img = image(13, 7)
    stored = img.tobytes()
    data = db.build_dds(13, 7, [stored], dxgi=db.DXGI.R8G8B8A8_UNORM_SRGB)
    assert dds.transcode_dds_tfmt(data, TF.TF_RGBA32) == stored
    assert np.array_equal(dds.decode_dds_rgba(data), img)
    assert dds.transcode_dds_tfmt(build_unc("A8B8G8R8", 13, 7).data, TF.TF_RGBA32) == build_unc("A8B8G8R8", 13, 7).stored[(0, 0, 0)]


def test_dds_passthrough_repo_files(dds):
    for name, fmt, (w, h, layers) in (("kodim01.dds", DDSFormat.BC1, (768, 512, 0)), ("texarray_alpha_0.dds", DDSFormat.BC7, (256, 256, 3))):
        data = repo_file(name)
        with dds.open_dds(data) as hd:
            i = dds.get_dds_info(hd)
            assert (i.dds_format, i.width, i.height, i.layers, i.is_srgb) == (fmt, w, h, layers, True)
            bpb = 8 if fmt == DDSFormat.BC1 else 16
            slice_bytes = ((w + 3) // 4) * ((h + 3) // 4) * bpb
            ofs = 148
            for (y, f, l) in all_slices(i):
                assert dds.transcode_dds_tfmt_handle(hd, i.tfmt, l, y, f) == data[ofs:ofs + slice_bytes]
                ofs += slice_bytes
            assert ofs == len(data)


def test_dds_bc2_is_reencoded(dds):
    b = build_bc(dds, "bc2", 64, 48)
    with dds.open_dds(b.data) as h:
        out = dds.transcode_dds_tfmt_handle(h, TF.TF_BC3_RGBA)
        assert len(out) == len(b.stored[(0, 0, 0)]) and out != b.stored[(0, 0, 0)]


# ---------------------------------------------------------------------------------------------------------------------------------
# 3. Decoding vs independent references
# ---------------------------------------------------------------------------------------------------------------------------------
@pytest.mark.parametrize("kind", ["bc1", "bc2", "bc3", "bc4", "bc5"])
def test_dds_decode_reference_bc(dds, kind):
    for (w, h) in ((64, 48), (13, 7)):
        b = build_bc(dds, kind, w, h, levels=3)
        with dds.open_dds(b.data) as hd:
            for l in range(3):
                lw, lh = db.mip_dims(w, h, l)
                got = dds.decode_dds_rgba_handle(hd, l)
                assert got.shape == (lh, lw, 4)
                s = b.stored[(0, 0, l)]
                if kind == "bc1":
                    exp = np.concatenate([rt_ref.decode_bc1(s, lw, lh), np.full((lh, lw, 1), 255, np.uint8)], axis=2)  # 4 color blocks: opaque
                elif kind == "bc2":
                    blocks = np.frombuffer(s, np.uint8).reshape(-1, 16)
                    rgb = rt_ref._to_image(rt_ref._decode_bc1_blocks(blocks[:, 8:], force_four_color=True), (lw + 3) // 4, (lh + 3) // 4, lw, lh)
                    exp = np.concatenate([rgb, db.bc2_alpha_ref(b.images[(0, 0, l)][..., 3])[..., None]], axis=2)
                elif kind == "bc3":
                    exp = rt_ref.decode_bc3(s, lw, lh)
                elif kind == "bc4":
                    exp = np.zeros((lh, lw, 4), np.uint8)
                    exp[..., 0] = rt_ref.decode_bc4(s, lw, lh)
                    exp[..., 3] = 255
                else:
                    exp = np.zeros((lh, lw, 4), np.uint8)
                    exp[..., :2] = rt_ref.decode_bc5(s, lw, lh)
                    exp[..., 3] = 255
                # The reference decoders round BC1 / BC4 interpolated values in another (equally valid) convention: off by at most 1
                diff = np.abs(got.astype(np.int32) - exp.astype(np.int32))
                assert diff.max() <= 1, (kind, w, h, l, int(diff.max()))
                if kind == "bc2":
                    assert np.array_equal(got[..., 3], exp[..., 3])   # explicit alpha: exact


@pytest.mark.parametrize("layout", list(db.LAYOUTS))
def test_dds_decode_uncompressed_exact(dds, layout):
    for (w, h, levels, dword) in ((13, 7, 4, False), (5, 3, 3, True), (16, 8, 1, False)):
        b = build_unc(layout, w, h, levels=levels, dword_pitch=dword)
        with dds.open_dds(b.data) as hd:
            for l in range(levels):
                exp = db.ref_decode_uncompressed(b.images[(0, 0, l)], layout)
                assert np.array_equal(dds.decode_dds_rgba_handle(hd, l), exp), (layout, w, h, l, dword)


def test_dds_decode_uncompressed_cube(dds):
    b = build_unc("A8R8G8B8", 8, 8, levels=2, faces=6)
    with dds.open_dds(b.data) as hd:
        assert dds.get_dds_info(hd).faces == 6
        for f in range(6):
            for l in range(2):
                assert np.array_equal(dds.decode_dds_rgba_handle(hd, l, 0, f), b.images[(0, f, l)])


def test_dds_decode_bc7_psnr(dds):
    # bc7 blocks from rt_encode() of image(): the decode must be close to the source (measured 33.9 dB; the floor only catches breakage)
    b = build_bc(dds, "bc7", 64, 48, levels=2, layers=2)
    with dds.open_dds(b.data) as hd:
        for y in range(2):
            p = rt_ref.psnr(dds.decode_dds_rgba_handle(hd, 0, y), b.images[(y, 0, 0)])
            log.info("DDS BC7 decode layer %d: %.2f dB", y, p)
            assert p > 30.0


def test_dds_decode_bc6h(dds, encoder):
    # vs the KTX2 file the BC6H blocks came from (decoded directly, not through BC6H), and vs the source image: about as close as the
    # KTX2's own decode (measured at 32x24: within 0.01 of it; DDS vs KTX2 below 0.05)
    b = build_bc6h(encoder, dds, 32, 24, levels=2)
    with dds.open_dds(b.data) as hd:
        for l in range(2):
            got = dds.decode_dds_rgba_hdr_handle(hd, l)
            kd = dds.decode_rgba_hdr(b.ktx2[(0, 0, l)])
            err, err_k, err_dk = log2_rgb_error(got, b.images[(0, 0, l)]), log2_rgb_error(kd, b.images[(0, 0, l)]), log2_rgb_error(got, kd)
            log.info("DDS BC6H level %d: mean log2 error %.4f (KTX2 decode %.4f, DDS vs KTX2 %.4f)", l, err, err_k, err_dk)
            assert err_dk < 0.1 and err < err_k + 0.05
            assert np.all(got[..., 3] == 1.0)
            rgb = np.frombuffer(dds.transcode_dds_tfmt_handle(hd, TF.TF_RGB_HALF, l), np.float16).reshape(got.shape[0], got.shape[1], 3)
            assert np.array_equal(rgb.astype(np.float32), got[..., :3])


# ---------------------------------------------------------------------------------------------------------------------------------
# 4. Re-encodes (decode -> real-time encode): every supported target, from every source kind, at 2+ levels (native: the full matrix)
# ---------------------------------------------------------------------------------------------------------------------------------
def _sources(tr, encoder):
    out = {k: build_bc(tr, k, 32, 16, levels=3) for k in ("bc1", "bc2", "bc3", "bc4", "bc5", "bc7")}
    for lay in ("R5G6B5", "A1R5G5B5", "A4R4G4B4", "R8G8B8", "A8R8G8B8", "X8B8G8R8", "L8", "A8L8", "A8", "R8", "R8G8"):
        out[lay] = build_unc(lay, 32, 16, levels=3)
    out["bc7_npot"] = build_bc(tr, "bc7", 13, 7, levels=2)
    out["bc6h"] = build_bc6h(encoder, tr, 16, 8, levels=2)
    return out


def _swap_565_rb(b):
    # RGB565 (R at bit 11) <-> BGR565 (B at bit 11): swap the 5-bit fields at bits 11 and 0, little endian 16-bit pixels.
    v = np.frombuffer(b, np.uint16)
    return ((v & 0x07E0) | ((v >> 11) & 0x1F) | ((v & 0x1F) << 11)).astype("<u2").tobytes()


def test_dds_repack_matrix(native, native_encoder):
    tr, encoder = native, native_encoder
    n = 0
    no_bgr565 = False
    for name, b in _sources(tr, encoder).items():
        with tr.open_dds(b.data) as h:
            i = tr.get_dds_info(h)
            sup = tr.get_dds_supported_formats(h)
            expect = set(HDR_TARGETS if i.is_hdr else LDR_TARGETS)
            pot = (i.width & (i.width - 1) == 0) and (i.height & (i.height - 1) == 0)
            if not pot:
                expect -= set(PVRTC1)
            if (not i.is_hdr) and (TF.TF_BGR565 not in sup):
                no_bgr565 = True   # a library from before BC/DDS -> BGR565: check the rest, then skip (or fail, if required) below
                expect.discard(TF.TF_BGR565)
            assert set(sup) == expect, (name, sup)
            for t in sup:
                for l in range(i.levels):
                    size, units = tr.get_dds_level_transcoded_size(h, t, l)
                    out = tr.transcode_dds_tfmt_handle(h, t, l)
                    assert len(out) == size, (name, t, l)
                    if t == TF.TF_BGR565:
                        # BGR565 is RGB565 with R and B swapped, pixel for pixel.
                        assert out == _swap_565_rb(tr.transcode_dds_tfmt_handle(h, TF.TF_RGB565, l)), (name, l)
                    n += 1
            for t in set(range(TF.TOTAL)) - set(sup) - {7}:
                assert not tr.is_dds_format_supported(h, t)
                with pytest.raises(ValueError, match="can't be transcoded"):
                    tr.transcode_dds_tfmt_handle(h, t)
    log.info("DDS repack matrix: %d transcodes", n)
    if no_bgr565:
        skip_predates(tr.backend_name, f"the {tr.backend_name} backend predates DDS -> BGR565 transcoding")


def test_dds_repack_bc_targets_psnr(native):
    # BC1/BC3/BC4/BC5 targets decoded with the reference decoders vs the DDS file's own decode (floors: gross breakage only)
    tr = native
    floors = {TF.TF_BC1_RGB: 26.0, TF.TF_BC3_RGBA: 26.0, TF.TF_BC4_R: 33.0, TF.TF_BC5_RG: 33.0}
    for kind in ("bc7", "A8R8G8B8"):
        b = build_bc(tr, "bc7", 64, 48) if kind == "bc7" else build_unc("A8R8G8B8", 64, 48)
        with tr.open_dds(b.data) as h:
            src = tr.decode_dds_rgba_handle(h)
            for t, floor in floors.items():
                out = tr.transcode_dds_tfmt_handle(h, t)
                if t == TF.TF_BC1_RGB:
                    p = rt_ref.psnr(rt_ref.decode_bc1(out, 64, 48), src[..., :3])
                elif t == TF.TF_BC3_RGBA:
                    p = rt_ref.psnr(rt_ref.decode_bc3(out, 64, 48), src)
                elif t == TF.TF_BC4_R:
                    p = rt_ref.psnr(rt_ref.decode_bc4(out, 64, 48), src[..., 0])
                else:
                    p = rt_ref.psnr(rt_ref.decode_bc5(out, 64, 48), src[..., :2])
                log.info("DDS %s -> %s: %.2f dB", kind, tr.tfmt_name(t), p)
                assert p > floor, (kind, t, p)


def test_dds_repack_pvrtc1(native):
    tr = native
    b = build_bc(tr, "bc3", 32, 16, levels=6)   # 32x16 .. 1x1
    with tr.open_dds(b.data) as h:
        for t in PVRTC1:
            for l in range(6):
                lw, lh = db.mip_dims(32, 16, l)
                size, units = tr.get_dds_level_transcoded_size(h, t, l)
                if lw < 8 or lh < 8:
                    assert size == 32   # the GL-sized 2x2 block minimum
                out = tr.transcode_dds_tfmt_handle(h, t, l)
                assert len(out) == size


def test_dds_channels(native):
    tr = native
    b = build_unc("A8R8G8B8", 32, 16)
    with tr.open_dds(b.data) as h:
        src = tr.decode_dds_rgba_handle(h)
        for c in range(4):
            out = tr.transcode_dds_tfmt_handle(h, TF.TF_BC4_R, channel0=c)
            assert rt_ref.psnr(rt_ref.decode_bc4(out, 32, 16), src[..., c]) > 33.0, c
        out = tr.transcode_dds_tfmt_handle(h, TF.TF_BC5_RG, channel0=2, channel1=3)
        assert rt_ref.psnr(rt_ref.decode_bc5(out, 32, 16), src[..., 2:4]) > 33.0
        assert tr.transcode_dds_tfmt_handle(h, TF.TF_BC4_R) == tr.transcode_dds_tfmt_handle(h, TF.TF_BC4_R, channel0=0)
        assert tr.transcode_dds_tfmt_handle(h, TF.TF_BC5_RG) == tr.transcode_dds_tfmt_handle(h, TF.TF_BC5_RG, channel0=0, channel1=1)


def test_dds_decode_flags(native):
    tr = native
    b = build_unc("A8R8G8B8", 32, 16)
    with tr.open_dds(b.data) as h:
        # TRANSCODE_ALPHA_TO_OPAQUE: ETC1 / ETC2 RGB / PVRTC1 of a source with alpha encode the alpha channel
        for t in (TF.TF_ETC1_RGB, TF.TF_ETC2_RGB, TF.TF_PVRTC1_4_RGB):
            assert tr.transcode_dds_tfmt_handle(h, t, decode_flags=DF.TRANSCODE_ALPHA_TO_OPAQUE) != tr.transcode_dds_tfmt_handle(h, t), t
        # ... and do nothing for an opaque source
        bo = build_unc("X8R8G8B8", 32, 16)
        with tr.open_dds(bo.data) as ho:
            assert tr.transcode_dds_tfmt_handle(ho, TF.TF_ETC1_RGB, decode_flags=DF.TRANSCODE_ALPHA_TO_OPAQUE) == \
                tr.transcode_dds_tfmt_handle(ho, TF.TF_ETC1_RGB)
        # HIGH_QUALITY runs and gives valid sizes
        for t in (TF.TF_BC1_RGB, TF.TF_BC7_RGBA, TF.TF_ETC2_RGBA, TF.TF_ETC2_EAC_RG11):
            assert len(tr.transcode_dds_tfmt_handle(h, t, decode_flags=DF.HIGH_QUALITY)) == tr.get_dds_level_transcoded_size(h, t)[0]
    # A passthrough ignores every flag
    b7 = build_bc(tr, "bc7", 32, 16)
    with tr.open_dds(b7.data) as h:
        for f in (DF.HIGH_QUALITY, DF.BC7_EXACT_OPAQUE_ALPHA, DF.TRANSCODE_ALPHA_TO_OPAQUE, 0xFFFFFFFF):
            assert tr.transcode_dds_tfmt_handle(h, TF.TF_BC7_RGBA, decode_flags=f) == b7.stored[(0, 0, 0)]
        # ALLOW_JOB_POOL is accepted and ignored by LDR DDS transcodes (only BC6H -> ASTC HDR 4x4 uses the job pool)
        for t in (TF.TF_ETC1_RGB, TF.TF_ASTC_LDR_4X4_RGBA):
            assert tr.transcode_dds_tfmt_handle(h, t, decode_flags=DF.ALLOW_JOB_POOL) == tr.transcode_dds_tfmt_handle(h, t)


# The repack oracle: rt_encode(decode_dds_rgba(file)) is exactly the DDS re-encode (same encoders, same per-block input). Measured on these
# files (native, 64x48 and 13x7, levels 0-1, every flag pair below): it holds for every re-encoded target from every source kind, except
# - ASTC LDR 4x4 with HIGH_QUALITY: the DDS path re-encodes with bc7f's HQ flags, rt_encode() keeps ASTC's default flags;
# - ASTC LDR 4x4 from a BC7 source: the DDS path converts the BC7 block's latent (bc7f::fast_pack_astc() of the block), not the texels;
# - a BC7 source whose level isn't a multiple of 4 texels: the DDS path re-encodes whole decoded source blocks, including the stored texels
#   past the edge, while rt_encode() replicates the cropped image's edge. (BC1-BC5 sources made by rt_encode() still match there: their
#   padding texels decode to the edge values.)
# A passthrough (the stored format) is a block copy, not a re-encode, and PVRTC1 isn't an rt_encode() target.
ORACLE_TARGETS = {   # target -> rt_encode swizzle
    TF.TF_BC1_RGB: None, TF.TF_BC3_RGBA: None, TF.TF_BC4_R: None, TF.TF_BC5_RG: "rgbg", TF.TF_BC7_RGBA: None, TF.TF_ETC1_RGB: None,
    TF.TF_ETC2_RGB: None, TF.TF_ETC2_RGBA: None, TF.TF_ETC2_EAC_R11: None, TF.TF_ETC2_EAC_RG11: "rgbg", TF.TF_ASTC_LDR_4X4_RGBA: None,
}
ORACLE_FLAGS = [(0, 0), (DF.HIGH_QUALITY, RF.HIGH_QUALITY), (DF.NO_FULL_ETC2_ENCODER, RF.NO_FULL_ETC2_ENCODER),
                (DF.BC7_EXACT_OPAQUE_ALPHA, RF.BC7_EXACT_OPAQUE_ALPHA)]


def oracle_holds(kind, info, lw, lh, t, df):
    if (t == info.tfmt) and (kind != "bc2"):
        return False   # passthrough
    if (t == TF.TF_ASTC_LDR_4X4_RGBA) and ((kind == "bc7") or (df == DF.HIGH_QUALITY)):
        return False
    if (kind == "bc7") and ((lw % 4) or (lh % 4)):
        return False
    return True


@pytest.mark.parametrize("kind", ["bc1", "bc2", "bc3", "bc4", "bc5", "bc7", "A8R8G8B8", "R5G6B5", "X8R8G8B8", "R8G8B8", "L8", "A8L8"])
def test_dds_repack_oracle(native, kind):
    tr = native
    checked = 0
    for (w, h) in ((64, 48), (13, 7)):
        b = build_bc(tr, kind, w, h, levels=2) if kind in BC_KINDS else build_unc(kind, w, h, levels=2)
        with tr.open_dds(b.data) as hd:
            info = tr.get_dds_info(hd)
            for l in range(2):
                dec = tr.decode_dds_rgba_handle(hd, l)
                lw, lh = db.mip_dims(w, h, l)
                for t, sw in ORACLE_TARGETS.items():
                    for df, rf in ORACLE_FLAGS:
                        if not oracle_holds(kind, info, lw, lh, t, df):
                            continue
                        assert tr.transcode_dds_tfmt_handle(hd, t, l, decode_flags=df) == tr.rt_encode(dec, t, flags=rf, swizzle=sw), \
                            (kind, w, h, l, tr.tfmt_name(t), df)
                        checked += 1
    assert checked > 0


# ---------------------------------------------------------------------------------------------------------------------------------
# 5. Native vs WASM: byte identical output
# ---------------------------------------------------------------------------------------------------------------------------------
def test_dds_native_wasm_identical(native_encoder):
    encoder = native_encoder
    trs = {}
    for name in BACKENDS:
        trs[name] = get_backend("tr", name)
    if not all(t.is_dds_supported() for t in trs.values()):
        for t in trs.values():
            dds_or_skip(t)
    nat, wasm = trs["native"], trs["wasm"]
    srcs = _sources(nat, encoder)
    srcs["bc1_cube"] = build_bc(nat, "bc1", 8, 8, levels=2, faces=6)
    srcs["bc3_array"] = build_bc(nat, "bc3", 16, 16, levels=2, layers=2)
    srcs["bc6h_cube"] = build_bc6h(encoder, nat, 8, 8, levels=2, faces=6)
    n = 0
    diffs = []
    for name, b in srcs.items():
        with nat.open_dds(b.data) as hn, wasm.open_dds(b.data) as hw:
            assert nat.get_dds_info(hn) == wasm.get_dds_info(hw)
            sup = nat.get_dds_supported_formats(hn)
            assert sup == wasm.get_dds_supported_formats(hw)
            i = nat.get_dds_info(hn)
            slices = all_slices(i)
            if len(slices) > 4:
                slices = slices[:2] + slices[-2:]
            for t in sup:
                for (y, f, l) in slices:
                    for df in ((0, DF.HIGH_QUALITY) if t in (TF.TF_BC7_RGBA, TF.TF_ETC2_RGBA, TF.TF_ASTC_LDR_4X4_RGBA, TF.TF_BC1_RGB) else (0,)):
                        a = nat.transcode_dds_tfmt_handle(hn, t, l, y, f, decode_flags=df)
                        bb = wasm.transcode_dds_tfmt_handle(hw, t, l, y, f, decode_flags=df)
                        n += 1
                        if a != bb:
                            diffs.append((name, nat.tfmt_name(t), y, f, l, df))
    log.info("DDS native vs WASM: %d transcodes, %d differ", n, len(diffs))
    assert not diffs, diffs[:20]


# ---------------------------------------------------------------------------------------------------------------------------------
# 6. Errors
# ---------------------------------------------------------------------------------------------------------------------------------
def _bad_files(tr):
    good = build_bc(tr, "bc1", 8, 8).data
    w = db.header(8, 8, pf=db._pf(db.DDPF_FOURCC, db.fourcc("DXT1")))
    return {
        "garbage": b"definitely not a DDS file" * 10,
        "short": good[:100],
        "truncated_data": good[:-1],
        "bad_magic": b"XDS " + good[4:],
        "bad_header_size": db.header(8, 8, pf=db._pf(db.DDPF_FOURCC, db.fourcc("DXT1")), size_field=120) + bytes(32),
        "bad_pf_size": db.header(8, 8, pf=db._pf(db.DDPF_FOURCC, db.fourcc("DXT1")), pf_size=24) + bytes(32),
        "zero_width": db.header(0, 8, pf=db._pf(db.DDPF_FOURCC, db.fourcc("DXT1"))) + bytes(32),
        "too_wide": db.header(40000, 4, pf=db._pf(db.DDPF_FOURCC, db.fourcc("DXT1"))) + bytes(32),
        "volume": db.build_dds(8, 8, [bytes(64)], fourcc_s="DXT1", caps2_extra=db.DDSCAPS2_VOLUME, depth=2),
        "dx10_1d": db.build_dds(8, 1, [bytes(16)], dxgi=db.DXGI.BC1_UNORM, dim=db.DIM_TEXTURE1D),
        "dx10_3d": db.build_dds(8, 8, [bytes(32)], dxgi=db.DXGI.BC1_UNORM, dim=db.DIM_TEXTURE3D),
        "bc6h_sf16": db.build_dds(8, 8, [bytes(64)], dxgi=db.DXGI.BC6H_SF16),
        "bc6h_typeless": db.build_dds(8, 8, [bytes(64)], dxgi=db.DXGI.BC6H_TYPELESS),
        "bc4_snorm": db.build_dds(8, 8, [bytes(32)], dxgi=db.DXGI.BC4_SNORM),
        "bc5_snorm": db.build_dds(8, 8, [bytes(64)], dxgi=db.DXGI.BC5_SNORM),
        "float": db.build_dds(4, 4, [bytes(256)], dxgi=db.DXGI.R32G32B32A32_FLOAT),
        "partial_dx9_cube": db.build_dds(8, 8, [bytes(32)] * 6, fourcc_s="DXT1", caps2_extra=db.DDSCAPS2_CUBEMAP | 0x400),
        "too_many_mips": db.build_dds(8, 8, [bytes(32), bytes(8), bytes(8), bytes(8), bytes(8)], fourcc_s="DXT1", levels=5),
        "unknown_fourcc": db.build_dds(8, 8, [bytes(32)], fourcc_s="DXT9"),
        "unlisted_mask": db.header(4, 4, pf=db._pf(db.DDPF_RGB, 0, 16, (0xF000, 0x0F00, 0x00F0, 0))) + bytes(32),
        "rgb_bitcount_mismatch": db.header(4, 4, pf=db._pf(db.DDPF_RGB, 0, 32, (0xF800, 0x07E0, 0x001F, 0))) + bytes(64),
        "missing_slice": db.build_dds(8, 8, [bytes(32)] * 2, dxgi=db.DXGI.BC1_UNORM, array_size=3),
        "ktx2_bytes": None,
        "empty": b"",
    }


def test_dds_open_errors(dds, encoder):
    files = _bad_files(dds)
    files["ktx2_bytes"] = encoder.compress(make_swirl(16, 16), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS)
    for name, data in files.items():
        with pytest.raises(BasisuTranscodeError):
            dds.open_dds(data)
        assert not dds._dds_live, name
    # A KTX2 opener doesn't take DDS data
    with pytest.raises(BasisuTranscodeError):
        dds.open(build_bc(dds, "bc1", 8, 8).data)
    for bad in ("DDS ", 123, None, [1, 2, 3]):
        with pytest.raises(TypeError):
            dds.open_dds(bad)
    # bytearray / memoryview work
    data = build_bc(dds, "bc1", 8, 8).data
    for buf in (bytearray(data), memoryview(data)):
        with dds.open_dds(buf) as h:
            assert dds.get_dds_info(h).width == 8


def test_dds_argument_errors(dds):
    b = build_bc(dds, "bc1", 13, 7, levels=2, layers=2)
    with dds.open_dds(b.data) as h:
        # ValueError: indices, targets, channels, flags, LDR/HDR decode mismatch
        for kw in ({"level": 2}, {"layer": 2}, {"face": 1}, {"level": -1}):
            with pytest.raises(ValueError):
                dds.transcode_dds_tfmt_handle(h, TF.TF_BC1_RGB, **kw)
            with pytest.raises(ValueError):
                dds.get_dds_level_transcoded_size(h, TF.TF_BC1_RGB, **kw)
            with pytest.raises(ValueError):
                dds.get_dds_level_info(h, **kw)
        for t in (TF.TOTAL, -1, 255):
            with pytest.raises(ValueError):
                dds.transcode_dds_tfmt_handle(h, t)
            with pytest.raises(ValueError):
                dds.get_dds_level_transcoded_size(h, t)
            assert dds.is_dds_format_supported(h, t) is False
        for t in (TF.TF_BC6H, TF.TF_RGBA_HALF, TF.TF_ATC_RGB, TF.TF_ASTC_LDR_6X6_RGBA, TF.TF_PVRTC1_4_RGB, TF.TF_RGB_9E5):
            with pytest.raises(ValueError, match="supported:"):
                dds.transcode_dds_tfmt_handle(h, t)
        for c in ((4, -1), (-2, -1), (0, 4), (0, -5)):
            with pytest.raises(ValueError):
                dds.transcode_dds_tfmt_handle(h, TF.TF_BC5_RG, channel0=c[0], channel1=c[1])
        for f in (-1, 1 << 32):
            with pytest.raises(ValueError):
                dds.transcode_dds_tfmt_handle(h, TF.TF_BC1_RGB, decode_flags=f)
        with pytest.raises(ValueError, match="LDR"):
            dds.decode_dds_rgba_hdr_handle(h)
        # TypeError: bools, strings, floats
        for bad in (True, "0", 1.0, None):
            with pytest.raises(TypeError):
                dds.transcode_dds_tfmt_handle(h, TF.TF_BC1_RGB, level=bad)
            with pytest.raises(TypeError):
                dds.transcode_dds_tfmt_handle(h, bad if bad is not None else "x")
            assert dds.is_dds_format_supported(h, bad) is False
        with pytest.raises(TypeError):
            dds.transcode_dds_tfmt_handle(h, TF.TF_BC1_RGB, decode_flags=True)
        # the handle still works
        assert len(dds.transcode_dds_tfmt_handle(h, TF.TF_BC1_RGB, 1, 1)) == 8 * 2 * 1


def test_dds_hdr_ldr_decode_mismatch(dds, encoder):
    with dds.open_dds(build_bc6h(encoder, dds, 8, 8).data) as h:
        with pytest.raises(ValueError, match="HDR"):
            dds.decode_dds_rgba_handle(h)
        with pytest.raises(ValueError, match="supported:"):
            dds.transcode_dds_tfmt_handle(h, TF.TF_RGBA32)


# ---------------------------------------------------------------------------------------------------------------------------------
# 7. Handle safety (mirrors test_handle_safety.py)
# ---------------------------------------------------------------------------------------------------------------------------------
def test_dds_handle_safety(dds):
    import copy
    import dataclasses
    import pickle
    data = build_bc(dds, "bc1", 8, 8).data
    h = dds.open_dds(data)
    assert isinstance(h, DDSHandle) and not isinstance(h, KTX2Handle) and not h.closed
    with pytest.raises(TypeError):
        copy.copy(h)
    with pytest.raises(TypeError):
        copy.deepcopy(h)
    with pytest.raises(TypeError, match="pickled"):
        pickle.dumps(h)
    r = dataclasses.replace(h)
    assert dds.get_dds_info(r).width == 8
    alias = DDSHandle(h.ptr, h.handle)        # hand built: no owner
    assert alias.closed
    with pytest.raises(ValueError):
        dds.get_dds_info(alias)
    with pytest.raises(ValueError):
        dds.close(alias)
    dds.close(h)
    assert h.closed and r.closed and h._owner is None
    dds.close(h)          # idempotent
    h.close()
    dds.close(r)          # a stale copy: no-op, no double free
    with pytest.raises(ValueError, match="closed"):
        dds.get_dds_info(h)
    with pytest.raises(ValueError, match="closed"):
        dds.transcode_dds_tfmt_handle(r, TF.TF_BC1_RGB)
    with dds.open_dds(data) as h2:
        assert dds.get_dds_info(h2).width == 8
    assert h2.closed
    assert not dds._dds_live


def test_dds_handle_types_dont_mix(dds, encoder):
    ktx2 = encoder.compress(make_swirl(16, 16), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS)
    with dds.open(ktx2) as hk, dds.open_dds(build_bc(dds, "bc1", 8, 8).data) as hd:
        with pytest.raises(TypeError):
            dds.get_width(hd)
        with pytest.raises(TypeError):
            dds.transcode_tfmt_handle(hd, TF.TF_BC1_RGB)
        with pytest.raises(TypeError):
            dds.get_dds_info(hk)
        with pytest.raises(TypeError):
            dds.transcode_dds_tfmt_handle(hk, TF.TF_BC1_RGB)
        # close() takes both
    assert hk.closed and hd.closed
    for bad in (None, 123, "h"):
        with pytest.raises(TypeError):
            dds.close(bad)


def test_dds_handle_from_other_transcoder(dds):
    other = Transcoder(backend=TranscoderBackend.NATIVE if dds.backend_name == "NATIVE" else TranscoderBackend.WASM)
    h = dds.open_dds(build_bc(dds, "bc1", 8, 8).data)
    try:
        with pytest.raises(ValueError, match="different Transcoder"):
            other.get_dds_info(h)
        with pytest.raises(ValueError, match="different Transcoder"):
            other.close(h)
        assert not h.closed
    finally:
        dds.close(h)


# ---------------------------------------------------------------------------------------------------------------------------------
# 8. Robustness: seeded mutations of DX9 and DX10 files must open or raise BasisuTranscodeError, and transcode when they open
# ---------------------------------------------------------------------------------------------------------------------------------
def _mutants(tr, count, seed):
    seeds = [build_bc(tr, "bc1", 16, 8, levels=2, dx9=True).data, build_bc(tr, "bc7", 16, 8, levels=2, layers=2).data,
             build_unc("A8R8G8B8", 6, 5, levels=2, dword_pitch=False).data, build_unc("R8G8B8", 5, 3, dword_pitch=True).data]
    rnd = random.Random(seed)
    for k in range(count):
        d = bytearray(seeds[k % len(seeds)])
        for _ in range(rnd.randint(1, 4)):
            op = rnd.random()
            if op < 0.6:   # a header byte (incl. the DX10 header)
                d[rnd.randrange(4, min(len(d), 148))] = rnd.randrange(256)
            elif op < 0.8:  # a header dword: 0, 1, a large value
                o = rnd.randrange(4, 144) & ~3
                d[o:o + 4] = rnd.choice((0, 1, 6, 0xFFFFFFFF, 0x10000, 0x8000)).to_bytes(4, "little")
            else:           # truncate or extend
                d = d[:rnd.randrange(100, len(d) + 1)] if rnd.random() < 0.5 else d + bytes(rnd.randrange(1, 64))
        yield bytes(d)


def _probe(tr, data):
    try:
        h = tr.open_dds(data)
    except BasisuTranscodeError:
        return False
    with h:
        i = tr.get_dds_info(h)
        sup = tr.get_dds_supported_formats(h)
        y, f, l = max(i.layers, 1) - 1, i.faces - 1, i.levels - 1
        for t in sup[:3] + sup[-2:]:
            if (i.width * i.height > 4096 * 4096):
                break
            out = tr.transcode_dds_tfmt_handle(h, t, l, y, f)
            assert len(out) == tr.get_dds_level_transcoded_size(h, t, l, y, f)[0]
    return True


def test_dds_fuzz(dds):
    count = 50 if dds.backend_name == "NATIVE" else 12
    opened = sum(_probe(dds, d) for d in _mutants(dds, count, 1234))
    log.info("DDS fuzz (%s): %d of %d mutants opened", dds.backend_name, opened, count)
    assert 0 < opened < count, "the mutants must exercise both the reject path and the transcode path"


# ---------------------------------------------------------------------------------------------------------------------------------
# 9. Older backend libraries degrade gracefully
# ---------------------------------------------------------------------------------------------------------------------------------
def _check_no_dds(tr, data):
    assert tr.is_dds_supported() is False
    with pytest.raises(NotImplementedError):
        tr.open_dds(data)
    with pytest.raises(RuntimeError):   # NotImplementedError is a RuntimeError
        tr.decode_dds_rgba(data)


def test_dds_older_backend(dds, monkeypatch):
    from tests.test_rt_encode import _HiddenExports
    tr = dds
    data = build_bc(tr, "bc1", 8, 8).data
    if tr.backend_name == "NATIVE":
        for name in ("dds_open", "dds_transcode_image_level"):
            monkeypatch.delattr(tr._backend, name, raising=False)
        _check_no_dds(tr, data)
        assert Transcoder(backend=TranscoderBackend.NATIVE).backend_name == "NATIVE"   # _bind_backend() doesn't need them
    else:
        w = tr._backend
        monkeypatch.setattr(w, "exports", _HiddenExports(w.exports, ("bt_dds_open", "bt_dds_get_level_orig_width")))
        _check_no_dds(tr, data)
        with pytest.raises(NotImplementedError):
            w.dds_open(1, 128)
        monkeypatch.undo()
        # an export with an unexpected signature counts as missing
        monkeypatch.setattr(w, "_dds_bad_exports", {"bt_dds_transcode_image_level"})
        _check_no_dds(tr, data)
    monkeypatch.undo()
    with tr.open_dds(data) as h:   # everything back
        assert tr.get_dds_info(h).width == 8


# ---------------------------------------------------------------------------------------------------------------------------------
# 10. Allocation failure and buffer cleanup
# ---------------------------------------------------------------------------------------------------------------------------------
def test_dds_alloc_failure(dds, monkeypatch):
    from tests.test_alloc_failure import _patch_transcoder_alloc
    data = build_bc(dds, "bc1", 16, 8).data
    rec = _patch_transcoder_alloc(monkeypatch, dds, fail_at=0)
    with pytest.raises(BasisuTranscodeError, match="failed allocating"):
        dds.open_dds(data)
    assert rec.calls == 1 and not rec.live and not dds._dds_live
    monkeypatch.undo()
    h = dds.open_dds(data)
    try:
        rec = _patch_transcoder_alloc(monkeypatch, dds, fail_at=0)
        with pytest.raises(BasisuTranscodeError, match="Failed allocating"):
            dds.transcode_dds_tfmt_handle(h, TF.TF_RGBA32)
        assert rec.calls == 1 and not rec.live
        out = dds.transcode_dds_tfmt_handle(h, TF.TF_RGBA32)   # success frees its buffer
        assert len(out) == 16 * 8 * 4 and rec.calls == 2 and not rec.live
        monkeypatch.undo()
        assert len(dds.transcode_dds_tfmt_handle(h, TF.TF_BC7_RGBA)) == 4 * 2 * 16
    finally:
        dds.close(h)
    # the file buffer is freed on close (and when open fails)
    rec = _patch_transcoder_alloc(monkeypatch, dds, fail_at=None)
    with dds.open_dds(data):
        assert len(rec.live) == 1
    assert not rec.live
    with pytest.raises(BasisuTranscodeError):
        dds.open_dds(b"DDS " + bytes(200))
    assert not rec.live


# ---------------------------------------------------------------------------------------------------------------------------------
# 11. API surface
# ---------------------------------------------------------------------------------------------------------------------------------
def test_dds_api_surface(transcoder):
    for name in ("DDSHandle", "DDSInfo", "DDSLevelInfo", "DDSFormat"):
        assert name in basisu_py.__all__ and hasattr(basisu_py, name)
    public = [n for n in dir(transcoder) if not n.startswith("_")]
    assert not [n for n in public if n.startswith("dds_")], public
    for n in ("open_dds", "is_dds_supported", "get_dds_info", "get_dds_level_info", "is_dds_format_supported", "get_dds_supported_formats",
              "get_dds_level_transcoded_size", "transcode_dds_tfmt_handle", "transcode_dds_tfmt", "decode_dds_rgba_handle", "decode_dds_rgba",
              "decode_dds_rgba_hdr_handle", "decode_dds_rgba_hdr"):
        assert n in public, n
    assert DDSFormat.TOTAL == 24
    names = [k for k in vars(DDSFormat) if k.isupper() and k != "TOTAL"]
    assert len(names) == 24 and sorted(getattr(DDSFormat, k) for k in names) == list(range(24))
    assert DDSFormat.name(DDSFormat.BC7) == "BC7" and DDSFormat.name(99) == "UNKNOWN(99)"
    assert TranscoderCaps.DDS == 32
    assert not issubclass(DDSHandle, KTX2Handle) and not issubclass(KTX2Handle, DDSHandle)


def test_dds_constants_match_c_header():
    # BT_DDS_FORMAT_* and BT_CAP_DDS in the C header == the Python constants
    import re
    hdr = REPO / "encoder" / "basisu_wasm_transcoder_api.h"
    if not hdr.is_file():
        missing_env_file("BASISU_PY_REPO_DIR", f"{hdr} not found")
    text = hdr.read_text()
    found = dict((m.group(1), int(m.group(2))) for m in re.finditer(r"#define BT_DDS_FORMAT_(\w+)\s+(\d+)", text))
    assert len(found) == 25
    for k, v in found.items():
        assert getattr(DDSFormat, k) == v, k
    assert int(re.search(r"#define BT_CAP_DDS\s+(\d+)", text).group(1)) == TranscoderCaps.DDS
