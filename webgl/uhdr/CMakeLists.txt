cmake_minimum_required(VERSION 3.20)

project(basisu_uhdr_js)

# basisu_uhdr: decodes Ultra HDR (gain map) JPEG files with libultrahdr, for the webgl/basisu_image page. A separate module: the transcoder and encoder
# modules contain none of this. wasm32, no threads. JS: BASISU_UHDR() -> a module with decodeUltraHDR(), see basisu_uhdr_shim.cpp and webgl/README.md.

# Use "cmake -DNO_DYNAMIC_EXECUTION=TRUE" to build JavaScript glue that never calls eval() or new Function() (as webgl/transcoder).
option(NO_DYNAMIC_EXECUTION "NO_DYNAMIC_EXECUTION" FALSE)

if(NOT EMSCRIPTEN)
  message(FATAL_ERROR "basisu_uhdr is a WebAssembly module: configure it with emcmake (see webgl/build.sh)")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE "Release")
endif()

# libultrahdr v2.0.2 (tag commit e5f5a022fe96fc4dc2ee35c19f733a50df807abe, released 2026-08-13; the latest stable release as of 2026-12-13).
# MIT or Apache-2.0; its bundled image_io is Apache-2.0. Never older than 1.5.0, which fixed out of bounds reads. It uses Emscripten's own libjpeg port
# (IJG libjpeg), which emcc downloads and builds on first use. Offline: run "embuilder build libjpeg" once while online, then pass
# -DFETCHCONTENT_SOURCE_DIR_LIBULTRAHDR=<checkout>.
# HEIF must stay OFF (libultrahdr's default is ON): it needs libheif, which is LGPL.
set(BUILD_SHARED_LIBS OFF)
set(UHDR_BUILD_DEPS OFF)
set(UHDR_BUILD_EXAMPLES OFF)
set(UHDR_ENABLE_HEIF OFF)
set(UHDR_ENABLE_GLES OFF)
set(UHDR_ENABLE_LOGS OFF)
include(FetchContent)
FetchContent_Declare(libultrahdr
  GIT_REPOSITORY https://github.com/google/libultrahdr.git
  GIT_TAG        v2.0.2
  GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(libultrahdr)

add_executable(basisu_uhdr.js basisu_uhdr_shim.cpp)
target_link_libraries(basisu_uhdr.js PRIVATE uhdr)

# No libheif (LGPL), whatever the CMake files of a later libultrahdr do.
get_target_property(_uhdr_libs uhdr LINK_LIBRARIES)
if(TARGET libheif OR _uhdr_libs MATCHES "heif")
  message(FATAL_ERROR "basisu_uhdr must be built without libheif: ${_uhdr_libs}")
endif()

target_compile_options(basisu_uhdr.js PRIVATE -O3 -fno-strict-aliasing)
target_link_options(basisu_uhdr.js PRIVATE --bind -O3
  "SHELL:-s ALLOW_MEMORY_GROWTH=1" "SHELL:-s MALLOC=emmalloc" "SHELL:-s MODULARIZE=1" "SHELL:-s EXPORT_NAME=BASISU_UHDR" "SHELL:-s FILESYSTEM=0")
if(NO_DYNAMIC_EXECUTION)
  target_link_options(basisu_uhdr.js PRIVATE "SHELL:-s DYNAMIC_EXECUTION=0")
endif()
set_target_properties(basisu_uhdr.js PROPERTIES OUTPUT_NAME "basisu_uhdr" SUFFIX ".js")
