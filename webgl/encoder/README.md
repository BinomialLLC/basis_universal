Prebuilt versions of `basis_encoder.js` and `basis_encoder.wasm` are included in the `build/` folder, and are sufficient for local demos. Note the encoder also includes the transcoder. To build the encoder yourself, first install [Emscripten](https://webassembly.org/getting-started/developers-guide/) and [CMake](https://cmake.org/download/), then run [`../build.sh`](../build.sh) `encoder` from `webgl/encoder/` (or build manually with CMake):

```shell
cd webgl/encoder/build/
emcmake cmake ../
make
```

Requires a recent Emscripten: the build uses the standard `-pthread` and `-m64` (wasm64) flags, and the threaded builds pass `mainScriptUrlOrBlob` in `INCOMING_MODULE_JS_API`, which newer Emscripten no longer accepts by default. Tested with Emscripten 6.0.10; older versions may not build or run the threaded/wasm64 variants correctly.

### Image file input (`ImageFile`)

The `ImageFile` API (`BASISU_IMAGE_INPUT`) and the vendored **[Wuffs](https://github.com/google/wuffs)** file decoders (`BASISU_IMAGE_DECODER_WUFFS`) are **ON by default** (`transcoderSupportsImageInput()` is true; `-DBASISU_IMAGE_INPUT=OFF` disables Wuffs and makes `ImageFile` a stub; `-DBASISU_IMAGE_DECODER_WUFFS=OFF` keeps raw RGBA `ImageFile.fromRGBA32()` without file decoders). Use `isImageInputSupported(format)` to query which file formats are compiled in. See
[../README.md](../README.md#image-file-input-imagefile) for the API and how libjpeg-turbo is fetched and built (once per variant,
with that variant's flags; offline: `-DFETCHCONTENT_SOURCE_DIR_LIBJPEG_TURBO=<checkout>`). Decoder options (`BASISU_IMAGE_DECODER_WUFFS` is ON by default; `BASISU_SUPPORT_WEBP` and `LIBJPEG` are OFF by default; JPEG XL is transcoder-only):

```shell
emcmake cmake ../                                           # default: JPEG, PNG, QOI, TGA, BMP, GIF via Wuffs (WebP needs -DBASISU_SUPPORT_WEBP=ON)
emcmake cmake ../ -DBASISU_IMAGE_DECODER_WUFFS=OFF          # raw RGBA input only (no file decoders)
emcmake cmake ../ -DBASISU_IMAGE_DECODER_LIBJPEG=ON         # Wuffs + JPEG via libjpeg-turbo (fetched with git)
```

The options persist in the build directory's CMake cache, so use a separate build directory for image-enabled modules.

`-DBASISU_THREADS_ENVIRONMENT=web,worker,node` (default `web,worker`) sets the threaded targets' `-s ENVIRONMENT`, e.g. to run them under node
for tests.

Reference `basis_encoder.wasm` sizes (emsdk 6.0.10, Release `-O3`, libjpeg-turbo 3.2.1; measured prior to Wuffs becoming default): `-DBASISU_IMAGE_DECODER_WUFFS=OFF` (image API, no file decoders) 4,348,028 bytes and `-DBASISU_IMAGE_INPUT=OFF` (stubs) 4,325,328 bytes (both at `3cd5e562`); Wuffs + libjpeg-turbo 4,585,534 bytes (measured earlier). Enabling Wuffs alone (the current default) adds only a few KB since it is already linked by the encoder; the threaded variants grow by about the same amounts.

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

This adds `-s DYNAMIC_EXECUTION=0` to the link flags of every target (`basis_encoder`, the threaded, SIMD and wasm64 variants). The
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
