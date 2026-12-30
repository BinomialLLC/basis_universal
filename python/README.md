Python support is still new and coming online, but is entirely functional.
The high-level `Encoder`/`Transcoder` classes cover the common cases (one source
image per encode, KTX2 and .DDS transcoding); the native and WASM modules also expose
the plain C `bu_*` (encoder) and `bt_*` (transcoder) APIs underneath. Not
everything the C++ API or the command line tool can do is reachable from Python
yet (e.g. arrays/cubemaps/video from the high-level `Encoder`, .basis
transcoding). The package (`basisu`, import name `basisu_py`) is not yet
published on PyPI — build the native extensions in-tree (below), use the
bundled single-threaded WASM fallback directly from the repo (`pip install numpy
wasmtime`), or build & install a local wheel with `python/build_wheel.py` (see
[WHEELS.md](WHEELS.md); PyPI package template: [README_PYPI.md](README_PYPI.md)).

The Python integration first tries to use native `.so` (Linux/macOS) or `.pyd`
(Windows) modules in `basisu_py/`. If they aren't built/installed for your Python
version, it falls back to the slower, single-threaded WASM modules under
`basisu_py/wasm/` (which require `wasmtime`). Native modules must match the
Python version you run (the package needs Python 3.11 or later). Backend
selection messages go to the `basisu_py.*` loggers at DEBUG level, the AUTO
mode fallback to WASM (with the reason) at INFO level (nothing is printed to
stdout).

Dependencies: the package needs numpy and wasmtime (for the WASM fallback).
Pillow is optional: it's only needed to pass Pillow images, so a caller who
does already has it. The example scripts need more: `rt_encode_image.py` and
`explode_dds_file.py` need Pillow, and `explode_ktx2_file.py` needs Pillow and
imageio (see the top of each script). `transcode_dds_file.py` needs only
basisu_py.

Viewer: `ktx2_viewer/ktx2_viewer.py file.ktx2|file.dds` is a key-driven
developer viewer (OpenGL 3.3 core or OpenGL ES 3.0+, so it also runs on ARM
Linux boards like the Raspberry Pi 5). It steps through every transcode target
both the file and the GPU/driver support, and shows the file's metadata; it
needs glfw, PyOpenGL, numpy and Pillow. See `ktx2_viewer/README.md`.

Raw memory I/O (`write_memory(ptr, data)`, low-level API): pass `bytes`,
`bytearray`, or a C-contiguous 1-D uint8 buffer (e.g. a 1-D numpy uint8
array); for anything else pass `arr.tobytes()`. The native modules copy the
buffer's raw bytes and raise `ValueError` for a non-C-contiguous buffer (an
empty buffer is fine). The WASM fallback copies `len(data)` elements one byte
each, so a 2-D array (`len()` is its row count) or a non-uint8 array fails or
writes different bytes than the native backend would.

API summary
-----------

```python
from basisu_py import Encoder, Transcoder, BasisTexFormat, TranscoderTextureFormat

enc = Encoder()
ktx2 = enc.compress(img, format=BasisTexFormat.cXUASTC_LDR_6x6, quality=75, effort=3)
print(enc.last_stats["rgb_avg_psnr"])

tr = Transcoder()
rgba = tr.decode_rgba(ktx2)                                        # HxWx4 uint8
bc7 = tr.transcode_tfmt(ktx2, TranscoderTextureFormat.TF_BC7_RGBA)  # GPU blocks
```

**Encoding** (`Encoder.compress(image, *, format=..., ...)`; everything after the image is keyword-only)

- `quality` 1-100 and `effort` 0-10: the unified quality/effort levels.
- `lrdo_level` 0-100 (0 = off): XUASTC LDR, plain ASTC LDR (LZ RDO: smaller after Zstd, use `KTX2_UASTC_ZSTD`) and XUBC7
  only, like the CLI's `-lrdo`.
- Other common options: `num_threads`, `swizzle`, `normal_map`, `key_values`, mipmaps, `ensure_divisible_by_4="replicate"`,
  `"resize"`, or `"point"` (make the width/height divisible by 4 for D3D BC textures, by edge duplication, a tent-filter
  resample that follows the mip clamp/wrap mode, or nearest-neighbor point sampling with no filtering,
  see [UnalignedBlockTexturesSupported](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_feature_data_d3d12_options8)).
- `last_stats` holds PSNR stats after each encode (`compute_stats=False` skips them).

**Transcoding** (`Transcoder`)

- Reads KTX2 files (`open()`) and .DDS files (`open_dds()`). Use the handle in a `with` block.
- Decodes to RGBA (`decode_rgba()`, `decode_rgba_hdr()`) or transcodes to GPU formats (`transcode_tfmt()`).
- Gives file info (`get_ktx2_info()`) and lists the formats a file can transcode to (`get_supported_formats()`).
- Also encodes plain images straight to GPU blocks with `rt_encode()` (no KTX2 file).

**Errors**

- `ValueError` / `TypeError`: bad arguments, checked before the library is called.
- `BasisuError` (a `RuntimeError`): library failures, including `BasisuEncodeError` and `BasisuTranscodeError`.

**Full details:** see [API_DETAILS.md](API_DETAILS.md) for every option, file format and edge case.

Building:

Under the repo's root directory - build the native `.so` modules on Linux/macOS (needs pybind11 and the
Python headers, e.g. on Ubuntu `sudo apt install pybind11-dev python3-dev`):

```sh
cmake -S . -B build_python -DCMAKE_BUILD_TYPE=Release -DBASISU_BUILD_PYTHON=ON
cmake --build build_python --target basisu_python basisu_transcoder_python -j
```

On Windows, run [`../build_python_win.bat`](../build_python_win.bat) from the repo root (or see [README_win.md](README_win.md) for step-by-step instructions).

Build the WASM modules (see the root's readme_wasi.md file for instructions on how to
install the WASI SDK and set `WASI_SDK_PATH`, which are required):

```
mkdir build_wasm_st
cd build_wasm_st
cmake .. -DCMAKE_TOOLCHAIN_FILE=$WASI_SDK_PATH/share/cmake/wasi-sdk.cmake -DCMAKE_BUILD_TYPE=Release -DBASISU_WASM_THREADING=OFF
make
```

Note: the Python WASM modules (basisu_module_st/mt.wasm, basisu_transcoder_module_st/mt.wasm) are WASI
reactors, not commands: a host must call their `_initialize` export exactly once (it runs the C++ global
constructors) before calling any other export. basisu_py's loaders do this.

---

Running Tests
-------------

The tests use pytest (`pip install pytest`) and generate their own test
images. From the "python" directory:

On Windows, use the same Python interpreter you built the `.pyd` modules for (e.g. `py -3.12`),
and set environment variables like `BASISU_PY_REQUIRE_BACKENDS` the cmd/PowerShell way (see [README_win.md](README_win.md)).

```
python3 -m pytest tests -rs
```

Each backend-dependent test runs once with the native and once with the WASM
backend. A backend that can't be loaded makes its tests skip (shown with the
reason by `-rs`); to make a missing backend a failure instead, list the
required backends:

```
BASISU_PY_REQUIRE_BACKENDS=native,wasm python3 -m pytest tests -rs
```

A required backend must also be current: a test that would skip because the
backend's library predates a feature fails for it instead. In source-tree runs
where you have also built the optional `*_mt.wasm` modules into
`basisu_py/wasm/`, requiring `wasm` also needs the `wasmtime` command line tool,
version 39.0.0 (40-46 also work; 47 and later dropped the wasi-threads support
the `*_mt.wasm` modules need, see readme_wasi.md section 1), on PATH or in
`~/tools` (for `tests/test_wasm_mt_modules.py`); without a usable one those 3
tests fail (when `*_mt.wasm` are absent, as on a clean checkout, those 3 tests
skip).

To test the package as installed rather than the source tree,
`test_installed_wheel.py` builds the wheel, checks that every package file is
in it, installs it into a new venv and runs a copy of the tests against it
(extra arguments go to pytest). It downloads nothing: it needs setuptools,
wheel, pytest and the runtime dependencies already installed.

```
BASISU_PY_REQUIRE_BACKENDS=native,wasm python3 test_installed_wheel.py <new work dir>
```

The per-platform wheels (`build_wheel.py`, and `test_installed_wheel.py --wheel` to test one) are described in WHEELS.md.

XUASTC LDR LRDO is a build option, so the tests accept a library without it;
set `BASISU_PY_EXPECT_LRDO=1` to make its absence a failure. (`pyproject.toml`
sets `testpaths` and `-rs`, so a plain `python3 -m pytest` works too.)

Add `--log-cli-level=INFO` to see sizes, PSNRs and other diagnostic output.

Standard KTX2 test files (not in this repository): set `BASISU_KTX2_TEST_FILES`
to the folder of the BC1-7/BC6H/ASTC HDR KTX2 test set (with its `bc7/`,
`astc_hdr_4x4/`, `astc_hdr_allsizes/` ... subfolders) to run
tests/test_ktx2_bc.py and the tracked file tests of
tests/test_ktx2_astc_hdr4x4.py, tests/test_ktx2_astc_hdr_allsizes.py (every
target of every 5x4-12x12 file, HIGH_QUALITY off/on, job pool off/on, against
astcenc's decode and the C++ transcoder's reference hashes) and
tests/test_wasm_native_match.py. (The tracked files are all 64x64 or smaller,
too small for 2 job pool bands (128 or 256 blocks each), so their "job pool on"
cases still transcode serially; multi-band threading is covered by
test_job_pool_edge_rule_and_bad_block and tests/test_threading_control.py
on synthesized mosaics.) Without it those tests skip (shown by
`-rs`, and the summary has a `NOT RUN:` line); with it a missing file fails; the ASTC HDR tests built in memory (DFD-flipped UASTC HDR 4x4 files,
crafted void extent blocks) always run.

Real-time encoding tests (tests/test_rt_encode.py): set `BASISU_EXE` to a
`basisu` tool binary to also compare `rt_encode()` byte for byte with
`basisu -rt_encode` (a path that isn't there fails). `BASISU_PY_DEBUG_MODULE=1` skips the few tests that
deliberately pass invalid arguments to the library, for a run with a Debug
native module (the library asserts on caller errors in Debug builds, so a
clean run shows the Python argument checks catch all of them).

Low-level tests (used while bringing up the codec), from the "python" directory.
On Windows, use the same Python interpreter you built the `.pyd` modules for (e.g. `py -3.12`):

- python3 -m lowlevel_test_native.basic_test  
- python3 -m lowlevel_test_native.test_transcoder_basic  
- python3 -m lowlevel_test_native.example_capi_python  
- python3 -m lowlevel_test_wasm.basic_test  
- python3 -m lowlevel_test_wasm.compress_test  
- python3 -m lowlevel_test_wasm.compress_test_float  
