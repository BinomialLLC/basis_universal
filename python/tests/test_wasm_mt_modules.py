# The multithreaded WASI modules (wasm/basisu_module_mt.wasm, wasm/basisu_transcoder_module_mt.wasm) are committed with the single
# threaded ones but never loaded by basisu_py (they import a shared env::memory and wasi::thread-spawn, which the Python loader doesn't
# provide; the wheels leave them out). So nothing else would notice a stale MT module. These checks prove they were rebuilt from the same
# source as the ST modules Python uses: the same exports, the same library version and known encoder flags, and the transcoder MT module
# knows the newest targets (the standard ASTC HDR 5x4-12x12 copy targets 42-53, RT-only BC2_RGBA 54, TOTAL 55).
#
# They run each export through the wasmtime command line tool (--invoke, with -W threads=y -S threads=y), because wasmtime-py can't
# define a shared memory import here. That needs a wasmtime that still supports wasi-threads (-S threads): pinned to wasmtime 39 (verified
# 39.0.0 and 40.0.0-46.0.0; 40-46 also need -W shared-memory=y, which 39 rejects, so it's added by version; versions before 39 are
# untested). wasmtime 47 and later reject -S threads ("the -Sthreads flag is no longer supported"), so the MT modules can't run there.
# The tool is found on PATH, else in ~/tools (~/tools/wasmtime*/wasmtime, or ~/tools/wasmtime: where some build machines keep it); the
# first one that can run wasi-threads wins. Without the MT modules (an installed wheel) they skip. With the MT modules but no wasmtime tool
# that can run them (none found, or only 47+) they skip too, naming the needed version, unless BASISU_PY_REQUIRE_BACKENDS requires wasm:
# then they FAIL (the MT modules would otherwise go unchecked).
import functools
import glob
import os
import re
import shutil
import subprocess

import pytest

import basisu_py

from tests.conftest import required_backends

WASM_DIR = os.path.join(os.path.dirname(os.path.abspath(basisu_py.__file__)), "wasm")

# The pinned wasmtime release for the MT modules (readme_wasi.md), and the first major version without wasi-threads (-S threads).
WASMTIME_PIN = "39.0.0"
FIRST_WASMTIME_WITHOUT_WASI_THREADS = 47


def _wasmtime_candidates():
    w = shutil.which("wasmtime")
    if w:
        yield w
    tools = os.path.join(os.path.expanduser("~"), "tools")
    exe = "wasmtime.exe" if os.name == "nt" else "wasmtime"
    # Several unpacked releases (e.g. ~/tools/wasmtime-v39.0.0-x86_64-linux/): tried in reverse name order.
    for c in sorted(glob.glob(os.path.join(tools, "wasmtime*", exe)), reverse=True) + [os.path.join(tools, exe)]:
        if os.path.isfile(c) and os.access(c, os.X_OK):
            yield c


def _wasmtime_major(exe):
    # "wasmtime 39.0.0 (56b81c98a 2025-11-20)" -> 39; None if it doesn't run or prints something else.
    try:
        r = subprocess.run([exe, "--version"], capture_output=True, text=True, timeout=10)
    except (OSError, subprocess.SubprocessError):
        return None
    m = re.match(r"wasmtime\s+(\d+)\.", r.stdout.strip())
    return int(m.group(1)) if m else None


@functools.lru_cache(maxsize=None)
def _find_wasmtime():
    """Looked up on first use (only when an MT module is here). Returns (path, major version) of the first wasmtime that can run
    wasi-threads (None, None if there's none), and a list of (path, major version or None) of the unusable ones found before it."""
    unusable, seen = [], set()
    for c in _wasmtime_candidates():
        real = os.path.realpath(c)
        if real in seen:
            continue
        seen.add(real)
        major = _wasmtime_major(c)
        if major is not None and major < FIRST_WASMTIME_WITHOUT_WASI_THREADS:
            return (c, major), unusable
        unusable.append((c, major))
    return (None, None), unusable


def _module(name):
    p = os.path.join(WASM_DIR, name)
    if not os.path.isfile(p):
        pytest.skip(f"{name} isn't here (the wheels ship only the single threaded modules)")
    (wasmtime_path, _), unusable = _find_wasmtime()
    if not wasmtime_path:
        need = (f"the MT modules need wasmtime {WASMTIME_PIN} (wasi-threads, -S threads; wasmtime {FIRST_WASMTIME_WITHOUT_WASI_THREADS} "
                "and later dropped it, see readme_wasi.md)")
        if unusable:
            found = ", ".join(f"{path} ({'version ' + str(major) if major is not None else 'unknown version'})" for path, major in unusable)
            reason = f"{name} is here but no wasmtime that can run wasi-threads was found ({found}): {need}; the MT modules weren't checked"
        else:
            reason = (f"{name} is here but no wasmtime command line tool was found (on PATH, ~/tools/wasmtime*/wasmtime or ~/tools/wasmtime): "
                      f"{need}; the MT modules weren't checked")
        if "wasm" in required_backends():
            pytest.fail(f"{reason} (BASISU_PY_REQUIRE_BACKENDS requires wasm)")
        pytest.skip(reason)
    return p


def _invoke(path, func, *args):
    (wasmtime_path, major), _ = _find_wasmtime()  # _module() already checked it's usable
    # wasmtime 40-46 need shared memory enabled explicitly; 39 doesn't know the option.
    wasm_flags = "threads=y,shared-memory=y" if major >= 40 else "threads=y"
    r = subprocess.run([wasmtime_path, "run", "-W", wasm_flags, "-S", "threads=y", "--invoke", func, path] + [str(a) for a in args],
                       capture_output=True, text=True, timeout=120)
    assert r.returncode == 0, f"{os.path.basename(path)} {func}{args}: rc {r.returncode}: {r.stderr.strip()[-500:]}"
    return int(r.stdout.strip().splitlines()[-1])


def _exports(path):
    wasmtime = pytest.importorskip("wasmtime")
    cfg = wasmtime.Config()
    cfg.wasm_threads = True
    m = wasmtime.Module.from_file(wasmtime.Engine(cfg), path)
    return {e.name for e in m.exports} - {"wasi_thread_start", "memory"}


@pytest.mark.parametrize("kind", ["transcoder", "encoder"])
def test_mt_module_matches_st(kind):
    base = "basisu_transcoder_module" if kind == "transcoder" else "basisu_module"
    mt, st = _module(base + "_mt.wasm"), _module(base + "_st.wasm")
    assert _exports(mt) == _exports(st), "the MT and ST modules export different functions"
    ver = "bt_get_version" if kind == "transcoder" else "bu_get_version"
    assert _invoke(mt, ver) == _invoke(st, ver) == int(round(float(basisu_py.__version__) * 100))
    if kind == "encoder":
        assert _invoke(mt, "bu_get_known_flags") == _invoke(st, "bu_get_known_flags")


def test_mt_transcoder_knows_newest_targets():
    mt = _module("basisu_transcoder_module_mt.wasm")
    # 42-53: the standard ASTC HDR 5x4-12x12 copy targets (compiled in with UASTC HDR support); 54 = BC2_RGBA (RT-encode/image-only, not a container transcode target); 55 = TOTAL: out of range.
    assert [_invoke(mt, "bt_basis_transcoder_format_is_compiled_in", t) for t in (41, 42, 53, 54, 55)] == [1, 1, 1, 0, 0]
    assert [_invoke(mt, "bt_rt_encode_is_format_supported", t) for t in (53, 54, 55)] == [0, 1, 0]
