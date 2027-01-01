<!-- Copyright 2019-2026 Binomial LLC -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# AGENTS.md — Guide for AI Coding Agents & Contributors

**AI coding agents are welcome in Basis Universal.** We do not block AI-assisted bug reports, pull requests, bindings, audits, tests, or clean-room decoder implementations. All contributions (human or AI-assisted) are judged by the same bar: clean license provenance, bitwise-exact determinism, clear diffs, and passing tests.

For developers and AI agents building independent clean-room **XUASTC LDR** decoders, see our standalone specification and conformance kit: **[`BinomialLLC/xuastc_spec`](https://github.com/BinomialLLC/xuastc_spec)** (normative specs, reference vectors, machine-checked Lean 4 proofs, and automated bitwise-exact verification).

---

## Repository Map

| Path | Role |
|---|---|
| `transcoder/` | Standalone C++17 transcoder, real-time LDR/HDR block & image encoders, `.ktx2`/`.basis`/`.dds` readers (zero encoder-library dependency) |
| `encoder/` | C++17 supercompression & offline GPU texture encoder library (`ETC1S`, `UASTC`, `XUASTC`, `XUBC7`, `ASTC`, `BCn`, `HDR`, `fpng2`, resampler, metrics) |
| `contrib/single_file_transcoder/` | Pre-amalgamated single-file transcoder (`basisu_transcoder.cpp`) — keep in sync with `transcoder/` |
| `basisu_tool.cpp`, `basisu_pack_tool.cpp`, `basisu_unpack_tool.cpp`, `basisu_image_tool.cpp` | The 4 user-facing CLI tools (`basisu`, `basisu_pack`, `basisu_unpack`, `basisu_image`) |
| `cmd_help/` | Source CLI help texts (`cmd_help.txt`, `pack_help.txt`, `unpack_help.txt`, `image_help.txt`) and generator (`python3 cmd_help/process.py`) |
| `api_test/`, `basisu_test.cpp`, `basisu_determinism_test.cpp` | Multi-tier C/C++ API regression suite (`basisu_api_test`), codec unit tests (`basisu_test`), and cross-ISA determinism suite (`-test_determinism`) |
| `python/`, `rust/`, `csharp/`, `webgl/` | Python bindings (`basisu_py`), independent safe-Rust (`#![forbid(unsafe_code)]`) and pure-managed zero-`unsafe` C# XUASTC/BC7f ports, and WebGL/Emscripten/glTF 2.0 modules |
| `zstd/`, `3rdparty/wuffs/` | Vendored Zstandard (optional system Zstd via `-DBASISU_USE_SYSTEM_ZSTD=ON`) and Wuffs LDR image decoders |
| `CMakeLists.txt`, `BUILDING.md` | Cross-platform CMake build (`x86_64`, `aarch64`, `WASI`, `Emscripten`, Python, static `musl`, distro packaging options) |

---

## Non-Negotiable Engineering Invariants

1. **Strict Apache-2.0 Clean-Room Hygiene:** Never copy, clone, or transcribe third-party library code or non-spec tuning tables into Basis Universal's source files. Calling public APIs of optional/vendored dependencies or implementing published normative standards is fine; mixing licenses or lifting implementation code is never allowed.
2. **Cross-Platform Bitwise-Exact Determinism:** Encoder and transcoder outputs must remain bitwise-exact across OSes, compilers, C++ standard libraries, `libm` implementations, thread counts, and SIMD ISAs (SSE 4.1, runtime AVX2, ARM64 NEON, WASM SIMD128, and scalar `-no_simd`):
   - Keep FP contraction off (`-ffp-contract=off` / `/fp:precise`); never enable `-ffast-math` / `/fp:fast`.
   - Keep `-fno-strict-aliasing` (required by the encoder/transcoder libraries).
   - Always use `basisu::sort` / `basisu::partial_sort` with strict total-order comparators (never `std::sort`, `std::partial_sort`, or `std::nth_element`).
   - Always use `basisu::rand` (never STL `<random>` distributions).
   - Never call unqualified `sqrt()`/`floor()`/`ceil()`/`round()`/`fabs()` on `float` (always use `sqrtf`/`floorf`/`ceilf`/`roundf`/`fabsf` or deterministic `det_*f` helpers); narrow init-only transcendentals from `double` to `float`.
   - Keep all number parsing/formatting locale-independent.
3. **Keep Generated & Mirrored Artifacts in Sync:**
   - When modifying `transcoder/`, regenerate/sync `contrib/single_file_transcoder/` and check `basisu_api_test`.
   - When editing `cmd_help/*.txt`, run `python3 cmd_help/process.py` and verify `python3 cmd_help/process.py --check` exits `0` (use `python` on Windows).
   - When changing `XUASTC LDR` or `bc7f` behavior, check `rust/` and `csharp/` parity (`rust/PORT_SYNC.json`, C# `PortSyncTests.cs`).
4. **Fail-Closed Sanitizers, Valgrind & Assertions:** This repository holds a high memory-safety bar — treat every ASan, UBSan, LSan, TSan, MSan, and Valgrind (`memcheck`/`helgrind`/`drd`, including leaks and uninitialized-value warnings) finding as a blocking error (`-DBASISU_SAN=ON`, `-fno-sanitize-recover=all`). Debug builds (`BASISU_DEBUG_CHECKS`) must pass with zero asserts; malformed input files must return clean errors without crashing.
5. **Never Weaken a Test to Make a Patch Pass:** Do not relax tolerances, skip checks, or silently update golden hashes to get green tests. Any intentional change to golden hashes, tolerances, or regression baselines requires an explicit explanation and supporting evidence.
6. **Verify You Are Testing the Binary You Built:** Because `CMakeLists.txt` writes executables into shared `./bin/` by default (and system packages may install `basisu` on `PATH`), invoke freshly built binaries by explicit path and isolate output directories (`-DCMAKE_RUNTIME_OUTPUT_DIRECTORY=<build_dir>/bin`) across compilers, architectures, and sanitizer builds.
7. **Measure Performance & Codec Changes Against Baseline:** Performance or codec PRs must report before/after throughput, compressed size, and quality against the unchanged baseline using identical inputs and settings — for codec changes, PSNR alone is not enough.

---

## Build & Verification Commands

```bash
# Configure & build (Release)
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build -j

# Standard CTest smoke suite (version, determinism, quick API tests)
ctest --test-dir build --output-on-failure

# Core verification commands (run from repo root)
./bin/basisu -version
./bin/basisu -test_determinism
./bin/basisu -no_simd -test_determinism
./bin/basisu -test_metrics
./bin/basisu_unpack -test
./bin/basisu_api_test --quick -q
python3 cmd_help/process.py --check

# Codec & full regression sweeps (longer)
./bin/basisu -test_codecs -test_dir ./test_files
./bin/basisu -test_all -test_dir ./test_files

# Sanitizer build (Linux/macOS; isolate bin dir so Release ./bin/ is not overwritten)
cmake -S . -B build_san -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBASISU_SAN=ON -DCMAKE_RUNTIME_OUTPUT_DIRECTORY=build_san/bin
cmake --build build_san -j
UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 ctest --test-dir build_san --output-on-failure

# Valgrind fail-closed check (Linux; run against a non-ASan RelWithDebInfo/Release build)
valgrind --leak-check=full --show-leak-kinds=all --errors-for-leak-kinds=all --error-exitcode=1 ./bin/basisu_api_test --quick -q
```

---

## Key Links

- **README & Format Matrix:** [`README.md`](README.md)
- **Build Instructions:** [`BUILDING.md`](BUILDING.md)
- **Contribution Guide:** [`CONTRIBUTING.md`](CONTRIBUTING.md)
- **Security Policy:** [`SECURITY.md`](SECURITY.md)
- **LLM/Agent Index:** [`llms.txt`](llms.txt)
- **Wiki & Specifications:** https://github.com/BinomialLLC/basis_universal/wiki
- **Prebuilt Releases:** https://github.com/BinomialLLC/basis_universal/releases
