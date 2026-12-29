# KTX2 argument checks: every caller-supplied value the KTX2 Transcoder methods (and the basis_* helpers, will_deblock(),
# set_job_pool_threads()) pass to the library is checked in Python first: TypeError for a non-int (or bool) argument, ValueError for an
# out of range one or an unsupported target. A Release library would return an error, a Debug library asserts (BASIST_ASSERT_CALLER_ERROR),
# so no test here passes a caller error to the library: the whole file must pass with a Debug native module (BASISU_PY_DEBUG_MODULE=1,
# see README.md). Real library failures (corrupt file data, or NPOT PVRTC1 on older backends without the per-file check) raise BasisuTranscodeError.
#
# The test files (mips, a 2D array, a cubemap, a cubemap array, ETC1S, UASTC HDR 4x4, a non-power of 2 size) are built with each
# backend's Encoder; the arrays and cubemaps with the low-level params API (tests/test_mips.py's Params).
import struct

import numpy as np
import pytest

from basisu_py import BasisuTranscodeError
from basisu_py.constants import BasisFlags, BasisTexFormat as BTF, TranscodeDecodeFlags as DF, TranscoderTextureFormat as TF

from tests.conftest import BACKENDS, get_backend
from tests.helpers import HDR_FLAGS, LDR_FLAGS, make_hdr, make_swirl
from tests.test_mips import Params, backend_of

MIPS = BasisFlags.GEN_MIPS_CLAMP

_files = {}


def _build_multi(encoder, tex_type, num_images, size):
    p = Params(encoder, backend_of(encoder))
    try:
        for i in range(num_images):
            img = make_swirl(size, size, alpha=True)
            img[..., 0] = (img[..., 0].astype(np.int32) + 40 * i) % 256
            assert p.level0(i, img)
        data = p.compress(BTF.cUASTC_LDR_4x4, BasisFlags.KTX2_OUTPUT | BasisFlags.SRGB | MIPS | tex_type)
        assert data is not None
        return data
    finally:
        p.close()


def ktx2_file(encoder, kind):
    """(data, levels, layers, faces) of a test file, built once per encoder backend."""
    key = (encoder.backend_name, kind)
    if key not in _files:
        if kind == "mips":
            data = encoder.compress(make_swirl(32, 16, alpha=True), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS | MIPS)
        elif kind == "array":
            data = _build_multi(encoder, BasisFlags.TEXTURE_TYPE_2D_ARRAY, 3, 16)
        elif kind == "cubemap":
            data = _build_multi(encoder, BasisFlags.TEXTURE_TYPE_CUBEMAP_ARRAY, 6, 16)
        elif kind == "cube_array":
            data = _build_multi(encoder, BasisFlags.TEXTURE_TYPE_CUBEMAP_ARRAY, 12, 8)
        elif kind == "etc1s":
            data = encoder.compress(make_swirl(32, 32, alpha=True), format=BTF.cETC1S, quality=100, effort=2, flags=LDR_FLAGS | MIPS)
        elif kind == "hdr":
            data = encoder.compress(make_hdr(16, 16), format=BTF.cUASTC_HDR_4x4, quality=100, effort=2, flags=HDR_FLAGS | MIPS)
        elif kind == "npot":
            data = encoder.compress(make_swirl(20, 12), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS)
        else:
            raise AssertionError(kind)
        (_, _, _, _, _, layers, faces, levels, _) = struct.unpack_from("<9I", data, 12)
        _files[key] = (data, max(levels, 1), layers, faces)
    return _files[key]


KINDS = ["mips", "array", "cubemap", "cube_array", "etc1s", "hdr"]
EXPECTED_SHAPE = {"mips": (6, 0, 1), "array": (5, 3, 1), "cubemap": (5, 0, 6), "cube_array": (4, 2, 6), "etc1s": (6, 0, 1), "hdr": (5, 0, 1)}


def _decode(tr, kind):
    """The file's own uncompressed target: RGBA32 (LDR) or RGBA_HALF (HDR)."""
    return TF.TF_RGBA_HALF if kind == "hdr" else TF.TF_RGBA32


# Every KTX2 method that takes level/layer/face: name -> call(tr, h, level, layer, face, kind).
LEVEL_METHODS = {
    "get_level_orig_width": lambda tr, h, lv, ly, fc, k: tr.get_level_orig_width(h, lv, ly, fc),
    "get_level_orig_height": lambda tr, h, lv, ly, fc, k: tr.get_level_orig_height(h, lv, ly, fc),
    "get_level_actual_width": lambda tr, h, lv, ly, fc, k: tr.get_level_actual_width(h, lv, ly, fc),
    "get_level_actual_height": lambda tr, h, lv, ly, fc, k: tr.get_level_actual_height(h, lv, ly, fc),
    "get_level_num_blocks_x": lambda tr, h, lv, ly, fc, k: tr.get_level_num_blocks_x(h, lv, ly, fc),
    "get_level_num_blocks_y": lambda tr, h, lv, ly, fc, k: tr.get_level_num_blocks_y(h, lv, ly, fc),
    "get_level_total_blocks": lambda tr, h, lv, ly, fc, k: tr.get_level_total_blocks(h, lv, ly, fc),
    "get_level_alpha_flag": lambda tr, h, lv, ly, fc, k: tr.get_level_alpha_flag(h, lv, ly, fc),
    "get_level_iframe_flag": lambda tr, h, lv, ly, fc, k: tr.get_level_iframe_flag(h, lv, ly, fc),
    "get_level_transcoded_size": lambda tr, h, lv, ly, fc, k: tr.get_level_transcoded_size(h, _decode(tr, k), lv, ly, fc),
    "transcode_tfmt_handle": lambda tr, h, lv, ly, fc, k: tr.transcode_tfmt_handle(h, _decode(tr, k), lv, ly, fc),
    "transcode_handle": lambda tr, h, lv, ly, fc, k: tr.transcode_handle(h, "RGBA_HALF" if k == "hdr" else "RGBA32", lv, ly, fc),
    "decode_rgba_handle": lambda tr, h, lv, ly, fc, k: (tr.decode_rgba_hdr_handle(h, lv, ly, fc) if k == "hdr" else
                                                        tr.decode_rgba_handle(h, lv, ly, fc)),
}

# The same through the methods that take file data (they open and close the file themselves).
BYTES_METHODS = {
    "decode_rgba": lambda tr, d, lv, ly, fc, k: (tr.decode_rgba_hdr(d, lv, ly, fc) if k == "hdr" else tr.decode_rgba(d, lv, ly, fc)),
    "transcode_tfmt": lambda tr, d, lv, ly, fc, k: tr.transcode_tfmt(d, _decode(tr, k), level=lv, layer=ly, face=fc),
    "transcode": lambda tr, d, lv, ly, fc, k: tr.transcode(d, "RGBA_HALF" if k == "hdr" else "RGBA32", level=lv, layer=ly, face=fc),
}

BAD_TYPES = [True, False, "0", 0.0, None, 1j]


def _bad_index_cases(levels, layers, faces):
    """(level, layer, face, exception, name in the message) cases."""
    cases = []
    for bad in (levels, levels + 1, -1, 2 ** 32, 2 ** 64):
        cases.append((bad, 0, 0, ValueError, "level"))
    for bad in (max(layers, 1), -1, 2 ** 32):
        cases.append((0, bad, 0, ValueError, "layer"))
    for bad in (faces, 6, -1, 2 ** 32):
        if bad != faces - 1 and not (0 <= bad < faces):
            cases.append((0, 0, bad, ValueError, "face"))
    for bad in BAD_TYPES:
        cases.append((bad, 0, 0, TypeError, "level"))
        cases.append((0, bad, 0, TypeError, "layer"))
        cases.append((0, 0, bad, TypeError, "face"))
    return cases


# ---------------------------------------------------------------------------------------------------------------------------------------
# Valid calls still work, for every image of every file
# ---------------------------------------------------------------------------------------------------------------------------------------
@pytest.mark.parametrize("kind", KINDS)
def test_valid_calls_every_image(encoder, transcoder, kind):
    data, levels, layers, faces = ktx2_file(encoder, kind)
    assert (levels, layers, faces) == EXPECTED_SHAPE[kind]
    with transcoder.open(data) as h:
        assert (transcoder.get_levels(h), transcoder.get_layers(h), transcoder.get_faces(h)) == (levels, layers, faces)
        w0, h0 = transcoder.get_width(h), transcoder.get_height(h)
        t = _decode(transcoder, kind)
        for lv in range(levels):
            for ly in range(max(layers, 1)):
                for fc in range(faces):
                    ow, oh = transcoder.get_level_orig_width(h, lv, ly, fc), transcoder.get_level_orig_height(h, lv, ly, fc)
                    assert (ow, oh) == (max(w0 >> lv, 1), max(h0 >> lv, 1))
                    assert transcoder.get_level_actual_width(h, lv, ly, fc) >= ow
                    assert transcoder.get_level_actual_height(h, lv, ly, fc) >= oh
                    bx, by = transcoder.get_level_num_blocks_x(h, lv, ly, fc), transcoder.get_level_num_blocks_y(h, lv, ly, fc)
                    assert transcoder.get_level_total_blocks(h, lv, ly, fc) == bx * by
                    assert isinstance(transcoder.get_level_alpha_flag(h, lv, ly, fc), bool)
                    assert isinstance(transcoder.get_level_iframe_flag(h, lv, ly, fc), bool)
                    size, units = transcoder.get_level_transcoded_size(h, t, lv, ly, fc)
                    assert len(transcoder.transcode_tfmt_handle(h, t, lv, ly, fc)) == size
                    px = (transcoder.decode_rgba_hdr_handle(h, lv, ly, fc) if kind == "hdr" else transcoder.decode_rgba_handle(h, lv, ly, fc))
                    assert px.shape == (oh, ow, 4)
        # numpy integers are ints too
        lv, ly, fc = np.int64(levels - 1), np.uint8(max(layers, 1) - 1), np.int32(faces - 1)
        assert transcoder.get_level_orig_width(h, lv, ly, fc) == max(w0 >> (levels - 1), 1)
        assert len(transcoder.transcode_tfmt_handle(h, np.int16(t), lv, ly, fc, decode_flags=np.uint32(0), channel0=np.int8(-1)))


# ---------------------------------------------------------------------------------------------------------------------------------------
# Bad level / layer / face, on every method
# ---------------------------------------------------------------------------------------------------------------------------------------
@pytest.mark.parametrize("kind", KINDS)
@pytest.mark.parametrize("method", list(LEVEL_METHODS))
def test_bad_indices_handle_methods(encoder, transcoder, kind, method):
    data, levels, layers, faces = ktx2_file(encoder, kind)
    call = LEVEL_METHODS[method]
    with transcoder.open(data) as h:
        for lv, ly, fc, exc, name in _bad_index_cases(levels, layers, faces):
            with pytest.raises(exc, match=name):
                call(transcoder, h, lv, ly, fc, kind)
        # The last valid image still works after all that
        call(transcoder, h, levels - 1, max(layers, 1) - 1, faces - 1, kind)


@pytest.mark.parametrize("kind", ["mips", "cube_array", "hdr"])
@pytest.mark.parametrize("method", list(BYTES_METHODS))
def test_bad_indices_bytes_methods(encoder, transcoder, kind, method):
    data, levels, layers, faces = ktx2_file(encoder, kind)
    call = BYTES_METHODS[method]
    open_before = len(transcoder._live)
    for lv, ly, fc, exc, name in _bad_index_cases(levels, layers, faces):
        with pytest.raises(exc, match=name):
            call(transcoder, data, lv, ly, fc, kind)
    assert len(transcoder._live) == open_before   # every file was closed again
    assert call(transcoder, data, levels - 1, max(layers, 1) - 1, faces - 1, kind) is not None


def test_handle_is_checked_first(encoder, transcoder):
    data = ktx2_file(encoder, "mips")[0]
    h = transcoder.open(data)
    transcoder.close(h)
    with pytest.raises(ValueError, match="closed"):
        transcoder.get_level_orig_width(h, 99)
    with pytest.raises(ValueError, match="closed"):
        transcoder.transcode_tfmt_handle(h, -1, level=99)
    with pytest.raises(TypeError, match="KTX2Handle"):
        transcoder.get_level_orig_width(object(), 0)


# ---------------------------------------------------------------------------------------------------------------------------------------
# tfmt: range, type, and support for the file
# ---------------------------------------------------------------------------------------------------------------------------------------
BAD_TFMTS = [(-1, ValueError), (TF.TOTAL, ValueError), (2 ** 32, ValueError), (True, TypeError), ("TF_BC7_RGBA", TypeError),
             (7.0, TypeError), (None, TypeError)]


@pytest.mark.parametrize("kind", ["mips", "etc1s", "hdr"])
def test_bad_tfmt(encoder, transcoder, kind):
    data = ktx2_file(encoder, kind)[0]
    with transcoder.open(data) as h:
        for bad, exc in BAD_TFMTS:
            with pytest.raises(exc, match="tfmt"):
                transcoder.get_level_transcoded_size(h, bad)
            with pytest.raises(exc, match="tfmt"):
                transcoder.transcode_tfmt_handle(h, bad)
            with pytest.raises(exc, match="tfmt"):
                transcoder.will_deblock(h, bad)
            with pytest.raises(exc, match="tfmt"):
                transcoder.basis_will_deblock(bad, BTF.cXUASTC_LDR_6x6)
    with pytest.raises(ValueError, match="tfmt"):
        transcoder.transcode_tfmt(data, -1)


@pytest.mark.parametrize("kind", ["mips", "etc1s", "hdr"])
def test_unsupported_tfmt(encoder, transcoder, kind):
    data = ktx2_file(encoder, kind)[0]
    unsupported = [TF.TF_BC7_RGBA, TF.TF_RGBA32, TF.TF_ETC1_RGB] if kind == "hdr" else [TF.TF_BC6H, TF.TF_RGBA_HALF, TF.TF_ASTC_HDR_4X4_RGBA]
    # ASTC HDR 5x4-12x12: only the copy targets of the standard ASTC HDR KTX2 files of the same block size (UASTC LDR/HDR 4x4, ETC1S: never)
    unsupported += [TF.TF_ASTC_HDR_5X4_RGBA, TF.TF_ASTC_HDR_12X12_RGBA]
    if kind != "hdr":
        unsupported.append(TF.TF_ASTC_LDR_6X6_RGBA)   # an ASTC block size the file doesn't have
    with transcoder.open(data) as h:
        btf = transcoder.get_basis_tex_format(h)
        for t in unsupported:
            assert not transcoder.basis_is_format_supported(t, btf)
            with pytest.raises(ValueError, match="can't be transcoded to " + transcoder.tfmt_name(t)):
                transcoder.transcode_tfmt_handle(h, t)
            # The size query doesn't check support (as get_dds_level_transcoded_size())
            assert transcoder.get_level_transcoded_size(h, t)[0] > 0
        with pytest.raises(ValueError, match="supported: "):
            transcoder.transcode_tfmt_handle(h, unsupported[0])
        if kind == "hdr":
            with pytest.raises(ValueError, match="decode_rgba_hdr_handle"):
                transcoder.decode_rgba_handle(h)
            with pytest.raises(ValueError, match="HDR target"):
                transcoder.transcode_tfmt_handle(h, TF.TF_RGBA32)
        else:
            with pytest.raises(ValueError, match="decode_rgba_handle"):
                transcoder.decode_rgba_hdr_handle(h)
    with pytest.raises(ValueError, match="can't be transcoded"):
        transcoder.transcode_tfmt(data, unsupported[0])
    if kind == "hdr":
        with pytest.raises(ValueError):
            transcoder.decode_rgba(data)
    else:
        with pytest.raises(ValueError):
            transcoder.decode_rgba_hdr(data)


def test_supported_tfmts_all_work(encoder, transcoder):
    # Every target the library reports as supported for a power of 2 UASTC LDR 4x4 file transcodes (the support check doesn't reject them)
    data = ktx2_file(encoder, "mips")[0]
    with transcoder.open(data) as h:
        btf = transcoder.get_basis_tex_format(h)
        n = 0
        for t in range(TF.TOTAL):
            if transcoder.basis_is_format_supported(t, btf):
                assert len(transcoder.transcode_tfmt_handle(h, t, level=1)) == transcoder.get_level_transcoded_size(h, t, 1)[0]
                n += 1
        assert n >= 10


# ---------------------------------------------------------------------------------------------------------------------------------------
# decode_flags, channel0 / channel1, family
# ---------------------------------------------------------------------------------------------------------------------------------------
@pytest.mark.parametrize("kind", ["mips", "etc1s", "hdr"])
def test_bad_decode_flags(encoder, transcoder, kind):
    data = ktx2_file(encoder, kind)[0]
    t = _decode(transcoder, kind)
    with transcoder.open(data) as h:
        for bad, exc in [(-1, ValueError), (2 ** 32, ValueError), (True, TypeError), ("0", TypeError), (1.0, TypeError), (None, TypeError)]:
            with pytest.raises(exc, match="decode_flags"):
                transcoder.transcode_tfmt_handle(h, t, decode_flags=bad)
            with pytest.raises(exc, match="decode_flags"):
                transcoder.transcode_handle(h, "RGBA_HALF" if kind == "hdr" else "RGBA32", decode_flags=bad)
            with pytest.raises(exc, match="decode_flags"):
                transcoder.will_deblock(h, t, bad)
            with pytest.raises(exc, match="decode_flags"):
                transcoder.basis_will_deblock(TF.TF_ASTC_LDR_4X4_RGBA, BTF.cXUASTC_LDR_6x6, bad)
        # Valid flags still work (HIGH_QUALITY; 0xFFFFFFFF minus the bits that change the output layout or fail by design is not a
        # caller error either, but isn't meaningful: just the documented bits here)
        assert transcoder.transcode_tfmt_handle(h, t, decode_flags=DF.HIGH_QUALITY)


@pytest.mark.parametrize("kind", ["mips", "array", "etc1s"])
def test_bad_channels(encoder, transcoder, kind):
    data = ktx2_file(encoder, kind)[0]
    with transcoder.open(data) as h:
        for t in (TF.TF_BC4_R, TF.TF_BC5_RG, TF.TF_ETC2_EAC_R11, TF.TF_ETC2_EAC_RG11, TF.TF_RGBA32):
            for name in ("channel0", "channel1"):
                for bad, exc in [(4, ValueError), (-2, ValueError), (2 ** 31, ValueError), (True, TypeError), ("r", TypeError),
                                 (0.0, TypeError), (None, TypeError)]:
                    with pytest.raises(exc, match=name):
                        transcoder.transcode_tfmt_handle(h, t, **{name: bad})
                    with pytest.raises(exc, match=name):
                        transcoder.transcode_tfmt(data, t, **{name: bad})
        # Valid channels: each source channel picks a different plane (the swirl has 4 different channels)
        planes = [transcoder.transcode_tfmt_handle(h, TF.TF_BC4_R, channel0=c) for c in range(4)]
        assert transcoder.transcode_tfmt_handle(h, TF.TF_BC4_R, channel0=-1) == transcoder.transcode_tfmt_handle(h, TF.TF_BC4_R)
        assert len(set(planes)) == 4   # every codec honours channel0 (ETC1S since basisu v3.0)
        assert transcoder.transcode_handle(h, "BC5", channel0=3, channel1=0)[0]


def test_bad_family(encoder, transcoder):
    data = ktx2_file(encoder, "mips")[0]
    with transcoder.open(data) as h:
        for bad in (TF.TF_BC7_RGBA, None, b"BC7"):
            with pytest.raises(TypeError, match="family"):
                transcoder.transcode_handle(h, bad)
            with pytest.raises(TypeError, match="family"):
                transcoder.choose_transcoder_format(h, bad)
        with pytest.raises(ValueError):
            transcoder.transcode_handle(h, "BC99")


# ---------------------------------------------------------------------------------------------------------------------------------------
# Failures that stay BasisuTranscodeError (left to the library: no caller error)
# ---------------------------------------------------------------------------------------------------------------------------------------
def corrupt_zstd_level0(data):
    """A UASTC LDR 4x4 + Zstd KTX2 file with level 0's Zstd frame header zeroed: it opens, but the level can't be decompressed."""
    sc = struct.unpack_from("<I", data, 44)[0]
    assert sc == 2, sc   # KTX2 supercompressionScheme 2 = Zstandard
    ofs = struct.unpack_from("<Q", data, 80)[0]
    assert data[ofs:ofs + 4] == b"\x28\xb5\x2f\xfd"   # the Zstd frame magic
    bad = bytearray(data)
    bad[ofs:ofs + 4] = b"\0\0\0\0"
    return bytes(bad)


def test_corrupt_level_data_is_a_transcode_error(encoder, transcoder):
    data = encoder.compress(make_swirl(32, 32), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS | BasisFlags.KTX2_UASTC_ZSTD)
    bad = corrupt_zstd_level0(data)
    with transcoder.open(bad) as h:
        assert transcoder.get_level_transcoded_size(h, TF.TF_RGBA32) == (32 * 32 * 4, 32 * 32)
        for t in (TF.TF_RGBA32, TF.TF_BC7_RGBA):
            with pytest.raises(BasisuTranscodeError):
                transcoder.transcode_tfmt_handle(h, t)
        with pytest.raises(BasisuTranscodeError):
            transcoder.decode_rgba_handle(h)
    with pytest.raises(BasisuTranscodeError):
        transcoder.decode_rgba(bad)
    assert transcoder.decode_rgba(data).shape == (32, 32, 4)


def test_pvrtc1_npot_is_rejected(encoder, transcoder):
    # PVRTC1 at a non-power of 2 size (20x12 UASTC LDR 4x4): ktx2_transcoder::is_transcode_format_supported() rejects it up front
    # so Python raises ValueError with a power-of-2 hint (older backends without the per-file check leave it to the library as
    # BasisuTranscodeError); the size query still answers.
    data = ktx2_file(encoder, "npot")[0]
    with transcoder.open(data) as h:
        has_per_file = transcoder._ktx2_file_supports_fn() is not None
        for t in (TF.TF_PVRTC1_4_RGB, TF.TF_PVRTC1_4_RGBA):
            assert transcoder.get_level_transcoded_size(h, t)[0] > 0
            if has_per_file:
                assert not transcoder.is_format_supported(h, t)
                assert t not in transcoder.get_supported_formats(h)
                with pytest.raises(ValueError, match="power of 2"):
                    transcoder.transcode_tfmt_handle(h, t)
            else:
                with pytest.raises(BasisuTranscodeError):
                    transcoder.transcode_tfmt_handle(h, t)
        assert transcoder.transcode_tfmt_handle(h, TF.TF_BC7_RGBA)
    pot = ktx2_file(encoder, "mips")[0]
    with transcoder.open(pot) as h:   # 32x16: power of 2
        assert transcoder.is_format_supported(h, TF.TF_PVRTC1_4_RGBA)
        assert transcoder.transcode_tfmt_handle(h, TF.TF_PVRTC1_4_RGBA)


def test_pvrtc1_hint_omitted_when_file_unsupported(encoder, transcoder, monkeypatch):
    # On a ZSTD=0 backend, ktx2_transcoder::is_transcode_format_supported() rejects every target (including RGBA32) for a
    # Zstd-supercompressed PoT file; _ktx2_require_format() must not emit a misleading "power of 2 dimensions" hint in that case.
    pot = ktx2_file(encoder, "mips")[0]
    with transcoder.open(pot) as h:
        monkeypatch.setattr(transcoder, "_ktx2_supports", lambda _h, _t: False)
        with pytest.raises(ValueError) as exc:
            transcoder.transcode_tfmt_handle(h, TF.TF_PVRTC1_4_RGBA)
        assert "power of 2" not in str(exc.value).lower()
        assert "supported: none" in str(exc.value)


# ---------------------------------------------------------------------------------------------------------------------------------------
# The basis_* helpers, transcoder_format_is_compiled_in(), set_job_pool_threads(), get_key_value()
# ---------------------------------------------------------------------------------------------------------------------------------------
TFMT_HELPERS = ["basis_get_bytes_per_block_or_pixel", "basis_transcoder_format_has_alpha", "basis_transcoder_format_is_hdr",
                "basis_transcoder_format_is_ldr", "basis_transcoder_texture_format_is_astc", "basis_transcoder_format_is_uncompressed",
                "basis_get_uncompressed_bytes_per_pixel", "basis_get_block_width", "basis_get_block_height"]
BTF_HELPERS = ["basis_tex_format_is_xuastc_ldr", "basis_tex_format_is_astc_ldr", "basis_tex_format_is_xubc7",
               "basis_tex_format_get_block_width", "basis_tex_format_get_block_height", "basis_tex_format_is_hdr", "basis_tex_format_is_ldr",
               "basis_get_transcoder_texture_format_from_basis_tex_format"]


def test_basis_helpers_checked(transcoder):
    for name in TFMT_HELPERS:
        fn = getattr(transcoder, name)
        assert fn.__name__ == name
        for t in range(TF.TOTAL):
            fn(t)
        for bad, exc in [(-1, ValueError), (TF.TOTAL, ValueError), (True, TypeError), ("x", TypeError), (1.0, TypeError)]:
            with pytest.raises(exc, match="tfmt"):
                fn(bad)
        with pytest.raises(TypeError):
            fn()
        with pytest.raises(TypeError):
            fn(0, 0)
    for name in BTF_HELPERS:
        fn = getattr(transcoder, name)
        for b in range(BTF.cASTC_HDR_12x12 + 1):
            fn(b)
        for bad, exc in [(-1, ValueError), (BTF.cASTC_HDR_12x12 + 1, ValueError), (False, TypeError), ("x", TypeError)]:
            with pytest.raises(exc, match="basis_tex_fmt"):
                fn(bad)
    assert transcoder.basis_get_block_width(TF.TF_ASTC_LDR_8X6_RGBA) == 8
    assert transcoder.basis_tex_format_get_block_height(BTF.cXUASTC_LDR_8x6) == 6
    assert transcoder.basis_is_format_supported(TF.TF_BC7_RGBA, BTF.cUASTC_LDR_4x4)
    for args, exc, name in [((TF.TOTAL, 0), ValueError, "tfmt"), ((0, BTF.cASTC_HDR_12x12 + 1), ValueError, "basis_tex_fmt"), ((True, 0), TypeError, "tfmt")]:
        with pytest.raises(exc, match=name):
            transcoder.basis_is_format_supported(*args)
    assert transcoder.basis_compute_transcoded_image_size_in_bytes(TF.TF_RGBA32, 3, 5) == 60
    for args, exc, name in [((TF.TF_RGBA32, 0, 5), ValueError, "orig_width"), ((TF.TF_RGBA32, 5, 0), ValueError, "orig_height"),
                            ((TF.TF_RGBA32, 2 ** 32, 1), ValueError, "orig_width"), ((TF.TOTAL, 4, 4), ValueError, "tfmt"),
                            ((TF.TF_RGBA32, 4.0, 4), TypeError, "orig_width")]:
        with pytest.raises(exc, match=name):
            transcoder.basis_compute_transcoded_image_size_in_bytes(*args)
    for bad, exc in [(-1, ValueError), (BTF.cASTC_HDR_12x12 + 1, ValueError), (True, TypeError)]:
        with pytest.raises(exc, match="basis_tex_fmt"):
            transcoder.basis_will_deblock(TF.TF_ASTC_LDR_4X4_RGBA, bad)


def test_transcoder_format_is_compiled_in_never_raises(transcoder):
    if transcoder.transcoder_format_is_compiled_in(TF.TF_RGBA32) is None:
        pytest.skip("backend predates the query")
    for bad in (-1, TF.TOTAL, 2 ** 40, True, "TF_RGBA32", None, 1.0):
        assert transcoder.transcoder_format_is_compiled_in(bad) is False


def test_set_job_pool_threads_caller_errors(transcoder, monkeypatch):
    assert transcoder.get_job_pool_threads() == 0
    real = getattr(transcoder._backend, "set_job_pool_threads", None)
    calls = []
    if real is not None:   # record what reaches the library: the caller errors below must never get there
        monkeypatch.setattr(transcoder._backend, "set_job_pool_threads", lambda n: (calls.append(n), real(n))[1])
    assert transcoder.set_job_pool_threads(257) is False      # above BT_MAX_JOB_POOL_EXTRA_THREADS: False, never passed to the library
    assert transcoder.set_job_pool_threads(2 ** 40) is False
    for bad in (True, "2", 2.0, None):
        with pytest.raises(TypeError):
            transcoder.set_job_pool_threads(bad)
    with pytest.raises(ValueError):
        transcoder.set_job_pool_threads(-1)
    if not transcoder.is_job_pool_supported():
        assert transcoder.set_job_pool_threads(2) is False    # no pool support: False, never passed to the library
    assert all(n <= 256 for n in calls) and (transcoder.is_job_pool_supported() or all(n == 0 for n in calls)), calls
    assert transcoder.set_job_pool_threads(np.int64(0)) is True
    assert transcoder.get_job_pool_threads() == 0


def test_get_key_value_needs_a_str(encoder, transcoder):
    data = ktx2_file(encoder, "mips")[0]
    with transcoder.open(data) as h:
        for bad in (b"KTXwriter", 1, None):
            with pytest.raises(TypeError, match="key_name"):
                transcoder.get_key_value(h, bad)
        assert transcoder.get_key_value(h, "no such key") is None


# ---------------------------------------------------------------------------------------------------------------------------------------
# Both backends: the same exception and message for the same bad call
# ---------------------------------------------------------------------------------------------------------------------------------------
def test_native_and_wasm_raise_the_same():
    trs = [get_backend("tr", b) for b in BACKENDS]
    enc = get_backend("enc", BACKENDS[0])
    data = ktx2_file(enc, "cube_array")[0]
    calls = [
        lambda tr, h: tr.get_level_orig_width(h, 4),
        lambda tr, h: tr.get_level_orig_width(h, 0, 2),
        lambda tr, h: tr.get_level_orig_width(h, 0, 0, 6),
        lambda tr, h: tr.get_level_iframe_flag(h, True),
        lambda tr, h: tr.get_level_transcoded_size(h, TF.TOTAL),
        lambda tr, h: tr.transcode_tfmt_handle(h, TF.TF_BC6H),
        lambda tr, h: tr.transcode_tfmt_handle(h, TF.TF_BC4_R, channel0=4),
        lambda tr, h: tr.transcode_tfmt_handle(h, TF.TF_BC5_RG, channel1="g"),
        lambda tr, h: tr.transcode_tfmt_handle(h, TF.TF_RGBA32, decode_flags=-1),
        lambda tr, h: tr.decode_rgba_hdr_handle(h),
        lambda tr, h: tr.transcode_handle(h, "BC7", face=-1),
        lambda tr, h: tr.will_deblock(h, -1),
        lambda tr, h: tr.basis_get_block_width(TF.TOTAL),
        lambda tr, h: tr.basis_tex_format_is_hdr(99),
    ]
    handles = [tr.open(data) for tr in trs]
    try:
        for call in calls:
            results = []
            for tr, h in zip(trs, handles):
                try:
                    call(tr, h)
                    results.append(None)
                except Exception as e:  # noqa: BLE001 - compared below
                    results.append((type(e), str(e)))
            assert results[0] is not None and all(r == results[0] for r in results), results
    finally:
        for tr, h in zip(trs, handles):
            tr.close(h)
