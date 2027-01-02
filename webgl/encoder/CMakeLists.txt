cmake_minimum_required(VERSION 3.20)
project(basisu_encoder_js)

# The encoder always includes Zstd (encoder/basisu_enc.h: #error if BASISD_SUPPORT_KTX2_ZSTD is 0): it has no Zstd option.
# Only the transcoder can be built without Zstd (webgl/transcoder: -DKTX2_ZSTANDARD=OFF).
option(BASISU_XUASTC_PACK_ARITHMETIC "Support XUASTC arithmetic and hybrid mip packing and unpacking" ON)
option(BASISU_XUASTC_PACK_NONE "Support uncompressed XUASTC mip packing and unpacking" OFF)
option(BASISU_SUPPORT_XUASTC_LDR_LRDO "Enable the XUASTC LDR lossy RDO supercompressor (the XUASTC RDO level)" TRUE)
# The JS wrappers don't load .WEBP, so the Wuffs WEBP/VP8 modules (~80 KB) are left out by default.
option(BASISU_SUPPORT_WEBP "Compile the encoder library's .WEBP loading (Wuffs WEBP/VP8 modules)" FALSE)
option(BASISU_DEFAULT_USE_FAST_METRICS "Default to fast SIMD/scalar LDR PSNR and PSNR-HVS/HVS-M metrics (ON=fast, OFF=original oracle)" ON)

# Build JavaScript glue that never calls eval() or new Function(), so the module
# loads under a Content-Security-Policy without 'unsafe-eval' (OFF by default).
option(NO_DYNAMIC_EXECUTION "Disallow eval()/new Function() in the JS glue" FALSE)

# With NO_DYNAMIC_EXECUTION, generate the embind call wrappers at build time (fast)
# instead of using the slower generic wrappers. No effect unless NO_DYNAMIC_EXECUTION is ON.
# Default OFF here (public's default is ON): EMBIND_AOT runs the module's startup code at link
# time in Emscripten's binding generator, where basis_wrappers.cpp's startup check of the JS
# intrinsics (g_js_intrinsics_init -> js_basisu_capture_intrinsics()) throws "Emval is not
# defined", so the link fails. NO_DYNAMIC_EXECUTION without EMBIND_AOT works (generic wrappers,
# slower per JS->WASM call).
option(EMBIND_AOT "Generate embind wrappers at build time" FALSE)

# Image input (JS: ImageFile). BASISU_IMAGE_INPUT (ON): the image API; OFF compiles it out (ImageFile is then a stub:
# transcoderSupportsImageInput() returns false) and disables Wuffs automatically (LIBJPEG must also be OFF).
# File decoders:
# BASISU_IMAGE_DECODER_WUFFS (ON by default when BASISU_IMAGE_INPUT is ON): JPEG, PNG, WebP, QOI, TGA, BMP and GIF via Wuffs (already linked into the encoder). WebP input also needs BASISU_SUPPORT_WEBP=ON.
# BASISU_IMAGE_DECODER_LIBJPEG (OFF by default): JPEG via libjpeg-turbo, fetched with git and compiled into every module (not in this repo; see webgl/README.md).
# BASISU_HDR_IMAGE_INPUT (ON): the HDR image API (JS: HDRImage; raw float/half pixels), independent of the options above. OFF: HDRImage is a stub
# (transcoderSupportsHDRImageInput() returns false).
include(CMakeDependentOption)
option(BASISU_HDR_IMAGE_INPUT "HDR image API (HDRImage; raw float/half input)" TRUE)
option(BASISU_IMAGE_INPUT "Image API (ImageFile; raw RGBA input needs no decoder)" TRUE)
cmake_dependent_option(BASISU_IMAGE_DECODER_WUFFS "JPEG/PNG/WebP/QOI/TGA/BMP/GIF image input via Wuffs" TRUE "BASISU_IMAGE_INPUT" FALSE)
option(BASISU_IMAGE_DECODER_LIBJPEG "JPEG image input via libjpeg-turbo (fetched with git, built statically)" FALSE)
# JPEG XL: no option here yet. When it's wanted, add BASISU_IMAGE_DECODER_LIBJXL as in webgl/transcoder/CMakeLists.txt (the same helper builds
# libjxl per module variant: basisu_libjxl_<module>).

# The threaded targets' -s ENVIRONMENT list. Default web,worker (browsers); web,worker,node also lets them run under node (e.g. for tests).
set(BASISU_THREADS_ENVIRONMENT "web,worker" CACHE STRING "-s ENVIRONMENT for the threaded encoder targets")

message("BASISU_SUPPORT_XUASTC_LDR_LRDO=${BASISU_SUPPORT_XUASTC_LDR_LRDO}")
message("BASISU_SUPPORT_WEBP=${BASISU_SUPPORT_WEBP}")
message("BASISU_DEFAULT_USE_FAST_METRICS=${BASISU_DEFAULT_USE_FAST_METRICS}")
message("NO_DYNAMIC_EXECUTION=${NO_DYNAMIC_EXECUTION}")
message("EMBIND_AOT=${EMBIND_AOT}")
message("BASISU_IMAGE_INPUT=${BASISU_IMAGE_INPUT}")
message("BASISU_HDR_IMAGE_INPUT=${BASISU_HDR_IMAGE_INPUT}")
message("BASISU_IMAGE_DECODER_WUFFS=${BASISU_IMAGE_DECODER_WUFFS}")
message("BASISU_IMAGE_DECODER_LIBJPEG=${BASISU_IMAGE_DECODER_LIBJPEG}")
message("BASISU_THREADS_ENVIRONMENT=${BASISU_THREADS_ENVIRONMENT}")

# Only for Emscripten builds.
if(EMSCRIPTEN)
  set(CMAKE_CXX_STANDARD 17)

  # ---------- Pick config once (single-config generators) ----------
  # Supports: Release (default), Debug, SAN
  if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Release")
  endif()
  string(TOUPPER "${CMAKE_BUILD_TYPE}" BUILD_MODE)

  # Per-config compile/link flags
  set(CONFIG_CFLAGS "")
  set(CONFIG_DEFS  "")
  set(CONFIG_LINK  "")

  if(BUILD_MODE STREQUAL "RELEASE")
    set(CONFIG_CFLAGS "-O3")
    set(CONFIG_DEFS   "NDEBUG")
    set(CONFIG_LINK   "-O3 -s ASSERTIONS=0")
  elseif(BUILD_MODE STREQUAL "DEBUG")
    set(CONFIG_CFLAGS -g -O0)
    set(CONFIG_DEFS   DEBUG _DEBUG)
    set(CONFIG_LINK   "-g -s ASSERTIONS=2")
  elseif(BUILD_MODE STREQUAL "SAN")
    set(CONFIG_CFLAGS -g -O1 -fsanitize=undefined -fsanitize=float-divide-by-zero -fsanitize=local-bounds -fno-sanitize-recover=all -fsanitize=address)
    set(CONFIG_DEFS   DEBUG _DEBUG)
    set(CONFIG_LINK   "-g -s ASSERTIONS=2 -fsanitize=undefined -fsanitize=float-divide-by-zero -fsanitize=local-bounds -fno-sanitize-recover=all -fsanitize=address")
  else()
    message(WARNING "Unknown CMAKE_BUILD_TYPE='${CMAKE_BUILD_TYPE}', defaulting to Release-like flags.")
    set(CONFIG_CFLAGS "-O3")
    set(CONFIG_DEFS   "NDEBUG")
    set(CONFIG_LINK   "-O3 -s ASSERTIONS=0")
  endif()

  # ---------- Sources (shared) ----------
  set(SRC_LIST
    ../transcoder/basis_wrappers.cpp
    ../../transcoder/basisu_transcoder.cpp
    ../../encoder/basisu_backend.cpp
    ../../encoder/basisu_basis_file.cpp
    ../../encoder/basisu_comp.cpp
    ../../encoder/basisu_enc.cpp
    ../../encoder/basisu_etc.cpp
    ../../encoder/basisu_frontend.cpp
    ../../encoder/basisu_gpu_texture.cpp
    ../../encoder/basisu_pvrtc1_4.cpp
    ../../encoder/basisu_resampler.cpp
    ../../encoder/basisu_resampler_fast.cpp
    ../../encoder/basisu_resample_filters.cpp
    ../../encoder/basisu_ssim.cpp
    ../../encoder/basisu_uastc_enc.cpp
    ../../encoder/basisu_bc7e_scalar.cpp
    ../../encoder/basisu_bc7e_scalar_avx2.cpp
    ../../encoder/basisu_tex_pack.cpp
    ../../encoder/basisu_tex_pack_containers.cpp
    ../../encoder/basisu_bc7enc.cpp
    ../../encoder/basisu_kernels_sse.cpp
    ../../encoder/basisu_opencl.cpp
    ../../3rdparty/wuffs/basisu_wuffs.cpp
    ../../encoder/3rdparty/android_astc_decomp.cpp
    ../../encoder/basisu_uastc_hdr_4x4_enc.cpp
    ../../encoder/basisu_astc_hdr_6x6_enc.cpp
    ../../encoder/basisu_astc_hdr_common.cpp
    ../../encoder/basisu_astc_ldr_common.cpp
    ../../encoder/basisu_astc_ldr_encode.cpp
    ../../encoder/basisu_astc_ldr_full_encode.cpp
	../../encoder/basisu_astc_ldr_fencode.cpp
    ../../encoder/basisu_astc_ldr_gencode.cpp
    ../../encoder/basisu_astc_ldr_gencode_cpuid.cpp
    ../../encoder/basisu_astc_ldr_gencode_sse41_emu.cpp
    ../../encoder/basisu_astc_ldr_gencode_avx2.cpp
    ../../encoder/basisu_metrics_fast.cpp
    ../../encoder/basisu_metrics_fast_avx2.cpp
    ../../encoder/basisu_tinyexr.cpp
	../../encoder/basisu_xbc7_encode.cpp
  )

  # Isolate basisu_astc_ldr_gencode_sse41_emu.cpp from CMake unity builds so its scoped _mm_* macro bridge never collides with <smmintrin.h>.
  set_source_files_properties(../../encoder/basisu_astc_ldr_gencode_sse41_emu.cpp PROPERTIES SKIP_UNITY_BUILD_INCLUSION TRUE)
  
  list(APPEND SRC_LIST ../../zstd/zstd.c)
  set(ZSTD_DEFINITION BASISD_SUPPORT_KTX2_ZSTD=1)

  if(BASISU_SUPPORT_XUASTC_LDR_LRDO)
    set(LRDO_DEFINITION BASISU_SUPPORT_XUASTC_LDR_LRDO=1)
  else()
    set(LRDO_DEFINITION BASISU_SUPPORT_XUASTC_LDR_LRDO=0)
  endif()

  if(BASISU_SUPPORT_WEBP)
    set(WEBP_DEFINITION BASISU_SUPPORT_WEBP=1)
  else()
    set(WEBP_DEFINITION BASISU_SUPPORT_WEBP=0)
  endif()

  if(BASISU_DEFAULT_USE_FAST_METRICS)
    set(FAST_METRICS_DEFINITION BASISU_DEFAULT_USE_FAST_METRICS=1)
  else()
    set(FAST_METRICS_DEFINITION BASISU_DEFAULT_USE_FAST_METRICS=0)
  endif()

  # Image input (Wuffs is ON by default; LIBJPEG is OFF by default).
  set(IMAGE_INPUT_DEFINITIONS "")
  if(NOT BASISU_IMAGE_INPUT)
    if(BASISU_IMAGE_DECODER_LIBJPEG)
      message(FATAL_ERROR "BASISU_IMAGE_DECODER_LIBJPEG needs BASISU_IMAGE_INPUT=ON")
    endif()
    list(APPEND IMAGE_INPUT_DEFINITIONS BASISD_SUPPORT_IMAGE_INPUT=0)
  endif()
  if(NOT BASISU_HDR_IMAGE_INPUT)
    list(APPEND IMAGE_INPUT_DEFINITIONS BASISD_SUPPORT_HDR_IMAGE_INPUT=0)
  endif()
  if(BASISU_IMAGE_DECODER_WUFFS)
    list(APPEND IMAGE_INPUT_DEFINITIONS BASISD_SUPPORT_IMAGE_DECODER_WUFFS=1)
  endif()
  if(BASISU_IMAGE_DECODER_LIBJPEG)
    # libjpeg-turbo is fetched (git, pinned release tag) and built statically once per module variant, with that variant's flags (see add_encoder()).
    include(../../cmake/basisu_image_decoders.cmake)
  endif()

  # Common preprocessor defines (same as your original)
  set(COMMON_DEFS
    BASISD_SUPPORT_UASTC=1
    BASISD_SUPPORT_BC7=1
    BASISD_SUPPORT_ATC=0
    BASISD_SUPPORT_ASTC_HIGHER_OPAQUE_QUALITY=0
    BASISD_SUPPORT_PVRTC2=0
    BASISD_SUPPORT_FXT1=0
    BASISD_SUPPORT_ETC2_EAC_RG11=1
    BASISU_SUPPORT_ENCODING=1
    BASISD_SUPPORT_XUASTC=1
    BASISD_SUPPORT_XUASTC_ARITH=$<BOOL:${BASISU_XUASTC_PACK_ARITHMETIC}>
    BASISD_SUPPORT_XUASTC_PACK_NONE=$<BOOL:${BASISU_XUASTC_PACK_NONE}>
    BASISU_SUPPORT_AVX2=0
    BASISU_SUPPORT_NEON=0
    BASISU_SUPPORT_FPNG=0
    ${ZSTD_DEFINITION}
    ${LRDO_DEFINITION}
    ${WEBP_DEFINITION}
    ${FAST_METRICS_DEFINITION}
  )

  # Base link flags 
  set(LINK_BASE "--bind -s ALLOW_MEMORY_GROWTH=1 -s INITIAL_MEMORY=134217728 -s STACK_SIZE=2097152 -s MODULARIZE=1 -s EXPORT_NAME=BASIS -s EXPORTED_RUNTIME_METHODS=['HEAP8']")
  # NO_DYNAMIC_EXECUTION/EMBIND_AOT go into LINK_BASE, so every encoder variant below gets them.
  if(NO_DYNAMIC_EXECUTION)
    set(LINK_BASE "${LINK_BASE} -s DYNAMIC_EXECUTION=0")
    if(EMBIND_AOT)
      set(LINK_BASE "${LINK_BASE} -s EMBIND_AOT=1")
    endif()
  endif()

  # Emscripten's pre-created pthread worker pool size (threaded builds). The same value is passed to basis_wrappers.cpp as BASISU_WASM_PTHREAD_POOL_SIZE:
  # the max # of extra worker threads initializeBasisMT()/setGlobalJobPoolThreads() accept (exported to JS as BASISU_WASM_PTHREAD_POOL_SIZE).
  set(WASM_PTHREAD_POOL_SIZE 32)
  # INCOMING_MODULE_JS_API: Emscripten's default list plus mainScriptUrlOrBlob, which newer Emscripten (6.0.x) no longer accepts by default.
  # ktx2_studio/encode-worker.js loads the threaded encoder via importScripts() and must pass mainScriptUrlOrBlob, otherwise the pthreads
  # are spawned from the worker's own script and the thread pool never starts (silent hang).
  set(LINK_THREADS "-pthread -s PTHREAD_POOL_SIZE=${WASM_PTHREAD_POOL_SIZE} -s ENVIRONMENT=${BASISU_THREADS_ENVIRONMENT} -s EXPORTED_RUNTIME_METHODS=['HEAP8','PThread'] -s INCOMING_MODULE_JS_API=['ENVIRONMENT','arguments','canvas','dynamicLibraries','elementPointerLock','instantiateWasm','locateFile','monitorRunDependencies','noExitRuntime','noInitialRun','onAbort','onExit','onRuntimeInitialized','postRun','preInit','preRun','print','printErr','setStatus','statusMessage','stderr','stdin','stdout','thisProgram','wasm','websocket','mainScriptUrlOrBlob']")
  # -pthread + ALLOW_MEMORY_GROWTH: emcc warns (-Wpthreads-mem-growth) that JS access to a growable shared heap can be slow. Intended: the threaded
  # builds need both, and the encoder's work runs in WASM, not JS. Its suggested -sGROWABLE_ARRAYBUFFERS needs newer browsers, so only silence it.
  set(LINK_THREADS "${LINK_THREADS} -Wno-pthreads-mem-growth")
  set(LINK_WASM64  "-m64 --profiling-funcs")

  # Helper to avoid repetition
  function(add_encoder target out_name use_threads use_wasm64 use_simd)
    add_executable(${target} ${SRC_LIST})
    set_target_properties(${target} PROPERTIES OUTPUT_NAME "${out_name}" SUFFIX ".js")
    target_include_directories(${target} PRIVATE ../../transcoder)

    # Compile defs and options
    target_compile_definitions(${target} PRIVATE ${COMMON_DEFS} ${CONFIG_DEFS})
    target_compile_options(${target} PRIVATE -fno-strict-aliasing -ffp-contract=off -fno-math-errno ${CONFIG_CFLAGS})

    if(IMAGE_INPUT_DEFINITIONS)
      target_compile_definitions(${target} PRIVATE ${IMAGE_INPUT_DEFINITIONS})
    endif()
    if(BASISU_IMAGE_DECODER_WUFFS)
      # basisu_image_transcoder.inl includes <basisu_wuffs_config.h> and <wuffs-v0.4.c>.
      target_include_directories(${target} PRIVATE ../../3rdparty/wuffs)
    endif()
    if(BASISU_IMAGE_DECODER_LIBJPEG)
      # The library is built with this module's ABI/threads/SIMD flags: a static WASM library can't be shared between them.
      set(_libflags "")
      if(${use_wasm64})
        list(APPEND _libflags -m64)
      endif()
      if(${use_threads})
        list(APPEND _libflags -pthread)
      endif()
      if(${use_simd})
        list(APPEND _libflags -msimd128)
      endif()
      basisu_add_image_decoder_libs(_${out_name} LIBJPEG FLAGS ${_libflags})
      target_compile_definitions(${target} PRIVATE BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG=1)
      target_link_libraries(${target} PRIVATE basisu_libjpeg_${out_name})
    endif()

    if(${use_threads})
      target_compile_options(${target} PRIVATE -pthread -matomics -mbulk-memory)
      target_compile_definitions(${target} PRIVATE WASM_THREADS_ENABLED=1 BASISU_WASM_PTHREAD_POOL_SIZE=${WASM_PTHREAD_POOL_SIZE})
    endif()
	
    if(${use_wasm64})
      target_compile_options(${target} PRIVATE -m64)
    endif()

    if(${use_simd})
      # WASM SIMD: Emscripten compiles the encoder's and transcoder's SSE 4.1 code paths (plus native <wasm_simd128.h> kernels) to WASM SIMD.
      target_compile_options(${target} PRIVATE -msimd128 -msse4.1)
      target_compile_definitions(${target} PRIVATE BASISU_SUPPORT_SSE=1 BASISD_SUPPORT_SSE=1)
    else()
      target_compile_definitions(${target} PRIVATE BASISU_SUPPORT_SSE=0 BASISD_SUPPORT_SSE=0 BASISD_SUPPORT_NEON=0)
    endif()

    # Link flags (no generator expressions)
    set(_lf "${LINK_BASE} ${CONFIG_LINK}")
	
    if(${use_threads})
      set(_lf "${_lf} ${LINK_THREADS}")
    endif()
	
    if(${use_wasm64})
      set(_lf "${_lf} ${LINK_WASM64} -s INITIAL_MEMORY=134217728 -s MAXIMUM_MEMORY=16106127360")
    endif()

    if(${use_simd})
      set(_lf "${_lf} -msimd128")
    endif()
	
    set_target_properties(${target} PROPERTIES LINK_FLAGS "${_lf}")
  endfunction()

  # The outputs (names of the original three unchanged).
  # The SIMD variants require WASM SIMD support in the browser/runtime, and are only built with threads.
  add_encoder(basis_encoder.js                      "basis_encoder"                     OFF OFF OFF) # wasm32
  add_encoder(basis_encoder_threads.js              "basis_encoder_threads"             ON  OFF OFF) # wasm32 + threads
  add_encoder(basis_encoder_threads_wasm64.js       "basis_encoder_threads_wasm64"      ON  ON  OFF) # wasm64 + threads
  add_encoder(basis_encoder_threads_simd.js         "basis_encoder_threads_simd"        ON  OFF ON ) # wasm32 + threads + SIMD
  add_encoder(basis_encoder_threads_wasm64_simd.js  "basis_encoder_threads_wasm64_simd" ON  ON  ON ) # wasm64 + threads + SIMD
endif()
