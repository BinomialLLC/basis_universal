# Encode, then decode to RGBA8 through the high-level and the handle APIs.
import numpy as np

from basisu_py.constants import BasisTexFormat

from tests.conftest import log
from tests.helpers import make_swirl, psnr_rgb, LDR_FLAGS


def test_decode_rgba(encoder, transcoder):
    img = make_swirl(96, 64)
    data = encoder.compress(img, format=BasisTexFormat.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS)
    assert data[:12] == b"\xabKTX 20\xbb\r\n\x1a\n"

    rgba = transcoder.decode_rgba(data)
    assert rgba.shape == (64, 96, 4) and rgba.dtype == np.uint8
    p = psnr_rgb(img, rgba)
    log.info("UASTC LDR 4x4 decode PSNR %.2f dB", p)
    assert p > 32.0

    h = transcoder.open(data)
    try:
        rgba2 = transcoder.decode_rgba_handle(h)
    finally:
        transcoder.close(h)
    assert np.array_equal(rgba, rgba2)
