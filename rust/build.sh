#!/bin/sh
# build.sh - builds the Rust CLIs (xuastc-dec, rt-pack) in Release and copies them into ../bin.
# Copyright (C) 2019-2026 Binomial LLC. All Rights Reserved. Licensed under the Apache License, Version 2.0.
#
# Linux, macOS or WSL. Needs Rust 1.87 or newer (https://rustup.rs). See README.md, "Building and testing".
# On Windows use build.bat instead. Takes no arguments (for other targets or profiles, run cargo yourself).

set -e
cd "$(dirname "$0")"

# Git Bash / MSYS / Cygwin on Windows: a copy to ../bin/xuastc-dec silently overwrites ../bin/xuastc-dec.exe (see README.md).
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*)
        echo "build.sh: this looks like Git Bash / MSYS / Cygwin on Windows; use build.bat (or WSL) instead" >&2
        exit 1
        ;;
esac

if ! command -v cargo >/dev/null 2>&1; then
    echo "build.sh: cargo not found. Install Rust from https://rustup.rs" >&2
    exit 1
fi

# The build date shown by `xuastc-dec --help` (UTC). The CLI rebuilds when it changes.
XUASTC_DEC_BUILD_DATE="$(date -u +%Y-%m-%d)"
export XUASTC_DEC_BUILD_DATE

cargo build --release --locked -p xuastc-dec-cli -p rt-pack-cli

# CARGO_TARGET_DIR moves cargo's output; follow it.
out="${CARGO_TARGET_DIR:-target}/release"

# Copy to a temporary name, then rename over the old binary: on macOS, overwriting a signed executable in place can get
# the next run killed (the kernel's cached code signature no longer matches).
mkdir -p ../bin
for exe in xuastc-dec rt-pack; do
    cp "$out/$exe" "../bin/.$exe.new"
    mv -f "../bin/.$exe.new" "../bin/$exe"
done
echo "Copied xuastc-dec and rt-pack to $(cd ../bin && pwd)"
