# Encoder backend loading: native and WASM load, basic memory ops, version, capability queries, no stdout prints.
import pytest

from basisu_py.codec import Encoder, EncoderBackend
from basisu_py.constants import BasisFlags

from tests.conftest import get_backend, log


def test_encoder_backend_basic_ops(encoder):
    b = encoder._native if encoder._native else encoder._wasm
    assert b is not None

    version = b.get_version()
    assert isinstance(version, int) and version >= 250
    log.info("%s encoder version %d", encoder.backend_name, version)

    ptr = b.alloc(16)
    assert ptr != 0
    b.free(ptr)


def test_encoder_known_flags(encoder):
    known = encoder.get_known_flags()
    assert known is not None, "backend library predates bu_get_known_flags"
    assert known & 0xFFFFFFFF == 0xFFFFFFFF
    assert known & BasisFlags.XUASTC_LDR_NO_MODEL_PRIMING
    assert known & BasisFlags.XUASTC_LDR_NO_STRIPES
    lrdo_bits = BasisFlags.LRDO_LEVEL_MASK << BasisFlags.LRDO_LEVEL_SHIFT
    assert known & lrdo_bits == lrdo_bits
    # bit 41 is NORMAL_MAP, bit 42 XUBC7_EXACT_OPAQUE_ALPHA (in libraries that know them), bits 43-63 are reserved
    assert known >> 43 == 0


def test_encoder_versions_match():
    native = get_backend("enc", "native")
    wasm = get_backend("enc", "wasm")
    assert native._native.get_version() == wasm._wasm.get_version()


@pytest.mark.parametrize("backend_name", ["native", "wasm"])
def test_encoder_load_prints_nothing(backend_name, capfd):
    get_backend("enc", backend_name)  # skip/fail consistently if unavailable
    capfd.readouterr()
    enc = Encoder(backend=EncoderBackend.NATIVE if backend_name == "native" else EncoderBackend.WASM)
    b = enc._native if enc._native else enc._wasm
    b.get_version()
    out, err = capfd.readouterr()
    assert out == "", f"library printed to stdout: {out!r}"
