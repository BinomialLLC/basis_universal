# Transcoder.open() / open_dds() buffer handling, BasisFlags.VERBOSE and the WASM loaders' uint32 results.
#
# open() used to size the native allocation with len(data), while the native write_memory() copies size * itemsize bytes: a 2-D
# or non-byte buffer (a (rows, cols) uint8 array, a uint32 array, an array('I')) overflowed the native heap. open() and open_dds()
# now take any buffer-protocol object and copy its raw bytes (memoryview(x).tobytes(), C order, so a non-contiguous buffer works
# too); the size is the byte count of that copy. Objects without the buffer protocol (str, list, int, None) raise TypeError.
#
# wasmtime returns i32 results as signed, so the WASM loaders mask every uint32_t export's result with & 0xFFFFFFFF.
import inspect
import re
from array import array

import numpy as np
import pytest

from basisu_py.constants import BasisTexFormat as BTF, BasisFlags, TranscoderTextureFormat as TF

from tests.conftest import REPO, missing_env_file
from tests.helpers import make_swirl, LDR_FLAGS


@pytest.fixture
def ktx2(encoder):
    return encoder.compress(make_swirl(32, 32), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS)


def _buffers(data):
    """Every buffer form of data that open() must read as exactly these bytes."""
    out = [
        ("bytes", data),
        ("bytearray", bytearray(data)),
        ("memoryview", memoryview(data)),
        ("memoryview slice", memoryview(b"xx" + data)[2:]),
        ("1-D uint8 array", np.frombuffer(data, np.uint8)),
    ]
    if len(data) % 2 == 0:
        out.append(("2-D uint8 array", np.frombuffer(data, np.uint8).reshape(2, -1)))
        out.append(("2-D uint8 memoryview", memoryview(np.frombuffer(data, np.uint8).reshape(2, -1))))
        # non-contiguous: every other column of a (n, 2) array whose other column is junk
        nc = np.zeros((len(data), 2), np.uint8)
        nc[:, 0] = np.frombuffer(data, np.uint8)
        out.append(("non-contiguous uint8 view", nc[:, 0]))
    if len(data) % 4 == 0:
        out.append(("uint32 array", np.frombuffer(data, np.uint32)))
        out.append(("array('I')", array("I", data)))
        out.append(("uint32 memoryview", memoryview(array("I", data))))
    return out


def _ktx2_padded_to(encoder, mult):
    # A valid file whose length is a multiple of mult, so the uint32 / 2-D forms all apply: try a few sizes.
    for w in range(32, 64, 4):
        data = encoder.compress(make_swirl(w, 32), format=BTF.cUASTC_LDR_4x4, quality=100, effort=2, flags=LDR_FLAGS)
        if len(data) % mult == 0:
            return data, w
    pytest.fail(f"no test file with a length that's a multiple of {mult}")


BAD = [("str", "not bytes"), ("list", [1, 2, 3]), ("int", 123), ("None", None), ("dict", {})]


def test_open_rejects_non_buffers(transcoder):
    for what, bad in BAD:
        with pytest.raises(TypeError, match="bytes-like"):
            transcoder.open(bad)
        # The wrappers that call open() inherit the check
        with pytest.raises(TypeError, match="bytes-like"):
            transcoder.decode_rgba(bad)
        with pytest.raises(TypeError, match="bytes-like"):
            transcoder.transcode_tfmt(bad, TF.TF_RGBA32)
    assert not transcoder._live, "a rejected open() left a live handle"


def test_open_accepts_any_buffer(encoder, transcoder):
    data, w = _ktx2_padded_to(encoder, 4)
    expected = transcoder.decode_rgba(data)
    assert expected.shape == (32, w, 4)
    forms = _buffers(data)
    assert {"uint32 array", "2-D uint8 array", "1-D uint8 array", "non-contiguous uint8 view"} <= {f for f, _ in forms}
    for what, buf in forms:
        with transcoder.open(buf) as h:
            assert transcoder.get_width(h) == w and transcoder.get_height(h) == 32, what
        assert np.array_equal(transcoder.decode_rgba(buf), expected), what
        assert np.array_equal(transcoder.transcode_tfmt(buf, TF.TF_RGBA32), transcoder.transcode_tfmt(data, TF.TF_RGBA32)), what
    assert not transcoder._live


def test_open_dds_accepts_any_buffer(transcoder):
    from tests.test_dds_transcode import build_unc, dds_or_skip
    dds_or_skip(transcoder)
    data = build_unc("A8R8G8B8", 8, 8).data
    assert len(data) % 4 == 0
    with transcoder.open_dds(data) as h:
        expected = transcoder.decode_dds_rgba_handle(h)
    forms = _buffers(data)
    assert {"uint32 array", "2-D uint8 array", "1-D uint8 array", "non-contiguous uint8 view"} <= {f for f, _ in forms}
    for what, buf in forms:
        with transcoder.open_dds(buf) as h:
            assert np.array_equal(transcoder.decode_dds_rgba_handle(h), expected), what
    for what, bad in BAD:
        with pytest.raises(TypeError, match="bytes-like"):
            transcoder.open_dds(bad)
    assert not transcoder._dds_live


def test_open_copies_the_data(transcoder, ktx2):
    # The handle keeps its own copy: changing the caller's bytearray or NumPy array after open() changes nothing.
    expected = transcoder.decode_rgba(ktx2)
    for buf in (bytearray(ktx2), np.frombuffer(ktx2, np.uint8).copy()):
        with transcoder.open(buf) as h:
            buf[:] = b"\0" * len(buf) if isinstance(buf, bytearray) else 0
            assert np.array_equal(transcoder.decode_rgba_handle(h), expected)


def test_verbose_matches_c():
    # BU_COMP_FLAGS_VERBOSE = DEBUG_OUTPUT | PRINT_STATS | PRINT_STATUS (encoder/basisu_wasm_api_common.h)
    assert BasisFlags.VERBOSE == BasisFlags.DEBUG_OUTPUT | BasisFlags.PRINT_STATS | BasisFlags.PRINT_STATUS
    common = REPO / "encoder" / "basisu_wasm_api_common.h"
    if not common.exists():
        missing_env_file("BASISU_PY_REPO_DIR", "not in a source tree (the C headers aren't there)")
    text = common.read_text()
    m = re.search(r"#define\s+BU_COMP_FLAGS_VERBOSE\s+\(([^)]*)\)", text)
    assert m, "BU_COMP_FLAGS_VERBOSE not found"
    names = [s.strip() for s in m.group(1).split("|")]
    value = 0
    for name in names:
        assert name.startswith("BU_COMP_FLAGS_"), name
        value |= getattr(BasisFlags, name[len("BU_COMP_FLAGS_"):])
    assert BasisFlags.VERBOSE == value


# ------------------------------------------------------------------------------------------------------------------------------
# WASM uint32 results
# ------------------------------------------------------------------------------------------------------------------------------
def test_u32_size_of_2_gb(transcoder):
    # A 16384x16384 level as TF_RGBA_HALF is exactly 2^31 bytes: the WASM backend used to return it as -2^31.
    assert transcoder.basis_compute_transcoded_image_size_in_bytes(TF.TF_RGBA_HALF, 16384, 16384) == 1 << 31


def _u32_exports(header):
    lines = header.read_text().splitlines()
    out = set()
    for i, line in enumerate(lines):
        m = re.search(r'BU_WASM_EXPORT\("(\w+)"\)', line)
        if m:
            decl = next(l for l in lines[i + 1:] if l.strip())
            if decl.split()[0] == "uint32_t":
                out.add(m.group(1))
    return out


class _FakeExport:
    def __init__(self, name, log):
        self.name, self.log = name, log

    def __call__(self, store, *args):
        self.log.append(self.name)
        return -1   # what wasmtime returns for a uint32_t 0xFFFFFFFF

    def type(self, store):
        raise AssertionError("not used")


class _FakeExports(dict):
    def __init__(self, log):
        super().__init__()
        self.log = log

    def __contains__(self, name):
        return True

    def __getitem__(self, name):
        return _FakeExport(name, self.log)


@pytest.mark.parametrize("kind,header", [("transcoder", "basisu_wasm_transcoder_api.h"), ("encoder", "basisu_wasm_api.h")])
def test_wasm_loaders_mask_every_u32_export(kind, header):
    pytest.importorskip("wasmtime")
    if kind == "transcoder":
        from basisu_py.wasm.wasm_transcoder import BasisuWasmTranscoder as cls
    else:
        from basisu_py.wasm.wasm_encoder import BasisuWasmEncoder as cls
    # Call every loader method against exports that all return -1, and check each one that returns a uint32_t export's result
    # gives 0xFFFFFFFF. Every uint32_t export the loader uses must be covered.
    path = REPO / "encoder" / header
    if not path.exists():
        missing_env_file("BASISU_PY_REPO_DIR", "not in a source tree (the C headers aren't there)")
    u32 = _u32_exports(path)
    assert u32
    loader = cls.__new__(cls)
    loader.wasm_path = "fake.wasm"
    loader.store = None
    log = []
    loader.exports = _FakeExports(log)
    loader._rt_bad_exports = set()
    loader._dds_bad_exports = set()
    seen = set()
    skip = {"load", "write_bytes", "read_bytes", "write_memory", "read_memory", "get_error_string"}  # memory access, not results
    for name, fn in inspect.getmembers(cls, inspect.isfunction):
        if name.startswith("_") or name in skip:
            continue
        params = [p for p in list(inspect.signature(fn).parameters.values())[1:] if p.default is p.empty and p.kind == p.POSITIONAL_OR_KEYWORD]
        del log[:]
        try:
            result = fn(loader, *([1] * len(params)))
        except Exception:  # noqa: BLE001 - a method needing more than a plain export call
            continue
        if len(log) == 1 and log[0] in u32:
            assert result == 0xFFFFFFFF, (name, log[0], result)
            seen.add(log[0])
    src = inspect.getsource(cls)
    used = {n for n in u32 if f'"{n}"' in src}
    if kind == "encoder":
        used.discard("bu_get_error_string")   # its length result is masked inside get_error_string() (skipped above)
        assert 'f(self.store, error_code, 0, 0) & 0xFFFFFFFF' in src
    assert used - seen == set(), f"uint32_t exports not checked: {sorted(used - seen)}"
