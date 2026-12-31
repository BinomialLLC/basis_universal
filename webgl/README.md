# Table of Contents
- [WebGL Examples](#webgl-examples)
- [KTX2 and DDS Studio (`ktx2_studio`)](#ktx2-and-dds-studio-ktx2_studio)
- [Texture Viewer (`texture_test`)](#texture-viewer-texture_test)
- [Texture Video Sample (`video_test`)](#texture-video-sample-video_test)
- [Transcoder Image API Test (`basisu_image`)](#transcoder-image-api-test-basisu_image)
- [Shader Deblocking (`shader_deblocking`)](#shader-deblocking-shader_deblocking)
- [glTF 2.0 3D Showcase (`gltf`)](#gltf-20-3d-showcase-gltf)
- [Image file input (ImageFile)](#image-file-input-imagefile)
- [HDR pixel input (HDRImage)](#hdr-pixel-input-hdrimage)
- [Testing and developing locally](#testing-and-developing-locally)

# WebGL Examples

Requires WebAssembly and WebGL support. The WebGL demos are hosted live [here](https://binomial.biz/). For sample image, texture, 3D model, HDRI, and video asset attributions and licenses across all demos, see [`image_license.txt`](image_license.txt).

To build the WebAssembly modules (transcoder, encoder, `basisu_image`, and `basisu_exr`) with [Emscripten](https://emscripten.org/) on Linux, WSL 2, or macOS, run [`webgl/build.sh`](build.sh) ([Wuffs](https://github.com/google/wuffs) image decoders are ON by default; `libjpeg-turbo` and `libjxl` are opt-in):

```bash
cd webgl
./build.sh                 # builds transcoder, encoder, basisu_image (Wuffs on), and basisu_exr
./build.sh transcoder      # only webgl/transcoder/build
./build.sh encoder         # only webgl/encoder/build
./build.sh basisu_image    # only webgl/basisu_image/build
./build.sh basisu_exr      # only webgl/exr/build
./build.sh basisu_uhdr     # optional (not built by default): webgl/uhdr/build (downloads libultrahdr)
./build.sh --help          # full list of options (-j, --clean, --slow, --test, --test-st, -D...)
./test_node.sh             # automated 12-module Node.js encode/transcode/SHA-256 parity tests
./test_node.sh --st-only   # fast (~5s) Node.js test of the 4 in-tree ST modules only
```

For manual CMake builds, module variants, and `.wasm` size tables, see [`transcoder/README.md`](transcoder/README.md), [`encoder/README.md`](encoder/README.md), and [`basisu_image/README.md`](basisu_image/README.md). The JavaScript bindings live in [`transcoder/basis_wrappers.cpp`](transcoder/basis_wrappers.cpp) (a thin layer over the C++ API).

After `initializeBasis()`, `Module.transcoderSIMDEnabled()` reports whether WASM SIMD is active (`_simd` builds) and `Module.transcoderSIMDKind()` returns `"WASM SIMD"` or `"none"`.

---

## KTX2 and DDS Studio (`ktx2_studio`)

Live demo: [`ktx2_studio/index.html`](https://binomial.biz/ktx2_studio/)

Full-featured `.KTX2`/`.DDS` browser encoder, transcoder, and visual inspector exposing most of the C++ compression and transcoding API. Load a `.PNG`/`.JPG`/`.EXR`/`.HDR` (or browser-decoded image), click **Encode!** to generate a `.ktx2` or `.dds` in memory, toggle GPU formats in real time, inspect PSNR/delta views, and download the output. Open the browser console and enable the **Debug** checkbox for verbose encoder logs. A **WASM64-capable browser** (such as Chrome, Edge, or Firefox) with WASM multithreading is recommended — especially for larger XUASTC LDR encodes — though it also runs under plain 32-bit WASM with lower resolution limits due to available memory.

![Screenshot showing the KTX2 Studio demo](ktx2_studio/preview.png)

### Multithreading (threaded encoder and transcoder builds)

Each WASM module instance owns at most ONE persistent global job pool, managed explicitly by the caller:

* `initializeBasis()`: one-time init, single-threaded (no job pool).
* `initializeBasisMT(n)`: `initializeBasis()` + `setGlobalJobPoolThreads(n)`.
* `setGlobalJobPoolThreads(n)`: creates, resizes, or destroys the pool with `n` *extra* worker threads (`0` = no pool, clamped to `BASISU_WASM_PTHREAD_POOL_SIZE`). Returns `false` if uninitialized or busy. Resizing blocks for at least ~50 ms, so resize lazily before work rather than on every UI event.
* `getGlobalJobPoolThreads()`: current number of extra worker threads (`0` = no pool).

> **Warning: shut the job pool down before your page exits.** Call `Module.setGlobalJobPoolThreads(0)` on `pagehide` (`window.addEventListener('pagehide', () => Module.setGlobalJobPoolThreads(0))`) and before `Worker.terminate()`; recreate the pool on `pageshow` / next threaded call. Otherwise Safari leaves worker threads alive across reloads ([WebKit bug 328618](https://bugs.webkit.org/show_bug.cgi?id=328618)).

Threaded modules (`basis_encoder_threads*`, `basis_transcoder_threads*`) require a cross-origin isolated page (COOP/COEP headers). In non-threaded modules these functions are no-ops and `BASISU_WASM_PTHREAD_POOL_SIZE` is `0`.

Where the global job pool is used (always pass threading flags only when `getGlobalJobPoolThreads() > 0`):

* `BasisEncoder.controlThreading(enable)`: enables threaded `encode()` / `encodeToDDS()`.
* `ImageFile.transcodeImageWithFlags()` / `HDRImage.transcodeImageWithFlags()` with `basisu_decode_flags.cDecodeFlagsAllowJobPool`: parallel block encoding (and libjxl decoding); output bytes are identical regardless of thread count.
* `KTX2File.transcodeImageWithFlags()` / `DDSFile.transcodeImageWithFlags()` with `basisu_decode_flags.cDecodeFlagsAllowJobPool`: opt-in parallel transcoding for XUASTC LDR, XUBC7, ASTC LDR, UASTC LDR 4x4, ETC1S HQ chroma filtering, UASTC/ASTC HDR, and BC6H → ASTC HDR 4x4 on sufficiently large levels (tiny levels ≤ 64 source blocks stay single-threaded; exact per-codec banding thresholds are defined in [`../transcoder/basisu_transcoder.h`](../transcoder/basisu_transcoder.h)). `transcodeImage()`, `exportToDDS()`, and `exportToKTX()` remain single-threaded.

### BC7 exact opaque alpha & channel selection

* **BC7 exact opaque alpha** (off by default; ensures fully opaque 4x4 blocks decode alpha to `255` instead of `254`):
  * Encoding: `BasisEncoder.setXUBC7ExactOpaqueAlpha(bool)` (`-xubc7_exact_opaque_alpha`) and `BasisEncoder.setDDSBC7ExactOpaqueAlpha(bool)` (`-bc7_exact_opaque_alpha`).
  * Transcoding: `basisu_decode_flags.cDecodeFlagsBC7ExactOpaqueAlpha` in `transcodeImageWithFlags()`, `exportToDDS()`, and `exportToKTX()` (applies to UASTC LDR 4x4, XUASTC LDR, ASTC LDR, and re-encoded DDS/KTX2 sources; automatically disables XUASTC LDR fast direct BC7 paths).
* **Channel selection** (`channel0`, `channel1`, optional trailing pair; `0–3` = R/G/B/A, `-1` = auto): selects source channels for BC4/EAC R11 (`channel0`) and BC5/EAC RG11 (both) on `KTX2File`, `DDSFile`, `BasisFile`, `exportToDDS()`/`exportToKTX()`, and low-level UASTC/ETC1S transcoders (ignored by HDR sources and same-format copies; returns `false`/`0` on out-of-range values or channel 3 on opaque ETC1S). `ImageFile` uses a full 4-channel swizzle instead.

---

## Texture Viewer (`texture_test`)

Live demo: [`texture_test/index.html`](https://binomial.biz/texture_test/)

Standalone, transcoder-only WebGL2 reference viewer and diagnostic tool for `.KTX2`, `.basis`, and `.DDS` textures (automatic WASM64/WASM32 + threads + SIMD selection):

* **Full v3.0 codec & target matrix:** All 14 ASTC/XUASTC LDR block sizes (`4x4`–`12x12`), XUBC7, UASTC LDR/HDR, ASTC HDR (`4x4`–`12x12`), ETC1S (HQ chroma), and raw BC1–BC7/BC6H → native GPU formats plus RGBA32/RGBA16F fallbacks.
* **2D & 3D Preview modes:** Inspect mip levels, cubemap faces, and array layers in 2D, or preview mipmapped textures on 6 procedural 3D meshes with anisotropic filtering, GPU/CPU deblocking diagnostics (split compare, delta, edge mask, anisotropic 3D LOD), HDR exposure/tone mapping, channel views, and synthetic 32bpp block-grid tests.

![Screenshot showing a basis texture rendered as a 2D image in a webpage.](texture_test/preview.png)

See [`texture_test/README.md`](texture_test/README.md) for URL options and deployment details.

---

## Texture Video Sample (`video_test`)

Live demo: [`video_test/index.html`](https://binomial.biz/video_test/)

Real-time WebGL2/WebGL1 playback of LDR `.ktx2` and `.basis` texture videos (XUASTC LDR `4x4`–`12x12`, XUBC7, UASTC LDR 4x4, ETC1S) with multithreaded WASM transcoding, GPU shader vs. CPU deblocking, and local/custom asset loading. See [`video_test/README.md`](video_test/README.md) and [the texture video wiki page](https://github.com/BinomialLLC/basis_universal/wiki/Encoding-ETC1S-and-XUASTC-LDR-Texture-Video).

<img width="1185" height="610" alt="Texture Video Sample screenshot" src="https://github.com/user-attachments/assets/1da64bbe-f74f-4650-8a35-729e2fe74f7c" />

---

## Transcoder Image API Test (`basisu_image`)

Live demo: [`basisu_image/index.html`](https://binomial.biz/basisu_image/)

WebGL test page for the transcoder's `ImageFile` and `HDRImage` APIs: loads JPEG, PNG, WebP, QOI, TGA, BMP, GIF, optional JPEG XL, `.exr`, and Ultra HDR JPEG inputs, transcodes directly to GPU texture formats (with optional swizzle, Y-flip, and mipmap generation), and reports timing, MP/s, PSNR/delta/heat-map diagnostics, and `.DDS`/`.KTX` downloads. See [`basisu_image/README.md`](basisu_image/README.md).

---

## Shader Deblocking (`shader_deblocking`)

Live demo: [`shader_deblocking/index.html`](https://binomial.biz/shader_deblocking/)

WebGL2 browser port of the native `shader_deblocking_glfw` sample ([`shader_deblocking/index.html`](shader_deblocking/index.html)). Transcodes every mip level of a `.ktx2` texture to a GPU format (ASTC → BC7 → ETC1/ETC2 → RGBA32 fallback) and renders a quad or cube with the mipmap-aware GLSL ES 3.00 (`dFdx`/`dFdy`) block-edge deblocking shader, toggleable filtering, and edge visualization.

---

## glTF 2.0 3D Showcase (`gltf`)

Live demo: [`gltf/index.html`](https://binomial.biz/gltf/)

Modern Three.js WebGL2 glTF 2.0 (`KHR_texture_basisu`) viewer powered by the standalone Apache 2.0 `BasisV3KTX2Loader` and `BasisV3ImageLoader` ES modules (zero vendored third-party JS via ES `<script type="importmap">`), with 9 showcase models (5 LDR PBR + 4 HDR IBL) and side-by-side `.ktx2` vs. MozJPEG / Lossless & Near-Lossless WebP comparison. See [`gltf/README.md`](gltf/README.md) for drop-in loader usage and full asset attribution/licenses.

---

## Image file input (ImageFile)

`ImageFile` (`basist::image_transcoder`) transcodes `.jpg`, `.png`, `.webp`, `.qoi`, `.tga`, `.bmp`, `.gif`, optional LDR `.jxl`, or raw RGBA8 pixels straight to GPU formats (BC1/2/3/4/5/7, ASTC 4x4, ETC1, ETC2 RGB/RGBA, EAC R11/RG11, PVRTC1 4bpp, RGBA32, RGB565, BGR565, RGBA4444) — either one level or a full mipmap chain in one call.

* **Default decoders & CMake options:** `BASISU_IMAGE_INPUT` and vendored **Wuffs** (`BASISU_IMAGE_DECODER_WUFFS`) are **ON by default** (`BASISU_SUPPORT_WEBP` is ON in transcoder, OFF in encoder). `BASISU_IMAGE_DECODER_LIBJPEG` (libjpeg-turbo) and `BASISU_IMAGE_DECODER_LIBJXL` (libjxl, transcoder-only) are **OFF by default** and fetched via CMake FetchContent when enabled. See [`transcoder/README.md`](transcoder/README.md) for CMake flags, offline FetchContent overrides, `.wasm` sizes, and required IJG/libjxl attribution notices (and [`../BUILDING.md`](../BUILDING.md) for an overview of all repo builds).
* **Runtime feature checks:** `Module.transcoderSupportsImageInput()`, `Module.isImageInputSupported(format[, decoder])`, `Module.getImageLibJPEGVersion()`, `Module.getImageLibJXLVersion()`, `Module.cImageMaxJXLDimension` (`8192`).

```js
const { ImageFile, image_format, transcoder_texture_format } = Module;
if (Module.transcoderSupportsImageInput() && Module.isImageInputSupported(image_format.cJPEG.value)) {
  const img = new ImageFile(new Uint8Array(arrayBuffer), image_format.cJPEG.value);
  if (img.isValid()) {
    const fmt = transcoder_texture_format.cTFBC7_RGBA.value;
    const dst = new Uint8Array(img.getImageTranscodedSizeInBytes(fmt));
    if (img.transcodeImageWithFlags(dst, fmt, 0)) { /* upload dst: img.getWidth() x img.getHeight() */ }
  }
  img.close(); img.delete();
}
```

Key API & options (pass enum `.value` numbers; full pipeline details in [`../transcoder/basisu_transcoder.h`](../transcoder/basisu_transcoder.h)):

```js
// Constructors (copy input bytes/pixels into WASM memory):
const img = new Module.ImageFile(data /*Uint8Array*/, format /*image_format.c*.value*/[, decoder /*jpeg_decoder.c*.value*/]);
const raw = Module.ImageFile.fromRGBA32(pixels /*Uint8Array*/, width, height[, srgb /*default true*/]);

// Single level:
img.transcodeImageWithFlags(dst, format, flags[, swizzleR, swizzleG, swizzleB, swizzleA[, libjpegMethod[, yFlip]]]);

// Mipmap chain (one decode, all levels; every params key is optional):
const p = {
  format: transcoder_texture_format.cTFRGBA32.value, flags: 0, swizzle: [-1, -1, -1, -1], yFlip: false,
  div4Mode: Module.image_mip0_div4_mode.cNone.value, // cNone | cReplicate | cPointResample
  smallestDimension: 1, maxLevels: 0,                // 0 = no limit (up to cImageMaxMipLevels = 16)
  srgbMask: Module.cImageMipSRGBMaskRGB,             // bitmask: None=0, RGB=7, RGBA=15
  fixup: Module.image_mip_fixup.cNone.value,         // cNone | cNormalizeXYZ
  filter: Module.image_mip_filter.cBox.value         // cBox (2x2) | cCR4 (4-tap Catmull-Rom)
};
const info = img.getMipChainInfo(p);
const dsts = info.levels.map((l) => new Uint8Array(l.sizeInBytes));
img.transcodeMipChain(dsts, p /* , rowPitches */);
```

* **Caller specifies format:** Never auto-detected from bytes. Always call both `close()` and `delete()`.
* **Queries:** `isValid()`, `getWidth()`, `getHeight()`, `getNumComps()`, `getHasAlpha()`, `isSRGB()`, `isHDR()`, `isAlphaPremultiplied()`, `getFormat()`, `getDecoder()`, `getSwizzledHasAlpha(r, g, b, a)`, `isTranscodeFormatSupported(fmt)`, `getImageTranscodedSizeInBytes(fmt)`, `startTranscoding()`.
* **Swizzle & `yFlip`:** 4 output slots (`0–3` = R/G/B/A, `cImageSwizzleDefault` = `-1`, `cImageSwizzleZero` = `4`, `cImageSwizzleOne` = `5`) applied right after decode, before `yFlip` and encoding. `yFlip` decodes the full image into WASM memory first (ignoring `libjpegMethod`).
* **Flags & formats:** Uses `HighQuality`, `NoFullETC2Encoder`, `BC7ExactOpaqueAlpha`, `AllowJobPool`, and `TranscodeAlphaDataToOpaqueFormats`. PVRTC1 requires power-of-2 dimensions. `dst` is untouched on failure (`0`).
* **JPEG XL (`cJXL`):** LDR only (`isHDR()` returns `true` for HDR files and transcoding refuses them), capped at `8192 × 8192`; large lossless JXL images can peak near 1.7 GB (prefer a WASM64 build).
* See [`basisu_image/README.md`](basisu_image/README.md) for interactive testing of all options.

---

## HDR pixel input (HDRImage)

`HDRImage` (`basist::hdr_image_transcoder`, ON by default; `-DBASISU_HDR_IMAGE_INPUT=OFF` stubs it) encodes caller-supplied linear-light Float32 or Half-Float RGB/RGBA pixels directly to **BC6H**, **ASTC HDR 4x4**, **RGB9E5**, **RGB16F**, or **RGBA16F** (single level or mipmap chain). Decode `.exr` or Ultra HDR files first (see below).

```js
const { HDRImage, transcoder_texture_format } = Module;
const img = HDRImage.fromFloat32(pixels, width, height, 4); // Float32Array, 3 or 4 comps (or HDRImage.fromHalf(uint16s, ...))
if (img.isValid()) {
  const fmt = transcoder_texture_format.cTFBC6H.value;
  const dst = new Uint8Array(img.getImageTranscodedSizeInBytes(fmt));
  if (img.transcodeImageWithFlags(dst, fmt, 0)) { /* upload dst */ }
}
img.close(); img.delete();
```

* **API:** `transcoderSupportsHDRImageInput()`, `HDRImage.fromFloat32(pixels, w, h, numComps[, rowPitch])`, `HDRImage.fromHalf(...)`, `HDRImage.getMaxValue(fmt)`, `img.transcodeImageWithFlags(dst, fmt, flags[, div4Mode[, yFlip]])`, and `getMipChainInfo(p)` / `transcodeMipChain(dsts, p[, rowPitches])` (same params as `ImageFile` without `swizzle`/`srgbMask`/`fixup`/`filter`).
* **Rules:** Pixels are copied into WASM memory (1–16384 per side, total < 4 GiB; use WASM64 for very large images). Alpha is ignored (written as `1.0` for RGBA16F/ASTC). Negative/NaN values become `0`; bright/infinite values clamp to `HDRImage.getMaxValue(fmt)` (BC6H/16F: `65504`, RGB9E5: `65408`, ASTC HDR 4x4: `65216`). Supported flags: `cDecodeFlagsHighQuality` (BC6H) and `cDecodeFlagsAllowJobPool`.

### EXR files (basisu_exr)

`webgl/exr` builds a small standalone WASM32 module (~200 KB, no threads, separate from transcoder/encoder) using `tinyexr`:

```js
const exr = await BASISU_EXR();        // exr/build/basisu_exr.js
const r = exr.decodeEXR(fileBytes);    // Uint8Array -> { width, height, pixels /* Float32Array, RGBA */ } or null
const img = r && Module.HDRImage.fromFloat32(r.pixels, r.width, r.height, 4);
```

Returns `null` if unreadable, >16384 on a side, or exceeding the 2 GB heap. Instantiate a fresh module and catch exceptions for untrusted files.

### Ultra HDR JPEG files (basisu_uhdr)

`webgl/uhdr` builds an optional standalone WASM32 module (~430 KB, built only via `./build.sh basisu_uhdr`) using [libultrahdr](https://github.com/google/libultrahdr) 2.0.2 (HEIF/LGPL support excluded). Offline builds: run `embuilder build libjpeg` once online, then pass `-DFETCHCONTENT_SOURCE_DIR_LIBULTRAHDR=<checkout>`.

```js
const uhdr = await BASISU_UHDR();          // uhdr/build/basisu_uhdr.js
const r = uhdr.decodeUltraHDR(fileBytes);  // -> { width, height, halfs /* Uint16Array, RGBA */, gamut, maxBoost }, { error }, or null
const img = r && r.halfs && Module.HDRImage.fromHalf(r.halfs, r.width, r.height, 4);
```

Returns `null` if not a usable Ultra HDR JPEG (or >8192 per side; fall back to ordinary JPEG), or `{ error }` on decode failure. Output is linear-light HDR (`1.0` = SDR white) in the file's gamut.

**Licenses:** `libultrahdr` is MIT/Apache-2.0, its bundled `image_io` is Apache-2.0, and Emscripten's `libjpeg` port is under the IJG license. Any distributed `basisu_uhdr.wasm` must carry those licenses and both notices: *"This software is based in part on the work of the Independent JPEG Group."* and *"This product includes Gain Map technology under license by Adobe."*

---

## Testing and developing locally

Serve from the `webgl/` root with Cross-Origin Isolation headers (`COOP`/`COEP`) so WebAssembly multithreading (`SharedArrayBuffer`) is enabled:

```bash
cd webgl
python3 webserver_cross_origin.py
```

Then open `http://localhost:8081/` (see also [`start_webserver.sh`](start_webserver.sh) and [`webserver_cross_origin.py`](webserver_cross_origin.py)). A plain static server (e.g. `python3 -m http.server 8000`) also works, with demos automatically falling back to single-threaded WASM modules.

### Automated Node.js WASM test suite (`test_node.sh`)

[`webgl/test_node.sh`](test_node.sh) (also invoked by `./build.sh --test` and `./build.sh --test-st`) runs the full 12-module Node.js suite (4 in-tree single-threaded modules + 8 temporary Node-enabled multithreaded / WASM64 builds) or the fast 4-module `--st-only` subset:

- **WASM64 shared-memory capability check:** The full 12-module suite requires a Node.js runtime that supports Emscripten's shared 64-bit WebAssembly memory descriptor (`new WebAssembly.Memory({ address: "i64", initial: 1n, maximum: 2n, shared: true })`). Even after sourcing `emsdk_env.sh`, the SDK exports `$EMSDK_NODE` without necessarily prepending it ahead of an earlier system Node on `PATH` (for example, Ubuntu system Node `22.22.1` can still precede `$EMSDK_NODE` `24.19.0`).
- **Automatic runtime selection:** Before compiling any temporary modules, `test_node.sh` probes `node` on `PATH` first and automatically falls back to `$EMSDK_NODE` if the `PATH` runtime lacks shared WASM64 memory support (printing the rejected runtime and selected executable). If neither supports it, the script exits early with an error rather than failing mid-suite or silently downgrading. To select `$EMSDK_NODE` explicitly for one command without editing your shell profile, run `PATH="$(dirname "$EMSDK_NODE"):$PATH" ./test_node.sh`.
- **Single-threaded reduced coverage (`--st-only`):** `./test_node.sh --st-only` (and `./build.sh --test-st`) tests only the 4 in-tree single-threaded modules (`basis_transcoder`, `basis_transcoder_simd`, `basis_encoder`, `basisu_exr`) plus the PVRTC UI and glTF loader tests, so it does not require shared WASM64 memory or an Emscripten SDK.
