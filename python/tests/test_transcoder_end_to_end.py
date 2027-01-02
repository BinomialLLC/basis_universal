# End to end LDR: generated mipmap chains, per-level queries and decodes.
import numpy as np
import pytest

from basisu_py.constants import BasisTexFormat as BTF, BasisFlags

from tests.helpers import make_swirl, psnr_rgb, parse_ktx2_header, LDR_FLAGS


@pytest.mark.parametrize("fmt,extra", [
    (BTF.cETC1S, 0),
    (BTF.cUASTC_LDR_4x4, 0),
    (BTF.cXUASTC_LDR_6x6, BasisFlags.XUASTC_LDR_FULL_ZSTD),
    (BTF.cXUASTC_LDR_10x5, BasisFlags.XUASTC_LDR_HYBRID),
    (BTF.cXUBC7, 0),
])
def test_mipmapped_ldr(encoder, transcoder, fmt, extra):
    w, h = 64, 40
    img = make_swirl(w, h)
    data = encoder.compress(img, format=fmt, quality=100, effort=2,
                            flags=LDR_FLAGS | BasisFlags.GEN_MIPS_CLAMP | extra)
    want_levels = int(np.floor(np.log2(max(w, h)))) + 1
    assert parse_ktx2_header(data)["levels"] == want_levels

    handle = transcoder.open(data)
    try:
        assert transcoder.get_levels(handle) == want_levels
        assert transcoder.get_faces(handle) == 1
        assert transcoder.get_layers(handle) in (0, 1)
        transcoder.start_transcoding(handle)
        for level in range(want_levels):
            lw, lh = max(1, w >> level), max(1, h >> level)
            assert transcoder.get_level_orig_width(handle, level) == lw
            assert transcoder.get_level_orig_height(handle, level) == lh
            rgba = transcoder.decode_rgba_handle(handle, level)
            assert rgba.shape == (lh, lw, 4)
        top = transcoder.decode_rgba_handle(handle, 0)
        assert psnr_rgb(img, top) > (21.0 if fmt == BTF.cETC1S else 25.0)
    finally:
        transcoder.close(handle)
