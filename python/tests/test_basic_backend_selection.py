# AUTO backend selection: native first, WASM fallback.
from basisu_py import Encoder, Transcoder

from tests.conftest import required_backends


def test_auto_encoder_selection():
    enc = Encoder()  # AUTO
    assert enc.backend_name in ("NATIVE", "WASM")
    assert (enc._native is not None) == (enc.backend_name == "NATIVE")
    assert (enc._wasm is not None) == (enc.backend_name == "WASM")
    if "native" in required_backends():
        assert enc.backend_name == "NATIVE"


def test_auto_transcoder_selection():
    t = Transcoder()  # AUTO
    assert t.backend_name in ("NATIVE", "WASM")
    if "native" in required_backends():
        assert t.backend_name == "NATIVE"
    assert isinstance(t.get_version(), int)
