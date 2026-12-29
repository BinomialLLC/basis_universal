#!/usr/bin/env bash
#
# Automated Node.js functional + bit-exact parity tests for the Emscripten WebGL WASM modules.
#
# Tests:
#   - In-tree ST builds (webgl/transcoder/build/basis_transcoder{,_simd}.js,
#     webgl/encoder/build/basis_encoder.js, webgl/exr/build/basisu_exr.js) directly in Node.js.
#   - By default (unless --st-only), also builds the 8 multithreaded / WASM64 modules
#     (transcoder + encoder x threads/threads_simd/threads_wasm64/threads_wasm64_simd)
#     into a temporary directory with -DBASISU_THREADS_ENVIRONMENT=web,worker,node
#     so shipping in-tree webgl/*/build/ artifacts remain browser-only (web,worker),
#     and runs full 12-module encode + transcode + SHA-256 parity tests under Node.js.
#
# Usage:
#   ./test_node.sh                  # full 12-module suite (ST in-tree + temp MT/WASM64 builds)
#   ./test_node.sh --st-only        # fast (~5s) test of the 4 in-tree ST modules only (no emcmake)
#   ./test_node.sh -j 8             # limit parallel make jobs for temp MT builds
#   ./test_node.sh --threads 4      # worker thread count for MT modules (1..32, default: 4; transcoder clamps to 16, encoder to 32)
#   ./test_node.sh --keep-tmp       # keep temporary MT build directory for inspection
#   ./test_node.sh -D...            # forward extra CMake -D flags to temp MT builds
#
# Runnable from any directory on Linux, WSL 2, and macOS (including bash 3.2).
#
set -euo pipefail

WEBGL_DIR="$(CDPATH='' cd -- "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

if [ -t 1 ]; then B=$'\e[1m'; G=$'\e[32m'; R=$'\e[31m'; N=$'\e[0m'; else B=; G=; R=; N=; fi
info() { printf '%s==>%s %s\n' "$B$G" "$N" "$*"; }
die()  { printf '%serror:%s %s\n' "$B$R" "$N" "$*" >&2; exit 1; }

validate_pos_int() {
  case "$1" in
    ''|0*|*[!0-9]*) die "invalid positive integer: '$1'" ;;
  esac
}

validate_threads() {
  validate_pos_int "$1"
  if [ "$1" -lt 1 ] || [ "$1" -gt 32 ]; then
    die "invalid --threads value: '$1' (expected 1..32)"
  fi
}

ST_ONLY=0
KEEP_TMP=0
JOBS_OVERRIDE=""
MT_THREADS=4
CMAKE_ARGS=()

while [ "$#" -gt 0 ]; do
  a="$1"
  case "$a" in
    --st-only)   ST_ONLY=1 ;;
    --keep-tmp)  KEEP_TMP=1 ;;
    -j|--jobs)
      [ "$#" -ge 2 ] || die "$a requires a numeric argument"
      shift
      validate_pos_int "$1"
      JOBS_OVERRIDE="$1"
      ;;
    -j[0-9]*)
      val="${a#-j}"
      validate_pos_int "$val"
      JOBS_OVERRIDE="$val"
      ;;
    --jobs=*)
      val="${a#--jobs=}"
      validate_pos_int "$val"
      JOBS_OVERRIDE="$val"
      ;;
    --threads)
      [ "$#" -ge 2 ] || die "$a requires a numeric argument"
      shift
      validate_threads "$1"
      MT_THREADS="$1"
      ;;
    --threads=*)
      val="${a#--threads=}"
      validate_threads "$val"
      MT_THREADS="$val"
      ;;
    -D)
      [ "$#" -ge 2 ] || die "-D requires a VAR=VALUE argument"
      shift
      CMAKE_ARGS+=("-D$1")
      ;;
    -D*)
      CMAKE_ARGS+=("$a")
      ;;
    -h|--help)
      sed -n '3,23p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    *)
      die "unknown argument: '$a' (try --help)"
      ;;
  esac
  shift
done

TX_CMAKE_ARGS=()
ENC_CMAKE_ARGS=()
if [ "${#CMAKE_ARGS[@]}" -gt 0 ]; then
  for a in "${CMAKE_ARGS[@]}"; do
    case "$a" in
      -DKTX2_ZSTANDARD=*|-DKTX2_ZSTANDARD:*=*|-DBASISU_IMAGE_DECODER_WUFFS=*|-DBASISU_IMAGE_DECODER_WUFFS:*=*|-DBASISU_IMAGE_INPUT=*|-DBASISU_IMAGE_INPUT:*=*|-DBASISU_HDR_IMAGE_INPUT=*|-DBASISU_HDR_IMAGE_INPUT:*=*|-DKTX2=*|-DKTX2:*=*)
        val="${a#*=}"
        case "$val" in
          ""|0|[oO][fF][fF]|[fF][aA][lL][sS][eE]|[nN]|[nN][oO]|[iI][gG][nN][oO][rR][eE]|[nN][oO][tT][fF][oO][uU][nN][dD]|*-[nN][oO][tT][fF][oO][uU][nN][dD])
            die "test_node.sh requires default KTX2/Zstandard/Wuffs/ImageInput/HDRImageInput support (incompatible flag: $a)"
            ;;
        esac
        ;;
      -DBASISU_THREADS_ENVIRONMENT=*|-DBASISU_THREADS_ENVIRONMENT:*=*)
        continue
        ;;
    esac
    TX_CMAKE_ARGS+=("$a")
    case "$a" in
      -DBASISU_IMAGE_DECODER_LIBJXL=*|-DBASISU_IMAGE_DECODER_LIBJXL:*|-DFETCHCONTENT_SOURCE_DIR_LIBJXL=*|-DFETCHCONTENT_SOURCE_DIR_LIBJXL:*)
        ;;
      *)
        ENC_CMAKE_ARGS+=("$a")
        ;;
    esac
  done
fi

# Auto-source emsdk helper (idempotent; preserves strict mode).
EMSDK_SOURCED=0
source_emsdk_env() {
  [ "$EMSDK_SOURCED" -eq 0 ] || return 0
  local emsdk_env=""
  if [ -n "${EMSDK:-}" ] && [ -f "$EMSDK/emsdk_env.sh" ]; then
    emsdk_env="$EMSDK/emsdk_env.sh"
  elif [ -n "${HOME:-}" ] && [ -f "$HOME/emsdk/emsdk_env.sh" ]; then
    emsdk_env="$HOME/emsdk/emsdk_env.sh"
  fi
  if [ -n "$emsdk_env" ]; then
    EMSDK_SOURCED=1
    info "Sourcing $emsdk_env"
    set +euo pipefail
    # shellcheck disable=SC1090
    source "$emsdk_env" >/dev/null 2>&1 || true
    set -euo pipefail
  fi
}

is_exec_file() {
  [ -n "$1" ] && [ -f "$1" ] && [ -x "$1" ]
}

node_version() {
  local v="" cr=$'\r'
  v="$("$1" --version 2>/dev/null || true)"
  v="${v%"$cr"}"
  if [ -n "$v" ]; then
    printf '%s' "$v"
  else
    printf 'unknown'
  fi
}

# Full 12-module suite requires shared 64-bit WebAssembly.Memory (address: "i64", shared: true, BigInt counts).
probe_node_wasm64_shared() {
  "$1" -e '
    const memory = new WebAssembly.Memory({
      address: "i64", initial: 1n, maximum: 2n, shared: true
    });
    if (memory.buffer.byteLength !== 65536) process.exit(1);
  ' >/dev/null 2>&1
}

# Auto-source emsdk if node (when no valid EMSDK_NODE) or (when building MT) emcmake is not yet on PATH.
if ! command -v node >/dev/null 2>&1 && ! is_exec_file "${EMSDK_NODE:-}"; then
  source_emsdk_env
fi
if [ "$ST_ONLY" -eq 0 ] && ! command -v emcmake >/dev/null 2>&1; then
  source_emsdk_env
fi

# Resolve candidate Node runtimes: PATH node first, then EMSDK_NODE.
NODE_BIN=""
NODE_VER=""
if [ "$ST_ONLY" -eq 1 ]; then
  PATH_NODE="$(command -v node 2>/dev/null || true)"
  if is_exec_file "$PATH_NODE"; then
    NODE_BIN="$PATH_NODE"
  elif is_exec_file "${EMSDK_NODE:-}"; then
    NODE_BIN="$EMSDK_NODE"
  else
    source_emsdk_env
    PATH_NODE="$(command -v node 2>/dev/null || true)"
    if is_exec_file "$PATH_NODE"; then
      NODE_BIN="$PATH_NODE"
    elif is_exec_file "${EMSDK_NODE:-}"; then
      NODE_BIN="$EMSDK_NODE"
    fi
  fi
  [ -n "$NODE_BIN" ] || die "node not found. Install Node.js or activate emsdk."
  NODE_VER="$(node_version "$NODE_BIN")"
  info "Using Node.js: $NODE_BIN ($NODE_VER)"
else
  CHECKED_BINS=()
  REJECTED_NOTES=()
  try_node_candidate() {
    local cand="$1" existing="" cand_ver=""
    is_exec_file "$cand" || return 1
    if [ "${#CHECKED_BINS[@]}" -gt 0 ]; then
      for existing in "${CHECKED_BINS[@]}"; do
        if [ "$cand" = "$existing" ] || [ "$cand" -ef "$existing" ]; then
          return 1
        fi
      done
    fi
    CHECKED_BINS+=("$cand")
    cand_ver="$(node_version "$cand")"
    if probe_node_wasm64_shared "$cand"; then
      NODE_BIN="$cand"
      NODE_VER="$cand_ver"
      return 0
    fi
    REJECTED_NOTES+=("$cand ($cand_ver)")
    return 1
  }

  # 1. Try PATH node first (probed at most once).
  PATH_NODE="$(command -v node 2>/dev/null || true)"
  try_node_candidate "$PATH_NODE" || true

  # 2. If PATH node was absent or incompatible and EMSDK_NODE is unset, try sourcing emsdk_env.sh once.
  if [ -z "$NODE_BIN" ] && [ -z "${EMSDK_NODE:-}" ] && [ "$EMSDK_SOURCED" -eq 0 ]; then
    source_emsdk_env
    PATH_NODE_AFTER="$(command -v node 2>/dev/null || true)"
    try_node_candidate "$PATH_NODE_AFTER" || true
  fi

  # 3. Try EMSDK_NODE second (deduped against already-probed candidates).
  if [ -z "$NODE_BIN" ] && [ -n "${EMSDK_NODE:-}" ]; then
    try_node_candidate "$EMSDK_NODE" || true
  fi

  if [ -z "$NODE_BIN" ]; then
    tried="(none found on PATH or EMSDK_NODE)"
    if [ "${#REJECTED_NOTES[@]}" -gt 0 ]; then
      tried=""
      for note in "${REJECTED_NOTES[@]}"; do
        if [ -n "$tried" ]; then tried="$tried, "; fi
        tried="${tried}${note}"
      done
    fi
    die "no Node.js runtime supports shared WASM64 WebAssembly.Memory ({ address: \"i64\", shared: true }). Checked: $tried. Activate a compatible Emscripten SDK (source /path/to/emsdk/emsdk_env.sh), put a compatible Node.js first on PATH, or run './test_node.sh --st-only' for reduced 4-module ST coverage."
  fi

  if [ "${#REJECTED_NOTES[@]}" -gt 0 ]; then
    rejected_str=""
    for note in "${REJECTED_NOTES[@]}"; do
      if [ -n "$rejected_str" ]; then rejected_str="$rejected_str, "; fi
      rejected_str="${rejected_str}${note}"
    done
    if is_exec_file "${EMSDK_NODE:-}" && { [ "$NODE_BIN" = "$EMSDK_NODE" ] || [ "$NODE_BIN" -ef "$EMSDK_NODE" ]; }; then
      info "Node.js $rejected_str lacks shared WASM64 WebAssembly.Memory support; falling back to EMSDK_NODE."
    else
      info "Node.js $rejected_str lacks shared WASM64 WebAssembly.Memory support; falling back to $NODE_BIN."
    fi
  fi
  info "Using Node.js: $NODE_BIN ($NODE_VER)"
fi

# Verify required in-tree ST artifacts exist before doing anything else.
for f in \
  "$WEBGL_DIR/transcoder/build/basis_transcoder.js" \
  "$WEBGL_DIR/transcoder/build/basis_transcoder_simd.js" \
  "$WEBGL_DIR/encoder/build/basis_encoder.js" \
  "$WEBGL_DIR/exr/build/basisu_exr.js"; do
  [ -f "$f" ] || die "missing in-tree build artifact: $f (run ./build.sh first)"
done

# Validate in-tree CMakeCache.txt options when present so direct ./test_node.sh runs fail fast on lean cached builds.
check_cmake_cache_var() {
  local cache_file="$1" var_name="$2" build_hint="$3"
  [ -f "$cache_file" ] || return 0
  local line val="" found=0 matched_line=""
  while IFS= read -r line || [ -n "$line" ]; do
    line="${line%$'\r'}"
    case "$line" in
      "${var_name}="*|"${var_name}:"*=*)
        found=1
        matched_line="$line"
        val="${line#*=}"
        ;;
    esac
  done < "$cache_file"
  if [ "$found" -eq 1 ]; then
    case "$val" in
      ""|0|[oO][fF][fF]|[fF][aA][lL][sS][eE]|[nN]|[nN][oO]|[iI][gG][nN][oO][rR][eE]|[nN][oO][tT][fF][oO][uU][nN][dD]|*-[nN][oO][tT][fF][oO][uU][nN][dD])
        die "incompatible cached CMake option in $cache_file: $matched_line (rebuild with $build_hint)"
        ;;
    esac
  fi
}

REBUILD_HINT="./build.sh --test"
if [ "$ST_ONLY" -eq 1 ]; then
  REBUILD_HINT="./build.sh --test-st"
fi
for v in KTX2 KTX2_ZSTANDARD BASISU_IMAGE_INPUT BASISU_IMAGE_DECODER_WUFFS BASISU_SUPPORT_WEBP BASISU_HDR_IMAGE_INPUT; do
  check_cmake_cache_var "$WEBGL_DIR/transcoder/build/CMakeCache.txt" "$v" "$REBUILD_HINT"
done
for v in BASISU_IMAGE_INPUT BASISU_IMAGE_DECODER_WUFFS BASISU_HDR_IMAGE_INPUT; do
  check_cmake_cache_var "$WEBGL_DIR/encoder/build/CMakeCache.txt" "$v" "$REBUILD_HINT"
done

info "Running WebGL PVRTC1 UI regression tests..."
"$NODE_BIN" "$WEBGL_DIR/test_pvrtc_ui.mjs"

info "Running BasisV3ImageLoader & BasisV3KTX2Loader Node tests..."
"$NODE_BIN" "$WEBGL_DIR/test_image_loader_node.mjs"

if [ "$ST_ONLY" -eq 1 ]; then
  info "Running Node.js ST-only WebGL WASM tests (4 in-tree modules)..."
  exec "$NODE_BIN" "$WEBGL_DIR/test_node.mjs" --st-only
fi

command -v emcmake >/dev/null 2>&1 || die "emcmake not found (use --st-only to skip building Node-enabled MT modules)."
command -v cmake   >/dev/null 2>&1 || die "cmake not found."
command -v make    >/dev/null 2>&1 || die "make not found."

if [ -n "$JOBS_OVERRIDE" ]; then
  JOBS="$JOBS_OVERRIDE"
else
  JOBS="$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)"
fi

TMP_BASE="${TMPDIR:-/tmp}"
TMP_BASE="${TMP_BASE%/}"
TMP_ROOT="$(mktemp -d "${TMP_BASE:-/tmp}/basisu_webgl_node_test.XXXXXX")"
cleanup() {
  if [ "$KEEP_TMP" -eq 0 ] && [ -n "${TMP_ROOT:-}" ] && [ -d "$TMP_ROOT" ]; then
    rm -rf "$TMP_ROOT"
  fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

MT_TX_DIR="$TMP_ROOT/transcoder_build"
MT_ENC_DIR="$TMP_ROOT/encoder_build"
mkdir -p "$MT_TX_DIR" "$MT_ENC_DIR"

info "Building Node-enabled MT/WASM64 transcoder modules in $MT_TX_DIR (make -j$JOBS)..."
(
  cd "$MT_TX_DIR"
  emcmake cmake "$WEBGL_DIR/transcoder" -DCMAKE_BUILD_TYPE=Release ${TX_CMAKE_ARGS[@]+"${TX_CMAKE_ARGS[@]}"} -DBASISU_THREADS_ENVIRONMENT=web,worker,node
  make -j"$JOBS" \
    basis_transcoder_threads.js \
    basis_transcoder_threads_simd.js \
    basis_transcoder_threads_wasm64.js \
    basis_transcoder_threads_wasm64_simd.js
)

info "Building Node-enabled MT/WASM64 encoder modules in $MT_ENC_DIR (make -j$JOBS)..."
(
  cd "$MT_ENC_DIR"
  emcmake cmake "$WEBGL_DIR/encoder" -DCMAKE_BUILD_TYPE=Release ${ENC_CMAKE_ARGS[@]+"${ENC_CMAKE_ARGS[@]}"} -DBASISU_THREADS_ENVIRONMENT=web,worker,node
  make -j"$JOBS" \
    basis_encoder_threads.js \
    basis_encoder_threads_simd.js \
    basis_encoder_threads_wasm64.js \
    basis_encoder_threads_wasm64_simd.js
)

info "Running full 12-module Node.js WebGL WASM test suite (threads=$MT_THREADS)..."
"$NODE_BIN" "$WEBGL_DIR/test_node.mjs" \
  --mt-transcoder-dir "$MT_TX_DIR" \
  --mt-encoder-dir "$MT_ENC_DIR" \
  --threads "$MT_THREADS"
