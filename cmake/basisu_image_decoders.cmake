# Fetches and builds the optional third-party image decoders (BASISU_IMAGE_DECODER_LIBJPEG: libjpeg-turbo,
# BASISU_IMAGE_DECODER_LIBJXL: libjxl) with the standard FetchContent + ExternalProject modules. Included by the root,
# webgl/transcoder and webgl/encoder CMakeLists.txt only when one of those options is ON, so default builds don't change.
#
# The sources are fetched once per build directory with git, at the pinned release tags below (bump = edit the version line).
# Offline, or to reuse a checkout you already have, set CMake's standard FETCHCONTENT_SOURCE_DIR_LIBJPEG_TURBO /
# FETCHCONTENT_SOURCE_DIR_LIBJXL to it (libjxl's checkout needs the third_party/highway, brotli and skcms submodules).
#
# basisu_add_image_decoder_libs(<suffix> [LIBJPEG] [LIBJXL] [FLAGS <compile flags>...]) builds each named library once with the given
# extra C/C++ flags (e.g. -m64 -pthread -msimd128 for one WASM module variant) and the caller's compiler/toolchain, statically, and defines
# the INTERFACE targets basisu_libjpeg<suffix> and/or basisu_libjxl<suffix> (headers, libraries and the build dependency).
#
# The downloads are quiet by default (CMake's FETCHCONTENT_QUIET); configure with -DFETCHCONTENT_QUIET=OFF to watch their progress.
include_guard(GLOBAL)
include(FetchContent)
include(ExternalProject)

# libjpeg-turbo 3.2.1 (tag commit 7b4993786d856cbccabfc0ed2f923ba000e326cc, released 2026-10-27; the latest stable release as of 2026-12-12).
# SOURCE_SUBDIR names a directory that doesn't exist, so FetchContent_MakeAvailable() only downloads (libjpeg-turbo can't be
# add_subdirectory()'d; it's built below with ExternalProject).
set(BASISU_LIBJPEG_TURBO_VERSION 3.2.1)
FetchContent_Declare(libjpeg_turbo
    GIT_REPOSITORY https://github.com/libjpeg-turbo/libjpeg-turbo.git
    GIT_TAG        ${BASISU_LIBJPEG_TURBO_VERSION}
    GIT_SHALLOW    TRUE
    GIT_PROGRESS   TRUE
    SOURCE_SUBDIR  basisu-fetch-only)
# libjxl 0.13.0 (tag commit 5a7da83447212fe4900fc29ce97430b881caa67e, released 2026-11-11; the latest stable release as of 2026-12-12),
# with only the submodules this build needs. Not 0.11.x: 0.11.2 reads the uninitialized LowMemoryRenderPipeline::frame_origin_ (libjxl #4555,
# fixed in 0.12.0).
set(BASISU_LIBJXL_VERSION 0.13.0)
FetchContent_Declare(libjxl
    GIT_REPOSITORY https://github.com/libjxl/libjxl.git
    GIT_TAG        v${BASISU_LIBJXL_VERSION}
    GIT_SHALLOW    TRUE
    GIT_PROGRESS   TRUE
    GIT_SUBMODULES third_party/highway third_party/brotli third_party/skcms
    SOURCE_SUBDIR  basisu-fetch-only)

# FetchContent_MakeAvailable(), with a note first when it's about to download (a long first configure shouldn't look hung).
macro(basisu_fetch_image_decoder name label version upper)
    FetchContent_GetProperties(${name})
    if (NOT ${name}_POPULATED AND NOT FETCHCONTENT_SOURCE_DIR_${upper})
        message(STATUS "basisu: ${label} ${version} (downloaded on the first configure; can take a while)")
    endif()
    FetchContent_MakeAvailable(${name})
endmacro()

function(basisu_add_image_decoder_libs suffix)
    cmake_parse_arguments(PARSE_ARGV 1 arg "LIBJPEG;LIBJXL" "" "FLAGS")
    if (arg_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "basisu_add_image_decoder_libs: unexpected arguments: ${arg_UNPARSED_ARGUMENTS}")
    endif()
    string(JOIN " " flags ${arg_FLAGS})
    # The caller's generator (ExternalProject's default), compiler and toolchain, plus the given flags. Not the caller's own
    # CMAKE_C_FLAGS/CMAKE_CXX_FLAGS (basisu's warning/define flags, or a user's e.g. -stdlib=libc++). Single-config generators: the
    # caller's build type (Release if none); multi-config generators (Visual Studio, Ninja Multi-Config): ExternalProject builds the
    # configuration being built.
    set(args -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DCMAKE_INSTALL_LIBDIR=lib -DBUILD_SHARED_LIBS=OFF)
    foreach (var CMAKE_TOOLCHAIN_FILE CMAKE_C_COMPILER CMAKE_MAKE_PROGRAM CMAKE_OSX_DEPLOYMENT_TARGET CMAKE_OSX_SYSROOT)
        if (${var})
            list(APPEND args "-D${var}=${${var}}")
        endif()
    endforeach()
    set(cache_args "")
    if (CMAKE_OSX_ARCHITECTURES) # a list: CMAKE_CACHE_ARGS keeps its semicolons
        list(APPEND cache_args "-DCMAKE_OSX_ARCHITECTURES:STRING=${CMAKE_OSX_ARCHITECTURES}")
    endif()
    set(cxx_args -DCMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER})
    if (flags)
        list(APPEND args "-DCMAKE_C_FLAGS=${flags}")
        list(APPEND cxx_args "-DCMAKE_CXX_FLAGS=${flags}")
    endif()
    get_property(multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
    if (NOT multi_config)
        if (CMAKE_BUILD_TYPE)
            list(APPEND args -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE})
        else()
            list(APPEND args -DCMAKE_BUILD_TYPE=Release)
        endif()
    endif()
    if (DEFINED CMAKE_MSVC_RUNTIME_LIBRARY)
        list(APPEND args -DCMAKE_POLICY_DEFAULT_CMP0091=NEW "-DCMAKE_MSVC_RUNTIME_LIBRARY=${CMAKE_MSVC_RUNTIME_LIBRARY}")
    endif()
    # Installed per configuration, so Debug and Release builds in one build directory don't overwrite each other. The library files are
    # install-step outputs; they're listed as BUILD_BYPRODUCTS (for Ninja) on purpose, because INSTALL_BYPRODUCTS needs CMake 3.26.
    # CMAKE_INSTALL_PREFIX is set at configure time too: a project that installs to an absolute GNUInstallDirs path (libjxl 0.13's
    # bundled brotli puts its man pages in CMAKE_INSTALL_FULL_MANDIR) would otherwise write to the system default (/usr/local).
    list(APPEND args -DCMAKE_INSTALL_PREFIX=<INSTALL_DIR>)
    set(install_cmd ${CMAKE_COMMAND} --install <BINARY_DIR> --config $<CONFIG> --prefix <INSTALL_DIR>/$<CONFIG>)
    set(lib "${CMAKE_STATIC_LIBRARY_PREFIX}<name>${CMAKE_STATIC_LIBRARY_SUFFIX}")

    if (arg_LIBJPEG)
        basisu_fetch_image_decoder(libjpeg_turbo libjpeg-turbo ${BASISU_LIBJPEG_TURBO_VERSION} LIBJPEG_TURBO)
        # The version is part of the directory, so after a version bump the library is built from scratch. BINARY_DIR: short paths.
        set(prefix ${CMAKE_CURRENT_BINARY_DIR}/libjpeg_turbo-${BASISU_LIBJPEG_TURBO_VERSION}${suffix})
        set(jpeg_args -DENABLE_SHARED=OFF -DWITH_TURBOJPEG=OFF -DWITH_TOOLS=OFF -DWITH_TESTS=OFF)
        # MSVC (and clang-cl): libjpeg-turbo names its static library jpeg-static, and WITH_CRT_DLL makes it use the C runtime CMake picks
        # (as basisu does) instead of its default static one.
        if (MSVC)
            string(REPLACE <name> jpeg-static jpeg_lib "${lib}")
            list(APPEND jpeg_args -DWITH_CRT_DLL=ON)
        else()
            string(REPLACE <name> jpeg jpeg_lib "${lib}")
        endif()
        set(jpeg_lib ${prefix}/$<CONFIG>/lib/${jpeg_lib})
        # WASM: no SIMD (libjpeg-turbo has none for WASM).
        if (EMSCRIPTEN)
            list(APPEND jpeg_args -DWITH_SIMD=OFF)
        endif()
        ExternalProject_Add(libjpeg_turbo${suffix}
            SOURCE_DIR          ${libjpeg_turbo_SOURCE_DIR}
            PREFIX              ${prefix}
            BINARY_DIR          ${prefix}/b
            INSTALL_DIR         ${prefix}
            CMAKE_ARGS          ${args} ${jpeg_args}
            CMAKE_CACHE_ARGS    ${cache_args}
            INSTALL_COMMAND     ${install_cmd}
            BUILD_BYPRODUCTS    ${jpeg_lib}
            USES_TERMINAL_BUILD TRUE)
        add_library(basisu_libjpeg${suffix} INTERFACE)
        target_include_directories(basisu_libjpeg${suffix} INTERFACE ${prefix}/$<CONFIG>/include)
        target_link_libraries(basisu_libjpeg${suffix} INTERFACE ${jpeg_lib})
        add_dependencies(basisu_libjpeg${suffix} libjpeg_turbo${suffix})
    endif()

    if (arg_LIBJXL)
        basisu_fetch_image_decoder(libjxl libjxl ${BASISU_LIBJXL_VERSION} LIBJXL)
        set(prefix ${CMAKE_CURRENT_BINARY_DIR}/libjxl-${BASISU_LIBJXL_VERSION}${suffix})
        set(jxl_libs)
        foreach (name jxl jxl_cms hwy brotlienc brotlidec brotlicommon)
            string(REPLACE <name> ${name} l "${lib}")
            list(APPEND jxl_libs ${prefix}/$<CONFIG>/lib/${l})
        endforeach()
        # Only the library (with its bundled highway, brotli and skcms): no tools, tests, plugins, lcms2 or other extras (jpegli left libjxl in 0.12).
        # JPEGXL_ENABLE_WASM_THREADS OFF: libjxl doesn't add -pthread to every WASM build itself; the caller's flags say -pthread where needed.
        # JPEGXL_ENABLE_TRANSCODE_JPEG/BOXES OFF: basisu only decodes pixels (no JPEG reconstruction, no box events); about 290 KB smaller.
        # JPEGXL_ENABLE_FUZZERS OFF: libjxl turns its fuzzers on when -fsanitize=fuzzer-no-link compiles (any clang sanitizer build), and they
        # fail to link without a fuzzing engine (no libFuzzer main).
        set(jxl_args -DBUILD_TESTING=OFF -DJPEGXL_ENABLE_TOOLS=OFF -DJPEGXL_ENABLE_BENCHMARK=OFF -DJPEGXL_ENABLE_FUZZERS=OFF
            -DJPEGXL_ENABLE_EXAMPLES=OFF -DJPEGXL_ENABLE_DOXYGEN=OFF -DJPEGXL_ENABLE_MANPAGES=OFF -DJPEGXL_ENABLE_JNI=OFF
            -DJPEGXL_ENABLE_SJPEG=OFF -DJPEGXL_ENABLE_OPENEXR=OFF -DJPEGXL_ENABLE_PLUGINS=OFF -DJPEGXL_ENABLE_DEVTOOLS=OFF
            -DJPEGXL_ENABLE_SKCMS=ON -DJPEGXL_BUNDLE_LIBPNG=OFF -DJPEGXL_ENABLE_WASM_THREADS=OFF
            -DJPEGXL_ENABLE_TRANSCODE_JPEG=OFF -DJPEGXL_ENABLE_BOXES=OFF)
        ExternalProject_Add(libjxl${suffix}
            SOURCE_DIR          ${libjxl_SOURCE_DIR}
            PREFIX              ${prefix}
            BINARY_DIR          ${prefix}/b
            INSTALL_DIR         ${prefix}
            CMAKE_ARGS          ${args} ${cxx_args} ${jxl_args}
            CMAKE_CACHE_ARGS    ${cache_args}
            INSTALL_COMMAND     ${install_cmd}
            BUILD_BYPRODUCTS    ${jxl_libs}
            USES_TERMINAL_BUILD TRUE)
        add_library(basisu_libjxl${suffix} INTERFACE)
        target_include_directories(basisu_libjxl${suffix} INTERFACE ${prefix}/$<CONFIG>/include)
        # The static-library defines libjxl's own CMake package and .pc files give their users.
        target_compile_definitions(basisu_libjxl${suffix} INTERFACE JXL_STATIC_DEFINE JXL_CMS_STATIC_DEFINE)
        target_link_libraries(basisu_libjxl${suffix} INTERFACE ${jxl_libs})
        add_dependencies(basisu_libjxl${suffix} libjxl${suffix})
    endif()
endfunction()
