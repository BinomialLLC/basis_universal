# Basis Universal — WebGL LDR Texture Video Test (`webgl/video_test/`)

Real-time browser transcoding and playback of LDR `.ktx2` and `.basis` texture videos directly to GPU texture formats (all 14 LDR ASTC footprints `4x4`–`12x12`, BC7, BC1/BC3/BC4/BC5, ETC2, PVRTC1, ETC1, and uncompressed RGBA32/RGB565 fallback) using the Basis Universal C++ transcoder compiled to WebAssembly.

## Running Locally (COOP/COEP for Multithreaded WASM)

Browsers require Cross-Origin Isolation (`Cross-Origin-Opener-Policy: same-origin` and `Cross-Origin-Embedder-Policy: require-corp`) over `localhost` or HTTPS to enable `SharedArrayBuffer` / WebAssembly pthreads:

```bash
cd webgl
python3 webserver_cross_origin.py
```

Then open **http://localhost:8081/video_test/** in your browser. Without COOP/COEP headers, the page automatically falls back to the single-threaded SIMD/scalar WASM module.

## Encoding Texture Videos (Basis Universal v3.0 CLI)

Extract numbered frames with `ffmpeg` and encode with `basisu`:

```bash
ffmpeg -i "clip.mp4" pic%04d.png

# XUASTC LDR (.ktx2, 12x12 blocks, 24 FPS, DeblockFilterID=1 by default on >=10x8)
basisu -ktx2 -tex_type video -multifile_printf "pic%04u.png" -multifile_num 600 -multifile_first 1 \
  -xuastc_ldr_12x12 -quality 75 -effort 3 -ktx2_animdata_duration 1 -ktx2_animdata_timescale 24

# XUBC7 (.ktx2, 24 FPS)
basisu -ktx2 -tex_type video -multifile_printf "pic%04u.png" -multifile_num 600 -multifile_first 1 \
  -xubc7 -quality 80 -effort 3 -ktx2_animdata_duration 1 -ktx2_animdata_timescale 24

# ETC1S (.ktx2, 24 FPS)
basisu -ktx2 -tex_type video -multifile_printf "pic%04u.png" -multifile_num 600 -multifile_first 1 \
  -etc1s -quality 50 -effort 2 -ktx2_animdata_duration 1 -ktx2_animdata_timescale 24
```

- **FPS metadata:** `.ktx2` defaults `KTXanimData` to 15 FPS unless `-ktx2_animdata_duration` and `-ktx2_animdata_timescale` are provided. For `.basis` container output, pass `-basis -framerate 24` (sets `usPerFrame`).
- **Custom local test files:** Drop any `.ktx2` or `.basis` file into `webgl/video_test/assets/` (when served with HTML directory listings enabled, as `webserver_cross_origin.py` does) and reload — it automatically appears under the **Videos** category at the top of the Sample dropdown and plays first. You can also drag and drop any local `.ktx2`/`.basis` file onto the page or click **Open file…**.

## Key Integration Notes for External Developers

- **`KTX2File` vs. `BasisFile` APIs:** Both constructors copy the input `Uint8Array` into WASM memory, expose `isValid()`, require `startTranscoding()` before transcoding, and require calling **both** `close()` and `delete()` to avoid WASM heap leaks. `KTX2File` maps video frames to array layers (`level = 0, layer = frameIdx, face = 0`, using `Math.max(1, ktx2.getLayers())` since single-image files report `0`); `BasisFile` maps video frames to `imageIndex` (`frameIdx, level = 0`).
- **Deblocking without double-deblocking:** Large XUASTC/ASTC LDR block sizes (e.g., `10x10`, `12x12`) set `DeblockFilterID=1`. Leaving decode flags as `0` tells the transcoder to CPU-deblock on non-passthrough targets — which would double-deblock if a GPU shader also ran. This sample always passes an explicit flag (`cDecodeFlagsNoDeblockFiltering` or `cDecodeFlagsForceDeblockFiltering`), queries `willDeblock(format, decodeFlags)` authoritatively (handling native NxN ASTC passthrough vs. ASTC 4x4 re-encodes with built-in CPU deblocking), and uses KTX2 Studio's 2D RGBA block-edge shader when GPU deblocking is active. For **3D mipmap-aware GPU deblocking** (`dFdx`/`dFdy`), see [`../shader_deblocking/`](../shader_deblocking/).
- **Per-frame GPU upload:** Uses `compressedTexSubImage2D` for ASTC, BC1–7, and ETC2 to avoid per-frame texture storage reallocation, and `compressedTexImage2D` for ETC1 and PVRTC1 (where WebGL forbids `compressedTexSubImage2D`). Large ASTC footprints pad textures to block multiples (e.g., `256×256` `12x12` → `264×264` NPOT), cropped via `u_uvScale` and clamped via `uvBounds` so `GL_LINEAR` never bleeds padded borders.
- **sRGB vs. UNORM:** This 2D viewer uploads UNORM formats and writes directly to an sRGB canvas. In a linear-lighting 3D/PBR engine (Three.js, Babylon.js, etc.), check `ktx2File.isSRGB()` and upload sRGB color textures using `COMPRESSED_SRGB8_*` WebGL enums (keeping UNORM for linear data such as normal maps or masks).
- **WASM thread pool cleanup:** Call `Module.setGlobalJobPoolThreads(0)` on `pagehide` so idle Emscripten pthreads do not leak across reloads (notably in Safari / WebKit), and only pass `cDecodeFlagsAllowJobPool` when `getGlobalJobPoolThreads() > 0`.
- **URL options:** Pass `?file=<url>` (or `?sample=<url>`) to auto-load a specific `.ktx2`/`.basis` file, and click **Help / About** in the page header for clickable links to test `?nothreads`, `?nosimd`, `?nowasm64`, `?nowebgl`, and `?debugmodule`.
