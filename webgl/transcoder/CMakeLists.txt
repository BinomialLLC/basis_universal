cmake_minimum_required(VERSION 3.20)

project(basisu_transcoder_js)

# KTX2 support is always required (BASISD_SUPPORT_KTX2=1); -DKTX2=FALSE is no longer supported.
# Zstandard support remains optional via -DKTX2_ZSTANDARD=FALSE below.
option(KTX2 "KTX2" TRUE)

# If KTX2 is enabled, Zstandard is needed to support decompressing supercompressed UASTC files.
# If you know you'll never be transcoding KTX2 files using this feature you can set KTX2_ZSTANDARD to 0.
option(KTX2_ZSTANDARD "KTX2_ZSTANDARD" TRUE)
option(BASISD_SUPPORT_UASTC "Enable legacy UASTC LDR and HDR decoding" ON)
option(BASISU_XUASTC_PACK_ARITHMETIC "Support XUASTC arithmetic and hybrid mip packing and unpacking" ON)
option(BASISU_XUASTC_PACK_NONE "Support uncompressed XUASTC mip unpacking" OFF)

# Use "cmake -DNO_DYNAMIC_EXECUTION=TRUE" to build JavaScript glue that never calls eval() or new Function().
# This lets the module load under a Content-Security-Policy without 'unsafe-eval'.
option(NO_DYNAMIC_EXECUTION "NO_DYNAMIC_EXECUTION" FALSE)

# With NO_DYNAMIC_EXECUTION, generate the embind call wrappers at build time (fast) instead of
# using the slower generic wrappers. Only has an effect when NO_DYNAMIC_EXECUTION is TRUE.
# Default FALSE here (public's default is TRUE): EMBIND_AOT runs the module's startup code at link
# time in Emscripten's binding generator, where basis_wrappers.cpp's startup check of the JS
# intrinsics (g_js_intrinsics_init -> js_basisu_capture_intrinsics()) throws "Emval is not
# defined", so the link fails. NO_DYNAMIC_EXECUTION without EMBIND_AOT works (generic wrappers,
# slower per JS->WASM call; a texture needs only a few calls).
option(EMBIND_AOT "EMBIND_AOT" FALSE)

# Image input (JS: ImageFile). BASISU_IMAGE_INPUT (ON): the image API; OFF compiles it out (ImageFile is then a stub:
# transcoderSupportsImageInput() returns false) and disables Wuffs automatically (LIBJPEG/LIBJXL must also be OFF).
# File decoders:
# BASISU_IMAGE_DECODER_WUFFS (ON by default when BASISU_IMAGE_INPUT is ON): JPEG, PNG, WebP, QOI, TGA, BMP and GIF via Wuffs (3rdparty/wuffs). WebP follows BASISU_SUPPORT_WEBP (only used when this is ON).
# BASISU_IMAGE_DECODER_LIBJPEG (OFF by default): JPEG via libjpeg-turbo, fetched with git and compiled into every module (not in this repo; see webgl/README.md).
# BASISU_IMAGE_DECODER_LIBJXL (OFF by default): JPEG XL (LDR) via libjxl, fetched with git and compiled into every module (not in this repo; see webgl/README.md).
# BASISU_HDR_IMAGE_INPUT (ON): the HDR image API (JS: HDRImage; raw float/half pixels), independent of the options above. OFF: HDRImage is a stub
# (transcoderSupportsHDRImageInput() returns false).
include(CMakeDependentOption)
option(BASISU_HDR_IMAGE_INPUT "HDR image API (HDRImage; raw float/half input)" TRUE)
option(BASISU_IMAGE_INPUT "Image API (ImageFile; raw RGBA input needs no decoder)" TRUE)
cmake_dependent_option(BASISU_IMAGE_DECODER_WUFFS "JPEG/PNG/WebP/QOI/TGA/BMP/GIF image input via Wuffs" TRUE "BASISU_IMAGE_INPUT" FALSE)
option(BASISU_IMAGE_DECODER_LIBJPEG "JPEG image input via libjpeg-turbo (fetched with git, built statically)" FALSE)
option(BASISU_IMAGE_DECODER_LIBJXL "JPEG XL image input via libjxl (fetched with git, built statically)" FALSE)
cmake_dependent_option(BASISU_SUPPORT_WEBP "WebP image input (Wuffs WEBP/VP8 modules); only used with BASISU_IMAGE_DECODER_WUFFS" TRUE "BASISU_IMAGE_DECODER_WUFFS" FALSE)

# The threaded targets' -s ENVIRONMENT list. Default web,worker (browsers); web,worker,node also lets them run under node (e.g. for tests).
set(BASISU_THREADS_ENVIRONMENT "web,worker" CACHE STRING "-s ENVIRONMENT for the threaded transcoder targets")

message("KTX2=${KTX2}")
message("KTX2_ZSTANDARD=${KTX2_ZSTANDARD}")
message("NO_DYNAMIC_EXECUTION=${NO_DYNAMIC_EXECUTION}")
message("EMBIND_AOT=${EMBIND_AOT}")
message("BASISU_IMAGE_INPUT=${BASISU_IMAGE_INPUT}")
message("BASISU_HDR_IMAGE_INPUT=${BASISU_HDR_IMAGE_INPUT}")
message("BASISU_IMAGE_DECODER_WUFFS=${BASISU_IMAGE_DECODER_WUFFS}")
message("BASISU_SUPPORT_WEBP=${BASISU_SUPPORT_WEBP}")
message("BASISU_IMAGE_DECODER_LIBJPEG=${BASISU_IMAGE_DECODER_LIBJPEG}")
message("BASISU_IMAGE_DECODER_LIBJXL=${BASISU_IMAGE_DECODER_LIBJXL}")
message("BASISU_THREADS_ENVIRONMENT=${BASISU_THREADS_ENVIRONMENT}")

if (EMSCRIPTEN)
  set(CMAKE_CXX_STANDARD 17)

  # Release unless asked otherwise (as webgl/encoder). The modules' own -O3/NDEBUG below don't depend on it.
  if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE "Release")
  endif()

  set(SRC_LIST
  	../../transcoder/basisu_transcoder.cpp
	basis_wrappers.cpp
  )

  if (NOT KTX2)
	message(FATAL_ERROR "KTX2=FALSE is no longer supported (BASISD_SUPPORT_KTX2 must be 1)")
  endif()
  set(KTX2_DEFINITION BASISD_SUPPORT_KTX2=1)

  if (KTX2_ZSTANDARD)
 	set(SRC_LIST ${SRC_LIST}
		../../zstd/zstddeclib.c
	)
	set(ZSTD_DEFINITION BASISD_SUPPORT_KTX2_ZSTD=1)
  else()
  	set(ZSTD_DEFINITION BASISD_SUPPORT_KTX2_ZSTD=0)
  endif()

  # Image input (Wuffs is ON by default; LIBJPEG/LIBJXL are OFF by default).
  # Kept out of TRANSCODER_DEFINITIONS below on purpose (that list is compared with a native reference by the private test repo).
  set(IMAGE_INPUT_DEFINITIONS "")
  if (NOT BASISU_IMAGE_INPUT)
	if (BASISU_IMAGE_DECODER_LIBJPEG OR BASISU_IMAGE_DECODER_LIBJXL)
	  message(FATAL_ERROR "BASISU_IMAGE_DECODER_LIBJPEG/_LIBJXL need BASISU_IMAGE_INPUT=ON")
	endif()
	list(APPEND IMAGE_INPUT_DEFINITIONS BASISD_SUPPORT_IMAGE_INPUT=0)
  endif()
  if (NOT BASISU_HDR_IMAGE_INPUT)
	list(APPEND IMAGE_INPUT_DEFINITIONS BASISD_SUPPORT_HDR_IMAGE_INPUT=0)
  endif()
  if (BASISU_IMAGE_DECODER_WUFFS)
	set(SRC_LIST ${SRC_LIST}
		../../3rdparty/wuffs/basisu_wuffs.cpp
	)
	if (BASISU_SUPPORT_WEBP)
	  list(APPEND IMAGE_INPUT_DEFINITIONS BASISD_SUPPORT_IMAGE_DECODER_WUFFS=1 BASISU_SUPPORT_WEBP=1)
	else()
	  list(APPEND IMAGE_INPUT_DEFINITIONS BASISD_SUPPORT_IMAGE_DECODER_WUFFS=1 BASISU_SUPPORT_WEBP=0)
	endif()
  endif()
  if (BASISU_IMAGE_DECODER_LIBJPEG OR BASISU_IMAGE_DECODER_LIBJXL)
	# Fetched (git, pinned release tags) and built statically once per module variant, with that variant's flags (see add_transcoder()).
	include(../../cmake/basisu_image_decoders.cmake)
	set(IMAGE_DECODER_LIBS "")
	if (BASISU_IMAGE_DECODER_LIBJPEG)
	  list(APPEND IMAGE_DECODER_LIBS LIBJPEG)
	endif()
	if (BASISU_IMAGE_DECODER_LIBJXL)
	  list(APPEND IMAGE_DECODER_LIBS LIBJXL)
	endif()
  endif()

#  message("KTX2_DEFINITION=${KTX2_DEFINITION})
#  message("ZSTD_DEFINITION=${ZSTD_DEFINITION})

  set(TRANSCODER_DEFINITIONS NDEBUG
	BASISD_SUPPORT_UASTC_HDR=$<BOOL:${BASISD_SUPPORT_UASTC}>
	BASISD_SUPPORT_UASTC=$<BOOL:${BASISD_SUPPORT_UASTC}>
	BASISD_SUPPORT_BC7=1
	BASISD_SUPPORT_ATC=0
	BASISD_SUPPORT_ASTC_HIGHER_OPAQUE_QUALITY=0
	BASISD_SUPPORT_PVRTC2=0
	BASISD_SUPPORT_FXT1=0
	BASISD_SUPPORT_ETC2_EAC_RG11=1
	BASISU_SUPPORT_ENCODING=0
	BASISD_SUPPORT_XUASTC_ARITH=$<BOOL:${BASISU_XUASTC_PACK_ARITHMETIC}>
	$<$<BOOL:${BASISU_XUASTC_PACK_NONE}>:BASISD_SUPPORT_XUASTC_PACK_NONE=1>
	BASISD_ENABLE_DEBUG_FLAGS=1
	${KTX2_DEFINITION}
	${ZSTD_DEFINITION}
  )

  set(TRANSCODER_LINK_FLAGS "--bind -s ALLOW_MEMORY_GROWTH=1 -O3 -s MALLOC=emmalloc -s MODULARIZE=1 -s EXPORT_NAME=BASIS -s ASSERTIONS=0 -s EXPORTED_RUNTIME_METHODS=['HEAP8']")

  # INCOMING_MODULE_JS_API: Emscripten's default list plus wasmBinary, which Emscripten 6.0.2+ no longer accepts by default.
  # Loaders that hand the transcoder the .wasm bytes (gltf/basis_v3_ktx2_loader.js, three.js KTX2Loader) run it in a
  # blob: worker where the relative 'basis_transcoder.wasm' URL can't be fetched, so without this Module.wasmBinary is ignored and init aborts.
  # (Same reason as the explicit list in webgl/encoder/CMakeLists.txt.)
  set(TRANSCODER_LINK_FLAGS "${TRANSCODER_LINK_FLAGS} -s INCOMING_MODULE_JS_API=['ENVIRONMENT','arguments','canvas','dynamicLibraries','elementPointerLock','instantiateWasm','locateFile','monitorRunDependencies','noExitRuntime','noInitialRun','onAbort','onExit','onRuntimeInitialized','postRun','preInit','preRun','print','printErr','setStatus','statusMessage','stderr','stdin','stdout','thisProgram','wasm','websocket','wasmBinary']")

  # Applies to every target below (all six basis_transcoder*.js variants).
  if (NO_DYNAMIC_EXECUTION)
	set(TRANSCODER_LINK_FLAGS "${TRANSCODER_LINK_FLAGS} -s DYNAMIC_EXECUTION=0")
	if (EMBIND_AOT)
	  set(TRANSCODER_LINK_FLAGS "${TRANSCODER_LINK_FLAGS} -s EMBIND_AOT=1")
	endif()
  endif()

  # Emscripten's pre-created pthread worker pool size (threaded builds), as in webgl/encoder/CMakeLists.txt. The same value is passed to
  # basis_wrappers.cpp as BASISU_WASM_PTHREAD_POOL_SIZE: the max # of extra worker threads initializeBasisMT()/setGlobalJobPoolThreads() accept.
  set(WASM_PTHREAD_POOL_SIZE 16)
  # Threaded targets: INCOMING_MODULE_JS_API also gets mainScriptUrlOrBlob (as the threaded encoder: a page that loads the module from a worker
  # or a blob must pass it, or the pthreads are spawned from the wrong script). This later -s INCOMING_MODULE_JS_API replaces the one above.
  set(LINK_THREADS "-pthread -s PTHREAD_POOL_SIZE=${WASM_PTHREAD_POOL_SIZE} -s ENVIRONMENT=${BASISU_THREADS_ENVIRONMENT} -s EXPORTED_RUNTIME_METHODS=['HEAP8','PThread'] -s INCOMING_MODULE_JS_API=['ENVIRONMENT','arguments','canvas','dynamicLibraries','elementPointerLock','instantiateWasm','locateFile','monitorRunDependencies','noExitRuntime','noInitialRun','onAbort','onExit','onRuntimeInitialized','postRun','preInit','preRun','print','printErr','setStatus','statusMessage','stderr','stdin','stdout','thisProgram','wasm','websocket','wasmBinary','mainScriptUrlOrBlob']")
  # -pthread + ALLOW_MEMORY_GROWTH: emcc warns (-Wpthreads-mem-growth) that JS access to a growable shared heap can be slow. Intended (as the encoder).
  set(LINK_THREADS "${LINK_THREADS} -Wno-pthreads-mem-growth")
  set(LINK_WASM64 "-m64 --profiling-funcs -s INITIAL_MEMORY=134217728 -s MAXIMUM_MEMORY=16106127360")

  # One transcoder module. The plain and SIMD targets (no threads, wasm32) are exactly as before the threaded variants were added.
  function(add_transcoder target out_name use_threads use_wasm64 use_simd)
	add_executable(${target} ${SRC_LIST})

	if(${use_simd})
	  # WASM SIMD: Emscripten compiles the transcoder's optional SSE 4.1 code paths (plus native <wasm_simd128.h> kernels) to WASM SIMD. Requires WASM SIMD support in the browser/runtime.
	  target_compile_definitions(${target} PRIVATE ${TRANSCODER_DEFINITIONS} BASISD_SUPPORT_SSE=1)
	  target_compile_options(${target} PRIVATE -O3 -fno-strict-aliasing -msimd128 -msse4.1 -ffp-contract=off -fno-math-errno)
	else()
	  target_compile_definitions(${target} PRIVATE ${TRANSCODER_DEFINITIONS} BASISD_SUPPORT_SSE=0 BASISD_SUPPORT_NEON=0)
	  target_compile_options(${target} PRIVATE -O3 -fno-strict-aliasing -ffp-contract=off -fno-math-errno)
	endif()

	target_include_directories(${target} PRIVATE ../../transcoder)

	if(IMAGE_INPUT_DEFINITIONS)
	  target_compile_definitions(${target} PRIVATE ${IMAGE_INPUT_DEFINITIONS})
	endif()
	if(BASISU_IMAGE_DECODER_WUFFS)
	  # basisu_image_transcoder.inl includes <basisu_wuffs_config.h> and <wuffs-v0.4.c>.
	  target_include_directories(${target} PRIVATE ../../3rdparty/wuffs)
	endif()
	if(BASISU_IMAGE_DECODER_LIBJPEG OR BASISU_IMAGE_DECODER_LIBJXL)
	  # The libraries are built with this module's ABI/threads/SIMD flags: a static WASM library can't be shared between them.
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
	  basisu_add_image_decoder_libs(_${out_name} ${IMAGE_DECODER_LIBS} FLAGS ${_libflags})
	endif()
	if(BASISU_IMAGE_DECODER_LIBJPEG)
	  target_compile_definitions(${target} PRIVATE BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG=1)
	  target_link_libraries(${target} PRIVATE basisu_libjpeg_${out_name})
	endif()
	if(BASISU_IMAGE_DECODER_LIBJXL)
	  target_compile_definitions(${target} PRIVATE BASISD_SUPPORT_IMAGE_DECODER_LIBJXL=1)
	  target_link_libraries(${target} PRIVATE basisu_libjxl_${out_name})
	endif()

	set(_lf "${TRANSCODER_LINK_FLAGS}")

	if(${use_threads})
	  # The job pool (basisu::job_pool, transcoder/basisu_job_pool.h) is compiled into basis_wrappers.cpp in these builds.
	  target_compile_options(${target} PRIVATE -pthread -matomics -mbulk-memory)
	  target_compile_definitions(${target} PRIVATE WASM_THREADS_ENABLED=1 BASISU_WASM_PTHREAD_POOL_SIZE=${WASM_PTHREAD_POOL_SIZE})
	  set(_lf "${_lf} ${LINK_THREADS}")
	endif()

	if(${use_wasm64})
	  target_compile_options(${target} PRIVATE -m64)
	  set(_lf "${_lf} ${LINK_WASM64}")
	endif()

	if(${use_simd})
	  set(_lf "${_lf} -msimd128")
	endif()

	set_target_properties(${target} PROPERTIES
		OUTPUT_NAME "${out_name}"
		SUFFIX ".js"
		LINK_FLAGS "${_lf}")
  endfunction()

  # The same variants as webgl/encoder. The threaded ones need a cross-origin isolated page (COOP/COEP headers) for SharedArrayBuffer;
  # the SIMD ones need WASM SIMD; the wasm64 ones need WASM memory64.
  add_transcoder(basis_transcoder.js                      "basis_transcoder"                     OFF OFF OFF) # wasm32
  add_transcoder(basis_transcoder_simd.js                 "basis_transcoder_simd"                OFF OFF ON ) # wasm32 + SIMD
  add_transcoder(basis_transcoder_threads.js              "basis_transcoder_threads"             ON  OFF OFF) # wasm32 + threads
  add_transcoder(basis_transcoder_threads_simd.js         "basis_transcoder_threads_simd"        ON  OFF ON ) # wasm32 + threads + SIMD
  add_transcoder(basis_transcoder_threads_wasm64.js       "basis_transcoder_threads_wasm64"      ON  ON  OFF) # wasm64 + threads
  add_transcoder(basis_transcoder_threads_wasm64_simd.js  "basis_transcoder_threads_wasm64_simd" ON  ON  ON ) # wasm64 + threads + SIMD
endif()
