# Basis Universal — `.KTX2` / `.basis` / `.DDS` Texture Viewer

A standalone, **transcoder-only** WebGL2 reference application and texture testing tool showing JavaScript developers how to load and transcode `.ktx2`, `.basis`, and `.dds` textures directly to GPU-native compressed formats in the browser.

## Highlights

- **Transcoder-only footprint:** Loads only `../transcoder/build/basis_transcoder*.{js,wasm}` (zero encoder footprint, zero third-party dependencies).
- **Automatic WASM selection:** Uses `wasm-feature-detect.js` + `self.crossOriginIsolated` to pick the fastest supported build (`WASM64 + threads + SIMD` → `WASM64 + threads` → `threads + SIMD` → `threads` → `SIMD` → scalar) with graceful fallback and Safari `pagehide` thread-pool cleanup.
- **Magic-byte container dispatch:** Classifies files by header magic bytes (ignoring extension) and opens them via the built-in JS wrappers `Module.KTX2File`, `Module.BasisFile`, and `Module.DDSFile`.
- **Target GPU format & decode flags:** Detects WebGL2 compressed texture extensions (`ASTC` LDR/HDR `4×4..12×12`, `BC7`/`BC6H`, `BC1`–`BC5`, `ETC2`/`EAC`, `ETC1`, `PVRTC1`) plus RGBA32/RGBA16F fallbacks, with smart Auto selection, WebGL2 alignment rules, decode flags (`ETC1S HQ chroma filtering` on by default), `R`/`G` channel overrides (`[-1..3]` for BC4/BC5/EAC), and a `Time 5×` benchmark.
- **2D & 3D Preview modes:**
  - **2D Mode:** Inspects any mip level, cubemap face (`+X..-Z`), or array layer/image as a non-mipmapped, block-padded level-0 texture with UV clamping, 2D block-edge shader deblocking, Fit / 1:1 / zoom / pan / touch pinch.
  - **3D Mode:** Renders 6 procedural Apache 2.0 meshes (**Cube**, **Sphere**, **Torus**, **Teapot**, **Floor**, **Quad**) with a real mipmapped `TEXTURE_2D` or `TEXTURE_CUBE_MAP`, `Point`/`Bilinear`/`Trilinear`/`Trilinear + Aniso 8×` filtering, **`Force mip 0`**, and automatic non-div-4 mip fallback where WebGL2 requires it.
- **GPU & CPU Deblocking Diagnostics:**
  - **`Enable deblocking`** toggle (hotkey `1` in 3D) + mode selector (`Auto`, `Force GPU`, `Force CPU`), preventing CPU+GPU double-deblocking.
  - **`Accurate 3D deblock LOD (aniso)`** toggle comparing exact 2×2 Jacobian singular-value anisotropic LOD + `textureGrad()` against the fast isotropic formula.
  - **4 Deblock diagnostic views** (hotkey `2`): `Normal (Deblocked)`, `Split compare (Off | On)` (`5%–95%`), `Deblock delta |On − Off| ×8`, and `Edge weight mask`.
  - **Synthetic 32bpp `RGBA8` mip-chain generator:** Built-in presets and customizer (`Mip-Colored Block Checkerboard`, `Red/Blue Block Checkerboard`, `Solid Color Per Mip`, `Quantized Smooth Ramp`; `512×512`, `500×370`, `256×256`; `4×4..12×12` simulated blocks).
- **Color, HDR & Inspection:** HDR EV exposure (`-16..+10 EV`), tone mapping (`Clamp` / `ACES` / `Reinhard`), `Linear → sRGB` toggle, channel views (`RGBA`, `RGB`, `R`, `G`, `B`, `A`, `Normal XY→XYZ`), file size / effective `bpp` telemetry, and a resizable developer log pane.

## Running Locally

Serve from the `webgl/` root with COOP/COEP headers so WASM pthreads (`SharedArrayBuffer`) are enabled:

```bash
cd webgl
python3 webserver_cross_origin.py
```

Then open `http://localhost:8081/texture_test/`.

> **Deployment note:** `texture_test/` expects to be served as part of the `webgl/` directory tree — it loads the WASM transcoder from `../transcoder/build/`, shared helpers from `../url_options_help.js` and `../ktx2_studio/wasm-feature-detect.js`, and built-in presets from sibling folders (`../shader_deblocking/assets/` and `../ktx2_studio/assets/`; see `BUILTIN_SAMPLES` in `app.js`). If copying `texture_test/` standalone, either copy those referenced assets or trim the cross-directory presets from `BUILTIN_SAMPLES` in `app.js`.

## URL Options

- `?nothreads`, `?nosimd`, `?nowasm64`, `?nowebgl`, `?debugmodule`
- `?file=<url>` (or `?sample=<url>`): auto-load a `.ktx2`, `.basis`, `.dds`, or synthetic preset (e.g. `synthetic:mip_checker:512x512:12x12`)
- `?mode=3d`: start in 3D Preview mode
- `?target=<id>`: pre-select a transcode target (e.g. `bc7`, `astc4x4`, `rgba32`, `bc6h`)
- `?deblock=off|auto|gpu|gpu_large|gpu_all|cpu|cpu_large|cpu_all`: pre-select a deblocking mode
