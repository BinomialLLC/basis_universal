# Building Basis Universal v3.0

Concise build instructions for every target in this repository. For full compiler details, cross-compilers (ARM64EC, `clang-cl`, Intel `icx`), and standalone encoder source lists, see the [Wiki: How to Build](https://github.com/BinomialLLC/basis_universal/wiki/How-to-Build).

- [1. C++ Command-Line Tools](#1-c-command-line-tools)
- [2. Integrating Into Your C / C++ Project](#2-integrating-into-your-c--c-project)
- [3. WebGL / Emscripten WASM & Local Demos](#3-webgl--emscripten-wasm--local-demos)
- [4. WASM WASI](#4-wasm-wasi)
- [5. Rust, C#, Python & Companion Demos](#5-rust-c-python--companion-demos)
- [6. Common CMake Options & Pitfalls](#6-common-cmake-options--pitfalls)

---

## 1. C++ Command-Line Tools

Builds `basisu`, `basisu_pack`, `basisu_unpack`, `basisu_image`, `basisu_test`, `basisu_api_test`, the static `basisu_encoder` library, and the `example`, `example_capi`, and `example_transcoding` programs.

**Requirements:** A C++17 compiler and **CMake 3.20+**. Core builds have zero external dependencies (Git is only needed if you opt into `libjpeg-turbo` or `libjxl`).

### Linux & macOS

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

For a Debug build (writes `D`-suffixed binaries like `bin/basisuD`), use `-DCMAKE_BUILD_TYPE=Debug` in a separate build directory (e.g. `build_debug`).

### Windows

**CMake (recommended — works with Visual Studio 2022 and Visual Studio 2026):**

```sh
cmake -S . -B build
cmake --build build --config Release --parallel
```

Swap `--config Release` for `--config Debug` for Debug binaries (`bin/basisuD.exe`).

**Visual Studio solution:** You can also open [`basisu.sln`](basisu.sln) directly. Note that `basisu.sln` targets **Visual Studio 2026 (`v145`)** (retarget the solution if using VS 2022) and enables OpenCL by default on x64/x86, whereas CMake leaves OpenCL off by default.

### Outputs & Quick Smoke Test

All CMake executables are written to **`bin/`** in the repository root (override with `-DCMAKE_RUNTIME_OUTPUT_DIRECTORY=<dir>`):

```sh
cd bin
./basisu -test_determinism   # fast cross-OS/ISA bit-exact SHA-256 self-test
./basisu_unpack -test        # unpacker & container self-test
./basisu_api_test            # C/C++ API regression suite
```

---

## 2. Integrating Into Your C / C++ Project

### C++ Transcoder (recommended standalone)

Compile just two files into your project — `zstd/zstddeclib.c` as **C** and `transcoder/basisu_transcoder.cpp` as **C++17** — and `#include "basisu_transcoder.h"`:

```sh
# Linux / macOS (from repository root)
cc  -O2 -DNDEBUG -c zstd/zstddeclib.c
c++ -O2 -DNDEBUG -std=c++17 -fno-strict-aliasing -ffp-contract=off \
    -msse4.1 -DBASISD_SUPPORT_SSE=1 \
    -Itranscoder your_app.cpp transcoder/basisu_transcoder.cpp zstddeclib.o -o your_app
```

- On **ARM64** (Apple Silicon / Linux aarch64), replace `-msse4.1 -DBASISD_SUPPORT_SSE=1` with `-DBASISD_SUPPORT_NEON=1`.
- On **MSVC**, compile `zstd/zstddeclib.c` as C and `transcoder/basisu_transcoder.cpp` with `/O2 /DNDEBUG /std:c++17` (`/fp:precise` is already the default) and `/DBASISD_SUPPORT_SSE=1` on x86/x64 (or `/DBASISD_SUPPORT_NEON=1` on ARM64).
- Call `basist::basisu_transcoder_init(true);` once at startup before transcoding (pass `false` to disable SIMD; the old 0-argument overload was removed in v3.0).
- To drop Zstd (and `zstddeclib.c`), define `-DBASISD_SUPPORT_KTX2_ZSTD=0` (disables Zstd-supercompressed KTX2 and Zstd XUASTC/XUBC7).
- To use a system or external `libzstd` (>= 1.4.0) instead of vendored `zstd/zstddeclib.c`, define `-DBASISD_USE_EXTERNAL_ZSTD=1` (includes `<zstd.h>`; or define `-DBASISU_ZSTD_HEADER=...` to a custom include token such as `<zstd/zstd.h>` or `"my_zstd.h"`) and link `-lzstd` instead of compiling `zstd/zstddeclib.c`.
- To enable [Wuffs](https://github.com/google/wuffs) image-file decoding (`basist::image_transcoder`) in a standalone non-CMake build, also pass `-DBASISD_SUPPORT_IMAGE_DECODER_WUFFS=1 -I3rdparty/wuffs` and compile `3rdparty/wuffs/basisu_wuffs.cpp`.
- Prefer a single amalgamated source file? Use [`contrib/single_file_transcoder/`](contrib/single_file_transcoder/README.md).

### C++ Encoder

The root `CMakeLists.txt` builds the static `basisu_encoder` library (headers live in the repo root, `encoder/`, and `transcoder/`; see [`example/example.cpp`](example/example.cpp) for a minimal C++ encode/transcode example). For standalone compilation without CMake (including the per-file AVX2 compilation rule), see [Wiki: How to Build](https://github.com/BinomialLLC/basis_universal/wiki/How-to-Build).

### Pure C API (`bu_*` / `bt_*`)

Compile the C API wrapper directly into your app or library (link with `-pthread` on Linux/POSIX; see [`example_capi/example_capi.c`](example_capi/example_capi.c) for a working example):

- **Transcoding only (`encoder/basisu_wasm_transcoder_api.h`):** `encoder/basisu_wasm_transcoder_api.cpp` + `transcoder/basisu_transcoder.cpp` + `zstd/zstddeclib.c`
- **Compression (`encoder/basisu_wasm_api.h`):** `encoder/basisu_wasm_api.cpp` + `basisu_encoder` (which already bundles the transcoder and Zstd; add `encoder/basisu_wasm_transcoder_api.cpp` as well if you also need `bt_*`, without re-adding `basisu_transcoder.cpp` or `zstddeclib.c`)
- **Windows DLLs:** Define `BASISU_BUILD_SHARED_DLL` when building the DLL and `BASISU_USE_SHARED_DLL` when linking against it.

See the Wiki: [Common Definitions](https://github.com/BinomialLLC/basis_universal/wiki/Pure-C-API-Common-Definitions) · [Compression](https://github.com/BinomialLLC/basis_universal/wiki/Pure-C-API-Compression) · [Transcoding](https://github.com/BinomialLLC/basis_universal/wiki/Pure-C-API-Transcoding).

---

## 3. WebGL / Emscripten WASM & Local Demos

### Running Demos Locally (No Emscripten Needed)

Prebuilt `.js`/`.wasm` binaries are already committed in `webgl/{transcoder,encoder,basisu_image,exr}/build/`. To run the demos with multithreading (`SharedArrayBuffer` requires COOP/COEP headers):

```sh
cd webgl
python3 webserver_cross_origin.py
```

Then open `http://localhost:8081/`.

### Rebuilding WebGL WASM Modules

Requires **Linux, macOS, or WSL 2** and an activated [Emscripten SDK](https://emscripten.org/) (`source /path/to/emsdk/emsdk_env.sh`; shipping builds use Emscripten 6.0.10):

```sh
cd webgl
./build.sh                  # builds transcoder, encoder, basisu_image, basisu_exr
./test_node.sh              # full 12-module Node.js parity suite (auto-uses $EMSDK_NODE if system Node lacks WASM64)
./test_node.sh --st-only    # fast 4-module single-threaded test (no Emscripten SDK or WASM64 needed)
```

Optional targets and decoders:

```sh
./build.sh basisu_uhdr      # opt-in Ultra HDR JPEG decoder (fetches libultrahdr + Emscripten libjpeg)
./build.sh basisu_image -DBASISU_IMAGE_DECODER_LIBJPEG=ON -DBASISU_IMAGE_DECODER_LIBJXL=ON
```

See [`webgl/README.md`](webgl/README.md) and [`webgl/transcoder/README.md`](webgl/transcoder/README.md) for offline FetchContent overrides, `.wasm` sizes, and third-party notices.

---

## 4. WASM WASI

Requires [WASI SDK](https://github.com/WebAssembly/wasi-sdk) (tested 29.0 / 33.0) with `WASI_SDK_PATH` set, and [Wasmtime](https://wasmtime.dev/) (use **Wasmtime 39.0.0** for multithreaded `_mt.wasm` modules). POSIX shell shown (in Windows PowerShell use single-line commands with `$env:WASI_SDK_PATH`, or `%WASI_SDK_PATH%` in `cmd.exe`):

```sh
# Single-threaded (_st.wasm)
cmake -S . -B build_wasi_st -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$WASI_SDK_PATH/share/cmake/wasi-sdk.cmake" \
  -DBASISU_WASM_THREADING=OFF
cmake --build build_wasi_st -j

# Multithreaded (_mt.wasm)
cmake -S . -B build_wasi_mt -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$WASI_SDK_PATH/share/cmake/wasi-sdk-pthread.cmake" \
  -DBASISU_WASM_THREADING=ON
cmake --build build_wasi_mt -j
```

Outputs land in `bin/` (CLI commands) and `python/basisu_py/wasm/` (C API reactors). See [`readme_wasi.md`](readme_wasi.md) for Wasmtime flags and JS/Python host usage.

---

## 5. Rust, C#, Python & Companion Demos

### Rust (`rust/`, Rust 1.87+)

```sh
cd rust
cargo build --release --locked   # builds entire workspace (or ./build.sh / build.bat to build & copy xuastc-dec and rt-pack into ../bin)
cargo test --locked
```

Details: [`rust/README.md`](rust/README.md).

### C# (`csharp/`, .NET SDK 8+)

```sh
cd csharp
dotnet build BasisUniversal.sln -c Release
dotnet test BasisUniversal.sln -c Release
```

Details: [`csharp/README.md`](csharp/README.md).

### Python (`python/`, Python 3.11+)

The Python package (`basisu`, import name `basisu_py`) is not yet published on PyPI. You can build and install a local wheel or build the native extensions directly in-tree:

- **Zero-build WASM fallback:** Run `pip install numpy wasmtime` and use `basisu_py` directly from `python/` (automatically uses the bundled single-threaded WASI `.wasm` modules with no build step or C++ compiler needed).
- **Build & install a local wheel** (requires `pip install setuptools wheel`, plus `pybind11` and a C++17 compiler for native wheels; see [`python/WHEELS.md`](python/WHEELS.md)):
  ```sh
  # Native wheel (multithreaded C++ extension + bundled WASM fallback):
  python python/build_wheel.py build_wheel_work dist
  pip install dist/basisu-*.whl

  # Or pure-Python WASM wheel (no C++ compiler needed; uses bundled WASI modules via wasmtime):
  python python/build_wheel.py build_wheel_work dist --pure
  pip install dist/basisu-*.whl
  ```
- **Or build native extensions directly in-tree** (written into `python/basisu_py/`):

- **Linux / macOS** (install `pybind11` and Python headers first, e.g. `sudo apt install pybind11-dev python3-dev` on Ubuntu or `brew install pybind11` on macOS):
  ```sh
  cmake -S . -B build_python -DCMAKE_BUILD_TYPE=Release -DBASISU_BUILD_PYTHON=ON
  cmake --build build_python --target basisu_python basisu_transcoder_python -j
  ```
- **Windows:** Run `build_python_win.bat` from the repo root (set `PY_EXE` if using a Python path other than default Python 3.12). See [`python/README_win.md`](python/README_win.md) for step-by-step setup and [`python/README.md`](python/README.md) for `pytest` and `ktx2_viewer`.

### GPU Shader Deblocking Demos

- **OpenGL / GLFW (Windows, Linux, macOS):** Standalone CMake project in [`shader_deblocking_glfw/`](shader_deblocking_glfw/README.md) (requires GLFW).
- **Direct3D 11 (Windows, zero external dependencies):**
  ```sh
  cmake -S shader_deblocking_d3d11 -B shader_deblocking_d3d11/build
  cmake --build shader_deblocking_d3d11/build --config Release
  ```
  Details: [`shader_deblocking_d3d11/README.md`](shader_deblocking_d3d11/README.md).

### Multi-Target Helper (`all_builds.py`)

To build native C++, Python native extensions, and WASI ST/MT together on Linux/macOS:

```sh
python3 all_builds.py --help
python3 all_builds.py --only build_native,build_python
```

### Package Managers (`vcpkg`)

Released versions of Basis Universal can also be installed via [vcpkg](https://github.com/Microsoft/vcpkg/) (maintained by Microsoft and community contributors; tracks public releases):

```sh
vcpkg install basisu
```

---

## 6. Common CMake Options & Pitfalls

| Option | Default | What It Controls |
|---|---|---|
| `BASISU_SSE` | `ON` (x86/x64) | SSE 4.1 (`-msse4.1` on GCC/Clang). Pass `-DBASISU_SSE=OFF` for pre-SSE4.1 x86/x64 CPUs. |
| `BASISU_AVX2` | `ON` (x64) | Per-file AVX2 acceleration in the encoder (requires `BASISU_SSE=ON`). |
| `BASISU_NEON` | `ON` (ARM64) | ARM64 NEON SIMD across encoder and transcoder. |
| `BASISU_OPENCL` | `OFF` | Optional OpenCL acceleration in the encoder (currently accelerates ETC1S only; not supported on Windows ARM/ARM64EC). Test from `bin/` with `./basisu -test -opencl` (skips OpenCL if unavailable) or `./basisu -clbench` (fails closed if unavailable). |
| `BASISU_STATIC` | `OFF` | Static C/C++ runtime linking (GCC/Clang Linux only — **not supported on macOS**). |
| `BASISU_SAN` | `OFF` | ASan + UBSan (GCC/Clang only — **fatal error on MSVC**). |
| `BASISU_EXAMPLES` | `ON` | Build `example`, `example_capi`, and `example_transcoding`. |
| `BASISU_SUPPORT_WEBP` | `ON` | WebP image input via vendored Wuffs (default `OFF` in `webgl/encoder`). |
| `BASISU_IMAGE_DECODER_LIBJPEG` | `OFF` | Optional `libjpeg-turbo` JPEG decoder for the transcoder image API / `basisu_image` (fetched via Git; unsupported on WASI). |
| `BASISU_IMAGE_DECODER_LIBJXL` | `OFF` | Optional `libjxl` LDR JPEG XL decoder for the transcoder image API / `basisu_image` (fetched via Git; unsupported on WASI). |
| `BASISU_MARCH_NATIVE` | `OFF` | Tune for the local CPU (`-march=native` / `-mcpu=native`; GCC/Clang only, not portable). |
| `BASISU_USE_SYSTEM_ZSTD` | `OFF` | Link system/external `libzstd` (>= 1.4.0) instead of compiling vendored `zstd/zstd.c` / `zstd/zstddeclib.c` (unsupported on WASI/Emscripten). **Determinism note:** transcoding/decoding stays bit-exact, while encoding against an external `libzstd` version other than the vendored 1.6.0 may emit different (valid, bit-exact-decoding) compressed Zstd frame bytes (so `-test_determinism` requires Zstd 1.6.0; use `basisu_api_test` and `basisu_unpack -test` to test builds linked against other `libzstd` versions). |

**Top pitfalls to avoid:**
1. **Never enable `-ffast-math`, `-Ofast`, or `/fp:fast`** — breaks codec math and triggers a compile-time error.
2. **Always pass `-DNDEBUG` in standalone Release builds** — omitting it leaves hot-loop assertions enabled and slows transcoding dramatically.
3. **Always pass `-ffp-contract=off` on GCC/Clang** — keeps scalar and SIMD output bit-exact across CPUs and suppresses the startup FMA contraction warning.
4. **Linux/macOS Debug builds need `-DCMAKE_BUILD_TYPE=Debug`** in a separate build directory (e.g. `build_debug`) — single-config Makefile/Ninja generators ignore `--config Debug` on `cmake --build`.
5. **Run tools from `bin/` with `./`** (e.g. `./basisu`) on Linux, macOS, and Windows PowerShell (omit `./` in Windows `cmd.exe`).
