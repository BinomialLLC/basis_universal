<!-- Copyright 2019-2026 Binomial LLC -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# Contributing to Basis Universal

Thank you for your interest in contributing to Basis Universal!

**AI agents and AI-assisted contributions are welcome** — see [`AGENTS.md`](AGENTS.md) for the repository layout, determinism and clean-room invariants, and exact build/verification commands.

## Guidelines

1. **License & Clean-Room Provenance (Apache-2.0):** All contributions are submitted under the repository's [Apache License 2.0](LICENSE). Never copy, clone, or transcribe third-party library code or non-spec tables into Basis Universal's source files.
2. **Preserve Cross-Platform Bitwise-Exact Determinism:** Keep FP contraction disabled (`-ffp-contract=off` / `/fp:precise`), use `basisu::sort` / `basisu::partial_sort` and `basisu::rand` (never `std::sort` or STL `<random>` distributions), and keep `basisu -test_determinism` and `basisu -no_simd -test_determinism` passing.
3. **Keep Generated & Mirrored Files in Sync:**
   - Transcoder edits: sync `contrib/single_file_transcoder/` as needed.
   - CLI help edits (`cmd_help/*.txt`): run `python3 cmd_help/process.py` and verify `python3 cmd_help/process.py --check` (use `python` on Windows).
4. **Verify Before Opening a PR:** Run `ctest --test-dir build --output-on-failure` (which exercises `basisu -version`, `basisu -test_determinism`, and `basisu_api_test --quick`) and `basisu_unpack -test`. See [`BUILDING.md`](BUILDING.md) and [`AGENTS.md`](AGENTS.md) for sanitizer and platform build flags.
5. **Security Issues:** Please report security vulnerabilities privately as described in [`SECURITY.md`](SECURITY.md).
