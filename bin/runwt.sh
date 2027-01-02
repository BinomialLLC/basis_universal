#!/usr/bin/env bash
# Runs the multithreaded WASI tool basisu_mt.wasm (wasi-threads) with the wasmtime on PATH. Example: ./runwt.sh ../test_files/kodim01.png
#
# The multithreaded (_mt) WASI modules need a wasmtime that still supports wasi-threads (-S threads / --wasi threads): pinned to
# wasmtime 39 (verified 39.0.0 and 40.0.0-46.0.0; 40-46 also need --wasm shared-memory=yes, which 39 doesn't know). wasmtime 47 and later
# reject "-S threads" ("the -Sthreads flag is no longer supported"), so the _mt modules can't run there: this script then prints SKIP and
# exits with 77 (the usual "skipped" exit code) without running. Versions before 39 are untested. Use runw.sh (basisu_st.wasm) on current wasmtime. See readme_wasi.md.
ver=$(wasmtime --version 2>/dev/null | awk '$1=="wasmtime"{print $2; exit}')
major=${ver%%.*}
if [[ ! "$major" =~ ^[0-9]+$ ]]; then
    echo "runwt.sh: ERROR: no usable wasmtime on PATH (basisu_mt.wasm needs wasmtime 39, see readme_wasi.md)" >&2
    exit 1
fi
major=$((10#$major))
if (( major >= 47 )); then
    echo "SKIP: runwt.sh: wasmtime $ver dropped wasi-threads (-S threads), which basisu_mt.wasm needs: install wasmtime 39.0.0 (see readme_wasi.md), or use runw.sh (single threaded)"
    exit 77
fi
flags=(--wasm threads=yes --wasi threads=yes)
if (( major >= 40 )); then
    flags+=(--wasm shared-memory=yes)
fi
exec wasmtime run --dir=. --dir=../test_files "${flags[@]}" ./basisu_mt.wasm "$@"
