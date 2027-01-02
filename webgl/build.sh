#!/usr/bin/env bash
#
# Build the WebAssembly transcoder, encoder, basisu_image and basisu_exr modules (and, only when named, basisu_uhdr) with Emscripten.
# Runs `emcmake cmake` and `make` in each target's build/ dir.
# Stops on the first error.
#
# Targets:
#   transcoder    -> webgl/transcoder/build    (6 modules; Wuffs image decoders ON by default)
#   encoder       -> webgl/encoder/build       (5 modules; Wuffs image decoders ON by default)
#   basisu_image  -> webgl/basisu_image/build  (6 transcoder modules for webgl/basisu_image/; Wuffs ON by default)
#   basisu_exr    -> webgl/exr/build           (the .exr decoder module of webgl/basisu_image/; no transcoder or encoder code)
#   basisu_uhdr   -> webgl/uhdr/build          (OPTIONAL, never built by default: its Ultra HDR JPEG decoder; downloads libultrahdr and Emscripten's libjpeg port)
#
# Image decoders:
#   Wuffs (JPEG/PNG/WebP/QOI/TGA/BMP/GIF; vendored in repo) is ON by default for all targets
#   unless overridden (-DBASISU_IMAGE_DECODER_WUFFS=OFF). libjpeg-turbo and libjxl are OFF
#   by default unless explicitly enabled (-DBASISU_IMAGE_DECODER_LIBJPEG=ON / _LIBJXL=ON).
#   (Note: encoder defaults BASISU_SUPPORT_WEBP=OFF; pass -DBASISU_SUPPORT_WEBP=ON for WebP.)
#
# Usage:
#   ./build.sh                                      # build the default four (transcoder, encoder, basisu_image, basisu_exr)
#   ./build.sh transcoder                           # build only the transcoder
#   ./build.sh encoder                              # build only the encoder
#   ./build.sh basisu_image                         # build only webgl/basisu_image/build
#   ./build.sh basisu_exr                           # build only webgl/exr/build
#   ./build.sh basisu_uhdr                          # build only webgl/uhdr/build (optional: third-party download)
#   ./build.sh --clean                              # make clean + wipe CMake cache first (full rebuild)
#   ./build.sh --test                               # build, then run full 12-module Node.js tests (./test_node.sh)
#   ./build.sh --test-st                            # build, then run fast 4-module ST Node.js tests (./test_node.sh --st-only)
#   ./build.sh -j 8                                 # limit parallel make jobs
#   ./build.sh --slow                               # serial build (plain make, one file at a time)
#   ./build.sh transcoder -DKTX2_ZSTANDARD=OFF      # transcoder without Zstd (the encoder always has Zstd)
#   ./build.sh transcoder -DBASISU_IMAGE_DECODER_WUFFS=OFF   # lean transcoder without file decoders
#   ./build.sh encoder -DCMAKE_BUILD_TYPE=Debug
#   ./build.sh -DNO_DYNAMIC_EXECUTION=ON            # no eval/new Function (strict CSP)
#   ./build.sh basisu_image -DBASISU_IMAGE_DECODER_LIBJPEG=ON -DBASISU_IMAGE_DECODER_LIBJXL=ON
#
# Any -D... argument is forwarded to cmake.
# Runnable from any directory on Linux, WSL 2, and macOS (including bash 3.2).
#
set -euo pipefail

# Absolute path to this script's directory (webgl/), so CWD and CDPATH don't matter.
WEBGL_DIR="$(CDPATH='' cd -- "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# ---- pretty output (color only on a terminal) ----
if [ -t 1 ]; then B=$'\e[1m'; G=$'\e[32m'; R=$'\e[31m'; N=$'\e[0m'; else B=; G=; R=; N=; fi
info() { printf '%s==>%s %s\n' "$B$G" "$N" "$*"; }
die()  { printf '%serror:%s %s\n' "$B$R" "$N" "$*" >&2; exit 1; }

# ---- helpers ----
validate_jobs() {
  case "$1" in
    ''|*[!0-9]*) die "invalid job count: '$1'" ;;
    *[1-9]*)     ;;
    *)           die "invalid job count: '$1'" ;;
  esac
}

add_target() {
  local t="$1" existing
  if [ "${#TARGETS[@]}" -gt 0 ]; then
    for existing in "${TARGETS[@]}"; do
      [ "$existing" = "$t" ] && return 0
    done
  fi
  TARGETS+=("$t")
}

# ---- parse args ----
CLEAN=0
SLOW=0
RUN_TEST=""
JOBS_OVERRIDE=""
TARGETS=()
CMAKE_ARGS=()
while [ "$#" -gt 0 ]; do
  a="$1"
  case "$a" in
    -c|--clean)                CLEAN=1 ;;
    --test)                    RUN_TEST="full" ;;
    --test-st)                 RUN_TEST="st" ;;
    --slow)
      SLOW=1
      JOBS_OVERRIDE=""
      ;;
    -j|--jobs)
      [ "$#" -ge 2 ] || die "$a requires a numeric argument"
      shift
      validate_jobs "$1"
      JOBS_OVERRIDE="$1"
      SLOW=0
      ;;
    -j[0-9]*)
      val="${a#-j}"
      validate_jobs "$val"
      JOBS_OVERRIDE="$val"
      SLOW=0
      ;;
    --jobs=*)
      val="${a#--jobs=}"
      validate_jobs "$val"
      JOBS_OVERRIDE="$val"
      SLOW=0
      ;;
    transcoder|encoder|basisu_image|basisu_exr|basisu_uhdr) add_target "$a" ;;
    -D)
      [ "$#" -ge 2 ] || die "-D requires a VAR=VALUE argument"
      shift
      CMAKE_ARGS+=("-D$1")
      ;;
    -D*)                       CMAKE_ARGS+=("$a") ;;
    -h|--help)                 sed -n '3,39p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *)                         die "unknown argument: '$a' (try --help)" ;;
  esac
  shift
done

# Default: every target except basisu_uhdr, which downloads third-party code that isn't part of this repo. It's built only when named.
if [ "${#TARGETS[@]}" -eq 0 ]; then
  TARGETS=(transcoder encoder basisu_image basisu_exr)
fi

if [ -n "$RUN_TEST" ]; then
  for req in transcoder encoder basisu_exr; do
    req_found=0
    for t in "${TARGETS[@]}"; do
      if [ "$t" = "$req" ]; then
        req_found=1
        break
      fi
    done
    if [ "$req_found" -eq 0 ]; then
      die "--test/--test-st requires transcoder, encoder, and basisu_exr targets (omit individual target names or include all three)"
    fi
  done
  if [ "${#CMAKE_ARGS[@]}" -gt 0 ]; then
    for a in "${CMAKE_ARGS[@]}"; do
      case "$a" in
        -DKTX2_ZSTANDARD=*|-DKTX2_ZSTANDARD:*=*|-DBASISU_IMAGE_DECODER_WUFFS=*|-DBASISU_IMAGE_DECODER_WUFFS:*=*|-DBASISU_IMAGE_INPUT=*|-DBASISU_IMAGE_INPUT:*=*|-DBASISU_HDR_IMAGE_INPUT=*|-DBASISU_HDR_IMAGE_INPUT:*=*|-DKTX2=*|-DKTX2:*=*)
          val="${a#*=}"
          case "$val" in
            ""|0|[oO][fF][fF]|[fF][aA][lL][sS][eE]|[nN]|[nN][oO]|[iI][gG][nN][oO][rR][eE]|[nN][oO][tT][fF][oO][uU][nN][dD]|*-[nN][oO][tT][fF][oO][uU][nN][dD])
              die "--test/--test-st requires default KTX2/Zstandard/Wuffs/ImageInput/HDRImageInput support (incompatible flag: $a)"
              ;;
          esac
          ;;
      esac
    done
  fi
fi

# ---- toolchain check (auto-source emsdk if present but not on PATH) ----
if ! command -v emcmake >/dev/null 2>&1; then
  emsdk_env=""
  if [ -n "${EMSDK:-}" ] && [ -f "$EMSDK/emsdk_env.sh" ]; then
    info "emcmake not on PATH; sourcing \$EMSDK/emsdk_env.sh"
    emsdk_env="$EMSDK/emsdk_env.sh"
  elif [ -n "${HOME:-}" ] && [ -f "$HOME/emsdk/emsdk_env.sh" ]; then
    info "emcmake not on PATH; sourcing \$HOME/emsdk/emsdk_env.sh"
    emsdk_env="$HOME/emsdk/emsdk_env.sh"
  fi
  if [ -n "$emsdk_env" ]; then
    # emsdk_env.sh is not nounset/errexit-clean; relax strict mode while sourcing it.
    set +euo pipefail
    # shellcheck disable=SC1090
    source "$emsdk_env" >/dev/null 2>&1 || true
    set -euo pipefail
  fi
fi
command -v emcmake >/dev/null 2>&1 || die "emcmake not found. Activate emsdk first, e.g.: source /path/to/emsdk/emsdk_env.sh"
command -v cmake   >/dev/null 2>&1 || die "cmake not found."
command -v make    >/dev/null 2>&1 || die "make not found."

if [ -n "$JOBS_OVERRIDE" ]; then
  JOBS="$JOBS_OVERRIDE"
else
  JOBS="$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)"
fi

# --slow => serial (one file at a time, the classic `make`); otherwise parallel.
if [ "$SLOW" -eq 1 ]; then
  MAKEJ=(-j1)
  JOBDESC="serial (make -j1)"
else
  MAKEJ=(-j"$JOBS")
  JOBDESC="make -j$JOBS"
fi

# The build directory of a target.
build_dir() {
  case "$1" in
    basisu_exr)  printf '%s' "$WEBGL_DIR/exr/build" ;;
    basisu_uhdr) printf '%s' "$WEBGL_DIR/uhdr/build" ;;
    *)           printf '%s' "$WEBGL_DIR/$1/build" ;;
  esac
}

# ---- build one target ----
build_one() {
  local name="$1"
  local src_dir dir
  dir="$(build_dir "$name")"

  case "$name" in
    transcoder)
      src_dir="$WEBGL_DIR/transcoder"
      ;;
    encoder)
      src_dir="$WEBGL_DIR/encoder"
      ;;
    basisu_image)
      src_dir="$WEBGL_DIR/transcoder"
      ;;
    basisu_exr)
      src_dir="$WEBGL_DIR/exr"
      ;;
    basisu_uhdr)
      src_dir="$WEBGL_DIR/uhdr"
      ;;
    *)
      die "internal error: unknown target '$name'"
      ;;
  esac

  [ -f "$src_dir/CMakeLists.txt" ] || die "no CMakeLists.txt in $src_dir"
  info "Building $name -> ${dir#"$WEBGL_DIR"/}  ($JOBDESC)"
  mkdir -p "$dir"
  if [ "$CLEAN" -eq 1 ]; then
    # make clean first (removes build outputs + objects via the existing build system),
    # then wipe the CMake cache/state so the next configure starts fresh (and picks up any -D changes).
    if [ -f "$dir/Makefile" ]; then
      info "  make clean"
      ( cd "$dir" && make clean ) || info "  (make clean failed; wiping cache anyway)"
    fi
    info "  removing CMake cache + build state"
    rm -rf "$dir/CMakeCache.txt" "$dir/CMakeFiles"
  fi

  # Forward user -D args to cmake.
  # Skip libjxl-only flags on encoder (not supported there yet), and the decoder/KTX2 flags on basisu_exr and basisu_uhdr, to avoid CMake warnings.
  local effective_args=()
  if [ -n "$RUN_TEST" ]; then
    # Override any stale incompatible cached options in existing in-tree build directories.
    if [ "$name" = "transcoder" ]; then
      effective_args+=(-DKTX2=ON -DKTX2_ZSTANDARD=ON -DBASISU_IMAGE_INPUT=ON -DBASISU_IMAGE_DECODER_WUFFS=ON -DBASISU_HDR_IMAGE_INPUT=ON)
    elif [ "$name" = "encoder" ]; then
      effective_args+=(-DBASISU_IMAGE_INPUT=ON -DBASISU_IMAGE_DECODER_WUFFS=ON -DBASISU_HDR_IMAGE_INPUT=ON)
    fi
  fi
  local a
  if [ "${#CMAKE_ARGS[@]}" -gt 0 ]; then
    for a in "${CMAKE_ARGS[@]}"; do
      if [ "$name" = "encoder" ]; then
        case "$a" in
          -DBASISU_IMAGE_DECODER_LIBJXL=*|-DBASISU_IMAGE_DECODER_LIBJXL:*|-DFETCHCONTENT_SOURCE_DIR_LIBJXL=*|-DFETCHCONTENT_SOURCE_DIR_LIBJXL:*)
            info "  skipping $a for encoder (transcoder/basisu_image only)"
            continue
            ;;
        esac
      elif [ "$name" = "basisu_exr" ]; then
        case "$a" in
          -DBASISU_*|-DKTX2*|-DFETCHCONTENT_*|-DEMBIND_AOT*) continue ;;
        esac
      elif [ "$name" = "basisu_uhdr" ]; then
        case "$a" in
          -DFETCHCONTENT_SOURCE_DIR_LIBULTRAHDR*) ;;
          -DBASISU_*|-DKTX2*|-DFETCHCONTENT_SOURCE_DIR_*|-DEMBIND_AOT*) continue ;;
        esac
      fi
      effective_args+=("$a")
    done
  fi

  ( cd "$dir" && emcmake cmake "$src_dir" ${effective_args[@]+"${effective_args[@]}"} && make "${MAKEJ[@]}" )
}

# ---- go ----
for t in "${TARGETS[@]}"; do
  build_one "$t"
done

# ---- summary (portable across Linux/WSL and macOS BSD tools) ----
info "Success. Built artifacts:"
for t in "${TARGETS[@]}"; do
  dir="$(build_dir "$t")"
  for f in "$dir"/*.wasm; do
    [ -e "$f" ] || continue
    sz="$(wc -c < "$f" | tr -d '[:space:]')"
    printf '    %s (%s bytes)\n' "$f" "$sz"
  done
done

if [ -n "$RUN_TEST" ]; then
  [ -f "$WEBGL_DIR/test_node.sh" ] || die "missing $WEBGL_DIR/test_node.sh"
  if [ "$RUN_TEST" = "st" ]; then
    bash "$WEBGL_DIR/test_node.sh" --st-only
  elif [ "$SLOW" -eq 1 ]; then
    bash "$WEBGL_DIR/test_node.sh" -j 1 ${CMAKE_ARGS[@]+"${CMAKE_ARGS[@]}"}
  else
    bash "$WEBGL_DIR/test_node.sh" -j "$JOBS" ${CMAKE_ARGS[@]+"${CMAKE_ARGS[@]}"}
  fi
fi
