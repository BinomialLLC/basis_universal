# End to end HDR: generated mipmap chains, per-level decodes.
import numpy as np
import pytest

from basisu_py.constants import BasisTexFormat as BTF, BasisFlags

from tests.helpers import make_hdr, log2_rgb_error, parse_ktx2_header, HDR_FLAGS


@pytest.mark.parametrize("fmt", [BTF.cUASTC_HDR_4x4, BTF.cASTC_HDR_6x6, BTF.cUASTC_HDR_6x6])
def test_mipmapped_hdr(encoder, transcoder, fmt):
    w, h = 40, 24
    img = make_hdr(w, h)
    data = encoder.compress(img, format=fmt, quality=100, effort=2, flags=HDR_FLAGS | BasisFlags.GEN_MIPS_CLAMP)
    want_levels = int(np.floor(np.log2(max(w, h)))) + 1
    assert parse_ktx2_header(data)["levels"] == want_levels

    handle = transcoder.open(data)
    try:
        assert transcoder.get_levels(handle) == want_levels
        for level in range(want_levels):
            dec = transcoder.decode_rgba_hdr_handle(handle, level)
            assert dec.shape == (max(1, h >> level), max(1, w >> level), 4)
            assert np.all(np.isfinite(dec))
        assert log2_rgb_error(img, transcoder.decode_rgba_hdr_handle(handle, 0)) < 0.2
    finally:
        transcoder.close(handle)
