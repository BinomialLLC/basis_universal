#!/bin/sh

SCRIPT_DIR=$(cd "$(dirname "$0")" && pwd) || exit 1
cd "$SCRIPT_DIR" || exit 1

echo "Amalgamating files... this can take a while"
# The combine script requires Python 3.8 or higher
if ! python3 -c 'import sys; assert sys.version_info >= (3,8)' 2>/dev/null; then
  echo "Combine script: FAILED (requires Python 3.8 or higher as python3)"
  exit 1
fi
python3 combine.py -r ../../transcoder -k ../../zstd/zstd.h -o basisu_transcoder.cpp basisu_transcoder-in.cpp
# Did combining work?
if [ $? -ne 0 ]; then
  echo "Combine script: FAILED"
  exit 1
fi
echo "Combine script: PASSED"

# Compile the generated output
if ! command -v cc >/dev/null 2>&1 || ! command -v c++ >/dev/null 2>&1; then
  echo "(Skipping compile test)"
else
  # Build and run the smoke test in a temporary directory so we don't leave or
  # execute binaries inside the source tree.
  TMP_DIR=$(mktemp -d "${TMPDIR:-/tmp}/basisu_sft.XXXXXX") || exit 1
  trap 'rm -rf "$TMP_DIR"' EXIT INT TERM
  OUT_FILE="$TMP_DIR/tempbin"
  ZSTD_OBJ="$TMP_DIR/tempbin_zstddeclib.o"

  # The transcoder needs C++17. With KTX2 Zstd support enabled (the default in
  # basisu_transcoder-in.cpp) it also needs the Zstd single-file decoder
  # zstd/zstddeclib.c, which is C: compile it separately as C, without the
  # C++-only options, then link the object in.
  cc -Wall -Wextra -Os -g0 -DNDEBUG -fno-strict-aliasing -c -o "$ZSTD_OBJ" ../../zstd/zstddeclib.c
  # Did compilation work?
  if [ $? -ne 0 ]; then
    echo "Compiling zstddeclib.c: FAILED"
    exit 1
  fi
  c++ -std=c++17 -Wall -Wextra -Wno-unused-value -Os -g0 -DNDEBUG -fno-exceptions -fno-rtti -fno-strict-aliasing -ffp-contract=off -I../../transcoder -o "$OUT_FILE" examples/simple.cpp "$ZSTD_OBJ" -lm
  # Did compilation work?
  if [ $? -ne 0 ]; then
    echo "Compiling simple.cpp: FAILED"
    exit 1
  fi
  # Run the compiled smoke test
  "$OUT_FILE"
  retVal=$?
  # Did the test work?
  if [ $retVal -ne 0 ]; then
    echo "Running simple.cpp: FAILED"
    exit 1
  fi
  echo "Running simple.cpp: PASSED"
fi
