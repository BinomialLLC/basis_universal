# Standard BC1-5/BC7/BC6H KTX2 files (KTX2-read-only BasisTexFormat.cBC1..cBC6H): Transcoder.open() / get_ktx2_info() / get_supported_formats() /
# transcode_tfmt_handle(), on both backends, against the same BC data in a DDS file (the DDS "twin").
#
# The test files aren't in the repository (licensing): they're the KTX-Software-written set (see its MANIFEST.md), found through the
# BASISU_KTX2_TEST_FILES environment variable. Without it every test here skips; with it a missing file fails.
# A backend whose library predates BC KTX2 support skips (a backend in BASISU_PY_REQUIRE_BACKENDS fails instead).
import os
from pathlib import Path

import pytest

from basisu_py import BasisuTranscodeError, TranscoderTextureFormat as TF
from basisu_py.constants import BasisTexFormat as BTF

from tests.conftest import missing_env_file, skip_predates

FILES = os.environ.get("BASISU_KTX2_TEST_FILES", "")

pytestmark = pytest.mark.skipif(not FILES, reason="BASISU_KTX2_TEST_FILES isn't set to the BC KTX2 test file folder")

# A sample of the set: every BC1-5/BC7 vkFormat, mips, arrays, cubemaps, odd and tiny sizes, Zstd, third-party (texconv) blocks.
SAMPLE = [
    "bc1_rgb/bc1_rgb_128x128_nomip_unorm", "bc1_rgba/bc1_rgba_128x128_nomip_srgb", "bc2/bc2_128x128_nomip_unorm", "bc3/bc3_128x128_nomip_srgb",
    "bc4/bc4_128x128_nomip_unorm", "bc5/bc5_128x128_nomip_unorm", "bc7/bc7_128x128_nomip_unorm", "bc7/bc7_128x128_nomip_srgb_zstd10",
    "texconv_ldr/tc_bc7_unorm_61x37_mips", "texconv_ldr/tc_bc1a_srgb_128x96_mips_zstd10", "texconv_ldr/tc_bc2_unorm_64x64_nomip",
]


def _available(rel):
    return Path(FILES, rel + ".ktx2").is_file() and Path(FILES, rel + ".dds").is_file()


def _bc_or_skip(tr):
    if not tr.is_dds_supported():
        skip_predates(tr.backend_name, f"the {tr.backend_name} backend predates DDS transcoding")
    if getattr(tr._backend, "ktx2_is_bc", None) is None or ((getattr(tr._backend, "has_ktx2_bc", None) is not None) and (not tr._backend.has_ktx2_bc())):
        skip_predates(tr.backend_name, f"the {tr.backend_name} backend predates BC1-5/BC7 KTX2 support")


@pytest.mark.parametrize("rel", SAMPLE)
def test_bc_ktx2_matches_dds(transcoder, rel):
    tr = transcoder
    _bc_or_skip(tr)
    if not _available(rel):
        missing_env_file("BASISU_KTX2_TEST_FILES", f"{rel} isn't in the test file set")
    kdata = Path(FILES, rel + ".ktx2").read_bytes()
    ddata = Path(FILES, rel + ".dds").read_bytes()
    with tr.open(kdata) as h, tr.open_dds(ddata) as d:
        tr.start_transcoding(h)
        info = tr.get_ktx2_info(h)
        assert info.is_bc and tr.is_bc(h)
        assert BTF.cBC1 <= info.basis_tex_format <= BTF.cBC7
        assert info.format_name.startswith("BC") and info.block_width == 4 and info.block_height == 4 and not info.is_hdr
        vk = tr.get_vk_format(h)
        assert vk == info.vk_format and 131 <= vk <= 146
        assert tr.is_srgb(h) == (vk % 2 == 0)
        bc1_rgb = vk in (131, 132)

        dinfo = tr.get_dds_info(d)
        assert (info.width, info.height, info.levels) == (dinfo.width, dinfo.height, dinfo.levels)

        sup = tr.get_supported_formats(h)
        assert sup == tr.get_dds_supported_formats(d)
        for t in sup:
            for level in range(info.levels):
                k = tr.transcode_tfmt_handle(h, t, level)
                dt = t
                if t == TF.TF_PVRTC1_4_RGBA and not info.has_alpha:
                    dt = TF.TF_PVRTC1_4_RGB      # ktx2_transcoder encodes PVRTC1 RGB for formats without alpha
                dd = tr.transcode_dds_tfmt_handle(d, dt, level)
                if bc1_rgb and t != TF.TF_BC1_RGB:
                    if t == TF.TF_RGBA32:
                        # BC1_RGB: index 3 is opaque black (the DDS twin decodes it transparent): the DDS decode with alpha 255.
                        dd = bytearray(dd)
                        dd[3::4] = b"\xff" * (len(dd) // 4)
                        assert bytes(k) == bytes(dd), f"{rel} RGBA32 level {level}"
                    continue
                assert bytes(k) == bytes(dd), f"{rel} {tr.tfmt_name(t)} level {level}"


def test_bc_ktx2_rejected_formats(transcoder):
    tr = transcoder
    _bc_or_skip(tr)
    for rel in ["negative/neg_bc4_snorm_64x64_nomip", "negative/neg_bc5_snorm_64x64_nomip", "bc6h/tc_bc6h_sfloat_64x64_nomip"]:
        p = Path(FILES, rel + ".ktx2")
        if not p.is_file():
            missing_env_file("BASISU_KTX2_TEST_FILES", f"{rel} isn't in the test file set")
        with pytest.raises(BasisuTranscodeError, match="not a valid or supported KTX2 file"):
            tr.open(p.read_bytes())


def test_bc_ktx2_pvrtc1_npot(transcoder):
    # A non-power of 2 BC file doesn't list PVRTC1 (the per-file check), and transcoding to it raises ValueError.
    tr = transcoder
    _bc_or_skip(tr)
    rel = "texconv_ldr/tc_bc7_unorm_61x37_mips"
    if not _available(rel):
        missing_env_file("BASISU_KTX2_TEST_FILES", f"{rel} isn't in the test file set")
    with tr.open(Path(FILES, rel + ".ktx2").read_bytes()) as h:
        tr.start_transcoding(h)
        assert TF.TF_PVRTC1_4_RGBA not in tr.get_supported_formats(h)
        assert not tr.is_format_supported(h, TF.TF_PVRTC1_4_RGB)
        with pytest.raises(ValueError):
            tr.transcode_tfmt_handle(h, TF.TF_PVRTC1_4_RGB)


# BC6H UFLOAT (HDR): the same check over the HDR targets (BC6H, ASTC HDR 4x4, RGB/RGBA half, RGB 9E5), plus the half float decode.
BC6H_SAMPLE = ["bc6h/bc6h_ufloat_64x64_nomip", "bc6h/bc6h_ufloat_64x64_mips_zstd10", "bc6h/tc_bc6h_ufloat_61x37_mips",
               "bc6h/tc_bc6h_ufloat_128x96_mips_zstd10"]
HDR_TARGETS = {TF.TF_BC6H, TF.TF_ASTC_HDR_4X4_RGBA, TF.TF_RGB_HALF, TF.TF_RGBA_HALF, TF.TF_RGB_9E5}


@pytest.mark.parametrize("rel", BC6H_SAMPLE)
def test_bc6h_ktx2_matches_dds(transcoder, rel):
    tr = transcoder
    _bc_or_skip(tr)
    if not _available(rel):
        missing_env_file("BASISU_KTX2_TEST_FILES", f"{rel} isn't in the test file set")
    with tr.open(Path(FILES, rel + ".ktx2").read_bytes()) as h, tr.open_dds(Path(FILES, rel + ".dds").read_bytes()) as d:
        tr.start_transcoding(h)
        info = tr.get_ktx2_info(h)
        assert info.is_bc and info.is_hdr and info.basis_tex_format == BTF.cBC6H and info.format_name == "BC6H"
        assert tr.get_vk_format(h) == 143 and not tr.is_srgb(h) and not info.has_alpha
        sup = tr.get_supported_formats(h)
        assert sup == tr.get_dds_supported_formats(d)
        assert set(sup) == HDR_TARGETS
        for t in sup:
            for level in range(info.levels):
                assert bytes(tr.transcode_tfmt_handle(h, t, level)) == bytes(tr.transcode_dds_tfmt_handle(d, t, level)), \
                    f"{rel} {tr.tfmt_name(t)} level {level}"
        k = tr.decode_rgba_hdr_handle(h, 0)
        dd = tr.decode_dds_rgba_hdr_handle(d, 0)
        assert k.shape == dd.shape and (k == dd).all()
