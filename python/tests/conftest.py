# pytest configuration for the basisu_py tests.
#
# Run from the "python" directory:  python3 -m pytest tests -rs
#
# Backends: every backend-dependent test runs once per backend (native, wasm). A backend that can't be
# loaded makes its tests SKIP with the reason shown by -rs; list the backends that must be present in
# BASISU_PY_REQUIRE_BACKENDS (e.g. "native,wasm") to make a missing backend FAIL instead. A required backend must also be
# current: a test that would skip because its library predates a feature (skip_predates()) fails for it instead.
# BASISU_KTX2_TEST_FILES (the standard KTX2 test files), BASISU_PY_REPO_DIR (the repository, for tests run outside the source tree) and
# BASISU_EXE (the basisu tool): unset, the tests that need them skip and the summary lists them as NOT RUN; set, a missing file FAILS
# (missing_env_file()).
# BASISU_PY_EXPECT_INSTALLED=1 (set by test_installed_wheel.py): fail unless basisu_py was imported from an installed package
# (site-packages), not from a source tree.
# Demo/diagnostic output goes to the "basisu_py.tests" logger: use --log-cli-level=INFO (or -s) to see it.

import gc
import os
import logging
from pathlib import Path

import pytest

from basisu_py.codec import Encoder, EncoderBackend
from basisu_py.transcoder import Transcoder, TranscoderBackend

log = logging.getLogger("basisu_py.tests")

BACKENDS = ["native", "wasm"]


def required_backends():
    return {s.strip().lower() for s in os.environ.get("BASISU_PY_REQUIRE_BACKENDS", "").split(",") if s.strip()}


def skip_predates(backend_name, reason):
    """Skip a test because backend_name's library predates a feature, or FAIL if that backend is in BASISU_PY_REQUIRE_BACKENDS."""
    if backend_name.lower() in required_backends():
        pytest.fail(f"required backend {backend_name}: {reason}")
    pytest.skip(reason)


# The repository root (test_files/, the C headers); BASISU_PY_REPO_DIR when run outside the source tree (test_installed_wheel.py).
REPO = Path(os.environ.get("BASISU_PY_REPO_DIR") or Path(__file__).resolve().parents[2])

# The variables missing_env_file() takes, and what the tests that skip without them are.
ENV_FILES = {"BASISU_KTX2_TEST_FILES": "the standard KTX2 file tests (about 5,600 tests with both backends; without the files each file list is one test)",
             "BASISU_PY_REPO_DIR": "tests that need the repository's test_files/ or C headers",
             "BASISU_EXE": "the byte comparison with the basisu tool's -rt_encode"}


def missing_env_file(var, reason):
    """A file the environment variable var should lead to is missing: FAIL if var is set, else skip (pytest_terminal_summary() then lists it
    as NOT RUN)."""
    if os.environ.get(var):
        pytest.fail(f"{reason} ({var}={os.environ[var]})")
    pytest.skip(f"{var} isn't set: {reason}")


def pytest_terminal_summary(terminalreporter):
    skipped = [str(r.longrepr[2]) if isinstance(r.longrepr, tuple) else str(r.longrepr) for r in terminalreporter.stats.get("skipped", [])]
    for var, what in ENV_FILES.items():
        n = sum(f"{var} isn't set" in s for s in skipped)
        if n:
            terminalreporter.write_line(f"NOT RUN: {what}: {var} isn't set ({n} skips)")


def pytest_sessionstart(session):
    if os.environ.get("BASISU_PY_EXPECT_INSTALLED", "") not in ("", "0"):
        import basisu_py
        where = os.path.dirname(os.path.abspath(basisu_py.__file__))
        if os.path.basename(os.path.dirname(where)) != "site-packages":
            pytest.exit(f"BASISU_PY_EXPECT_INSTALLED is set but basisu_py was imported from {where}", returncode=4)


_cache = {}


def get_backend(kind, backend):
    """Return a cached Encoder ("enc") or Transcoder ("tr") for backend ("native"/"wasm"), or skip/fail."""
    key = (kind, backend)
    if key not in _cache:
        try:
            if kind == "enc":
                obj = Encoder(backend=EncoderBackend.NATIVE if backend == "native" else EncoderBackend.WASM)
            else:
                obj = Transcoder(backend=TranscoderBackend.NATIVE if backend == "native" else TranscoderBackend.WASM)
            want = "NATIVE" if backend == "native" else "WASM"
            if obj.backend_name != want:
                raise RuntimeError(f"asked for {want}, got {obj.backend_name}")
            _cache[key] = (obj, None)
        except Exception as e:  # noqa: BLE001 - reported below
            _cache[key] = (None, e)
    obj, err = _cache[key]
    if obj is None:
        if backend in required_backends():
            pytest.fail(f"required {kind} backend '{backend}' failed to load: {err}")
        pytest.skip(f"{kind} backend '{backend}' unavailable: {err}")
    return obj


def pytest_sessionfinish(session, exitstatus):
    # Release the cached backends (and their wasmtime objects) while the interpreter is still fully alive: otherwise
    # wasmtime's finalizers run during interpreter shutdown and print "Exception ignored in ... Managed.__del__" tracebacks.
    _cache.clear()
    gc.collect()


@pytest.fixture(params=BACKENDS)
def backend(request):
    return request.param


@pytest.fixture
def encoder(backend):
    return get_backend("enc", backend)


@pytest.fixture
def transcoder(backend):
    return get_backend("tr", backend)
