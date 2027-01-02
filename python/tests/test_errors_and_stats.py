# Error reporting (BasisuEncodeError codes, Transcoder.open() checks) and the quality stats (Encoder.last_stats).
import pytest

from basisu_py.codec import BasisuEncodeError
from basisu_py.constants import BasisTexFormat as BTF, BasisFlags, BasisCompError, BasisStat

from tests.conftest import log, skip_predates
from tests.helpers import make_swirl, make_hdr, psnr_rgb, LDR_FLAGS, HDR_FLAGS


@pytest.mark.parametrize("bad", [b"", b"abc", b"\xabKTX 20\xbb\r\n\x1a\n" + b"\0" * 20, bytes(1000)])
def test_open_invalid_data_raises(transcoder, bad):
    with pytest.raises(RuntimeError):
        transcoder.open(bad)


def test_open_truncated_file_raises(encoder, transcoder):
    data = encoder.compress(make_swirl(32, 32), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS)
    with pytest.raises(RuntimeError):
        transcoder.open(data[:len(data) // 2])


def test_invalid_format_error_code(encoder):
    with pytest.raises(BasisuEncodeError) as ei:
        encoder.compress(make_swirl(16, 16), format=99, quality=90, effort=2, flags=LDR_FLAGS)
    assert ei.value.error_code == BasisCompError.FAILED_INVALID_PARAMETERS
    assert isinstance(ei.value, RuntimeError)
    assert "FAILED_INVALID_PARAMETERS" in str(ei.value)
    # The library's description (None from a library predating bu_get_error_string()) is used in the message
    if ei.value.error_string is not None:
        assert ei.value.error_string.startswith("BU_COMP_ERROR_FAILED_INVALID_PARAMETERS: ")
        assert ei.value.error_string in str(ei.value)


def test_compressor_failure_error_code(encoder):
    # A cubemap array needs 6 faces: one image fails inside the compressor (not an argument check)
    with pytest.raises(BasisuEncodeError) as ei:
        encoder.compress(make_swirl(16, 16), format=BTF.cUASTC_LDR_4x4, quality=90, effort=2,
                         flags=LDR_FLAGS | BasisFlags.TEXTURE_TYPE_CUBEMAP_ARRAY)
    log.info("cubemap with 1 image: %s", ei.value)
    assert ei.value.error_code is not None
    assert ei.value.error_code != BasisCompError.SUCCESS
    assert not ei.value.error_name.startswith("UNKNOWN")
    assert encoder.last_stats is None


def test_error_strings(encoder):
    s = encoder.get_error_string(BasisCompError.FAILED_INVALID_PARAMETERS)
    if s is None:
        skip_predates(encoder.backend_name, "the backend library predates bu_get_error_string()")
    assert s.startswith("BU_COMP_ERROR_FAILED_INVALID_PARAMETERS: ")
    for code in range(BasisCompError.FAILED_INVALID_PARAMETERS + 1):
        assert encoder.get_error_string(code).startswith("BU_COMP_ERROR_" + BasisCompError.name(code) + ": ")
    assert encoder.get_error_string(BasisCompError.FAILED_INVALID_PARAMETERS + 1) == "unknown error"
    assert encoder.get_error_string(0xFFFFFFFF) == "unknown error"


def test_error_names():
    assert BasisCompError.name(0) == "SUCCESS"
    assert BasisCompError.name(12) == "FAILED_INVALID_PARAMETERS"
    assert BasisCompError.name(77) == "UNKNOWN(77)"


@pytest.mark.parametrize("fmt", [BTF.cUASTC_LDR_4x4, BTF.cETC1S, BTF.cXUASTC_LDR_6x6, BTF.cXUBC7])
def test_ldr_stats(encoder, transcoder, fmt):
    img = make_swirl(64, 64)
    data = encoder.compress(img, format=fmt, quality=100, effort=2, flags=LDR_FLAGS | BasisFlags.XUASTC_LDR_FULL_ZSTD)
    s = encoder.last_stats
    assert s is not None
    assert set(s) == {k.lower() for k, v in vars(BasisStat).items() if k.isupper() and k not in ("VALID", "TOTAL")}
    log.info("fmt %d stats: %s", fmt, s)
    assert s["rgb_avg_psnr"] > 20.0
    assert s["luma_709_psnr"] > 20.0
    assert s["bc7_rgb_avg_psnr"] > 20.0
    assert s["psnr_hvs_m_y"] > 0.0
    assert s["hdr_bc6h_psnr"] == 0.0
    # close to the PSNR of our own decode of the same file
    p = psnr_rgb(img, transcoder.decode_rgba(data))
    assert abs(p - s["rgb_avg_psnr"]) < 3.0, (p, s["rgb_avg_psnr"])


def test_hdr_stats(encoder):
    encoder.compress(make_hdr(32, 32), format=BTF.cUASTC_HDR_4x4, quality=100, effort=2, flags=HDR_FLAGS)
    s = encoder.last_stats
    assert s is not None
    assert s["rgb_avg_psnr"] > 0.0
    assert s["hdr_astc_log2_psnr"] > 0.0
    assert s["hdr_bc6h_psnr"] > 0.0


def test_stats_cleared_on_failure(encoder):
    encoder.compress(make_swirl(16, 16), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS)
    assert encoder.last_stats is not None
    with pytest.raises(BasisuEncodeError):
        encoder.compress(make_swirl(16, 16), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS | (1 << 50))
    assert encoder.last_stats is None


@pytest.mark.parametrize("fmt", [BTF.cETC1S, BTF.cXUASTC_LDR_6x6, BTF.cUASTC_LDR_4x4], ids=["etc1s", "xuastc_6x6", "uastc"])
def test_compute_stats_off(encoder, fmt):
    # compute_stats=False skips the stats pass: same output, last_stats None; the next default call has stats again.
    img = make_swirl(64, 64, alpha=True)
    with_stats = encoder.compress(img, format=fmt, quality=80, effort=2, flags=LDR_FLAGS)
    assert encoder.last_stats is not None
    without = encoder.compress(img, format=fmt, quality=80, effort=2, flags=LDR_FLAGS, compute_stats=False)
    assert without == with_stats
    assert encoder.last_stats is None
    encoder.compress(img, format=fmt, quality=80, effort=2, flags=LDR_FLAGS)
    assert encoder.last_stats is not None and encoder.last_stats["rgb_avg_psnr"] > 0
