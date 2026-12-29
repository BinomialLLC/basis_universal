#!/usr/bin/env python3
"""
test_installed_wheel.py
Build the basisu_py wheel, install it into a new virtual environment and run the test suite against the installed package (not
the source tree), to catch packaging mistakes: a module, .wasm file or package-data path missing from the wheel.

Usage:
    python3 test_installed_wheel.py <work_dir> [--wheel <file.whl>] [pytest args...]

<work_dir> must not exist. It gets: src/ (a copy of the package sources: the build writes its build/ and .egg-info there, not
into this tree), dist/ (the wheel), venv/ and run/tests/ (a copy of the tests, run from there).
--wheel: test that already built wheel (build_wheel.py, see WHEELS.md) instead of building one from this tree. Run it with the
Python the wheel is for. A native wheel must hold exactly this Python's two native modules; a pure (py3-none-any) one none.

Nothing is downloaded: the wheel is built with the setuptools/wheel already installed (pip --no-build-isolation --no-index),
and the venv uses this interpreter's site-packages (--system-site-packages) for pip, pytest, numpy, Pillow and wasmtime.
The tests run with BASISU_PY_EXPECT_INSTALLED=1 (they fail unless basisu_py comes from the venv's site-packages) and
BASISU_PY_REPO_DIR set to this repository (test_files/, the C headers). Set BASISU_PY_REQUIRE_BACKENDS=native,wasm as usual to
make a missing or outdated backend fail instead of skip.
"""

import os
import shutil
import site
import subprocess
import sys
import sysconfig
import zipfile

PY_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_DIR = os.path.dirname(PY_DIR)

# Package files that must be in the wheel (pyproject.toml's package-data): the .py and .md files, the single threaded WASM modules,
# and the native modules (checked separately)
WHEEL_EXTS = (".py", ".md", "_st.wasm")
NATIVE_EXTS = (".so", ".pyd")
NATIVE_MODULES = ("basisu_python", "basisu_transcoder_python")

# The license files: copies of the repository root's (setuptools only takes license files from the project directory, python/).
# They must be in the wheel's .dist-info and match the root's byte for byte.
LICENSE_FILES = ("LICENSE", "NOTICE", "LICENSES/Apache-2.0.txt", "LICENSES/BSD-3-Clause.txt", "LICENSES/MIT.txt")

# The third-party licenses of the WASM modules' runtime (python/LICENSES_THIRD_PARTY, see its README.md): every file there must be in
# the wheel's .dist-info, and the WASM modules must have been built by the compiler those licenses are for.
THIRD_PARTY_DIR = "LICENSES_THIRD_PARTY"
WASM_PRODUCER = b"clang_21.1.4-wasi-sdk (https://github.com/llvm/llvm-project 222fc11f2b8f25f6a0f4976272ef1bb7bf49521d)"


def run(cmd, **kw):
    print("+ " + " ".join(cmd), flush=True)
    return subprocess.call(cmd, **kw)


def check(rc, what):
    if rc != 0:
        sys.exit(f"FAILED: {what} (exit code {rc})")


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    work = os.path.abspath(sys.argv[1])
    pytest_args = sys.argv[2:]
    given_wheel = None
    if pytest_args[:1] == ["--wheel"]:
        if len(pytest_args) < 2:
            sys.exit(__doc__)
        given_wheel = os.path.abspath(pytest_args[1])
        pytest_args = pytest_args[2:]
    if os.path.exists(work):
        sys.exit(f"{work} already exists")

    src, dist, venv, run_dir = (os.path.join(work, d) for d in ("src", "dist", "venv", "run"))
    ignore = shutil.ignore_patterns("__pycache__", "*.pyc")

    # 1. Build the wheel from a copy of the package sources (or take the given one)
    if given_wheel:
        os.makedirs(dist)
        shutil.copy2(given_wheel, dist)
        wheels = [os.path.basename(given_wheel)]
        pkg_src = os.path.join(PY_DIR, "basisu_py")
    else:
        os.makedirs(src)
        for f in ("pyproject.toml", "setup.py", "README.md", "README_PYPI.md") + LICENSE_FILES:
            os.makedirs(os.path.dirname(os.path.join(src, f)), exist_ok=True)
            shutil.copy2(os.path.join(PY_DIR, f), os.path.join(src, f))
        shutil.copytree(os.path.join(PY_DIR, "basisu_py"), os.path.join(src, "basisu_py"), ignore=ignore)
        shutil.copytree(os.path.join(PY_DIR, THIRD_PARTY_DIR), os.path.join(src, THIRD_PARTY_DIR))
        env = dict(os.environ)
        env.pop("BASISU_PY_BINARY_WHEEL", None)
        check(run([sys.executable, "-m", "pip", "wheel", src, "--no-deps", "--no-build-isolation", "--no-index", "-w", dist], env=env),
              "building the wheel")
        wheels = [f for f in os.listdir(dist) if f.endswith(".whl")]
        if len(wheels) != 1:
            sys.exit(f"FAILED: expected one wheel in {dist}, found {wheels}")
        pkg_src = os.path.join(src, "basisu_py")
    wheel = os.path.join(dist, wheels[0])

    # 2. Every package file must be in the wheel, and the right native modules
    with zipfile.ZipFile(wheel) as z:
        in_wheel = set(z.namelist())
    expected = set()
    for root, _, files in os.walk(pkg_src):
        for f in files:
            if f.endswith(WHEEL_EXTS) and "__pycache__" not in root:
                expected.add("basisu_py/" + os.path.relpath(os.path.join(root, f), pkg_src).replace(os.sep, "/"))
    missing = sorted(expected - in_wheel)
    if missing:
        sys.exit(f"FAILED: {wheels[0]} is missing {missing}")
    if [n for n in in_wheel if n.endswith("_mt.wasm")]:
        sys.exit(f"FAILED: {wheels[0]} has the unused *_mt.wasm modules")
    native = sorted(n for n in in_wheel if n.endswith(NATIVE_EXTS))
    if given_wheel:
        pure = wheels[0].endswith("-py3-none-any.whl")
        if pure:
            want = []
        else:
            sfx = ".pyd" if os.name == "nt" else sysconfig.get_config_var("EXT_SUFFIX")
            want = sorted(f"basisu_py/{m}{sfx}" for m in NATIVE_MODULES)
        if native != want:
            sys.exit(f"FAILED: {wheels[0]}: native modules {native}, expected {want} (is it the wheel for this Python?)")
    else:
        want = sorted("basisu_py/" + f for f in os.listdir(pkg_src) if f.endswith(NATIVE_EXTS))
        if native != want:
            sys.exit(f"FAILED: {wheels[0]}: native modules {native}, expected {want}")
    print(f"{wheels[0]}: {len(in_wheel)} files, all {len(expected)} package files present; native modules: {native or 'none'}",
          flush=True)

    # 2b. The license files: present, and the same as the repository root's
    with zipfile.ZipFile(wheel) as z:
        for f in LICENSE_FILES:
            # .dist-info/licenses/<path> (PEP 639, current tools) or .dist-info/<file name> (older wheel packages flatten them)
            name = [n for n in in_wheel if n.endswith((".dist-info/licenses/" + f, ".dist-info/" + os.path.basename(f)))]
            if len(name) != 1:
                sys.exit(f"FAILED: {wheels[0]} has no .dist-info license file {f}")
            with open(os.path.join(REPO_DIR, f), "rb") as r:
                if z.read(name[0]) != r.read():
                    sys.exit(f"FAILED: python/{f} differs from the repository root's {f}: copy it again")
    print(f"license files present and current: {', '.join(LICENSE_FILES)}", flush=True)

    # 2c. The WASM runtime's third-party licenses: present and current, and matching the compiler that built the WASM modules
    third_party = sorted(os.listdir(os.path.join(PY_DIR, THIRD_PARTY_DIR)))
    with zipfile.ZipFile(wheel) as z:
        for f in third_party:
            name = [n for n in in_wheel if n.endswith((f".dist-info/licenses/{THIRD_PARTY_DIR}/{f}", f".dist-info/{f}"))]
            if len(name) != 1:
                sys.exit(f"FAILED: {wheels[0]} has no .dist-info license file {THIRD_PARTY_DIR}/{f}")
            with open(os.path.join(PY_DIR, THIRD_PARTY_DIR, f), "rb") as r:
                if z.read(name[0]) != r.read():
                    sys.exit(f"FAILED: {wheels[0]}: {THIRD_PARTY_DIR}/{f} differs from python/{THIRD_PARTY_DIR}/{f}")
        for n in sorted(n for n in in_wheel if n.endswith(".wasm")):
            if WASM_PRODUCER not in z.read(n):
                sys.exit(f"FAILED: {n} wasn't built by {WASM_PRODUCER.decode()}: update python/{THIRD_PARTY_DIR} (README.md) and "
                         "WASM_PRODUCER for the WASI SDK it was built with")
    print(f"WASM runtime third-party licenses present and current: {len(third_party)} files", flush=True)

    # 3. Install it into a new venv
    check(run([sys.executable, "-m", "venv", "--system-site-packages", "--without-pip", venv]), "creating the venv")
    vpy = os.path.join(venv, "Scripts", "python.exe") if os.name == "nt" else os.path.join(venv, "bin", "python")
    # If this interpreter is itself a venv (e.g. macOS, where Homebrew's Python doesn't allow pip installs), --system-site-packages
    # only reaches the base interpreter's packages: add this environment's site-packages too, after the test venv's own (so the
    # installed wheel still wins).
    if sys.prefix != sys.base_prefix:
        vsite = subprocess.check_output([vpy, "-c", "import sysconfig; print(sysconfig.get_paths()['purelib'])"], text=True).strip()
        with open(os.path.join(vsite, "_parent_env.pth"), "w") as f:
            f.writelines(d + os.linesep for d in site.getsitepackages())
    check(run([vpy, "-m", "pip", "install", "--no-deps", "--no-index", wheel]), "installing the wheel")

    # 4. Run a copy of the tests (outside the source tree) against the installed package
    shutil.copytree(os.path.join(PY_DIR, "tests"), os.path.join(run_dir, "tests"), ignore=ignore)
    env = dict(os.environ)
    env.pop("PYTHONPATH", None)
    env["BASISU_PY_EXPECT_INSTALLED"] = "1"
    env["BASISU_PY_REPO_DIR"] = REPO_DIR
    check(run([vpy, "-c", "import basisu_py; print('basisu_py imported from', basisu_py.__file__)"], cwd=run_dir, env=env),
          "importing the installed basisu_py")
    # The installed metadata holds the PEP 440 normalized version ("3.00" -> "3.0"), so compare normalized versions.
    check(run([vpy, "-c", "import importlib.metadata as m, basisu_py; v = m.version('basisu'); print('installed distribution basisu', v)\n"
                          "try:\n from packaging.version import Version as N\n"
                          "except ImportError:\n"
                          " def N(s):\n  t = [int(x) for x in s.split('.')]\n  while len(t) > 1 and t[-1] == 0: t.pop()\n  return t\n"
                          "assert N(v) == N(basisu_py.__version__), (v, basisu_py.__version__)"], cwd=run_dir, env=env),
          "the installed distribution's version matching basisu_py.__version__")
    print(f"BASISU_PY_REQUIRE_BACKENDS={env.get('BASISU_PY_REQUIRE_BACKENDS', '')}", flush=True)
    return run([vpy, "-m", "pytest", "tests", "-p", "no:cacheprovider", "-rs"] + pytest_args, cwd=run_dir, env=env)


if __name__ == "__main__":
    sys.exit(main())
