# README_WASI.md

## Building and running Basis Universal under WASI / Wasmtime

This document describes how to build the `basisu` command-line tool as a WASI (WebAssembly System Interface) executable, and how to run it using Wasmtime.  
WASI builds run the encoder inside a secure, portable WebAssembly sandbox with no native dependencies.

---

## 1. Install Wasmtime

**The multithreaded WASI modules (`*_mt.wasm`) need wasmtime 39.** They use wasi-threads (wasmtime's `-S threads` / `--wasi threads=yes`), which wasmtime removed in version 47: from 47 on, `-S threads` fails with "the `-Sthreads` flag is no longer supported", and without it the module's `env::memory` import is undefined, so the `_mt` modules can't run on current wasmtime. We pin wasmtime **39.0.0** for them. Verified (2026-11): 39.0.0 runs them; 40.0.0-46.0.0 also do, but need `--wasm shared-memory=yes` as well (39 doesn't know that option); 47.0.0-50.0.1 can't. The single threaded modules (`*_st.wasm`) need no threading flags and work on current wasmtime (any version).

Install wasmtime 39.0.0 with the official installer (Linux/macOS):

```
curl https://wasmtime.dev/install.sh -sSf | bash -s -- --version v39.0.0
```

Or unpack the release archive for your platform (e.g. `wasmtime-v39.0.0-x86_64-linux.tar.xz`, `wasmtime-v39.0.0-aarch64-macos.tar.xz`, `wasmtime-v39.0.0-x86_64-windows.zip`) from https://github.com/bytecodealliance/wasmtime/releases/tag/v39.0.0 and put its directory on your `PATH`. Package managers (e.g. Homebrew) install the latest wasmtime, which can only run the single threaded modules.

Verify:

```
wasmtime --version
```

(`wasmtime 39.0.0 (56b81c98a 2025-11-20)`.) The `bin/runwt.*` scripts and `python/tests/test_wasm_mt_modules.py` check the version: on wasmtime 47 or later they skip (the scripts print `SKIP` and exit with 77) instead of failing (the Python test fails instead when `BASISU_PY_REQUIRE_BACKENDS` includes `wasm`). Versions before 39 are untested.

---

## 2. Install WASI-SDK (WASI toolchain)

Download the latest WASI SDK from:

https://github.com/WebAssembly/wasi-sdk/releases/latest
https://github.com/WebAssembly/wasi-sdk/releases

Example (adjust version if needed):

```
wget https://github.com/WebAssembly/wasi-sdk/releases/download/wasi-sdk-29/wasi-sdk-29.0-x86_64-linux.tar.gz
tar xf wasi-sdk-29.0-x86_64-linux.tar.gz
```

---

## 3. Set the WASI_SDK_PATH environment variable

You must set the path so CMake can find the WASI compiler:

```
export WASI_SDK_PATH=/path/to/wasi-sdk-29.0-x86_64-linux
```

Example:

```
export WASI_SDK_PATH=$HOME/wasi-sdk-29.0-x86_64-linux
```

Verify:

```
$WASI_SDK_PATH/bin/clang --version
```

---

## 4. Configure the WASI build using CMake

WASI builds come in two modes:
- Single-threaded (default)
- Multi-threaded (requires wasi-sdk-pthread.cmake, and to run: wasmtime 39 with its threading flags, see section 1)

Create a fresh build directory and configure using the WASI toolchain file:

```
mkdir build
cd build
cmake .. -DCMAKE_TOOLCHAIN_FILE=$WASI_SDK_PATH/share/cmake/wasi-sdk-pthread.cmake -DCMAKE_BUILD_TYPE=Release -DBASISU_WASM_THREADING=ON
```

Or for a single threaded build (will run much slower):

```
cmake .. -DCMAKE_TOOLCHAIN_FILE=$WASI_SDK_PATH/share/cmake/wasi-sdk.cmake -DCMAKE_BUILD_TYPE=Release -DBASISU_WASM_THREADING=OFF
```

---

## 5. Build the WASI `.wasm` executable

Build using:

```
make
```

This produces:

```
bin/basisu_mt.wasm or bin/basisu_st.wasm     (the command line tool, multithreaded or single threaded build)
bin/example_capi_mt.wasm / _st.wasm, example_mt.wasm / _st.wasm, example_transcoding_mt.wasm / _st.wasm   (if BASISU_EXAMPLES=ON, the default)
python/basisu_py/wasm/basisu_module_mt.wasm or _st.wasm, basisu_transcoder_module_mt.wasm or _st.wasm   (the C API modules, see below)
```

(The examples below call the tool `basisu.wasm`; use the file name of your build.)

---

## 6. Running `basisu.wasm` with Wasmtime

WASI programs are sandboxed and cannot access your filesystem unless you explicitly grant permission.

Use one or more `--dir=` arguments to allow input/output files.

### Run internal test suite for ETC1S

```
bin$ wasmtime run --wasm threads=yes --wasi threads=yes --dir=. --dir=.. --dir=../test_files basisu.wasm -test
```

Use backslashes under Windows: "wasmtime run --wasm threads=yes --wasi threads=yes --dir=. --dir=.. --dir=..\test_files basisu.wasm -test"

The multithreaded executables need wasmtime 39 (see section 1). For the single threaded wasm executables, "--wasm threads=yes --wasi threads=yes" isn't needed, and any current wasmtime works. wasmtime 40-46 also need `--wasm shared-memory=yes` for the multithreaded ones; 47 and later can't run them. See the `bin/runw.*` (single threaded) and `bin/runwt.*` (multithreaded; they add the right flags for the wasmtime version, or skip on 47+) scripts.

A Windows .cmd batch script example (replace `<test_images>` with your own test image folder first: cmd treats `<` and `>` as
redirection, so don't paste it as-is):

```
wasmtime --dir=. --dir=.. --dir=..\test_files --dir=<test_images>::/test_images --dir=<test_images>/bik::/bik basisu.wasm %*
```

A shell script example:

```
#!/usr/bin/env bash
wasmtime run --dir=. --dir=../test_files --dir=/path/to/test_images::/test_images --wasm threads=yes --wasi threads=yes ./basisu.wasm "$@"
```

### Example: run compression on a PNG to ETC1S

```
wasmtime run --wasm threads=yes --wasi threads=yes --dir=. basisu.wasm poster.png -stats
```

### Example: transcode a KTX2 file to .ktx/.png/etc.

```
wasmtime run --wasm threads=yes --wasi threads=yes --dir=. basisu.wasm poster.ktx2

```

---

## Notes

- WASI builds run inside a secure sandbox with no filesystem access unless explicitly granted via `--dir=`.
- **32-bit WASI memory limits:** Due to 32-bit WebAssembly linear memory limits, WASI builds enforce source-image caps of **`4 MiTexels`** (~4.2 MP, e.g. `2048×2048`) for `ASTC LDR`, `XUASTC LDR`, `ASTC HDR 6x6`, and `UASTC HDR 6x6i`, and **`12 MiTexels`** (~12.6 MP) for `ETC1S`, `UASTC LDR 4x4`, `UASTC HDR 4x4`, and `XUBC7`. For larger images in WebAssembly, use browser WASM64 builds or native binaries.
- The CMake configuration sets a larger stack size to support ASTC/UASTC compression.
- WASI SDK and Wasmtime can be installed anywhere; just update `WASI_SDK_PATH`.
- The Python WASM modules (`python/basisu_py/wasm/basisu_module_*.wasm`, `basisu_transcoder_module_*.wasm`) are WASI reactors (`-mexec-model=reactor`), not commands: a host must call their `_initialize` export exactly once (it runs the C++ global constructors) before calling any other export. The `basisu`/example `.wasm` executables are ordinary commands, run via `_start`. JS hosts (Node.js `node:wasi` and other JS WASI shims): use `wasi.initialize(instance)`, not `wasi.start(instance)`, since these reactor modules have no `_start`; the wasmtime CLI's `wasmtime run --invoke <export> ...` calls `_initialize` itself.

---

## The C API WASI modules

`basisu_module_st/_mt.wasm` (compressor, `bu_*` functions of `encoder/basisu_wasm_api.h`) and `basisu_transcoder_module_st/_mt.wasm` (transcoder, `bt_*` functions of `encoder/basisu_wasm_transcoder_api.h`) export the pure C API, documented on the wiki: [Common Definitions](https://github.com/BinomialLLC/basis_universal/wiki/Pure-C-API-Common-Definitions), [Compression](https://github.com/BinomialLLC/basis_universal/wiki/Pure-C-API-Compression), [Transcoding](https://github.com/BinomialLLC/basis_universal/wiki/Pure-C-API-Transcoding). `example_capi/example_capi.c` shows the whole API (built as `bin/example_capi_mt.wasm` / `_st.wasm`, an ordinary command: `wasmtime run --wasm threads=yes --wasi threads=yes --dir=. example_capi_mt.wasm`).

- Reactors: call `_initialize` once, then `bu_init()` / `bt_init(use_simd)`, before any other export (see the notes below).
- Memory: pass data through buffers allocated with the module's `bu_alloc()` / `bt_alloc()` (offsets into the module's linear memory), and copy results out of linear memory.
- 64-bit parameters: offsets, handles and `bu_compress_texture()`'s `flags_and_quality` are `uint64_t`, i.e. WASM `i64` parameters. JavaScript hosts must pass them as `BigInt` (for the flags, `BigInt(flags >>> 0)` plus any `BigInt` high bits, e.g. `1n << 41n` for `BU_COMP_FLAGS_NORMAL_MAP` or `1n << 42n` for `BU_COMP_FLAGS_XUBC7_EXACT_OPAQUE_ALPHA`; never `BigInt()` of a negative 32-bit Number, which sets the reserved bits 43-63 and fails). Python's wasmtime takes plain ints.
- Threads: the `_st` modules are single threaded: `BU_COMP_FLAGS_THREADED` / `BU_OPT_NUM_THREADS` have no effect, and `bt_is_job_pool_supported()` is false. The `_mt` modules need a host with wasi-threads (wasmtime 39: `--wasm threads=yes --wasi threads=yes`; 40-46 also need `--wasm shared-memory=yes`; wasmtime 47 and later removed wasi-threads and can't run them, see section 1); there the encoder uses up to 16 threads (8 by default, as WASI can't query the hardware thread count), and the transcoder's opt-in job pool (`bt_set_job_pool_threads()`, used by calls passing `BT_DECODE_FLAGS_ALLOW_JOB_POOL` / `BT_RT_ENCODE_FLAGS_ALLOW_JOB_POOL`) can be created in a threaded transcoder build (check `bt_is_job_pool_supported()`). `bt_get_capabilities()` reports what a module supports.
- Containers: the transcoder modules read KTX2 files (`bt_ktx2_*`) and .DDS files (`bt_dds_*`: BC1-BC7, BC6H and uncompressed sources, `BT_CAP_DDS`); see the comments in `encoder/basisu_wasm_transcoder_api.h`. Like a KTX2 handle, a DDS handle borrows the file buffer until `bt_dds_close()`. All DDS transcodes except BC6H → ASTC HDR 4x4 (which supports opt-in banded multithreading on large levels via `BT_DECODE_FLAGS_ALLOW_JOB_POOL` with non-overlapping buffers) are single-threaded per call.
- basisu_py's WASM fallback uses the `_st` modules.

---

## Summary

To build and run BasisU under WASI:

1. Install **Wasmtime** (39.0.0 for the multithreaded modules)
2. Install **WASI SDK**
3. Set **WASI_SDK_PATH**
4. Run **cmake** using the WASI toolchain in "build" directory
5. Build with **make**
6. Run using **wasmtime** with `--dir=` permissions on .wasm executables in "bin" directory

This produces a safe, portable, sandboxed version of the Basis Universal encoder that runs anywhere.

