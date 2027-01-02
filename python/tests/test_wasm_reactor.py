# The Python WASM modules must be WASI reactors whose C++ global constructors get run.
#
# Loads the low-level WASM encoder and transcoder objects directly (the same single-threaded modules the Encoder/Transcoder
# WASM backends use) and checks: the module exports _initialize and not _start (a reactor, not a command), and its
# bu_init/bt_init didn't print the "C++ global constructors were not run" error. The WASI modules write stderr straight to
# the process's fd 2 (WasiConfig.inherit_stderr), so this needs capfd, not capsys.
from pathlib import Path

import pytest

import basisu_py.wasm

from tests.conftest import required_backends

CTOR_ERROR = "C++ global constructors were not run"

# The installed basisu_py.wasm package directory (the source tree or site-packages: whichever basisu_py is imported from)
WASM_DIR = Path(basisu_py.wasm.__file__).resolve().parent

MODULES = [
    ("encoder", "basisu_module_st.wasm"),
    ("transcoder", "basisu_transcoder_module_st.wasm"),
]


def _load(kind, path):
    if kind == "encoder":
        from basisu_py.wasm.wasm_encoder import BasisuWasmEncoder
        obj = BasisuWasmEncoder(str(path))
    else:
        from basisu_py.wasm.wasm_transcoder import BasisuWasmTranscoder
        obj = BasisuWasmTranscoder(str(path))
    obj.load()
    return obj


@pytest.mark.parametrize("kind,filename", MODULES, ids=[m[0] for m in MODULES])
def test_wasm_module_is_initialized_reactor(kind, filename, capfd):
    path = WASM_DIR / filename
    try:
        if not path.is_file():
            raise FileNotFoundError(f"{path} not found")
        obj = _load(kind, path)
    except Exception as e:  # noqa: BLE001 - reported below
        if "wasm" in required_backends():
            pytest.fail(f"required WASM {kind} module failed to load: {e}")
        pytest.skip(f"WASM {kind} module unavailable: {e}")

    err = capfd.readouterr().err
    problems = []
    if "_initialize" not in obj.exports:
        problems.append("doesn't export _initialize (not a WASI reactor)")
    if "_start" in obj.exports:
        problems.append("exports _start (a WASI command module, not a reactor)")
    if CTOR_ERROR in err:
        problems.append(f"init printed the global constructor error on stderr: {err.strip()!r}")
    assert not problems, f"WASM {kind} module {filename}: " + "; ".join(problems)
