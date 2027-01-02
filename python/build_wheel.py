#!/usr/bin/env python3
"""
build_wheel.py
Build one basisu wheel: a per-platform native wheel for the Python running this script, or the pure-WASM fallback wheel.
See WHEELS.md for the whole pipeline (platforms, Python versions, testing, publishing).

Usage:
    python build_wheel.py <work_dir> <out_dir> [--pure] [--jobs N] [--macos-target 11.0]

<work_dir> must not exist: it gets a staging copy of the source tree (the CMake build writes the native modules into
python/basisu_py, so building in the real tree would overwrite the committed modules) and the CMake build directory.
The wheel goes into <out_dir> (created if needed).

Native (default): builds basisu_python and basisu_transcoder_python with CMake for this interpreter (pybind11 from this
interpreter, Release), replaces the committed modules in the staging copy with them, and builds the wheel with
BASISU_PY_BINARY_WHEEL=1 (setup.py), which tags it cpXY-cpXY-<platform>. Linux wheels still need "auditwheel repair" (manylinux)
and macOS wheels "delocate-wheel" afterwards: see WHEELS.md.
--pure: no native modules at all: the py3-none-any wheel that runs everywhere on the WASM modules (wasmtime).

Needs, in this interpreter: setuptools, wheel, pip, and for native wheels pybind11. Nothing is downloaded (pip --no-index
--no-build-isolation).
"""

import argparse
import glob
import os
import platform
import shutil
import subprocess
import sys
import sysconfig

PY_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_DIR = os.path.dirname(PY_DIR)

# Top-level entries of the repository the staging copy leaves out (large and not needed to configure or build the Python modules)
SKIP_TOP = {".git", "working_files", "webgl", "test_files", "bin", "contrib", "shader_deblocking_glfw", "shader_deblocking_d3d11", ".claude"}
SKIP_ANY = shutil.ignore_patterns("__pycache__", "*.pyc", "*.egg-info")
NATIVE_MODULES = ("basisu_python", "basisu_transcoder_python")


def run(cmd, **kw):
    print("+ " + " ".join(cmd), flush=True)
    rc = subprocess.call(cmd, **kw)
    if rc != 0:
        sys.exit(f"FAILED (exit code {rc}): {' '.join(cmd)}")


def stage_tree(stage):
    os.makedirs(stage)
    for name in sorted(os.listdir(REPO_DIR)):
        src = os.path.join(REPO_DIR, name)
        if (name in SKIP_TOP) or (os.path.isdir(src) and name.startswith("build")):   # also local CMake build directories
            continue
        if os.path.isdir(src):
            shutil.copytree(src, os.path.join(stage, name), ignore=SKIP_ANY)
        else:
            shutil.copy2(src, os.path.join(stage, name))


def remove_native_modules(pkg):
    for f in glob.glob(os.path.join(pkg, "*.so")) + glob.glob(os.path.join(pkg, "*.pyd")):
        os.remove(f)


def print_toolchain(build):
    # Record in the build log which generator and C++ compiler CMake picked: CMakeCache.txt, and the compiler ID and version from
    # the CMakeFiles/<cmake version>/CMakeCXXCompiler.cmake that configure writes
    info = {}
    with open(os.path.join(build, "CMakeCache.txt"), encoding="utf-8", errors="replace") as f:
        for line in f:
            for key in ("CMAKE_GENERATOR", "CMAKE_GENERATOR_PLATFORM", "CMAKE_GENERATOR_INSTANCE"):
                if line.startswith(key + ":"):
                    info[key] = line.split("=", 1)[1].strip()
    for path in glob.glob(os.path.join(build, "CMakeFiles", "*", "CMakeCXXCompiler.cmake")):
        with open(path, encoding="utf-8", errors="replace") as f:
            for line in f:
                for key in ("CMAKE_CXX_COMPILER_ID", "CMAKE_CXX_COMPILER_VERSION"):
                    if line.startswith(f"set({key} "):
                        info[key] = line[len(f"set({key} "):].strip().rstrip(")").strip('"')
    gen = info.get("CMAKE_GENERATOR", "?")
    if info.get("CMAKE_GENERATOR_PLATFORM"):
        gen += " -A " + info["CMAKE_GENERATOR_PLATFORM"]
    if info.get("CMAKE_GENERATOR_INSTANCE"):
        gen += f" ({info['CMAKE_GENERATOR_INSTANCE']})"
    compiler = f"{info.get('CMAKE_CXX_COMPILER_ID', '?')} {info.get('CMAKE_CXX_COMPILER_VERSION', '?')}"
    print(f"generator: {gen}; C++ compiler: {compiler}", flush=True)


def build_native(stage, jobs, macos_target):
    import pybind11  # noqa: F401 - fail early with a clear error if it's missing
    pybind11_dir = subprocess.check_output([sys.executable, "-m", "pybind11", "--cmakedir"], text=True).strip()
    build = os.path.join(stage, "build_wheel")
    cfg = ["cmake", "-S", stage, "-B", build, "-DBASISU_BUILD_PYTHON=ON", "-DCMAKE_BUILD_TYPE=Release",
           f"-DPYTHON_EXECUTABLE={sys.executable}", f"-Dpybind11_DIR={pybind11_dir}"]
    if sys.platform == "win32":
        # No -G: CMake uses the CMAKE_GENERATOR environment variable if set, else the newest Visual Studio installed. -A <arch> only
        # for Visual Studio generators (Ninja etc. reject -A), and not when CMAKE_GENERATOR_PLATFORM already sets the platform
        # (CMake ignores CMAKE_GENERATOR_PLATFORM unless CMAKE_GENERATOR is set too).
        gen = os.environ.get("CMAKE_GENERATOR", "")
        if (gen == "") or (gen.startswith("Visual Studio") and not os.environ.get("CMAKE_GENERATOR_PLATFORM")):
            win_plat = "ARM64" if sysconfig.get_platform().lower() == "win-arm64" else "x64"
            cfg += ["-A", win_plat]
    if sys.platform == "darwin":
        cfg += [f"-DCMAKE_OSX_DEPLOYMENT_TARGET={macos_target}", "-DCMAKE_OSX_ARCHITECTURES=arm64"]
    if (sys.platform != "win32") and (platform.machine().lower() not in ("x86_64", "amd64", "i386", "i686", "x86")):
        # No floating point contraction (FMA): on ARM64 it changes output bytes, and the native modules must give the same output as
        # the WASM ones (tests/test_wasm_native_match.py etc.). CMakeLists.txt already passes -ffp-contract=off unconditionally on all
        # native GCC/Clang builds; passing it here as well ensures non-x86 wheel builds never drop it even if user flags are overridden.
        cfg += ["-DCMAKE_C_FLAGS=-ffp-contract=off -fno-math-errno", "-DCMAKE_CXX_FLAGS=-ffp-contract=off -fno-math-errno"]
    run(cfg)
    print_toolchain(build)
    run(["cmake", "--build", build, "--config", "Release", "--parallel", str(jobs), "--target"] + list(NATIVE_MODULES))

    pkg = os.path.join(stage, "python", "basisu_py")
    suffix = sysconfig.get_config_var("EXT_SUFFIX")
    found = sorted(os.path.basename(f) for f in glob.glob(os.path.join(pkg, "*.so")) + glob.glob(os.path.join(pkg, "*.pyd")))
    # pybind11 names the module with this interpreter's EXT_SUFFIX (CMakeLists.txt forces .pyd on Windows)
    want = sorted(m + (".pyd" if sys.platform == "win32" else suffix) for m in NATIVE_MODULES)
    if found != want:
        sys.exit(f"FAILED: expected exactly {want} in {pkg}, found {found}")
    print(f"native modules: {', '.join(found)}", flush=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("work_dir")
    ap.add_argument("out_dir")
    ap.add_argument("--pure", action="store_true", help="build the pure-WASM py3-none-any wheel")
    ap.add_argument("--jobs", type=int, default=4, help="parallel compile jobs (default 4)")
    ap.add_argument("--macos-target", default="11.0", help="macOS deployment target (default 11.0)")
    a = ap.parse_args()

    work = os.path.abspath(a.work_dir)
    if os.path.exists(work):
        sys.exit(f"{work} already exists")
    stage = os.path.join(work, "src")
    stage_tree(stage)
    pkg = os.path.join(stage, "python", "basisu_py")
    remove_native_modules(pkg)   # the committed modules are for one Python version: never ship them

    env = dict(os.environ)
    if a.pure:
        env.pop("BASISU_PY_BINARY_WHEEL", None)
    else:
        build_native(stage, a.jobs, a.macos_target)
        env["BASISU_PY_BINARY_WHEEL"] = "1"
        if sys.platform == "darwin":
            env["MACOSX_DEPLOYMENT_TARGET"] = a.macos_target

    os.makedirs(a.out_dir, exist_ok=True)
    before = set(os.listdir(a.out_dir))
    run([sys.executable, "-m", "pip", "wheel", os.path.join(stage, "python"), "--no-deps", "--no-build-isolation", "--no-index",
         "-w", a.out_dir], env=env)
    new = sorted(set(os.listdir(a.out_dir)) - before)
    wheels = [f for f in new if f.endswith(".whl")]
    if len(wheels) != 1:
        sys.exit(f"FAILED: expected one new wheel in {a.out_dir}, found {new}")
    wheel = os.path.join(os.path.abspath(a.out_dir), wheels[0])
    if (not a.pure) and sys.platform == "darwin":
        wheel = fix_macos_tag(wheel, pkg, a.macos_target)
    print(f"WHEEL {wheel}", flush=True)


def fix_macos_tag(wheel, pkg, target):
    # setuptools tags the wheel with the interpreter's macOS version (Homebrew's Python is built for the running macOS), which pip on
    # older macOS versions refuses. Check the modules really target <target> (LC_BUILD_VERSION minos) and link only system
    # libraries, then retag the wheel macosx_<target>_arm64.
    for f in glob.glob(os.path.join(pkg, "*.so")):
        lc = subprocess.check_output(["otool", "-l", f], text=True).split()
        minos = [lc[i + 1] for i, t in enumerate(lc) if t == "minos"]
        if minos != [target]:
            sys.exit(f"FAILED: {f}: minos {minos}, expected [{target!r}]")
        libs = [l.split()[0] for l in subprocess.check_output(["otool", "-L", f], text=True).splitlines()[1:]]
        bad = [l for l in libs if not l.startswith(("/usr/lib/", "/System/"))]
        if bad:
            sys.exit(f"FAILED: {f} links non-system libraries {bad} (use delocate-wheel)")
    tag = "macosx_" + target.replace(".", "_") + "_arm64"
    if wheel.endswith(f"-{tag}.whl"):
        return wheel
    run([sys.executable, "-m", "wheel", "tags", "--platform-tag", tag, "--remove", wheel])
    fixed = [f for f in glob.glob(os.path.join(os.path.dirname(wheel), f"basisu-*-{tag}.whl"))
             if os.path.basename(f).split("-")[2] == os.path.basename(wheel).split("-")[2]]
    if len(fixed) != 1:
        sys.exit(f"FAILED: retagging {wheel} to {tag}: found {fixed}")
    return fixed[0]


if __name__ == "__main__":
    main()
