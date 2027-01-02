# Explicit WASM backend selection works and round trips.
from basisu_py.constants import BasisTexFormat

from tests.conftest import get_backend
from tests.helpers import make_swirl, psnr_rgb, LDR_FLAGS


def test_explicit_wasm_round_trip():
    enc = get_backend("enc", "wasm")
    t = get_backend("tr", "wasm")
    assert enc.backend_name == "WASM" and t.backend_name == "WASM"

    img = make_swirl(64, 64)
    data = enc.compress(img, format=BasisTexFormat.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS)
    rgba = t.decode_rgba(data)
    assert rgba.shape == (64, 64, 4)
    assert psnr_rgb(img, rgba) > 32.0
