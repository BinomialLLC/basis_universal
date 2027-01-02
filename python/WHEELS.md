# Building, testing and publishing the basisu Python wheels

Documentation for building, verifying, and publishing the PyPI distribution `basisu` (import name `basisu_py`). Keep this file up to date whenever the build scripts, supported platforms, Python versions, or toolchains change.

Placeholders used below:
- `<work>`: an empty scratch directory for staging, build, and test directories (outside the source tree).
- `<out>`: output directory for built `.whl` files.
- `<venv-dir>`: a Python virtual environment directory.
- `<ktx2_test_files>`: path to an external copy of the standard KTX2 test file set (see `BASISU_KTX2_TEST_FILES` below).
- `<wasi-sdk>`: path to an unpacked WASI SDK 29.0 installation.
- `<tools>`: a user-local directory for optional CLI tools (such as `wasmtime` 39.0.0).

## Supported wheels

| Wheel | Built on | Contents |
|---|---|---|
| `basisu-<ver>-cp3XX-cp3XX-win_amd64.whl` | Windows x64 | native modules for one Python + the WASM fallback |
| `basisu-<ver>-cp3XX-cp3XX-macosx_11_0_arm64.whl` | macOS arm64 (Apple Silicon) | native modules for one Python + the WASM fallback |
| `basisu-<ver>-cp3XX-cp3XX-manylinux_2_27_x86_64.manylinux_2_28_x86_64.whl` | Linux x86_64 (`manylinux_2_28` container, Docker or rootless) | native modules for one Python + the WASM fallback |
| `basisu-<ver>-cp3XX-cp3XX-manylinux_2_27_aarch64.manylinux_2_28_aarch64.whl` | Linux aarch64 (`manylinux_2_28` container, Docker or rootless) | native modules for one Python + the WASM fallback |
| `basisu-<ver>-py3-none-any.whl` | any platform (`--pure`) | WASM modules only (fallback for all other platforms and Python versions) |

- **Python versions:** 3.11 through 3.15 (`requires-python = ">=3.11"` and the classifiers in `pyproject.toml`). Because pybind11 modules target a specific CPython ABI, there is one native wheel per Python version per platform (no `abi3`).
- **Versioning:** The package version is `basisu_py.__version__`, which tracks `BASISU_LIB_VERSION` in the C++ library (for example, `300` = `"3.00"`; verified by `tests/test_version.py`). Bump both together. Wheel filenames and installed distribution metadata use the PEP 440 normalized form (so `"3.00"` becomes `3.0`, e.g. `basisu-3.0-...whl`).
- **WASM modules:** Every wheel includes the single-threaded WASI modules (`basisu_py/wasm/*_st.wasm`). The multithreaded `*_mt.wasm` modules are excluded from wheels. `wasmtime` is currently a required dependency of every wheel.
- **No sdist:** An sdist is not published because building the native modules requires a root-level CMake/scikit-build-core configuration.

## Scripts (in `python/`)

- **`build_wheel.py <work_dir> <out_dir> [--pure] [--jobs N] [--macos-target 11.0]`**: builds one wheel for the Python interpreter running it.
  - Copies the repository to `<work_dir>/src`. The CMake build emits native modules into `python/basisu_py/`, so building in a staging copy avoids overwriting in-tree modules.
  - Removes any pre-existing native modules from the staging copy, builds `basisu_python` and `basisu_transcoder_python` with CMake (`Release`, using the running interpreter's `pybind11`), and verifies that exactly those two modules exist with the interpreter's `EXT_SUFFIX`.
  - Sets `BASISU_PY_BINARY_WHEEL=1`, instructing `setup.py` to mark the wheel as binary (`cpXY-cpXY-<platform>`, `Root-Is-Purelib: false`).
  - **Floating-point determinism:** GCC and Clang builds pass `-ffp-contract=off` (set unconditionally by `CMakeLists.txt` on native GCC/Clang builds, and also passed explicitly by `build_wheel.py` on non-x86 architectures with `-fno-math-errno`). On ARM64 and FMA-capable x86-64, FMA contraction changes output bytes relative to the WASM backend. MSVC uses `/fp:precise` by default.
  - **x86_64 baseline ISA:** Native x86_64 wheels inherit CMake's default `BASISU_SSE=ON` (requiring SSE 4.1 on Linux GCC/Clang; Windows MSVC builds stay SSE2-baseline with runtime SSE 4.1 CPUID dispatch). To build a portable pre-SSE4.1 Linux x86_64 binary, configure CMake with `-DBASISU_SSE=OFF` (`build_wheel.py` does not currently expose a CLI pass-through flag for CMake `-D` options).
  - **Windows generator:** No `-G` flag is passed, so CMake selects the newest installed Visual Studio (or honors `CMAKE_GENERATOR` if set). After configure, `build_wheel.py` prints the selected generator and C++ compiler (`generator: ...; C++ compiler: ...`).
  - **macOS deployment target:** Builds for `--macos-target` (default `11.0`), verifies each module's `LC_BUILD_VERSION minos` and that it links only `/usr/lib` and `/System` libraries, and retags the wheel to `macosx_<target>_arm64` (avoiding setuptools tagging with the host's newer macOS version, which pip rejects on older macOS releases).
  - **`--pure`:** Skips the CMake build and produces the `py3-none-any` WASM-only wheel.
  - Builds offline (`pip wheel --no-index --no-build-isolation`): the build interpreter must already have `setuptools`, `wheel`, `pip`, and (for native wheels) `pybind11`.
  - `<work_dir>` must not already exist. `<out_dir>` may contain other wheels, but must not already contain a wheel with the same filename.

- **`wheels_manylinux.sh`**: builds, repairs with `auditwheel`, and tests wheels for CPython 3.11–3.15 inside a `manylinux_2_28` container (either `x86_64` or `aarch64`). Set `BASISU_PY_VERSIONS="311 312"` to limit versions and `BASISU_PY_JOBS=N` to set parallel compile jobs (default `6`). Every requested version must produce exactly one repaired wheel and pass `test_installed_wheel.py`. Ends with `RESULT: PASS` or `RESULT: FAIL` (exit code `1`; a missing Python interpreter is a failure).

- **`wheels_macos.sh`**: builds and tests macOS arm64 wheels for Homebrew CPython 3.11–3.15. Set `BASISU_PY_VERSIONS="3.11 3.12"` to limit versions. Creates a per-version build virtual environment on first use (installing `pybind11`, `setuptools`, `wheel`, `numpy`, `wasmtime`, `pytest`, `Pillow`, and `delocate`). Ends with `RESULT: PASS` or `RESULT: FAIL` (exit code `1`).

- **`manylinux_rootless.py fetch <image> <dir>`** / **`run <dir> <work_dir> [command]`**: standard-library-only rootless container runner for Linux hosts without Docker or root privileges.
  - `fetch` pulls OCI layers directly from the registry (pinned by digest, verified by SHA-256, anonymous pull token), unpacks them into `<dir>/rootfs` (applying OCI whiteouts, skipping device nodes, owned by the calling user), and writes `<dir>/image.json` (digests, creation timestamp, and `Env`).
  - `run` executes the command (default: `bash /work/src/python/wheels_manylinux.sh`) inside an unprivileged user namespace (`unshare --user --map-root-user --mount --pid --fork` + `chroot`) with `<work_dir>` mounted at `/work`, the host's `/dev`, a fresh `/proc`, the host's network (`resolv.conf` copied in), the image's environment, and any `BASISU_PY_*` variables from the caller. Requires unprivileged user namespaces (enabled by default on Debian 12, and on Ubuntu when `kernel.apparmor_restrict_unprivileged_userns=0`). No `newuidmap` or subuid ranges are required.

- **`setup.py`**: contains only the `BASISU_PY_BINARY_WHEEL` switch. Without it, builds produce the standard `py3-none-any` wheel.

- **`test_installed_wheel.py <work_dir> --wheel <file.whl> [pytest args]`**: installs the specified wheel into a fresh virtual environment and runs a copy of `tests/` from outside the source tree.
  - Run it with the Python interpreter that matches the wheel.
  - Verifies every expected package `.py`, `.md`, and `*_st.wasm` file is present, no `*_mt.wasm` files are included, all root license files are present and byte-identical to the repository root, and exactly the expected native modules are present (none for `py3-none-any`).
  - Verifies the WASM runtime's third-party licenses (`LICENSES_THIRD_PARTY/`) are present and byte-identical, and checks `WASM_PRODUCER` inside each `.wasm` module (see [Third-party licenses for the WASM modules](#third-party-licenses-for-the-wasm-modules)).
  - Verifies installed distribution metadata version matches `basisu_py.__version__` (PEP 440 normalized).
  - Without `--wheel`, builds a `py3-none-any` wheel from the source tree and tests that (in-tree packaging check).
  - Set `BASISU_PY_REQUIRE_BACKENDS=native,wasm` for native wheels (or `wasm` for the pure wheel) so missing or stale backends fail instead of skipping.
  - If the interpreter is already inside a venv, the test venv also inherits that venv's site-packages (via `_parent_env.pth`, placed after the test venv's own site-packages).
  - Sets `BASISU_PY_REPO_DIR` to the repository root so tests that inspect repository assets or C headers can run (for example, `tests/test_dds_transcode.py` reads `test_files/kodim01.dds`, `test_files/texarray_alpha_0.dds`, and `encoder/basisu_wasm_transcoder_api.h`, skipping individually if absent).
  - **`BASISU_KTX2_TEST_FILES=<ktx2_test_files>`**: optional path to the external standard KTX2 test file set (kept outside the repository for licensing reasons; see its `MANIFEST.md`):
    - BC1–5 / BC7 / BC6H `.ktx2` files (created by Khronos KTX-Software `ktx create --raw`, each with a `.dds` twin) used by `tests/test_ktx2_bc.py`.
    - `astc_hdr_4x4/` standard ASTC HDR 4x4 files used by `tests/test_ktx2_astc_hdr4x4.py`.
    - `astc_hdr_allsizes/` standard ASTC HDR 5x4–12x12 files (132 valid files, 8 `NEG_` files, and 2 single-bad-block files) used by `tests/test_ktx2_astc_hdr_allsizes.py` and `tests/test_wasm_native_match.py`.
    - Note: those files are all `<= 64x64`, below the job pool's minimum of 2 bands (128 or 256 blocks each), so pool-enabled cases on them run serially and verify parity only; real multi-band coverage lives in `test_job_pool_edge_rule_and_bad_block` and `tests/test_threading_control.py`.
    - When `BASISU_KTX2_TEST_FILES` is set, a missing directory or file **fails** the tests. When unset, those tests skip and print `NOT RUN: ...`.
  - **`tests/test_wasm_mt_modules.py`** (source tree only): installed wheels exclude `*_mt.wasm`, so this test skips on wheels. In source-tree runs where `*_mt.wasm` are present, it invokes exports via the `wasmtime` CLI (`-W threads=y -S threads=y --invoke`) to confirm the multithreaded modules match the ST modules' exports, version, encoder flags, and transcode targets. It requires a `wasmtime` CLI release with `wasi-threads` support: pinned to **wasmtime 39.0.0** (40–46 also work with `-W shared-memory=y`; 47+ removed `-S threads`). It checks `PATH`, then `<tools>/wasmtime*/wasmtime` and `<tools>/wasmtime` (`.exe` on Windows). If no compatible CLI is found, it skips—or **fails** when `BASISU_PY_REQUIRE_BACKENDS` includes `wasm`. The `wasmtime` PyPI package (`wasmtime-py`) does not need pinning because the Python backend loads only `*_st.wasm`.

## API coverage notes

- **DDS transcoding:** The transcoder modules export the C API's `bt_dds_*` functions (`Transcoder.open_dds()`, etc.), covered by `tests/test_dds_transcode.py` and `tests/dds_build.py`.
- **KTX2 inspection and format info:** The transcoder modules export `bt_ktx2_get_level_num_stripes()` (`Transcoder.get_level_num_stripes()`, `KTX2LevelInfo.num_stripes`), covered together with `get_ktx2_info()`, `get_supported_formats()`, `format_info()`, `use_job_pool`, `get_key_value_str()`, and the `TranscoderTextureFormat` `IntEnum` in `tests/test_ktx2_info_formats.py`.

## Building or verifying the WASM modules

The single-threaded modules `python/basisu_py/wasm/basisu_module_st.wasm` and `basisu_transcoder_module_st.wasm` are shipped in the package tree and bundled into every wheel. Whenever C/C++ encoder or transcoder code, C API enums (such as `basis_tex_format` or transcode target values), or exported symbols change, rebuild the WASM modules from the exact same source commit before building wheels so that the native == WASM tests stay in sync.

Using WASI SDK 29.0 (the output is reproducible across Linux hosts):

```bash
export WASI_SDK_PATH=<wasi-sdk>

# Single-threaded modules (shipped in every wheel)
cmake -S <src> -B <build_st> \
  -DCMAKE_TOOLCHAIN_FILE=$WASI_SDK_PATH/share/cmake/wasi-sdk.cmake \
  -DCMAKE_BUILD_TYPE=Release -DBASISU_WASM_THREADING=OFF
cmake --build <build_st> -j 4 --target basisu_module_st basisu_transcoder_module_st

# Optional: multithreaded modules (not shipped in wheels; verified by tests/test_wasm_mt_modules.py)
cmake -S <src> -B <build_mt> \
  -DCMAKE_TOOLCHAIN_FILE=$WASI_SDK_PATH/share/cmake/wasi-sdk-pthread.cmake \
  -DCMAKE_BUILD_TYPE=Release -DBASISU_WASM_THREADING=ON
cmake --build <build_mt> -j 4 --target basisu_module_mt basisu_transcoder_module_mt
```

CMake writes the compiled `.wasm` files into `<src>/python/basisu_py/wasm/`. Copy the exact same `*_st.wasm` files into every platform's source copy so all wheels ship identical WASM binaries.

## Creating a clean source archive

To build from a clean commit (avoiding locked IDE directories such as `.vs/`), export a `git archive` tarball excluding unused large directories while keeping `test_files/`:

```bash
git archive --format=tar -o src_<ref>.tar <ref> -- . \
  ":(exclude)webgl" ":(exclude)bin" ":(exclude)contrib" \
  ":(exclude)shader_deblocking_d3d11" ":(exclude)shader_deblocking_glfw"
```

(A `shader_deblocking_*` glob in the pathspec does not exclude those two directories.)

## Windows x64

Install CPython 3.11–3.15 from python.org (note: 3.11.9 is the last 3.11 release with a Windows installer) and install the build/test dependencies in each interpreter:

```bat
py -3.X -m pip install pybind11 setuptools wheel numpy wasmtime pytest Pillow
```

By default, `build_wheel.py` passes no `-G` option so CMake picks the newest installed Visual Studio with `-A x64`. To choose another generator, set `CMAKE_GENERATOR` first (e.g. `set CMAKE_GENERATOR=Visual Studio 17 2022`). `-A x64` is added only for Visual Studio generators when `CMAKE_GENERATOR_PLATFORM` is unset. If using Ninja, run from a Visual Studio developer prompt with `ninja` on `PATH`, and ensure the target architecture matches the Python interpreter (`x64`). The Python modules link the MSVC runtime statically (`CMakeLists.txt`), so the resulting `.pyd` files import only `python3XX.dll` and `KERNEL32.dll`.

Build and test one version:

```bat
cd python
py -3.12 build_wheel.py <work>\whl_win312 <out> --jobs 4
set BASISU_PY_REQUIRE_BACKENDS=native,wasm
py -3.12 test_installed_wheel.py <work>\whltest_win312 --wheel <out>\basisu-3.0-cp312-cp312-win_amd64.whl -q
```

Add `set BASISU_KTX2_TEST_FILES=<ktx2_test_files>` to include the standard KTX2 test suites. If Visual Studio has the repository open, `build_wheel.py` may fail copying locked `.vs\` files; close Visual Studio or build from a `git archive` export.

## macOS arm64 (Apple Silicon)

Requires Homebrew's `python@3.11` through `python@3.15` (PEP 668 disallows system-wide `pip install`, so each version uses its own venv).

Build and test all versions at once (creates per-version build venvs on first use):

```bash
bash <src>/python/wheels_macos.sh <work>
```

Or build, inspect, and test a single version manually:

```bash
export PATH=/opt/homebrew/bin:$PATH
/opt/homebrew/bin/python3.15 -m venv <venv-dir>
<venv-dir>/bin/python -m pip install pybind11 setuptools wheel numpy wasmtime pytest Pillow delocate
cd <src>/python
<venv-dir>/bin/python build_wheel.py <work>/build_mac315 <out> --jobs 4
<venv-dir>/bin/delocate-listdeps --all <out>/basisu-3.0-cp315-cp315-macosx_11_0_arm64.whl
BASISU_PY_REQUIRE_BACKENDS=native,wasm <venv-dir>/bin/python test_installed_wheel.py <work>/test_mac315 --wheel <out>/basisu-3.0-cp315-cp315-macosx_11_0_arm64.whl -q
```

`delocate-listdeps` must list only `/usr/lib/libSystem.B.dylib` and `/usr/lib/libc++.1.dylib` (`build_wheel.py` verifies this as well).

## Linux x86_64 (`manylinux_2_28`)

Build inside the `manylinux_2_28` container (AlmaLinux 8.10, glibc 2.28, gcc-toolset-14, CMake, CPython 3.9–3.15 in `/opt/python`, and `auditwheel`) and repair with `auditwheel` so the wheels work across older glibc distributions. `CMakeLists.txt` links `Threads::Threads` because on glibc 2.28 `pthread_create` resides in `libpthread.so.0`.

Reference digest:
`quay.io/pypa/manylinux_2_28_x86_64@sha256:7e41b1c7fd64dfc69703a1124b43c404382973ee06ec5d764b85c34d2221fded`

### With Docker

Unpack a `git archive` export into `<work>/linux/src` and verify the `*_st.wasm` modules match the source commit, then run (with `<work>` using forward slashes on Windows; prefix `MSYS_NO_PATHCONV=1` in Git Bash):

```bash
docker run --rm --cpus 4 -e BASISU_PY_JOBS=4 -v <work>/linux:/work \
  quay.io/pypa/manylinux_2_28_x86_64@sha256:7e41b1c7fd64dfc69703a1124b43c404382973ee06ec5d764b85c34d2221fded \
  bash /work/src/python/wheels_manylinux.sh
```

For each CPython 3.11–3.15, `wheels_manylinux.sh` installs build/test dependencies, runs `build_wheel.py`, runs `auditwheel repair` (tagging `manylinux_2_27_x86_64.manylinux_2_28_x86_64` with no vendored libraries), and runs `test_installed_wheel.py --wheel` with `BASISU_PY_REQUIRE_BACKENDS=native,wasm`. Wheels are written to `<work>/linux/out/` and logs to `<work>/linux/`.

### Rootless (without Docker)

On a Linux x86_64 host with unprivileged user namespaces enabled, unpack the source archive into `<work>/run/src`:

```bash
cd <work>
python3 run/src/python/manylinux_rootless.py fetch \
  quay.io/pypa/manylinux_2_28_x86_64@sha256:7e41b1c7fd64dfc69703a1124b43c404382973ee06ec5d764b85c34d2221fded img > fetch.log 2>&1
nice -n 10 python3 run/src/python/manylinux_rootless.py run img run > run.log 2>&1
```

Wheels are written to `<work>/run/out/` and logs to `<work>/run/`.

### Testing Linux wheels on host distributions

Because the container test runs against glibc 2.28, also verify the repaired wheels in fresh virtual environments on standard distributions (e.g. Ubuntu 24.04/26.04 or WSL2 Ubuntu):

```bash
python3.12 -m venv <venv-dir>
<venv-dir>/bin/python -m pip install <wheel> pytest Pillow
cd <src>/python
BASISU_PY_REQUIRE_BACKENDS=native,wasm <venv-dir>/bin/python test_installed_wheel.py <work>/hosttest --wheel <wheel> -q
```

(On Ubuntu, install the corresponding `python3.X-venv` package so `venv` includes `pip`. On WSL, invoke via `wsl bash ...` and prefix `MSYS_NO_PATHCONV=1` when calling from Git Bash.)

## Linux aarch64 (`manylinux_2_28`, rootless)

Reference digest:
`quay.io/pypa/manylinux_2_28_aarch64@sha256:6c4f9b6d9453bb47b21b4c1e4f04f3c662584f60f4ed8455f4561a336ff19414`

1. Unpack a `git archive` export into `<work>/run/src` on a Linux aarch64 host (with unprivileged user namespaces enabled) and ensure `*_st.wasm` match the source commit.
2. Fetch the image once (use `:latest` only when intentionally updating the pinned digest, then record the new digest here):
   ```bash
   cd <work>
   python3 run/src/python/manylinux_rootless.py fetch \
     quay.io/pypa/manylinux_2_28_aarch64@sha256:6c4f9b6d9453bb47b21b4c1e4f04f3c662584f60f4ed8455f4561a336ff19414 img
   ```
3. Build, repair, and test (adjust `BASISU_PY_JOBS` to available cores/RAM):
   ```bash
   cd <work>
   BASISU_PY_JOBS=3 nice -n 10 python3 run/src/python/manylinux_rootless.py run img run > run.log 2>&1
   ```
   `wheels_manylinux.sh` repairs each wheel to `manylinux_2_27_aarch64.manylinux_2_28_aarch64` (no vendored libraries) and writes wheels to `<work>/run/out/` and logs to `<work>/run/`. To inspect a wheel inside the container:
   ```bash
   python3 run/src/python/manylinux_rootless.py run img run bash -c "auditwheel show /work/out/<wheel>"
   ```
   Note: the container's `/tmp` maps to `img/rootfs/tmp`; each run of `wheels_manylinux.sh` clears previous `/tmp/b_3XX`, `raw_3XX`, `t_3XX`, and `pt_3XX` directories.
4. Test the wheel in a fresh venv on the host OS (e.g. Debian 12 / Ubuntu):
   ```bash
   python3 -m venv <venv-dir>
   <venv-dir>/bin/python -m pip install <work>/run/out/<wheel> pytest Pillow
   cd <work>/run/src/python
   BASISU_PY_REQUIRE_BACKENDS=native,wasm <venv-dir>/bin/python test_installed_wheel.py <work>/hosttest --wheel <work>/run/out/<wheel> -q
   ```

## The spin tests

Script: `python/spin/test_spin.py`.

A standalone, end-to-end check of an installed wheel (separate from `tests/`; pytest does not collect it by default). It exercises the encoder (ETC1S, UASTC LDR 4x4, XUASTC LDR 4x4/6x6/8x8/12x12 across qualities/profiles/efforts/LRDO levels, ASTC LDR, XUBC7, mipmaps, a normal map, UASTC HDR 4x4, ASTC HDR 6x6, UASTC HDR 6x6), the transcoder (BC7/BC1/BC3/ETC1/ETC2/ASTC/RGBA32 and BC6H/ASTC HDR/half/9E5, verifying sizes and decoded quality), and the real-time encoders (all 11 targets, default and `HIGH_QUALITY`), on both NATIVE and WASM backends.

It uses only the public API and its own reference decoders (EXR reader, BC1/BC4 decoders, PSNR), so copy `test_spin.py` outside the source tree and run it in a venv with the wheel, `pytest`, `numpy`, and `Pillow` installed:

```bash
SPIN_IMAGES=<src>/test_files SPIN_THREADS=4 <venv-dir>/bin/python -m pytest test_spin.py -q
```

Results (settings, sizes, bpp, PSNR / log2 error, timings) are written to `spin_report.json` in the current directory (override with `SPIN_REPORT`).

`test_native_vs_wasm` accepts byte-identical output, or RGB PSNR vs. original within `0.25 dB` (HDR: log2 RMSE within `0.01`) and bitrate within `0.1 bpp`:
- macOS arm64 native with `-ffp-contract=off` is nearly identical to WASM.
- Linux x86_64, Windows x64, and Linux aarch64 (manylinux, GCC) show small floating-point differences on XUASTC/ASTC LDR within those bounds.
- UASTC LDR 4x4 with RDO depends on thread count, so it is also compared against a single-threaded native encode.
- Real-time encoders must produce byte-identical output between NATIVE and WASM.
- `tough.png` and `bicycle_alpha.qoi` are stress images: recorded, but exempt from the quality floors.

## The pure-WASM wheel

```bat
py -3.12 build_wheel.py <work>\whl_pure <out> --pure
set BASISU_PY_REQUIRE_BACKENDS=wasm
py -3.15 test_installed_wheel.py <work>\whltest_pure --wheel <out>\basisu-3.0-py3-none-any.whl -q
```

Native-only tests skip because no native modules are packaged; all WASM tests must pass.

## Checking wheel selection with pip

Place all built wheels in `<out>` and confirm pip selects the expected wheel for each Python interpreter (dry run, nothing installed):

```bat
py -3.13 -m pip install --no-index --find-links <out> basisu --no-deps --dry-run --ignore-installed --report - -q
```

In the JSON report, `install[].download_info.url` must point to the matching `cp3XX` native wheel on Windows/macOS/Linux, and to `py3-none-any` on platforms or Python versions without a native wheel.

## Testing privately and publishing

Neither PyPI nor TestPyPI supports private packages (everything uploaded to `test.pypi.org` is public). For private testing, install wheel files directly or via a local folder (`pip install --no-index --find-links <out> basisu`), or host a private index such as `devpi`.

To publish a release:
1. Create accounts on `pypi.org` and `test.pypi.org`, enable 2FA, and generate an API token for each.
2. Perform a dry run on TestPyPI first:
   ```bash
   twine upload --repository testpypi <wheels>
   ```
   Then install into a clean venv and verify the rendered package description (`README_PYPI.md`):
   ```bash
   pip install --index-url https://test.pypi.org/simple/ --extra-index-url https://pypi.org/simple/ basisu
   ```
   Note that TestPyPI is periodically wiped and does not reserve package names on PyPI.
3. Upload to PyPI:
   ```bash
   twine upload <wheels>
   ```
   PyPI never accepts the same filename twice, even after deletion—any broken upload requires a new version number.

Trusted publishing is only needed when uploading from CI.

## Third-party licenses for the WASM modules

The `.wasm` modules statically link parts of the WASI SDK runtime (`libc++`, `libc++abi`, `compiler-rt`, and `wasi-libc` including `musl`, `cloudlibc`, and `musl-fts`). Every wheel therefore ships their unmodified license texts in `python/LICENSES_THIRD_PARTY/` (listed in `pyproject.toml`'s `license-files`, so they install into `.dist-info/licenses/`). See `python/LICENSES_THIRD_PARTY/README.md` for the component mapping.

Current shipped texts match WASI SDK 29.0 (from its `VERSION` file: `llvm-project` commit `222fc11f2b8f`, `wasi-libc` commit `ac020b86fd44`).

When rebuilding the WASM modules with a different WASI SDK version, `test_installed_wheel.py` fails on the `WASM_PRODUCER` check (the compiler string in each module's `producers` section). To update:
1. Read the new SDK's `VERSION` file to get its `llvm-project` and `wasi-libc` commits.
2. Download the matching unmodified license files from `raw.githubusercontent.com`:
   - `llvm/llvm-project`: `libcxx/LICENSE.TXT`, `libcxxabi/LICENSE.TXT`, `compiler-rt/LICENSE.TXT`
   - `WebAssembly/wasi-libc`: `LICENSE`, `LICENSE-MIT`, `libc-top-half/musl/COPYRIGHT`, `libc-bottom-half/cloudlibc/LICENSE`, `fts/musl-fts/COPYING`
   Check `wasi-libc`'s `LICENSE` for any newly added third-party notices.
3. Update the table in `python/LICENSES_THIRD_PARTY/README.md` and the `WASM_PRODUCER` constant in `python/test_installed_wheel.py`.

The native modules require no extra third-party license notices: Windows links the redistributable MSVC runtime statically, and Linux and macOS link the system C++ runtime.

## Open items

- macOS `x86_64` wheels (Intel Mac) are not currently built.
- Linux `aarch64` (`manylinux`, GCC 14 with `-ffp-contract=off`) exhibits the x86 floating-point pattern in `test_spin.py` rather than matching macOS `arm64`'s tighter parity; likely due to `glibc` vs. WASI/macOS `libm` differences (not yet investigated).
- `test_spin.py` currently verifies real-time BC7/ETC/EAC/ASTC outputs only for size and NATIVE == WASM identity (no reference decoders for those formats in `test_spin.py`).
- Deferred enhancements: private native module names, consistent backend name casing, `IntEnum` for constant classes other than `TranscoderTextureFormat`, publishing an sdist, PEP 639 license metadata format, an import-time build-id check, and making `wasmtime` an optional extra for native wheels.
