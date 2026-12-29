# Basis Universal C# Port (`csharp/`)

Pure managed, **zero-`unsafe`**, **zero-P/Invoke** C# port of Basis Universal's XUASTC LDR decoder, ASTC helpers, real-time BC7/ASTC encoder (`bc7f` / `rt-encode`), and CLI tools — mirrored 1-to-1 from the Rust port (`../rust/`) against the frozen C++ `../transcoder/` oracle.

## Design Goals & Engine Compatibility

- **Unity 2021.2+ / Unity 6 & Godot 4.x compatible:** Every core library project targets `netstandard2.1` (`BasisUniversal.TexFiles` multi-targets `netstandard2.1;net8.0` for `net8.0` atomic-file support while remaining `netstandard2.1`-compatible for Unity and Godot) with `<LangVersion>9.0</LangVersion>`, `<AllowUnsafeBlocks>false</AllowUnsafeBlocks>`, `<ImplicitUsings>disable</ImplicitUsings>`, and **zero NuGet dependencies**.
- **Pluggable Zstd (`IZstdDecompressor`):** Core decoding has zero Zstd dependency (arithmetic-coded XUASTC `.ktx2` files work out of the box). For hybrid and full-Zstd `.ktx2` files, callers supply any `IZstdDecompressor` implementation (for example, the separate optional `BasisUniversal.XuastcDec.ZstdSharp` adapter referencing MIT-licensed `ZstdSharp.Port`, a native `libzstd` wrapper, or `.NET 11+`'s built-in `ZstandardDecoder`).
- **1-to-1 Rust ↔ C# Backportability:** Files, types, methods, control flow, and comments mirror `../rust/` and `../transcoder/` directly.
- **Bit-Exact Determinism:**
  - Explicit `float` operations (`MathF.*`, `DetOps.F32ToI32Sat`, `DetOps.MaximumF`, `DetOps.ClampF`), explicit `unchecked { ... }` for wrap-around integer math, deterministic sorting, and `CultureInfo.InvariantCulture`.
  - **Unity Mono `-O=-float32` / `conv.r4` narrowing-cast determinism:** All runtime `float` arithmetic emits explicit `(float)` / CIL `conv.r4` narrowing casts so binary32 rounding matches C++ and Rust even on Unity Mono runtimes that default to double-precision intermediate evaluation (`-O=-float32`).
  - `DetOps.CheckFpEnvironment()` performs a runtime IEEE-754 probe for rounding mode, signed zero, NaN, FTZ/DAZ, wider-than-binary32 evaluation, and single/double-precision FMA contraction (catching Unity IL2CPP Clang `-ffp-contract=on` or Burst `FloatMode.Fast`). `DetOps.EnsureFpEnvironmentChecked()` emits 0 bytes on compliant runtimes (including Mono where only `wider-than-f32;` triggers, since all runtime `float` operations use explicit `conv.r4` narrowing casts) and prints a warning/error banner to `stderr` only on actionable hazards.
  - `PortSyncTests` verifies LF-normalized SHA-256 hashes of all 12 watched C++ `../transcoder/` files pinned in [`../rust/PORT_SYNC.json`](../rust/PORT_SYNC.json).

## Layout

| Path | Target | Description |
|---|---|---|
| `src/BasisUniversal.AstcHelpers/` | `netstandard2.1` | Full `astc_helpers` port (constants, tables, `Uint128`, BISE, block modes, partitions, unpack, pack, CEM endpoints, weight upsampling, 4-mode texel decode) + `DetOps` |
| `src/BasisUniversal.Bc7f/` | `netstandard2.1` | `bc7u` + `bc7f` real-time BC7 encoder (mirrors `rust/bc7f`) |
| `src/BasisUniversal.Bc7fAstc/` | `netstandard2.1` | `bc7f` ASTC LDR 4x4 encoder, BC7→ASTC 4x4 transcoder, and XUASTC endpoint conversion helpers (zero Zstd dep) |
| `src/BasisUniversal.RtEncode/` | `netstandard2.1` | Real-time BC7 / ASTC 4x4 image encoder with pluggable `ParallelFor` scheduler (mirrors `rust/rt-encode`, zero Zstd dep) |
| `src/BasisUniversal.XuastcDec/` | `netstandard2.1` | KTX2 parser, XUASTC LDR decoder (arith/hybrid/Zstd/striped), 0-ULP IDCT, deblocking, ASTC/RGBA8/BC7 transcoding, pluggable `IZstdDecompressor` seam (zero NuGet deps; mirrors `rust/xuastc-dec`) |
| `src/BasisUniversal.XuastcDec.ZstdSharp/` | `netstandard2.1` | Optional pure-managed `IZstdDecompressor` adapter referencing MIT-licensed `ZstdSharp.Port` |
| `src/BasisUniversal.TexFiles/` | `netstandard2.1;net8.0` | Zero-dep `.astc` / `.dds` / `.ktx2` / stored-DEFLATE `.png` writers & readers + atomic file output (mirrors `rust/tex-files` & `xuastc-dec-cli/src/png.rs`) |
| `cli/XuastcDecCli/` & `cli/RtPackCli/` | `net8.0` | CLI tools (`xuastc-dec`, `rt-pack`) mirroring `rust/xuastc-dec-cli` and `rust/rt-pack-cli` (NativeAOT-clean `xuastc-dec`; `RtPackCli` references NuGet `StbImageSharp` 2.30.16 — Public Domain/MIT, not vendored — to load input images) |
| `tests/BasisUniversal.Tests/` | `net8.0` | xUnit test suite, `PORT_SYNC.json` guard, shared C++ oracle goldens (`../rust/**/golden*_cpp.txt`), CLI & pinned file-format tests |
| `tests/BasisUniversal.Xcheck/` | `net8.0` | C++ oracle differential dump verifier & `e2e-dump` / `bc7-transcode` harness (CoreCLR & NativeAOT) |

## Multi-Backend Verification Matrix

Although Roslyn (`csc`) is the universal C# frontend across `.NET`, Unity 2021.2+, and Godot 4, machine-code generation, FP contraction, shift/overflow handling, and IL trimming depend on the **execution backend / AOT compiler**. The port is verified across **4 C# backends**:

### 1. CoreCLR RyuJIT (Windows `.NET 9` & Linux `.NET 8`, Release + Checked Debug)
```powershell
# Windows (.NET 9 SDK with RollForward=Major)
dotnet test BasisUniversal.sln -c Release
dotnet test BasisUniversal.sln -c Debug -p:CheckForOverflowUnderflow=true
```
```bash
# Linux (.NET 8 SDK; use a separate --artifacts-path if sharing a tree with Windows)
dotnet test BasisUniversal.sln -c Release --artifacts-path <artifacts-dir>
dotnet test BasisUniversal.sln -c Debug -p:CheckForOverflowUnderflow=true --artifacts-path <artifacts-dir>
```

### 2. CoreCLR RyuJIT No-HW-Intrinsics & Tier-1 Optimizing JIT
Disables SSE4.1/AVX2/FMA hardware intrinsics and forces Tier-1 optimizing codegen from the first invocation:
```powershell
$env:DOTNET_EnableHWIntrinsic='0'
$env:DOTNET_TieredCompilation='0'
dotnet test BasisUniversal.sln -c Release
```
```bash
DOTNET_EnableHWIntrinsic=0 DOTNET_TieredCompilation=0 \
  dotnet test BasisUniversal.sln -c Release --artifacts-path <artifacts-dir>
```

### 3. NativeAOT (`ILC` Ahead-of-Time Native Compiler)
Compiles IL directly to a standalone native binary with full IL trimming — a completely separate codegen pipeline from JIT and a close proxy for Unity IL2CPP / console AOT:
```bash
# Linux x64 (or win-x64 on Windows with VS C++ Build Tools)
dotnet publish tests/BasisUniversal.Xcheck/BasisUniversal.Xcheck.csproj \
  -c Release -r linux-x64 -p:EnableNativeAot=true \
  --artifacts-path <aot-artifacts-dir> -o <aot-out-dir>
<aot-out-dir>/BasisUniversal.Xcheck verify-xchk <path/to/decode-phys.xchk>
```

### 4. Mono Runtime (`Mini` JIT — Unity Editor Runtime Family)
Exercises the `netstandard2.1` libraries under Mono's independent `Mini` JIT compiler, including `-O=-float32` (default double-precision intermediate evaluation) where explicit `(float)` / CIL `conv.r4` narrowing casts preserve bit-exact binary32 results. Requires **Mono 6.12+ / Unity 2021.2+** (which implements `.NET Standard 2.1` `ReadOnlySpan<T>.get_Item`; older `mono 6.8` packages only ship `.NET Standard 2.0`).

## C++ Oracle Cross-Check (`BasisUniversal.Xcheck`)

`BasisUniversal.Xcheck` replays binary `XCHK` v7 / `XDEC` v3 / `ktx2-dump` / BC7 oracle dumps produced from the frozen C++ `transcoder/` and verifies **0-byte / 0-ULP mismatch** across every record (plus `--perturb-rec N` anti-vacuous negative checks):
```bash
# Examples:
dotnet run -c Release --project tests/BasisUniversal.Xcheck -- verify-xchk <path/to/decode-phys.xchk>
dotnet run -c Release --project tests/BasisUniversal.Xcheck -- verify-dct <path/to/dct.xchk>
dotnet run -c Release --project tests/BasisUniversal.Xcheck -- verify-deblock <path/to/deblock.xchk>
dotnet run -c Release --project tests/BasisUniversal.Xcheck -- verify-ktx2 <path/to/ktx2.txt>
dotnet run -c Release --project tests/BasisUniversal.Xcheck -- verify-xdec <path/to/xdec.xdec>
dotnet run -c Release --project tests/BasisUniversal.Xcheck -- e2e-dump test_files/lake_xuastc_zstd.ktx2 --out-dir <out-dir>
dotnet run -c Release --project tests/BasisUniversal.Xcheck -- bc7-transcode --in test_files/lake_xuastc_zstd.ktx2 --out <bc7.txt>
```

### Verified Parity Summary
- **Unit, CLI & Shared C++ Golden Suite:** All xUnit tests passing with `0` warnings across Windows `.NET 9` & Linux `.NET 8` (Release, `DOTNET_EnableHWIntrinsic=0 DOTNET_TieredCompilation=0`, and Checked Debug `-p:CheckForOverflowUnderflow=true`).
- **Live C++ Oracle Cross-Checks (CoreCLR + NoHWIntrinsic + Checked Debug + NativeAOT `ILC`):**
  - `AstcHelpers` (all 24 oracle record kinds / 2.3M+ records): **0 mismatches**
  - `Bc7f` (100k decode + 144k encode records): **0 mismatches**
  - `Bc7fAstc` & `RtEncode` (240k ASTC encode/transcode records + 2,028 `rt-encode` goldens): **0 mismatches**
  - `XuastcDec` (`arith`/`arith-prime`/`bits`/`sbits`/`dct` [68,460 `f32` IDCT outputs at strict 0-ULP]/`deblock` [2.85M pixels], KTX2 [28,167 records], level decode [537,594 DCT weights, `d1=d2=d3+=0`]): **0 mismatches**
- **Internal 48,255-File 3-Way Corpus Differential Sweep (C++ == Rust == C# NativeAOT `ILC`):**
  - Tested against an **internal regression corpus** (not shipped in this repository) covering all XUASTC LDR block sizes, profiles, syntaxes, and mip levels: **48,255/48,255 PASS, 0 DIFFS** (`102,383` images × 5 decode modes = `511,915` full image decodes per implementation across ASTC passthrough, RGBA8 deblocked, RGBA8 raw, BC7 default, and BC7 HQ + exact-opaque-alpha; all three 16,204,199-byte SHA-256 TSVs matched byte-for-byte).
- **Random XUASTC `.ktx2` Sweeps (Release NativeAOT `ILC` + Checked Debug `-p:CheckForOverflowUnderflow=true` with `Debug.Assert` active):**
  - **400/400 PASS, 0 FAIL, 0 asserts** vs. C++ transcoder (`736` `.astc` images byte-exact, `1,472` deblocked/raw RGBA8 `.png` images pixel-exact, `8,832` BC7 transcode combinations byte-exact, `400/400` `xuastc-dec validate` PASS).

### Performance Snapshot (AMD Ryzen 9 9950X, 16C/32T Linux x64, 10 Diverse XUASTC `.ktx2` Files, Warm In-Process Median)
| Workload | Threads | C++ SIMD (SSE 4.1) | C++ Scalar | Rust (Safe Scalar) | C# NativeAOT (`ILC`) | C# CoreCLR (RyuJIT) |
| :--- | :---: | ---: | ---: | ---: | ---: | ---: |
| ASTC-only | 1T / 32T | 103.7 / 40.9 ms | 105.5 / 42.4 ms | 187.2 / 84.4 ms | 295.4 / 109.4 ms | 304.8 / 123.5 ms |
| RGBA8 (default db) | 1T / 32T | 130.0 / 54.4 ms | 166.7 / 66.1 ms | 328.6 / 121.0 ms | 481.0 / 172.0 ms | 466.5 / 199.3 ms |
| BC7 (1-pass default) | 1T / 32T | 274.2 / 97.3 ms | 350.4 / 119.9 ms | 591.8 / 152.0 ms | 932.4 / 233.7 ms | 934.0 / 230.0 ms |
