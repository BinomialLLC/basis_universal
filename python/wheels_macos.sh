#!/bin/bash
# Builds and tests the macOS arm64 wheels for Python 3.11-3.15 on an Apple Silicon Mac, from a source copy. See WHEELS.md.
# Usage (on the Mac): bash <src>/python/wheels_macos.sh <work dir>     (wheels in <work dir>/out, logs in <work dir>)
# Needs Homebrew's python@3.11 ... python@3.15 (/opt/homebrew/bin/python3.X). Each version gets a build venv ~/bu/pywheels/venv3XX
# (created once; pip downloads pybind11, setuptools, wheel, numpy, wasmtime, pytest, Pillow).
# Every version must build exactly one new wheel (an older one of that version in <work dir>/out is refused) and pass its tests: the last
# line is RESULT: PASS or RESULT: FAIL (exit code 1).
set -u
SRC=$(cd "$(dirname "$0")" && pwd)
W=$1
OUT=$W/out
mkdir -p $W $OUT
export BASISU_PY_REQUIRE_BACKENDS=native,wasm
FAILS=0; PASSED=0; NOTRUN=0
failed() { echo "FAILED: $*"; FAILS=$((FAILS + 1)); }
for v in ${BASISU_PY_VERSIONS:-3.11 3.12 3.13 3.14 3.15}; do
  T=${v/./}
  VENV=~/bu/pywheels/venv$T
  if [ ! -x $VENV/bin/python ]; then
    /opt/homebrew/bin/python$v -m venv $VENV > $W/venv_$T.log 2>&1 &&
    $VENV/bin/python -m pip install -q pybind11 setuptools wheel numpy wasmtime pytest Pillow delocate >> $W/venv_$T.log 2>&1
    rc=$?; echo "venv $v rc=$rc"
    [ $rc = 0 ] || { failed "venv $v"; continue; }
  fi
  OLD=$(ls $OUT/basisu-*-cp$T-cp$T-*.whl 2>/dev/null) || true
  [ -z "$OLD" ] || { failed "wheel $v: $OUT already holds $OLD"; continue; }
  (cd $SRC && $VENV/bin/python build_wheel.py $W/build_$T $OUT --jobs 6 > $W/build_$T.log 2>&1); rc=$?; echo "build $v rc=$rc"
  [ $rc = 0 ] || { failed "build $v"; continue; }
  WHL=$(ls $OUT/basisu-*-cp$T-cp$T-macosx_11_0_arm64.whl 2>/dev/null)
  [ -f "$WHL" ] || { failed "wheel $v: expected one new wheel, found: ${WHL:-none}"; continue; }
  (cd $SRC && $VENV/bin/python test_installed_wheel.py $W/test_$T --wheel $WHL -q --basetemp=$W/pt_$T > $W/test_$T.log 2>&1); rc=$?
  echo "test $v rc=$rc $(grep -E 'passed|failed' $W/test_$T.log | tail -1)"
  grep '^NOT RUN: ' $W/test_$T.log && NOTRUN=$((NOTRUN + 1))
  [ $rc = 0 ] && PASSED=$((PASSED + 1)) || failed "test $v"
done
ls $OUT
{ [ $FAILS = 0 ] && [ $PASSED != 0 ]; } || { echo "RESULT: FAIL ($FAILS failures, $PASSED versions passed)"; exit 1; }
[ $NOTRUN = 0 ] && echo "RESULT: PASS ($PASSED versions)" || echo "RESULT: PASS ($PASSED versions; tests NOT RUN in $NOTRUN of them, see the NOT RUN lines)"
