# Basis Universal — glTF 2.0 (`KHR_texture_basisu`) LDR & HDR Showcase

A lightweight WebGL2 glTF 2.0 showcase demonstrating reusable integration of the **Basis Universal WASM transcoder** (`../transcoder/build/basis_transcoder*.js`, zero encoder footprint) with modern Three.js (**r155+**, or **r163+** for `scene.environmentIntensity`; tested on **r174** via ES `<script type="importmap">` — zero vendored third-party JS).

## Reusable Loader (`basis_v3_ktx2_loader.js` + `.d.ts`)

`BasisV3KTX2Loader` is a standalone **Apache 2.0** ES module (TypeScript types in [`basis_v3_ktx2_loader.d.ts`](basis_v3_ktx2_loader.d.ts)) that implements Three.js's `GLTFLoader.setKTX2Loader()` contract and supports standalone `.ktx2` and `.basis` (**2D, Cubemap, 2D Array**) loads:

```js
import * as THREE from 'three';
import { GLTFLoader } from 'three/addons/loaders/GLTFLoader.js';
import { BasisV3KTX2Loader } from './basis_v3_ktx2_loader.js';

// Share a single BasisV3KTX2Loader instance across your app / React Three Fiber scenes
const ktx2 = new BasisV3KTX2Loader()
   .setTranscoderPath('/basis/') // directory holding basis_transcoder*.{js,wasm}
   .setWorkerLimit(4)            // 0 = single-threaded; default 7 (bounded by hardwareConcurrency - 1)
   .setOptions({ anisotropy: 4 })
   .detectSupport(renderer);

// In TypeScript with @types/three: gltfLoader.setKTX2Loader(ktx2 as unknown as KTX2Loader);
const gltfLoader = new GLTFLoader().setKTX2Loader(ktx2);
const gltf = await gltfLoader.loadAsync('assets/boombox_v3.glb');
scene.add(gltf.scene);

// Upright HDR IBL from a standard top-down equirectangular (or cubemap) .ktx2 / .basis
const pmrem = new THREE.PMREMGenerator(renderer);
const hdrTex = await ktx2.loadAsync('assets/studio_small_09_hdr.ktx2');
const envRT = ktx2.createPMREM(renderer, pmrem, hdrTex);
const nitScale = hdrTex.userData.basisInfo.ldrHdrScale; // 1.0 for native HDR; 1/nitMult for upconverted LDR->HDR
hdrTex.dispose(); // source texture is no longer needed after PMREM baking

scene.environment = envRT.texture;
scene.environmentIntensity = nitScale;
scene.background = envRT.texture;
scene.backgroundIntensity = nitScale;
scene.backgroundBlurriness = 0.03;
```

### Key Features & Configurability
- **WASM32 + threads + SIMD default:** Automatically picks `basis_transcoder_threads_simd.js` on COOP/COEP servers (or falls back to single-threaded SIMD/scalar on static hosts), with opt-in `{ wasm64: true }` and Safari `pagehide`/`pageshow` job-pool cleanup.
- **Full LDR & HDR codec matrix:** **XUASTC LDR (`4×4..12×12`)**, **XUBC7**, **ASTC LDR/HDR**, **UASTC LDR/HDR**, **ETC1S** (HQ chroma), and **BC1–BC7 / BC6H** → native GPU passthrough first, then best compressed format.
- **Non-div-4 handling:** Non-div-4 textures automatically select **ASTC** or **ETC2** where supported (keeping full GPU-compressed mipmaps) and cleanly fall back to **RGBA32 / RGBA16F** on BC-only desktops.
- **Options & hooks:** Configure WASM/threading, decode flags, channel overrides (`channel0`/`channel1`), mip range, custom target selection (`selectTarget`), Three.js texture properties, and `createPMREM()` via `setOptions()` or per-call `parse()`/`parseAsync()` overrides — see [`basis_v3_ktx2_loader.d.ts`](basis_v3_ktx2_loader.d.ts) for the full typed API.

## Deploying in Your Own Project (Vite / Webpack / Next.js / Static Hosts)

1. Copy `basis_v3_ktx2_loader.js` (and `basis_v3_ktx2_loader.d.ts` for TypeScript) into your source tree.
2. Copy the WASM transcoder files you need from `webgl/transcoder/build/` into your static assets folder (e.g. `public/basis/`) and call `.setTranscoderPath('/basis/')`:
   - **Minimal single-threaded (static hosts without COOP/COEP):** `basis_transcoder_simd.{js,wasm}` + `basis_transcoder.{js,wasm}` (call `.setWorkerLimit(0)` to avoid 404 probes for threaded builds).
   - **Recommended multithreaded WASM32 (default with COOP/COEP):** add `basis_transcoder_threads_simd.{js,wasm}` + `basis_transcoder_threads.{js,wasm}`.
   - **Optional WASM64 (`{ wasm64: true }`):** add `basis_transcoder_threads_wasm64_simd.{js,wasm}` + `basis_transcoder_threads_wasm64.{js,wasm}`.
3. **COOP / COEP headers for multithreading** (Vite `server.headers`, Nginx, Vercel, Netlify):
   ```
   Cross-Origin-Opener-Policy: same-origin
   Cross-Origin-Embedder-Policy: require-corp
   ```
   Without these headers, `BasisV3KTX2Loader` automatically falls back to single-threaded SIMD/scalar. Serve `.wasm` files with MIME type `application/wasm`.

## Reusable Image → GPU Texture Loader (`basis_v3_image_loader.js` + `.d.ts`)

`BasisV3ImageLoader` is a companion **Apache 2.0** ES module (TypeScript types in [`basis_v3_image_loader.d.ts`](basis_v3_image_loader.d.ts)) wrapping `Module.ImageFile` (Wuffs + WebP enabled by default) and `Module.HDRImage`. It decodes standard images (**JPEG, RGB-JPEG, PNG, WebP, QOI, TGA, BMP, GIF**) or raw caller-supplied LDR/HDR pixels, generates a mipmap chain in WASM (sRGB filtering, `NormalizeXYZ` normal renormalization, div-4 promotion), and encodes directly into GPU-compressed textures on the shared multithreaded WASM job pool:

```js
import { BasisV3KTX2Loader } from './basis_v3_ktx2_loader.js';
import { BasisV3ImageLoader } from './basis_v3_image_loader.js';

// Share the existing WASM module, GPU caps, and pthread pool (zero duplicate download or workers)
const imageLoader = new BasisV3ImageLoader().shareFrom(ktx2);

// 1. Intercept standard JPEG/PNG/WebP textures inside GLTFLoader (leaves KHR_texture_basisu to ktx2):
imageLoader.registerWithGLTF(gltfLoader);

// 2. Or load standalone image files directly to GPU-compressed mipmaps:
const albedo = await imageLoader.loadAsync('albedo.jpg', { role: 'srgb' });
const normal = await imageLoader.loadAsync('normal_rgb.jpg', { role: 'normal' }); // NormalizeXYZ + ASTC 4×4 / BC7

// 3. Or pass raw 8/16/24/32-bit LDR pixels or Float32/Half-Float HDR pixels:
const maskTex = await imageLoader.parsePixels(grayU8, w, h, { channels: 1, isSRGB: false, swizzle: 'rrr1' });
const hdrTex  = await imageLoader.parsePixels(hdrFloat32, w, h, { channels: 3 }); // -> BC6H / ASTC HDR 4×4
```

> `libjpeg-turbo` and `libjxl` are opt-in CMake flags (`BASISU_IMAGE_DECODER_LIBJPEG`, `BASISU_IMAGE_DECODER_LIBJXL`); `BasisV3ImageLoader` queries `Module.isImageInputSupported()` automatically. See [`basis_v3_image_loader.d.ts`](basis_v3_image_loader.d.ts) for all loader and role options.

## Encoding glTF 2.0 Textures with `basisu` CLI

> [!NOTE]
> **Standard `KHR_texture_basisu` interop vs. extended Basis Universal v3.0 codecs:**
> - **Broad third-party glTF interoperability:** The ratified Khronos [`KHR_texture_basisu`](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_texture_basisu/README.md) specification covers **ETC1S** (`-etc1s`) and **UASTC LDR 4×4** (`-uastc`). Use those two codecs when targeting stock third-party glTF viewers and engines (such as Blender, Babylon.js, Filament, or stock Three.js `KTX2Loader`).
> - **Extended Basis Universal v3.0 capabilities:** When pairing your `.glb`/`.gltf` assets with the drop-in Apache 2.0 `BasisV3KTX2Loader` in this folder (or any Basis Universal v3.0 transcoder), you can also use **XUASTC LDR**, **XUBC7**, **UASTC HDR 4×4 / 6×6i**, and standard **ASTC / BC** `.KTX2` textures for substantially smaller files and higher quality (Khronos standardization efforts for XUASTC LDR and XUBC7 are ongoing).

- **Base Color / Emissive (sRGB):**
  `basisu -ktx2 -xuastc_ldr_8x8 -xuastc_arith -quality 80 -effort 6 -mipmap baseColor.png` (or `-xubc7`, `-uastc`, `-etc1s`)
- **Normal Maps (tangent-space RGB, linear; NEVER ETC1S):**
  `basisu -ktx2 -xubc7 -quality 100 -lrdo 0 -effort 6 -normal_map -mip_renorm -mipmap normal.png` (or `-xuastc_ldr_4x4 -xuastc_arith -quality 100 -effort 6 -normal_map -mip_renorm -mipmap`; do **not** pass `-separate_rg_to_color_alpha`).
- **MetallicRoughness / AO / Clearcoat (linear data):**
  `basisu -ktx2 -xuastc_ldr_6x6 -xuastc_arith -quality 80 -effort 6 -linear -mipmap metallicRoughness.png` (or `-xubc7 -quality 80 -effort 6 -linear -mipmap`)
- **HDR Equirectangular Environment (IBL):**
  `basisu -ktx2 -uastc_hdr_4x4 -mipmap env_1k.exr` or `basisu -ktx2 -uastc_hdr_6x6i -quality 100 -mipmap env_1k.exr`

## Encoding Companion JPEG GLBs with MozJPEG (`cjpeg`)

The viewer's **Texture source** pull-down compares `.ktx2` (`*_v3.glb`) side-by-side against MozJPEG companion models (`*_jpeg.glb`) transcoded to GPU mipmaps in real time. Always pass **`-tune-psnr -notrellis -notrellis-dc -optimize`** on 3D PBR textures (MozJPEG's default `-tune-hvs-psnr` causes DCT ringing on painted decals, and default trellis quantization turns subtle normal/roughness micro-detail into visible 8×8 blotches on glossy surfaces):

- **sRGB Base Color & Emissive (opaque):** Use YCbCr with `-sample 2x2,1x1,1x1` (`4:2:0`) by default, `2x1,1x1,1x1` (`4:2:2`) for finer chroma, or `1x1,1x1,1x1` (`4:4:4`) for saturated/high-contrast decals.
- **Tangent-Space Normal Maps (linear, NEVER YCbCr):** Encode in **RGB** (`cjpeg -rgb -tune-psnr -notrellis -notrellis-dc -optimize -sample 1x1,1x1,1x1 -quality 82..92`) to eliminate YCbCr cross-channel bleed. For smooth organic/fabric normals, B (Z) can be subsampled 2×2 with **`-sample 2x2,2x2,1x1`**.
  > **Subsampling gotcha:** In `-sample H0xV0,H1xV1,H2xV2`, **larger factors mean higher resolution** — `2x2,2x2,1x1` keeps R (X) and G (Y) full-res and subsamples only B (Z); `1x1,1x1,2x2` does the opposite.
- **ORM / MetallicRoughness (linear packed R/G/B):** Use RGB `4:4:4` (`-rgb -tune-psnr -notrellis -notrellis-dc -optimize -sample 1x1,1x1,1x1 -quality 80..90`) since AO, Roughness, and Metallic are uncorrelated linear channels.
- **Single-channel linear maps (AO / Clearcoat):** `cjpeg -grayscale -tune-psnr -notrellis -notrellis-dc -optimize -quality 85`.
- **Flat/vector decals, noisy saturated fabric & alpha-bearing textures (`MASK` / `BLEND`):** Use **Lossless WebP** (`cwebp -lossless -z 9`) or **Near-Lossless WebP** (`cwebp -near_lossless 40 -z 9`, wired via glTF `EXT_texture_webp` and decoded natively by `Module.ImageFile`) — e.g. ToyCar uses Lossless WebP on its car-body maps (`∞ dB`, zero mosquito ringing) and Near-Lossless WebP on its saturated red velvet albedo, and FlightHelmet uses Lossless WebP on its translucent lenses. All 9 shipped showcase models use `alphaMode: OPAQUE`.

To regenerate all 9 `*_v3.glb` (KTX2) and `*_jpeg.glb` (MozJPEG / Lossless & Near-Lossless WebP) companion models (plus optional HDR `.ktx2` environments) with the exact tuned settings used here, run [`rebuild_assets.py`](rebuild_assets.py).

## Included Assets, KTX2 Conversions & Licenses

Every texture inside the 9 shipped `*_v3.glb` models and both standalone HDR environments was converted at **full native source resolution** to **Basis Universal `.KTX2`** (`KHR_texture_basisu`) with zero PNG/EXR images shipped (each model also ships a companion `*_jpeg.glb`; live file sizes are reported in the viewer UI):

| File | Original Source | Converted `.KTX2` / Companion Codecs | Author & Source URL | License |
|---|---|---|---|---|
| `assets/boombox_{v3,jpeg}.glb` | `BoomBox.glb` (4× 2048² PNGs) | `XUASTC LDR + XUBC7 + ETC1S` / `MozJPEG` | Microsoft via [Khronos glTF-Sample-Assets — BoomBox](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/BoomBox) | [CC0 1.0 Universal](https://creativecommons.org/publicdomain/zero/1.0/legalcode) |
| `assets/avocado_{v3,jpeg}.glb` | `Avocado.glb` (3× 2048² PNGs) | `XUASTC LDR + XUBC7 + ETC1S` / `MozJPEG` | Microsoft via [Khronos glTF-Sample-Assets — Avocado](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/Avocado) | [CC0 1.0 Universal](https://creativecommons.org/publicdomain/zero/1.0/legalcode) |
| `assets/lantern_{v3,jpeg}.glb` | `Lantern.glb` (4× 2048² PNGs) | `XUASTC LDR + XUBC7 + ETC1S` / `MozJPEG` | Microsoft via [Khronos glTF-Sample-Assets — Lantern](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/Lantern) | [CC0 1.0 Universal](https://creativecommons.org/publicdomain/zero/1.0/legalcode) |
| `assets/barramundifish_{v3,jpeg}.glb` | `BarramundiFish.glb` (3× 2048² PNGs) | `XUASTC LDR + XUBC7` / `MozJPEG` | Microsoft via [Khronos glTF-Sample-Assets — BarramundiFish](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/BarramundiFish) | [CC0 1.0 Universal](https://creativecommons.org/publicdomain/zero/1.0/legalcode) |
| `assets/corset_{v3,jpeg}.glb` | `Corset.glb` (3× 2048² PNGs) | `XUBC7 + XUASTC LDR` / `MozJPEG` | Microsoft / UX3D via [Khronos glTF-Sample-Assets — Corset](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/Corset) | [CC0 1.0 Universal](https://creativecommons.org/publicdomain/zero/1.0/legalcode) |
| `assets/waterbottle_{v3,jpeg}.glb` | `WaterBottle.glb` (4× 2048² PNGs) | `XUASTC LDR + XUBC7 + ETC1S` / `MozJPEG` | Microsoft via [Khronos glTF-Sample-Assets — WaterBottle](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/WaterBottle) | [CC0 1.0 Universal](https://creativecommons.org/publicdomain/zero/1.0/legalcode) |
| `assets/studio_small_09_hdr.ktx2` | `studio_small_09_1k.exr` | `UASTC HDR 4×4` | Sergej Majboroda via [Poly Haven — Studio Small 09](https://polyhaven.com/a/studio_small_09) ([1K EXR](https://dl.polyhaven.org/file/ph-assets/HDRIs/exr/1k/studio_small_09_1k.exr)) | [CC0 1.0 Universal](https://polyhaven.com/license) |
| `assets/toycar_{v3,jpeg}.glb` | `ToyCar.glb` (8 PNGs, native 1024²/512²) | `XUBC7 + XUASTC LDR + ETC1S` / `Lossless & Near-Lossless WebP + MozJPEG` | Guido Odendahl & Eric Chadwick via [Khronos glTF-Sample-Assets — ToyCar](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/ToyCar) | [CC0 1.0 Universal](https://creativecommons.org/publicdomain/zero/1.0/legalcode) |
| `assets/royal_esplanade_hdr_6x6i.ktx2` | `royal_esplanade_1k.exr` | `UASTC HDR 6×6i` | Greg Zaal via [Poly Haven — Royal Esplanade](https://polyhaven.com/a/royal_esplanade) ([1K EXR](https://dl.polyhaven.org/file/ph-assets/HDRIs/exr/1k/royal_esplanade_1k.exr)) | [CC0 1.0 Universal](https://polyhaven.com/license) |
| `assets/scifihelmet_{v3,jpeg}.glb` | `SciFiHelmet.gltf` (4× 2048² PNGs) | `XUASTC LDR (8×8 / 10×10)` / `MozJPEG` | Michael Pavlovic & Norbert Nopper (2017) via [Khronos glTF-Sample-Assets — SciFiHelmet](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/SciFiHelmet) | [CC0 1.0 Universal](https://creativecommons.org/publicdomain/zero/1.0/legalcode) |
| `assets/flighthelmet_{v3,jpeg}.glb` | `FlightHelmet.gltf` (12× 2048² + 3× 1024² PNGs) | `XUASTC LDR 8×8` / `MozJPEG + Lossless WebP` | Gary Hsu (2018) via [Khronos glTF-Sample-Assets — FlightHelmet](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/FlightHelmet) | [CC0 1.0 Universal](https://creativecommons.org/publicdomain/zero/1.0/legalcode) |
| Three.js `r174` (ES importmap CDN) | `three@0.174.0` | Runtime library (not vendored) | Three.js authors ([threejs.org](https://threejs.org/)) | [MIT License](https://github.com/mrdoob/three.js/blob/dev/LICENSE) |
| `3rdparty/wuffs` (runtime image decoder) | Wuffs | Embedded in WASM transcoder (`Module.ImageFile`) | The Wuffs Authors ([google/wuffs](https://github.com/google/wuffs)) | [Apache 2.0 / MIT](https://github.com/google/wuffs/blob/main/LICENSE) |
| MozJPEG (`cjpeg`) & libwebp (`cwebp`) | Offline encoders | Used offline by `rebuild_assets.py` (not vendored) | [mozilla/mozjpeg](https://github.com/mozilla/mozjpeg) & [webmproject/libwebp](https://github.com/webmproject/libwebp) | [BSD-3-Clause / IJG / zlib](https://github.com/mozilla/mozjpeg/blob/master/LICENSE.md) & BSD-3-Clause |
| `basis_v3_ktx2_loader.{js,d.ts}`, `basis_v3_image_loader.{js,d.ts}`, `app.js`, `index.html`, `style.css`, `rebuild_assets.py`, `preview.png`, `../url_options_help.js`, `../transcoder/build/*` | Basis Universal | WASM transcoder, loaders & viewer | Binomial LLC ([GitHub](https://github.com/BinomialLLC/basis_universal)) | [Apache 2.0](https://www.apache.org/licenses/LICENSE-2.0) |

## Running Locally

```bash
cd webgl
python3 webserver_cross_origin.py
```

Open `http://localhost:8081/gltf/` (supports `?sample=boombox|avocado|lantern|barramundifish|corset|waterbottle_hdr|toycar_hdr|scifihelmet_hdr|flighthelmet_hdr`, `?source=ktx2|jpeg`, and `?wasm64`, `?nowasm64`, `?nothreads`, `?nosimd`, `?debugmodule`).
