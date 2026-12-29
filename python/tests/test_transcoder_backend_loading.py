# Transcoder backend loading, and native vs WASM decode agreement on the same file.
import numpy as np
import pytest

from basisu_py.constants import BasisTexFormat as BTF, BasisFlags
from basisu_py.transcoder import Transcoder, TranscoderBackend

from tests.conftest import get_backend
from tests.helpers import make_swirl, LDR_FLAGS


def test_transcoder_basic_ops(transcoder):
    assert isinstance(transcoder.get_version(), int) and transcoder.get_version() > 0
    ptr = transcoder._alloc(64)
    assert ptr != 0
    transcoder._write(ptr, bytes(range(64)))
    assert transcoder._read(ptr, 64) == bytes(range(64))
    transcoder._free(ptr)


@pytest.mark.parametrize("backend_name", ["native", "wasm"])
def test_transcoder_load_prints_nothing(backend_name, capfd):
    get_backend("tr", backend_name)
    capfd.readouterr()
    t = Transcoder(backend=TranscoderBackend.NATIVE if backend_name == "native" else TranscoderBackend.WASM)
    t.get_version()
    out, err = capfd.readouterr()
    assert out == "", f"library printed to stdout: {out!r}"


# Formats whose transcoded RGBA32 output must be bit-identical across backends (no DCT: quality 100).
@pytest.mark.parametrize("fmt,extra", [
    (BTF.cUASTC_LDR_4x4, 0),
    (BTF.cETC1S, 0),
    (BTF.cXUASTC_LDR_6x6, BasisFlags.XUASTC_LDR_FULL_ARITH),
    (BTF.cXUASTC_LDR_8x6, BasisFlags.XUASTC_LDR_HYBRID),
    (BTF.cXUBC7, 0),
])
def test_native_wasm_decode_identical(fmt, extra):
    enc = get_backend("enc", "native")
    tn = get_backend("tr", "native")
    tw = get_backend("tr", "wasm")
    data = enc.compress(make_swirl(80, 48), format=fmt, quality=100, effort=2, flags=LDR_FLAGS | extra)
    a = tn.decode_rgba(data)
    b = tw.decode_rgba(data)
    assert np.array_equal(a, b)
    for family in ("BC7", "ASTC"):
        assert tn.transcode(data, family)[0] == tw.transcode(data, family)[0], family
