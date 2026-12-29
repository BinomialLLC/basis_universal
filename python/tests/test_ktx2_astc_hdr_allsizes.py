# Standard ASTC HDR KTX2 at the 12 block sizes 5x4 ... 12x12 (BasisTexFormat.cASTC_HDR_5x4 = 42 ... cASTC_HDR_12x12 = 53, KTX2-read-only):
# vkFormat VK_FORMAT_ASTC_WxH_SFLOAT_BLOCK (1000066001-13) with the standard DFD (color model ASTC, 162; texel block W x H), no
# supercompression or Zstd. Each transcodes to exactly 5 targets: its own TF_ASTC_HDR_WxH_RGBA (a copy of the blocks; 42-53, the same number
# as the source format), BC6H (ASTC decode + the real-time BC6H encoder; TranscodeDecodeFlags.HIGH_QUALITY changes it), RGBA/RGB half and
# RGB 9E5 (ASTC decode). On both backends (native and WASM).
#
# The tracked third-party files (astcenc, PVRTexTool, KTX-Software) are in ktx2_test_files/astc_hdr_allsizes/, found through
# BASISU_KTX2_TEST_FILES (the folder that holds astc_hdr_allsizes/). Without it those tests SKIP with the reason shown by -rs. Oracles:
# - RGBA_HALF / RGB_HALF == ARM astcenc 5.7.1 -dh's decode of every image (astcenc_dh_hashes.txt): a decoder-independent oracle.
# - Every target, HIGH_QUALITY off and on == the C++ transcoder's reference rows (<file>.hashes.txt, ../scripts/rowhash.cpp): FNV-1a 64 of
#   every level/layer/face in order.
# Each (file, target, HIGH_QUALITY) runs with the job pool off and on (on: 3 extra threads where the backend has a pool; the WASM backend's
# single threaded module has none, so there it passes use_job_pool=True, a no-op, and must still give the same bytes).
# CAVEAT: every tracked file is <= 64x64, too small for 2 bands (band minimum 256 blocks for 5x4/5x5/6x5, 128 for the others), so the tracked "pool" cases (test_tracked_hashes,
# test_tracked_bad_block) still transcode serially with the pool on: they only check that turning the pool on changes nothing. The real
# multi-band (threaded) coverage is test_job_pool_edge_rule_and_bad_block below and test_threading_control.py, on synthesized void extent
# mosaics big enough for several bands (deliberately no large tracked files).
# The tests that need no files (in-memory void extent mosaics) always run. Also: test_wasm_native_match.py (native == WASM on the tracked
# files).
import os
import re
import struct
from pathlib import Path

import pytest

from basisu_py import BasisuEncodeError, BasisuTranscodeError, TranscoderTextureFormat as TF
from basisu_py.constants import BasisTexFormat as BTF, TranscodeDecodeFlags as TDF

from tests.conftest import missing_env_file, skip_predates
from tests.helpers import (fnv1a64, KTX2_DF_MODEL_ASTC as MODEL_ASTC, VK_ASTC_SFLOAT, ASTC_HDR_WXH_SIZES, ASTC_HDR_WXH_FORMAT,
                           make_std_astc_hdr_ktx2, astc_hdr_void_extent_mosaic, make_hdr, HDR_FLAGS)

FILES = os.environ.get("BASISU_KTX2_TEST_FILES", "")
TRACKED = Path(FILES, "astc_hdr_allsizes") if FILES else None
NO_FILES = "(no BASISU_KTX2_TEST_FILES)"

# The 4 targets every one of the 12 sizes shares; the 5th is its own copy target ("copy").
DECODED = (TF.TF_BC6H, TF.TF_RGBA_HALF, TF.TF_RGB_HALF, TF.TF_RGB_9E5)
TARGET_IDS = ["copy", "bc6h", "rgba_half", "rgb_half", "rgb_9e5"]


def _list(pattern):
    if not (TRACKED and TRACKED.is_dir()):
        return [NO_FILES]
    names = sorted(p.name for p in TRACKED.glob("*.ktx2") if re.fullmatch(pattern, p.name))
    return names or [NO_FILES]


# The valid files (every .ktx2 that isn't NEG_* or *_badblock*): each has astcenc rows and a .hashes.txt.
STD_FILES = _list(r"(?!NEG_)(?!.*_badblock).*\.ktx2")
NEG_FILES = _list(r"NEG_.*\.ktx2")
BADBLOCK_HDR = "10x8_desk_64x64_badblock.ktx2"
BADBLOCK_LDR = "10x8_ldr_kodim03_64x64_badblock.ktx2"   # ASTC LDR 10x8 sRGB (vkFormat 178): lives in this folder for basisu_unpack


def file_dims(name):
    """The file's ASTC block size from its name: <W>x<H>_..., or the moved-in desk_64x64_5x5_legacy.ktx2 (5x5)."""
    if name == "desk_64x64_5x5_legacy.ktx2":
        return (5, 5)
    m = re.match(r"(?:NEG_)?(\d+)x(\d+)_", name)
    assert m, name
    return int(m.group(1)), int(m.group(2))


def _missing(reason):
    """BASISU_KTX2_TEST_FILES unset: skip. Set, but the folder (an older copy of ktx2_test_files without astc_hdr_allsizes/) or a file is
    missing: FAIL."""
    missing_env_file("BASISU_KTX2_TEST_FILES", reason)


def _tracked(name):
    if not FILES:
        _missing("no ktx2_test_files folder with astc_hdr_allsizes/: the tracked standard ASTC HDR 5x4-12x12 files weren't tested")
    if name == NO_FILES or not TRACKED.is_dir():
        _missing(f"{TRACKED} is missing or empty (an older copy of ktx2_test_files?): the tracked standard ASTC HDR 5x4-12x12 files weren't "
                 "tested")
    p = TRACKED / name
    if not p.is_file():
        _missing(f"{p} is missing from the tracked ASTC HDR all-sizes set")
    return p.read_bytes()


_probe = {}


def _need(tr):
    """Skip (or fail, for a backend in BASISU_PY_REQUIRE_BACKENDS) if the backend's library predates standard ASTC HDR 5x4-12x12 KTX2 support."""
    if tr.backend_name not in _probe:
        try:
            with tr.open(make_std_astc_hdr_ktx2(5, 4, 5, 4, astc_hdr_void_extent_mosaic(1))) as h:
                _probe[tr.backend_name] = tr.get_basis_tex_format(h) == BTF.cASTC_HDR_5x4
        except BasisuTranscodeError:
            _probe[tr.backend_name] = False
    if not _probe[tr.backend_name]:
        skip_predates(tr.backend_name, f"the {tr.backend_name} backend predates standard ASTC HDR 5x4-12x12 KTX2 support")


def images(tr, h):
    info = tr.get_ktx2_info(h)
    for level in range(info.levels):
        for layer in range(max(info.layers, 1)):
            for face in range(info.faces):
                yield level, layer, face


def stored_blocks(ktx2: bytes, bw, bh, level, layer, face):
    """The raw ASTC blocks of one image, straight from a KTX2 with no supercompression (independent of the library)."""
    w, h, _, layers, faces, levels, sc = struct.unpack_from("<7I", ktx2, 20)
    assert sc == 0
    ofs, length = struct.unpack_from("<QQ", ktx2, 80 + 24 * level)
    lw, lh = max(1, w >> level), max(1, h >> level)
    size = ((lw + bw - 1) // bw) * ((lh + bh - 1) // bh) * 16
    assert length == size * max(layers, 1) * faces
    start = ofs + (layer * faces + face) * size
    return ktx2[start:start + size]


def _rows(text):
    for line in text.decode("ascii").splitlines():
        if line.strip() and not line.startswith("#"):
            yield line.split()


_astcenc = None


def astcenc_rows(name):
    """{(level, layer, face): (rgba hash, rgb hash)} from astcenc_dh_hashes.txt. Every valid tracked file must have rows (asserted)."""
    global _astcenc
    if _astcenc is None:
        _astcenc = {}
        for f, level, layer, face, rgba, rgb in _rows(_tracked("astcenc_dh_hashes.txt")):
            _astcenc.setdefault(f, {})[(int(level), int(layer), int(face))] = (int(rgba, 16), int(rgb, 16))
    assert name in _astcenc, f"astcenc_dh_hashes.txt has no rows for {name}"
    return _astcenc[name]


def reference_rows(name):
    """{(target, decode flags): (result, hash)} from <name>.hashes.txt."""
    return {(int(t), int(flags)): (int(ok), int(hx, 16)) for t, flags, ok, hx in _rows(_tracked(name.replace(".ktx2", ".hashes.txt")))}


def check_info(tr, h, bw, bh):
    """The query answers every standard ASTC HDR 5x4-12x12 file must give."""
    fmt = ASTC_HDR_WXH_FORMAT[(bw, bh)]
    info = tr.get_ktx2_info(h)
    assert tr.get_basis_tex_format(h) == fmt == info.basis_tex_format
    assert BTF.cASTC_HDR_5x4 <= fmt <= BTF.cASTC_HDR_12x12
    assert info.format_name == f"ASTC HDR {bw}x{bh}"
    assert tr.is_hdr(h) and info.is_hdr and not info.is_ldr
    assert not tr.is_hdr_4x4(h) and not info.is_hdr_4x4, "is_hdr_4x4() is False for the 12 sizes"
    assert not tr.is_hdr_6x6(h) and not info.is_hdr_6x6, "is_hdr_6x6() is False for the 12 sizes"
    assert not (info.is_bc or info.is_etc1s or info.is_uastc_ldr_4x4 or info.is_xuastc_ldr or info.is_astc_ldr or info.is_xubc7)
    assert (info.block_width, info.block_height) == (bw, bh)
    assert not tr.has_alpha(h) and not info.has_alpha
    assert tr.get_dfd_color_model(h) == MODEL_ASTC
    assert info.vk_format == tr.get_vk_format(h) == VK_ASTC_SFLOAT[(bw, bh)]
    targets = {TF(fmt)} | set(DECODED)
    assert set(tr.get_supported_formats(h)) == targets
    fi = tr.format_info(TF(fmt))
    assert (fi.block_width, fi.block_height) == (bw, bh) and fi.is_hdr and fi.is_astc
    # Every other ASTC target (the other HDR sizes, ASTC HDR 4x4/6x6, the LDR ones) and every LDR target is unsupported.
    for t in TF:
        if t not in targets:
            assert not tr.is_format_supported(h, t), tr.tfmt_name(t)
    for t in (TF.TF_RGBA32, TF.TF_ASTC_HDR_4X4_RGBA, TF.TF_ASTC_HDR_6X6_RGBA, TF.TF_ASTC_LDR_4X4_RGBA):
        with pytest.raises(ValueError):
            tr.transcode_tfmt_handle(h, t)
    return fmt


class _Pool:
    """The job pool on (3 extra threads where the backend has one) or off, for one with-block."""

    def __init__(self, tr, on):
        self.tr, self.on, self.set = tr, on, False

    def __enter__(self):
        assert self.tr.get_job_pool_threads() == 0
        if self.on:
            if self.tr.is_job_pool_supported():
                assert self.tr.set_job_pool_threads(3)
                self.set = True
            else:
                assert not self.tr.set_job_pool_threads(3)
        return self

    def __exit__(self, *exc):
        if self.set:
            assert self.tr.set_job_pool_threads(0)
        return False


# ---------------------------------------------------------------------------------------------------------------------------------------
# Tracked third-party files (BASISU_KTX2_TEST_FILES)

@pytest.mark.parametrize("name", STD_FILES)
def test_tracked_info(transcoder, name):
    """Queries, the supported target list, and the copy == the stored blocks (uncompressed files; a Zstd file == its NONE twin's blocks)."""
    tr = transcoder
    _need(tr)
    data = _tracked(name)
    bw, bh = file_dims(name)
    copy_ref = data
    if struct.unpack_from("<I", data, 44)[0] != 0:
        assert name.endswith("_zstd.ktx2"), f"{name} is supercompressed but isn't named *_zstd.ktx2 (no NONE twin to compare its copy with)"
        copy_ref = _tracked(name.replace("_zstd.ktx2", ".ktx2"))
    with tr.open(data) as h:
        tr.start_transcoding(h)
        fmt = check_info(tr, h, bw, bh)
        n = 0
        for level, layer, face in images(tr, h):
            li = tr.get_ktx2_level_info(h, level, layer, face)
            assert (li.num_blocks_x, li.num_blocks_y) == ((li.orig_width + bw - 1) // bw, (li.orig_height + bh - 1) // bh)
            assert (li.actual_width, li.actual_height) == (li.num_blocks_x * bw, li.num_blocks_y * bh)
            assert li.total_blocks == li.num_blocks_x * li.num_blocks_y and li.num_stripes in (None, 1)
            assert tr.transcode_tfmt_handle(h, fmt, level, layer, face) == stored_blocks(copy_ref, bw, bh, level, layer, face)
            n += 1
        assert n == len(astcenc_rows(name)), "astcenc_dh_hashes.txt has a row per image"


@pytest.mark.parametrize("pool", [False, True], ids=["serial", "pool"])
@pytest.mark.parametrize("hq", [0, TDF.HIGH_QUALITY], ids=["hq0", "hq1"])
@pytest.mark.parametrize("target", TARGET_IDS)
@pytest.mark.parametrize("name", STD_FILES)
def test_tracked_hashes(transcoder, name, target, hq, pool):
    """Every target == the C++ reference row (<file>.hashes.txt) for these decode flags; RGBA_HALF / RGB_HALF also == astcenc -dh per image.
    The "pool" cases don't actually run threaded: every tracked file is <= 64x64, too small for 2 bands at the band minimum (multi-band
    coverage: test_job_pool_edge_rule_and_bad_block and test_threading_control.py, on synthesized mosaics)."""
    tr = transcoder
    _need(tr)
    data = _tracked(name)
    bw, bh = file_dims(name)
    t = ASTC_HDR_WXH_FORMAT[(bw, bh)] if target == "copy" else DECODED[TARGET_IDS.index(target) - 1]
    ok, want = reference_rows(name)[(int(t), int(hq))]
    assert ok == 1
    oracle = astcenc_rows(name) if t in (TF.TF_RGBA_HALF, TF.TF_RGB_HALF) else None
    with tr.open(data) as h, _Pool(tr, pool):
        tr.start_transcoding(h)
        outs = []
        for level, layer, face in images(tr, h):
            out = tr.transcode_tfmt_handle(h, t, level, layer, face, decode_flags=hq, use_job_pool=True if pool else False)
            if oracle is not None:
                rgba, rgb = oracle[(level, layer, face)]
                assert fnv1a64(out) == (rgba if t == TF.TF_RGBA_HALF else rgb), f"{tr.tfmt_name(t)} L{level}/{layer}/{face} != astcenc -dh"
            outs.append(out)
        assert fnv1a64(b"".join(outs)) == want, f"{tr.tfmt_name(t)} flags {hq}: differs from the C++ reference row"


@pytest.mark.parametrize("name", NEG_FILES)
def test_tracked_negatives_rejected(transcoder, name):
    tr = transcoder
    _need(tr)
    data = _tracked(name)
    if "_truncated" not in name and "_badzstd" not in name:
        with pytest.raises(BasisuTranscodeError):
            tr.open(data)
        return
    # A valid header whose level data is bad (cut off, or an undecodable Zstd frame): open() or start_transcoding() may reject it; if not,
    # every target fails cleanly (the copy too: its level data can't be read).
    try:
        h = tr.open(data)
    except BasisuTranscodeError:
        return
    with h:
        fmt = ASTC_HDR_WXH_FORMAT[file_dims(name)]
        for t in (fmt,) + DECODED:
            with pytest.raises(BasisuTranscodeError):
                tr.start_transcoding(h)
                tr.transcode_tfmt_handle(h, t)


@pytest.mark.parametrize("pool", [False, True], ids=["serial", "pool"])
def test_tracked_bad_block(transcoder, pool):
    """One invalid (reserved mode) block in a valid 10x8 file: the copy succeeds (== the stored blocks), every decoded target fails cleanly.
    The 64x64 file is too small for 2 bands at the job pool's band minimum, so "pool" also transcodes serially (the threaded bad-block case is
    test_job_pool_edge_rule_and_bad_block)."""
    tr = transcoder
    _need(tr)
    data = _tracked(BADBLOCK_HDR)
    with tr.open(data) as h, _Pool(tr, pool):
        check_info(tr, h, 10, 8)
        assert tr.transcode_tfmt_handle(h, TF.TF_ASTC_HDR_10X8_RGBA) == stored_blocks(data, 10, 8, 0, 0, 0)
        for t in DECODED:
            for hq in (0, TDF.HIGH_QUALITY):
                with pytest.raises(BasisuTranscodeError):
                    tr.transcode_tfmt_handle(h, t, decode_flags=hq, use_job_pool=pool)


def test_tracked_ldr_bad_block_file_is_astc_ldr(transcoder):
    """The ASTC LDR 10x8 bad-block file in this folder opens as ASTC LDR 10x8 (never as standard ASTC HDR); like api_test, only that is
    checked (its one invalid block's decode is basisu_unpack's test)."""
    tr = transcoder
    _need(tr)
    data = _tracked(BADBLOCK_LDR)
    assert struct.unpack_from("<I", data, 12)[0] == 178     # VK_FORMAT_ASTC_10x8_SRGB_BLOCK
    with tr.open(data) as h:
        info = tr.get_ktx2_info(h)
        assert tr.get_basis_tex_format(h) == BTF.cASTC_LDR_10x8 == info.basis_tex_format
        assert info.is_astc_ldr and not info.is_hdr and (info.block_width, info.block_height) == (10, 8)
        assert not (set(tr.get_supported_formats(h)) & set(range(BTF.cASTC_HDR_5x4, BTF.cASTC_HDR_12x12 + 1)))
        assert tr.transcode_tfmt_handle(h, TF.TF_ASTC_LDR_10X8_RGBA) == stored_blocks(data, 10, 8, 0, 0, 0)


# ---------------------------------------------------------------------------------------------------------------------------------------
# In-memory files (always run)

@pytest.mark.parametrize("dims", ASTC_HDR_WXH_SIZES, ids=[f"{w}x{h}" for w, h in ASTC_HDR_WXH_SIZES])
def test_void_extent_mosaic(transcoder, dims):
    """Every size: a small mosaic of HDR void extents (each block one constant color). Queries; the copy == the blocks; every half texel
    == its block's color; RGB_HALF == RGBA_HALF minus alpha; BC6H/9E5 sizes."""
    tr = transcoder
    _need(tr)
    bw, bh = dims
    w, h = 3 * bw - 1, 2 * bh + 1                          # 3x3 blocks, partial on both axes
    nbx, nby = 3, 3
    blocks = astc_hdr_void_extent_mosaic(nbx * nby, seed=bw * 16 + bh)
    with tr.open(make_std_astc_hdr_ktx2(w, h, bw, bh, blocks)) as k:
        fmt = check_info(tr, k, bw, bh)
        assert tr.transcode_tfmt_handle(k, fmt) == blocks
        rgba = tr.transcode_tfmt_handle(k, TF.TF_RGBA_HALF)
        rgb = tr.transcode_tfmt_handle(k, TF.TF_RGB_HALF)
        assert len(rgba) == w * h * 8 and len(rgb) == w * h * 6
        for y in range(h):
            for x in range(w):
                blk = blocks[((y // bh) * nbx + (x // bw)) * 16:][:16]
                i = y * w + x
                assert rgba[i * 8:i * 8 + 8] == blk[8:16], f"texel ({x}, {y})"
                assert rgb[i * 6:i * 6 + 6] == blk[8:14], f"texel ({x}, {y})"
        assert len(tr.transcode_tfmt_handle(k, TF.TF_RGB_9E5)) == w * h * 4
        for hq in (0, TDF.HIGH_QUALITY):
            assert len(tr.transcode_tfmt_handle(k, TF.TF_BC6H, decode_flags=hq)) == ((w + 3) // 4) * ((h + 3) // 4) * 16


@pytest.mark.parametrize("dims", ASTC_HDR_WXH_SIZES, ids=[f"{w}x{h}" for w, h in ASTC_HDR_WXH_SIZES])
def test_header_checks(transcoder, dims):
    """The DFD's texel block dimensions must match the vkFormat (positive control: the unmodified file opens); model 167 (UASTC HDR 4x4) with
    a WxH vkFormat is rejected."""
    tr = transcoder
    _need(tr)
    bw, bh = dims
    good = make_std_astc_hdr_ktx2(bw, bh, bw, bh, astc_hdr_void_extent_mosaic(1))
    with tr.open(good) as k:
        assert tr.get_basis_tex_format(k) == ASTC_HDR_WXH_FORMAT[dims]
    dfd_ofs = struct.unpack_from("<I", good, 48)[0]
    for bad in ((4, 4), (bh, bw) if bw != bh else (bw + 1, bh)):
        f = bytearray(good)
        f[dfd_ofs + 16], f[dfd_ofs + 17] = bad[0] - 1, bad[1] - 1
        with pytest.raises(BasisuTranscodeError):
            tr.open(bytes(f))
    f = bytearray(good)
    f[dfd_ofs + 12] = 167
    with pytest.raises(BasisuTranscodeError):
        tr.open(bytes(f))


# Multi-band threaded cases: (block size, width, height). 10x6 at 509x389: the BC6H edge rule fires on both axes (W = 10: widths 9-10 mod 20;
# H = 6: heights 5-6 mod 12), 51x65 = 3315 blocks; 5x5 at 513x389 (W = 5: 13 mod 20; H = 5: 9 mod 20), 103x78 = 8034 blocks. Both are well
# above the band minimum (10x6: 128 blocks, 5x5: 256), so a pool of 3 extra threads splits them into several bands.
EDGE_CASES = [((10, 6), 509, 389), ((5, 5), 513, 389)]


@pytest.mark.parametrize("dims,w,h", EDGE_CASES, ids=["10x6_509x389", "5x5_513x389"])
def test_job_pool_edge_rule_and_bad_block(transcoder, dims, w, h):
    """The job pool (several bands) gives the serial bytes for every target at sizes where the BC6H edge rule fires; then one invalid block in
    the last band: the copy still succeeds (== the blocks), every decoded target fails cleanly (no hang) with the pool on and off."""
    tr = transcoder
    _need(tr)
    if not tr.is_job_pool_supported():
        pytest.skip(f"no job pool in this backend ({tr.backend_name})")
    bw, bh = dims
    nbx, nby = (w + bw - 1) // bw, (h + bh - 1) // bh
    blocks = astc_hdr_void_extent_mosaic(nbx * nby, seed=11)
    fmt = ASTC_HDR_WXH_FORMAT[dims]
    with tr.open(make_std_astc_hdr_ktx2(w, h, bw, bh, blocks)) as k:
        serial = {(t, f): tr.transcode_tfmt_handle(k, t, decode_flags=f) for t in (fmt,) + DECODED for f in (0, TDF.HIGH_QUALITY)}
        assert len(serial[(TF.TF_BC6H, 0)]) == ((w + 3) // 4) * ((h + 3) // 4) * 16
        with _Pool(tr, True):
            for (t, f), ref in serial.items():
                assert tr.transcode_tfmt_handle(k, t, decode_flags=f) == ref, f"{tr.tfmt_name(t)} flags {f}: pool != serial"
    bad_index = (nby - 2) * nbx + nbx // 2          # a block in the second to last block row: the last band
    bad = blocks[:bad_index * 16] + bytes(16) + blocks[(bad_index + 1) * 16:]   # 16 zero bytes: reserved block mode
    with tr.open(make_std_astc_hdr_ktx2(w, h, bw, bh, bad)) as k:
        for pool in (False, True):
            with _Pool(tr, pool):
                assert tr.transcode_tfmt_handle(k, fmt, use_job_pool=pool) == bad
                for t in DECODED:
                    for f in (0, TDF.HIGH_QUALITY):
                        with pytest.raises(BasisuTranscodeError):
                            tr.transcode_tfmt_handle(k, t, decode_flags=f, use_job_pool=pool)


def test_encoder_rejects_ktx2_read_only_formats(encoder):
    """The 12 formats are KTX2-read-only: compressing to one fails cleanly with BasisuEncodeError (the C API's invalid parameter error)."""
    img = make_hdr(16, 16)
    for fmt in ASTC_HDR_WXH_FORMAT.values():
        with pytest.raises(BasisuEncodeError, match="INVALID_PARAMETERS"):
            encoder.compress(img, format=fmt, quality=100, effort=2, flags=HDR_FLAGS)
