# Transcoder metadata getters and helpers: format flags, DFD, tfmt_name(), choose_transcoder_format().
import pytest

from basisu_py.constants import BasisTexFormat as BTF, BasisFlags, TranscoderTextureFormat as TF

from tests.helpers import make_swirl, make_hdr, LDR_FLAGS, HDR_FLAGS


def test_ldr_metadata(encoder, transcoder):
    data = encoder.compress(make_swirl(32, 32, alpha=True), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS)
    h = transcoder.open(data)
    try:
        assert (transcoder.get_width(h), transcoder.get_height(h)) == (32, 32)
        assert transcoder.get_levels(h) == 1 and transcoder.get_faces(h) == 1
        assert transcoder.has_alpha(h)
        assert transcoder.is_uastc_ldr_4x4(h)
        assert not transcoder.is_etc1s(h) and not transcoder.is_xuastc_ldr(h) and not transcoder.is_astc_ldr(h)
        assert not transcoder.is_xubc7(h) and not transcoder.is_video(h)
        assert transcoder.is_srgb(h)
        assert transcoder.get_dfd_total_samples(h) >= 1
        for fn in (transcoder.get_dfd_flags, transcoder.get_dfd_color_model, transcoder.get_dfd_color_primaries,
                   transcoder.get_dfd_transfer_func, transcoder.get_dfd_channel_id0, transcoder.get_dfd_channel_id1):
            assert isinstance(fn(h), int)
        assert transcoder.get_deblocking_filter_index(h) == 0
    finally:
        transcoder.close(h)


def test_linear_flag(encoder, transcoder):
    data = encoder.compress(make_swirl(32, 32), format=BTF.cXUBC7, quality=100, effort=2, flags=BasisFlags.KTX2_OUTPUT)
    h = transcoder.open(data)
    try:
        assert transcoder.is_xubc7(h)
        assert not transcoder.is_srgb(h)
        assert not transcoder.has_alpha(h)
    finally:
        transcoder.close(h)


def test_tfmt_name(transcoder):
    assert transcoder.tfmt_name(TF.TF_BC7_RGBA) == "TF_BC7_RGBA"
    assert transcoder.tfmt_name(TF.TF_ASTC_LDR_8X6_RGBA) == "TF_ASTC_LDR_8X6_RGBA"
    assert transcoder.tfmt_name(12345) == "UNKNOWN(12345)"


def test_transcoder_texture_format_mirror(transcoder):
    # constants.py's hand-copied numbers must match the module's transcoder (a wrong TF_ETC2_RGB, TF_ASTC_HDR_WxH_RGBA, TF_BC2_RGBA or TOTAL fails here).
    assert TF.TF_ETC2_RGB == 41 and TF.TF_ASTC_HDR_5X4_RGBA == 42 and TF.TF_ASTC_HDR_12X12_RGBA == 53 and TF.TF_BC2_RGBA == 54 and TF.TOTAL == 55
    assert BTF.cASTC_HDR_5x4 == 42 and BTF.cASTC_HDR_12x12 == 53
    assert transcoder.basis_get_bytes_per_block_or_pixel(TF.TF_ETC2_RGB) == 8
    assert not transcoder.basis_transcoder_format_has_alpha(TF.TF_ETC2_RGB)
    assert transcoder.basis_is_format_supported(TF.TF_ETC2_RGB, BTF.cUASTC_LDR_4x4)
    assert transcoder.basis_is_format_supported(TF.TF_ETC2_RGB, BTF.cETC1S)
    # ASTC HDR 12x12 is only the copy target of the standard ASTC HDR 12x12 KTX2 format (KTX2-read-only).
    assert transcoder.basis_is_format_supported(TF.TF_ASTC_HDR_12X12_RGBA, BTF.cASTC_HDR_12x12)
    assert not transcoder.basis_is_format_supported(TF.TF_ASTC_HDR_12X12_RGBA, BTF.cETC1S)
    # BC2_RGBA (54) is a real-time encode / image_transcoder target only (not a .basis/KTX2/DDS transcode target).
    assert transcoder.basis_get_bytes_per_block_or_pixel(TF.TF_BC2_RGBA) == 16
    assert transcoder.basis_transcoder_format_has_alpha(TF.TF_BC2_RGBA)
    assert not transcoder.basis_is_format_supported(TF.TF_BC2_RGBA, BTF.cUASTC_LDR_4x4)
    assert not transcoder.basis_is_format_supported(TF.TF_BC2_RGBA, BTF.cETC1S)
    assert not transcoder.basis_is_format_supported(TF.TF_BC2_RGBA, BTF.cASTC_HDR_12x12)
    assert not transcoder.transcoder_format_is_compiled_in(TF.TF_BC2_RGBA)
    assert transcoder.rt_encode_is_format_supported(TF.TF_BC2_RGBA)
    assert transcoder.tfmt_name(TF.TF_BC2_RGBA) == "TF_BC2_RGBA"
    # The mirror's ASTC HDR WxH values: each target's block size, and each source format's block size and native target, match the module.
    for (w, h) in ((5, 4), (5, 5), (6, 5), (8, 5), (8, 6), (10, 5), (10, 6), (8, 8), (10, 8), (10, 10), (12, 10), (12, 12)):
        t, b = TF[f"TF_ASTC_HDR_{w}X{h}_RGBA"], getattr(BTF, f"cASTC_HDR_{w}x{h}")
        assert (transcoder.basis_get_block_width(t), transcoder.basis_get_block_height(t)) == (w, h), t.name
        assert (transcoder.basis_tex_format_get_block_width(b), transcoder.basis_tex_format_get_block_height(b)) == (w, h), b
        assert transcoder.basis_is_format_supported(t, b) and transcoder.basis_tex_format_is_hdr(b), t.name
    # (Not basis_is_format_supported(TF.TOTAL, ...): an out of range format is a caller error, which asserts in a Debug module.)
    assert transcoder.tfmt_name(TF.TF_ETC2_RGB) == "TF_ETC2_RGB"


def test_choose_transcoder_format(encoder, transcoder):
    ldr = encoder.compress(make_swirl(16, 16), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS)
    hdr = encoder.compress(make_hdr(16, 16), format=BTF.cUASTC_HDR_4x4, quality=100, effort=2, flags=HDR_FLAGS)
    hl = transcoder.open(ldr)
    hh = None
    try:
        hh = transcoder.open(hdr)
        assert transcoder.choose_transcoder_format(hl, "bc7") == TF.TF_BC7_RGBA
        assert transcoder.choose_transcoder_format(hl, "RGBA32") == TF.TF_RGBA32
        assert transcoder.choose_transcoder_format(hl, "ETC2") == TF.TF_ETC2_RGBA
        assert transcoder.choose_transcoder_format(hl, "etc2_rgb") == TF.TF_ETC2_RGB
        assert transcoder.choose_transcoder_format(hh, "RGB_HALF") == TF.TF_RGB_HALF
        assert transcoder.choose_transcoder_format(hh, "RGBA_HALF") == TF.TF_RGBA_HALF
        assert transcoder.choose_transcoder_format(hh, "ASTC") == TF.TF_ASTC_HDR_4X4_RGBA
        with pytest.raises(ValueError):
            transcoder.choose_transcoder_format(hl, "NOT_A_FORMAT")
        with pytest.raises(ValueError):
            transcoder.choose_transcoder_format(hh, "NOT_A_FORMAT")
        with pytest.raises(ValueError):
            transcoder.choose_transcoder_format(hl, "BC6H")   # HDR format for an LDR file
        with pytest.raises(ValueError):
            transcoder.choose_transcoder_format(hh, "BC7")    # LDR format for an HDR file
        with pytest.raises(ValueError):
            transcoder.transcode(ldr, "bogus")
    finally:
        transcoder.close(hl)
        if hh is not None:
            transcoder.close(hh)


def test_level_transcoded_size(encoder, transcoder):
    # get_level_transcoded_size(): per level (61x37 with mips: odd sizes, down to 1x1) the bytes match the static helper on the level's
    # original size, the units are bytes / bytes per block or pixel (PVRTC1's 8x8 minimum included), and a transcode with exactly that
    # buffer succeeds.
    data = encoder.compress(make_swirl(61, 37, alpha=True), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2,
                            flags=LDR_FLAGS | BasisFlags.GEN_MIPS_CLAMP)
    h = transcoder.open(data)
    try:
        assert transcoder.get_levels(h) > 1
        for level in range(transcoder.get_levels(h)):
            ow, oh = transcoder.get_level_orig_width(h, level), transcoder.get_level_orig_height(h, level)
            for tfmt in (TF.TF_RGBA32, TF.TF_RGB565, TF.TF_BC7_RGBA, TF.TF_ASTC_LDR_4X4_RGBA, TF.TF_PVRTC1_4_RGBA, TF.TF_ETC2_RGBA):
                size_in_bytes, size_in_units = transcoder.get_level_transcoded_size(h, tfmt, level)
                assert size_in_bytes == transcoder.basis_compute_transcoded_image_size_in_bytes(tfmt, ow, oh)
                assert size_in_units == size_in_bytes // transcoder.basis_get_bytes_per_block_or_pixel(tfmt)
                if tfmt != TF.TF_PVRTC1_4_RGBA:  # PVRTC1 needs power of 2 dimensions
                    assert len(transcoder.transcode_tfmt_handle(h, tfmt, level)) == size_in_bytes
        with pytest.raises(ValueError):   # a caller error, caught before the library is called
            transcoder.get_level_transcoded_size(h, TF.TF_RGBA32, transcoder.get_levels(h))
    finally:
        transcoder.close(h)
