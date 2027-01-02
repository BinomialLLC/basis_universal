# The public API surface: the exception hierarchy, keyword-only compress() options, and no raw pointer/handle functions on Transcoder.
import struct

import pytest

import basisu_py
from basisu_py import BasisuError, BasisuEncodeError, BasisuTranscodeError, Transcoder
from basisu_py.constants import BasisFlags, BasisTexFormat as BTF, TranscoderTextureFormat as TF
from tests.helpers import make_swirl, LDR_FLAGS


def test_exception_hierarchy():
    assert issubclass(BasisuError, RuntimeError)
    assert issubclass(BasisuEncodeError, BasisuError) and issubclass(BasisuTranscodeError, BasisuError)
    for name in ("BasisuError", "BasisuEncodeError", "BasisuTranscodeError", "__version__", "DDSHandle", "DDSFormat"):
        assert name in basisu_py.__all__ and hasattr(basisu_py, name)


def test_compress_options_are_keyword_only(encoder):
    img = make_swirl(16, 16)
    with pytest.raises(TypeError):
        encoder.compress(img, BTF.cUASTC_LDR_4x4)
    assert encoder.compress(img, format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS)
    # every option after the image is keyword-only, with its default (e.g. ensure_divisible_by_4: off)
    import inspect
    params = inspect.signature(encoder.compress).parameters
    assert all(p.kind == inspect.Parameter.KEYWORD_ONLY for name, p in params.items() if name != "image")
    assert params["ensure_divisible_by_4"].default is None


def test_open_failure_is_a_transcode_error(transcoder):
    with pytest.raises(BasisuTranscodeError):
        transcoder.open(b"definitely not a KTX2 file")
    with pytest.raises(RuntimeError):   # still a RuntimeError for existing callers
        transcoder.open(b"definitely not a KTX2 file")


def test_transcode_failure_is_a_transcode_error(encoder, transcoder):
    # A genuine transcode failure (no caller error): a UASTC LDR 4x4 + Zstd file whose level 0 Zstd frame is corrupt opens, but its
    # level can't be decompressed.
    data = encoder.compress(make_swirl(16, 16), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2,
                            flags=LDR_FLAGS | BasisFlags.KTX2_UASTC_ZSTD)
    ofs = struct.unpack_from("<Q", data, 80)[0]   # level 0's byteOffset (the KTX2 level index)
    assert data[ofs:ofs + 4] == b"\x28\xb5\x2f\xfd"   # the Zstd frame magic
    bad = data[:ofs] + b"\0\0\0\0" + data[ofs + 4:]
    with transcoder.open(bad) as h:
        with pytest.raises(BasisuTranscodeError):
            transcoder.transcode_tfmt_handle(h, TF.TF_RGBA32)
        with pytest.raises(RuntimeError):   # still a RuntimeError for existing callers
            transcoder.decode_rgba_handle(h)


def test_bad_index_is_a_value_error(encoder, transcoder):
    # A caller error (here a level the file doesn't have) is caught in Python before the library is called: ValueError, as for DDS.
    data = encoder.compress(make_swirl(16, 16), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS)
    with transcoder.open(data) as h:
        with pytest.raises(ValueError, match="level 5 is out of range"):
            transcoder.get_level_transcoded_size(h, 0, 5)   # no level 5
        with pytest.raises(ValueError, match="level"):
            transcoder.decode_rgba_handle(h, 1)
        with pytest.raises(TypeError, match="level"):
            transcoder.get_level_orig_width(h, True)


def test_transcoder_has_no_public_raw_functions(transcoder):
    # The raw C API (pointers, raw handles, the backend object) is private: the public methods take KTX2Handles / DDSHandles.
    public = [n for n in dir(transcoder) if not n.startswith("_")]
    assert not [n for n in public if n.startswith("ktx2_") or n.startswith("dds_")], public
    for n in ("backend", "get_version_fn", "alloc", "free", "read_memory", "write_memory"):
        assert n not in public, n
    # the pointer-free format helpers stay public
    assert transcoder.basis_get_block_width(0) > 0


def test_astc_hdr_wxh_names(transcoder):
    """The 12 standard ASTC HDR block sizes: BasisTexFormat.cASTC_HDR_<W>x<H> and TranscoderTextureFormat.TF_ASTC_HDR_<W>X<H>_RGBA have the
    same value (42-53), and the names, lookups and target properties agree on both backends."""
    from tests.helpers import ASTC_HDR_WXH_FORMAT
    for (bw, bh), v in ASTC_HDR_WXH_FORMAT.items():
        assert getattr(BTF, f"cASTC_HDR_{bw}x{bh}") == v
        t = TF(v)
        assert t.name == f"TF_ASTC_HDR_{bw}X{bh}_RGBA" and TF.from_name(f"astc_hdr_{bw}x{bh}_rgba") is t
        assert transcoder.tfmt_name(v) == t.name
        fi = transcoder.format_info(t)
        assert fi.name == t.name and (fi.block_width, fi.block_height) == (bw, bh) and fi.bytes_per_block_or_pixel == 16
        assert fi.is_compressed and fi.is_hdr and fi.is_astc
