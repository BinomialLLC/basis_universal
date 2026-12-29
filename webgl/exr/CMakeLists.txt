cmake_minimum_required(VERSION 3.20)

project(basisu_exr_js)

# basisu_exr: decodes .exr files with tinyexr, for the webgl/basisu_image page (which loads it on the first .exr). A separate module, so the transcoder
# modules hold no file decoder for it. wasm32, no threads. JS: BASISU_EXR() -> a module with decodeEXR(), see basisu_exr_shim.cpp and webgl/README.md.

# Use "cmake -DNO_DYNAMIC_EXECUTION=TRUE" to build JavaScript glue that never calls eval() or new Function() (as webgl/transcoder).
option(NO_DYNAMIC_EXECUTION "NO_DYNAMIC_EXECUTION" FALSE)

if(NOT EMSCRIPTEN)
  message(FATAL_ERROR "basisu_exr is a WebAssembly module: configure it with emcmake (see webgl/build.sh)")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE "Release")
endif()

# The whole module. tinyexr is the only file taken from encoder/: no encoder library code belongs here (checked below).
add_executable(basisu_exr.js
  ../../encoder/basisu_tinyexr.cpp
  basisu_exr_miniz.cpp
  basisu_exr_shim.cpp
)

get_target_property(_exr_sources basisu_exr.js SOURCES)
foreach(_src IN LISTS _exr_sources)
  get_filename_component(_path "${_src}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
  if(_path MATCHES "/encoder/" AND NOT _path MATCHES "/encoder/basisu_tinyexr\\.cpp$")
    message(FATAL_ERROR "basisu_exr must not contain encoder library code: ${_src}")
  endif()
endforeach()

target_compile_options(basisu_exr.js PRIVATE -O3 -fno-strict-aliasing)
target_link_options(basisu_exr.js PRIVATE --bind -O3
  "SHELL:-s ALLOW_MEMORY_GROWTH=1" "SHELL:-s MALLOC=emmalloc" "SHELL:-s MODULARIZE=1" "SHELL:-s EXPORT_NAME=BASISU_EXR" "SHELL:-s FILESYSTEM=0")
if(NO_DYNAMIC_EXECUTION)
  target_link_options(basisu_exr.js PRIVATE "SHELL:-s DYNAMIC_EXECUTION=0")
endif()
set_target_properties(basisu_exr.js PROPERTIES OUTPUT_NAME "basisu_exr" SUFFIX ".js")
