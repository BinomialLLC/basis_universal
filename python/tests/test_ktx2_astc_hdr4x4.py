# Standard ASTC HDR 4x4 KTX2 (BasisTexFormat.cASTC_HDR_4x4 = 41, KTX2-read-only): vkFormat VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK
# (1000066000) with the standard DFD (color model ASTC, 162; texel block 4x4), no supercompression or Zstd. Transcodes to ASTC HDR 4x4
# (a copy of the blocks), BC6H (ASTC decode + the real-time BC6H encoder), RGBA/RGB half and RGB 9E5 (ASTC decode). On both backends.
#
# Two input sets:
# - In-memory DFD-flip twins (always run): a UASTC HDR 4x4 KTX2 from Encoder.compress() with the DFD color model 167 -> 162 and the sample
#   qualifiers 0x80 -> 0xC0 (the same blocks, now a standard ASTC HDR 4x4 file). Copy/halfs/9E5 must equal the UASTC original's bytes.
# - The tracked third-party files (astcenc, PVRTexTool, KTX-Software) in ktx2_test_files/astc_hdr_4x4/, found through BASISU_KTX2_TEST_FILES
#   (the folder that holds astc_hdr_4x4/). Without it those tests SKIP with the reason shown by -rs (the files aren't in the repository);
#   with it a missing file FAILS.
#
# The routing guard (owner requirement, permanent): a file with our UASTC HDR 4x4 DFD (model 167) always takes the UASTC HDR 4x4 path
# (cUASTC_HDR_4x4, direct UASTC -> BC6H), never the generic ASTC HDR 4x4 one.
import os
import struct
from pathlib import Path

import numpy as np
import pytest

from basisu_py import TranscoderTextureFormat as TF
from basisu_py.constants import BasisTexFormat as BTF, TranscodeDecodeFlags as TDF
from basisu_py.errors import BasisuTranscodeError

from tests import dds_build as db
from tests.conftest import get_backend, log, missing_env_file, skip_predates
from tests.helpers import make_hdr, log2_rgb_error, HDR_FLAGS, KTX2_IDENTIFIER, fnv1a64, dfd_flip, VK_ASTC_4x4_SFLOAT
from tests.helpers import KTX2_DF_MODEL_ASTC as MODEL_ASTC, KTX2_DF_MODEL_UASTC_HDR_4X4 as MODEL_UASTC_HDR_4X4
TARGETS = {TF.TF_ASTC_HDR_4X4_RGBA, TF.TF_BC6H, TF.TF_RGBA_HALF, TF.TF_RGB_HALF, TF.TF_RGB_9E5}
DECODED = (TF.TF_RGBA_HALF, TF.TF_RGB_HALF, TF.TF_RGB_9E5)   # the targets forwarded to the UASTC HDR 4x4 class's generic ASTC decode

FILES = os.environ.get("BASISU_KTX2_TEST_FILES", "")
TRACKED = Path(FILES, "astc_hdr_4x4") if FILES else None
UASTC_FILE = "uastc_hdr_4x4_ktxsw_64x48.ktx2"
STD_FILES = ["desk_64x64.ktx2", "desk_64x64_zstd.ktx2", "atrium_61x37_mips.ktx2", "desk_1x1.ktx2", "backyard_5x5.ktx2",
             "array2_16x16_mips.ktx2", "cube_16x16_mips.ktx2", "yucca_32x32_const.ktx2", "pvrtextool_memorial_32x32_mips.ktx2",
             "pvrtextool_desk_13x7.ktx2"]
# (The former NEG_desk_64x64_astc5x5.ktx2 is now a valid standard ASTC HDR 5x5 file: ../astc_hdr_allsizes/desk_64x64_5x5_legacy.ktx2.)
NEG_FILES = ["NEG_desk_64x64_zlib.ktx2"]


def _tracked(name):
    if not (TRACKED and TRACKED.is_dir()):
        missing_env_file("BASISU_KTX2_TEST_FILES", "no ktx2_test_files folder with astc_hdr_4x4/: the tracked standard ASTC HDR 4x4 files "
                         "weren't tested")
    p = TRACKED / name
    if not p.is_file():
        missing_env_file("BASISU_KTX2_TEST_FILES", f"{p} is missing from the tracked ASTC HDR 4x4 set")
    return p.read_bytes()


def void_extent(r, g, b, a=0x3C00) -> bytes:
    """An ASTC HDR void extent block (constant color, no extent coordinates) with the given half float bit patterns."""
    return bytes([0xFC, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF]) + struct.pack("<4H", r, g, b, a)


def make_std_ktx2(width, height, blocks: bytes) -> bytes:
    """A minimal standard ASTC HDR 4x4 KTX2 (one level, no supercompression), built here (independent of the library): vkFormat
    ASTC_4x4_SFLOAT_BLOCK, a 44-byte DFD (model ASTC 162, BT.709, linear, texel block 4x4, one 128-bit sample, qualifiers float | signed,
    sampleLower/Upper -1.0/1.0)."""
    assert len(blocks) == ((width + 3) // 4) * ((height + 3) // 4) * 16
    dfd = struct.pack("<IIHHBBBBBBBB8B", 44, 0, 2, 40, MODEL_ASTC, 1, 1, 0, 3, 3, 0, 0, 16, 0, 0, 0, 0, 0, 0, 0)
    dfd += struct.pack("<HBBIII", 0, 127, 0xC0, 0, 0xBF800000, 0x3F800000)
    assert len(dfd) == 44
    dfd_ofs, data_ofs = 80 + 24, 160
    hdr = KTX2_IDENTIFIER + struct.pack("<9I", VK_ASTC_4x4_SFLOAT, 1, width, height, 0, 0, 1, 1, 0)
    hdr += struct.pack("<IIIIQQ", dfd_ofs, len(dfd), 0, 0, 0, 0)
    hdr += struct.pack("<QQQ", data_ofs, len(blocks), len(blocks))
    f = hdr + dfd
    return f + bytes(data_ofs - len(f)) + blocks


_probe = {}


def _need(tr):
    """Skip (or fail, for a backend in BASISU_PY_REQUIRE_BACKENDS) if the backend's library predates standard ASTC HDR 4x4 KTX2 support."""
    if getattr(BTF, "cASTC_HDR_4x4", None) is None:
        pytest.fail("basisu_py.constants has no BasisTexFormat.cASTC_HDR_4x4")
    if tr.backend_name not in _probe:
        try:
            with tr.open(make_std_ktx2(4, 4, void_extent(0x4000, 0x3C00, 0x3800))) as h:
                _probe[tr.backend_name] = tr.get_basis_tex_format(h) == BTF.cASTC_HDR_4x4
        except BasisuTranscodeError:
            _probe[tr.backend_name] = False
    if not _probe[tr.backend_name]:
        skip_predates(tr.backend_name, f"the {tr.backend_name} backend predates standard ASTC HDR 4x4 KTX2 support")


def stored_blocks(ktx2: bytes, level, layer, face):
    """The raw ASTC blocks of one image, straight from a KTX2 with no supercompression (independent of the library)."""
    w, h, _, layers, faces, levels, sc = struct.unpack_from("<7I", ktx2, 20)
    assert sc == 0
    ofs, length = struct.unpack_from("<QQ", ktx2, 80 + 24 * level)
    lw, lh = max(1, w >> level), max(1, h >> level)
    size = ((lw + 3) // 4) * ((lh + 3) // 4) * 16
    assert length == size * max(layers, 1) * faces
    start = ofs + (layer * faces + face) * size
    return ktx2[start:start + size]


def images(tr, h):
    info = tr.get_ktx2_info(h)
    for level in range(info.levels):
        for layer in range(max(info.layers, 1)):
            for face in range(info.faces):
                yield level, layer, face


def halfs_to_float(b: bytes, nc):
    return np.frombuffer(b, dtype="<f2").astype(np.float32).reshape(-1, nc)


def rgb9e5_to_float(b: bytes):
    v = np.frombuffer(b, dtype="<u4").astype(np.int64)
    e = (v >> 27) - 15 - 9
    rgb = np.stack([v & 511, (v >> 9) & 511, (v >> 18) & 511], axis=1).astype(np.float64)
    return rgb * np.power(2.0, e)[:, None], np.power(2.0, e)


def bc6h_decode(tr, bc6h: bytes, w, h):
    """BC6H blocks -> RGBA half floats, through the library's BC6H DDS reader (DXGI BC6H_UF16)."""
    with tr.open_dds(db.build_dds(w, h, [bc6h], dxgi=db.DXGI.BC6H_UF16)) as d:
        return tr.transcode_dds_tfmt_handle(d, TF.TF_RGBA_HALF)


def check_std(tr, h, *, has_alpha=False):
    """The query answers every standard ASTC HDR 4x4 file must give."""
    info = tr.get_ktx2_info(h)
    assert tr.get_basis_tex_format(h) == BTF.cASTC_HDR_4x4 == info.basis_tex_format == 41
    assert info.format_name == "ASTC HDR 4x4"
    assert tr.is_hdr(h) and info.is_hdr and not info.is_ldr
    assert tr.is_hdr_4x4(h) and info.is_hdr_4x4, "is_hdr_4x4() includes standard ASTC HDR 4x4"
    assert not tr.is_hdr_6x6(h) and not info.is_hdr_6x6
    assert not (info.is_bc or info.is_etc1s or info.is_uastc_ldr_4x4 or info.is_xuastc_ldr or info.is_astc_ldr or info.is_xubc7)
    assert (info.block_width, info.block_height) == (4, 4)
    assert tr.has_alpha(h) == has_alpha == info.has_alpha
    assert tr.get_dfd_color_model(h) == MODEL_ASTC
    assert info.vk_format == tr.get_vk_format(h) == VK_ASTC_4x4_SFLOAT
    assert set(tr.get_supported_formats(h)) == TARGETS
    for t in TARGETS:
        assert tr.is_format_supported(h, t)
    assert not tr.is_format_supported(h, TF.TF_ASTC_HDR_6X6_RGBA) and not tr.is_format_supported(h, TF.TF_RGBA32)
    assert not tr.is_format_supported(h, TF.TF_BC7_RGBA)
    for t in (TF.TF_RGBA32, TF.TF_ASTC_HDR_6X6_RGBA, TF.TF_BC7_RGBA):
        with pytest.raises(ValueError):
            tr.transcode_tfmt_handle(h, t)
    return info


def check_decodes(tr, h, level, layer, face):
    """One image: RGB_HALF == RGBA_HALF minus alpha, 9E5 within 1 ULP (at its shared exponent) of the half decode, BC6H (both flags) near the
    half decode. Returns the BC6H outputs."""
    li = tr.get_ktx2_level_info(h, level, layer, face)
    w, hh = li.orig_width, li.orig_height
    rgba = tr.transcode_tfmt_handle(h, TF.TF_RGBA_HALF, level, layer, face)
    rgb = tr.transcode_tfmt_handle(h, TF.TF_RGB_HALF, level, layer, face)
    assert len(rgba) == w * hh * 8 and len(rgb) == w * hh * 6
    a = halfs_to_float(rgba, 4)
    assert np.array_equal(np.frombuffer(rgb, dtype="<u2").reshape(-1, 3), np.frombuffer(rgba, dtype="<u2").reshape(-1, 4)[:, :3])

    e9, ulp = rgb9e5_to_float(tr.transcode_tfmt_handle(h, TF.TF_RGB_9E5, level, layer, face))
    ref = np.clip(a[:, :3].astype(np.float64), 0.0, None)
    assert np.all(np.abs(e9 - ref) <= ulp[:, None]), "RGB_9E5 is more than 1 ULP from the half decode"

    # BC6H: sanity bounds on the mean |log2| RGB error vs the half decode (values below 1/64 count as 1/64). Without HIGH_QUALITY the
    # real-time encoder tries no 2-subset patterns, so tiny, strongly colored images (make_hdr at 13x7: ~0.57) are far worse than with it
    # (~0.14): loose bounds below 16x16 texels. Measured above that: the 64x48 twin 0.051 / 0.047 (HQ), the tracked files 0.007-0.056.
    # HIGH_QUALITY must not be worse.
    out, err = {}, {}
    nbx, nby = (w + 3) // 4, (hh + 3) // 4
    small = w * hh < 16 * 16
    for flags, bound in ((0, 0.75 if small else 0.15), (TDF.HIGH_QUALITY, 0.25 if small else 0.12)):
        bc = tr.transcode_tfmt_handle(h, TF.TF_BC6H, level, layer, face, decode_flags=flags)
        assert len(bc) == nbx * nby * 16
        out[flags] = bc
        if tr.is_dds_supported():
            dec = halfs_to_float(bc6h_decode(tr, bc, w, hh), 4).reshape(hh, w, 4)
            err[flags] = log2_rgb_error(a.reshape(hh, w, 4), dec, floor=1.0 / 64)
            assert err[flags] < bound, f"BC6H flags {flags} L{level}/{layer}/{face} {w}x{hh}: mean log2 error {err[flags]:.4f}"
    if err:
        assert err[TDF.HIGH_QUALITY] <= err[0] + 0.01, f"BC6H L{level}/{layer}/{face} {w}x{hh}: HIGH_QUALITY {err[TDF.HIGH_QUALITY]:.4f} > {err[0]:.4f}"
    return out


# ---------------------------------------------------------------------------------------------------------------------------------------
# In-memory DFD-flip twins (no external files)

_twin_cache = {}


def uastc_and_twin(encoder, w=64, h=48):
    key = (encoder.backend_name, w, h)
    if key not in _twin_cache:
        data = encoder.compress(make_hdr(w, h), format=BTF.cUASTC_HDR_4x4, quality=100, effort=2, flags=HDR_FLAGS)
        _twin_cache[key] = (data, dfd_flip(data))
    return _twin_cache[key]


@pytest.mark.parametrize("w,h", [(64, 48), (13, 7), (1, 1)])
def test_twin_matches_uastc_original(encoder, transcoder, w, h):
    tr = transcoder
    _need(tr)
    data, twin = uastc_and_twin(encoder, w, h)
    with tr.open(data) as u, tr.open(twin) as s:
        # The original keeps the UASTC HDR 4x4 route; the twin takes the standard one.
        assert tr.get_basis_tex_format(u) == BTF.cUASTC_HDR_4x4 and tr.is_hdr_4x4(u)
        assert tr.get_ktx2_info(u).format_name == "UASTC HDR 4x4"
        assert tr.get_dfd_color_model(u) == MODEL_UASTC_HDR_4X4
        check_std(tr, s)
        assert set(tr.get_supported_formats(u)) == TARGETS
        for level, layer, face in images(tr, s):
            # Copy, halfs and 9E5: the same blocks through the same generic decode -> byte-identical to the UASTC original.
            for t in (TF.TF_ASTC_HDR_4X4_RGBA,) + DECODED:
                for flags in (0, TDF.HIGH_QUALITY):
                    assert tr.transcode_tfmt_handle(s, t, level, layer, face, decode_flags=flags) == \
                        tr.transcode_tfmt_handle(u, t, level, layer, face, decode_flags=flags), tr.tfmt_name(t)
            twin_bc6h = check_decodes(tr, s, level, layer, face)
            li = tr.get_ktx2_level_info(s, level, layer, face)
            if li.orig_width * li.orig_height >= 64:
                # Routing guard without the tracked files: the UASTC original's BC6H is the direct UASTC -> BC6H transcode (it ignores
                # HIGH_QUALITY), and differs from the twin's real-time encode.
                u0 = tr.transcode_tfmt_handle(u, TF.TF_BC6H, level, layer, face)
                assert u0 == tr.transcode_tfmt_handle(u, TF.TF_BC6H, level, layer, face, decode_flags=TDF.HIGH_QUALITY)
                assert u0 != twin_bc6h[0] and u0 != twin_bc6h[TDF.HIGH_QUALITY]


def test_twin_copy_is_stored_blocks(encoder, transcoder):
    tr = transcoder
    _need(tr)
    data, twin = uastc_and_twin(encoder)
    if struct.unpack_from("<I", twin, 44)[0] != 0:
        pytest.skip("the encoder's UASTC HDR 4x4 output is supercompressed")
    with tr.open(twin) as s:
        for level, layer, face in images(tr, s):
            assert tr.transcode_tfmt_handle(s, TF.TF_ASTC_HDR_4X4_RGBA, level, layer, face) == stored_blocks(twin, level, layer, face)


def test_twin_backends_agree():
    """Native and WASM give the same bytes for the integer decodes (copy, halfs, 9E5). BC6H (float math in the RT encoder) is compared and
    logged (identical when measured, 2026-11-11); a difference would be an expected platform float difference, so it isn't required."""
    nat, wasm = get_backend("tr", "native"), get_backend("tr", "wasm")
    _need(nat)
    _need(wasm)
    data, twin = uastc_and_twin(get_backend("enc", "native"))
    with nat.open(twin) as a, wasm.open(twin) as b:
        for t in (TF.TF_ASTC_HDR_4X4_RGBA,) + DECODED:
            assert nat.transcode_tfmt_handle(a, t) == wasm.transcode_tfmt_handle(b, t), nat.tfmt_name(t)
        for flags in (0, TDF.HIGH_QUALITY):
            x, y = nat.transcode_tfmt_handle(a, TF.TF_BC6H, decode_flags=flags), wasm.transcode_tfmt_handle(b, TF.TF_BC6H, decode_flags=flags)
            diff = sum(x[i:i + 16] != y[i:i + 16] for i in range(0, len(x), 16))
            log.info("ASTC HDR 4x4 twin -> BC6H flags %d: native vs WASM: %d of %d blocks differ", flags, diff, len(x) // 16)


@pytest.mark.parametrize("dims", [(5, 5), (4, 3)])
def test_twin_header_checks(encoder, transcoder, dims):
    """Model 162 + ASTC_4x4_SFLOAT with DFD texel block dimensions other than 4x4 is rejected (positive control: the unmodified twin opens);
    vkFormat UNDEFINED with model 162 too."""
    tr = transcoder
    _need(tr)
    _, twin = uastc_and_twin(encoder)
    with tr.open(twin) as s:
        assert tr.get_basis_tex_format(s) == BTF.cASTC_HDR_4x4
    f = bytearray(twin)
    dfd_ofs = struct.unpack_from("<I", f, 48)[0]
    f[dfd_ofs + 16], f[dfd_ofs + 17] = dims[0] - 1, dims[1] - 1     # texelBlockDimension0/1 (stored minus one)
    with pytest.raises(BasisuTranscodeError):
        tr.open(bytes(f))
    f = bytearray(twin)
    struct.pack_into("<I", f, 12, 0)                                 # vkFormat UNDEFINED
    with pytest.raises(BasisuTranscodeError):
        tr.open(bytes(f))


# ---------------------------------------------------------------------------------------------------------------------------------------
# Tracked third-party files (BASISU_KTX2_TEST_FILES)

@pytest.mark.parametrize("name", STD_FILES)
def test_tracked_file(transcoder, name):
    tr = transcoder
    _need(tr)
    data = _tracked(name)
    copy_ref = data
    if struct.unpack_from("<I", data, 44)[0] != 0:
        copy_ref = _tracked("desk_64x64.ktx2") if name == "desk_64x64_zstd.ktx2" else None
    with tr.open(data) as h:
        tr.start_transcoding(h)
        check_std(tr, h)
        for level, layer, face in images(tr, h):
            if copy_ref is not None:
                assert tr.transcode_tfmt_handle(h, TF.TF_ASTC_HDR_4X4_RGBA, level, layer, face) == stored_blocks(copy_ref, level, layer, face)
            check_decodes(tr, h, level, layer, face)


def _astcenc_rows():
    rows = {}
    for line in _tracked("astcenc_dh_hashes.txt").decode("ascii").splitlines():
        if line.startswith("#") or not line.strip():
            continue
        f, level, layer, face, rgba, rgb = line.split()
        rows.setdefault(f, []).append((int(level), int(layer), int(face), int(rgba, 16), int(rgb, 16)))
    return rows


@pytest.mark.parametrize("name", [n for n in STD_FILES])
def test_tracked_halfs_match_astcenc(transcoder, name):
    """RGBA_HALF / RGB_HALF == ARM astcenc 5.7.1 -dh's decode of the same blocks (FNV-1a 64 hashes in astcenc_dh_hashes.txt; the Zstd file
    uses its uncompressed twin's rows): a decoder-independent oracle."""
    tr = transcoder
    _need(tr)
    data = _tracked(name)
    rows = _astcenc_rows().get("desk_64x64.ktx2" if name == "desk_64x64_zstd.ktx2" else name)
    assert rows, f"no astcenc rows for {name}"
    with tr.open(data) as h:
        assert len(rows) == len(list(images(tr, h)))
        for level, layer, face, want_rgba, want_rgb in rows:
            assert fnv1a64(tr.transcode_tfmt_handle(h, TF.TF_RGBA_HALF, level, layer, face)) == want_rgba, f"RGBA_HALF L{level}/{layer}/{face}"
            assert fnv1a64(tr.transcode_tfmt_handle(h, TF.TF_RGB_HALF, level, layer, face)) == want_rgb, f"RGB_HALF L{level}/{layer}/{face}"


@pytest.mark.parametrize("name", NEG_FILES)
def test_tracked_negatives_rejected(transcoder, name):
    tr = transcoder
    _need(tr)
    data = _tracked(name)
    with pytest.raises(BasisuTranscodeError):
        tr.open(data)


def test_tracked_uastc_routing_guard(transcoder):
    """Owner requirement: a model-167 (UASTC HDR 4x4 DFD) file reports cUASTC_HDR_4x4 and gives exactly the outputs recorded with the transcoder
    from before standard ASTC HDR 4x4 support (direct UASTC -> BC6H included). Its DFD-flip twin takes the standard path."""
    tr = transcoder
    _need(tr)
    data = _tracked(UASTC_FILE)
    want = []
    for line in _tracked(UASTC_FILE.replace(".ktx2", ".hashes.txt")).decode("ascii").splitlines():
        if line.startswith("#") or not line.strip():
            continue
        t, flags, ok, hx = line.split()
        want.append((int(t), int(flags), int(ok), int(hx, 16)))
    assert len(want) == 10
    with tr.open(data) as h:
        tr.start_transcoding(h)
        assert tr.get_basis_tex_format(h) == BTF.cUASTC_HDR_4x4
        assert tr.get_dfd_color_model(h) == MODEL_UASTC_HDR_4X4
        info = tr.get_ktx2_info(h)
        assert info.is_hdr_4x4 and info.format_name == "UASTC HDR 4x4"
        assert {t for t, _, _, _ in want} == set(tr.get_supported_formats(h)) == TARGETS
        for t, flags, ok, hx in want:
            assert ok == 1
            out = b"".join(tr.transcode_tfmt_handle(h, t, level, layer, face, decode_flags=flags) for level, layer, face in images(tr, h))
            assert fnv1a64(out) == hx, f"{tr.tfmt_name(t)} flags {flags}: differs from the pre-change UASTC HDR 4x4 output"
        uastc_bc6h = tr.transcode_tfmt_handle(h, TF.TF_BC6H)
    with tr.open(dfd_flip(data)) as s:
        check_std(tr, s)
        # The twin's BC6H comes from the generic decode + real-time encoder, not the direct UASTC transcoder.
        assert tr.transcode_tfmt_handle(s, TF.TF_BC6H) != uastc_bc6h
        assert tr.transcode_tfmt_handle(s, TF.TF_RGBA_HALF) == tr.transcode_tfmt(data, TF.TF_RGBA_HALF)


# ---------------------------------------------------------------------------------------------------------------------------------------
# Crafted void extent blocks (owner rule: the standard ASTC HDR 4x4 -> BC6H path clamps sign-bit halves to +0, it never rejects them)

NEG_ONE, NEG_ZERO, NEG_MAX, TWO, HALF, ONE = 0xBC00, 0x8000, 0xFBFF, 0x4000, 0x3800, 0x3C00


@pytest.mark.parametrize("rgb", [(NEG_ONE, TWO, NEG_ZERO), (NEG_ZERO, NEG_ZERO, NEG_ZERO), (TWO, NEG_MAX, HALF), (TWO, ONE, HALF)],
                         ids=["neg1_neg0", "all_neg0", "neg_max", "positive"])
def test_void_extent_sign_bits(transcoder, rgb):
    tr = transcoder
    _need(tr)
    blocks = void_extent(*rgb) * 6                       # 9x5 texels: 3x2 blocks, every block the same constant color
    with tr.open(make_std_ktx2(9, 5, blocks)) as h:
        check_std(tr, h)
        assert tr.transcode_tfmt_handle(h, TF.TF_ASTC_HDR_4X4_RGBA) == blocks
        rgba = np.frombuffer(tr.transcode_tfmt_handle(h, TF.TF_RGBA_HALF), dtype="<u2").reshape(-1, 4)
        assert (rgba == np.array(rgb + (ONE,), dtype=np.uint16)).all(), "the half targets keep the sign bits"
        e9, _ = rgb9e5_to_float(tr.transcode_tfmt_handle(h, TF.TF_RGB_9E5))
        want = np.array([0.0 if c & 0x8000 else float(np.frombuffer(struct.pack("<H", c), dtype="<f2")[0]) for c in rgb])
        assert np.allclose(e9, want[None, :], rtol=1.0 / 256, atol=0.0), "RGB_9E5 clamps negatives to 0"
        for flags in (0, TDF.HIGH_QUALITY):
            bc = tr.transcode_tfmt_handle(h, TF.TF_BC6H, decode_flags=flags)
            assert len(bc) == 6 * 16
            if tr.is_dds_supported():
                dec = np.frombuffer(bc6h_decode(tr, bc, 9, 5), dtype="<u2").reshape(-1, 4)
                for c, v in enumerate(rgb):
                    if v & 0x8000:
                        assert (dec[:, c] == 0).all(), f"BC6H channel {c}: a sign-bit half must clamp to +0"
                    else:
                        got = dec[:, c].view("<f2").astype(np.float32)
                        want_v = np.frombuffer(struct.pack("<H", v), dtype="<f2")[0]
                        assert np.allclose(got, want_v, rtol=0.02), f"BC6H channel {c}: {got[0]} vs {want_v}"


@pytest.mark.parametrize("bad", [0x7C00, 0x7E00, 0xFC00], ids=["inf", "nan", "neg_inf"])
def test_void_extent_nan_fails(transcoder, bad):
    """A NaN/Inf HDR void extent: the copy succeeds, every decoded target (BC6H included) fails cleanly."""
    tr = transcoder
    _need(tr)
    blocks = void_extent(bad, ONE, ONE)                 # red = +Inf, NaN or -Inf
    with tr.open(make_std_ktx2(4, 4, blocks)) as h:
        assert tr.transcode_tfmt_handle(h, TF.TF_ASTC_HDR_4X4_RGBA) == blocks
        for t in (TF.TF_BC6H,) + DECODED:
            with pytest.raises(BasisuTranscodeError):
                tr.transcode_tfmt_handle(h, t)
