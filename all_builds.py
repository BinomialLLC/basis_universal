#!/usr/bin/env python3
"""
Build the native, Python (pybind11), and WASI (single/multi-threaded) targets
in separate build directories. WebGL/Emscripten modules are built separately by
webgl/build.sh.

Usage:
  python3 all_builds.py [options] [-DVAR=VALUE ...]

Options:
  --clean                  Remove existing build directories before building.
  --only LIST              Comma-separated subset of configs to build:
                           build_python, build_wasm_mt, build_wasm_st, build_native
  -j N, --jobs N           Parallel build jobs (default: CPU count).
  --slow                   Serial build (-j1).
  -DVAR=VALUE              Extra CMake cache variable forwarded to every build
                           (overrides config defaults; e.g. -DBASISU_IMAGE_DECODER_WUFFS=OFF,
                           -DBASISU_IMAGE_DECODER_LIBJPEG=ON, -DBASISU_IMAGE_DECODER_LIBJXL=ON,
                           -DCMAKE_BUILD_TYPE=Debug).
                           LIBJPEG/LIBJXL are automatically skipped on WASI builds (unsupported).
  -h, --help               Show this help and exit.

Examples:
  python3 all_builds.py
  python3 all_builds.py -DBASISU_IMAGE_DECODER_LIBJPEG=ON -DBASISU_IMAGE_DECODER_LIBJXL=ON
  python3 all_builds.py --only build_native -DBASISU_IMAGE_DECODER_WUFFS=ON -DBASISU_IMAGE_DECODER_LIBJPEG=ON
  python3 all_builds.py --only build_native,build_wasm_st -DBASISU_IMAGE_DECODER_WUFFS=OFF
"""
import os
import platform
import shutil
import subprocess
import sys

def is_x86_host():
    return platform.machine().lower() in ("x86_64", "amd64", "i386", "i686", "x86")


DEFAULT_SSE_FLAG = "-DBASISU_SSE=1" if is_x86_host() else "-DBASISU_SSE=0"

# -------------------------------------------------------------------
# CONFIGURATION - Easily add new build directories and options.
#   cmake_args: default CMake arguments (user -D flags are appended after these,
#               so user values override defaults).
#   targets:    optional list of specific build targets (empty = build all).
#   is_wasi:    True for WASI cross-builds (checks WASI_SDK_PATH; omits
#               WASI-unsupported decoders like LIBJPEG/LIBJXL).
# -------------------------------------------------------------------
BUILD_CONFIGS = {
    "build_python": {
        "cmake_args": [DEFAULT_SSE_FLAG, "-DBASISU_BUILD_PYTHON=ON"],
        "targets": ["basisu_python", "basisu_transcoder_python"],
        "is_wasi": False,
    },
    "build_wasm_mt": {
        "cmake_args": [
            "-DCMAKE_TOOLCHAIN_FILE=$WASI_SDK_PATH/share/cmake/wasi-sdk-pthread.cmake",
            "-DCMAKE_BUILD_TYPE=Release",
            "-DBASISU_WASM_THREADING=ON",
        ],
        "targets": [],
        "is_wasi": True,
    },
    "build_wasm_st": {
        "cmake_args": [
            "-DCMAKE_TOOLCHAIN_FILE=$WASI_SDK_PATH/share/cmake/wasi-sdk.cmake",
            "-DCMAKE_BUILD_TYPE=Release",
            "-DBASISU_WASM_THREADING=OFF",
        ],
        "targets": [],
        "is_wasi": True,
    },
    "build_native": {
        "cmake_args": [
            DEFAULT_SSE_FLAG,
        ],
        "targets": [],
        "is_wasi": False,
    },
}

# Image decoders that cannot be enabled on WASI (setjmp/longjmp or unsupported target).
WASI_UNSUPPORTED_CMAKE_VARS = {
    "BASISU_IMAGE_DECODER_LIBJPEG",
    "BASISU_IMAGE_DECODER_LIBJXL",
}
# -------------------------------------------------------------------


def log(msg):
    print(f"[INFO] {msg}", flush=True)


def cmake_var_name(flag):
    """Extract VAR name from '-DVAR=VALUE' or '-DVAR:TYPE=VALUE'."""
    body = flag[2:] if flag.startswith("-D") else flag
    name = body.split("=", 1)[0]
    return name.split(":", 1)[0]


def cmake_var_is_truthy(flag):
    """Return True if a -DVAR=VALUE flag enables a CMake boolean option."""
    if "=" not in flag:
        return True
    val = flag.split("=", 1)[1].strip().upper()
    return val not in ("", "0", "OFF", "FALSE", "NO", "N", "IGNORE", "NOTFOUND")


def run(cmd, work_dir):
    """
    Execute a command list inside work_dir, always restoring the original
    working directory even on exceptions.
    """
    original_dir = os.getcwd()
    cmd_str = " ".join(cmd)

    log(f"Preparing to run command:\n  CMD: {cmd_str}\n  IN:  {work_dir}")

    try:
        os.chdir(work_dir)
        log(f"Running command: {cmd_str}")
        subprocess.check_call(cmd)

    except subprocess.CalledProcessError:
        log(f"ERROR: Command failed: {cmd_str}")
        raise

    finally:
        os.chdir(original_dir)


def clean_build_dirs(selected_configs):
    log("Cleaning selected build directories...")
    for build_dir in selected_configs:
        if os.path.isdir(build_dir):
            log(f"Deleting directory: {build_dir}")
            shutil.rmtree(build_dir)
        else:
            log(f"Directory not found, skipping: {build_dir}")
    log("Clean complete.\n")


def create_dir(path):
    if not os.path.isdir(path):
        log(f"Creating directory: {path}")
        os.makedirs(path)
    else:
        log(f"Directory already exists: {path}")


def filter_cmake_args_for_config(build_dir, cfg, extra_cmake_args):
    """
    Combine default config args with user-supplied -D args.
    User args replace any matching default var (or append if new).
    For WASI configs, strip WASI-unsupported decoder flags (e.g. LIBJPEG/LIBJXL).
    """
    args = [os.path.expandvars(a) for a in cfg["cmake_args"]]

    for flag in extra_cmake_args:
        var = cmake_var_name(flag)
        if cfg["is_wasi"] and var in WASI_UNSUPPORTED_CMAKE_VARS and cmake_var_is_truthy(flag):
            log(f"Skipping {flag} for {build_dir} (not supported on WASI)")
            continue
        if build_dir == "build_python" and var in WASI_UNSUPPORTED_CMAKE_VARS and cmake_var_is_truthy(flag):
            log(f"Skipping {flag} for {build_dir} (not needed by Python extension targets)")
            continue
        expanded = os.path.expandvars(flag)
        # Replace matching default -DVAR=... in place so the logged cmake line stays unambiguous.
        args = [a for a in args if cmake_var_name(a) != var]
        args.append(expanded)

    return args


def check_wasi_sdk(build_dir, cmake_args):
    for a in cmake_args:
        if a.startswith("-DCMAKE_TOOLCHAIN_FILE="):
            tc = a.split("=", 1)[1]
            if not os.path.isfile(tc):
                raise RuntimeError(
                    f"{build_dir}: WASI toolchain file not found: {tc!r}. "
                    f"Set WASI_SDK_PATH to your wasi-sdk directory (or use --only build_native)."
                )


def perform_builds(selected_configs, extra_cmake_args, jobs):
    for build_dir in selected_configs:
        cfg = BUILD_CONFIGS[build_dir]
        log(f"Starting build in: {build_dir}")

        cmake_args = filter_cmake_args_for_config(build_dir, cfg, extra_cmake_args)
        if cfg["is_wasi"]:
            check_wasi_sdk(build_dir, cmake_args)

        create_dir(build_dir)

        cmake_cmd = ["cmake"] + cmake_args + [".."]
        log(f"Executing CMake for {build_dir}")
        run(cmake_cmd, work_dir=build_dir)

        # Pass --config for multi-config generators (Visual Studio / Xcode), honoring any
        # -DCMAKE_BUILD_TYPE=... override (single-config generators cleanly ignore --config).
        build_cfg = "Release"
        for a in cmake_args:
            if a.startswith("-DCMAKE_BUILD_TYPE="):
                val = a.split("=", 1)[1].strip()
                if val:
                    build_cfg = val

        build_cmd = ["cmake", "--build", ".", "--config", build_cfg, "--parallel", str(jobs)]
        if cfg["targets"]:
            build_cmd += ["--target"] + cfg["targets"]
        log(f"Building {build_dir} (config={build_cfg}, jobs={jobs})")
        run(build_cmd, work_dir=build_dir)

        log(f"Finished build for {build_dir}\n")


def parse_args(argv):
    clean = False
    only = None
    jobs = os.cpu_count() or 4
    extra_cmake_args = []

    i = 0
    while i < len(argv):
        arg = argv[i]
        if arg in ("-h", "--help"):
            print(__doc__.strip())
            sys.exit(0)
        elif arg == "--clean":
            clean = True
        elif arg == "--slow":
            jobs = 1
        elif arg in ("-j", "--jobs"):
            i += 1
            if i >= len(argv):
                raise SystemExit(f"ERROR: {arg} requires an integer argument")
            jobs = max(1, int(argv[i]))
        elif arg.startswith("-j") and arg[2:].isdigit():
            jobs = max(1, int(arg[2:]))
        elif arg.startswith("--jobs="):
            jobs = max(1, int(arg.split("=", 1)[1]))
        elif arg == "--only":
            i += 1
            if i >= len(argv):
                raise SystemExit("ERROR: --only requires a comma-separated list of build configs")
            only = [s.strip() for s in argv[i].split(",") if s.strip()]
        elif arg.startswith("--only="):
            only = [s.strip() for s in arg.split("=", 1)[1].split(",") if s.strip()]
        elif arg == "-D":
            i += 1
            if i >= len(argv):
                raise SystemExit("ERROR: -D requires a VAR=VALUE argument")
            extra_cmake_args.append("-D" + argv[i])
        elif arg.startswith("-D"):
            extra_cmake_args.append(arg)
        else:
            raise SystemExit(f"ERROR: Unknown argument: {arg!r} (try --help)")
        i += 1

    if only is None:
        selected = list(BUILD_CONFIGS.keys())
    else:
        unknown = [c for c in only if c not in BUILD_CONFIGS]
        if unknown:
            raise SystemExit(
                f"ERROR: Unknown build config(s): {', '.join(unknown)}. "
                f"Valid: {', '.join(BUILD_CONFIGS.keys())}"
            )
        selected = only

    return clean, selected, jobs, extra_cmake_args


def main():
    # Always run relative to the repo root (where all_builds.py lives).
    repo_root = os.path.dirname(os.path.abspath(__file__))
    os.chdir(repo_root)

    clean, selected, jobs, extra_cmake_args = parse_args(sys.argv[1:])

    if extra_cmake_args:
        log(f"Custom CMake arguments: {' '.join(extra_cmake_args)}")

    if clean:
        clean_build_dirs(selected)

    perform_builds(selected, extra_cmake_args, jobs)
    log("SUCCESS\n")


if __name__ == "__main__":
    main()
