#!/bin/bash
# Builds, repairs (auditwheel) and tests the Linux wheels (x86_64 or aarch64: the container's architecture) for CPython 3.11-3.15,
# inside the manylinux_2_28 container. See WHEELS.md. /work must hold src/ (a source copy: git archive of a commit); the wheels go to
# /work/out, logs to /work. auditwheel repairs for the image's own policy (AUDITWHEEL_PLAT, e.g. manylinux_2_28_aarch64).
# x86_64, from Windows (Docker Desktop running), e.g.:
#   docker run --rm --cpus 4 -e BASISU_PY_JOBS=4 -v <work dir>/linux_<commit>:/work quay.io/pypa/manylinux_2_28_x86_64 bash /work/src/python/wheels_manylinux.sh
# (in Git Bash prefix MSYS_NO_PATHCONV=1; <work dir> with forward slashes, e.g. C:/...). Either architecture, rootless on a Linux
# box of that architecture (no Docker; e.g. an x86_64 Ubuntu box, or a Raspberry Pi 5 for aarch64):
#   python3 manylinux_rootless.py run <image dir> <work dir>
# pip downloads pybind11, setuptools, wheel, numpy, wasmtime, pytest and Pillow per Python.
# BASISU_PY_VERSIONS="311 312" limits the versions, BASISU_PY_JOBS sets the compile jobs (default 6).
# Every version must build, repair to exactly one wheel and pass its tests: the last line is RESULT: PASS or RESULT: FAIL (exit code 1).
set -u
cd /work/src/python
mkdir -p /work/out
export BASISU_PY_REQUIRE_BACKENDS=native,wasm
echo "$(uname -m), auditwheel policy ${AUDITWHEEL_PLAT:-?}"
FAILS=0; PASSED=0; NOTRUN=0
failed() { echo "FAILED: $*"; FAILS=$((FAILS + 1)); }
for T in ${BASISU_PY_VERSIONS:-311 312 313 314 315}; do
  PY=/opt/python/cp$T-cp$T/bin/python
  [ -x $PY ] || { failed "no cp$T in this image"; continue; }
  $PY -m pip install -q --root-user-action=ignore pybind11 setuptools wheel numpy wasmtime pytest Pillow > /work/pip_$T.log 2>&1; rc=$?; echo "pip $T rc=$rc"
  [ $rc = 0 ] || { failed "pip $T"; continue; }
  rm -rf /tmp/b_$T /tmp/raw_$T /tmp/fixed_$T /tmp/t_$T /tmp/pt_$T
  $PY build_wheel.py /tmp/b_$T /tmp/raw_$T --jobs ${BASISU_PY_JOBS:-6} > /work/build_$T.log 2>&1; rc=$?; echo "build $T rc=$rc"
  [ $rc = 0 ] || { failed "build $T"; continue; }
  # Repaired into a new directory, so an older wheel in /work/out is never the one tested.
  auditwheel repair -w /tmp/fixed_$T /tmp/raw_$T/*.whl > /work/repair_$T.log 2>&1; rc=$?; echo "repair $T rc=$rc $(tail -1 /work/repair_$T.log)"
  [ $rc = 0 ] || { failed "repair $T"; continue; }
  W=$(ls /tmp/fixed_$T/basisu-*-cp$T-cp$T-*manylinux*.whl 2>/dev/null)
  [ -f "$W" ] || { failed "wheel $T: expected one repaired wheel, found: ${W:-none}"; continue; }
  cp -f "$W" /work/out/ || { failed "copying wheel $T"; continue; }
  $PY test_installed_wheel.py /tmp/t_$T --wheel /work/out/$(basename "$W") -q --basetemp=/tmp/pt_$T > /work/test_$T.log 2>&1; rc=$?
  echo "test $T rc=$rc $(grep -E 'passed|failed' /work/test_$T.log | tail -1)"
  grep '^NOT RUN: ' /work/test_$T.log && NOTRUN=$((NOTRUN + 1))
  [ $rc = 0 ] && PASSED=$((PASSED + 1)) || failed "test $T"
done
ls -la /work/out
{ [ $FAILS = 0 ] && [ $PASSED != 0 ]; } || { echo "RESULT: FAIL ($FAILS failures, $PASSED versions passed)"; exit 1; }
[ $NOTRUN = 0 ] && echo "RESULT: PASS ($PASSED versions)" || echo "RESULT: PASS ($PASSED versions; tests NOT RUN in $NOTRUN of them, see the NOT RUN lines)"
