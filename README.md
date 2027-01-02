<!-- Copyright 2016-2026 Binomial LLC -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# Basis Universal v3.0

[![Build status](https://img.shields.io/appveyor/build/BinomialLLC/basis-universal/master.svg)](https://ci.appveyor.com/project/BinomialLLC/basis-universal)

Basis Universal™ v3.0 is an open-source [supercompressed](http://gamma.cs.unc.edu/GST/gst.pdf) LDR and HDR GPU compressed texture interchange and transcoding system from Binomial LLC targeting the [Khronos `.KTX2`](https://registry.khronos.org/KTX/specs/2.0/ktxspec.v2.html), `.basis`, and [Microsoft `.DDS`](https://learn.microsoft.com/en-us/windows/win32/direct3ddds/dx-graphics-dds-pguide) container formats.

**GPU Textures as Infrastructure:** Our goal is to simplify the encoding and efficient distribution of *portable* LDR and HDR GPU textures, images, and short [animated texture videos](https://github.com/BinomialLLC/basis_universal/wiki/Encoding-ETC1S-and-XUASTC-LDR-Texture-Video) across any GPU, graphics API, or platform — including native desktop/mobile and plain WebAssembly — with rapid transcoding to virtually any GPU texture format released over the past quarter century.

**Supercompression is optional:** Basis Universal v3.0 has expanded into a general-purpose GPU texture processing system. You do not need to adopt `.basis` or Basis Universal supercompression to use the standalone transcoder — it can decode conventional images (JPEG, PNG, WebP, QOI, TGA, BMP, GIF, optional LDR JXL), read standard `.DDS` and `.KTX2` GPU textures, or accept raw LDR/HDR pixels and convert them directly into GPU-ready texture formats at runtime. Separately, the offline tools (`basisu` and `basisu_pack`) handle supercompressed universal distribution as well as direct offline production of standard native `.DDS`/`.KTX2`/`.astc` GPU textures. See the wiki's **[Architecture at a Glance](https://github.com/BinomialLLC/basis_universal/wiki#architecture-at-a-glance)** and **[Format Selection and Deployment Guide](https://github.com/BinomialLLC/basis_universal/wiki/Format-Selection-and-Deployment-Guide)** for a workflow summary.

The C++17 encoder and transcoder libraries compile natively or to WebAssembly (browser WASM with optional SIMD, pthreads, and WASM64, plus WASI CLI and pure C API library modules). The repository also includes independent **safe-Rust** (`rust/`) and **pure-managed zero-`unsafe` C#** (`csharp/`) XUASTC LDR transcoders and real-time BC7/ASTC LDR 4x4 encoders, along with **Python** bindings (`python/`).

For developers and AI agents building independent clean-room XUASTC LDR decoders, see our standalone **[XUASTC LDR Specification & Conformance Kit (`BinomialLLC/xuastc_spec`)](https://github.com/BinomialLLC/xuastc_spec)**, which bundles the complete normative bitstream specifications, reference test vectors, machine-checked Lean 4 proofs, and an automated bit-exact verification suite.

Try the v3.0 encoder, transcoder, glTF 2.0 PBR/IBL showcase, Texture Viewer, and image-input demos live in your browser at **[Live WebGL Demos](https://binomial.biz/)**. Prebuilt zero-dependency **Portable Static Linux (`x86_64` & `aarch64`) `.tar.gz` archives and Debian/Ubuntu `.deb` packages** (`basisu`, `basisu_pack`, `basisu_unpack`, `basisu_image`) are available on **[GitHub Releases](https://github.com/BinomialLLC/basis_universal/releases/latest)**; see **[`BUILDING.md`](BUILDING.md)** for building from source across all platforms and targets.

For **glTF 2.0** (`KHR_texture_basisu`) integration, see the **[Live glTF 2.0 Showcase](https://binomial.biz/gltf/)** and reusable Apache 2.0 ES modules in **[`webgl/gltf/`](webgl/gltf/README.md)** (`BasisV3KTX2Loader` & `BasisV3ImageLoader` + `.d.ts`, targeting **glTF 2.0** with **Three.js r155+**, `r163+` for `scene.environmentIntensity`, tested on **Three.js r174 / `0.174.0`**).

---

## Compression Modes & Supported GPU Formats

Basis Universal supports eight encoding modes, each supporting on-the-fly transcoding to other GPU formats via direct latent-to-latent conversion or analytical real-time encoders:

| Mode | Type | Overview | Spec / Guide |
|---|---|---|---|
| **ETC1S** | LDR | Supercompressed ETC1 subset (~0.3–3 bpp), global codebooks, skip-block texture video, very fast transcoding | [Spec](https://github.com/BinomialLLC/basis_universal/wiki/.basis-File-Format-and-ETC1S-Texture-Video-Specification) |
| **UASTC LDR 4x4** | LDR | High-quality 8 bpp ASTC 4x4-like format with transcoding hints and optional RDO+Zstd | [Spec](https://github.com/BinomialLLC/basis_universal/wiki/UASTC-LDR-4x4-Texture-Specification) |
| **UASTC HDR 4x4** | HDR | 100% standard ASTC HDR 4x4 (8 bpp), constrained for fast near-lossless BC6H transcoding | [Spec](https://github.com/BinomialLLC/basis_universal/wiki/UASTC-HDR-4x4-Texture-Specification) |
| **ASTC HDR 6x6** | HDR | 100% standard ASTC HDR 6x6 (3.56 bpp), optional RDO, ICtCp / saliency | [Support Notes](https://github.com/BinomialLLC/basis_universal/wiki/UASTC-HDR-6x6-Support-Notes) |
| **UASTC HDR 6x6i** | HDR | Supercompressed intermediate ASTC HDR 6x6 ("GPU Photo HDR", ~1.75–3.0 bpp), RDO, ICtCp / saliency | [Spec](https://github.com/BinomialLLC/basis_universal/wiki/UASTC-HDR-6x6-Intermediate-File-Format-(Basis-GPU-Photo-6x6)) |
| **ASTC LDR 4x4–12x12** | LDR | 100% standard ASTC LDR across all 14 block sizes (`ASTCG` encoder), optional LZ-RDO (`-lrdo`), optional deblocking | [Usage Guide](https://github.com/BinomialLLC/basis_universal/wiki/ASTC-and-XUASTC-LDR-Usage-Guide) |
| **XUASTC LDR 4x4–12x12** | LDR | Supercompressed ASTC LDR ("GPU Photo LDR/SDR") with Weight Grid DCT, Oklab LRDO, Zstd/arith/hybrid profiles, CPU/GPU deblocking, threaded decompression | [Spec](https://github.com/BinomialLLC/basis_universal/wiki/XUASTC-LDR) · [Guide](https://github.com/BinomialLLC/basis_universal/wiki/ASTC-and-XUASTC-LDR-Usage-Guide) |
| **XUBC7** | LDR | Lossless (~3.5–5.6 bpp) or lossy (~0.8–3.5 bpp) supercompressed BC7 with Weight Grid DCT, DPCM, LRDO, Zstd, threaded decompression | [Spec](https://github.com/BinomialLLC/basis_universal/wiki/XUBC7-File-Format) · [Guide](https://github.com/BinomialLLC/basis_universal/wiki/XUBC7-Usage-Guide) |

**Standard (Non-Basis) GPU Texture Inputs → Other GPU Formats:**

| Container | Type | Standard Input | Transcodes To | Notes |
|---|---|---|---|---|
| **`.KTX2`** | LDR | **ASTC LDR** (all 14 sizes, `4x4–12x12`) | Native ASTC, **ASTC 4x4**, BC1/3/4/5/7, ETC1/2, EAC, PVRTC1, uncompressed | Optional Zstd |
| **`.KTX2`** | LDR | **BC1–BC5, BC7** | **ASTC 4x4**, BC1/3/4/5/7, ETC1/2, EAC, PVRTC1, uncompressed | Optional Zstd |
| **`.KTX2`** | HDR | **ASTC HDR** (all 14 sizes, `4x4–12x12`) | Native ASTC, **BC6H**, `RGB/RGBA_16F`, `RGB_9E5` | Optional Zstd |
| **`.KTX2`** | HDR | **BC6H** (unsigned) | **ASTC HDR 4x4**, **BC6H**, `RGB/RGBA_16F`, `RGB_9E5` | Optional Zstd |
| **`.DDS`** | LDR | **BC1–BC5, BC7**, uncompressed 1–4 ch | **ASTC 4x4**, BC1/3/4/5/7, ETC1/2, EAC, PVRTC1, uncompressed | DX9/10, mips/arrays/cubes · [Guide](https://github.com/BinomialLLC/basis_universal/wiki/DDS-Transcoder) |
| **`.DDS`** | HDR | **BC6H** (unsigned) | **ASTC HDR 4x4**, **BC6H**, `RGB/RGBA_16F`, `RGB_9E5` | DX10, mips/arrays/cubes · [Guide](https://github.com/BinomialLLC/basis_universal/wiki/DDS-Transcoder) |

**Supported Transcode Target Formats:**

| Type | Target Format | BPP | Source Containers | Source Formats | Real-Time Encode? |
|---|---|---|---|---|---|
| **LDR** | **ASTC LDR 4x4** | `8.0` | `.ktx2`, `.basis`, `.dds`, Images/Raw | All LDR modes, std ASTC/BC, raw LDR | **Yes** |
| **LDR** | **ASTC LDR 5x4–12x12** | `0.89–6.4` | `.ktx2`, `.basis` | Matching ASTC / XUASTC LDR block size | No |
| **LDR** | **BC1 / BC3 / BC7** | `4` / `8` / `8` | `.ktx2`, `.basis`, `.dds`, Images/Raw | All LDR modes, std ASTC/BC, raw LDR | **Yes** |
| **LDR** | **BC4 / BC5** | `4` / `8` | `.ktx2`, `.basis`, `.dds`, Images/Raw | All LDR modes, std ASTC/BC, raw LDR | **Yes** |
| **LDR** | **BC2** | `8.0` | Images/Raw | LDR images & raw 8-bit rasters only | **Yes** |
| **LDR** | **ETC1 / ETC2 RGB / RGBA** | `4` / `4` / `8` | `.ktx2`, `.basis`, `.dds`, Images/Raw | All LDR modes, std ASTC/BC, raw LDR | **Yes** |
| **LDR** | **ETC2 EAC R11 / RG11** | `4` / `8` | `.ktx2`, `.basis`, `.dds`, Images/Raw | All LDR modes, std ASTC/BC, raw LDR | **Yes** |
| **LDR** | **PVRTC1 4bpp** *(POT)* | `4.0` | `.ktx2`, `.basis`, `.dds`, Images/Raw | All LDR modes, std ASTC/BC, raw LDR | **Yes** |
| **LDR** | **PVRTC2 / ATC / FXT1** | `4–8` | `.ktx2`, `.basis` | **ETC1S** only | No |
| **LDR** | **RGBA8888 / RGB565 / BGR565 / RGBA4444** | `32` / `16` | `.ktx2`, `.basis`, `.dds`, Images/Raw | All LDR modes, std ASTC/BC, raw LDR | — *(uncompressed)* |
| **HDR** | **ASTC HDR 4x4** | `8.0` | `.ktx2`, `.basis`, `.dds`, Raw HDR | UASTC/ASTC HDR 4x4, BC6H, raw HDR | **Yes** |
| **HDR** | **ASTC HDR 6x6** | `3.56` | `.ktx2`, `.basis` | ASTC HDR 6x6, UASTC HDR 6x6i | No |
| **HDR** | **ASTC HDR 5x4–12x12** *(other)* | `0.89–6.4` | `.ktx2` | Matching std ASTC HDR (passthrough) | No |
| **HDR** | **BC6H** *(unsigned)* | `8.0` | `.ktx2`, `.basis`, `.dds`, Raw HDR | All HDR modes, std ASTC HDR/BC6H, raw HDR | **Yes** |
| **HDR** | **[`RGB_9E5`](https://registry.khronos.org/OpenGL/extensions/EXT/EXT_texture_shared_exponent.txt)** | `32` | `.ktx2`, `.basis`, `.dds`, Raw HDR | All HDR modes, std ASTC HDR/BC6H, raw HDR | — *(shared-exp)* |
| **HDR** | **`RGB_16F` / `RGBA_16F`** | `48` / `64` | `.ktx2`, `.basis`, `.dds`, Raw HDR | All HDR modes, std ASTC HDR/BC6H, raw HDR | — *(uncompressed)* |

**Containers & I/O:** `.ktx2`, `.basis`, and `.dds` (DX9 & DX10) all support mipmaps, 2D texture arrays, cubemaps, and cubemap arrays (`.ktx2` and `.basis` also support texture video, and `.basis` supports non-uniform arrays). Encoder inputs include `.png`, `.jpg`, `.webp`, `.tga`, `.qoi`, `.exr`, `.hdr`, and uncompressed `.dds` (8-bit/half/float, with optional pre-generated mipmaps); tool outputs across `basisu`/`basisu_pack`/`basisu_unpack`/`basisu_image` include `.ktx2`, `.basis`, `.dds`, `.ktx` (v1), `.astc`, `.png`, `.exr`, and `.qoi`.

---

## Real-Time LDR & HDR Block & Image Encoders (Built into the Transcoder)

Beyond supercompressed `.ktx2`/`.basis`/`.dds` transcoding, the lightweight **standalone transcoder** (zero encoder-library dependency) includes a complete suite of fast, deterministic, real-time GPU block and whole-image encoders for runtime content — decoded web images, avatars, procedural textures, render-target readbacks, and HDR buffers:

- **LDR image files & raw RGBA32 → GPU textures:** Decode **JPEG, PNG, WebP, QOI, TGA, BMP, and GIF** (built-in via [Wuffs](https://github.com/google/wuffs), plus optional `libjpeg-turbo` & LDR **JPEG XL**) or pass raw RGBA32 pixels directly to **BC1–BC5, BC7, ASTC LDR 4x4, ETC1, full-mode ETC2 RGB/RGBA, EAC R11/RG11, PVRTC1 4bpp**, or uncompressed targets — with on-the-fly mipmap generation, channel swizzle, Y-flip, and divisible-by-4 alignment. Available in C++, C API, Python, WebGL, and the `basisu_image` CLI.
- **Raw 8-bit LDR rasters → GPU blocks:** Direct 1–4 channel encoding to **BC1–BC5, BC7** (with optional exact opaque alpha), **ASTC LDR 4x4**, **ETC1** (or dual-plane RGB+A), **ETC2 RGB/RGBA**, and **EAC R11/RG11**, plus independent safe-Rust and pure-managed C# ports for BC7 & ASTC LDR 4x4.
- **Raw linear HDR rasters → GPU blocks:** Encode unsigned linear **Float32 / Half-float** RGB pixels directly to **ASTC HDR 4x4**, unsigned **BC6H**, `RGB_16F`/`RGBA_16F`, or `RGB_9E5` with optional mipmap generation, NaN/Inf sanitization, Y-flip, and divisible-by-4 alignment (C++ and WebGL).
- **Fast & deterministic:** Bit-exact **SSE 4.1**, **ARM64 NEON**, and **WASM SIMD128** acceleration plus opt-in job-pool multithreading (byte-identical to single-threaded).

See the wiki guides for high-level and low-level per-block encoder APIs: [Real-Time Raster Encoding](https://github.com/BinomialLLC/basis_universal/wiki/Real-Time-Raster-Encoding) · [Image Input (`image_transcoder` / `basisu_image`)](https://github.com/BinomialLLC/basis_universal/wiki/JPEG-PNG-and-WebP-Image-Input) · [Low Level Block Encoders and Transcoders](https://github.com/BinomialLLC/basis_universal/wiki/Low-Level-Block-Encoders-and-Transcoders).

---

## What's New in v3.0

For the complete changelog, benchmarks, and migration guide, see **[Wiki: What's New in v3.0](https://github.com/BinomialLLC/basis_universal/wiki/Whats-New-in-v3.0)** and **[Release Notes](https://github.com/BinomialLLC/basis_universal/wiki/Release-Notes)**.

- **Perceptual LRDO & new default ASTC LDR encoder (`ASTCG`):** Unified `-lrdo` across XUASTC LDR (new perceptual Oklab LRDO delivering major bitrate reductions) and XUBC7, plus parallel-decodable XUASTC LDR horizontal block-row bands ("stripes") and `-xuastc_25_compatible` for v2.5 transcoders.
- **Rate-distortion optimized standard ASTC encoding ([ASTC LZ RDO](https://github.com/BinomialLLC/basis_universal/wiki/ASTC-and-XUASTC-LDR-Usage-Guide#astc-lz-rdo)):** Optimizes standard ASTC LDR blocks across all 14 block sizes (`4x4–12x12`) for significantly smaller Zstd-compressed downloads and storage, with a configurable quality/size tradeoff. The resulting blocks remain 100% standard ASTC, with unchanged GPU memory requirements and no Basis Universal runtime dependency.
- **Broad multi-ISA SIMD, multithreading & cross-platform determinism:** Bit-exact SSE 4.1, ARM64 NEON, and WASM SIMD128 (plus AVX2 on BC7, fast metrics, and `fpng2`) across encoder, transcoder, and offline/real-time mipmapping, opt-in job-pool multithreaded transcoding, and cross-OS / cross-ISA / core-count-independent bit-exact determinism (`basisu -test_determinism`). *Breaking:* `basisu_transcoder_init(bool)` / `bt_init(bool)` now require an explicit SIMD flag.
- **Faster transcoding, real-time encoders & quality gains:** Much faster single-threaded XUASTC LDR transcoding and startup; built-in real-time LDR/HDR image & block encoders (see above); full-mode **ETC2 RGB** and real-time **ASTC HDR 4x4** encoders; and major quality upgrades across BC1, BC3–BC5, BC7, ETC1/ETC2, and EAC.
- **Expanded standard `.ktx2` & `.dds` transcoding:** Direct transcoding of standard (non-Basis) `.ktx2` (BC1–BC5, BC7, BC6H, ASTC LDR/HDR all 14 sizes) and BC6H `.dds`, plus universal `ASTC LDR 4x4` output from every LDR mode.
- **New command-line tools:** **`basisu_pack`** (direct `.ktx2`/`.ktx`/`.dds`/`.astc` packer), **`basisu_unpack`** (universal texture decoder/inspector), and **`basisu_image`** (direct image-to-GPU transcoder CLI).
- **Multi-language & WASI ecosystem:** Independent bit-exact **safe-Rust** (`rust/`) and **pure-managed zero-`unsafe` C#** (`csharp/`) XUASTC LDR decoders and real-time BC7/ASTC 4x4 encoders, **Python** native + WASI wheels (`python/`), and expanded 64-bit **C API & WASI** modules (`readme_wasi.md`).
- **WebGL & glTF 2.0:** Rebuilt **[Live WebGL Demos](https://binomial.biz/)** ([KTX2 Studio](https://binomial.biz/ktx2_studio/), [glTF 2.0 Showcase](https://binomial.biz/gltf/), [Texture Viewer](https://binomial.biz/texture_test/), [Image Input](https://binomial.biz/basisu_image/), [Texture Video](https://binomial.biz/video_test/), [Shader Deblocking](https://binomial.biz/shader_deblocking/)), reusable Apache 2.0 Three.js glTF 2.0 loader modules (`webgl/gltf/`), and Emscripten 6.0.10 SIMD/pthreads/WASM64 builds with optional [Ultra HDR](https://en.wikipedia.org/wiki/Ultra_HDR) support.
- **Clean-room XUASTC LDR specification:** Updated [XUASTC LDR Specification](https://github.com/BinomialLLC/basis_universal/wiki/XUASTC-LDR) paired with the standalone [`BinomialLLC/xuastc_spec`](https://github.com/BinomialLLC/xuastc_spec) conformance kit and Lean 4 proofs.

---

## Repository Directories

| Directory / File | Contents |
|---|---|
| `transcoder/` | Standalone C++17 transcoder library (also supports direct image/HDR input & real-time encoding). |
| `encoder/` | C++17 encoder library, GPU texture unpacker, fast LDR metrics, and pure C API (`bu_*` / `bt_*`). |
| `encoder_lib/` | Static encoder library Visual Studio project. |
| `bin/` | Build output directory for native and WASI command-line tools. |
| `rust/` | Safe-Rust workspace (`xuastc-dec`, `rt-encode`, `rt-pack`). See [`rust/README.md`](rust/README.md). |
| `csharp/` | Pure-managed C# solution (`netstandard2.1` + `.NET 8` CLIs). See [`csharp/README.md`](csharp/README.md). |
| `python/` | Python bindings (`basisu_py`) with native and WASI backends. See [`python/README.md`](python/README.md). |
| `webgl/` | Emscripten JavaScript/WebAssembly encoder, transcoder, `basisu_image`, `basisu_exr`, and WebGL2 demos. See [`webgl/README.md`](webgl/README.md). |
| `contrib/single_file_transcoder/` | Pre-amalgamated single-file `basisu_transcoder.cpp` and `combine.py`. See [`contrib/single_file_transcoder/README.md`](contrib/single_file_transcoder/README.md). |
| `example/`, `example_capi/`, `example_transcoding/` | Minimal C++ and pure C API usage examples. |
| `api_test/` | C/C++ API regression test suite (`basisu_api_test`). |
| `shader_deblocking_glfw/`, `shader_deblocking_d3d11/` | OpenGL (GLFW) and Direct3D 11 GPU deblocking shader demos. See [`shader_deblocking_glfw/README.md`](shader_deblocking_glfw/README.md) and [`shader_deblocking_d3d11/README.md`](shader_deblocking_d3d11/README.md). |
| `zstd/`, `3rdparty/`, `OpenCL/` | Vendored Zstd (`zstd.c` / `zstddeclib.c`), Wuffs image decoders, and OpenCL headers/libs. |
| `test_files/` | Sample LDR/HDR input images used by self-tests and examples. |
| `readme_wasi.md` | Building and running WASI CLI and pure C API library `.wasm` modules. See [`readme_wasi.md`](readme_wasi.md). |

---

## Building & Testing

For full, single-page build instructions covering C++, C API, WebGL/Emscripten, WASI, Rust, C#, Python, and companion GPU demos, see **[`BUILDING.md`](BUILDING.md)** (and [Wiki: How to Build](https://github.com/BinomialLLC/basis_universal/wiki/How-to-Build) for deep compiler flags).

Requires a **C++17** compiler (`-std=c++17` / `/std:c++17`) and **CMake 3.20+**. No external dependencies are required for the core C++ tools.

### C++ Tools (CMake & Visual Studio)

**CMake (Linux / macOS):**

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

**CMake (Windows — works with Visual Studio 2022 and 2026):**

```sh
cmake -S . -B build
cmake --build build --config Release --parallel
```

**Windows Visual Studio:** Open [`basisu.sln`](basisu.sln) (targets **VS 2026 / `v145`** — retarget if using VS 2022, or use CMake above) and build **Release** or **Debug** for `x64`, `x86`, `ARM64`, or `ARM64EC`.

Binaries are written to `bin/` (Debug CMake builds append `D`, e.g. `bin/basisuD`). CMake enables SSE 4.1 / AVX2 / ARM64 NEON by default on matching targets (pass `-DBASISU_SSE=OFF` for pre-SSE4.1 Linux/macOS x86/x64). Run the C++ self-tests from `bin/` (omit `./` in Windows `cmd.exe`):

```sh
cd bin
./basisu -test_determinism            # zero-external-file cross-OS/ISA bit-exact SHA-256 self-test
./basisu -test_all                    # all 7 built-in suites (metrics, ETC1S/UASTC, XUASTC, HDR, codecs; multi-minute)
./basisu -test_codecs                 # 1,170-case codec round-trip & transcode regression table
./basisu_unpack -test                 # in-memory unpacker/reader/writer/CLI self-test
./basisu_test -rand                   # basisu::rand PRNG determinism test (also -miniz, -huffman, -pack_random, -arith_random)
./basisu_api_test                     # C/C++ API regression suite (add --full or --extended for deeper runs)
```

*Standalone transcoder note:* When compiling `transcoder/basisu_transcoder.cpp` directly, use `-O2 -DNDEBUG -std=c++17 -fno-strict-aliasing -ffp-contract=off` (plus `-msse4.1` on GCC/Clang x86/x64 for SSE 4.1; see [`BUILDING.md`](BUILDING.md) for ARM64/MSVC/Wuffs flags), never enable `-ffast-math` / `/fp:fast`, compile `zstd/zstddeclib.c` as C (unless building with `-DBASISD_SUPPORT_KTX2_ZSTD=0`), and call `basist::basisu_transcoder_init(true)` at startup.

### Custom XUASTC mip packing

The C++ encoder calls `basis_compressor_params::m_xuastc_pack` once per 2D slice at each mip level after fitting the blocks. A packer calls `write_mip` once to emit a native slice and can wrap it in an application-specific payload beginning with `basist::astc_ldr_t::XUASTC_LDR_CUSTOM_SYNTAX`. Register the matching reader with `basist::astc_ldr_t::set_xuastc_custom_unpacker` before decoding. See [the round-trip example](example/example.cpp).

To store the streams verbatim for compression by an asset archive, enable `-DBASISU_XUASTC_PACK_NONE=ON` on both sides (default OFF) and select the reference packer.

```cpp
basisu::basis_compressor_params params;
params.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUASTC_LDR_4x4, 100, 1);
params.m_xuastc_pack = basisu::astc_ldr::pack_uncompressed_mip;
```

Profile ID `cCustom = 3` fits the existing two-bit encoder option. The custom slice starts with byte `7`. Bytes `3`–`5` keep their striped meanings. Stock readers cannot decode custom slices. The reference layout uses one unstriped stream table, including for small mips.

`-DBASISU_XUASTC_PACK_ARITHMETIC=OFF` omits arithmetic and hybrid coding (default ON). Full Zstd then uses Zstd even on small mips. The encoder still requires Zstd. A standalone transcoder can omit both entropy coders with `BASISD_SUPPORT_XUASTC_ARITH=0`, `BASISD_SUPPORT_KTX2_ZSTD=0` and `BASISD_SUPPORT_XUASTC_PACK_NONE=1`. Set `BASISD_SUPPORT_UASTC=0` to also omit UASTC LDR and HDR decoding.

### Rust (`rust/`, Rust 1.87+)

```sh
cd rust
cargo build --release --locked   # or ./build.sh (Linux/macOS) / build.bat (Windows) to also copy CLIs into ../bin
cargo test --locked
```

### C# (`csharp/`, .NET SDK 8+)

```sh
cd csharp
dotnet build BasisUniversal.sln -c Release
dotnet test BasisUniversal.sln -c Release
```

### WebGL, WASI, Python & Single-File Transcoder

- **WebGL / Emscripten** (prebuilt `.wasm`/`.js` already in `webgl/*/build/` for local demos; rebuilding tested with Emscripten 6.0.10 on Linux/macOS/WSL 2): `cd webgl && ./build.sh && ./test_node.sh` (or `./test_node.sh --st-only` for a fast 4-module check; see [`BUILDING.md`](BUILDING.md#3-webgl--emscripten-wasm--local-demos) and [`webgl/README.md`](webgl/README.md)).
- **WASM / WASI** (WASI SDK 29.0 / 33.0): see [`BUILDING.md`](BUILDING.md#4-wasm-wasi) and [`readme_wasi.md`](readme_wasi.md).
- **Python** (Python 3.11+): build from source or build/install a local wheel with `python/build_wheel.py` (not yet published on PyPI) — see [`BUILDING.md`](BUILDING.md#5-rust-c-python--companion-demos) and [`python/README.md`](python/README.md).
- **Single-file transcoder**: see [`contrib/single_file_transcoder/README.md`](contrib/single_file_transcoder/README.md).

---

## Command-Line Tools & Quick Start

Run C++ tools from `bin/` (use `./basisu -help <topic>` or `./basisu -help_all`, or see the full [Command-Line Options & Recipes Wiki](https://github.com/BinomialLLC/basis_universal/wiki/basisu.exe-Command-Line-Tool-Options) for `-lrdo`, `-linear`/normal maps, HDR caveats, `-tonemap`, `-compare`, and unpack filters):

### C++ Tools (`bin/`)

```sh
# Compress to XUASTC LDR 6x6 (.ktx2, with or without LRDO), plain ASTC LDR 6x6 (with optional LZ-RDO), XUBC7, UASTC, ETC1S, or HDR
./basisu -xuastc_ldr_6x6 -quality 75 -effort 4 ../test_files/kodim01.png
./basisu -xuastc_ldr_6x6 -quality 75 -lrdo 40 -effort 4 ../test_files/kodim01.png -output_file kodim01_xuastc6x6_lrdo.ktx2   # XUASTC LDR with perceptual LRDO (new for v3.0)
./basisu -astc_ldr_6x6 -lrdo 40 -effort 4 ../test_files/kodim01.png -output_file kodim01_astc6x6.ktx2
./basisu -xubc7 -quality 75 -lrdo 40 -effort 4 ../test_files/kodim01.png -output_file kodim01_xubc7.ktx2
./basisu -uastc -quality 75 -effort 4 -mipmap ../test_files/kodim01.png -output_file kodim01_uastc.ktx2
./basisu -quality 75 ../test_files/kodim01.png -output_file kodim01_etc1s.ktx2   # ETC1S (default LDR mode)
./basisu -effort 4 ../test_files/Desk.exr            # UASTC HDR 4x4 (default for HDR)
./basisu -hdr_6x6 -effort 4 ../test_files/Desk.exr -output_file Desk_hdr6x6.ktx2
./basisu -hdr_6x6i -quality 95 -effort 4 ../test_files/Desk.exr -output_file Desk_hdr6x6i.ktx2

# Inspect, validate, or unpack .ktx2 / .basis files
./basisu -info kodim01.ktx2
./basisu -validate kodim01.ktx2
./basisu kodim01.ktx2

# Direct GPU texture packing, universal unpacking, and direct image-to-GPU transcoding
./basisu_pack -format BC7 -mipmap ../test_files/kodim01.png -output_file kodim01_bc7.dds
./basisu_unpack kodim01_bc7.dds
./basisu_image -format BC7 -mipmap ../test_files/kodim01.png -output_file kodim01_bc7.ktx2
```

### Rust CLIs (`bin/` after `./build.sh` / `build.bat`, or `rust/target/release/`)

```sh
# Run from bin/ (omit ./ in Windows cmd.exe; or from rust/ invoke ./target/release/xuastc-dec & ./target/release/rt-pack)
# Inspect, validate, and unpack an XUASTC LDR .ktx2 file to .astc, .png, and BC7 .dds
./xuastc-dec info ../test_files/lake_xuastc_zstd.ktx2
./xuastc-dec validate ../test_files/lake_xuastc_zstd.ktx2
./xuastc-dec unpack ../test_files/lake_xuastc_zstd.ktx2 --out-dir out

# Real-time encode a raster image to BC7 (.dds/.ktx2) or ASTC LDR 4x4 (.astc/.ktx2)
./rt-pack -format BC7 ../test_files/kodim01.png -output_file kodim01.dds
./rt-pack -format ASTC_4x4 -astc_rt ../test_files/kodim01.png -output_file kodim01.astc
```

### C# CLIs (`csharp/cli/*/bin/Release/net8.0/`)

```sh
# Run from csharp/ after `dotnet build BasisUniversal.sln -c Release` (creates native xuastc-dec / rt-pack executables)
# Inspect, validate, and unpack an XUASTC LDR .ktx2 file
./cli/XuastcDecCli/bin/Release/net8.0/xuastc-dec info ../test_files/lake_xuastc_zstd.ktx2
./cli/XuastcDecCli/bin/Release/net8.0/xuastc-dec validate ../test_files/lake_xuastc_zstd.ktx2
./cli/XuastcDecCli/bin/Release/net8.0/xuastc-dec unpack ../test_files/lake_xuastc_zstd.ktx2 --out-dir out

# Real-time encode a raster image to BC7 or ASTC LDR 4x4
./cli/RtPackCli/bin/Release/net8.0/rt-pack -format BC7 ../test_files/kodim01.png -output_file kodim01.dds
./cli/RtPackCli/bin/Release/net8.0/rt-pack -format ASTC_4x4 -astc_rt ../test_files/kodim01.png -output_file kodim01.astc
```

---

## Tested Platforms & Compilers

- **Windows 11 (x86 / x64)** — Visual Studio 2026 18.12–18.13 (MSVC 19.44 / 19.52 or ClangCL 22.1.3) and Visual Studio 2022 17.14 (MSVC 19.44 or ClangCL 19.1.5)
- **Windows 11 (ARM64 / ARM64EC)** — Visual Studio 2026 18.13 (MSVC 19.44 / 19.52 or ClangCL 22.1.3, Snapdragon X Elite)
- **Ubuntu Linux (x86_64)** — 24.04.5 LTS (`noble`, incl. WSL2: GCC 13.3.0, Clang 18.1.3–20.1.2), 26.04.1 LTS (`resolute`, incl. WSL2: GCC 15.2.0, Clang 21.1.8), and 26.10 (`stonking`: GCC 15.3.0, Clang 22.1.8)
- **macOS 27.2.1 (arm64, Apple Silicon)** — Apple Clang 21.0.0, Homebrew GCC 16.2.0, Homebrew Clang 23.1.5
- **Debian Linux 12 (`bookworm`, arm64, Raspberry Pi 5)** — GCC 12.2.0, Clang 14.0.6
- **Ubuntu Linux 24.04.5 LTS (RISC-V `riscv64`, Orange Pi RV2)** — GCC 13.3.0, Clang 18.1.3
- **FreeBSD 15.1 / GhostBSD 26.3 (`amd64`)** — Clang 19.1.7
- **Android (Termux, arm64)** — Clang 21.1.8
- **Arch Linux ARM ([Pinebook Pro](https://pine64.org/devices/pinebook_pro/))** — GCC 12.1
- **Toolchains & runtimes** — CMake 3.20+ (tested 3.25–4.5), Emscripten 6.0.10 (WebGL modules built/measured on 6.0.10; previously 4.0.19), Node.js 24.19.0 (full WASM64 suite; 22.22.1 for `--st-only`), WASI SDK 29.0 / 33.0, Wasmtime 39.0.0, Rust 1.87–1.100, .NET SDK 8 / 9, Python 3.11–3.15

---

## Documentation, License, Security & Contact

- **Docs & Wiki:** [`BUILDING.md`](BUILDING.md) · [Basis Universal Wiki](https://github.com/BinomialLLC/basis_universal/wiki) · [How to Build](https://github.com/BinomialLLC/basis_universal/wiki/How-to-Build) · [How to Use the Transcoder](https://github.com/BinomialLLC/basis_universal/wiki/How-to-Use-and-Configure-the-Transcoder) · [What's New in v3.0](https://github.com/BinomialLLC/basis_universal/wiki/Whats-New-in-v3.0) · [Release Notes](https://github.com/BinomialLLC/basis_universal/wiki/Release-Notes) · [KTX2 Technical Details](https://github.com/BinomialLLC/basis_universal/wiki/KTX2-File-Format-Support-Technical-Details) · [Texture Viewing Tools](https://github.com/BinomialLLC/basis_universal/wiki/Texture-Viewing-Tools)
- **Contributing & AI Agents:** Both human and AI-assisted contributions are welcome — see [`CONTRIBUTING.md`](CONTRIBUTING.md), [`AGENTS.md`](AGENTS.md) ([`CLAUDE.md`](CLAUDE.md)), and [`llms.txt`](llms.txt).
- **License & Legal:** Copyright © 2016–2026 Binomial LLC. Licensed under the [Apache License 2.0](LICENSE) — see [`NOTICE`](NOTICE) (modified redistributed files must carry prominent change notices per Apache 2.0 §4(b)). Basis Universal™ is a trademark of Binomial LLC; KTX™ is a trademark of [The Khronos Group Inc.](https://www.khronos.org/ktx/) The repository is [REUSE](https://reuse.software/)-compliant — see [`.reuse/dep5`](.reuse/dep5), [`LICENSES/`](LICENSES/), and [Legal / IP / Third-Party Licenses](https://github.com/BinomialLLC/basis_universal/wiki/Legal-IP-License-Information) (the standalone transcoder has no required third-party dependencies beyond optional Zstd).
- **Security:** Binomial LLC handles security reports and fixes for the Basis Universal codecs in this repository — see the GitHub Security tab or [`SECURITY.md`](SECURITY.md).
- **Contact & Sponsors:** E-mail `info @ binomial dot info` · Twitter/X [`@_binomial`](https://twitter.com/_binomial) · [Sponsors and Supporters](https://github.com/BinomialLLC/basis_universal/wiki/Sponsors-and-Supporters)
