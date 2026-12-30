# Basis Universal Transcoder Image API Test (`webgl/basisu_image`)

A lightweight WebGL test page for the transcoder's `ImageFile` (`basist::image_transcoder`) and `HDRImage` (`basist::hdr_image_transcoder`) APIs. It loads a JPEG, PNG, WebP, QOI, TGA, BMP, GIF, optional JPEG XL, `.exr`, or Ultra HDR JPEG, transcodes it to a chosen GPU texture format, displays the result, and reports transcode time, megapixels/sec, and PSNR.

- Formats are marked **GPU** only when the active WebGL context exposes their extension and enum; otherwise they are still transcoded, timed, and downloadable (display shows the source image with an overlay, PSNR n/a).
- The **WebGL info** panel reports the raw browser/driver strings, extensions, ASTC profiles, limits, and active decoder versions.

## Build the modules

The page loads image-enabled transcoder modules from `webgl/basisu_image/build/`. Build with [`webgl/build.sh`](../build.sh) ([Wuffs](https://github.com/google/wuffs) + WebP are ON by default; `libjpeg-turbo` and `libjxl` are opt-in):

```bash
cd webgl
./build.sh basisu_image                                                                    # Wuffs + WebP (default)
./build.sh basisu_image -DBASISU_IMAGE_DECODER_LIBJPEG=ON                                  # + libjpeg-turbo
./build.sh basisu_image -DBASISU_IMAGE_DECODER_LIBJPEG=ON -DBASISU_IMAGE_DECODER_LIBJXL=ON # all decoders
```

- For manual CMake flags, offline FetchContent overrides (`FETCHCONTENT_SOURCE_DIR_*`), and `.wasm` size tables, see [`../transcoder/README.md`](../transcoder/README.md). Pass `--clean` to `build.sh` (or explicit `-D...=OFF`) when turning off a previously cached decoder.
- **Optional HDR decoders:** `./build.sh basisu_exr` enables `.exr` input ([`basisu_exr`](../README.md#exr-files-basisu_exr), built by plain `./build.sh`); `./build.sh basisu_uhdr` enables Ultra HDR gain-map JPEGs ([`basisu_uhdr`](../README.md#ultra-hdr-jpeg-files-basisu_uhdr); without it they open as ordinary JPEGs).
- A Debug build goes in `build_debug/` and loads via `?debugmodule`.

## Serve it

Serve from the `webgl/` root (the page references `../ktx2_studio/`, `../exr/build/`, and `../uhdr/build/`):

```bash
cd webgl
python3 webserver_cross_origin.py
```

Open `http://localhost:8081/basisu_image/`. Multithreaded WASM requires COOP/COEP headers over HTTPS or `localhost` (`webserver_cross_origin.py` and `webgl/.htaccess` set them); without cross-origin isolation the page falls back to single-threaded modules.

## Module selection

Uses `wasm-feature-detect` to pick the fastest available `basis_transcoder{,_simd,_threads,_threads_simd,_threads_wasm64,_threads_wasm64_simd}.js` build with automatic fallback. Supports `?nothreads`, `?nosimd`, `?nowasm64`, and `?debugmodule` (shared with KTX2 Studio via `../url_options_help.js`); click **Help / About** in the header for clickable test links and active module details.

## Using it

- **Image input:** Pick a built-in test image (PNG, JPEG, WebP, QOI, TGA, BMP, GIF, optional JPEG XL, or direct-RGB JPEG for a subset of built-in images; falls back to PNG where a format isn't present) or open/drop a local file. Format is chosen strictly by file extension (`.jpg`/`.jpeg`/`.jfif`, `.png`, `.webp`, `.jxl`, `.qoi`, `.tga`, `.bmp`, `.gif`, `.exr`). **Loaded** shows the active URI with a **Copy URI** button.
- **Target format:** Grouped into **LDR** and **HDR** (only the active group for the current image is enabled). Changing any option re-transcodes automatically; **Re-run** repeats.
- **Decode options:** Select JPEG decoder (`auto` / `Wuffs` / `libjpeg`, when compiled in), `libjpeg` method (`auto` / `streaming` / `groups`), decode flags, **Swizzle** (per-channel `Default`/`R`/`G`/`B`/`A`/`0`/`255` applied right after decode), and **Flip Y** (vertical flip after swizzle; decodes full image into memory first, so very large JPEGs may require WASM64).
- **Mipmap generation:** Generates the full chain in one `transcodeMipChain()` call with **Box** (`2x2`) or **4-tap (`cr4`)** filter (see `image_mip_filter` in [`../../transcoder/basisu_transcoder.h`](../../transcoder/basisu_transcoder.h)), smallest-dimension limit, per-channel sRGB linear-light filtering, optional **Normal map** XYZ renormalization, and **Mip 0: Make divisible by 4** (`None` / `Replicate` / `Point resample`). Dragging the toolbar **Mip level** slider switches already-transcoded levels immediately.
- **Performance:** Toggle **Use threads** and total thread count (job-pool workers + calling thread, threaded modules only) and **Transcode 5 times** (median & best time/MP/s after warm-up; measures decode + encode only, excluding GPU upload/PSNR).
- **Analysis & PSNR:** Compares GPU-decoded readback against an API-generated RGBA32 reference (with identical swizzle/flip/mip settings) using Basis Universal's pooled MSE formula (0–100 dB, 3 decimals) over the format's stored channels (R for BC4/EAC R11, RG for BC5/EAC RG11, RGB vs. swizzled A for alpha-to-opaque, RGBA otherwise). Includes a resizable debug log panel mirrored to the browser console.
- **Display & View:** Switch between **Compressed**, **Source**, **Delta ×2 / ×4**, and an inferno **Error heat map** (all compared texel-for-texel against the block-padded source). Supports zoom (`0.5×–8×`, wheel/pinch), drag pan, point/bilinear upscaling, **Channel(s) to View** (`RGBA`/`RGB`/`R`/`G`/`B`/`A`, constrained to channels the format stores), checkerboard/solid alpha background, and **Reset view**.
- **Texture Download:** Packages the last transcode (including full mip chains) as `.DDS` (BC1/3/4/5/7, RGBA32, RGB565, BGR565, RGBA4444) or `.KTX` (KTX1, all formats), matching `basisu_image -dds/-ktx` byte-for-byte, with optional sRGB labeling where supported by the container.
- **Copy report & mobile layout:** **Copy report** exports device, GPU, module, and latest benchmark metrics; phones/tablets automatically switch to a compact touch-friendly layout.

## HDR images

Open an `.exr` or Ultra HDR JPEG, or choose **Procedural HDR**, a built-in `.exr`, or an Ultra HDR JPEG ([credits](assets/ultra_hdr/README.md)) from the sample list. Pixels are encoded via `HDRImage` ([API](../README.md#hdr-pixel-input-hdrimage)) to BC6H, ASTC HDR 4x4, RGB9E5, RGB16F, or RGBA16F (uses WebGL2 where available, else WebGL1).

- Unsupported GPU HDR formats are grayed out (BC6H needs `EXT_texture_compression_bptc`, ASTC HDR needs `WEBGL_compressed_texture_astc` HDR profile, RGB9E5 needs WebGL2, 16F needs half-float textures).
- **Exposure** (`2^-16` to `2^10`) scales linear values before sRGB clamp (display only, no tone mapping); **Display** switches between **Compressed** and **Source** (no PSNR/Delta/heat map).
- Mipmaps (box filter), Flip Y, div-4 promotion, threading, High quality (BC6H), timing, and `.DDS`/`.KTX` downloads work as for LDR.
- `.exr` files decode in a fresh `basisu_exr` instance per file; `.jpg` files try `basisu_uhdr` first and fall back to ordinary LDR JPEG if not Ultra HDR (Display P3 gamut is not color-converted). HDR `.jxl` files return an error.

## Known issues

- Safari 26.0–26.2: threaded modules can crash on WASM heap growth (WebKit bug); use `?nothreads`.
- Safari 27 disables WASM JIT and threads on plain `http://` pages other than `localhost` (Enhanced Security, WebKit bug 324968); benchmark Safari over HTTPS or `http://localhost`.
- EXIF orientation is not applied to JPEGs (libjxl applies orientation for `.jxl`; iOS converts HEIC to JPEG in the file picker).
