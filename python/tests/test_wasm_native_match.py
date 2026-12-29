# The WASM encoder must match the native encoder with LRDO on; the WASM transcoder must match the native one on the standard ASTC HDR
# 5x4-12x12 KTX2 files (at the end).
#
# The Python WASM modules are WASI reactors: the loader calls _initialize (which runs the C++ global constructors) before
# bu_init. An old command-style module loaded without _start never runs them, so every C++ global with a dynamic
# initializer stays zero (e.g. the XUASTC LDR LRDO tuning globals): its XUASTC LDR LRDO output then differs a lot from
# native (measured before the fix, at LRDO level 50: 7-19% smaller files, i.e. 7-12% on this test's generated image and
# 17-19% on kodim23).
#
# XUBC7 output is byte-identical native vs WASM (asserted at LRDO levels 0 and 50). XUASTC LDR output isn't: native x64
# builds and the WASI build differ slightly even at LRDO level 0 (also with the native SIMD code disabled), a known,
# accepted floating point difference between the platforms. So for XUASTC the test requires byte-identical output, or
# else (the usual case) file size within 2% and RGB PSNR within 0.1 dB of native, at both LRDO 0 (where this bug has no
# effect, i.e. the tolerance covers the accepted difference) and LRDO 50 (the bug: a 7%+ size difference on this image).
import os
from pathlib import Path

import pytest

from basisu_py import TranscoderTextureFormat as TF
from basisu_py.constants import BasisTexFormat as BTF, BasisFlags, TranscodeDecodeFlags as TDF

from tests.conftest import get_backend, log, missing_env_file, skip_predates
from tests.helpers import psnr_rgb, make_natural, LDR_FLAGS
from tests.helpers import ASTC_HDR_WXH_SIZES, ASTC_HDR_WXH_FORMAT, make_std_astc_hdr_ktx2, astc_hdr_void_extent_mosaic

MATCH_FORMATS = [
    ("xuastc_6x6_arith", BTF.cXUASTC_LDR_6x6, BasisFlags.XUASTC_LDR_FULL_ARITH),
    ("xuastc_6x6_hybrid", BTF.cXUASTC_LDR_6x6, BasisFlags.XUASTC_LDR_HYBRID),
    ("xuastc_6x6_zstd", BTF.cXUASTC_LDR_6x6, BasisFlags.XUASTC_LDR_FULL_ZSTD),
    ("xuastc_8x6_arith", BTF.cXUASTC_LDR_8x6, BasisFlags.XUASTC_LDR_FULL_ARITH),
    ("xuastc_8x6_hybrid", BTF.cXUASTC_LDR_8x6, BasisFlags.XUASTC_LDR_HYBRID),
    ("xuastc_8x6_zstd", BTF.cXUASTC_LDR_8x6, BasisFlags.XUASTC_LDR_FULL_ZSTD),
    ("xubc7", BTF.cXUBC7, 0),
]

MAX_SIZE_DIFF = 0.02    # relative file size difference (XUASTC LDR, when not byte-identical)
MAX_PSNR_DIFF = 0.1     # dB


@pytest.mark.parametrize("name,fmt,profile", MATCH_FORMATS, ids=[c[0] for c in MATCH_FORMATS])
def test_wasm_matches_native_with_lrdo(name, fmt, profile):
    native = get_backend("enc", "native")
    wasm = get_backend("enc", "wasm")
    tr = get_backend("tr", "native")
    if not native.is_lrdo_supported(fmt) or not wasm.is_lrdo_supported(fmt):
        pytest.skip(f"{name}: LRDO not compiled in (native {native.is_lrdo_supported(fmt)}, wasm {wasm.is_lrdo_supported(fmt)})")

    img = make_natural()
    flags = LDR_FLAGS | profile
    exact = fmt == BTF.cXUBC7

    out = {}
    for level in (0, 50):
        n = native.compress(img, format=fmt, quality=75, effort=2, flags=flags, lrdo_level=level)
        w = wasm.compress(img, format=fmt, quality=75, effort=2, flags=flags, lrdo_level=level)
        out[level] = n
        pn = psnr_rgb(img, tr.decode_rgba(n))
        pw = psnr_rgb(img, tr.decode_rgba(w))
        size_diff = len(w) / len(n) - 1.0
        log.info("%s lrdo %d: native %d bytes %.3f dB, WASM %d bytes %.3f dB (%+.2f%%)%s", name, level, len(n), pn, len(w), pw,
                 size_diff * 100.0, ", identical" if n == w else "")
        if n == w:
            continue
        what = f"{name}: LRDO level {level}: native {len(n)} bytes {pn:.3f} dB, WASM {len(w)} bytes {pw:.3f} dB"
        if exact:
            pytest.fail(f"{what}: must be byte-identical (were the WASM module's C++ global constructors run?)")
        assert abs(size_diff) <= MAX_SIZE_DIFF and abs(pw - pn) <= MAX_PSNR_DIFF, \
            f"{what}: too different (were the WASM module's C++ global constructors run?)"

    assert out[50] != out[0], f"{name}: LRDO level 50 didn't change the output"


# ---------------------------------------------------------------------------------------------------------------------------------------
# Standard ASTC HDR 5x4-12x12 KTX2 (the tracked files in BASISU_KTX2_TEST_FILES/astc_hdr_allsizes/): the native and WASM transcoders give the
# same bytes for every target (the copy, BC6H with and without HIGH_QUALITY, RGBA/RGB half, RGB 9E5) and every image. Both are also checked
# against the C++ reference rows in test_ktx2_astc_hdr_allsizes.py; this compares them directly, one file per block size.

_ALLSIZES = Path(os.environ["BASISU_KTX2_TEST_FILES"], "astc_hdr_allsizes") if os.environ.get("BASISU_KTX2_TEST_FILES") else None
_HDR_DECODED = (TF.TF_BC6H, TF.TF_RGBA_HALF, TF.TF_RGB_HALF, TF.TF_RGB_9E5)


def _supports_wxh(tr):
    try:
        with tr.open(make_std_astc_hdr_ktx2(5, 4, 5, 4, astc_hdr_void_extent_mosaic(1))) as h:
            return tr.get_basis_tex_format(h) == ASTC_HDR_WXH_FORMAT[(5, 4)]
    except RuntimeError:
        return False


def _allsizes_missing(reason):
    """BASISU_KTX2_TEST_FILES is unset: skip. Set, but astc_hdr_allsizes/ (or a file in it) is missing: FAIL."""
    missing_env_file("BASISU_KTX2_TEST_FILES", reason)


@pytest.mark.parametrize("dims", ASTC_HDR_WXH_SIZES, ids=[f"{w}x{h}" for w, h in ASTC_HDR_WXH_SIZES])
def test_astc_hdr_wxh_files_native_matches_wasm(dims):
    if not _ALLSIZES:
        _allsizes_missing("no ktx2_test_files folder with astc_hdr_allsizes/")
    if not _ALLSIZES.is_dir():
        _allsizes_missing(f"{_ALLSIZES} is missing (an older copy of ktx2_test_files?): native == WASM on the tracked standard ASTC HDR "
                          "5x4-12x12 files wasn't tested")
    nat, wasm = get_backend("tr", "native"), get_backend("tr", "wasm")
    for tr in (nat, wasm):
        if not _supports_wxh(tr):
            skip_predates(tr.backend_name, f"the {tr.backend_name} backend predates standard ASTC HDR 5x4-12x12 KTX2 support")
    bw, bh = dims
    # The mipmapped files (every level, down to 1x1), the array, the cube and the odd-size PVRTexTool file.
    names = [f"{bw}x{bh}_{n}.ktx2" for n in ("atrium_61x37_mips", "array2_16x16_mips", "cube_16x16_mips", "pvrtextool_desk_13x7")]
    fmt = ASTC_HDR_WXH_FORMAT[dims]
    for name in names:
        if not (_ALLSIZES / name).is_file():
            _allsizes_missing(f"{_ALLSIZES / name} is missing from the tracked ASTC HDR all-sizes set")
        data = (_ALLSIZES / name).read_bytes()
        with nat.open(data) as a, wasm.open(data) as b:
            nat.start_transcoding(a)
            wasm.start_transcoding(b)
            info = nat.get_ktx2_info(a)
            for level in range(info.levels):
                for layer in range(max(info.layers, 1)):
                    for face in range(info.faces):
                        for t in (fmt,) + _HDR_DECODED:
                            for hq in (0, TDF.HIGH_QUALITY):
                                x = nat.transcode_tfmt_handle(a, t, level, layer, face, decode_flags=hq)
                                y = wasm.transcode_tfmt_handle(b, t, level, layer, face, decode_flags=hq)
                                assert x == y, f"{name} L{level}/{layer}/{face} {nat.tfmt_name(t)} flags {hq}: native != WASM"
