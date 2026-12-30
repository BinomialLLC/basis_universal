`basis_wrappers.cpp` contains our JavaScript API (implemented via [Emscripten](https://emscripten.org/) bindings), a thin layer over our encoder and transcoder C++ APIs. As of Basis Universal v2.0 it supports optional WASM multithreading and WASM64.

Prebuilt versions of `basis_transcoder.js` and `basis_transcoder.wasm` are included in the `build/` folder, and are sufficient for local demos. To build the transcoder yourself, first install [Emscripten](https://webassembly.org/getting-started/developers-guide/) and [CMake](https://cmake.org/download/), then run [`../build.sh`](../build.sh) `transcoder` from `webgl/transcoder/` (or build manually with CMake):

```shell
cd webgl/transcoder/build/
emcmake cmake ../
make
```

### Module variants

The build makes the same variants as `webgl/encoder` plus a single-threaded SIMD module (`basis_transcoder_simd`); pick one at run time (as KTX2 Studio does for the encoder):

| Module | Needs | `.wasm` bytes (gzip -9) |
|---|---|---|
| `basis_transcoder` | WebAssembly | 1,628,745 (686,645) |
| `basis_transcoder_simd` | + WASM SIMD | 1,928,697 (757,384) |
| `basis_transcoder_threads` | + threads (see below) | 1,653,767 (696,374) |
| `basis_transcoder_threads_simd` | + threads, WASM SIMD | 1,953,887 (767,495) |
| `basis_transcoder_threads_wasm64` | + threads, WASM memory64 | 1,816,467 (728,500) |
| `basis_transcoder_threads_wasm64_simd` | + threads, memory64, WASM SIMD | 2,159,948 (807,142) |

(emsdk 6.0.10, Release `-O3`, default options: [Wuffs](https://github.com/google/wuffs) + WebP + HDR image input.) `basis_transcoder` and `basis_transcoder_simd` are unchanged by the threaded variants.

The threaded modules have the same global job pool API as the threaded encoder modules: `initializeBasisMT(n)` / `setGlobalJobPoolThreads(n)`
(n extra worker threads, at most `BASISU_WASM_PTHREAD_POOL_SIZE` = 16) and `getGlobalJobPoolThreads()`. **Shut the pool down before your page exits**
(`setGlobalJobPoolThreads(0)`; see the warning in [webgl/README.md](../README.md)). Then pass
`basisu_decode_flags.cDecodeFlagsAllowJobPool` to `KTX2File.transcodeImageWithFlags()` / `DDSFile.transcodeImageWithFlags()` / `ImageFile.transcodeImageWithFlags()` / `HDRImage.transcodeImageWithFlags()` (output is
identical to single threaded). The pool is the encoder library's `basisu::job_pool`, compiled from the header-only
`transcoder/basisu_job_pool.h` into these modules (they don't link the encoder library). They use `SharedArrayBuffer`, so the page must be
cross-origin isolated: serve it with `Cross-Origin-Opener-Policy: same-origin` and `Cross-Origin-Embedder-Policy: require-corp` (see
`webgl/webserver_cross_origin.py`), and check `crossOriginIsolated` before loading one. `-DBASISU_THREADS_ENVIRONMENT=web,worker,node` (default
`web,worker`) sets their `-s ENVIRONMENT`, e.g. to run them under node for tests. A page that loads a threaded module from a worker or a blob
must pass `mainScriptUrlOrBlob` (as `ktx2_studio/encode-worker.js` does for the encoder).

### Image file input (`ImageFile`)

The `ImageFile` API (`BASISU_IMAGE_INPUT`) and the vendored **Wuffs** file decoders (`BASISU_IMAGE_DECODER_WUFFS`) are **ON by default** (`transcoderSupportsImageInput()` is true; `-DBASISU_IMAGE_INPUT=OFF` disables Wuffs and makes `ImageFile` a stub; `-DBASISU_IMAGE_DECODER_WUFFS=OFF` keeps raw RGBA `ImageFile.fromRGBA32()` without file decoders). Use `isImageInputSupported(format)` to query which file formats are compiled in. See
[../README.md](../README.md#image-file-input-imagefile) for the API (including the channel swizzle: `transcodeImageWithFlags(dst, format, flags, swizzleR, swizzleG, swizzleB, swizzleA[, libjpegMethod[, yFlip]])`, the optional vertical flip `yFlip`,
`getSwizzledHasAlpha()`, `cImageSwizzleDefault`, and the mipmap chain: `getMipChainInfo(params)` / `transcodeMipChain(dsts, params)`) and how libjpeg-turbo and libjxl are built. Decoder options (`BASISU_IMAGE_DECODER_WUFFS` and `BASISU_SUPPORT_WEBP` are ON by default; `LIBJPEG`/`LIBJXL` are OFF by default):

```shell
emcmake cmake ../                                                                     # default: JPEG, PNG, WebP, QOI, TGA, BMP, GIF via Wuffs
emcmake cmake ../ -DBASISU_IMAGE_DECODER_WUFFS=OFF                                    # lean build: raw RGBA input only (no file decoders)
emcmake cmake ../ -DBASISU_SUPPORT_WEBP=OFF                                           # Wuffs without WebP
emcmake cmake ../ -DBASISU_IMAGE_DECODER_LIBJPEG=ON                                   # Wuffs + JPEG via libjpeg-turbo (fetched with git, built per variant)
emcmake cmake ../ -DBASISU_IMAGE_DECODER_LIBJXL=ON                                    # Wuffs + JPEG XL (LDR) via libjxl (fetched with git, built per variant)
```

For libjpeg-only input (JPEG only, no Wuffs), pass `-DBASISU_IMAGE_DECODER_WUFFS=OFF -DBASISU_IMAGE_DECODER_LIBJPEG=ON`: PNG, WebP, QOI, TGA, BMP, and GIF need Wuffs. CMake downloads libjpeg-turbo (and/or
libjxl) with git and builds it once per variant with that variant's flags (six builds), so all six modules get it from one configure (offline:
`-DFETCHCONTENT_SOURCE_DIR_LIBJPEG_TURBO=<checkout>`, `-DFETCHCONTENT_SOURCE_DIR_LIBJXL=<checkout>`). The options persist in the build directory's CMake cache, so use a separate build
directory for custom option combinations (or pass `--clean` to `../build.sh` to restore the defaults).

Measured `.wasm` sizes (emsdk 6.0.10, Release `-O3`, other options at their defaults, libjpeg-turbo 3.2.1 and libjxl 0.13.0 as fetched
and built by CMake; gzip -9 in parentheses), `basis_transcoder.wasm` / `basis_transcoder_simd.wasm` (the threaded variants grow by about the
same amounts):

| Options | basis_transcoder.wasm | basis_transcoder_simd.wasm |
|---|---|---|
| default (Wuffs + WebP + HDR) | 1,628,745 (686,645) | 1,928,697 (757,384) |
| `-DBASISU_SUPPORT_WEBP=OFF` | 1,549,291 (659,566) | 1,846,701 (730,195) |
| `-DBASISU_HDR_IMAGE_INPUT=OFF` | 1,618,843 (681,554) | 1,912,912 (751,693) |
| `-DBASISU_IMAGE_DECODER_WUFFS=OFF` (raw RGBA + HDR, no file decoders) | 1,363,810 (577,435) | 1,640,946 (640,601) |
| `-DBASISU_IMAGE_INPUT=OFF` (ImageFile stubs, HDR on) | 1,335,614 (565,011) | 1,606,261 (626,444) |
| `-DBASISU_IMAGE_INPUT=OFF -DBASISU_HDR_IMAGE_INPUT=OFF` (both stubs) | 1,323,973 (559,393) | 1,588,748 (620,292) |
| `-DBASISU_IMAGE_DECODER_WUFFS=OFF -DBASISU_IMAGE_DECODER_LIBJPEG=ON` (libjpeg-turbo only) | 1,625,693 (662,103) | 1,952,164 (736,037) |
| `-DBASISU_IMAGE_DECODER_WUFFS=OFF -DBASISU_IMAGE_DECODER_LIBJXL=ON` (libjxl only) | 1,981,886 (812,307) | 2,226,650 (853,310) |
| `-DBASISU_IMAGE_DECODER_LIBJPEG=ON -DBASISU_IMAGE_DECODER_LIBJXL=ON` (Wuffs + libjpeg-turbo + libjxl) | 2,508,696 (1,004,530) | 2,825,611 (1,065,488) |

### HDR pixel input (`HDRImage`)

`HDRImage` (your own float or half-float pixels to BC6H, ASTC HDR 4x4, RGB9E5, RGB16F or RGBA16F) is ON by default; `-DBASISU_HDR_IMAGE_INPUT=OFF`
makes it a stub. See [../README.md](../README.md#hdr-pixel-input-hdrimage).

### Strict Content-Security-Policy (no `unsafe-eval`)

By default, the generated JavaScript glue uses `new Function()` to build its
embind bindings at runtime. A Content-Security-Policy without `'unsafe-eval'`
blocks this, and module startup fails with an `EvalError`. To build glue that
never calls `eval()` or `new Function()`, add `-DNO_DYNAMIC_EXECUTION=ON`:

```shell
emcmake cmake ../ -DNO_DYNAMIC_EXECUTION=ON
make
```

This adds `-s DYNAMIC_EXECUTION=0` to the link flags of every target (all six variants). The
`.wasm` file does not change. The page still needs `'wasm-unsafe-eval'` in
`script-src` to compile the WebAssembly module. JavaScript-to-WASM calls use
embind's generic wrappers, which are slower per call than the default build's.

`-DEMBIND_AOT=ON` (generate the bindings at build time, as fast as the default
build) is OFF by default here and currently fails to link: the AOT step runs
the module's startup code in Emscripten's binding generator, where this
module's startup check of its JS helpers (`js_basisu_capture_intrinsics()`)
throws `ReferenceError: Emval is not defined`. CMake caches these options, so
pass `-DNO_DYNAMIC_EXECUTION=OFF` (or use a fresh build directory) to go back
to the default glue.
