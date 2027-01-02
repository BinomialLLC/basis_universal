// basis_wrappers.cpp - Wrappers to the C++ compressor and transcoder for WebAssembly/WebGL use.
// Copyright (C) 2019-2026 Binomial LLC. All Rights Reserved.
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//    http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

// This file exposes wrappers for transcoding and encoding .basis and .KTX2 files.
//
// **Important**:
// Compile with -fno-strict-aliasing (same as the Linux kernel).
// This code HAS NOT been tested with strict aliasing enabled.
// The "initializeBasis()" (or "initializeBasisMT()") function MUST be called at least once before using either the compressor or transcoder.
//
// The main categories of wrappers in this module:
// 1. Transcoding, low-level .basis file information: See class basis_file. Only depends on transcoder/basisu_transcoder.cpp.
//    getFileDesc(), getImageDesc(), getImageLevelDesc(): These functions return low-level information about where compressed data is located for each image in a .basis file.
//    This is useful for when you want to extract the compressed data and embed it into your own file formats, for container independent transcoding.
//
// 2. Encoding (optional): See class basis_encoder. Encodes LDR .PNG or 32bpp images, or HDR half-float/float or .EXR/.HDR images to .basis/.ktx2 files in memory. 
//    Must compile with BASISU_SUPPORT_ENCODING=1.
//    Requires basisu_transcoder.cpp as well as all the .cpp files in the "encoder" directory. Results in a larger WebAssembly executable.
//
// 3. Low level transcoding/container independent transcoding: See class lowlevel_etc1s_image_transcoder or function transcodeUASTCImage(). 
//	  For transcoding raw compressed ETC1S/UASTC LDR/UASTC HDR texture data from non-.basis files (say from KTX2) to GPU texture data.
//
// 4. Helpers, transcoder texture format information: See functions getBytesPerBlockOrPixel(), formatHasAlpha(), etc.
//
// 5. Image input: See struct image_file (JS: ImageFile, ImageFile.fromRGBA32(), transcoderSupportsImageInput(), isImageInputSupported()). On by
//    default (raw RGBA always; JPEG/PNG/WebP/JPEG XL/QOI/TGA/BMP/GIF files need BASISU_IMAGE_DECODER_WUFFS (on by default), _LIBJPEG or _LIBJXL (off by default)); stubs
//    (everything false/0) with BASISU_IMAGE_INPUT=OFF.
//
// 6. HDR image input: See struct hdr_image_file (JS: HDRImage.fromFloat32(), HDRImage.fromHalf(), transcoderSupportsHDRImageInput()): your own linear
//    float or half-float pixels to HDR texture formats. On by default; stubs with BASISU_HDR_IMAGE_INPUT=OFF.
//
// Threading (threaded encoder and transcoder builds only): initializeBasis() creates no job pool, so everything is single threaded. initializeBasisMT(n) or
// setGlobalJobPoolThreads(n) creates ONE persistent global job pool with n EXTRA worker threads (0 = none), which is used by threaded encodes
// (basis_encoder controlThreading(true)) and by opt-in threaded .basis, KTX2, DDS and image transcodes (BasisFile/KTX2File/DDSFile/ImageFile/HDRImage.transcodeImageWithFlags() with
// cDecodeFlagsAllowJobPool).
// n is clamped to BASISU_WASM_PTHREAD_POOL_SIZE, which webgl/encoder/CMakeLists.txt and webgl/transcoder/CMakeLists.txt set from the same variable as
// Emscripten's -s PTHREAD_POOL_SIZE. The pool is basisu::job_pool (transcoder/basisu_job_pool.h): the encoder library's copy in encoder modules,
// compiled in this file in the threaded transcoder-only modules.
//
// **********************************************************************************************************************
// *** WARNING (users and AI agents): SHUT DOWN THE GLOBAL JOB POOL BEFORE THE PAGE EXITS, OR ITS THREADS CAN LEAK. ***
// The pool is persistent: NOTHING destroys it for you. Whoever created it (initializeBasisMT(n) or setGlobalJobPoolThreads(n), n > 0) must call
// setGlobalJobPoolThreads(0) before the page is closed, reloaded or navigated away from, and before terminate()'ing a Worker that loaded this module.
// E.g.: window.addEventListener("pagehide", () => Module.setGlobalJobPoolThreads(0));
// Why: idle pool threads sleep inside WebAssembly, and Safari doesn't stop a Worker that's running WebAssembly (https://bugs.webkit.org/show_bug.cgi?id=328618).
// Each reload left the pool's threads and their memory behind, using CPU until Safari was quit (seen 2026-12-13, Safari 27.2 on macOS 27.2.1).
// **********************************************************************************************************************

// If BASISU_SUPPORT_ENCODING is 1, wrappers for the compressor will be included. Otherwise, only the wrappers for the transcoder will be compiled in.
#ifndef BASISU_SUPPORT_ENCODING
#define BASISU_SUPPORT_ENCODING 0
#endif

// Enable debug printf()'s in this module.
#ifndef BASISU_DEBUG_PRINTF
// DO NOT CHECK IN
#define BASISU_DEBUG_PRINTF 0
#endif

// Source texel limits, to prevent OOM crashes during encoding (HDR in particular), checked by check_encoder_source_texels() before
// basis_compressor::init(), which deep-copies every source image (on wasm32 a huge source could run out of memory in that copy). Both
// count each source image's level 0 after any resampling and padding, with the compressor's own count (get_final_level0_source_texels_total()).
// wasm32: basis_compressor's 32-bit cap (BASISU_32BIT_MAX_SOURCE_TEXELS[_HIGHER_LIMIT] in basisu_comp.h: 4M, or 12M for
// ETC1S/UASTC LDR 4x4/UASTC HDR 4x4/XUBC7 and DDS export), via check_32bit_source_texel_cap(); the compressor checks it again.
// wasm64 (no compressor cap: 64-bit): this wrapper's limit. TODO: Even WASM64 in Chrome has limits which seem too low for us. For now, just
// impose this limit.
#ifdef __wasm64__
    #define BASISU_ENCODER_MAX_SOURCE_IMAGE_PIXELS (1024*1024*16)
#endif

#include "basisu_transcoder.h"
#include "../../encoder/basisu_debug_build.h" // basisu_print_debug_build_banner() (header-only, also used by transcoder-only builds)
#include <algorithm>
#include <cmath>
#include <mutex> // std::mutex (lines below); don't rely on the embind headers pulling it in
#include <stdio.h>
#include <stdarg.h>

#if BASISU_SUPPORT_ENCODING
#include "../../encoder/basisu_comp.h"
#include "../../encoder/basisu_astc_hdr_6x6_enc.h"
#include "../../encoder/basisu_resampler_filters.h"
#include "../../encoder/basisu_gpu_texture.h" // for basisu::transcode_ktx2_to_dds()
#include "../../encoder/basisu_tex_pack.h"  // direct source->DDS export (build_dds), distinct from the lossy KTX2->DDS path above
#include "../../encoder/basisu_metrics_fast.h"
#endif

// The global job pool (basisu::job_pool + transcoder_job_pool_adapter, transcoder/basisu_job_pool.h): in every encoder module (the encoder
// library compiles the implementation; basisu_enc.h includes the header), and in the threaded transcoder-only modules, which compile the
// implementation here (they don't link the encoder library). The plain/SIMD transcoder-only modules have no job pool.
#if BASISU_SUPPORT_ENCODING
#define BASISU_JS_JOB_POOL 1
#elif defined(WASM_THREADS_ENABLED) && WASM_THREADS_ENABLED
#define BASISU_JOB_POOL_IMPLEMENTATION
#include "../../transcoder/basisu_job_pool.h"
#define BASISU_JS_JOB_POOL 1
#else
#define BASISU_JS_JOB_POOL 0
#endif

#include <emscripten/bind.h>
#if BASISU_JS_JOB_POOL
#include <emscripten/threading.h>
#endif
#include <emscripten.h>

using namespace emscripten;
using namespace basist;
using namespace basisu;

static bool g_basis_initialized_flag;

#if BASISU_JS_JOB_POOL && !BASISU_SUPPORT_ENCODING
// basisu_job_pool.h's implementation prints errors with basisu::error_printf(), which the encoder library defines (basisu_enc.cpp). Threaded
// transcoder-only modules don't link the encoder library, so define it here: "ERROR: " + the message to stderr, as the encoder's does.
namespace basisu
{
    void error_printf(const char* pFmt, ...)
    {
        fflush(stdout);
        va_list args;
        va_start(args, pFmt);
        fputs("ERROR: ", stderr);
        vfprintf(stderr, pFmt, args);
        va_end(args);
        fflush(stderr);
    }
}
#endif

// ONE mutex for all the global configuration APIs: initializeBasis(), initializeBasisMT(), setGlobalJobPoolThreads(), getGlobalJobPoolThreads().
// Not supported: calling these from a Module print/printErr callback (printing can happen while a job pool is running or being resized).
// Each public entry point locks it exactly once at the top, and the *_locked() helpers assume it's held (it's non-recursive).
// Holding it across job pool creation/destruction is fine: the pool's worker threads never take it.
// Encoding/transcoding doesn't take it (JS calls into a module instance are synchronous); see g_global_job_pool_in_use.
static std::mutex g_basis_global_config_mutex;

// The max # of EXTRA worker threads the global job pool may use (exported to JS as the constant BASISU_WASM_PTHREAD_POOL_SIZE).
// Threaded builds get this from webgl/encoder/CMakeLists.txt or webgl/transcoder/CMakeLists.txt (the same value as Emscripten's -s PTHREAD_POOL_SIZE).
// All other builds use 0: no global job pool, always single threaded.
#ifndef BASISU_WASM_PTHREAD_POOL_SIZE
#define BASISU_WASM_PTHREAD_POOL_SIZE 0
#endif

#if BASISU_JS_JOB_POOL
// The global job pool, used by threaded encodes (basis_encoder::controlThreading(true)) and by opt-in threaded .basis, KTX2, DDS and image transcodes
// (BasisFile/KTX2File/DDSFile/ImageFile/HDRImage.transcodeImageWithFlags() with cDecodeFlagsAllowJobPool). Created/resized/deleted ONLY by the caller through
// initializeBasisMT() or setGlobalJobPoolThreads(); initializeBasis() creates none. Never destroyed at shutdown.
static job_pool* g_pGlobal_job_pool;                                    // nullptr = no pool
static transcoder_job_pool_adapter* g_pGlobal_job_pool_adapter;         // created/deleted with g_pGlobal_job_pool (deleted first)
static uint32_t g_global_job_pool_num_extra_threads;                    // 0 = no pool
static bool g_global_job_pool_in_use;                                   // true while an encode/transcode uses the pool (a defensive check: resizing is refused)

// RAII: marks the global job pool in use for its scope (if active). On exit (or release()) it waits for all of the pool's jobs (a backstop: no job
// may outlive the encode/transcode that queued it), and clears the in-use flag. Call release() before any call into JS that may throw: a JS
// exception unwinds the wasm frames WITHOUT running C++ destructors (these builds have no C++ exception support).
class global_job_pool_use_scope
{
    BASISU_NO_EQUALS_OR_COPY_CONSTRUCT(global_job_pool_use_scope);

public:
    explicit global_job_pool_use_scope(bool active) : m_active(active), m_prev_in_use(g_global_job_pool_in_use)
    {
        if (m_active)
            g_global_job_pool_in_use = true;
    }

    ~global_job_pool_use_scope()
    {
        release();
    }

    // Idempotent.
    void release()
    {
        if (m_active)
        {
            m_active = false;

            if (g_pGlobal_job_pool)
                g_pGlobal_job_pool->wait_for_all();

            g_global_job_pool_in_use = m_prev_in_use;
        }
    }

private:
    bool m_active;
    bool m_prev_in_use;
};
#endif

// Global one-time initialization. Assumes g_basis_global_config_mutex is held.
static void basis_init_locked()
{
#if BASISU_DEBUG_PRINTF
    printf("basis_init() " BASISD_VERSION_STRING " ");
#ifdef __wasm64__
    printf("WASM64 ");
#endif
#ifdef WASM_THREADS_ENABLED
    printf("PTHREADS ");
#endif
#if BASISD_TRANSCODER_SIMD
    printf("SIMD");
#endif
    printf("\n");
#endif

    if (g_basis_initialized_flag)
        return;

    // Debug builds (assertions enabled, NDEBUG undefined, e.g. the encoder's CMAKE_BUILD_TYPE=Debug or SAN) print the standard
    // debug build banner once, at the first initialization, so a Debug module is never mistaken for a Release one (it shows in
    // the browser's dev console, or under node). Release builds print nothing.
    basisu_print_debug_build_banner();

#if BASISU_SUPPORT_ENCODING
    basisu_encoder_init();
#else
    // Allow transcoder SIMD (WASM SIMD when compiled with -msimd128 -msse4.1; silently falls back to scalar otherwise).
    basisu_transcoder_init(true);
#endif

    g_basis_initialized_flag = true;
}

// JS: initializeBasis(). Global one-time initialization. MUST be called before using any other functionality. Creates no job pool (single threaded), see
// basis_init_mt().
// *** WARNING: if you create a job pool later with setGlobalJobPoolThreads(), you MUST shut it down before the page exits. See the top of this file. ***
void basis_init()
{
    std::lock_guard<std::mutex> lock(g_basis_global_config_mutex);

    basis_init_locked();
}

// Sets the global job pool to num_extra_threads EXTRA worker threads (job_pool(1 + num_extra_threads)), 0 = no pool. Assumes g_basis_global_config_mutex is held.
// Returns false if refused (not initialized, or the pool is in use).
static bool set_global_job_pool_threads_locked(uint32_t num_extra_threads)
{
#if BASISU_JS_JOB_POOL && WASM_THREADS_ENABLED
    if (!g_basis_initialized_flag)
    {
        printf("ERROR: setGlobalJobPoolThreads(): call initializeBasis() or initializeBasisMT() first\n");
        return false;
    }

    const uint32_t max_extra_threads = emscripten_has_threading_support() ? BASISU_WASM_PTHREAD_POOL_SIZE : 0;

    if (num_extra_threads > max_extra_threads)
    {
        printf("Global job pool: clamping the requested %u extra worker threads to %u (BASISU_WASM_PTHREAD_POOL_SIZE)\n", num_extra_threads, max_extra_threads);
        num_extra_threads = max_extra_threads;
    }

    if (num_extra_threads == g_global_job_pool_num_extra_threads)
        return true;

    if (g_global_job_pool_in_use)
    {
        printf("ERROR: setGlobalJobPoolThreads(): the global job pool is in use, can't change it now\n");
        return false;
    }

    // Delete the adapter before its pool.
    delete g_pGlobal_job_pool_adapter;
    g_pGlobal_job_pool_adapter = nullptr;

    delete g_pGlobal_job_pool;
    g_pGlobal_job_pool = nullptr;

    g_global_job_pool_num_extra_threads = 0;

    if (num_extra_threads)
    {
        g_pGlobal_job_pool = new job_pool(1 + num_extra_threads);
        g_pGlobal_job_pool_adapter = new transcoder_job_pool_adapter(*g_pGlobal_job_pool);
        g_global_job_pool_num_extra_threads = num_extra_threads;
    }
#else
    // Non-threaded builds have no global job pool: silently does nothing (always single threaded).
    BASISU_NOTE_UNUSED(num_extra_threads);
#endif

    return true;
}

// JS: initializeBasisMT(). Like basis_init(), but also sets the global job pool to num_extra_threads EXTRA worker threads (0 = no pool), see
// setGlobalJobPoolThreads().
// *** WARNING: if num_extra_threads > 0, you MUST call setGlobalJobPoolThreads(0) before the page exits, or the threads can leak. See the top of this file. ***
void basis_init_mt(uint32_t num_extra_threads)
{
    std::lock_guard<std::mutex> lock(g_basis_global_config_mutex);

    basis_init_locked();

    set_global_job_pool_threads_locked(num_extra_threads);
}

// JS: setGlobalJobPoolThreads(). Creates, resizes or deletes (0) the global job pool: num_extra_threads EXTRA worker threads (clamped to
// BASISU_WASM_PTHREAD_POOL_SIZE).
// *** WARNING: the pool is never destroyed for you. You MUST call setGlobalJobPoolThreads(0) before the page exits (pagehide), and before terminate()'ing a
// Worker that loaded this module, or the threads can leak. See the top of this file. ***
// No-op if unchanged. Returns false (and prints a message) if refused: not initialized yet, or the pool is currently in use.
// Non-threaded builds: silently does nothing (returns true).
bool set_global_job_pool_threads(uint32_t num_extra_threads)
{
    std::lock_guard<std::mutex> lock(g_basis_global_config_mutex);

    return set_global_job_pool_threads_locked(num_extra_threads);
}

// Returns the global job pool's # of EXTRA worker threads (0 = no pool).
uint32_t get_global_job_pool_threads()
{
    std::lock_guard<std::mutex> lock(g_basis_global_config_mutex);

#if BASISU_JS_JOB_POOL
    return g_global_job_pool_num_extra_threads;
#else
    return 0;
#endif
}

// Copying between WASM memory and caller-provided JS arrays.
// These builds have no C++ exception support. If a JS call made from C++ throws, the exception unwinds the WASM frames without running
// any C++ destructors, and the WASM shadow stack pointer is never restored. So every access to a caller-provided JS array goes through the
// EM_JS functions below. They catch all JS exceptions and return a failure code instead.
// They only use TypedArray built-ins captured once (at startup, or on first use on other threads), never the caller object's own
// properties or methods: Proxies and fake objects are rejected, an overridden set()/length is ignored, and arrays from other realms
// (iframes, vm contexts) are accepted. WASM memory is always accessed through the current wasmMemory.buffer. Pointer args are BigInts on
// WASM64, hence the Number() conversions. A caller's array that is a view onto the (non-shared) WASM heap is detached by WASM memory growth:
// copy_from_jsbuffer() handles that, but a destination array detached that way makes the copy fail (cleanly).
// Accepted arrays: Uint8Array, Uint8ClampedArray and Int8Array (e.g. Module.HEAP8 views), all copied byte for byte. Plain JS Arrays,
// ArrayBuffers, DataViews and wider TypedArrays are rejected.
// js_basisu_capture_intrinsics() also references Emval and wasmMemory: it runs uncaught at startup, so if a future Emscripten renames them
// the module fails loudly at load time, instead of every copy (whose exceptions are all caught) silently failing.

EM_JS(void, js_basisu_capture_intrinsics, (void), {
    if (js_basisu_capture_intrinsics.I)
        return;
    if ((typeof Emval.toValue !== "function") || !wasmMemory.buffer)
        throw new Error("basis_wrappers.cpp: Emval.toValue or wasmMemory.buffer is missing");
    var ok = Object.create(null);
    ok["Uint8Array"] = 1;
    ok["Uint8ClampedArray"] = 1;
    ok["Int8Array"] = 1;
    var TA = Object.getPrototypeOf(Uint8Array.prototype);
    // Uncurried (bound once here): calling them later never looks up Function.prototype.call or any other replaceable built-in.
    var unc = function(f) { return Function.prototype.call.bind(f); };
    js_basisu_capture_intrinsics.I = {
        ok: ok,
        tag: unc(Object.getOwnPropertyDescriptor(TA, Symbol.toStringTag).get),
        len: unc(Object.getOwnPropertyDescriptor(TA, "length").get),
        buf: unc(Object.getOwnPropertyDescriptor(TA, "buffer").get),
        ofs: unc(Object.getOwnPropertyDescriptor(TA, "byteOffset").get),
        set: unc(TA.set),
        U8: Uint8Array,
        I32: Int32Array,
        F64: Float64Array,
        U32: Uint32Array,
        Num: Number,
        keys: Object.keys,
        create: Object.create,
        isArray: Array.isArray,
        isInteger: Number.isInteger,
        hasOwn: unc(Object.prototype.hasOwnProperty)
    };
});

// Returns the length of JS value h if it's an accepted byte array (see above, from any realm), otherwise -1. A detached array has length 0.
EM_JS(double, js_basisu_u8_length, (EM_VAL h), {
    try {
        js_basisu_capture_intrinsics();
        var I = js_basisu_capture_intrinsics.I;
        var v = Emval.toValue(I.Num(h));
        if (!I.ok[I.tag(v)])
            return -1;
        return I.len(v);
    } catch (e) {
        return -1;
    }
});

// Copies n bytes from WASM memory at pSrc to the start of JS byte array h. Returns 1 on success, or 0 on failure
// (h isn't one, or it's too small or detached).
EM_JS(int, js_basisu_u8_copy_to, (EM_VAL h, const void* pSrc, double n), {
    try {
        js_basisu_capture_intrinsics();
        var I = js_basisu_capture_intrinsics.I;
        var v = Emval.toValue(I.Num(h));
        if (!I.ok[I.tag(v)])
            return 0;
        if (!(n > 0) || (I.len(v) < n))
            return 0;
        I.set(v, new I.U8(wasmMemory.buffer, I.Num(pSrc), n));
        return 1;
    } catch (e) {
        return 0;
    }
});

// If JS TypedArray h (any class) is a view onto the current WASM memory, returns its byte offset in WASM memory, otherwise -1.
EM_JS(double, js_basisu_heap_offset, (EM_VAL h), {
    try {
        js_basisu_capture_intrinsics();
        var I = js_basisu_capture_intrinsics.I;
        var v = Emval.toValue(I.Num(h));
        if (I.buf(v) !== wasmMemory.buffer)
            return -1;
        return I.ofs(v);
    } catch (e) {
        return -1;
    }
});

// Copies all n bytes of JS byte array h to WASM memory at pDst. Returns 1 on success, or 0 on failure
// (h isn't one, or its length isn't n, e.g. it was detached). If heap_ofs >= 0, h was a view onto WASM memory at that offset
// (see js_basisu_heap_offset()), which is read directly instead: WASM memory growth since then may have detached h.
EM_JS(int, js_basisu_u8_copy_from, (EM_VAL h, double heap_ofs, void* pDst, double n), {
    try {
        js_basisu_capture_intrinsics();
        var I = js_basisu_capture_intrinsics.I;
        var src;
        if (!(n > 0))
            return 0;
        if (heap_ofs >= 0) {
            src = new I.U8(wasmMemory.buffer, heap_ofs, n);
        } else {
            src = Emval.toValue(I.Num(h));
            if (!I.ok[I.tag(src)])
                return 0;
            if (I.len(src) !== n)
                return 0;
        }
        I.set(new I.U8(wasmMemory.buffer, I.Num(pDst), n), src);
        return 1;
    } catch (e) {
        return 0;
    }
});

// getMipChainInfo()/transcodeMipChain(): reads the params object h into pOut[13] (int32: format, flags, swizzle x 4, yFlip, div4Mode,
// smallestDimension, maxLevels, srgbMask, fixup, filter; absent keys keep the defaults already in pOut). Returns 1, or 0 if h isn't a plain object, has a key
// other than these, a value of the wrong type (numbers must be integers, yFlip a boolean, swizzle an Array of 4) or out of range. Never throws.
// hdr: HDRImage's params, where swizzle, srgbMask, fixup and filter are unknown keys too.
// h is the snapshot js_basisu_wrap_image_class() made (own data properties, null prototype): no caller code can run here.
EM_JS(int, js_basisu_mip_params, (EM_VAL h, int* pOut, int hdr), {
    try {
        js_basisu_capture_intrinsics();
        var I = js_basisu_capture_intrinsics.I;
        var p = Emval.toValue(I.Num(h));
        if ((p === null) || (typeof p !== "object") || I.isArray(p))
            return 0;
        var o = new I.I32(wasmMemory.buffer, I.Num(pOut), 13);
        var ranges = { format: [0, 0x7FFFFFFF, 0], flags: [0, 0xFFFFFFFF, 1], div4Mode: [0, 2, 7], smallestDimension: [1, 16384, 8], maxLevels: [0, 16, 9],
            srgbMask: [0, 15, 10], fixup: [0, 1, 11], filter: [0, 1, 12] };
        var keys = I.keys(p);
        for (var i = 0; i < keys.length; i++) {
            var k = keys[i], v = p[k];
            if (hdr && ((k === "swizzle") || (k === "srgbMask") || (k === "fixup") || (k === "filter")))
                return 0;
            if (I.hasOwn(ranges, k)) {
                var r = ranges[k];
                if ((typeof v !== "number") || !I.isInteger(v) || (v < r[0]) || (v > r[1]))
                    return 0;
                o[r[2]] = v | 0;
            } else if (k === "yFlip") {
                if (typeof v !== "boolean")
                    return 0;
                o[6] = v ? 1 : 0;
            } else if (k === "swizzle") {
                if (!I.isArray(v) || (v.length !== 4))
                    return 0;
                for (var j = 0; j < 4; j++) {
                    var e = v[j];
                    if ((typeof e !== "number") || !I.isInteger(e) || (e < -1) || (e > 5))
                        return 0;
                    o[2 + j] = e;
                }
            } else
                return 0;
        }
        return 1;
    } catch (e) {
        return 0;
    }
});

// transcodeMipChain(): reads the optional rowPitches h (undefined/null: all 0) into pOut[n] (uint32: blocks or pixels per row, 0 = tight). Returns 1,
// or 0 if it isn't an Array of exactly n integers in [0, 0xFFFFFFFF]. Never throws. h is a snapshot (see js_basisu_mip_params()).
EM_JS(int, js_basisu_mip_pitches, (EM_VAL h, double n, uint32_t* pOut), {
    try {
        js_basisu_capture_intrinsics();
        var I = js_basisu_capture_intrinsics.I;
        var a = Emval.toValue(I.Num(h));
        var o = new I.U32(wasmMemory.buffer, I.Num(pOut), n);
        if ((a === undefined) || (a === null)) {
            for (var i = 0; i < n; i++)
                o[i] = 0;
            return 1;
        }
        if (!I.isArray(a) || (a.length !== n))
            return 0;
        for (var k = 0; k < n; k++) {
            var v = a[k];
            if ((typeof v !== "number") || !I.isInteger(v) || (v < 0) || (v > 0xFFFFFFFF))
                return 0;
            o[k] = v;
        }
        return 1;
    } catch (e) {
        return 0;
    }
});

// ImageFile.fromRGBA32(): 1 if width and height (handles w, h) are integer numbers in [1, 16384] and (has_s) srgb (handle s) is a boolean or
// undefined (the default); writes pOut[0..2] = width, height, srgb (0/1; 1 without has_s or for undefined). Else 0, pOut untouched. Never throws.
EM_JS(int, js_basisu_rgba32_args, (EM_VAL w, EM_VAL h, EM_VAL s, int has_s, int* pOut), {
    try {
        js_basisu_capture_intrinsics();
        var I = js_basisu_capture_intrinsics.I;
        var vw = Emval.toValue(I.Num(w)), vh = Emval.toValue(I.Num(h));
        if ((typeof vw !== "number") || !I.isInteger(vw) || (vw < 1) || (vw > 16384))
            return 0;
        if ((typeof vh !== "number") || !I.isInteger(vh) || (vh < 1) || (vh > 16384))
            return 0;
        var vs = true;
        if (has_s) {
            vs = Emval.toValue(I.Num(s));
            if (vs === undefined)
                vs = true;
            else if (typeof vs !== "boolean")
                return 0;
        }
        var o = new I.I32(wasmMemory.buffer, I.Num(pOut), 3);
        o[0] = vw; o[1] = vh; o[2] = vs ? 1 : 0;
        return 1;
    } catch (e) {
        return 0;
    }
});

// HDRImage.fromFloat32()/fromHalf(): 1 if width and height (handles w, h) are integer numbers in [1, 16384], numComps (c) is 3 or 4, and rowPitch (p) is
// undefined, 0 (both: width) or an integer in [width, 2^31 - 1]; writes pOut[0..3] = width, height, numComps, row pitch in pixels (never 0).
// Else 0, pOut untouched. Never throws.
EM_JS(int, js_basisu_hdr_args, (EM_VAL w, EM_VAL h, EM_VAL c, EM_VAL p, int* pOut), {
    try {
        js_basisu_capture_intrinsics();
        var I = js_basisu_capture_intrinsics.I;
        var vw = Emval.toValue(I.Num(w)), vh = Emval.toValue(I.Num(h)), vc = Emval.toValue(I.Num(c)), vp = Emval.toValue(I.Num(p));
        if ((typeof vw !== "number") || !I.isInteger(vw) || (vw < 1) || (vw > 16384))
            return 0;
        if ((typeof vh !== "number") || !I.isInteger(vh) || (vh < 1) || (vh > 16384))
            return 0;
        if ((vc !== 3) && (vc !== 4))
            return 0;
        if ((vp === undefined) || (vp === 0))
            vp = vw;
        else if ((typeof vp !== "number") || !I.isInteger(vp) || (vp < vw) || (vp > 0x7FFFFFFF))
            return 0;
        var o = new I.I32(wasmMemory.buffer, I.Num(pOut), 4);
        o[0] = vw; o[1] = vh; o[2] = vc; o[3] = vp;
        return 1;
    } catch (e) {
        return 0;
    }
});

// HDRImage.fromFloat32()/fromHalf(): copies all num_elems elements of JS array h to WASM memory at pDst: a Float32Array, or with is_half a Uint16Array
// (exactly that class, from any realm). pDst null: only checks h (nothing is copied). heap_ofs: as js_basisu_u8_copy_from() (-1 = none). Returns 1, or 0
// if h isn't one or its length isn't num_elems (e.g. it was detached). Never throws.
EM_JS(int, js_basisu_hdr_copy_from, (EM_VAL h, int is_half, double heap_ofs, void* pDst, double num_elems), {
    try {
        js_basisu_capture_intrinsics();
        var I = js_basisu_capture_intrinsics.I;
        var dst = I.Num(pDst), n = num_elems * (is_half ? 2 : 4), src;
        if (dst && (heap_ofs >= 0)) {
            src = new I.U8(wasmMemory.buffer, heap_ofs, n);
        } else {
            var v = Emval.toValue(I.Num(h));
            if ((I.tag(v) !== (is_half ? "Uint16Array" : "Float32Array")) || (I.len(v) !== num_elems))
                return 0;
            if (!dst)
                return 1;
            src = new I.U8(I.buf(v), I.ofs(v), n);
        }
        I.set(new I.U8(wasmMemory.buffer, dst, n), src);
        return 1;
    } catch (e) {
        return 0;
    }
});

// HDRImage's integer arguments: h's value if it's an integer number in [0, 0xFFFFFFFF], def if it's undefined, else -1. Never throws. They arrive as JS
// values, not embind ints: for an object, embind would run its valueOf() after reading the C++ object's address (and it could delete() that object).
EM_JS(double, js_basisu_u32_arg, (EM_VAL h, double def), {
    try {
        js_basisu_capture_intrinsics();
        var I = js_basisu_capture_intrinsics.I;
        var v = Emval.toValue(I.Num(h));
        if (v === undefined)
            return def;
        if ((typeof v !== "number") || !I.isInteger(v) || (v < 0) || (v > 0xFFFFFFFF))
            return -1;
        return v;
    } catch (e) {
        return -1;
    }
});

// transcodeMipChain(): 1 if h is an Array of exactly n accepted byte arrays (see above), element k at least pSizes[k] (doubles) bytes long, and no two
// written extents (element k's first pSizes[k] bytes) overlap in the same ArrayBuffer (the same array twice, or overlapping views); else 0. Compared by
// buffer object. h is a snapshot (see js_basisu_mip_params()): no caller code runs while this checks it, so nothing can change before the copy-out.
EM_JS(int, js_basisu_mip_dsts_ok, (EM_VAL h, double n, const double* pSizes), {
    try {
        js_basisu_capture_intrinsics();
        var I = js_basisu_capture_intrinsics.I;
        var a = Emval.toValue(I.Num(h));
        if (!I.isArray(a) || (a.length !== n))
            return 0;
        var sizes = new I.F64(wasmMemory.buffer, I.Num(pSizes), n);
        var bufs = I.create(null), ofs = I.create(null);
        for (var k = 0; k < n; k++) {
            var v = a[k];
            if (!I.ok[I.tag(v)] || (I.len(v) < sizes[k]))
                return 0;
            bufs[k] = I.buf(v);
            ofs[k] = I.ofs(v);
            for (var j = 0; j < k; j++)
                if ((bufs[j] === bufs[k]) && (ofs[k] < ofs[j] + sizes[j]) && (ofs[j] < ofs[k] + sizes[k]))
                    return 0;
        }
        return 1;
    } catch (e) {
        return 0;
    }
});

// transcodeMipChain(): copies a tight level (rows rows of row_bytes bytes at pSrc) into element k of Array h (re-validated), row r at r * pitch_bytes
// (pitch_bytes == row_bytes: one copy). Bytes between rows are untouched. Returns 1 on success, 0 on failure. Never throws.
EM_JS(int, js_basisu_mip_copy_level, (EM_VAL h, double k, const void* pSrc, double row_bytes, double rows, double pitch_bytes), {
    try {
        js_basisu_capture_intrinsics();
        var I = js_basisu_capture_intrinsics.I;
        var a = Emval.toValue(I.Num(h));
        if (!I.isArray(a))
            return 0;
        var v = a[k];
        var n = (rows - 1) * pitch_bytes + row_bytes;
        if (!I.ok[I.tag(v)] || !(row_bytes > 0) || !(rows > 0) || (pitch_bytes < row_bytes) || (I.len(v) < n))
            return 0;
        var src = I.Num(pSrc);
        if (pitch_bytes === row_bytes) {
            I.set(v, new I.U8(wasmMemory.buffer, src, row_bytes * rows));
        } else {
            for (var r = 0; r < rows; r++)
                I.set(v, new I.U8(wasmMemory.buffer, src + r * row_bytes, row_bytes), r * pitch_bytes);
        }
        return 1;
    } catch (e) {
        return 0;
    }
});

// Installs the getMipChainInfo()/transcodeMipChain() wrappers of ImageFile, or with hdr HDRImage (once each, right after the bindings are registered,
// before any caller code runs).
// They snapshot the caller's params into a fresh null-prototype object of own data properties (keys whose value is undefined are skipped), and dsts
// and rowPitches into fresh arrays, BEFORE entering C++: every getter or Proxy trap of the caller's objects runs here, so no caller code runs while the
// image object is in use (a getter can't delete() or close() it, or grow the WASM heap, mid-call). An Array longer than any valid one (max_levels for dsts
// and rowPitches, 4 for swizzle), or whose length isn't an integer >= 0 (a Proxy's), isn't copied: it's replaced by false, which C++ rejects (a hostile
// or huge length can't spin or run out of memory, and a non-number length is never converted, so no valueOf() runs).
// Load-time structural self-check (throws, so the module fails to load, never silently unwrapped). It calls nothing (the module isn't initialized yet):
// the class is a function with a prototype; both raw methods are functions, not overloaded, and not embind's unbound-types placeholder (which carries a
// className property, the resolved invoker doesn't; a placeholder would be captured forever and throw on every call); the installed wrappers are the ones
// on the prototype. The wrappers' behavior is tested on an initialized module (the test repo's image_wrappers_node.js and hdr_image_node.js).
EM_JS(void, js_basisu_wrap_image_class, (int hdr, int max_levels), {
    js_basisu_capture_intrinsics();
    var I = js_basisu_capture_intrinsics.I;
    var cls = hdr ? "HDRImage" : "ImageFile";
    var fail = function(what) { throw new Error("basis_wrappers.cpp: " + cls + " wrapper install failed: " + what); };
    var C = Module[cls];
    if ((typeof C !== "function") || !C.prototype)
        fail("the class is missing");
    var P = C.prototype;
    var rawInfo = P.getMipChainInfo, rawChain = P.transcodeMipChain;
    if ((typeof rawInfo !== "function") || (typeof rawChain !== "function") || (rawInfo.overloadTable !== undefined) || (rawChain.overloadTable !== undefined))
        fail("getMipChainInfo/transcodeMipChain are missing or overloaded");
    if ((rawInfo.className !== undefined) || (rawChain.className !== undefined))
        fail("getMipChainInfo/transcodeMipChain are unresolved embind placeholders");
    var defProp = Object.defineProperty, apply = Reflect.apply;
    var put = function(o, k, v) { defProp(o, k, { value: v, writable: true, enumerable: true, configurable: true }); };
    var snapArray = function(a, max) {
        if (!I.isArray(a))
            return a;   // rejected by C++ without running caller code (an Array check only)
        var n = a.length, out = [];
        if ((typeof n !== "number") || !(n >= 0) || !(n <= max) || ((n % 1) !== 0))
            return false;   // not an integer >= 0, or longer than any valid one: rejected by C++ (not copied, never converted)
        for (var i = 0; i < n; i++)
            put(out, i, a[i]);
        return out;
    };
    var snapParams = function(p) {
        if ((p === null) || (typeof p !== "object") || I.isArray(p))
            return p;   // rejected by C++
        var out = I.create(null), ks = I.keys(p);
        for (var i = 0; i < ks.length; i++) {
            var k = ks[i], v = p[k];
            if (v === undefined)
                continue;
            if ((typeof v === "number") || (typeof v === "boolean"))
                put(out, k, v);
            else if ((k === "swizzle") && I.isArray(v))
                put(out, k, snapArray(v, 4));
            else
                put(out, k, null);  // a wrong type: rejected by C++
        }
        return out;
    };
    var wrapInfo = function getMipChainInfo(params) {
        var p;
        try { p = snapParams(params); } catch (e) { return null; }
        return apply(rawInfo, this, [p]);
    };
    var wrapChain = function transcodeMipChain(dsts, params, rowPitches) {
        var d, p, r;
        try { d = snapArray(dsts, max_levels); p = snapParams(params); r = snapArray(rowPitches, max_levels); } catch (e) { return 0; }
        return apply(rawChain, this, [d, p, r]);
    };
    defProp(P, "getMipChainInfo", { value: wrapInfo, writable: false, enumerable: false, configurable: false });
    defProp(P, "transcodeMipChain", { value: wrapChain, writable: false, enumerable: false, configurable: false });
    if ((P.getMipChainInfo !== wrapInfo) || (P.transcodeMipChain !== wrapChain))
        fail("the wrappers aren't installed");
});

// Captures the TypedArray built-ins at startup (before any caller code can run against this module).
static struct js_intrinsics_init
{
    js_intrinsics_init() { js_basisu_capture_intrinsics(); }
} g_js_intrinsics_init;

// Largest JS array accepted (sizes are passed around as uint32_t in many places).
static const size_t JS_MAX_BUFFER_SIZE = 0xFFFFFFFFU;

// Retrieves the length in bytes of caller-provided JS value v. False unless v is a non-empty Uint8Array, Uint8ClampedArray or Int8Array
// (so a detached array is rejected) with at most JS_MAX_BUFFER_SIZE bytes. Never throws.
static bool js_get_uint8array_len(const emscripten::val& v, size_t& len)
{
    len = 0;

    const double d = js_basisu_u8_length(v.as_handle());

    // Note: also rejects NaN.
    if (!(d > 0.0) || (d > (double)JS_MAX_BUFFER_SIZE))
        return false;

    len = (size_t)d;
    return true;
}

// True if caller-provided JS value v is a non-empty Uint8Array, Uint8ClampedArray or Int8Array with at least min_len bytes. Never throws.
static bool js_is_uint8array(const emscripten::val& v, size_t min_len)
{
    size_t len = 0;
    return js_get_uint8array_len(v, len) && (len >= min_len);
}

#if 0
// Old copy methods, used in previous builds for plain WASM (not WASM64).

// false if resize() fails
static bool copy_from_jsbuffer(const emscripten::val& srcBuffer, basisu::vector<uint8_t>& dstVec)
{
    unsigned int length = srcBuffer["length"].as<unsigned int>();

    if (!dstVec.try_resize(length))
        return false;

    emscripten::val memory = emscripten::val::module_property("HEAP8")["buffer"];
    emscripten::val memoryView = srcBuffer["constructor"].new_(memory, reinterpret_cast<uintptr_t>(dstVec.data()), length);

    // Copy the bytes from the Javascript buffer.
    memoryView.call<void>("set", srcBuffer);

    return true;
}

static bool copy_to_jsbuffer(const emscripten::val& dstBuffer, const basisu::vector<uint8_t>& srcVec)
{
    if (srcVec.empty())
    {
#if BASISU_DEBUG_PRINTF
        printf("copy_to_jsbuffer: Provided source buffer is empty\n");
#endif
        return false;
    }

    // Make sure the provided buffer from Javascript is big enough. If not, bail.
    int dstBufferLen = dstBuffer["byteLength"].as<int>();

    if (srcVec.size() > dstBufferLen)
    {
#if BASISU_DEBUG_PRINTF
        printf("copy_to_jsbuffer: Provided destination buffer is too small (wanted %u bytes, got %u bytes)!\n", (uint32_t)srcVec.size(), dstBufferLen);
#endif
        assert(0);
        return false;
    }

    emscripten::val memory = emscripten::val::module_property("HEAP8")["buffer"];
    emscripten::val memoryView = emscripten::val::global("Uint8Array").new_(memory, reinterpret_cast<uintptr_t>(srcVec.data()), srcVec.size());

    // Copy the bytes into the Javascript buffer.
    dstBuffer.call<void>("set", memoryView);

    return true;
}
#else
// New methods, compatible with WASM64.
// Copies all of caller-provided JS byte array srcBuffer into dstVec (so on success dstVec is never empty). False (never throws) if srcBuffer isn't
// a non-empty Uint8Array/Uint8ClampedArray/Int8Array, or on out of memory.
static bool copy_from_jsbuffer(const emscripten::val& srcBuffer, basisu::vector<uint8_t>& dstVec)
{
    size_t length = 0;
    if (!js_get_uint8array_len(srcBuffer, length))
        return false;

    // If srcBuffer is a view onto the WASM heap, WASM memory growth in try_resize() would detach it (non-shared memory), so remember where it is.
    const double heap_ofs = js_basisu_heap_offset(srcBuffer.as_handle());

    if (!dstVec.try_resize(length)) 
        return false;

    return js_basisu_u8_copy_from(srcBuffer.as_handle(), heap_ofs, dstVec.data(), (double)length) != 0;
}

// WASM -> JS
static bool copy_to_jsbuffer(const emscripten::val& dstBuffer, const basisu::vector<uint8_t>& srcVec)
{
    if (srcVec.empty()) 
        return false;

    // Fails (never throws) if dstBuffer isn't a Uint8Array/Uint8ClampedArray/Int8Array with at least srcVec.size() bytes.
    return js_basisu_u8_copy_to(dstBuffer.as_handle(), srcVec.data(), (double)srcVec.size()) != 0;
}
#endif

const uint32_t BASIS_MAGIC = 0xD4ADBEA1;
const uint32_t KTX2_MAGIC = 0xD4ADBEF2;
const uint32_t DDS_MAGIC = 0xD4ADBEF3;
const uint32_t IMAGE_MAGIC = 0xD4ADBEF4;
const uint32_t HDR_IMAGE_MAGIC = 0xD4ADBEF5;

struct basis_file_desc
{
    uint32_t m_version;

    uint32_t m_us_per_frame;

    uint32_t m_total_images;

    uint32_t m_userdata0;
    uint32_t m_userdata1;

    // Type of texture (cETC1S, cUASTC_LDR_4x4, cUASTC_HDR_4x4, etc.)
    uint32_t m_tex_format; // basis_tex_format
    uint32_t m_tex_type;   // basis_texture_type (cBASISTexType2D, cBASISTexType2DArray, cBASISTexTypeCubemapArray, cBASISTexTypeVideoFrames, cBASISTexTypeVolume)

    bool m_y_flipped;
    bool m_srgb;
    bool m_has_alpha_slices;

    // ETC1S endpoint codebook
    uint32_t m_num_endpoints;
    uint32_t m_endpoint_palette_ofs;
    uint32_t m_endpoint_palette_len;

    // ETC1S selector codebook
    uint32_t m_num_selectors;
    uint32_t m_selector_palette_ofs;
    uint32_t m_selector_palette_len;

    // Huffman codelength tables
    uint32_t m_tables_ofs;
    uint32_t m_tables_len;

    uint32_t m_block_width;
    uint32_t m_block_height;
};

struct basis_image_desc
{
    uint32_t m_orig_width;
    uint32_t m_orig_height;
    uint32_t m_num_blocks_x;
    uint32_t m_num_blocks_y;
    uint32_t m_num_levels;
    uint32_t m_block_width;
    uint32_t m_block_height;

    // Will be true if the image has alpha (for UASTC this may vary per-image)
    bool m_alpha_flag;
    bool m_iframe_flag;
};

struct basis_image_level_desc
{
    // File offset/length of the compressed ETC1S or UASTC LDR/HDR texture data.
    uint32_t m_rgb_file_ofs;
    uint32_t m_rgb_file_len;

    // Optional alpha data file offset/length - will be 0's for UASTC LDR/HDR or opaque ETC1S files.
    uint32_t m_alpha_file_ofs;
    uint32_t m_alpha_file_len;
};

struct basis_file
{
    int m_magic = 0;
    basisu_transcoder m_transcoder;
    basisu::vector<uint8_t> m_file;
    bool m_is_valid = false;
    bool m_is_srgb = false;
    bool m_all_slices_pvrtc1_pow2 = false;
    uint32_t m_tex_type = static_cast<uint32_t>(cBASISTexTypeTotal);
    key_value_vec m_key_values;
    float m_ldr_hdr_upconversion_nit_multiplier = 0.0f;
#if BASISD_SUPPORT_XUASTC && !BASISD_SUPPORT_KTX2_ZSTD
    bool m_xuastc_needs_zstd = false;
#endif

    basis_file(const emscripten::val& jsBuffer)
    {
        if (!g_basis_initialized_flag)
        {
#if BASISU_DEBUG_PRINTF
            printf("basis_file::basis_file: Must call basis_init() first!\n");
#endif
            assert(0);
            return;
        }

#if 0
        unsigned int length = jsBuffer["length"].as<unsigned int>();
        emscripten::val memory = emscripten::val::module_property("HEAP8")["buffer"];
        emscripten::val memoryView = jsBuffer["constructor"].new_(memory, reinterpret_cast<uintptr_t>(m_file.data()), length);
        memoryView.call<void>("set", jsBuffer);
#else
        // Copy the caller's file data. Fails cleanly (never throws) if jsBuffer isn't a non-empty Uint8Array.
        if (!copy_from_jsbuffer(jsBuffer, m_file))
        {
#if BASISU_DEBUG_PRINTF
            printf("basis_file::basis_file: jsBuffer isn't a non-empty Uint8Array, or out of memory\n");
#endif
            m_file.clear();
            m_magic = BASIS_MAGIC;
            return;
        }
#endif

        const uint32_t file_size = static_cast<uint32_t>(m_file.size());

        // Single validation pass: checks header signature/version/format/bounds, slice desc table bounds, header CRC-16, and KVD CRC-16.
        // Zero temporary heap allocations (avoids get_file_info()'s O(total_slices) vector copy on untrusted inputs).
        if (!m_transcoder.validate_file_checksums(m_file.data(), file_size, false))
        {
#if BASISU_DEBUG_PRINTF
            printf("basis_file::basis_file: m_transcoder.validate_file_checksums() failed!\n");
#endif
            m_file.clear();
            m_magic = BASIS_MAGIC;
            return;
        }

        const basis_file_header* pHeader = reinterpret_cast<const basis_file_header*>(m_file.data());
        const uint32_t raw_tex_type = static_cast<uint8_t>(pHeader->m_tex_type);
        if (raw_tex_type >= static_cast<uint32_t>(cBASISTexTypeTotal))
        {
#if BASISU_DEBUG_PRINTF
            printf("basis_file::basis_file: invalid texture type %u!\n", raw_tex_type);
#endif
            m_file.clear();
            m_magic = BASIS_MAGIC;
            return;
        }

        // KVD CRC-16 was already verified inside validate_file_checksums() -> validate_header(); pass crc_checking=false to avoid double CRC work.
        if (!m_transcoder.get_key_values(m_file.data(), file_size, m_key_values, false))
        {
#if BASISU_DEBUG_PRINTF
            printf("basis_file::basis_file: m_transcoder.get_key_values() failed!\n");
#endif
            m_key_values.clear();
            m_file.clear();
            m_magic = BASIS_MAGIC;
            return;
        }

        m_is_srgb = (pHeader->m_flags & cBASISHeaderFlagSRGB) != 0;
        m_tex_type = raw_tex_type;

        // Parse optional LDRUpconversionMultiplier key identically to ktx2_transcoder::init() (canonicalizing -0.0f to +0.0f).
        m_ldr_hdr_upconversion_nit_multiplier = 0.0f;
        const key_value* pNit_kv = find_key_value(m_key_values, BASISU_LDR_UPCONVERSION_SCALE_KEY_NAME);
        if (pNit_kv)
        {
            const basisu::uint8_vec& val = pNit_kv->m_value;
            if (!parse_decimal_float(reinterpret_cast<const char*>(val.data()), val.size(), m_ldr_hdr_upconversion_nit_multiplier))
                m_ldr_hdr_upconversion_nit_multiplier = 0.0f;
            if (std::isnan(m_ldr_hdr_upconversion_nit_multiplier) || std::isinf(m_ldr_hdr_upconversion_nit_multiplier) || (m_ldr_hdr_upconversion_nit_multiplier <= 0.0f))
                m_ldr_hdr_upconversion_nit_multiplier = 0.0f;
        }

        // Single O(total_slices) zero-allocation pass over slice descriptors (bounds already verified by validate_header()):
        //   1. Precompute PVRTC1 power-of-2 eligibility across ALL images and ALL mip levels (so isTranscodeFormatSupported() is O(1) and truthful for every slice).
        //   2. When Zstd is compiled out, detect any full-Zstd XUASTC LDR slice (matching basisu_transcoder::start_transcoding() exactly).
        const basis_tex_format btf = static_cast<basis_tex_format>(static_cast<uint32_t>(pHeader->m_tex_format));
        const basis_slice_desc* pSlice_descs = reinterpret_cast<const basis_slice_desc*>(m_file.data() + pHeader->m_slice_desc_file_ofs);
        const uint32_t total_slices = pHeader->m_total_slices;
        const bool pvrtc_block_grid = (btf == basis_tex_format::cETC1S) || (btf == basis_tex_format::cUASTC_LDR_4x4);
        m_all_slices_pvrtc1_pow2 = (total_slices > 0);
#if BASISD_SUPPORT_XUASTC && !BASISD_SUPPORT_KTX2_ZSTD
        m_xuastc_needs_zstd = false;
        const bool is_xuastc = basis_tex_format_is_xuastc_ldr(btf);
#endif
        for (uint32_t i = 0; i < total_slices; i++)
        {
            const basis_slice_desc& sd = pSlice_descs[i];
            if (m_all_slices_pvrtc1_pow2)
            {
                const uint32_t orig_w = static_cast<uint32_t>(sd.m_orig_width);
                const uint32_t orig_h = static_cast<uint32_t>(sd.m_orig_height);
                const uint32_t w = pvrtc_block_grid ? ((orig_w + 3U) & ~3U) : orig_w;
                const uint32_t h = pvrtc_block_grid ? ((orig_h + 3U) & ~3U) : orig_h;
                if (!orig_w || !orig_h || !basisu::is_pow2(w) || !basisu::is_pow2(h))
                    m_all_slices_pvrtc1_pow2 = false;
            }
#if BASISD_SUPPORT_XUASTC && !BASISD_SUPPORT_KTX2_ZSTD
            if (is_xuastc && !m_xuastc_needs_zstd && sd.m_file_size &&
                (sd.m_file_ofs < file_size) && (sd.m_file_size <= (file_size - sd.m_file_ofs)))
            {
                // Syntax byte 2 = xuastc_ldr_syntax::cFullZStd, 5 = XUASTC_LDR_STRIPED_ZSTD_SYNTAX (matches xuastc_ldr_data_needs_zstd()).
                const uint32_t syntax = m_file[sd.m_file_ofs];
                if ((syntax == 2U) || (syntax == 5U))
                    m_xuastc_needs_zstd = true;
            }
#endif
        }

        m_is_valid = true;

        // Initialized after validation
        m_magic = BASIS_MAGIC;
    }

    bool isValid()
    {
        assert(m_magic == BASIS_MAGIC);
        if (m_magic != BASIS_MAGIC)
            return false;

        return m_is_valid;
    }

    void close()
    {
        assert(m_magic == BASIS_MAGIC);
        if (m_magic != BASIS_MAGIC)
            return;

        m_transcoder.stop_transcoding();
        m_file.clear();
        m_key_values.clear();
        m_is_valid = false;
        m_is_srgb = false;
        m_all_slices_pvrtc1_pow2 = false;
        m_tex_type = static_cast<uint32_t>(cBASISTexTypeTotal);
        m_ldr_hdr_upconversion_nit_multiplier = 0.0f;
#if BASISD_SUPPORT_XUASTC && !BASISD_SUPPORT_KTX2_ZSTD
        m_xuastc_needs_zstd = false;
#endif
    }

    uint32_t getHasAlpha()
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (!m_is_valid) || (m_file.empty()))
            return 0;

        basisu_image_level_info li;
        if (!m_transcoder.get_image_level_info(m_file.data(), static_cast<uint32_t>(m_file.size()), li, 0, 0))
            return 0;

        return li.m_alpha_flag;
    }

    uint32_t getNumImages()
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (!m_is_valid) || (m_file.empty()))
            return 0;

        return m_transcoder.get_total_images(m_file.data(), static_cast<uint32_t>(m_file.size()));
    }

    uint32_t getNumLevels(uint32_t image_index)
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (!m_is_valid) || (m_file.empty()))
            return 0;

        basisu_image_info ii;
        if (!m_transcoder.get_image_info(m_file.data(), static_cast<uint32_t>(m_file.size()), ii, image_index))
            return 0;

        return ii.m_total_levels;
    }

    uint32_t getImageWidth(uint32_t image_index, uint32_t level_index)
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (!m_is_valid) || (m_file.empty()))
            return 0;

        uint32_t orig_width, orig_height, total_blocks;
        if (!m_transcoder.get_image_level_desc(m_file.data(), static_cast<uint32_t>(m_file.size()), image_index, level_index, orig_width, orig_height, total_blocks))
            return 0;

        return orig_width;
    }

    uint32_t getImageHeight(uint32_t image_index, uint32_t level_index)
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (!m_is_valid) || (m_file.empty()))
            return 0;

        uint32_t orig_width, orig_height, total_blocks;
        if (!m_transcoder.get_image_level_desc(m_file.data(), static_cast<uint32_t>(m_file.size()), image_index, level_index, orig_width, orig_height, total_blocks))
            return 0;

        return orig_height;
    }

    // Returns a basis_tex_format (cETC1S, cUASTC_LDR_4x4, cUASTC_HDR_4x4, etc. - see basiu_file_headers.h)
    // Returns cTotalFormats if invalid/closed.
    uint32_t getBasisTexFormat()
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (m_file.empty()))
            return (uint32_t)basis_tex_format::cTotalFormats;

        basis_tex_format fmt = m_transcoder.get_basis_tex_format(m_file.data(), m_file.size());
        return (uint32_t)fmt;
    }

    // Returns 4-12 (0 if invalid/closed)
    uint32_t getBlockWidth() const
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (m_file.empty()))
            return 0;

        basis_tex_format fmt = m_transcoder.get_basis_tex_format(m_file.data(), m_file.size());
        return basis_tex_format_get_block_width(fmt);
    }

    // Returns 4-12 (0 if invalid/closed)
    uint32_t getBlockHeight()
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (m_file.empty()))
            return 0;

        basis_tex_format fmt = m_transcoder.get_basis_tex_format(m_file.data(), m_file.size());
        return basis_tex_format_get_block_height(fmt);
    }

    basis_file_desc getFileDesc()
    {
        basis_file_desc result;
        memset(&result, 0, sizeof(result));
        result.m_tex_type = static_cast<uint32_t>(cBASISTexTypeTotal);

        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (!m_is_valid) || (m_file.empty()))
            return result;

        basisu_file_info file_info;

        if (!m_transcoder.get_file_info(m_file.data(), static_cast<uint32_t>(m_file.size()), file_info))
        {
            return result;
        }

        result.m_version = file_info.m_version;
        result.m_us_per_frame = file_info.m_us_per_frame;
        result.m_total_images = file_info.m_total_images;
        result.m_userdata0 = file_info.m_userdata0;
        result.m_userdata1 = file_info.m_userdata1;
        result.m_tex_format = static_cast<uint32_t>(file_info.m_tex_format);
        result.m_tex_type = static_cast<uint32_t>(file_info.m_tex_type);
        result.m_y_flipped = file_info.m_y_flipped;
        result.m_srgb = file_info.m_srgb;
        result.m_has_alpha_slices = file_info.m_has_alpha_slices;

        result.m_num_endpoints = file_info.m_total_endpoints;
        result.m_endpoint_palette_ofs = file_info.m_endpoint_codebook_ofs;
        result.m_endpoint_palette_len = file_info.m_endpoint_codebook_size;

        result.m_num_selectors = file_info.m_total_selectors;
        result.m_selector_palette_ofs = file_info.m_selector_codebook_ofs;
        result.m_selector_palette_len = file_info.m_selector_codebook_size;

        result.m_tables_ofs = file_info.m_tables_ofs;
        result.m_tables_len = file_info.m_tables_size;

        result.m_block_width = file_info.m_block_width;
        result.m_block_height = file_info.m_block_height;

        return result;
    }

    basis_image_desc getImageDesc(uint32_t image_index)
    {
        basis_image_desc result;
        memset(&result, 0, sizeof(result));

        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (m_file.empty()))
            return result;

        basisu_image_info image_info;

        // bool get_image_info(const void *pData, uint32_t data_size, basisu_image_info &image_info, uint32_t image_index) const;
        if (!m_transcoder.get_image_info(m_file.data(), m_file.size(), image_info, image_index))
        {
            assert(0);
            return result;
        }

        result.m_orig_width = image_info.m_orig_width;
        result.m_orig_height = image_info.m_orig_height;
        result.m_num_blocks_x = image_info.m_num_blocks_x;
        result.m_num_blocks_y = image_info.m_num_blocks_y;
        result.m_num_levels = image_info.m_total_levels;
        result.m_alpha_flag = image_info.m_alpha_flag;
        result.m_iframe_flag = image_info.m_iframe_flag;
        result.m_block_width = image_info.m_block_width;
        result.m_block_height = image_info.m_block_height;

        return result;
    }

    basis_image_level_desc getImageLevelDesc(uint32_t image_index, uint32_t level_index)
    {
        basis_image_level_desc result;
        memset(&result, 0, sizeof(result));

        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (m_file.empty()))
            return result;

        basisu_image_level_info image_info;

        if (!m_transcoder.get_image_level_info(m_file.data(), m_file.size(), image_info, image_index, level_index))
        {
            assert(0);
            return result;
        }

        result.m_rgb_file_ofs = image_info.m_rgb_file_ofs;
        result.m_rgb_file_len = image_info.m_rgb_file_len;
        result.m_alpha_file_ofs = image_info.m_alpha_file_ofs;
        result.m_alpha_file_len = image_info.m_alpha_file_len;

        return result;
    }

    // format is transcoder_texture_format
    uint32_t getImageTranscodedSizeInBytes(uint32_t image_index, uint32_t level_index, uint32_t format)
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (m_file.empty()))
            return 0;
                
        if (format >= (int)transcoder_texture_format::cTFTotalTextureFormats)
        {
            assert(0);
            return 0;
        }

        const transcoder_texture_format tex_format = static_cast<transcoder_texture_format>(format);
                        
        uint32_t orig_width, orig_height, total_src_blocks;
        if (!m_transcoder.get_image_level_desc(m_file.data(), m_file.size(), image_index, level_index, orig_width, orig_height, total_src_blocks))
        {
            assert(0);
            return 0;
        }

        return basis_compute_transcoded_image_size_in_bytes(tex_format, orig_width, orig_height);
    }

    // Only true for UASTC LDR 4x4.
    bool isUASTC_LDR_4x4()
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (m_file.empty()))
            return false;

        return m_transcoder.get_basis_tex_format(m_file.data(), m_file.size()) == basis_tex_format::cUASTC_LDR_4x4;
    }

    bool isETC1S()
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (m_file.empty()))
            return false;

        return m_transcoder.get_basis_tex_format(m_file.data(), m_file.size()) == basis_tex_format::cETC1S;
    }

    // True for any LDR texture types
    bool isLDR()
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (m_file.empty()))
            return false;

        basis_tex_format fmt = m_transcoder.get_basis_tex_format(m_file.data(), m_file.size());
        return basis_tex_format_is_ldr(fmt);
    }
        
	// True if the texture is UASTC HDR 4x4 or ASTC HDR 6x6.
    // In this case, it can only be transcoded to BC6H, ASTC HDR (of the same block dimensions, currently 4x4 or 6x6), RGB9E5 or half-float RGB/RGBA images.
    bool isHDR()
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (m_file.empty()))
            return false;

        basis_tex_format fmt = m_transcoder.get_basis_tex_format(m_file.data(), m_file.size());
        return basis_tex_format_is_hdr(fmt);
    }
        
    bool isHDR4x4()
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (m_file.empty()))
            return false;

        basis_tex_format fmt = m_transcoder.get_basis_tex_format(m_file.data(), m_file.size());
        return (fmt == basis_tex_format::cUASTC_HDR_4x4);
    }

    bool isHDR6x6()
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (m_file.empty()))
            return false;

        basis_tex_format fmt = m_transcoder.get_basis_tex_format(m_file.data(), m_file.size());
        return (fmt == basis_tex_format::cASTC_HDR_6x6) || (fmt == basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE);
    }

    // True for plain ASTC LDR 4x4-12x12
    bool isASTC_LDR()
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (m_file.empty()))
            return false;

        basis_tex_format fmt = m_transcoder.get_basis_tex_format(m_file.data(), m_file.size());
        return basis_tex_format_is_astc_ldr(fmt);
    }

    // True for XUASTC LDR 4x4-12x12
    bool isXUASTC_LDR()
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (m_file.empty()))
            return false;

        basis_tex_format fmt = m_transcoder.get_basis_tex_format(m_file.data(), m_file.size());
        return basis_tex_format_is_xuastc_ldr(fmt);
    }
	
	bool isXUBC7()
	{
		assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (m_file.empty()))
            return false;

        basis_tex_format fmt = m_transcoder.get_basis_tex_format(m_file.data(), m_file.size());
        return basis_tex_format_is_xubc7(fmt);
	}

    // Always false for .basis files (raw BC1-BC7/BC6H is KTX2/DDS-only); provided for parity with KTX2File.
    bool isBC()
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (!m_is_valid) || (m_file.empty()))
            return false;

        basis_tex_format fmt = m_transcoder.get_basis_tex_format(m_file.data(), m_file.size());
        return basis_tex_format_is_bc(fmt);
    }

    // True if the .basis header has cBASISHeaderFlagSRGB set (matching basisu_file_info::m_srgb and KTX2File.isSRGB()).
    bool isSRGB()
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (!m_is_valid))
            return false;

        return m_is_srgb;
    }

    // Returns a basis_texture_type (cBASISTexType2D, cBASISTexType2DArray, cBASISTexTypeCubemapArray, cBASISTexTypeVideoFrames, cBASISTexTypeVolume).
    // Returns cBASISTexTypeTotal if invalid/closed.
    uint32_t getTextureType()
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (!m_is_valid))
            return static_cast<uint32_t>(cBASISTexTypeTotal);

        return m_tex_type;
    }

    // True if the .basis texture type is cBASISTexTypeVideoFrames (parity with KTX2File.isVideo()).
    bool isVideo()
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (!m_is_valid))
            return false;

        return m_tex_type == static_cast<uint32_t>(cBASISTexTypeVideoFrames);
    }

    // Is this transcoder_texture_format supported for this file? Mirrors KTX2File.isTranscodeFormatSupported():
    // checks basis_is_format_supported(fmt, getBasisTexFormat()), Zstd support (for full-Zstd XUASTC LDR slices),
    // and PVRTC1 power-of-2 dimensions across all slices (precomputed in O(total_slices) at open). False for out of range values or invalid/closed files.
    bool isTranscodeFormatSupported(uint32_t transcoder_tex_fmt)
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (!m_is_valid) || (m_file.empty()))
            return false;

        if (transcoder_tex_fmt >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
            return false;

        const transcoder_texture_format fmt = static_cast<transcoder_texture_format>(transcoder_tex_fmt);
        const basis_tex_format btf = m_transcoder.get_basis_tex_format(m_file.data(), static_cast<uint32_t>(m_file.size()));
        if (!basis_is_format_supported(fmt, btf))
            return false;

#if BASISD_SUPPORT_XUASTC && !BASISD_SUPPORT_KTX2_ZSTD
        if (m_xuastc_needs_zstd)
            return false;
#endif

        if ((fmt == transcoder_texture_format::cTFPVRTC1_4_RGB) || (fmt == transcoder_texture_format::cTFPVRTC1_4_RGBA))
            return m_all_slices_pvrtc1_pow2;

        return true;
    }

    // .basis key/value ("extended") metadata accessors — exact parity with KTX2File (including NUL-terminated empty values).
    bool hasKey(std::string key_name)
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (!m_is_valid) || (key_name.find('\0') != std::string::npos))
            return false;

        return find_key_value(m_key_values, key_name) != nullptr;
    }

    uint32_t getTotalKeys()
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (!m_is_valid))
            return 0;

        return static_cast<uint32_t>(m_key_values.size());
    }

    std::string getKey(uint32_t index)
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (!m_is_valid))
            return std::string("");

        if (index >= m_key_values.size())
            return std::string("");

        return std::string((const char*)m_key_values[index].m_key.data());
    }

    uint32_t getKeyValueSize(std::string key_name)
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (!m_is_valid) || (key_name.find('\0') != std::string::npos))
            return 0;

        const key_value* p = find_key_value(m_key_values, key_name);
        if (!p)
            return 0;

        // Match KTX2File.getKeyValueSize() parity: empty values still carry a trailing NUL byte (size 1), distinguishing empty values from missing keys (0).
        return p->m_value.empty() ? 1U : static_cast<uint32_t>(p->m_value.size());
    }

    uint32_t getKeyValue(std::string key_name, const emscripten::val& dst)
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (!m_is_valid) || (key_name.find('\0') != std::string::npos))
            return 0;

        const key_value* p = find_key_value(m_key_values, key_name);
        if (!p)
            return 0;

        if (!p->m_value.empty())
            return copy_to_jsbuffer(dst, p->m_value);

        // Match KTX2File.getKeyValue() parity: validate dst and write a single 0x00 terminator byte for empty values.
        basisu::uint8_vec empty_nul(1);
        empty_nul[0] = 0;
        return copy_to_jsbuffer(dst, empty_nul);
    }

    // The linear light LDR->HDR upconversion multiplier used (0.0 if absent/invalid; parity with KTX2File.getLDRHDRUpconversionNitMultiplier()).
    float getLDRHDRUpconversionNitMultiplier()
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (!m_is_valid))
            return 0.0f;

        return m_ldr_hdr_upconversion_nit_multiplier;
    }

	// basisu_transcoder::get_deblocking_filter_index(): XUASTC LDR / ASTC LDR files, the DeblockFilterID key's value (1), or 0 if the file has none
	// (as KTX2File.getDeblockingFilterIndex()). 0 for an invalid file (a malformed key/value section fails validate_header(), so the constructor
	// already dropped it: every call fails).
	uint32_t getDeblockingFilterIndex()
	{
		assert(m_magic == BASIS_MAGIC);
		if ((m_magic != BASIS_MAGIC) || (m_file.empty()))
			return 0;
		uint32_t deblocking_filter_index = 0;
		if (!m_transcoder.get_deblocking_filter_index(m_file.data(), m_file.size(), deblocking_filter_index))
			return 0;
		return deblocking_filter_index;
	}

	// basisu_transcoder::will_deblock(): XUASTC LDR / ASTC LDR files, true if transcoding to format (transcoder_texture_format) with decode_flags applies
	// the CPU deblocking filter (with neither deblocking flag, the file's DeblockFilterID decides, as KTX2File.willDeblock()). False for other formats,
	// unsupported pairs and out of range formats.
	bool willDeblock(uint32_t format, uint32_t decode_flags)
	{
		assert(m_magic == BASIS_MAGIC);
		if ((m_magic != BASIS_MAGIC) || (m_file.empty()))
			return false;
		if (format >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
			return false;
		return m_transcoder.will_deblock(m_file.data(), m_file.size(), static_cast<transcoder_texture_format>(format), decode_flags);
	}
	        
    uint32_t startTranscoding()
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (m_file.empty()))
            return 0;

        return m_transcoder.start_transcoding(m_file.data(), m_file.size());
    }

    // Here for backwards compat, prefer transcodeImageWithFlags().
    // format is transcoder_texture_format
    // channel0/channel1 (optional in JS: pass both or neither): Source channels (0-3 = R,G,B,A) for BC4/EAC R11 (channel0) and BC5/EAC RG11 (both). -1 = auto (the default): BC4/R11 R; BC5/RG11 R,G, or R,A if a .ktx2/.basis written by basisu has alpha.
    uint32_t transcodeImage(const emscripten::val& dst, uint32_t image_index, uint32_t level_index, uint32_t format, uint32_t unused, uint32_t get_alpha_for_opaque_formats,
        int channel0 = -1, int channel1 = -1)
    {
        (void)unused;

        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (!m_is_valid) || (m_file.empty()))
            return 0;

        if (format >= (int)transcoder_texture_format::cTFTotalTextureFormats)
            return 0;

        const transcoder_texture_format transcoder_format = static_cast<transcoder_texture_format>(format);
                
        uint32_t orig_width, orig_height, total_src_blocks;
        if (!m_transcoder.get_image_level_desc(m_file.data(), m_file.size(), image_index, level_index, orig_width, orig_height, total_src_blocks))
            return 0;

        basisu::vector<uint8_t> dst_data;

        uint32_t flags = get_alpha_for_opaque_formats ? cDecodeFlagsTranscodeAlphaDataToOpaqueFormats : 0;
                
        const uint32_t transcoded_size_in_bytes = getImageTranscodedSizeInBytes(image_index, level_index, format);

        // Validate the caller's destination before doing any work (see js_is_uint8array()).
        if (!js_is_uint8array(dst, transcoded_size_in_bytes))
            return 0;

        if (!dst_data.try_resize(transcoded_size_in_bytes))
            return 0;

        uint32_t status;

        if (basis_transcoder_format_is_uncompressed(transcoder_format))
        {
            status = m_transcoder.transcode_image_level(
                m_file.data(), m_file.size(), image_index, level_index,
                dst_data.data(), orig_width * orig_height,
                transcoder_format,
                flags,
                orig_width,
                nullptr,
                orig_height,
                channel0, channel1);
        }
        else
        {
            const uint32_t bytes_per_block = basis_get_bytes_per_block_or_pixel(transcoder_format);

            status = m_transcoder.transcode_image_level(
                m_file.data(), m_file.size(), image_index, level_index,
                dst_data.data(), dst_data.size() / bytes_per_block,
                static_cast<basist::transcoder_texture_format>(format),
                flags, 0, nullptr, 0,
                channel0, channel1);
        }

#if 0
        emscripten::val memory = emscripten::val::module_property("HEAP8")["buffer"];
        emscripten::val memoryView = emscripten::val::global("Uint8Array").new_(memory, reinterpret_cast<uintptr_t>(dst_data.data()), dst_data.size());
        dst.call<void>("set", memoryView);
#else
        if (!dst_data.empty()) 
        {
            // Fails cleanly if dst was detached after it was validated (e.g. a view onto the non-shared WASM heap, detached by memory growth).
            if (!copy_to_jsbuffer(dst, dst_data))
                return 0;
        }
#endif

        return status;
    }
    
    // Like transcodeImage(), but with updated parameters.
    // For flags, see cDecodeFlagsPVRTCDecodeToNextPow2 etc.
    // format is transcoder_texture_format
    uint32_t transcodeImageWithFlags(const emscripten::val& dst, uint32_t image_index, uint32_t level_index, uint32_t format, uint32_t flags)
    {
        return transcodeImageWithFlagsAndChannels(dst, image_index, level_index, format, flags, -1, -1);
    }

    // Like transcodeImageWithFlags(), plus channel0/channel1: Source channels (0-3 = R,G,B,A) for BC4/EAC R11 (channel0) and BC5/EAC RG11 (both). -1 = auto (the default): BC4/R11 R; BC5/RG11 R,G, or R,A if a .ktx2/.basis written by basisu has alpha.
    // (See basisu_transcoder::transcode_image_level().) Ignored for HDR. JS: also reachable as transcodeImageWithFlags(dst, imageIndex, levelIndex, format, flags, channel0, channel1).
    uint32_t transcodeImageWithFlagsAndChannels(const emscripten::val& dst, uint32_t image_index, uint32_t level_index, uint32_t format, uint32_t flags, int channel0, int channel1)
    {
        assert(m_magic == BASIS_MAGIC);
        if ((m_magic != BASIS_MAGIC) || (!m_is_valid) || (m_file.empty()))
            return 0;

        if (format >= (int)transcoder_texture_format::cTFTotalTextureFormats)
            return 0;

        const transcoder_texture_format transcoder_format = static_cast<transcoder_texture_format>(format);
                
        uint32_t orig_width, orig_height, total_src_blocks;
        if (!m_transcoder.get_image_level_desc(m_file.data(), m_file.size(), image_index, level_index, orig_width, orig_height, total_src_blocks))
            return 0;

        basisu::vector<uint8_t> dst_data;
                
        const uint32_t transcoded_size_in_bytes = getImageTranscodedSizeInBytes(image_index, level_index, format);

        // Validate the caller's destination before doing any work (see js_is_uint8array()).
        if (!js_is_uint8array(dst, transcoded_size_in_bytes))
            return 0;

        if (!dst_data.try_resize(transcoded_size_in_bytes))
            return 0;

        // Opt-in multithreaded transcoding (cDecodeFlagsAllowJobPool) uses the global job pool (see initializeBasisMT()/setGlobalJobPoolThreads()),
        // matching KTX2File::transcodeImageWithFlags(). Without a global job pool: serial.
#if BASISU_JS_JOB_POOL
        transcoder_job_pool* pJob_pool = nullptr;
#endif
        if (flags & cDecodeFlagsAllowJobPool)
        {
#if BASISU_JS_JOB_POOL
            if (g_pGlobal_job_pool_adapter)
                pJob_pool = g_pGlobal_job_pool_adapter;
            else
#endif
            {
                printf("ERROR: BasisFile.transcodeImageWithFlags(): cDecodeFlagsAllowJobPool requires a global job pool (see initializeBasisMT()/setGlobalJobPoolThreads()). Transcoding single threaded.\n");
                flags &= ~(uint32_t)cDecodeFlagsAllowJobPool;
            }
        }

        uint32_t status;

        // The job pool scopes end with this block, BEFORE the JS copy-out below (defensive: the copy-out can't throw, but keep JS calls out of the scopes).
        {
#if BASISU_JS_JOB_POOL
            // Declaration order: the transcoder's global job pool is cleared first, then the in-use scope waits (backstop) and clears the in-use flag.
            global_job_pool_use_scope pool_use_scope(pJob_pool != nullptr);
            transcoder_job_pool_scope pool_scope(pJob_pool);
#endif

            if (basis_transcoder_format_is_uncompressed(transcoder_format))
            {
                status = m_transcoder.transcode_image_level(
                    m_file.data(), m_file.size(), image_index, level_index,
                    dst_data.data(), orig_width * orig_height,
                    transcoder_format,
                    flags,
                    orig_width,
                    nullptr,
                    orig_height,
                    channel0, channel1);
            }
            else
            {
                const uint32_t bytes_per_block = basis_get_bytes_per_block_or_pixel(transcoder_format);

                status = m_transcoder.transcode_image_level(
                    m_file.data(), m_file.size(), image_index, level_index,
                    dst_data.data(), dst_data.size() / bytes_per_block,
                    static_cast<basist::transcoder_texture_format>(format),
                    flags, 0, nullptr, 0,
                    channel0, channel1);
            }
        }

#if 0
        emscripten::val memory = emscripten::val::module_property("HEAP8")["buffer"];
        emscripten::val memoryView = emscripten::val::global("Uint8Array").new_(memory, reinterpret_cast<uintptr_t>(dst_data.data()), dst_data.size());
        dst.call<void>("set", memoryView);
#else
        // Fails cleanly if dst was detached after it was validated (e.g. a view onto the non-shared WASM heap, detached by memory growth).
        if (!copy_to_jsbuffer(dst, dst_data))
            return 0;
#endif

        return status;
    }
};

#if BASISD_SUPPORT_KTX2
struct ktx2_header_js
{
    uint32_t m_vk_format;
    uint32_t m_type_size;
    uint32_t m_pixel_width;
    uint32_t m_pixel_height;
    uint32_t m_pixel_depth;
    uint32_t m_layer_count;
    uint32_t m_face_count;
    uint32_t m_level_count;
    uint32_t m_supercompression_scheme;
    uint32_t m_dfd_byte_offset;
    uint32_t m_dfd_byte_length;
    uint32_t m_kvd_byte_offset;
    uint32_t m_kvd_byte_length;
    uint32_t m_sgd_byte_offset;
    uint32_t m_sgd_byte_length;
};

// ktx2_image_level_stripes_js: returned by KTX2File.getImageLevelNumStripes() (see ktx2_transcoder::get_image_level_num_stripes()).
struct ktx2_image_level_stripes_js
{
    uint32_t m_num_stripes;     // 1 = not striped (or any error), else 2-16
    bool m_primed_models;       // true if the image's arith models are primed (XUASTC LDR arithmetic/hybrid profile), false on any error
    bool m_stripes_valid;       // false on any error (invalid indices, corrupt or obsolete stripe container), so an invalid image can be told from an unstriped one
    bool m_priming_applies;     // true for an XUASTC LDR arithmetic/hybrid profile image (m_primed_models is meaningful), false for full Zstd, other formats, on any error
};

struct ktx2_file
{
    int m_magic = 0;
    basist::ktx2_transcoder m_transcoder;
    basisu::vector<uint8_t> m_file;
    bool m_is_valid = false;

    ktx2_file(const emscripten::val& jsBuffer)
    {
        if (!g_basis_initialized_flag)
        {
#if BASISU_DEBUG_PRINTF
            printf("basis_file::basis_file: Must call basis_init() first!\n");
#endif
            assert(0);
            return;
        }

#if 0
        unsigned int length = jsBuffer["length"].as<unsigned int>();
        emscripten::val memory = emscripten::val::module_property("HEAP8")["buffer"];
        emscripten::val memoryView = jsBuffer["constructor"].new_(memory, reinterpret_cast<uintptr_t>(m_file.data()), length);
        memoryView.call<void>("set", jsBuffer);
#else
        // Copy the caller's file data. Fails cleanly (never throws) if jsBuffer isn't a non-empty Uint8Array.
        if (!copy_from_jsbuffer(jsBuffer, m_file))
        {
#if BASISU_DEBUG_PRINTF
            printf("ktx2_file::ktx2_file: jsBuffer isn't a non-empty Uint8Array, or out of memory\n");
#endif
            m_file.clear();
            m_magic = KTX2_MAGIC;
            return;
        }
#endif

        if (!m_transcoder.init(m_file.data(), m_file.size()))
        {
#if BASISU_DEBUG_PRINTF
            printf("m_transcoder.init() failed!\n");
#endif
            // Note: a bad .KTX2 is an expected runtime condition (not an internal bug), so no assert here. m_is_valid stays false.
            // init() may have set pointers into m_file before failing, so clear the transcoder too (m_file is freed here).
            m_transcoder.clear();
            m_file.clear();
            m_magic = KTX2_MAGIC;
            return;
        }

        m_is_valid = true;

        // Initialized after validation
        m_magic = KTX2_MAGIC;
    }

    bool isValid()
    {
        assert(m_magic == KTX2_MAGIC);
        if (m_magic != KTX2_MAGIC)
            return false;

        return m_is_valid;
    }

    void close()
    {
        assert(m_magic == KTX2_MAGIC);
        if (m_magic != KTX2_MAGIC)
            return;

        m_file.clear();
        m_transcoder.clear();
        m_is_valid = false;
    }

    uint32_t getDFDSize()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;
        return m_transcoder.get_dfd().size();
    }

    uint32_t getDFD(const emscripten::val& dst)
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;

        const uint8_vec &dst_data = m_transcoder.get_dfd();

        if (dst_data.size())
            return copy_to_jsbuffer(dst, dst_data);

        return 1;
    }

    ktx2_header_js getHeader()
    {
        ktx2_header_js hdr;
        memset(&hdr, 0, sizeof(hdr));

        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return hdr;

        const basist::ktx2_header& h = m_transcoder.get_header();

		if ((h.m_sgd_byte_offset.get_uint64() > UINT32_MAX) || (h.m_sgd_byte_length.get_uint64() > UINT32_MAX))
		{
			// File is too large to handle with 32-bit WASM.
			// (emscripten doesn't support binding uint64_t for some reason.)
			assert(0);
			return hdr;
		}

        hdr.m_vk_format = h.m_vk_format;
        hdr.m_type_size = h.m_type_size;
        hdr.m_pixel_width = h.m_pixel_width;
        hdr.m_pixel_height = h.m_pixel_height;
        hdr.m_pixel_depth = h.m_pixel_depth;
        hdr.m_layer_count = h.m_layer_count;
        hdr.m_face_count = h.m_face_count;
        hdr.m_level_count = h.m_level_count;
        hdr.m_supercompression_scheme = h.m_supercompression_scheme;
        hdr.m_dfd_byte_offset = h.m_dfd_byte_offset;
        hdr.m_dfd_byte_length = h.m_dfd_byte_length;
        hdr.m_kvd_byte_offset = h.m_kvd_byte_offset;
        hdr.m_kvd_byte_length = h.m_kvd_byte_length;

        hdr.m_sgd_byte_offset = static_cast<uint32_t>(h.m_sgd_byte_offset.get_uint64());
        hdr.m_sgd_byte_length = static_cast<uint32_t>(h.m_sgd_byte_length.get_uint64());

        return hdr;
    }

    bool hasKey(std::string key_name)
    {
        assert(m_magic == KTX2_MAGIC);
        if (m_magic != KTX2_MAGIC)
            return false;

        return m_transcoder.find_key(key_name) != nullptr;
    }

    uint32_t getTotalKeys()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;

        return m_transcoder.get_key_values().size();
    }

    std::string getKey(uint32_t index)
    {
        assert(m_magic == KTX2_MAGIC);
        if (m_magic != KTX2_MAGIC)
            return std::string("");

        if (index >= m_transcoder.get_key_values().size())
            return std::string("");

        return std::string((const char*)m_transcoder.get_key_values()[index].m_key.data());
    }

    uint32_t getKeyValueSize(std::string key_name)
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;

        const uint8_vec* p = m_transcoder.find_key(key_name);
        return p ? p->size() : 0;
    }

    uint32_t getKeyValue(std::string key_name, const emscripten::val& dst)
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;

        const uint8_vec* p = m_transcoder.find_key(key_name);
        if (!p)
            return 0;

        if (p->size())
            return copy_to_jsbuffer(dst, *p);

        return 1;
    }

    // The image's original width, i.e. before being potentially expanded up to blocks.
    uint32_t getWidth()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;
        return m_transcoder.get_width();
    }

    // The image's original height, i.e. before being potentially expanded up to blocks.
    uint32_t getHeight()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;
        return m_transcoder.get_height();
    }

    // 4-12 (0 if invalid/closed)
    uint32_t getBlockWidth()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;
        return m_transcoder.get_block_width();
    }

    // 4-12 (0 if invalid/closed)
    uint32_t getBlockHeight()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;
        return m_transcoder.get_block_height();
    }

    // 2D or cubemaps
    uint32_t getFaces()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;
        return m_transcoder.get_faces();
    }

    // Layers for tex arrays
    uint32_t getLayers()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;
        return m_transcoder.get_layers();
    }

    // Mip-map levels
    uint32_t getLevels()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;
        return m_transcoder.get_levels();
    }

	// Returns a basis_tex_format: cETC1S, cUASTC_LDR_4x4, or cUASTC_HDR_4x4, etc. - see basisu_file_headers.h
	// Returns cTotalFormats if invalid/closed.
    uint32_t getBasisTexFormat()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return (uint32_t)basis_tex_format::cTotalFormats;
        return (uint32_t)m_transcoder.get_basis_tex_format();
    }

	// Returns true if the texture is UASTC LDR 4x4 (and not HDR - see isHDR()).
    bool isUASTC_LDR_4x4()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return false;
        return m_transcoder.is_uastc();
    }

    // Returns true if the texture is UASTC LDR 4x4 (and not HDR - see isHDR()).
    bool isUASTC()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return false;
        return m_transcoder.is_uastc();
    }

    bool isLDR()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return false;
        return !m_transcoder.is_hdr();
    }

    bool isETC1S()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return false;
        return m_transcoder.is_etc1s();
    }

	// Returns true if the texture is UASTC HDR or ASTC HDR. In this case, it can only be transcoded to BC6H, ASTC HDR (of the same block dimensions), RGB9E5 or half-float RGB/RGBA images.	
	bool isHDR()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return false;
        return m_transcoder.is_hdr();
    }

    // UASTC HDR 4x4 or standard ASTC HDR 4x4 (getBasisTexFormat() cUASTC_HDR_4x4 or cASTC_HDR_4x4): the same targets. False for standard ASTC HDR at
    // the other block sizes (cASTC_HDR_5x4-cASTC_HDR_12x12): isHDR() is true for those, getBlockWidth()/getBlockHeight() give the block size.
    bool isHDR4x4()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return false;
        return m_transcoder.is_hdr_4x4();
    }

    // ASTC HDR 6x6 or UASTC HDR 6x6 intermediate. False for cASTC_HDR_5x4-cASTC_HDR_12x12.
    bool isHDR6x6()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return false;
        return m_transcoder.is_hdr_6x6();
    }

    bool isASTC_LDR()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return false;
        return m_transcoder.is_astc_ldr();
    }

    bool isXUASTC_LDR()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return false;
        return m_transcoder.is_xuastc_ldr();
    }
	
	bool isXUBC7()
	{
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return false;
        return m_transcoder.is_xubc7();
	}

    // A standard BC1-5/BC7/BC6H KTX2 file (getBasisTexFormat() returns cBC1-cBC5/cBC7/cBC6H; BC6H is HDR, see isHDR()): KTX2-read-only, transcoded
    // like the same BC data in a DDS file.
    bool isBC()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return false;
        return m_transcoder.is_bc();
    }

    // The KTX2 header's vkFormat (0 = VK_FORMAT_UNDEFINED, used by the Basis supercompressed formats; e.g. 145 = VK_FORMAT_BC7_UNORM_BLOCK).
    uint32_t getVkFormat()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;
        return m_transcoder.get_vk_format();
    }

    // Is this transcoder_texture_format supported for this file? Like isFormatSupported(fmt, getBasisTexFormat()), plus the checks that need the
    // file (PVRTC1 power of 2 dimensions, Zstd support). False for out of range values or invalid/closed files.
    bool isTranscodeFormatSupported(uint32_t transcoder_tex_fmt)
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return false;
        return m_transcoder.is_transcode_format_supported(static_cast<transcoder_texture_format>(transcoder_tex_fmt));
    }

    bool getHasAlpha()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return false;
        return m_transcoder.get_has_alpha();
    }

    uint32_t getDFDColorModel()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;
        return m_transcoder.get_dfd_color_model();
    }

    uint32_t getDFDColorPrimaries()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;
        return m_transcoder.get_dfd_color_primaries();
    }

    uint32_t getDFDTransferFunc()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;
        return m_transcoder.get_dfd_transfer_func();
    }

    bool isSRGB()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return false;
        return m_transcoder.is_srgb();
    }

    uint32_t getDFDFlags()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;
        return m_transcoder.get_dfd_flags();
    }

    uint32_t getDFDTotalSamples()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;
        return m_transcoder.get_dfd_total_samples();
    }

    uint32_t getDFDChannelID0()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;
        return m_transcoder.get_dfd_channel_id0();
    }

    uint32_t getDFDChannelID1()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;
        return m_transcoder.get_dfd_channel_id1();
    }

    // isVideo() will return true if there was a KTXanimData key, or if (after calling start_transcoding()) there were any P-frames on ETC1S files.
    bool isVideo()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return false;
        return m_transcoder.is_video();
    }

    // The linear light LDR->HDR upconversion multiplier used (def=100.0 nits)
    float getLDRHDRUpconversionNitMultiplier()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0.0f;
        return m_transcoder.get_ldr_hdr_upconversion_nit_multiplier();
    }
	
	uint32_t getDeblockingFilterIndex()
	{
		assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;
		return m_transcoder.get_deblocking_filter_index();
	}

	// ktx2_transcoder::will_deblock(): XUASTC LDR / ASTC LDR files, true if transcoding to format (transcoder_texture_format) with decode_flags applies the
	// CPU deblocking filter (with neither deblocking flag, the file's DeblockFilterID decides), e.g. to tell a deblocked ASTC LDR 4x4 re-encode from a
	// plain re-encode or a passthrough. False for other formats, unsupported pairs and out of range formats.
	bool willDeblock(uint32_t format, uint32_t decode_flags)
	{
		assert(m_magic == KTX2_MAGIC);
		if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
			return false;
		if (format >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
			return false;
		return m_transcoder.will_deblock(static_cast<transcoder_texture_format>(format), decode_flags);
	}

    // startTranscoding() must be called before calling getETC1SImageDescImageFlags().
    uint32_t getETC1SImageDescImageFlags(uint32_t level_index, uint32_t layer_index, uint32_t face_index)
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;

        return m_transcoder.get_etc1s_image_descs_image_flags(level_index, layer_index, face_index);
    }

    ktx2_image_level_info getImageLevelInfo(uint32_t level_index, uint32_t layer_index, uint32_t face_index)
    {
        ktx2_image_level_info info;
        memset(&info, 0, sizeof(info));

        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return info;

        if (!m_transcoder.get_image_level_info(info, level_index, layer_index, face_index))
        {
            assert(0);
            return info;
        }

        return info;
    }

    // getImageLevelNumStripes() returns { numStripes, primedModels, stripesValid, primingApplies } for one image (level, layer, face), see
    // ktx2_transcoder::get_image_level_num_stripes(). numStripes is 1 if the image isn't split into stripes, else 2-16. Only XUASTC LDR images (all three
    // profiles) and XUBC7 images can be striped; every other format returns 1. primedModels is true if the image's arith models are primed (XUASTC LDR arithmetic or hybrid profile).
    // primingApplies is true only for XUASTC LDR arithmetic or hybrid profile images (priming doesn't exist in the full Zstd profile or other formats).
    // On any error numStripes is 1 and primedModels, stripesValid and primingApplies are false. startTranscoding() must be called first on XUASTC LDR and XUBC7 files,
    // otherwise numStripes is 1.
    ktx2_image_level_stripes_js getImageLevelNumStripes(uint32_t level_index, uint32_t layer_index, uint32_t face_index)
    {
        ktx2_image_level_stripes_js res;
        res.m_num_stripes = 1;
        res.m_primed_models = false;
        res.m_stripes_valid = false;
        res.m_priming_applies = false;

        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return res;

        bool primed_models = false, stripes_valid = false, priming_applies = false;
        res.m_num_stripes = m_transcoder.get_image_level_num_stripes(level_index, layer_index, face_index, &primed_models, &stripes_valid, &priming_applies);
        res.m_primed_models = primed_models;
        res.m_stripes_valid = stripes_valid;
        res.m_priming_applies = priming_applies;

        return res;
    }

    // format is transcoder_texture_format
    uint32_t getImageTranscodedSizeInBytes(uint32_t level_index, uint32_t layer_index, uint32_t face_index, uint32_t format)
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;

        if (format >= (int)transcoder_texture_format::cTFTotalTextureFormats)
        {
            assert(0);
            return 0;
        }

        const transcoder_texture_format tex_format = static_cast<transcoder_texture_format>(format);
                
        ktx2_image_level_info info;
        if (!m_transcoder.get_image_level_info(info, level_index, layer_index, face_index))
        {
            assert(0);
            return 0;
        }

        return basis_compute_transcoded_image_size_in_bytes(tex_format, info.m_orig_width, info.m_orig_height);
    }

    // Must be called before transcodeImage() can be called.
    // On ETC1S files this method decompresses the ETC1S global data, along with fetching the ETC1S image desc array, so it's not free to call.
    uint32_t startTranscoding()
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;

        return m_transcoder.start_transcoding();
    }

    // Here for backwards compat, prefer transcodeImageWithFlags().
    // get_alpha_for_opaque_formats defaults to false
    // channel0/channel1 (optional in JS: pass both or neither): Source channels (0-3 = R,G,B,A) for BC4/EAC R11 (channel0) and BC5/EAC RG11 (both). -1 = auto (the default): BC4/R11 R; BC5/RG11 R,G, or R,A if a .ktx2/.basis written by basisu has alpha.
    // format is transcoder_texture_format
    uint32_t transcodeImage(const emscripten::val& dst, uint32_t level_index, uint32_t layer_index, uint32_t face_index, uint32_t format, uint32_t get_alpha_for_opaque_formats, int channel0, int channel1)
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;

        if (format >= (int)transcoder_texture_format::cTFTotalTextureFormats)
            return 0;

        const transcoder_texture_format transcoder_format = static_cast<transcoder_texture_format>(format);

        const uint32_t dst_block_width = basis_get_block_width(transcoder_format);
        const uint32_t dst_block_height = basis_get_block_height(transcoder_format);
                
        ktx2_image_level_info info;
        if (!m_transcoder.get_image_level_info(info, level_index, layer_index, face_index))
            return 0;

        uint32_t orig_width = info.m_orig_width, orig_height = info.m_orig_height, total_src_blocks = info.m_total_blocks;

        basisu::vector<uint8_t> dst_data;

        uint32_t flags = get_alpha_for_opaque_formats ? cDecodeFlagsTranscodeAlphaDataToOpaqueFormats : 0;

        const uint32_t transcoded_size_in_bytes = getImageTranscodedSizeInBytes(level_index, layer_index, face_index, format);

        // Validate the caller's destination before doing any work (see js_is_uint8array()).
        if (!js_is_uint8array(dst, transcoded_size_in_bytes))
            return 0;

        if (!dst_data.try_resize(transcoded_size_in_bytes))
            return 0;

        uint32_t status;

        if (basis_transcoder_format_is_uncompressed(transcoder_format))
        {
            status = m_transcoder.transcode_image_level(
                level_index, layer_index, face_index,
                dst_data.data(), orig_width * orig_height,
                transcoder_format,
                flags,
                orig_width,
                orig_height,
                channel0, channel1,
                nullptr);
        }
        else
        {
            const uint32_t bytes_per_block = basis_get_bytes_per_block_or_pixel(transcoder_format);

            status = m_transcoder.transcode_image_level(
                level_index, layer_index, face_index,
                dst_data.data(), dst_data.size() / bytes_per_block,
                static_cast<basist::transcoder_texture_format>(format),
                flags,
                0,
                0,
                channel0, channel1,
                nullptr);
        }

#if 0
        emscripten::val memory = emscripten::val::module_property("HEAP8")["buffer"];
        emscripten::val memoryView = emscripten::val::global("Uint8Array").new_(memory, reinterpret_cast<uintptr_t>(dst_data.data()), dst_data.size());
        dst.call<void>("set", memoryView);
#else
        // Fails cleanly if dst was detached after it was validated (e.g. a view onto the non-shared WASM heap, detached by memory growth).
        if (!copy_to_jsbuffer(dst, dst_data))
            return 0;
#endif

        return status;
    }
    
    // like transcodeImage(), but with fixed parameters (includes flags)
    // For flags, see cDecodeFlagsPVRTCDecodeToNextPow2 etc.
    // format is transcoder_texture_format
    uint32_t transcodeImageWithFlags(const emscripten::val& dst, uint32_t level_index, uint32_t layer_index, uint32_t face_index, uint32_t format, uint32_t flags, int channel0, int channel1)
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;

        if (format >= (int)transcoder_texture_format::cTFTotalTextureFormats)
            return 0;
                
        const transcoder_texture_format transcoder_format = static_cast<transcoder_texture_format>(format);

        const uint32_t dst_block_width = basis_get_block_width(transcoder_format);
        const uint32_t dst_block_height = basis_get_block_height(transcoder_format);
                
        ktx2_image_level_info info;
        if (!m_transcoder.get_image_level_info(info, level_index, layer_index, face_index))
            return 0;

        uint32_t orig_width = info.m_orig_width, orig_height = info.m_orig_height, total_src_blocks = info.m_total_blocks;

        basisu::vector<uint8_t> dst_data;

        const uint32_t transcoded_size_in_bytes = getImageTranscodedSizeInBytes(level_index, layer_index, face_index, format);

        // Validate the caller's destination before doing any work (see js_is_uint8array()).
        if (!js_is_uint8array(dst, transcoded_size_in_bytes))
            return 0;

        if (!dst_data.try_resize(transcoded_size_in_bytes))
            return 0;

        // Opt-in multithreaded transcoding (cDecodeFlagsAllowJobPool) uses the global job pool (see initializeBasisMT()/setGlobalJobPoolThreads()),
        // and the transcoder decides where to use it (currently all XUASTC LDR and XUBC7 targets, plain ASTC LDR to every non-ASTC target, and UASTC LDR 4x4 to every target except PVRTC1). XUASTC LDR, at any block size: striped levels are decoded in parallel, and when deblocking is applied the deblocking filter and the final encode also run in parallel bands, including for unstriped levels; PVRTC1 output threads its decoding, deblocking and PVRTC1 encode (two banded phases, large levels only).
        // XUBC7: striped levels are decoded one task per stripe; big Zstd blobs (BASISU_XUBC7_MIN_PARALLEL_ZSTD_BLOB_BYTES) are decompressed in parallel and PVRTC1 output runs its encode in two banded phases (large levels only), on striped and unstriped levels.
        // Plain ASTC LDR (4x4-12x12), large levels only (at least 2 bands of BASISU_ASTC_LDR_MIN_DECODE_BLOCKS_PER_BAND source blocks): bands of source block rows are decoded and transcoded in parallel; with deblocking or PVRTC1 output the deblocking filter and the final encode also run in parallel bands. ASTC->ASTC output is a copy and stays single threaded.
        // UASTC LDR 4x4, large levels only (at least 2 bands of BASISU_UASTC_LDR_MIN_BLOCKS_PER_BAND blocks): bands of block rows are transcoded in parallel (a Zstd supercompressed level is still decompressed single threaded first). PVRTC1 output stays single threaded.
        // UASTC HDR 4x4 and ASTC HDR 6x6 to BC6H, RGB_9E5, RGBA_HALF and RGB_HALF, large levels only (at least 2 bands of BASISU_UASTC_HDR_4X4_MIN_BLOCKS_PER_BAND / BASISU_ASTC_HDR_6X6_MIN_BLOCKS_PER_BAND source blocks): bands of source block rows are transcoded in parallel. The ASTC HDR copy and UASTC HDR 6x6i stay single threaded.
        // DDS and KTX2 BC6H -> ASTC HDR 4x4, large levels only (at least BASISU_BC6H_TO_ASTC_HDR_MIN_THREADED_BLOCKS blocks and 2 bands of BASISU_BC6H_TO_ASTC_HDR_MIN_BLOCKS_PER_BAND blocks): bands of block rows are transcoded in parallel.
        // Tiny levels, with <= 64 source blocks (BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS), are always single threaded. Without a global job pool: serial.
#if BASISU_JS_JOB_POOL
        transcoder_job_pool* pJob_pool = nullptr;
#endif
        if (flags & cDecodeFlagsAllowJobPool)
        {
#if BASISU_JS_JOB_POOL
            if (g_pGlobal_job_pool_adapter)
                pJob_pool = g_pGlobal_job_pool_adapter;
            else
#endif
            {
                printf("ERROR: KTX2File.transcodeImageWithFlags(): cDecodeFlagsAllowJobPool requires a global job pool (see initializeBasisMT()/setGlobalJobPoolThreads()). Transcoding single threaded.\n");
                flags &= ~(uint32_t)cDecodeFlagsAllowJobPool;
            }
        }

        uint32_t status;

        // The job pool scopes end with this block, BEFORE the JS copy-out below (defensive: the copy-out can't throw, but keep JS calls out of the scopes).
        {
#if BASISU_JS_JOB_POOL
            // Declaration order: the transcoder's global job pool is cleared first, then the in-use scope waits (backstop) and clears the in-use flag.
            global_job_pool_use_scope pool_use_scope(pJob_pool != nullptr);
            transcoder_job_pool_scope pool_scope(pJob_pool);
#endif

            if (basis_transcoder_format_is_uncompressed(transcoder_format))
            {
                status = m_transcoder.transcode_image_level(
                    level_index, layer_index, face_index,
                    dst_data.data(), orig_width * orig_height,
                    transcoder_format,
                    flags,
                    orig_width,
                    orig_height,
                    channel0, channel1,
                    nullptr);
            }
            else
            {
                const uint32_t bytes_per_block = basis_get_bytes_per_block_or_pixel(transcoder_format);

                status = m_transcoder.transcode_image_level(
                    level_index, layer_index, face_index,
                    dst_data.data(), dst_data.size() / bytes_per_block,
                    static_cast<basist::transcoder_texture_format>(format),
                    flags,
                    0,
                    0,
                    channel0, channel1,
                    nullptr);
            }
        }

#if 0
        emscripten::val memory = emscripten::val::module_property("HEAP8")["buffer"];
        emscripten::val memoryView = emscripten::val::global("Uint8Array").new_(memory, reinterpret_cast<uintptr_t>(dst_data.data()), dst_data.size());
        dst.call<void>("set", memoryView);
#else
        // Fails cleanly if dst was detached after it was validated (e.g. a view onto the non-shared WASM heap, detached by memory growth).
        if (!copy_to_jsbuffer(dst, dst_data))
            return 0;
#endif

        return status;
    }

#if BASISU_SUPPORT_ENCODING
    // Internal buffer holding the most recent exportToDDS()/exportToKTX() result.
    basisu::vector<uint8_t> m_export_data;

    // Transcodes this KTX2 file's entire contents (every mip level, array layer,
    // and cubemap face) to the given transcoder_texture_format and builds a .DDS
    // file in memory. 'format' must be a DDS-writable BC format (BC1/BC3/BC4/BC5/
    // BC6H/BC7) or uncompressed RGBA32; anything else fails. Returns the size in
    // bytes of the generated .DDS (0 on failure); then call getDDSData() to copy
    // the bytes out into a JS Uint8Array.
    // NOTE: only available in the encoder build (basis_encoder*.js) -- it relies on
    // the encoder library (basisu_gpu_texture.cpp), which the transcoder-only build
    // (basis_transcoder.js) does not link.
    // srgb_mode: -1 = auto (follow the KTX2's transfer function via is_srgb()),
    // 0 = force linear/UNORM, 1 = force sRGB. Ignored for formats with no sRGB variant.
    // decode_flags is a cDecodeFlags* bitmask passed to transcode_image_level()
    // (e.g. force/disable deblocking, high quality); pass 0 for default behavior.
    // channel0/channel1 (optional in JS: pass both or neither): Source channels (0-3 = R,G,B,A) for BC4/EAC R11 (channel0) and BC5/EAC RG11 (both). -1 = auto (the default): BC4/R11 R; BC5/RG11 R,G, or R,A if a .ktx2/.basis written by basisu has alpha.
    // Ignored for HDR and other formats; a value outside -1..3 (or ETC1S channel 3 without alpha) makes BC4/BC5 exports fail.
    // Always single threaded: cDecodeFlagsAllowJobPool is ignored.
    uint32_t exportToDDS(uint32_t format, int srgb_mode = -1, uint32_t decode_flags = 0, int channel0 = -1, int channel1 = -1)
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;

        m_export_data.clear();

        if (!m_is_valid)
            return 0;

        decode_flags &= ~(uint32_t)cDecodeFlagsAllowJobPool;

        if (format >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
            return 0;

        const transcoder_texture_format fmt = static_cast<transcoder_texture_format>(format);

        if (!basisu::transcode_ktx2_to_dds(m_transcoder, fmt, m_export_data, srgb_mode, decode_flags, channel0, channel1))
        {
#if BASISU_DEBUG_PRINTF
            printf("ktx2_file::exportToDDS: transcode_ktx2_to_dds() failed\n");
#endif
            m_export_data.clear();
            return 0;
        }

        return (uint32_t)m_export_data.size();
    }

    // Like exportToDDS(), but builds a COMPRESSED KTX1 (.ktx) file instead. 'format'
    // must be a compressed format the KTX writer supports (BC1-7, ETC1/ETC2 RGB/ETC2 RGBA, ETC2 EAC
    // R11/RG11, PVRTC1, PVRTC2, ASTC LDR/HDR, UASTC); uncompressed is not supported.
    // srgb_mode/decode_flags/channel0/channel1 are as for exportToDDS() (the channels also apply to EAC R11/RG11; srgb_mode selects the sRGB GL
    // enums of the formats that have them: BC1/BC3/BC7, ETC2 RGB/RGBA, PVRTC1, ASTC LDR). Returns the size in bytes (0 on failure); then call
    // getKTXData() to copy the bytes out. Encoder build only.
    // Always single threaded: cDecodeFlagsAllowJobPool is ignored.
    uint32_t exportToKTX(uint32_t format, int srgb_mode = -1, uint32_t decode_flags = 0, int channel0 = -1, int channel1 = -1)
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;

        m_export_data.clear();

        if (!m_is_valid)
            return 0;

        decode_flags &= ~(uint32_t)cDecodeFlagsAllowJobPool;

        if (format >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
            return 0;

        const transcoder_texture_format fmt = static_cast<transcoder_texture_format>(format);

        if (!basisu::transcode_ktx2_to_ktx(m_transcoder, fmt, m_export_data, srgb_mode, decode_flags, channel0, channel1))
        {
#if BASISU_DEBUG_PRINTF
            printf("ktx2_file::exportToKTX: transcode_ktx2_to_ktx() failed\n");
#endif
            m_export_data.clear();
            return 0;
        }

        return (uint32_t)m_export_data.size();
    }

    // Copies the bytes produced by the last successful exportToDDS()/exportToKTX()
    // into the caller-provided JS Uint8Array (which must be at least the returned
    // size). Returns nonzero on success, 0 on failure.
    uint32_t getDDSData(const emscripten::val& dst)
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;

        if (m_export_data.empty())
            return 0;

        return copy_to_jsbuffer(dst, m_export_data);
    }

    // Identical to getDDSData() (both copy out the last export's bytes); provided as
    // a parallel name to pair with exportToKTX().
    uint32_t getKTXData(const emscripten::val& dst)
    {
        assert(m_magic == KTX2_MAGIC);
        if ((m_magic != KTX2_MAGIC) || (!m_is_valid))
            return 0;

        if (m_export_data.empty())
            return 0;

        return copy_to_jsbuffer(dst, m_export_data);
    }
#endif // BASISU_SUPPORT_ENCODING

};
#endif // BASISD_SUPPORT_KTX2

// basis_compute_transcoded_image_size_in_bytes() computes in 64 bits and returns 0 if the size doesn't fit in 32 bits (ebdb86f); this pre-check predates that and is kept (DDS allows up to 32768x32768).
// Returns true if its result (and its intermediate products) fit into 32 bits: same formulas, in 64 bits.
static bool transcoded_image_size_fits_u32(transcoder_texture_format fmt, uint32_t orig_width, uint32_t orig_height)
{
    uint64_t size;

    if (basis_transcoder_format_is_uncompressed(fmt))
    {
        size = (uint64_t)orig_width * basis_get_uncompressed_bytes_per_pixel(fmt) * orig_height;
    }
    else if ((fmt == transcoder_texture_format::cTFPVRTC1_4_RGB) || (fmt == transcoder_texture_format::cTFPVRTC1_4_RGBA))
    {
        const uint64_t width = basisu::maximum<uint64_t>(8, ((uint64_t)orig_width + 3) & ~3ULL);
        const uint64_t height = basisu::maximum<uint64_t>(8, ((uint64_t)orig_height + 3) & ~3ULL);
        size = width * height * 4 + 7;
    }
    else
    {
        const uint64_t block_width = basis_get_block_width(fmt), block_height = basis_get_block_height(fmt);
        size = (((uint64_t)orig_width + block_width - 1) / block_width) * (((uint64_t)orig_height + block_height - 1) / block_height) * basis_get_bytes_per_block_or_pixel(fmt);
    }

    return size <= UINT32_MAX;
}

// DDS source transcoder wrapper. New functionality (we read/transcode a .DDS file as a SOURCE);
// this does not replace the KTX2->DDS export path above (exportToDDS()).
//
// basist::dds_transcoder is self-contained in the transcoder library and does not require the
// encoder or KTX2 support (ktx2_image_level_info is defined unconditionally in basisu_transcoder.h).
struct dds_file
{
    int m_magic = 0;
    basist::dds_transcoder m_transcoder;
    basisu::vector<uint8_t> m_file;
    bool m_is_valid = false;

    dds_file(const emscripten::val& jsBuffer)
    {
        if (!g_basis_initialized_flag)
        {
#if BASISU_DEBUG_PRINTF
            printf("dds_file::dds_file: Must call basis_init() first!\n");
#endif
            assert(0);
            return;
        }

        // Copy the caller's file data. Fails cleanly (never throws) if jsBuffer isn't a non-empty Uint8Array.
        if (!copy_from_jsbuffer(jsBuffer, m_file))
        {
#if BASISU_DEBUG_PRINTF
            printf("dds_file::dds_file: jsBuffer isn't a non-empty Uint8Array, or out of memory\n");
#endif
            m_file.clear();
            m_magic = DDS_MAGIC;
            return;
        }

        if (!m_transcoder.init(m_file.data(), (uint32_t)m_file.size()))
        {
#if BASISU_DEBUG_PRINTF
            printf("dds_file: m_transcoder.init() failed!\n");
#endif
            // Note: a bad .DDS is an expected runtime condition (not an internal bug), so no assert here.
            m_transcoder.clear();
            m_file.clear();
            m_magic = DDS_MAGIC;
            return;
        }

        m_is_valid = true;
        m_magic = DDS_MAGIC;
    }

    bool isValid()
    {
        assert(m_magic == DDS_MAGIC);
        if (m_magic != DDS_MAGIC)
            return false;
        return m_is_valid && m_transcoder.is_valid();
    }

    void close()
    {
        assert(m_magic == DDS_MAGIC);
        if (m_magic != DDS_MAGIC)
            return;
        m_file.clear();
        m_transcoder.clear();
        m_is_valid = false;
    }

    // The image's original width, i.e. before being potentially expanded up to blocks.
    uint32_t getWidth()
    {
        assert(m_magic == DDS_MAGIC);
        if ((m_magic != DDS_MAGIC) || (!m_is_valid))
            return 0;
        return m_transcoder.get_width();
    }

    // The image's original height, i.e. before being potentially expanded up to blocks.
    uint32_t getHeight()
    {
        assert(m_magic == DDS_MAGIC);
        if ((m_magic != DDS_MAGIC) || (!m_is_valid))
            return 0;
        return m_transcoder.get_height();
    }

    // Mip-map levels (>=1)
    uint32_t getLevels()
    {
        assert(m_magic == DDS_MAGIC);
        if ((m_magic != DDS_MAGIC) || (!m_is_valid))
            return 0;
        return m_transcoder.get_levels();
    }

    // Array elements; 0 == not an array (ktx2 convention)
    uint32_t getLayers()
    {
        assert(m_magic == DDS_MAGIC);
        if ((m_magic != DDS_MAGIC) || (!m_is_valid))
            return 0;
        return m_transcoder.get_layers();
    }

    // 6 == cubemap, else 1 (0 if invalid/closed)
    uint32_t getFaces()
    {
        assert(m_magic == DDS_MAGIC);
        if ((m_magic != DDS_MAGIC) || (!m_is_valid))
            return 0;
        return m_transcoder.get_faces();
    }

    bool getIsCubemap()
    {
        assert(m_magic == DDS_MAGIC);
        if ((m_magic != DDS_MAGIC) || (!m_is_valid))
            return false;
        return m_transcoder.get_is_cubemap();
    }

    // Format-declared alpha presence (NOT a scan of the pixel data). See dds_transcoder::get_has_alpha().
    bool getHasAlpha()
    {
        assert(m_magic == DDS_MAGIC);
        if ((m_magic != DDS_MAGIC) || (!m_is_valid))
            return false;
        return m_transcoder.get_has_alpha() != 0;
    }

    bool isSRGB()
    {
        assert(m_magic == DDS_MAGIC);
        if ((m_magic != DDS_MAGIC) || (!m_is_valid))
            return false;
        return m_transcoder.is_srgb();
    }

    // True for an HDR (BC6H) source, which only transcodes to HDR formats (BC6H, ASTC HDR 4x4, RGB_HALF, RGBA_HALF, RGB_9E5).
    bool isHDR()
    {
        assert(m_magic == DDS_MAGIC);
        if ((m_magic != DDS_MAGIC) || (!m_is_valid))
            return false;
        return m_transcoder.is_hdr();
    }

    // The format physically contained in the DDS, expressed as a transcoder_texture_format
    // (e.g. cTFBC7_RGBA). This is what a passthrough transcode emits. Returns cTFTotalTextureFormats if invalid/closed.
    uint32_t getFormat()
    {
        assert(m_magic == DDS_MAGIC);
        if ((m_magic != DDS_MAGIC) || (!m_is_valid))
            return (uint32_t)transcoder_texture_format::cTFTotalTextureFormats;
        return (uint32_t)m_transcoder.get_format();
    }

    // The EXACT physical format stored in the file (a basist::dds_format value). More specific than
    // getFormat()/getSourceKind() -- distinguishes A8R8G8B8 vs X8R8G8B8, R5G6B5 vs A1R5G5B5, etc.
    uint32_t getDDSFormat()
    {
        assert(m_magic == DDS_MAGIC);
        if ((m_magic != DDS_MAGIC) || (!m_is_valid))
            return (uint32_t)basist::dds_format::cInvalid;
        return (uint32_t)m_transcoder.get_dds_format();
    }

    // What's physically stored in the file (a dds_transcoder::source_kind value: compressed block kind
    // or generic uncompressed).
    uint32_t getSourceKind()
    {
        assert(m_magic == DDS_MAGIC);
        if ((m_magic != DDS_MAGIC) || (!m_is_valid))
            return (uint32_t)basist::dds_transcoder::source_kind::cInvalid;
        return (uint32_t)m_transcoder.get_source_kind();
    }

    // True if this DDS's contents can be transcoded to format (a transcoder_texture_format).
    bool isTranscodeFormatSupported(uint32_t format)
    {
        assert(m_magic == DDS_MAGIC);
        if ((m_magic != DDS_MAGIC) || (!m_is_valid))
            return false;
        if (format >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
            return false;
        return m_transcoder.is_transcode_format_supported(static_cast<transcoder_texture_format>(format));
    }

    ktx2_image_level_info getImageLevelInfo(uint32_t level_index, uint32_t layer_index, uint32_t face_index)
    {
        ktx2_image_level_info info;
        memset(&info, 0, sizeof(info));

        assert(m_magic == DDS_MAGIC);
        if ((m_magic != DDS_MAGIC) || (!m_is_valid))
            return info;

        if (!m_transcoder.get_image_level_info(info, level_index, layer_index, face_index))
        {
            assert(0);
            return info;
        }

        return info;
    }

    // format is transcoder_texture_format
    uint32_t getImageTranscodedSizeInBytes(uint32_t level_index, uint32_t layer_index, uint32_t face_index, uint32_t format)
    {
        assert(m_magic == DDS_MAGIC);
        if ((m_magic != DDS_MAGIC) || (!m_is_valid))
            return 0;

        if (format >= (int)transcoder_texture_format::cTFTotalTextureFormats)
        {
            assert(0);
            return 0;
        }

        const transcoder_texture_format tex_format = static_cast<transcoder_texture_format>(format);

        ktx2_image_level_info info;
        if (!m_transcoder.get_image_level_info(info, level_index, layer_index, face_index))
        {
            assert(0);
            return 0;
        }

        // Returns 0 (failure) if the size doesn't fit into 32 bits.
        if (!transcoded_image_size_fits_u32(tex_format, info.m_orig_width, info.m_orig_height))
            return 0;

        return basis_compute_transcoded_image_size_in_bytes(tex_format, info.m_orig_width, info.m_orig_height);
    }

    // Must be called before transcodeImage() can be called. For DDS there are no global tables to
    // unpack, so this just verifies init() succeeded. Safe to call repeatedly.
    uint32_t startTranscoding()
    {
        assert(m_magic == DDS_MAGIC);
        if ((m_magic != DDS_MAGIC) || (!m_is_valid))
            return 0;

        return m_transcoder.start_transcoding();
    }

    // Here for parity with KTX2File; prefer transcodeImageWithFlags().
    // get_alpha_for_opaque_formats defaults to false. channel0/channel1 (optional in JS: pass both or neither): Source channels (0-3 = R,G,B,A) for BC4/EAC R11 (channel0) and BC5/EAC RG11 (both). -1 = auto (the default): BC4/R11 R; BC5/RG11 R,G.
    // format is transcoder_texture_format
    uint32_t transcodeImage(const emscripten::val& dst, uint32_t level_index, uint32_t layer_index, uint32_t face_index, uint32_t format, uint32_t get_alpha_for_opaque_formats, int channel0, int channel1)
    {
        assert(m_magic == DDS_MAGIC);
        if ((m_magic != DDS_MAGIC) || (!m_is_valid))
            return 0;

        if (format >= (int)transcoder_texture_format::cTFTotalTextureFormats)
            return 0;

        const transcoder_texture_format transcoder_format = static_cast<transcoder_texture_format>(format);

        ktx2_image_level_info info;
        if (!m_transcoder.get_image_level_info(info, level_index, layer_index, face_index))
            return 0;

        uint32_t orig_width = info.m_orig_width, orig_height = info.m_orig_height;

        basisu::vector<uint8_t> dst_data;

        uint32_t flags = get_alpha_for_opaque_formats ? cDecodeFlagsTranscodeAlphaDataToOpaqueFormats : 0;

        const uint32_t transcoded_size_in_bytes = getImageTranscodedSizeInBytes(level_index, layer_index, face_index, format);

        // 0 if the level is invalid or its transcoded size doesn't fit into 32 bits.
        if (!transcoded_size_in_bytes)
            return 0;

        // Validate the caller's destination before doing any work (see js_is_uint8array()).
        if (!js_is_uint8array(dst, transcoded_size_in_bytes))
            return 0;

        if (!dst_data.try_resize(transcoded_size_in_bytes))
            return 0;

        uint32_t status;

        if (basis_transcoder_format_is_uncompressed(transcoder_format))
        {
            // dds_transcoder::transcode_image_level() has no trailing ktx2_transcoder_state* (DDS has no per-thread state).
            status = m_transcoder.transcode_image_level(
                level_index, layer_index, face_index,
                dst_data.data(), orig_width * orig_height,
                transcoder_format,
                flags,
                orig_width,
                orig_height,
                channel0, channel1);
        }
        else
        {
            const uint32_t bytes_per_block = basis_get_bytes_per_block_or_pixel(transcoder_format);

            status = m_transcoder.transcode_image_level(
                level_index, layer_index, face_index,
                dst_data.data(), dst_data.size() / bytes_per_block,
                transcoder_format,
                flags,
                0,
                0,
                channel0, channel1);
        }

        // Fails cleanly if dst was detached after it was validated (e.g. a view onto the non-shared WASM heap, detached by memory growth).
        if (!copy_to_jsbuffer(dst, dst_data))
            return 0;

        return status;
    }

    // like transcodeImage(), but takes an explicit cDecodeFlags* bitmask.
    // format is transcoder_texture_format
    uint32_t transcodeImageWithFlags(const emscripten::val& dst, uint32_t level_index, uint32_t layer_index, uint32_t face_index, uint32_t format, uint32_t flags, int channel0, int channel1)
    {
        assert(m_magic == DDS_MAGIC);
        if ((m_magic != DDS_MAGIC) || (!m_is_valid))
            return 0;

        if (format >= (int)transcoder_texture_format::cTFTotalTextureFormats)
            return 0;

        const transcoder_texture_format transcoder_format = static_cast<transcoder_texture_format>(format);

        ktx2_image_level_info info;
        if (!m_transcoder.get_image_level_info(info, level_index, layer_index, face_index))
            return 0;

        uint32_t orig_width = info.m_orig_width, orig_height = info.m_orig_height;

        basisu::vector<uint8_t> dst_data;

        const uint32_t transcoded_size_in_bytes = getImageTranscodedSizeInBytes(level_index, layer_index, face_index, format);

        // 0 if the level is invalid or its transcoded size doesn't fit into 32 bits.
        if (!transcoded_size_in_bytes)
            return 0;

        // Validate the caller's destination before doing any work (see js_is_uint8array()).
        if (!js_is_uint8array(dst, transcoded_size_in_bytes))
            return 0;

        if (!dst_data.try_resize(transcoded_size_in_bytes))
            return 0;

#if BASISU_JS_JOB_POOL
        transcoder_job_pool* pJob_pool = nullptr;
#endif
        if (flags & cDecodeFlagsAllowJobPool)
        {
#if BASISU_JS_JOB_POOL
            if (g_pGlobal_job_pool_adapter)
                pJob_pool = g_pGlobal_job_pool_adapter;
            else
#endif
            {
                printf("ERROR: DDSFile.transcodeImageWithFlags(): cDecodeFlagsAllowJobPool requires a global job pool (see initializeBasisMT()/setGlobalJobPoolThreads()). Transcoding single threaded.\n");
                flags &= ~(uint32_t)cDecodeFlagsAllowJobPool;
            }
        }

        uint32_t status;

        // The job pool scopes end with this block, BEFORE the JS copy-out below (defensive: the copy-out can't throw, but keep JS calls out of the scopes).
        {
#if BASISU_JS_JOB_POOL
            // Declaration order: the transcoder's global job pool is cleared first, then the in-use scope waits (backstop) and clears the in-use flag.
            global_job_pool_use_scope pool_use_scope(pJob_pool != nullptr);
            transcoder_job_pool_scope pool_scope(pJob_pool);
#endif

            if (basis_transcoder_format_is_uncompressed(transcoder_format))
            {
                status = m_transcoder.transcode_image_level(
                    level_index, layer_index, face_index,
                    dst_data.data(), orig_width * orig_height,
                    transcoder_format,
                    flags,
                    orig_width,
                    orig_height,
                    channel0, channel1);
            }
            else
            {
                const uint32_t bytes_per_block = basis_get_bytes_per_block_or_pixel(transcoder_format);

                status = m_transcoder.transcode_image_level(
                    level_index, layer_index, face_index,
                    dst_data.data(), dst_data.size() / bytes_per_block,
                    transcoder_format,
                    flags,
                    0,
                    0,
                    channel0, channel1);
            }
        }

        // Fails cleanly if dst was detached after it was validated (e.g. a view onto the non-shared WASM heap, detached by memory growth).
        if (!copy_to_jsbuffer(dst, dst_data))
            return 0;

        return status;
    }

#if BASISU_SUPPORT_ENCODING
    // Human-readable name for a basist::dds_format value. Encoder build only:
    // basisu::get_dds_format_string() lives in the encoder library (basisu_gpu_texture.cpp), which the
    // transcoder-only build (basis_transcoder.js) does not link. Transcoder-only callers can map the
    // dds_format enum to a name in JS instead.
    std::string getDDSFormatString(uint32_t format)
    {
        assert(m_magic == DDS_MAGIC);
        if (m_magic != DDS_MAGIC)
            return std::string("");
        if (format >= (uint32_t)basist::dds_format::cTotalDDSFormats)
            return std::string("?");
        return std::string(basisu::get_dds_format_string(static_cast<basist::dds_format>(format)));
    }
#endif // BASISU_SUPPORT_ENCODING
};

// Image input: ImageFile, a wrapper around basist::image_transcoder (decodes a JPEG/PNG/WebP/JPEG XL/QOI/TGA/BMP/GIF file, or takes raw RGBA pixels,
// and encodes it with the real-time encoders). The JS API is registered in EVERY build. The image API itself is compiled in by default
// (BASISD_SUPPORT_IMAGE_INPUT; webgl CMake BASISU_IMAGE_INPUT, ON): ImageFile.fromRGBA32() always works, and files need a decoder
// (BASISU_IMAGE_DECODER_WUFFS / _LIBJPEG / _LIBJXL, Wuffs on by default, the others off; see isImageInputSupported()). With BASISU_IMAGE_INPUT=OFF ImageFile is a
// stub: transcoderSupportsImageInput() and isImageInputSupported() return false, the constructor does nothing, isValid() is false, every getter
// returns 0/false (getSwizzledHasAlpha() too), transcodeImageWithFlags() and transcodeMipChain() return 0 without touching dst, and
// getMipChainInfo() returns null.
#if BASISD_SUPPORT_IMAGE_INPUT
typedef basist::image_format js_image_format;
typedef basist::jpeg_decoder js_jpeg_decoder;
typedef basist::libjpeg_decode_method js_libjpeg_decode_method;
typedef basist::image_mip_fixup js_image_mip_fixup;
typedef basist::image_mip_filter js_image_mip_filter;
static const uint32_t JS_IMAGE_DECODER_ARG_TOTAL = basist::cImageJPEGDecoderArgTotal;	// valid jpeg_decoder arguments: [0, this)
#else
// The library declares these only with BASISD_SUPPORT_IMAGE_INPUT: local mirrors (same names and values) so the JS enums exist in every build.
enum class js_image_format { cInvalid, cJPEG, cPNG, cWebP, cJXL, cRGBA32 = 5, cQOI = 6, cTGA = 7, cBMP = 8, cGIF = 9 };
enum class js_jpeg_decoder { cAuto, cWuffs, cLibJPEG, cLibJXL, cNone };
enum class js_libjpeg_decode_method { cAuto, cStreaming, cGroups };
enum class js_image_mip_fixup { cNone, cNormalizeXYZ };
enum class js_image_mip_filter { cBox, cCR4 };
static const uint32_t JS_IMAGE_DECODER_ARG_TOTAL = (uint32_t)js_jpeg_decoder::cLibJXL + 1;
#endif
// The same, for the mode both image APIs use (the library declares it if either is compiled in) and the HDR image API's own enum.
#if BASISD_SUPPORT_IMAGE_INPUT || BASISD_SUPPORT_HDR_IMAGE_INPUT
typedef basist::image_mip0_div4_mode js_image_mip0_div4_mode;
#else
enum class js_image_mip0_div4_mode { cNone, cReplicate, cPointResample };
#endif
#if BASISD_SUPPORT_HDR_IMAGE_INPUT
typedef basist::hdr_image_pixel_type js_hdr_image_pixel_type;
#else
enum class js_hdr_image_pixel_type { cFloat32, cHalf };
#endif
// The mip chain constants (basist::cImageMaxMipLevels, cImageMipSRGBMask*), in every build.
static const int JS_IMAGE_MAX_MIP_LEVELS = 16, JS_IMAGE_MIP_SRGB_MASK_NONE = 0, JS_IMAGE_MIP_SRGB_MASK_RGB = 7, JS_IMAGE_MIP_SRGB_MASK_RGBA = 15;
// The largest JPEG XL width/height ImageFile accepts (basisu_transcoder.h's BASISU_IMAGE_TRANSCODER_MAX_JXL_DIMENSION, 8192 by default; larger
// files fail to open); 0 without JPEG XL support.
#if BASISD_SUPPORT_IMAGE_DECODER_LIBJXL
static const int JS_IMAGE_MAX_JXL_DIMENSION = (int)(BASISU_IMAGE_TRANSCODER_MAX_JXL_DIMENSION);
#else
static const int JS_IMAGE_MAX_JXL_DIMENSION = 0;
#endif
#if BASISD_SUPPORT_IMAGE_INPUT || BASISD_SUPPORT_HDR_IMAGE_INPUT
static_assert(JS_IMAGE_MAX_MIP_LEVELS == (int)basist::cImageMaxMipLevels, "cImageMaxMipLevels mismatch");
#endif
#if BASISD_SUPPORT_IMAGE_INPUT
static_assert((JS_IMAGE_MIP_SRGB_MASK_NONE == (int)basist::cImageMipSRGBMaskNone) &&
    (JS_IMAGE_MIP_SRGB_MASK_RGB == (int)basist::cImageMipSRGBMaskRGB) && (JS_IMAGE_MIP_SRGB_MASK_RGBA == (int)basist::cImageMipSRGBMaskRGBA), "mip constant mismatch");
#endif

// ImageFile swizzle values besides the source channels 0-3 (basist::cImageSwizzleDefault/Zero/One). JS: the module constants cImageSwizzleDefault
// (-1, "this output channel's default source"), cImageSwizzleZero (4, the constant 0) and cImageSwizzleOne (5, the constant 255).
static const int JS_IMAGE_SWIZZLE_DEFAULT = -1, JS_IMAGE_SWIZZLE_ZERO = 4, JS_IMAGE_SWIZZLE_ONE = 5;
#if BASISD_SUPPORT_IMAGE_INPUT
static_assert(JS_IMAGE_SWIZZLE_DEFAULT == (int)basist::cImageSwizzleDefault, "cImageSwizzleDefault mismatch");
static_assert(JS_IMAGE_SWIZZLE_ZERO == (int)basist::cImageSwizzleZero, "cImageSwizzleZero mismatch");
static_assert(JS_IMAGE_SWIZZLE_ONE == (int)basist::cImageSwizzleOne, "cImageSwizzleOne mismatch");
#endif

// True if every swizzle value is in [cImageSwizzleDefault, cImageSwizzleOne] (-1, a source channel 0-3, or the constants 4/5). Checked by the wrapper
// first, so an out-of-range value returns 0/false without reaching the library (whose Debug builds assert on caller errors).
static bool js_swizzle_valid(int sR, int sG, int sB, int sA)
{
    const int s[4] = { sR, sG, sB, sA };
    for (int i = 0; i < 4; i++)
        if ((s[i] < JS_IMAGE_SWIZZLE_DEFAULT) || (s[i] > JS_IMAGE_SWIZZLE_ONE))
            return false;
    return true;
}

// True if the image API is compiled in (ImageFile.fromRGBA32() works; files: isImageInputSupported()). False = stub build.
static bool transcoder_supports_image_input()
{
    return BASISD_SUPPORT_IMAGE_INPUT != 0;
}

// Which libjpeg the module was built with: "libjpeg-turbo <version>" or "libjpeg <major>.<minor>"; "" if none (always "" in stub builds).
static std::string get_image_libjpeg_version_wrapper()
{
    return std::string(basist::get_image_libjpeg_version());
}

// Which libjxl the module was built with: "libjxl <major>.<minor>.<patch>"; "" if none (always "" in stub builds).
static std::string get_image_libjxl_version_wrapper()
{
    return std::string(basist::get_image_libjxl_version());
}

#if BASISD_SUPPORT_IMAGE_INPUT
// True if format is an image_format value that names a file format (what ImageFile's constructor takes). Listed one by one: 5 (cRGBA32, raw
// pixels) and unknown values are not file formats.
static bool js_is_image_file_format(uint32_t format)
{
    switch (format)
    {
    case (uint32_t)js_image_format::cJPEG:
    case (uint32_t)js_image_format::cPNG:
    case (uint32_t)js_image_format::cWebP:
    case (uint32_t)js_image_format::cJXL:
    case (uint32_t)js_image_format::cQOI:
    case (uint32_t)js_image_format::cTGA:
    case (uint32_t)js_image_format::cBMP:
    case (uint32_t)js_image_format::cGIF:
        return true;
    default:
        break;
    }
    return false;
}
#endif

// True if format (an image_format value), with decoder (a jpeg_decoder value; only used for JPEG, ignored for JPEG XL and cRGBA32), is compiled into
// this build. cRGBA32 (raw pixels for ImageFile.fromRGBA32()): true exactly when the image API is compiled in. Files: their decoder must be compiled
// in. False for anything else (an unknown format, or decoder out of range: cNone isn't an argument), checked here so it never reaches the library.
static bool is_image_input_supported_wrapper(uint32_t format, uint32_t decoder)
{
#if BASISD_SUPPORT_IMAGE_INPUT
    if (decoder >= JS_IMAGE_DECODER_ARG_TOTAL)
        return false;
    if (format == (uint32_t)js_image_format::cRGBA32)
        return true;
    if (!js_is_image_file_format(format))
        return false;
    return basist::is_image_input_supported(static_cast<js_image_format>(format), static_cast<js_jpeg_decoder>(decoder));
#else
    (void)format;
    (void)decoder;
    return false;
#endif
}

#if BASISD_SUPPORT_IMAGE_INPUT || BASISD_SUPPORT_HDR_IMAGE_INPUT
// Opt-in multithreaded transcoding (cDecodeFlagsAllowJobPool) for one ImageFile/HDRImage transcode, on the global job pool (see
// initializeBasisMT()/setGlobalJobPoolThreads()). The output bytes don't depend on the thread count. Without a global job pool: prints an error and clears
// the flag (serial).
class js_image_job_pool_scope
{
    BASISU_NO_EQUALS_OR_COPY_CONSTRUCT(js_image_job_pool_scope);

public:
    js_image_job_pool_scope(uint32_t& flags, const char* pWho)
#if BASISU_JS_JOB_POOL
        : m_use_scope((flags & cDecodeFlagsAllowJobPool) && g_pGlobal_job_pool_adapter),
          m_pool_scope((flags & cDecodeFlagsAllowJobPool) ? g_pGlobal_job_pool_adapter : nullptr)
#endif
    {
#if BASISU_JS_JOB_POOL
        if (g_pGlobal_job_pool_adapter)
            return;
#endif
        if (flags & cDecodeFlagsAllowJobPool)
        {
            printf("ERROR: %s: cDecodeFlagsAllowJobPool requires a global job pool (see initializeBasisMT()/setGlobalJobPoolThreads()). Transcoding single threaded.\n", pWho);
            flags &= ~(uint32_t)cDecodeFlagsAllowJobPool;
        }
    }

private:
#if BASISU_JS_JOB_POOL
    // Declaration order: the transcoder's global job pool is cleared first, then the in-use scope waits (backstop) and clears the in-use flag.
    global_job_pool_use_scope m_use_scope;
    transcoder_job_pool_scope m_pool_scope;
#endif
};

// ImageFile/HDRImage.getMipChainInfo()'s result object.
static emscripten::val js_mip_chain_info_to_val(const basist::image_mip_chain_info& info)
{
    emscripten::val levels = emscripten::val::array();
    for (uint32_t k = 0; k < info.m_total_levels; k++)
    {
        const basist::image_mip_level_info& l = info.m_levels[k];
        emscripten::val lv = emscripten::val::object();
        lv.set("width", l.m_width);
        lv.set("height", l.m_height);
        lv.set("numBlocksX", l.m_num_blocks_x);
        lv.set("numBlocksY", l.m_num_blocks_y);
        lv.set("sizeInBlocksOrPixels", l.m_size_in_blocks_or_pixels);
        lv.set("sizeInBytes", l.m_size_in_bytes);
        levels.set(k, lv);
    }
    emscripten::val res = emscripten::val::object();
    res.set("numLevels", info.m_total_levels);
    res.set("totalSizeInBytes", (double)info.m_total_size_in_bytes);
    res.set("levels", levels);
    return res;
}

// ImageFile/HDRImage.transcodeMipChain() once params are parsed into p (info: its get_mip_chain_info() result). See image_file::transcodeMipChain().
template <typename transcoder_type, typename params_type>
static uint32_t js_transcode_mip_chain(const transcoder_type& transcoder, params_type& p, const basist::image_mip_chain_info& info,
    const emscripten::val& dsts, const emscripten::val& rowPitches, const char* pWho)
{
    // Row pitches: the library's rules (basist::image_mip_level_dst), checked here so its caller-error asserts are never reached. The chain is
    // transcoded tight, then each row is copied to its pitched place (byte-identical to the library's pitched write; padding untouched).
    uint32_t pitches[basist::cImageMaxMipLevels];
    if (!js_basisu_mip_pitches(rowPitches.as_handle(), (double)info.m_total_levels, pitches))
        return 0;
    const bool uncompressed = basist::basis_transcoder_format_is_uncompressed(p.m_fmt);
    const bool pvrtc1 = (p.m_fmt == transcoder_texture_format::cTFPVRTC1_4_RGB) || (p.m_fmt == transcoder_texture_format::cTFPVRTC1_4_RGBA);
    const uint32_t bpb = basist::basis_get_bytes_per_block_or_pixel(p.m_fmt);
    const uint32_t max_pitch = uncompressed ? (2U * basist::BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION) : ((2U * basist::BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION) / 4U);
    double sizes[basist::cImageMaxMipLevels], row_bytes[basist::cImageMaxMipLevels], rows[basist::cImageMaxMipLevels], pitch_bytes[basist::cImageMaxMipLevels];
    for (uint32_t k = 0; k < info.m_total_levels; k++)
    {
        const basist::image_mip_level_info& l = info.m_levels[k];
        const uint32_t row_units = uncompressed ? l.m_width : l.m_num_blocks_x, num_rows = uncompressed ? l.m_height : l.m_num_blocks_y;
        const uint32_t pitch = pitches[k];
        if (pitch && (pitch != row_units))
        {
            if ((pitch < row_units) || (pitch > max_pitch) || pvrtc1)
                return 0;
            row_bytes[k] = (double)row_units * bpb;
            rows[k] = (double)num_rows;
            pitch_bytes[k] = (double)pitch * bpb;
            sizes[k] = (rows[k] - 1.0) * pitch_bytes[k] + row_bytes[k];	// exact (< 2^53)
        }
        else
        {
            // Tight (PVRTC1's small levels hold the 2x2 block minimum): one copy of the whole level.
            row_bytes[k] = (double)l.m_size_in_bytes;
            rows[k] = 1.0;
            pitch_bytes[k] = row_bytes[k];
            sizes[k] = row_bytes[k];
        }
    }
    if (!js_basisu_mip_dsts_ok(dsts.as_handle(), (double)info.m_total_levels, sizes))
        return 0;

    basisu::vector<basisu::vector<uint8_t>> data(info.m_total_levels);
    basisu::vector<basist::image_mip_level_dst> levels(info.m_total_levels);
    for (uint32_t k = 0; k < info.m_total_levels; k++)
    {
        if (!data[k].try_resize(info.m_levels[k].m_size_in_bytes))
            return 0;
        levels[k].m_pData = data[k].data();
        levels[k].m_size_in_blocks_or_pixels = info.m_levels[k].m_size_in_blocks_or_pixels;
    }

    bool status;
    // The job pool scope ends with this block, BEFORE the JS copy-out below (keep JS calls out of it).
    {
        js_image_job_pool_scope pool_scope(p.m_decode_flags, pWho);
        status = transcoder.transcode_mip_chain(p, levels.data(), info.m_total_levels);
    }
    if (!status)
        return 0;

    for (uint32_t k = 0; k < info.m_total_levels; k++)
        if (!js_basisu_mip_copy_level(dsts.as_handle(), (double)k, data[k].data(), row_bytes[k], rows[k], pitch_bytes[k]))
            return 0;
    return 1;
}
#endif // BASISD_SUPPORT_IMAGE_INPUT || BASISD_SUPPORT_HDR_IMAGE_INPUT

struct image_file
{
    int m_magic = 0;
#if BASISD_SUPPORT_IMAGE_INPUT
    basist::image_transcoder m_transcoder;
    basisu::vector<uint8_t> m_file;     // image_transcoder borrows this (the file, or fromRGBA32()'s pixels): it lives until close() or destruction
    bool m_is_valid = false;
#endif

    image_file() { }    // fromRGBA32() only

    // format: an image_format value (stated by the caller, never detected; cRGBA32 isn't a file format: isValid() false, use ImageFile.fromRGBA32()).
    // decoder: a jpeg_decoder value (JPEG only; cAuto picks libjpeg if compiled in, else Wuffs; ignored for JPEG XL). A JPEG XL image larger than JS_IMAGE_MAX_JXL_DIMENSION (cImageMaxJXLDimension) on either side fails here (isValid() false), as does
    // a CMYK one. An HDR JPEG XL image opens (isHDR() true) but can't be transcoded yet (isTranscodeFormatSupported() is false for every format).
    image_file(const emscripten::val& jsBuffer, uint32_t format, uint32_t decoder)
    {
#if BASISD_SUPPORT_IMAGE_INPUT
        if (!g_basis_initialized_flag)
        {
#if BASISU_DEBUG_PRINTF
            printf("image_file::image_file: Must call basis_init() first!\n");
#endif
            assert(0);
            return;
        }

        m_magic = IMAGE_MAGIC;

        // Unknown enum values (and anything that isn't a file format, cRGBA32 included: use fromRGBA32()) are refused here, so they never reach the library as a caller error.
        if ((!js_is_image_file_format(format)) || (decoder >= JS_IMAGE_DECODER_ARG_TOTAL))
            return;

        // Copy the caller's file data. Fails cleanly (never throws) if jsBuffer isn't a non-empty Uint8Array.
        if (!copy_from_jsbuffer(jsBuffer, m_file))
        {
            m_file.clear();
            return;
        }

        // A bad or unsupported file, or a decoder that isn't compiled in, is an expected runtime condition: no assert.
        if (!m_transcoder.init(m_file.data(), (uint32_t)m_file.size(), static_cast<js_image_format>(format), static_cast<js_jpeg_decoder>(decoder)))
        {
            m_transcoder.clear();
            m_file.clear();
            return;
        }

        m_is_valid = true;
#else
        (void)jsBuffer;
        (void)format;
        (void)decoder;
        m_magic = IMAGE_MAGIC;
#endif
    }

    // ImageFile.fromRGBA32(pixels, width, height[, srgb]): raw 8-bit RGBA pixels (R,G,B,A per pixel, tightly packed, straight alpha) instead of a
    // file (basist::image_transcoder::init_rgba32()). Always returns a new ImageFile (call .delete()); isValid() is false (and nothing is read) unless
    // pixels is a Uint8Array/Uint8ClampedArray/Int8Array of exactly width * height * 4 bytes, width and height are integer numbers in [1, 16384], and
    // srgb (default true; undefined means the default) is a boolean. The pixels are COPIED into the module heap, so the caller's array may change or go away afterwards. Then it
    // works like any ImageFile (every format, swizzle, yFlip, the mip chain, threads): getFormat() is image_format.cRGBA32, getDecoder()
    // jpeg_decoder.cNone, getNumComps() 4, isSRGB() the srgb argument (only reported), getHasAlpha() EXACT (any alpha below 255).
    static image_file* from_rgba32(const emscripten::val& pixels, const emscripten::val& width, const emscripten::val& height, const emscripten::val& srgb, bool has_srgb)
    {
        image_file* p = new image_file();
#if BASISD_SUPPORT_IMAGE_INPUT
        if (!g_basis_initialized_flag)
        {
#if BASISU_DEBUG_PRINTF
            printf("ImageFile.fromRGBA32: Must call basis_init() first!\n");
#endif
            assert(0);
            return p;
        }
        p->m_magic = IMAGE_MAGIC;

        static_assert(basist::BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION == 16384, "js_basisu_rgba32_args() checks [1, 16384]");
        int args[3] = { 0, 0, 1 };
        if (!js_basisu_rgba32_args(width.as_handle(), height.as_handle(), srgb.as_handle(), has_srgb ? 1 : 0, args))
            return p;
        const uint32_t w = (uint32_t)args[0], h = (uint32_t)args[1];

        size_t len = 0;
        if ((!js_get_uint8array_len(pixels, len)) || ((uint64_t)len != (uint64_t)w * h * 4))
            return p;
        if (!copy_from_jsbuffer(pixels, p->m_file))
        {
            p->m_file.clear();
            return p;
        }
        if (!p->m_transcoder.init_rgba32(p->m_file.data(), w, h, 0, args[2] != 0))
        {
            p->m_transcoder.clear();
            p->m_file.clear();
            return p;
        }
        p->m_is_valid = true;
#else
        (void)pixels;
        (void)width;
        (void)height;
        (void)srgb;
        (void)has_srgb;
        p->m_magic = IMAGE_MAGIC;
#endif
        return p;
    }

    bool isValid()
    {
        assert(m_magic == IMAGE_MAGIC);
        if (m_magic != IMAGE_MAGIC)
            return false;
#if BASISD_SUPPORT_IMAGE_INPUT
        return m_is_valid && m_transcoder.is_valid();
#else
        return false;
#endif
    }

    // Frees the copied file data (call .delete() afterwards, as for KTX2File/DDSFile).
    void close()
    {
        assert(m_magic == IMAGE_MAGIC);
        if (m_magic != IMAGE_MAGIC)
            return;
#if BASISD_SUPPORT_IMAGE_INPUT
        m_transcoder.clear();   // first: it borrows m_file
        m_file.clear();
        m_is_valid = false;
#endif
    }

    uint32_t getWidth()
    {
        assert(m_magic == IMAGE_MAGIC);
        if (m_magic != IMAGE_MAGIC)
            return 0;
#if BASISD_SUPPORT_IMAGE_INPUT
        return m_is_valid ? m_transcoder.get_width() : 0;
#else
        return 0;
#endif
    }

    uint32_t getHeight()
    {
        assert(m_magic == IMAGE_MAGIC);
        if (m_magic != IMAGE_MAGIC)
            return 0;
#if BASISD_SUPPORT_IMAGE_INPUT
        return m_is_valid ? m_transcoder.get_height() : 0;
#else
        return 0;
#endif
    }

    // 1 = gray, 2 = gray + alpha, 3 = RGB, 4 = RGBA (the decoder's report).
    uint32_t getNumComps()
    {
        assert(m_magic == IMAGE_MAGIC);
        if (m_magic != IMAGE_MAGIC)
            return 0;
#if BASISD_SUPPORT_IMAGE_INPUT
        return m_is_valid ? m_transcoder.get_info().m_num_comps : 0;
#else
        return 0;
#endif
    }

    // The FILE's alpha. Conservative: the decoder's report, not a scan of the pixels (fromRGBA32(): exact, any alpha below 255). For the swizzled image use getSwizzledHasAlpha().
    bool getHasAlpha()
    {
        assert(m_magic == IMAGE_MAGIC);
        if (m_magic != IMAGE_MAGIC)
            return false;
#if BASISD_SUPPORT_IMAGE_INPUT
        return m_is_valid && (m_transcoder.get_has_alpha() != 0);
#else
        return false;
#endif
    }

    bool isSRGB()
    {
        assert(m_magic == IMAGE_MAGIC);
        if (m_magic != IMAGE_MAGIC)
            return false;
#if BASISD_SUPPORT_IMAGE_INPUT
        return m_is_valid && m_transcoder.is_srgb();
#else
        return false;
#endif
    }

    // An image_format value (cInvalid if not valid).
    uint32_t getFormat()
    {
        assert(m_magic == IMAGE_MAGIC);
        if (m_magic != IMAGE_MAGIC)
            return 0;
#if BASISD_SUPPORT_IMAGE_INPUT
        return m_is_valid ? (uint32_t)m_transcoder.get_info().m_format : 0;
#else
        return 0;
#endif
    }

    // True for an HDR JPEG XL image (basist::image_info::m_is_hdr): it opens, but no format is supported yet (isTranscodeFormatSupported() false, so
    // every transcode returns 0 and getMipChainInfo() null). False otherwise (and for every JPEG, PNG and WebP).
    bool isHDR()
    {
        assert(m_magic == IMAGE_MAGIC);
        if (m_magic != IMAGE_MAGIC)
            return false;
#if BASISD_SUPPORT_IMAGE_INPUT
        return m_is_valid && m_transcoder.get_info().m_is_hdr;
#else
        return false;
#endif
    }

    // True if the decoded alpha is premultiplied (a JPEG XL file that says so: its pixels are passed through as stored). False otherwise.
    bool isAlphaPremultiplied()
    {
        assert(m_magic == IMAGE_MAGIC);
        if (m_magic != IMAGE_MAGIC)
            return false;
#if BASISD_SUPPORT_IMAGE_INPUT
        return m_is_valid && m_transcoder.is_alpha_premultiplied();
#else
        return false;
#endif
    }

    // The jpeg_decoder value of the decoder that read the header (cWuffs, cLibJPEG or cLibJXL; cNone for fromRGBA32(); cAuto if not valid).
    uint32_t getDecoder()
    {
        assert(m_magic == IMAGE_MAGIC);
        if (m_magic != IMAGE_MAGIC)
            return 0;
#if BASISD_SUPPORT_IMAGE_INPUT
        return m_is_valid ? (uint32_t)m_transcoder.get_info().m_decoder : 0;
#else
        return 0;
#endif
    }

    // format is a transcoder_texture_format value.
    bool isTranscodeFormatSupported(uint32_t format)
    {
        assert(m_magic == IMAGE_MAGIC);
        if (m_magic != IMAGE_MAGIC)
            return false;
#if BASISD_SUPPORT_IMAGE_INPUT
        if ((!m_is_valid) || (format >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats))
            return false;
        return m_transcoder.is_transcode_format_supported(static_cast<transcoder_texture_format>(format));
#else
        (void)format;
        return false;
#endif
    }

    // format is a transcoder_texture_format value. 0 = failure (not valid, unsupported format, PVRTC1 at a non-power-of-2 size (which
    // transcodeImageWithFlags() refuses too), or the size doesn't fit in 32 bits).
    uint32_t getImageTranscodedSizeInBytes(uint32_t format)
    {
        assert(m_magic == IMAGE_MAGIC);
        if (m_magic != IMAGE_MAGIC)
            return 0;
#if BASISD_SUPPORT_IMAGE_INPUT
        if (!isTranscodeFormatSupported(format))
            return 0;
        if (((format == (uint32_t)transcoder_texture_format::cTFPVRTC1_4_RGB) || (format == (uint32_t)transcoder_texture_format::cTFPVRTC1_4_RGBA)) &&
            ((!basisu::is_pow2(m_transcoder.get_width())) || (!basisu::is_pow2(m_transcoder.get_height()))))
            return 0;
        // Returns 0 if the size doesn't fit in 32 bits.
        return basis_compute_transcoded_image_size_in_bytes(static_cast<transcoder_texture_format>(format), m_transcoder.get_width(), m_transcoder.get_height());
#else
        (void)format;
        return 0;
#endif
    }

    // For parity with KTX2File/DDSFile: there are no per-file tables, so this returns isValid().
    bool startTranscoding()
    {
        assert(m_magic == IMAGE_MAGIC);
        if (m_magic != IMAGE_MAGIC)
            return false;
#if BASISD_SUPPORT_IMAGE_INPUT
        return m_is_valid && m_transcoder.start_transcoding();
#else
        return false;
#endif
    }

    // Decodes the image and encodes it to format (a transcoder_texture_format value) into dst, a Uint8Array of at least getImageTranscodedSizeInBytes(format) bytes.
    // flags: basisu_decode_flags (HighQuality, NoFullETC2Encoder, BC7ExactOpaqueAlpha, AllowJobPool, TranscodeAlphaDataToOpaqueFormats; others are ignored).
    // swizzleR/G/B/A: the source channel (0-3 = R,G,B,A) each output channel R,G,B,A reads, a constant (cImageSwizzleZero = 4: 0,
    // cImageSwizzleOne = 5: 255; e.g. -1,-1,-1,5 forces opaque), or cImageSwizzleDefault (-1, the same as passing the slot's own index). The swizzle happens right after decoding (see basist::image_transcoder::transcode_image_level()): BC4/EAC R11 store the
    // swizzled R, BC5/EAC RG11 the swizzled R,G, alpha-to-opaque reads the swizzled A; slots a format doesn't store are ignored; A of an image
    // without alpha reads 255. A value outside [-1, 5] in any slot returns 0 (dst untouched) before the library is called.
    // The swizzle arguments are embind ints: JS numbers are converted as every other int argument of these wrappers (no checks with ASSERTIONS=0):
    // 4294967295 arrives as -1 (= default), 1.5 as 1, NaN/undefined as 0.
    // libjpeg_method: a libjpeg_decode_method value (ignored by the Wuffs and libjxl decoders; every method writes the same bytes).
    // y_flip: flips the image vertically right after the swizzle (see basist::image_transcoder::transcode_image_level()); an embind bool (JS truthiness).
    // yFlip decodes the whole image into memory first; libjpegMethod is then validated but not honored.
    // Returns 1 on success, 0 on failure. dst is written only on success (on failure it's untouched).
    uint32_t transcodeImageWithFlags(const emscripten::val& dst, uint32_t format, uint32_t flags, int swizzleR, int swizzleG, int swizzleB, int swizzleA, uint32_t libjpeg_method,
        bool y_flip)
    {
        assert(m_magic == IMAGE_MAGIC);
        if (m_magic != IMAGE_MAGIC)
            return 0;
#if BASISD_SUPPORT_IMAGE_INPUT
        if (!m_is_valid)
            return 0;

        if (libjpeg_method > (uint32_t)js_libjpeg_decode_method::cGroups)
            return 0;

        if (!js_swizzle_valid(swizzleR, swizzleG, swizzleB, swizzleA))
            return 0;

        // Also checks the format's range and that the transcoder supports it.
        const uint32_t transcoded_size_in_bytes = getImageTranscodedSizeInBytes(format);
        if (!transcoded_size_in_bytes)
            return 0;

        const transcoder_texture_format transcoder_format = static_cast<transcoder_texture_format>(format);

        // Validate the caller's destination before doing any work (see js_is_uint8array()).
        if (!js_is_uint8array(dst, transcoded_size_in_bytes))
            return 0;

        basisu::vector<uint8_t> dst_data;
        if (!dst_data.try_resize(transcoded_size_in_bytes))
            return 0;

        const uint32_t orig_width = m_transcoder.get_width(), orig_height = m_transcoder.get_height();

        bool status;

        // Threaded: Wuffs input encodes its blocks on the pool; libjpeg input uses it with both methods; libjxl also decodes on it.
        // The job pool scope ends with this block, BEFORE the JS copy-out below (keep JS calls out of it).
        {
            js_image_job_pool_scope pool_scope(flags, "ImageFile.transcodeImageWithFlags()");

            if (basis_transcoder_format_is_uncompressed(transcoder_format))
            {
                status = m_transcoder.transcode_image_level(
                    dst_data.data(), orig_width * orig_height,
                    transcoder_format,
                    flags,
                    orig_width,
                    orig_height,
                    swizzleR, swizzleG, swizzleB, swizzleA,
                    static_cast<js_libjpeg_decode_method>(libjpeg_method),
                    y_flip);
            }
            else
            {
                const uint32_t bytes_per_block = basis_get_bytes_per_block_or_pixel(transcoder_format);

                status = m_transcoder.transcode_image_level(
                    dst_data.data(), dst_data.size() / bytes_per_block,
                    transcoder_format,
                    flags,
                    0,
                    0,
                    swizzleR, swizzleG, swizzleB, swizzleA,
                    static_cast<js_libjpeg_decode_method>(libjpeg_method),
                    y_flip);
            }
        }

        // Unlike DDSFile: copy to dst only on success (after a mid-stream libjpeg failure the output is undefined; no partial output on error).
        if (!status)
            return 0;

        // Fails cleanly if dst was detached after it was validated (e.g. a view onto the non-shared WASM heap, detached by memory growth).
        if (!copy_to_jsbuffer(dst, dst_data))
            return 0;

        return 1;
#else
        (void)dst;
        (void)format;
        (void)flags;
        (void)swizzleR;
        (void)swizzleG;
        (void)swizzleB;
        (void)swizzleA;
        (void)libjpeg_method;
        (void)y_flip;
        return 0;
#endif
    }

    // Does the image swizzled by (swizzleR, swizzleG, swizzleB, swizzleA) have alpha (basist::image_transcoder::get_swizzled_has_alpha())? True if
    // its alpha comes from R, G or B, or is cImageSwizzleZero (all transparent); false for cImageSwizzleOne (opaque); from A (the default),
    // getHasAlpha(). The rule transcodeImageWithFlags()'s alpha-to-opaque flag uses.
    // Returns false also for an invalid call: the file isn't valid, or a value is outside [-1, 5] (checked here, before the library); stub builds: false.
    bool getSwizzledHasAlpha(int swizzleR, int swizzleG, int swizzleB, int swizzleA)
    {
        assert(m_magic == IMAGE_MAGIC);
        if (m_magic != IMAGE_MAGIC)
            return false;
#if BASISD_SUPPORT_IMAGE_INPUT
        if ((!m_is_valid) || (!js_swizzle_valid(swizzleR, swizzleG, swizzleB, swizzleA)))
            return false;
        return m_transcoder.get_swizzled_has_alpha(swizzleR, swizzleG, swizzleB, swizzleA);
#else
        (void)swizzleR;
        (void)swizzleG;
        (void)swizzleB;
        (void)swizzleA;
        return false;
#endif
    }

#if BASISD_SUPPORT_IMAGE_INPUT
    // The params object of getMipChainInfo()/transcodeMipChain() -> basist::image_mip_params, fully validated here (so the library's caller-error
    // asserts are never reached): see js_basisu_mip_params(). Every key is optional (the C++ defaults: format cTFRGBA32, flags 0, swizzle [-1,-1,-1,-1],
    // yFlip false, div4Mode 0, smallestDimension 1, maxLevels 0, srgbMask 7, fixup 0, filter 0). The format must be supported by this file.
    bool parse_mip_params(const emscripten::val& params, basist::image_mip_params& p)
    {
        p.clear();
        int v[13] = { (int)p.m_fmt, 0, -1, -1, -1, -1, 0, 0, 1, 0, (int)p.m_srgb_mask, 0, 0 };
        if (!js_basisu_mip_params(params.as_handle(), v, 0))
            return false;
        if (!isTranscodeFormatSupported((uint32_t)v[0]))
            return false;
        p.m_fmt = static_cast<transcoder_texture_format>(v[0]);
        p.m_decode_flags = (uint32_t)v[1];
        for (uint32_t i = 0; i < 4; i++)
            p.m_swizzle[i] = v[2 + i];
        p.m_y_flip = v[6] != 0;
        p.m_div4_mode = static_cast<basist::image_mip0_div4_mode>(v[7]);
        p.m_smallest_dimension = (uint32_t)v[8];
        p.m_max_levels = (uint32_t)v[9];
        p.m_srgb_mask = (uint32_t)v[10];
        p.m_fixup = static_cast<basist::image_mip_fixup>(v[11]);
        p.m_filter = static_cast<basist::image_mip_filter>(v[12]);
        return true;
    }
#endif

    // The mipmap chain ("3D API", basist::image_transcoder::get_mip_chain_info()). params: an object, every key optional: { format, flags, swizzle: [r, g, b, a],
    // yFlip, div4Mode (image_mip0_div4_mode value), smallestDimension (1-16384), maxLevels (0-16, 0 = no limit), srgbMask (0-15, cImageMipSRGBMask*),
    // fixup (image_mip_fixup value), filter (image_mip_filter value: cBox (default), cCR4) } (enum values as numbers, e.g.
    // Module.image_mip0_div4_mode.cReplicate.value). An unknown key, a wrong type or an
    // out-of-range value returns null. Returns null also if the file isn't valid, the format isn't supported, or PVRTC1 at a non-power-of-2 size; else
    // { numLevels, totalSizeInBytes, levels: [ { width, height, numBlocksX, numBlocksY, sizeInBlocksOrPixels, sizeInBytes }, ... ] }. No decode.
    emscripten::val getMipChainInfo(const emscripten::val& params)
    {
        assert(m_magic == IMAGE_MAGIC);
        if (m_magic != IMAGE_MAGIC)
            return emscripten::val::null();
#if BASISD_SUPPORT_IMAGE_INPUT
        basist::image_mip_params p;
        basist::image_mip_chain_info info;
        if ((!m_is_valid) || (!parse_mip_params(params, p)) || (!m_transcoder.get_mip_chain_info(p, info)))
            return emscripten::val::null();

        return js_mip_chain_info_to_val(info);
#else
        (void)params;
        return emscripten::val::null();
#endif
    }

    // Writes the whole chain (basist::image_transcoder::transcode_mip_chain(): one decode): dsts must be an Array of exactly numLevels Uint8Arrays
    // (or Uint8ClampedArray/Int8Array), dsts[k] at least levels[k].sizeInBytes long (getMipChainInfo(params) with the same params), with no two
    // written extents overlapping (the same array twice, or overlapping views of one ArrayBuffer, returns 0). Each gets exactly
    // its level's bytes (the rest is untouched). rowPitches (optional): an Array of numLevels row pitches, in blocks (pixels for uncompressed
    // formats) per row, 0 = tight, as basist::image_mip_level_dst: at least the row, at most 32768 pixels / 8192 blocks, PVRTC1 only 0 or the row;
    // dsts[k] must then hold (rows - 1) * pitch + row; the bytes between rows are untouched. Everything is validated first (in JS: a snapshot of
    // dsts, params and rowPitches is taken before this runs, see js_basisu_wrap_image_class()); the chain is transcoded into WASM memory and copied
    // out only on success. Returns 1, or 0 with no destination touched (unless a destination is a view of the WASM heap that the transcode's own
    // memory growth detached: then the copy-out fails partway). Memory: the chain's own size plus the library's working memory (see
    // basisu_transcoder.h) in the WASM heap.
    uint32_t transcodeMipChain(const emscripten::val& dsts, const emscripten::val& params, const emscripten::val& rowPitches)
    {
        assert(m_magic == IMAGE_MAGIC);
        if (m_magic != IMAGE_MAGIC)
            return 0;
#if BASISD_SUPPORT_IMAGE_INPUT
        basist::image_mip_params p;
        basist::image_mip_chain_info info;
        if ((!m_is_valid) || (!parse_mip_params(params, p)) || (!m_transcoder.get_mip_chain_info(p, info)))
            return 0;

        return js_transcode_mip_chain(m_transcoder, p, info, dsts, rowPitches, "ImageFile.transcodeMipChain()");
#else
        (void)dsts;
        (void)params;
        (void)rowPitches;
        return 0;
#endif
    }
};

// HDR image input: HDRImage, a wrapper around basist::hdr_image_transcoder (your own linear float or half-float RGB(A) pixels, encoded in real time to
// BC6H, ASTC HDR 4x4, RGB9E5, RGB16F or RGBA16F, optionally with a mip chain). No file formats: the page decodes its own. Registered in EVERY build. The API
// is compiled in by default (BASISD_SUPPORT_HDR_IMAGE_INPUT; webgl CMake BASISU_HDR_IMAGE_INPUT, ON), independently of ImageFile. With it OFF, HDRImage is a
// stub: transcoderSupportsHDRImageInput() returns false, fromFloat32()/fromHalf() return an object whose isValid() is false, getMaxValue() returns 0, and
// everything else returns 0/false/null.

// True if the HDR image API is compiled in. False = stub build.
static bool transcoder_supports_hdr_image_input()
{
    return BASISD_SUPPORT_HDR_IMAGE_INPUT != 0;
}

#if BASISD_SUPPORT_HDR_IMAGE_INPUT
// Gets integer argument v of HDRImage (undefined: def, or refused if def is -1), see js_basisu_u32_arg(). False if it's invalid. Never throws.
static bool js_get_u32_arg(const emscripten::val& v, uint32_t& res, double def = -1.0)
{
    const double d = js_basisu_u32_arg(v.as_handle(), def);
    if (!(d >= 0.0))
        return false;
    res = (uint32_t)d;
    return true;
}
#endif

struct hdr_image_file
{
    int m_magic = HDR_IMAGE_MAGIC;
#if BASISD_SUPPORT_HDR_IMAGE_INPUT
    basist::hdr_image_transcoder m_transcoder;
    basisu::vector<uint8_t> m_pixels;   // hdr_image_transcoder borrows this: it lives until close() or destruction
    bool m_is_valid = false;
#endif

    // HDRImage.fromFloat32/fromHalf(pixels, width, height, numComps[, rowPitch]). Always returns a new HDRImage (call .delete()); isValid() is false (and
    // nothing is copied) unless pixels is a Float32Array (is_half: a Uint16Array of half floats) of exactly rowPitch * height * numComps elements, width
    // and height are integers in [1, 16384], numComps is 3 (RGB) or 4 (RGBA; A is ignored), and rowPitch (in pixels; 0 or undefined: width) is at least
    // width. Also false if the copy doesn't fit in the WASM heap.
    // The pixels are COPIED into the module heap, so the caller's array may change or go away afterwards. Never throws.
    static hdr_image_file* from_pixels(bool is_half, const emscripten::val& pixels, const emscripten::val& width, const emscripten::val& height,
        const emscripten::val& num_comps, const emscripten::val& row_pitch)
    {
        hdr_image_file* p = new hdr_image_file();
#if BASISD_SUPPORT_HDR_IMAGE_INPUT
        if (!g_basis_initialized_flag)
        {
#if BASISU_DEBUG_PRINTF
            printf("HDRImage: Must call basis_init() first!\n");
#endif
            assert(0);
            return p;
        }

        static_assert(basist::BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION == 16384, "js_basisu_hdr_args() checks [1, 16384]");
        int args[4] = { 0, 0, 0, 0 };
        if (!js_basisu_hdr_args(width.as_handle(), height.as_handle(), num_comps.as_handle(), row_pitch.as_handle(), args))
            return p;
        const uint32_t w = (uint32_t)args[0], h = (uint32_t)args[1], comps = (uint32_t)args[2], pitch = (uint32_t)args[3];

        // Check the class and the exact length before allocating anything.
        const uint64_t num_elems = (uint64_t)pitch * h * comps;     // < 2^47
        if (!js_basisu_hdr_copy_from(pixels.as_handle(), is_half, -1.0, nullptr, (double)num_elems))
            return p;

        const uint64_t num_bytes = num_elems * (is_half ? sizeof(basist::half_float) : sizeof(float));
        if (num_bytes > (uint64_t)SIZE_MAX)
            return p;

        // If pixels is a view onto the WASM heap, WASM memory growth in try_resize() would detach it (non-shared memory), so remember where it is.
        const double heap_ofs = js_basisu_heap_offset(pixels.as_handle());

        bool ok = p->m_pixels.try_resize((size_t)num_bytes) &&
            js_basisu_hdr_copy_from(pixels.as_handle(), is_half, heap_ofs, p->m_pixels.data(), (double)num_elems);
        if (ok)
        {
            const void* pPixels = p->m_pixels.data();
            ok = is_half ? p->m_transcoder.init_half(static_cast<const basist::half_float*>(pPixels), w, h, comps, pitch) :
                p->m_transcoder.init_float32(static_cast<const float*>(pPixels), w, h, comps, pitch);
        }
        if (!ok)
        {
            p->m_transcoder.clear();
            p->m_pixels.clear();
            return p;
        }
        p->m_is_valid = true;
#else
        (void)is_half;
        (void)pixels;
        (void)width;
        (void)height;
        (void)num_comps;
        (void)row_pitch;
#endif
        return p;
    }

    // HDRImage.getMaxValue(format): the largest value format can hold (brighter input is clamped to it, see basist::hdr_image_get_max_value()). 0 for
    // anything that isn't one of the five supported formats. Doesn't need initializeBasis().
    static float getMaxValue(const emscripten::val& format)
    {
#if BASISD_SUPPORT_HDR_IMAGE_INPUT
        uint32_t fmt = 0;
        return js_get_u32_arg(format, fmt) ? basist::hdr_image_get_max_value(static_cast<transcoder_texture_format>(fmt)) : 0.0f;
#else
        (void)format;
        return 0.0f;
#endif
    }

    bool isValid()
    {
        assert(m_magic == HDR_IMAGE_MAGIC);
        if (m_magic != HDR_IMAGE_MAGIC)
            return false;
#if BASISD_SUPPORT_HDR_IMAGE_INPUT
        return m_is_valid && m_transcoder.is_valid();
#else
        return false;
#endif
    }

    // Frees the copied pixels (call .delete() afterwards, as for ImageFile).
    void close()
    {
        assert(m_magic == HDR_IMAGE_MAGIC);
        if (m_magic != HDR_IMAGE_MAGIC)
            return;
#if BASISD_SUPPORT_HDR_IMAGE_INPUT
        m_transcoder.clear();   // first: it borrows m_pixels
        m_pixels.clear();
        m_is_valid = false;
#endif
    }

    // The getters return 0 if the image isn't valid.
    uint32_t getWidth()
    {
#if BASISD_SUPPORT_HDR_IMAGE_INPUT
        return isValid() ? m_transcoder.get_width() : 0;
#else
        return 0;
#endif
    }

    uint32_t getHeight()
    {
#if BASISD_SUPPORT_HDR_IMAGE_INPUT
        return isValid() ? m_transcoder.get_height() : 0;
#else
        return 0;
#endif
    }

    // 3 or 4.
    uint32_t getNumComps()
    {
#if BASISD_SUPPORT_HDR_IMAGE_INPUT
        return isValid() ? m_transcoder.get_num_comps() : 0;
#else
        return 0;
#endif
    }

    // A hdr_image_pixel_type value (0, cFloat32, also if not valid).
    uint32_t getPixelType()
    {
#if BASISD_SUPPORT_HDR_IMAGE_INPUT
        return isValid() ? (uint32_t)m_transcoder.get_pixel_type() : 0;
#else
        return 0;
#endif
    }

    // format is a transcoder_texture_format value. True for cTFBC6H, cTFASTC_HDR_4x4_RGBA, cTFRGB_HALF, cTFRGBA_HALF and cTFRGB_9E5.
    bool isTranscodeFormatSupported(const emscripten::val& format)
    {
#if BASISD_SUPPORT_HDR_IMAGE_INPUT
        uint32_t fmt = 0;
        return isValid() && js_get_u32_arg(format, fmt) && m_transcoder.is_transcode_format_supported(static_cast<transcoder_texture_format>(fmt));
#else
        (void)format;
        return false;
#endif
    }

    // The size of transcodeImageWithFlags()'s output with the same format and div4_mode (an image_mip0_div4_mode value, undefined = cNone).
    // 0 = failure: not valid, an unsupported format or an invalid mode.
    uint32_t getImageTranscodedSizeInBytes(const emscripten::val& format, const emscripten::val& div4_mode)
    {
#if BASISD_SUPPORT_HDR_IMAGE_INPUT
        uint32_t fmt = 0, div4 = 0;
        if ((!isTranscodeFormatSupported(format)) || (!js_get_u32_arg(format, fmt)) || (!js_get_u32_arg(div4_mode, div4, 0.0)) ||
            (div4 > (uint32_t)js_image_mip0_div4_mode::cPointResample))
            return 0;
        return m_transcoder.get_image_level_size_in_bytes(static_cast<transcoder_texture_format>(fmt), static_cast<js_image_mip0_div4_mode>(div4));
#else
        (void)format;
        (void)div4_mode;
        return 0;
#endif
    }

    // Encodes the image (no mips) to format (a transcoder_texture_format value) into dst, a Uint8Array of at least getImageTranscodedSizeInBytes(format,
    // div4_mode) bytes (tight rows).
    // flags: basisu_decode_flags (HighQuality: BC6H and ASTC HDR 4x4, slower; AllowJobPool; others are ignored).
    // div4_mode: an image_mip0_div4_mode value, undefined = cNone (a boolean is refused: 0).
    // y_flip: flips the image vertically, before the div4 fix-up; an embind bool (JS truthiness), as ImageFile's.
    // Returns 1 on success, 0 on failure. dst is written only on success (on failure it's untouched).
    uint32_t transcodeImageWithFlags(const emscripten::val& dst, const emscripten::val& format, const emscripten::val& flags, const emscripten::val& div4_mode, bool y_flip)
    {
#if BASISD_SUPPORT_HDR_IMAGE_INPUT
        // Also checks that the image is valid, and format and div4_mode.
        const uint32_t size_in_bytes = getImageTranscodedSizeInBytes(format, div4_mode);
        uint32_t fmt = 0, decode_flags = 0, div4 = 0;
        if ((!size_in_bytes) || (!js_get_u32_arg(format, fmt)) || (!js_get_u32_arg(flags, decode_flags)) || (!js_get_u32_arg(div4_mode, div4, 0.0)))
            return 0;

        // Validate the caller's destination before doing any work (see js_is_uint8array()).
        if (!js_is_uint8array(dst, size_in_bytes))
            return 0;

        basisu::vector<uint8_t> dst_data;
        if (!dst_data.try_resize(size_in_bytes))
            return 0;

        const transcoder_texture_format transcoder_format = static_cast<transcoder_texture_format>(fmt);
        bool status;

        // The job pool scope ends with this block, BEFORE the JS copy-out below (keep JS calls out of it).
        {
            js_image_job_pool_scope pool_scope(decode_flags, "HDRImage.transcodeImageWithFlags()");

            status = m_transcoder.transcode_image_level(dst_data.data(), size_in_bytes / basis_get_bytes_per_block_or_pixel(transcoder_format), transcoder_format,
                decode_flags, 0, 0, static_cast<js_image_mip0_div4_mode>(div4), y_flip);
        }
        if (!status)
            return 0;

        // Fails cleanly if dst was detached after it was validated (e.g. a view onto the non-shared WASM heap, detached by memory growth).
        return copy_to_jsbuffer(dst, dst_data) ? 1 : 0;
#else
        (void)dst;
        (void)format;
        (void)flags;
        (void)div4_mode;
        (void)y_flip;
        return 0;
#endif
    }

#if BASISD_SUPPORT_HDR_IMAGE_INPUT
    // The params object of getMipChainInfo()/transcodeMipChain() -> basist::hdr_image_mip_params, fully validated here (so the library's caller-error
    // asserts are never reached): see js_basisu_mip_params(). Every key is optional (the C++ defaults: format cTFRGBA_HALF, flags 0, yFlip false,
    // div4Mode 0, smallestDimension 1, maxLevels 0).
    bool parse_mip_params(const emscripten::val& params, basist::hdr_image_mip_params& p)
    {
        p.clear();
        if (!isValid())
            return false;
        int v[13] = { (int)p.m_fmt, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0 };
        if (!js_basisu_mip_params(params.as_handle(), v, 1))
            return false;
        if (!m_transcoder.is_transcode_format_supported(static_cast<transcoder_texture_format>(v[0])))
            return false;
        p.m_fmt = static_cast<transcoder_texture_format>(v[0]);
        p.m_decode_flags = (uint32_t)v[1];
        p.m_y_flip = v[6] != 0;
        p.m_div4_mode = static_cast<basist::image_mip0_div4_mode>(v[7]);
        p.m_smallest_dimension = (uint32_t)v[8];
        p.m_max_levels = (uint32_t)v[9];
        return true;
    }
#endif

    // The mipmap chain (basist::hdr_image_transcoder::get_mip_chain_info()). params: an object, every key optional: { format, flags, yFlip, div4Mode,
    // smallestDimension, maxLevels }, with ImageFile.getMipChainInfo()'s rules (ImageFile's swizzle, srgbMask, fixup and filter are unknown keys here).
    // Returns null if a param is invalid, the format isn't supported or the image isn't valid; else the same object as ImageFile.getMipChainInfo().
    emscripten::val getMipChainInfo(const emscripten::val& params)
    {
#if BASISD_SUPPORT_HDR_IMAGE_INPUT
        basist::hdr_image_mip_params p;
        basist::image_mip_chain_info info;
        if ((!isValid()) || (!parse_mip_params(params, p)) || (!m_transcoder.get_mip_chain_info(p, info)))
            return emscripten::val::null();
        return js_mip_chain_info_to_val(info);
#else
        (void)params;
        return emscripten::val::null();
#endif
    }

    // Writes the whole chain: dsts and rowPitches have ImageFile.transcodeMipChain()'s rules. Returns 1, or 0 with no destination touched (the same
    // exception: a destination that is a view of the WASM heap).
    uint32_t transcodeMipChain(const emscripten::val& dsts, const emscripten::val& params, const emscripten::val& rowPitches)
    {
#if BASISD_SUPPORT_HDR_IMAGE_INPUT
        basist::hdr_image_mip_params p;
        basist::image_mip_chain_info info;
        if ((!isValid()) || (!parse_mip_params(params, p)) || (!m_transcoder.get_mip_chain_info(p, info)))
            return 0;
        return js_transcode_mip_chain(m_transcoder, p, info, dsts, rowPitches, "HDRImage.transcodeMipChain()");
#else
        (void)dsts;
        (void)params;
        (void)rowPitches;
        return 0;
#endif
    }
};

#if BASISU_SUPPORT_ENCODING

enum class ldr_image_type
{
    cRGBA32 = 0,
    cPNGImage = 1,
    cJPGImage = 2,
	cQOIImage = 3
};

using basist::astc_ldr_t::xuastc_ldr_syntax;

static int get_xuastc_ldr_syntax(const val& value)
{
    if (value.isNumber())
    {
        const double id = value.as<double>();
        if (id >= INT_MIN && id <= INT_MAX && id == (int)id)
            return (int)id;
    }
    else if (value.instanceof(val::module_property("xuastc_ldr_syntax")))
        return (int)value.as<xuastc_ldr_syntax>();
    return (int)xuastc_ldr_syntax::cTotal;
}

// RAII for basis_encoder::encode()/encode_to_dds() (both have several early returns): marks the global job pool in use (if the encode uses it).
// On every exit (or release()): waits for all of the global pool's jobs (backstop), resets params.m_pJob_pool (it points to the global or a local
// job pool, and m_params outlives both), and clears the in-use flag. release() is called before the JS copy-out (see global_job_pool_use_scope).
class encoder_job_pool_scope
{
    BASISU_NO_EQUALS_OR_COPY_CONSTRUCT(encoder_job_pool_scope);

public:
    encoder_job_pool_scope(basis_compressor_params& params, bool uses_global_job_pool) : m_params(params), m_use_scope(uses_global_job_pool)
    {
    }

    ~encoder_job_pool_scope()
    {
        release();
    }

    // Idempotent.
    void release()
    {
        m_params.m_pJob_pool = nullptr;
        m_use_scope.release();
    }

private:
    basis_compressor_params& m_params;
    global_job_pool_use_scope m_use_scope;
};

// The wrapper's source texel check (see BASISU_ENCODER_MAX_SOURCE_IMAGE_PIXELS above), before comp.init(). prepare_only: DDS export
// (process_source_images()). pWho: the caller, for the wasm64 message. False (error printed) if over the limit.
static bool check_encoder_source_texels(const basis_compressor_params& params, bool prepare_only, const char* pWho)
{
#ifdef __wasm64__
    (void)prepare_only;
    const uint64_t total_src_texels = get_final_level0_source_texels_total(params);
    if (total_src_texels > BASISU_ENCODER_MAX_SOURCE_IMAGE_PIXELS)
    {
        printf("ERROR: %s: The total number of source texels %llu (after any resampling/padding) is greater than %u, which is likely too large for WASM64 (BASISU_ENCODER_MAX_SOURCE_IMAGE_PIXELS in basis_wrappers.cpp).\n",
            pWho, (unsigned long long)total_src_texels, (uint32_t)BASISU_ENCODER_MAX_SOURCE_IMAGE_PIXELS);
        return false;
    }
    return true;
#else
    (void)pWho;
    if constexpr (sizeof(void*) == sizeof(uint32_t))
        return check_32bit_source_texel_cap(params, prepare_only);
    else
        return true;
#endif
}

class basis_encoder
{
    bool m_threading_enabled = false;
    float m_last_encode_mip0_rgba_psnr = 0.0f;
    float m_last_encode_mip0_luma_psnr = 0.0f;

    // Returns the global job pool if threaded encoding is enabled (control_threading()) and one exists, otherwise nullptr: the caller then uses a local
    // 1 thread job pool (which doesn't create any helper threads, it always utilizes the calling thread).
    job_pool* get_encode_job_pool() const
    {
        if (!m_threading_enabled)
            return nullptr;

        if (!g_pGlobal_job_pool)
        {
            printf("ERROR: threaded encoding requested but no global job pool exists (initializeBasis() creates none). Call initializeBasisMT(n) or setGlobalJobPoolThreads(n). Encoding single threaded.\n");
            return nullptr;
        }

        return g_pGlobal_job_pool;
    }

public:
    basis_compressor_params m_params;

    // DDS export options (format + BC7 packer knobs) consumed by encode_to_dds(). Independent of m_params.
    dds_export_params m_dds_params;

    basis_encoder()
    {
    }

    // If enabled, encode()/encode_to_dds() use the global job pool (see initializeBasisMT()/setGlobalJobPoolThreads()); without one they print an error and encode single threaded.
    void control_threading(bool enabled_flag)
    {
        m_threading_enabled = enabled_flag;
    }

	// Only valid for LDR inputs.
    // On failure the object is left unchanged.
    bool set_slice_source_image(uint32_t slice_index, const emscripten::val& src_image_js_val, uint32_t src_image_width, uint32_t src_image_height, ldr_image_type img_type)
    {
        if (slice_index >= BASISU_MAX_SLICES)
            return false;

        // First copy the src image buffer to the heap.
        basisu::vector<uint8_t> src_image_buf;
        if (!copy_from_jsbuffer(src_image_js_val, src_image_buf))
            return false;

        // Now load the source image into a local image (moved into place only on success).
        image src_img;
        if (img_type == ldr_image_type::cPNGImage)
        {
            // It's a PNG file, so try and parse it.
            if (!load_png(src_image_buf.data(), src_image_buf.size(), src_img, nullptr))
            {
#if BASISU_DEBUG_PRINTF
                printf("basis_encoder::set_slice_source_image: Failed parsing provided PNG file!\n");
#endif
                return false;
            }

            src_image_width = src_img.get_width();
            src_image_height = src_img.get_height();
        }
        else if (img_type == ldr_image_type::cJPGImage)
        {
            // It's a JPG file, so try and parse it.
            if (!load_jpg(src_image_buf.data(), src_image_buf.size(), src_img))
            {
#if BASISU_DEBUG_PRINTF
                printf("basis_encoder::set_slice_source_image: Failed parsing provided JPG file!\n");
#endif
                return false;
            }

            src_image_width = src_img.get_width();
            src_image_height = src_img.get_height();
        }
		else if (img_type == ldr_image_type::cQOIImage)
        {
            // It's a QOI file, so try and parse it.
            if (!load_qoi(src_image_buf.data(), src_image_buf.size(), src_img))
            {
#if BASISU_DEBUG_PRINTF
                printf("basis_encoder::set_slice_source_image: Failed parsing provided QOI file!\n");
#endif
                return false;
            }

            src_image_width = src_img.get_width();
            src_image_height = src_img.get_height();
        }
        else if (img_type == ldr_image_type::cRGBA32)
        {
            // It's a raw image. Cap the caller's dimensions first: the 64-bit size check below can wrap for huge ones, and the compressor rejects
            // larger images anyway.
            if ((!src_image_width) || (!src_image_height) ||
                (src_image_width > BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION) || (src_image_height > BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION))
                return false;

            // Check the buffer's size.
            if (src_image_buf.size() != (uint64_t)src_image_width * src_image_height * sizeof(uint32_t))
            {
#if BASISU_DEBUG_PRINTF
                printf("basis_encoder::set_slice_source_image: Provided source buffer has an invalid size!\n");
#endif
                return false;
            }

            // Copy the raw image's data into our source image.
            src_img.resize(src_image_width, src_image_height);
            memcpy(src_img.get_ptr(), src_image_buf.data(), src_image_buf.size());
        }
        else
        {
#if BASISU_DEBUG_PRINTF
            printf("basis_encoder::set_slice_source_image: Invalid img_type parameter\n");
#endif
            return false;
        }

        // Resize the source_images array if necessary
        if (slice_index >= m_params.m_source_images.size())
        {
            if (!m_params.m_source_images.try_resize(slice_index + 1))
                return false;
        }

        m_params.m_source_images[slice_index] = std::move(src_img);

        return true;
    }

	// Accepts RGBA half float or RGBA float images, or .EXR, .HDR, .PNG, or .JPG file data.
    // On failure the object is left unchanged.
    bool set_slice_source_image_hdr(
        uint32_t slice_index,
        const emscripten::val& src_image_js_val,
        uint32_t src_image_width, uint32_t src_image_height,
        hdr_image_type img_type, bool ldr_srgb_to_linear_conversion, float ldr_to_hdr_nit_multiplier)
    {
        // Note: also rejects NaN.
        if (!(ldr_to_hdr_nit_multiplier > 0.0f))
            return false;

        if (slice_index >= BASISU_MAX_SLICES)
            return false;

        // The library's load_image_hdr() also accepts hdr_image_type::cHITWEBPImage (8), but these wrappers don't support .WEBP yet
        // (it isn't registered in the hdr_image_type enum below, and the LDR upconversion key-values aren't written for it). JS passes a
        // plain integer, so reject it explicitly. TODO: revisit adding WebP support to the Emscripten wrappers.
        if (img_type == hdr_image_type::cHITWEBPImage)
            return false;

        // First copy the src image buffer to the heap.
        basisu::vector<uint8_t> src_image_buf;
        if (!copy_from_jsbuffer(src_image_js_val, src_image_buf))
            return false;

        // Raw images: load_image_hdr() checks the buffer size against width * height * bytes per pixel in 64 bits, which can wrap for huge
        // dimensions, so cap them here first (the compressor rejects larger images anyway).
        if ((img_type == hdr_image_type::cHITRGBAHalfFloat) || (img_type == hdr_image_type::cHITRGBAFloat) || (img_type == hdr_image_type::cHITRGBA8Image))
        {
            if ((!src_image_width) || (!src_image_height) ||
                (src_image_width > BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION) || (src_image_height > BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION))
                return false;
        }

        // Now load the source image into a local image (moved into place only on success).
        imagef src_img;
        if (!load_image_hdr(src_image_buf.get_ptr(), src_image_buf.size(), src_img, src_image_width, src_image_height, img_type, ldr_srgb_to_linear_conversion, ldr_to_hdr_nit_multiplier))
            return false;

        // Resize the source_images_hdr array if necessary
        if (slice_index >= m_params.m_source_images_hdr.size())
        {
            if (!m_params.m_source_images_hdr.try_resize(slice_index + 1))
                return false;
        }

        m_params.m_source_images_hdr[slice_index] = std::move(src_img);

        if ((img_type == hdr_image_type::cHITPNGImage) || (img_type == hdr_image_type::cHITJPGImage) || 
		    (img_type == hdr_image_type::cHITQOIImage) || (img_type == hdr_image_type::cHITRGBA8Image))
        {
            // Because we're loading the image ourselves we need to add these tags so the UI knows how to tone map LDR upconverted outputs. 
            // Normally basis_compressor adds them when it loads the images itself from source files.
            basist::add_key_value(m_params.m_key_values, "LDRUpconversionMultiplier", format_float_c_locale(ldr_to_hdr_nit_multiplier, false));	// "%f", always '.'

            if (ldr_srgb_to_linear_conversion)
                basist::add_key_value(m_params.m_key_values, "LDRUpconversionSRGBToLinear", "1");
        }
                		
        return true;
    }

    uint32_t encode(const emscripten::val& dst_basis_file_js_val)
    {
        if (!g_basis_initialized_flag)
        {
#if BASISU_DEBUG_PRINTF
            printf("basis_encoder::encode: Must call basis_init() first!\n");
#endif
            assert(0);
            return 0;
        }

        // Validate the caller's destination before doing any work (its required size isn't known until encoding is done).
        if (!js_is_uint8array(dst_basis_file_js_val, 1))
            return 0;

        // Threaded encoding (control_threading(true)) uses the global job pool, if one exists.
        job_pool* pGlobal_job_pool = get_encode_job_pool();

        // Otherwise we still need a job pool, but making a job pool with just 1 thread doesn't actually create any additional helper threads (i.e. it always utilizes the main thread).
        job_pool local_jpool(1);

        // Declared before jpool_scope so it's destroyed AFTER the scope's backstop wait (the compressor's jobs reference it).
        basis_compressor comp;

        // Declared after local_jpool and comp (so destroyed first): on every exit resets m_params.m_pJob_pool, and waits for/releases the global job pool.
        encoder_job_pool_scope jpool_scope(m_params, pGlobal_job_pool != nullptr);

        // Initialize the compression parameters structure. This is the same structure that the command line tool fills in.
        basis_compressor_params &params = m_params;
        
        // The source texel limit (check_encoder_source_texels()), before init() copies the source images.
        if (!check_encoder_source_texels(m_params, false, "basis_encoder::encode()"))
            return 0;

        params.m_pJob_pool = pGlobal_job_pool ? pGlobal_job_pool : &local_jpool;

        params.m_multithreading = (pGlobal_job_pool != nullptr);

        //params.m_status_output = params.m_debug;

        params.m_read_source_images = false;
        params.m_write_output_basis_or_ktx2_files = false;

        if (!comp.init(params))
        {
#if BASISU_DEBUG_PRINTF
            printf("Failed initializing BasisU compressor! One or more provided parameters may be invalid.\n");
#endif
            return 0;
        }

#if BASISU_DEBUG_PRINTF
        printf("Begin BasisU compression\n");
#endif

        basis_compressor::error_code ec = comp.process();

#if BASISU_DEBUG_PRINTF
        printf("BasisU compression done, status %u, %u bytes\n", (uint32_t)ec, (uint32_t)comp.get_output_basis_file().size());
#endif

        if (ec != basis_compressor::cECSuccess)
        {
            // Something failed during compression.
#if BASISU_DEBUG_PRINTF
            printf("BasisU compression failed with status %u!\n", (uint32_t)ec);
#endif
            return 0;
        }
                
        m_last_encode_mip0_rgba_psnr = 0.0f;
        m_last_encode_mip0_luma_psnr = 0.0f;
        if (comp.get_stats().size())
        {
			// This is just for display: print the highest PSNR of either, because depending on the texture type (XUASTC, XUBC7, etc.) these will be in different transcoded formats.
            float psnr = maximum(comp.get_stats()[0].m_basis_rgba_avg_psnr, comp.get_stats()[0].m_bc7_rgba_avg_psnr);
            
            if (psnr == 0.0f)
                psnr = comp.get_stats()[0].m_basis_rgb_avg_psnr; // HDR, not RGBA though

            m_last_encode_mip0_rgba_psnr = psnr;

            if (!comp.get_params().m_hdr)
                m_last_encode_mip0_luma_psnr = maximum(comp.get_stats()[0].m_basis_luma_709_psnr, comp.get_stats()[0].m_bc7_luma_709_psnr);
        }

        // Done with the job pool: release it BEFORE copying out to JS (defensive: the copy-out can't throw, but keep JS calls out of the scope).
        jpool_scope.release();

        if (params.m_create_ktx2_file)
        {
            // Compression succeeded, so copy the .ktx2 file bytes to the caller's buffer.
            if (!copy_to_jsbuffer(dst_basis_file_js_val, comp.get_output_ktx2_file()))
                return 0;

            // Return the file size of the .basis file in bytes.
            return (uint32_t)comp.get_output_ktx2_file().size();
        }
        else
        {
            // Compression succeeded, so copy the .basis file bytes to the caller's buffer.
            if (!copy_to_jsbuffer(dst_basis_file_js_val, comp.get_output_basis_file()))
                return 0;

            // Return the file size of the .basis file in bytes.
            return (uint32_t)comp.get_output_basis_file().size();
        }
    }

    // Encodes the provided source slice(s) directly to an in-memory DX10 .DDS file (NOT via KTX2).
    // This is the high-quality, single-hop source->DDS path: it runs the compressor in
    // process_source_images() mode (all the image loading/mipmap/array/cubemap prep, no GPU encode),
    // then build_dds() packs the prepared slices into the format selected via setDDSFormat()/setDDS*().
    // The DDS bytes are copied into the caller-provided buffer exactly like encode(); returns the
    // file size in bytes (0 on failure). HDR sources (setSliceSourceImageHDR) need the bc6h format, and
    // bc6h needs HDR sources: to export an LDR image as bc6h, pass it to setSliceSourceImageHDR() with an
    // LDR hdr_image_type (PNG/JPG/RGBA8 etc.), which upconverts it to HDR at load, like an HDR .KTX2 encode.
    uint32_t encode_to_dds(const emscripten::val& dst_dds_file_js_val)
    {
        if (!g_basis_initialized_flag)
        {
#if BASISU_DEBUG_PRINTF
            printf("basis_encoder::encode_to_dds: Must call basis_init() first!\n");
#endif
            assert(0);
            return 0;
        }

        // Validate the caller's destination before doing any work (its required size isn't known until encoding is done).
        if (!js_is_uint8array(dst_dds_file_js_val, 1))
            return 0;

        // Same job pool setup as encode().
        job_pool* pGlobal_job_pool = get_encode_job_pool();
        job_pool local_jpool(1);
        basis_compressor comp; // before jpool_scope: destroyed after its backstop wait
        encoder_job_pool_scope jpool_scope(m_params, pGlobal_job_pool != nullptr);

        // NOTE: we alias m_params (like encode() does) rather than copy it, to avoid an expensive
        // deep copy of the source images in 32-bit WASM. The format mode is only temporarily set to the
        // LDR or HDR prep path (restored below); the other params set here stay mutated, consistent with
        // how encode() permanently mutates m_params.
        basis_compressor_params &params = m_params;

        // Same as encode(), before init() copies the source images (DDS export only prepares them: the higher limit on wasm32).
        if (!check_encoder_source_texels(m_params, true, "basis_encoder::encode_to_dds()"))
            return 0;

        params.m_pJob_pool = pGlobal_job_pool ? pGlobal_job_pool : &local_jpool;
        params.m_multithreading = (pGlobal_job_pool != nullptr);
        params.m_read_source_images = false;
        params.m_write_output_basis_or_ktx2_files = false;

        // bc6h packs HDR slices, so it needs HDR source images (LDR images set via setSliceSourceImage()
        // would leave the HDR prep path with nothing to read). Fail with a clear message rather than silently.
        const bool hdr_output = dds_output_format_is_hdr(m_dds_params.m_format);
        if (hdr_output && m_params.m_source_images_hdr.empty())
        {
            printf("ERROR: basis_encoder::encode_to_dds(): format bc6h needs HDR source images: set them with setSliceSourceImageHDR() (an LDR image passed there with an LDR hdr_image_type is upconverted to HDR).\n");
            return 0;
        }

        // build_dds() consumes the prepared source slices, so drive the appropriate preparation path:
        // UASTC_HDR_4x4 (HDR slices) for HDR inputs or the HDR output format (bc6h), else XUBC7 (LDR
        // slices). build_dds() fails cleanly on a mismatch (an HDR input with an LDR output format).
        // We remember the caller's format mode and restore it after init() (which takes its own copy of
        // params), so reusing this BasisEncoder for a later encode() isn't silently changed by our spoof.
        const basist::basis_tex_format orig_format_mode = m_params.get_format_mode();
        // set_format_mode() marks m_hdr as set; keep the caller's flag, so a later encode() of HDR slices without setFormatMode() still
        // counts as the untouched default (no "selected LDR format (ETC1S)" warning).
        const bool orig_hdr_was_changed = m_params.m_hdr.was_changed();
        const bool is_hdr_input = !m_params.m_source_images_hdr.empty();
        const bool use_hdr_prep = is_hdr_input || hdr_output;
        params.set_format_mode(use_hdr_prep ? basist::basis_tex_format::cUASTC_HDR_4x4 : basist::basis_tex_format::cXUBC7);

        const bool init_ok = comp.init(params);

        // init() copied params, so restore the caller's format mode on m_params now (regardless of outcome).
        params.set_format_mode(orig_format_mode);
        params.m_hdr.set_changed(orig_hdr_was_changed);

        if (!init_ok)
        {
#if BASISU_DEBUG_PRINTF
            printf("basis_encoder::encode_to_dds: Failed initializing BasisU compressor! One or more provided parameters may be invalid.\n");
#endif
            return 0;
        }

        basis_compressor::error_code ec = comp.process_source_images();

        if (ec != basis_compressor::cECSuccess)
        {
#if BASISU_DEBUG_PRINTF
            printf("basis_encoder::encode_to_dds: process_source_images() failed with status %u!\n", (uint32_t)ec);
#endif
            return 0;
        }

        uint8_vec dds_data;
        std::string error_msg;
        if (!build_dds(dds_data, comp, m_dds_params, error_msg))
        {
#if BASISU_DEBUG_PRINTF
            printf("basis_encoder::encode_to_dds: build_dds() failed: %s\n", error_msg.c_str());
#endif
            return 0;
        }

        // Done with the job pool: release it BEFORE copying out to JS (defensive: the copy-out can't throw, but keep JS calls out of the scope).
        jpool_scope.release();

        // Copy the .dds file bytes to the caller's buffer (same mechanism as encode()).
        if (!copy_to_jsbuffer(dst_dds_file_js_val, dds_data))
            return 0;

        return (uint32_t)dds_data.size();
    }

    float get_last_encode_mip0_rgba_psnr() const
    {
        return m_last_encode_mip0_rgba_psnr;
    }

    float get_last_encode_mip0_luma_psnr() const
    {
        return m_last_encode_mip0_luma_psnr;
    }
};
#endif

// The low-level transcoders trust the caller's output buffer size, row pitch, rows and dimensions. Returns false if the target format is invalid,
// if the caller's claimed output buffer size is larger than the real output array (output_blocks_len bytes), if the source block grid doesn't
// match the original dimensions, if an uncompressed output's row pitch/rows don't cover the image (the transcoders clip their writes to the
// row pitch/rows, and smaller values make that clip math underflow and write out of bounds), or if the transcoder could write past the end of
// the real output array (64-bit math). Also rejects zero or > BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION dimensions.
static bool lowlevel_output_size_ok(
    uint32_t target_format_int, size_t output_blocks_len, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
    uint32_t src_num_blocks_x, uint32_t src_num_blocks_y, uint32_t src_block_width, uint32_t src_block_height,
    uint32_t orig_width, uint32_t orig_height, uint32_t output_row_pitch_in_blocks_or_pixels, uint32_t output_rows_in_pixels)
{
    if (target_format_int >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
        return false;

    const transcoder_texture_format fmt = static_cast<transcoder_texture_format>(target_format_int);

    const uint64_t bytes_per_block_or_pixel = basis_get_bytes_per_block_or_pixel(fmt);
    if (!bytes_per_block_or_pixel)
        return false;

    const uint64_t max_units = output_blocks_len / bytes_per_block_or_pixel;

    if (output_blocks_buf_size_in_blocks_or_pixels > max_units)
        return false;

    if ((!src_block_width) || (!src_block_height))
        return false;

    // Like check_slice_desc() for .basis files. A zero dimension would also reach the transcoders' BASIST_ASSERT(total_dst_blocks) invariant.
    if ((!orig_width) || (!orig_height) || (orig_width > BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION) || (orig_height > BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION))
    {
        BASISU_DEVEL_ERROR("lowlevel_output_size_ok: orig_width/orig_height must be 1-16384\n");
        return false;
    }

    if ((src_num_blocks_x != ((uint64_t)orig_width + src_block_width - 1) / src_block_width) ||
        (src_num_blocks_y != ((uint64_t)orig_height + src_block_height - 1) / src_block_height))
        return false;

    if (basis_transcoder_format_is_uncompressed(fmt))
    {
        // Pixels. A row pitch/rows of 0 means the original width/height.
        const uint64_t row_pitch = output_row_pitch_in_blocks_or_pixels ? output_row_pitch_in_blocks_or_pixels : orig_width;
        const uint64_t rows = output_rows_in_pixels ? output_rows_in_pixels : orig_height;

        if ((row_pitch < orig_width) || (rows < orig_height))
        {
            BASISU_DEVEL_ERROR("lowlevel_output_size_ok: output_row_pitch_in_blocks_or_pixels/output_rows_in_pixels are smaller than the image\n");
            return false;
        }

        // Can't overflow: both are 32-bit.
        return (row_pitch * rows) <= max_units;
    }
    else
    {
        // Blocks of the target format: block (x, y) is written at x + y * row_pitch, and a row pitch of 0 means the # of blocks per row.
        const uint64_t block_width = basis_get_block_width(fmt), block_height = basis_get_block_height(fmt);
        const uint64_t num_blocks_x = ((uint64_t)orig_width + block_width - 1) / block_width;
        const uint64_t num_blocks_y = ((uint64_t)orig_height + block_height - 1) / block_height;
        const uint64_t row_pitch = output_row_pitch_in_blocks_or_pixels ? output_row_pitch_in_blocks_or_pixels : num_blocks_x;

        // A row pitch smaller than the # of blocks per row is a caller error (rows would overlap). Rejecting it also guarantees the bound below is
        // >= num_blocks_x * num_blocks_y, which the transcoders compute in 32 bits (e.g. for PVRTC1's temp buffers, which ignore the row pitch).
        if (row_pitch < num_blocks_x)
        {
            BASISU_DEVEL_ERROR("lowlevel_output_size_ok: output_row_pitch_in_blocks_or_pixels is smaller than the # of blocks per row\n");
            return false;
        }

        // Can't overflow: all inputs are 32-bit.
        const uint64_t total_units = num_blocks_y ? (row_pitch * (num_blocks_y - 1) + num_blocks_x) : 0;
        return total_units <= max_units;
    }
}

class lowlevel_etc1s_image_transcoder : public basisu_lowlevel_etc1s_transcoder
{
    // Using our own transcoder state, for video support.
    basisu_transcoder_state m_state;

public:
    lowlevel_etc1s_image_transcoder()
    {
    }

    bool decode_palettes(uint32_t num_endpoints, const emscripten::val& endpoint_data, uint32_t num_selectors, const emscripten::val& selector_data)
    {
        basisu::vector<uint8_t> temp_endpoint_data, temp_selector_data;
        if (!copy_from_jsbuffer(endpoint_data, temp_endpoint_data))
            return false;
        if (!copy_from_jsbuffer(selector_data, temp_selector_data))
            return false;

#if 0
        printf("decode_palettes: %u %u %u %u, %u %u\n",
            num_endpoints, (uint32_t)temp_endpoint_data.size(),
            num_selectors, (uint32_t)temp_selector_data.size(),
            temp_endpoint_data[0], temp_selector_data[0]);
#endif

        return basisu_lowlevel_etc1s_transcoder::decode_palettes(num_endpoints, &temp_endpoint_data[0], (uint32_t)temp_endpoint_data.size(),
            num_selectors, &temp_selector_data[0], (uint32_t)temp_selector_data.size());
    }

    bool decode_tables(const emscripten::val& table_data)
    {
        basisu::vector<uint8_t> temp_table_data;
        if (!copy_from_jsbuffer(table_data, temp_table_data))
            return false;

        return basisu_lowlevel_etc1s_transcoder::decode_tables(&temp_table_data[0], (uint32_t)temp_table_data.size());
    }

    bool transcode_image(
        uint32_t target_format, // see transcoder_texture_format
        const emscripten::val& output_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
        const emscripten::val& compressed_data,
        uint32_t num_blocks_x, uint32_t num_blocks_y, uint32_t orig_width, uint32_t orig_height, uint32_t level_index,
        uint32_t rgb_offset, uint32_t rgb_length, uint32_t alpha_offset, uint32_t alpha_length,
        uint32_t decode_flags, // see cDecodeFlagsPVRTCDecodeToNextPow2 etc.
        bool basis_file_has_alpha_slices,
        bool is_video,
        uint32_t output_row_pitch_in_blocks_or_pixels,
        uint32_t output_rows_in_pixels,
        int channel0 = -1, int channel1 = -1) // optional in JS (both or neither): see basisu_lowlevel_etc1s_transcoder::transcode_image()
    {
        if (!g_basis_initialized_flag)
        {
#if BASISU_DEBUG_PRINTF
            printf("lowlevel_etc1s_image_transcoder::transcode_image: basis_init() must be called first\n");
#endif
            assert(0);
            return false;
        }

        // Validate the caller's output array and output size parameters up front (before m_state can change). Fails on empty arrays.
        size_t output_blocks_len = 0;
        if (!js_get_uint8array_len(output_blocks, output_blocks_len))
            return false;

        if (!lowlevel_output_size_ok(target_format, output_blocks_len, output_blocks_buf_size_in_blocks_or_pixels,
            num_blocks_x, num_blocks_y, 4, 4, orig_width, orig_height, output_row_pitch_in_blocks_or_pixels, output_rows_in_pixels))
            return false;

        // FIXME: Access the JavaScript buffer directly vs. copying it.
        basisu::vector<uint8_t> temp_comp_data;
        if (!copy_from_jsbuffer(compressed_data, temp_comp_data))
            return false;

        basisu::vector<uint8_t> temp_output_blocks;
        if (!temp_output_blocks.try_resize(output_blocks_len))
            return false;

        bool status = basisu_lowlevel_etc1s_transcoder::transcode_image(
            (transcoder_texture_format)target_format,
            &temp_output_blocks[0], output_blocks_buf_size_in_blocks_or_pixels,
            &temp_comp_data[0], temp_comp_data.size(),
            num_blocks_x, num_blocks_y, orig_width, orig_height, level_index,
            rgb_offset, rgb_length, alpha_offset, alpha_length,
            decode_flags,
            basis_file_has_alpha_slices,
            is_video,
            output_row_pitch_in_blocks_or_pixels,
            &m_state,
            output_rows_in_pixels,
            channel0, channel1);

        if (!status)
        {
#if BASISU_DEBUG_PRINTF
            printf("lowlevel_etc1s_image_transcoder::transcode_image: basisu_lowlevel_etc1s_transcoder::transcode_image failed\n");
#endif
            return false;
        }

        if (!copy_to_jsbuffer(output_blocks, temp_output_blocks))
            return false;

        return true;
    }
};

// Low level, container independent transcoding of a single image (the "uastc" in the name is historical).
// Supported source formats (basis_tex_format): UASTC LDR 4x4, UASTC HDR 4x4, ASTC HDR 6x6, UASTC HDR 6x6 intermediate, plain ASTC LDR 4x4-12x12,
// XUASTC LDR 4x4-12x12 (all profiles), and XUBC7. use_astc_srgb_decode_profile only applies to ASTC LDR and XUASTC LDR sources.
// Not supported: ETC1S (it needs the file's global codebooks; use LowLevelETC1SImageTranscoder instead), and the KTX2-read-only standard formats
// (BC1-5/BC7/BC6H, standard ASTC HDR 4x4 and 5x4-12x12: use KTX2File). Unsupported formats return false.
bool transcode_uastc_image2(
    uint32_t basis_tex_format_int, bool use_astc_srgb_decode_profile,
    uint32_t target_format_int, // see transcoder_texture_format
    const emscripten::val& output_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
    const emscripten::val& compressed_data,
    uint32_t src_num_blocks_x, uint32_t src_num_blocks_y, uint32_t orig_width, uint32_t orig_height, uint32_t level_index,
    uint32_t slice_offset, uint32_t slice_length,
    uint32_t decode_flags, // see cDecodeFlagsPVRTCDecodeToNextPow2 etc.
    bool has_alpha,
    bool is_video,
    uint32_t output_row_pitch_in_blocks_or_pixels,
    uint32_t output_rows_in_pixels,
    int channel0, int channel1)
{
    if ((basis_tex_format_int >= (uint32_t)basis_tex_format::cTotalFormats) || (target_format_int >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats))
        return false;

    basis_tex_format src_tex_format = static_cast<basis_tex_format>(basis_tex_format_int);
    transcoder_texture_format target_format = static_cast<transcoder_texture_format>(target_format_int);
    
    if (!g_basis_initialized_flag)
    {
#if BASISU_DEBUG_PRINTF
        printf("transcode_uastc_image2: basis_init() must be called first\n");
#endif
        assert(0);
        return false;
    }

    // Validate the caller's output array and output size parameters up front. Fails on empty arrays.
    size_t output_blocks_len = 0;
    if (!js_get_uint8array_len(output_blocks, output_blocks_len))
        return false;

    if (!lowlevel_output_size_ok(target_format_int, output_blocks_len, output_blocks_buf_size_in_blocks_or_pixels,
        src_num_blocks_x, src_num_blocks_y, basis_tex_format_get_block_width(src_tex_format), basis_tex_format_get_block_height(src_tex_format),
        orig_width, orig_height, output_row_pitch_in_blocks_or_pixels, output_rows_in_pixels))
        return false;

    // FIXME: Access the JavaScript buffer directly vs. copying it.
    basisu::vector<uint8_t> temp_comp_data;
    if (!copy_from_jsbuffer(compressed_data, temp_comp_data))
        return false;

#if 0
    printf("format: %u\n", (uint32_t)target_format);
    printf("output_blocks size: %u buf size: %u\n", (uint32_t)output_blocks_len, output_blocks_buf_size_in_blocks_or_pixels);
    printf("compressed_data size: %u\n", compressed_data["byteLength"].as<uint32_t>());
    printf("%u %u %u %u %u\n", src_num_blocks_x, src_num_blocks_y, orig_width, orig_height, level_index);
    printf("%u %u\n", slice_offset, slice_length);
    printf("%u\n", decode_flags);
    printf("has_alpha: %u is_video: %u\n", has_alpha, is_video);
#endif

    basisu::vector<uint8_t> temp_output_blocks;
    if (!temp_output_blocks.try_resize(output_blocks_len))
        return false;

	bool status = false;	
	if (basis_tex_format_is_xubc7(src_tex_format))
	{
		basisu_lowlevel_xubc7_transcoder transcoder;

        status = transcoder.transcode_image(
            src_tex_format,
            (transcoder_texture_format)target_format,
            &temp_output_blocks[0], output_blocks_buf_size_in_blocks_or_pixels,
            &temp_comp_data[0], temp_comp_data.size(),
            src_num_blocks_x, src_num_blocks_y, orig_width, orig_height, level_index,
            slice_offset, slice_length,
            decode_flags,
            has_alpha,
            is_video,
            output_row_pitch_in_blocks_or_pixels,
            nullptr,
            output_rows_in_pixels,
            channel0, channel1);
	}
    else if (basis_tex_format_is_astc_ldr(src_tex_format) || basis_tex_format_is_xuastc_ldr(src_tex_format))
    {
        basisu_lowlevel_xuastc_ldr_transcoder transcoder;

        status = transcoder.transcode_image(
            src_tex_format, use_astc_srgb_decode_profile,
            (transcoder_texture_format)target_format,
            &temp_output_blocks[0], output_blocks_buf_size_in_blocks_or_pixels,
            &temp_comp_data[0], temp_comp_data.size(),
            src_num_blocks_x, src_num_blocks_y, orig_width, orig_height, level_index,
            slice_offset, slice_length,
            decode_flags,
            has_alpha,
            is_video,
            output_row_pitch_in_blocks_or_pixels,
            nullptr,
            output_rows_in_pixels,
            channel0, channel1);
    }
	else if (src_tex_format == basis_tex_format::cUASTC_HDR_4x4)
	{
		basisu_lowlevel_uastc_hdr_4x4_transcoder transcoder;

    	status = transcoder.transcode_image(
        	(transcoder_texture_format)target_format,
        	&temp_output_blocks[0], output_blocks_buf_size_in_blocks_or_pixels,
        	&temp_comp_data[0], temp_comp_data.size(),
        	src_num_blocks_x, src_num_blocks_y, orig_width, orig_height, level_index,
        	slice_offset, slice_length,
        	decode_flags,
        	has_alpha,
        	is_video,
        	output_row_pitch_in_blocks_or_pixels,
        	nullptr,
        	output_rows_in_pixels,
        	channel0, channel1);
	}
    else if (src_tex_format == basis_tex_format::cASTC_HDR_6x6)
    {
        basisu_lowlevel_astc_hdr_6x6_transcoder transcoder;

        status = transcoder.transcode_image(
            (transcoder_texture_format)target_format,
            &temp_output_blocks[0], output_blocks_buf_size_in_blocks_or_pixels,
            &temp_comp_data[0], temp_comp_data.size(),
            src_num_blocks_x, src_num_blocks_y, orig_width, orig_height, level_index,
            slice_offset, slice_length,
            decode_flags,
            has_alpha,
            is_video,
            output_row_pitch_in_blocks_or_pixels,
            nullptr,
            output_rows_in_pixels,
            channel0, channel1);
    }
    else if (src_tex_format == basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE)
    {
        basisu_lowlevel_uastc_hdr_6x6_intermediate_transcoder transcoder;

        status = transcoder.transcode_image(
            (transcoder_texture_format)target_format,
            &temp_output_blocks[0], output_blocks_buf_size_in_blocks_or_pixels,
            &temp_comp_data[0], temp_comp_data.size(),
            src_num_blocks_x, src_num_blocks_y, orig_width, orig_height, level_index,
            slice_offset, slice_length,
            decode_flags,
            has_alpha,
            is_video,
            output_row_pitch_in_blocks_or_pixels,
            nullptr,
            output_rows_in_pixels,
            channel0, channel1);
    }
	else if (src_tex_format == basis_tex_format::cUASTC_LDR_4x4)
	{
    	basisu_lowlevel_uastc_ldr_4x4_transcoder transcoder;

    	status = transcoder.transcode_image(
        	(transcoder_texture_format)target_format,
        	&temp_output_blocks[0], output_blocks_buf_size_in_blocks_or_pixels,
        	&temp_comp_data[0], temp_comp_data.size(),
        	src_num_blocks_x, src_num_blocks_y, orig_width, orig_height, level_index,
        	slice_offset, slice_length,
        	decode_flags,
        	has_alpha,
        	is_video,
        	output_row_pitch_in_blocks_or_pixels,
        	nullptr,
        	output_rows_in_pixels,
        	channel0, channel1);
	}
    else
    {
        // Unsupported source format (e.g. ETC1S): status stays false.
    }

    if (!status)
    {
#if BASISU_DEBUG_PRINTF
        printf("transcode_uastc_image2: basisu_lowlevel_uastc_transcoder::transcode_image failed\n");
#endif
        return false;
    }

    if (!copy_to_jsbuffer(output_blocks, temp_output_blocks))
        return false;

    return true;
}

// Previous API - prefer transcode_uastc_image2(), which allows the caller to control the ASTC decode profile (srgb/linear) for XUASTC/ASTC.
bool transcode_uastc_image(
    uint32_t basis_tex_format_int,
    uint32_t target_format_int, // see transcoder_texture_format
    const emscripten::val& output_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
    const emscripten::val& compressed_data,
    uint32_t src_num_blocks_x, uint32_t src_num_blocks_y, uint32_t orig_width, uint32_t orig_height, uint32_t level_index,
    uint32_t slice_offset, uint32_t slice_length,
    uint32_t decode_flags, // see cDecodeFlagsPVRTCDecodeToNextPow2 etc.
    bool has_alpha,
    bool is_video,
    uint32_t output_row_pitch_in_blocks_or_pixels,
    uint32_t output_rows_in_pixels,
    int channel0, int channel1)
{
    // Just assume sRGB decode profile - which is the compressor's default.
    const bool use_astc_srgb_decode_profile = true;

    return transcode_uastc_image2(
        basis_tex_format_int, use_astc_srgb_decode_profile,
        target_format_int, // see transcoder_texture_format
        output_blocks, output_blocks_buf_size_in_blocks_or_pixels,
        compressed_data,
        src_num_blocks_x, src_num_blocks_y, orig_width, orig_height, level_index,
        slice_offset, slice_length,
        decode_flags, // see cDecodeFlagsPVRTCDecodeToNextPow2 etc.
        has_alpha,
        is_video,
        output_row_pitch_in_blocks_or_pixels,
        output_rows_in_pixels,
        channel0, channel1);
}

// transcoder_tex_fmt is transcoder_texture_format
uint32_t get_bytes_per_block_or_pixel(uint32_t transcoder_tex_fmt)
{
    assert(transcoder_tex_fmt < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats);
    if (transcoder_tex_fmt >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
        return 0;
    return basis_get_bytes_per_block_or_pixel(static_cast<transcoder_texture_format>(transcoder_tex_fmt));
}

// transcoder_tex_fmt is transcoder_texture_format
bool format_has_alpha(uint32_t transcoder_tex_fmt)
{
    assert(transcoder_tex_fmt < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats);
    if (transcoder_tex_fmt >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
        return false;
    return basis_transcoder_format_has_alpha(static_cast<transcoder_texture_format>(transcoder_tex_fmt));
}

// transcoder_tex_fmt is transcoder_texture_format
bool format_is_hdr(uint32_t transcode_tex_fmt)
{
    assert(transcode_tex_fmt < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats);
    if (transcode_tex_fmt >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
        return false;
	return basis_transcoder_format_is_hdr(static_cast<transcoder_texture_format>(transcode_tex_fmt));
}

// transcoder_tex_fmt is transcoder_texture_format
bool format_is_ldr(uint32_t transcode_tex_fmt)
{
    assert(transcode_tex_fmt < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats);
    if (transcode_tex_fmt >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
        return false;
    return !basis_transcoder_format_is_hdr(static_cast<transcoder_texture_format>(transcode_tex_fmt));
}

// transcoder_tex_fmt is transcoder_texture_format
bool format_is_uncompressed(uint32_t transcoder_tex_fmt)
{
    assert(transcoder_tex_fmt < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats);
    if (transcoder_tex_fmt >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
        return false;
    return basis_transcoder_format_is_uncompressed(static_cast<transcoder_texture_format>(transcoder_tex_fmt));
}

// transcoder_tex_fmt is transcoder_texture_format, file_fmt is basis_tex_fmt
bool is_format_supported(uint32_t transcoder_tex_fmt, uint32_t file_fmt)
{
    assert(transcoder_tex_fmt < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats);
    assert(file_fmt < (uint32_t)basis_tex_format::cTotalFormats);
    if ((transcoder_tex_fmt >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats) || (file_fmt >= (uint32_t)basis_tex_format::cTotalFormats))
        return false;
    return basis_is_format_supported(static_cast<transcoder_texture_format>(transcoder_tex_fmt), static_cast<basis_tex_format>(file_fmt));
}

// basis_will_deblock(): XUASTC LDR / ASTC LDR sources, the container-less low-level policy (no file, so no DeblockFilterID key: with neither deblocking
// flag, 10x8 and larger blocks deblock). Files follow their key instead: BasisFile.willDeblock() / KTX2File.willDeblock(). True if transcoding file_fmt
// (basis_tex_format) to transcoder_tex_fmt with decode_flags applies the CPU deblocking filter. False for out of range values.
bool will_deblock(uint32_t transcoder_tex_fmt, uint32_t file_fmt, uint32_t decode_flags)
{
    if ((transcoder_tex_fmt >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats) || (file_fmt >= (uint32_t)basis_tex_format::cTotalFormats))
        return false;
    return basis_will_deblock(static_cast<transcoder_texture_format>(transcoder_tex_fmt), static_cast<basis_tex_format>(file_fmt), decode_flags);
}

// transcoder_tex_fmt is transcoder_texture_format
uint32_t get_format_block_width(uint32_t transcoder_tex_fmt)
{
    assert(transcoder_tex_fmt < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats);
    if (transcoder_tex_fmt >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
        return 0;
    return basis_get_block_width(static_cast<transcoder_texture_format>(transcoder_tex_fmt));
}

// fmt is transcoder_texture_format
uint32_t get_format_block_height(uint32_t transcoder_tex_fmt)
{
    assert(transcoder_tex_fmt < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats);
    if (transcoder_tex_fmt >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats)
        return 0;
    return basis_get_block_height(static_cast<transcoder_texture_format>(transcoder_tex_fmt));
}

// file_fmt is basis_tex_format
uint32_t get_basis_tex_format_block_width(uint32_t file_fmt) 
{
    assert(file_fmt < (uint32_t)basis_tex_format::cTotalFormats);
    if (file_fmt >= (uint32_t)basis_tex_format::cTotalFormats)
        return 0;
    return basis_tex_format_get_block_width(static_cast<basis_tex_format>(file_fmt));
}

// file_fmt is basis_tex_format
uint32_t get_basis_tex_format_block_height(uint32_t file_fmt)
{
    assert(file_fmt < (uint32_t)basis_tex_format::cTotalFormats);
    if (file_fmt >= (uint32_t)basis_tex_format::cTotalFormats)
        return 0;
    return basis_tex_format_get_block_height(static_cast<basis_tex_format>(file_fmt));
}

// file_fmt is basis_tex_format
bool is_basis_tex_format_hdr(uint32_t file_fmt)
{
    assert(file_fmt < (uint32_t)basis_tex_format::cTotalFormats);
    if (file_fmt >= (uint32_t)basis_tex_format::cTotalFormats)
        return false;
    return basis_tex_format_is_hdr((basis_tex_format)file_fmt);
}

// file_fmt is basis_tex_format
bool is_basis_tex_format_ldr(uint32_t file_fmt)
{
    assert(file_fmt < (uint32_t)basis_tex_format::cTotalFormats);
    if (file_fmt >= (uint32_t)basis_tex_format::cTotalFormats)
        return false;
    return basis_tex_format_is_ldr((basis_tex_format)file_fmt);
}

// file_fmt is basis_tex_format
bool is_basis_tex_format_xuastc_ldr(uint32_t file_fmt)
{
    assert(file_fmt < (uint32_t)basis_tex_format::cTotalFormats);
    if (file_fmt >= (uint32_t)basis_tex_format::cTotalFormats)
        return false;
    return basis_tex_format_is_xuastc_ldr((basis_tex_format)file_fmt);
}

// file_fmt is basis_tex_format
bool is_basis_tex_format_xubc7(uint32_t file_fmt)
{
    assert(file_fmt < (uint32_t)basis_tex_format::cTotalFormats);
    if (file_fmt >= (uint32_t)basis_tex_format::cTotalFormats)
        return false;
    return basis_tex_format_is_xubc7((basis_tex_format)file_fmt);
}

// file_fmt is basis_tex_format
bool is_basis_tex_format_astc_ldr(uint32_t file_fmt)
{
    assert(file_fmt < (uint32_t)basis_tex_format::cTotalFormats);
    if (file_fmt >= (uint32_t)basis_tex_format::cTotalFormats)
        return false;
    return basis_tex_format_is_astc_ldr((basis_tex_format)file_fmt);
}

// Returns transcoder_texture_format, file_fmt is basis_tex_format.
// // Returns the best ASTC texture format to use given any basis_tex_format (the one with the proper block size).
// Use get_transcoder_texture_format_from_basis_tex_format() instead (same thing). Here for backwards compat.
uint32_t get_transcoder_texture_format_from_xuastc_or_astc_ldr_basis_tex_format(uint32_t file_fmt)
{
    assert(file_fmt < (uint32_t)basis_tex_format::cTotalFormats);
    if (file_fmt >= (uint32_t)basis_tex_format::cTotalFormats)
        return (uint32_t)transcoder_texture_format::cTFTotalTextureFormats;
    return (uint32_t)basis_get_transcoder_texture_format_from_xuastc_or_astc_ldr_basis_tex_format(static_cast<basis_tex_format>(file_fmt));
}

// Same as get_transcoder_texture_format_from_xuastc_or_astc_ldr_basis_tex_format(), just a smaller name, works with any basis_tex_format.
// Returns the best ASTC texture format to use given any basis_tex_format (the one with the proper block size).
// Returns transcoder_texture_format, file_fmt is basis_tex_format.
uint32_t get_transcoder_texture_format_from_basis_tex_format(uint32_t file_fmt)
{
    assert(file_fmt < (uint32_t)basis_tex_format::cTotalFormats);
    if (file_fmt >= (uint32_t)basis_tex_format::cTotalFormats)
        return (uint32_t)transcoder_texture_format::cTFTotalTextureFormats;
    return (uint32_t)basis_get_transcoder_texture_format_from_basis_tex_format(static_cast<basis_tex_format>(file_fmt));
}

uint32_t convert_float_to_half(float f)
{
	return basist::float_to_half(f);
}

float convert_half_to_float(uint32_t h)
{
	assert(h < 65536);
	return basist::half_to_float(h);
}

void set_debug_flags_wrapper(uint32_t flags)
{
	basist::set_debug_flags(flags);
}

uint32_t get_debug_flags_wrapper()
{
	return basist::get_debug_flags();
}

// JS: getBuildInfo(). Returns a human-readable version, module variant, and build timestamp string for this WASM module
// (e.g. "basis_universal 03.00 [encoder, WASM64, SIMD, threads] (Dec 16 2026 16:58:12)"). Safe to call before or after initializeBasis().
static std::string get_build_info()
{
	return std::string(
		"basis_universal " BASISD_VERSION_STRING " ["
#if BASISU_SUPPORT_ENCODING
		"encoder"
#else
		"transcoder"
#endif
#ifdef __wasm64__
		", WASM64"
#else
		", WASM32"
#endif
#if BASISD_TRANSCODER_SIMD
		", SIMD"
#else
		", no-SIMD"
#endif
#if defined(WASM_THREADS_ENABLED) && WASM_THREADS_ENABLED
		", threads"
#else
		", single-threaded"
#endif
#ifndef NDEBUG
		", DEBUG"
#endif
		"] (" __DATE__ " " __TIME__ ")");
}

#if BASISU_SUPPORT_ENCODING
// file_fmt is basis_tex_format. True if basis_encoder.setLRDOLevel() (the unified LRDO level) has an effect when encoding to this format in this build:
// XUBC7 always (its RDO is always compiled in), XUASTC LDR and plain ASTC LDR (LZ-RDO) 4x4-12x12 only if XUASTC LDR LRDO is compiled in (BASISU_SUPPORT_XUASTC_LDR_LRDO=1),
// false for every other format (and for an invalid format value).
static bool is_lrdo_supported(uint32_t file_fmt)
{
	if (file_fmt >= (uint32_t)basis_tex_format::cTotalFormats)
		return false;

	const basis_tex_format fmt = (basis_tex_format)file_fmt;
	if (basis_tex_format_is_xubc7(fmt))
		return true;
	// XUASTC LDR, and plain ASTC LDR (the ASTC LZ-RDO stage, which reuses the XUASTC LDR RDO machinery)
	if (basis_tex_format_is_xuastc_ldr(fmt) || basis_tex_format_is_astc_ldr(fmt))
		return basisu::astc_ldr::is_xuastc_ldr_rdo_supported();
	return false;
}

// XUASTC LDR RDO tuning helpers (basis_encoder.setXUASTCLDRRDOTuning() etc.)

// The tuning defaults as a JSON object string: {"lambda_scale":1,"seam_weight":0.5,...} (the valid names and their defaults)
static std::string get_xuastc_ldr_rdo_tuning_defaults()
{
	return basisu::astc_ldr::xuastc_ldr_rdo_tuning().get_json();
}

static std::string get_xuastc_ldr_rdo_tuning_names()
{
	std::string s;
	for (uint32_t i = 0; i < basisu::astc_ldr::xuastc_ldr_rdo_tuning::get_num_values(); i++)
	{
		if (i)
			s += ", ";
		s += basisu::astc_ldr::xuastc_ldr_rdo_tuning::get_value_name(i);
	}
	return s;
}
#endif

EMSCRIPTEN_BINDINGS(basis_codec) {
  // initializeBasis(): one-time global init, creates no job pool (single threaded).
  function("initializeBasis", &basis_init);

  // Global job pool (threaded encoder and transcoder builds only; elsewhere these do nothing and getGlobalJobPoolThreads() returns 0). n = # of EXTRA worker threads, 0 = no pool,
  // clamped to BASISU_WASM_PTHREAD_POOL_SIZE. Used by basis_encoder.controlThreading(true) and BasisFile/KTX2File/DDSFile/ImageFile/HDRImage.transcodeImageWithFlags() with cDecodeFlagsAllowJobPool.
  // initializeBasisMT(n): initializeBasis() + setGlobalJobPoolThreads(n).
  // setGlobalJobPoolThreads(n): creates/resizes/deletes the pool (no-op if unchanged). Returns false if refused (not initialized, or the pool is in use).
  // getGlobalJobPoolThreads(): the pool's # of extra worker threads (0 = no pool).
  function("initializeBasisMT", &basis_init_mt);
  function("setGlobalJobPoolThreads", &set_global_job_pool_threads);
  function("getGlobalJobPoolThreads", &get_global_job_pool_threads);

  // The max # of extra worker threads the global job pool may use (the Emscripten pthread pool size in threaded encoder and transcoder builds, 0 in all other builds).
  constant("BASISU_WASM_PTHREAD_POOL_SIZE", (uint32_t)BASISU_WASM_PTHREAD_POOL_SIZE);
  
  function("setDebugFlags", &set_debug_flags_wrapper);
  function("getDebugFlags", &get_debug_flags_wrapper);

  // getBuildInfo(): returns the version, module variant (encoder/transcoder, WASM64/WASM32, SIMD/no-SIMD, threads/single-threaded), and compile-time build date/time string.
  function("getBuildInfo", &get_build_info);

#if BASISU_SUPPORT_ENCODING  
  function("listConvars",  &basisu::list_convars);
  function("printConvar",  &basisu::print_convar);
  function("resetConvar",  &basisu::reset_convar);
  function("setConvar",    &basisu::set_convar);

  // isLRDOSupported(basis_tex_format): true if the unified LRDO level (basis_encoder.setLRDOLevel()) is used when encoding to this format in this
  // build: XUBC7 always, XUASTC LDR and plain ASTC LDR (LZ RDO) 4x4-12x12 only if XUASTC LDR LRDO is compiled in (BASISU_SUPPORT_XUASTC_LDR_LRDO=1;
  // otherwise a nonzero level is ignored for them and the encoder prints a warning), false for every other format.
  function("isLRDOSupported", &is_lrdo_supported);

  // The XUASTC LDR RDO low-level tuning values' names and defaults, as a JSON object string (see basis_encoder.setXUASTCLDRRDOTuning()).
  function("getXUASTCLDRRDOTuningDefaults", &get_xuastc_ldr_rdo_tuning_defaults);

  // Switch between untouched reference PSNR/PSNR-HVS oracle (false) and fast bitwise-exact path (true).
  function("getUseFastMetrics", &basisu::basisu_get_use_fast_metrics);
  function("setUseFastMetrics", &basisu::basisu_set_use_fast_metrics);
#endif  
    
  // Expose BasisFileDesc structure
  value_object<basis_file_desc>("BasisFileDesc")
      .field("version", &basis_file_desc::m_version)
      .field("usPerFrame", &basis_file_desc::m_us_per_frame)
      .field("totalImages", &basis_file_desc::m_total_images)
      .field("userdata0", &basis_file_desc::m_userdata0)
      .field("userdata1", &basis_file_desc::m_userdata1)
      .field("texFormat", &basis_file_desc::m_tex_format)
      .field("texType", &basis_file_desc::m_tex_type)
      .field("yFlipped", &basis_file_desc::m_y_flipped)
      .field("srgb", &basis_file_desc::m_srgb)
      .field("hasAlphaSlices", &basis_file_desc::m_has_alpha_slices)
      .field("numEndpoints", &basis_file_desc::m_num_endpoints)
      .field("endpointPaletteOfs", &basis_file_desc::m_endpoint_palette_ofs)
      .field("endpointPaletteLen", &basis_file_desc::m_endpoint_palette_len)
      .field("numSelectors", &basis_file_desc::m_num_selectors)
      .field("selectorPaletteOfs", &basis_file_desc::m_selector_palette_ofs)
      .field("selectorPaletteLen", &basis_file_desc::m_selector_palette_len)
      .field("tablesOfs", &basis_file_desc::m_tables_ofs)
      .field("tablesLen", &basis_file_desc::m_tables_len)
      .field("blockWidth", &basis_file_desc::m_block_width)
      .field("blockHeight", &basis_file_desc::m_block_height)
    ;

  // Expose BasisImageDesc structure
  value_object<basis_image_desc>("BasisImageDesc")
    .field("origWidth", &basis_image_desc::m_orig_width)
    .field("origHeight", &basis_image_desc::m_orig_height)
    .field("numBlocksX", &basis_image_desc::m_num_blocks_x)
    .field("numBlocksY", &basis_image_desc::m_num_blocks_y)
    .field("numLevels", &basis_image_desc::m_num_levels)
    .field("blockWidth", &basis_image_desc::m_block_width)
    .field("blockHeight", &basis_image_desc::m_block_height)
    .field("alphaFlag", &basis_image_desc::m_alpha_flag)
    .field("iframeFlag", &basis_image_desc::m_iframe_flag)
    ;

  // Expose BasisImageLevelDesc structure
  value_object<basis_image_level_desc>("BasisImageLevelDesc")
    .field("rgbFileOfs", &basis_image_level_desc::m_rgb_file_ofs)
    .field("rgbFileLen", &basis_image_level_desc::m_rgb_file_len)
    .field("alphaFileOfs", &basis_image_level_desc::m_alpha_file_ofs)
    .field("alphaFileLen", &basis_image_level_desc::m_alpha_file_len)
    ;

  // Expose some key enums to JavaScript code.

  // enum class transcoder_texture_format
  enum_<transcoder_texture_format>("transcoder_texture_format")
        .value("cTFETC1_RGB", transcoder_texture_format::cTFETC1_RGB)
        .value("cTFETC2_RGBA", transcoder_texture_format::cTFETC2_RGBA) // ETC2 RGBA (EAC alpha + color; the C++ alias cTFETC2); the opaque 8-byte format is cTFETC2_RGB
        .value("cTFBC1_RGB", transcoder_texture_format::cTFBC1_RGB)
        .value("cTFBC3_RGBA", transcoder_texture_format::cTFBC3_RGBA)
        .value("cTFBC4_R", transcoder_texture_format::cTFBC4_R)
        .value("cTFBC5_RG", transcoder_texture_format::cTFBC5_RG)
        .value("cTFBC7_RGBA", transcoder_texture_format::cTFBC7_RGBA)
        .value("cTFPVRTC1_4_RGB", transcoder_texture_format::cTFPVRTC1_4_RGB)
        .value("cTFPVRTC1_4_RGBA", transcoder_texture_format::cTFPVRTC1_4_RGBA)
        .value("cTFASTC_4x4_RGBA", transcoder_texture_format::cTFASTC_4x4_RGBA)
        .value("cTFATC_RGB", transcoder_texture_format::cTFATC_RGB)
        .value("cTFATC_RGBA", transcoder_texture_format::cTFATC_RGBA)
        .value("cTFFXT1_RGB", transcoder_texture_format::cTFFXT1_RGB)
        .value("cTFPVRTC2_4_RGB", transcoder_texture_format::cTFPVRTC2_4_RGB)
        .value("cTFPVRTC2_4_RGBA", transcoder_texture_format::cTFPVRTC2_4_RGBA)
        .value("cTFETC2_EAC_R11", transcoder_texture_format::cTFETC2_EAC_R11)
        .value("cTFETC2_EAC_RG11", transcoder_texture_format::cTFETC2_EAC_RG11)
		.value("cTFBC6H", transcoder_texture_format::cTFBC6H)
		.value("cTFASTC_HDR_4x4_RGBA", transcoder_texture_format::cTFASTC_HDR_4x4_RGBA)
        .value("cTFRGBA32", transcoder_texture_format::cTFRGBA32)
        .value("cTFRGB565", transcoder_texture_format::cTFRGB565)
        .value("cTFBGR565", transcoder_texture_format::cTFBGR565)
        .value("cTFRGBA4444", transcoder_texture_format::cTFRGBA4444)
		.value("cTFRGB_HALF", transcoder_texture_format::cTFRGB_HALF)
		.value("cTFRGBA_HALF", transcoder_texture_format::cTFRGBA_HALF)
		.value("cTFRGB_9E5", transcoder_texture_format::cTFRGB_9E5)
        .value("cTFASTC_HDR_6x6_RGBA", transcoder_texture_format::cTFASTC_HDR_6x6_RGBA)
        .value("cTFASTC_LDR_5x4_RGBA", transcoder_texture_format::cTFASTC_LDR_5x4_RGBA)
        .value("cTFASTC_LDR_5x5_RGBA", transcoder_texture_format::cTFASTC_LDR_5x5_RGBA)
        .value("cTFASTC_LDR_6x5_RGBA", transcoder_texture_format::cTFASTC_LDR_6x5_RGBA)
        .value("cTFASTC_LDR_6x6_RGBA", transcoder_texture_format::cTFASTC_LDR_6x6_RGBA)
        .value("cTFASTC_LDR_8x5_RGBA", transcoder_texture_format::cTFASTC_LDR_8x5_RGBA)
        .value("cTFASTC_LDR_8x6_RGBA", transcoder_texture_format::cTFASTC_LDR_8x6_RGBA)
        .value("cTFASTC_LDR_10x5_RGBA", transcoder_texture_format::cTFASTC_LDR_10x5_RGBA)
        .value("cTFASTC_LDR_10x6_RGBA", transcoder_texture_format::cTFASTC_LDR_10x6_RGBA)
        .value("cTFASTC_LDR_8x8_RGBA", transcoder_texture_format::cTFASTC_LDR_8x8_RGBA)
        .value("cTFASTC_LDR_10x8_RGBA", transcoder_texture_format::cTFASTC_LDR_10x8_RGBA)
        .value("cTFASTC_LDR_10x10_RGBA", transcoder_texture_format::cTFASTC_LDR_10x10_RGBA)
        .value("cTFASTC_LDR_12x10_RGBA", transcoder_texture_format::cTFASTC_LDR_12x10_RGBA)
        .value("cTFASTC_LDR_12x12_RGBA", transcoder_texture_format::cTFASTC_LDR_12x12_RGBA)
        .value("cTFETC2_RGB", transcoder_texture_format::cTFETC2_RGB)
        // ASTC HDR 5x4-12x12: the native (copy) targets of the standard ASTC HDR KTX2 files of the same block size (cASTC_HDR_5x4-cASTC_HDR_12x12)
        .value("cTFASTC_HDR_5x4_RGBA", transcoder_texture_format::cTFASTC_HDR_5x4_RGBA)
        .value("cTFASTC_HDR_5x5_RGBA", transcoder_texture_format::cTFASTC_HDR_5x5_RGBA)
        .value("cTFASTC_HDR_6x5_RGBA", transcoder_texture_format::cTFASTC_HDR_6x5_RGBA)
        .value("cTFASTC_HDR_8x5_RGBA", transcoder_texture_format::cTFASTC_HDR_8x5_RGBA)
        .value("cTFASTC_HDR_8x6_RGBA", transcoder_texture_format::cTFASTC_HDR_8x6_RGBA)
        .value("cTFASTC_HDR_10x5_RGBA", transcoder_texture_format::cTFASTC_HDR_10x5_RGBA)
        .value("cTFASTC_HDR_10x6_RGBA", transcoder_texture_format::cTFASTC_HDR_10x6_RGBA)
        .value("cTFASTC_HDR_8x8_RGBA", transcoder_texture_format::cTFASTC_HDR_8x8_RGBA)
        .value("cTFASTC_HDR_10x8_RGBA", transcoder_texture_format::cTFASTC_HDR_10x8_RGBA)
        .value("cTFASTC_HDR_10x10_RGBA", transcoder_texture_format::cTFASTC_HDR_10x10_RGBA)
        .value("cTFASTC_HDR_12x10_RGBA", transcoder_texture_format::cTFASTC_HDR_12x10_RGBA)
        .value("cTFASTC_HDR_12x12_RGBA", transcoder_texture_format::cTFASTC_HDR_12x12_RGBA)
        .value("cTFBC2_RGBA", transcoder_texture_format::cTFBC2_RGBA)
        .value("cTFTotalTextureFormats", transcoder_texture_format::cTFTotalTextureFormats)
    ;

    // Expose some useful transcoder_texture_format helper functions
    function("getBytesPerBlockOrPixel", &::get_bytes_per_block_or_pixel);
    function("formatHasAlpha", &format_has_alpha);
	function("formatIsHDR", &format_is_hdr);
    function("formatIsLDR", &format_is_ldr);
    function("formatIsUncompressed", &format_is_uncompressed);
    function("isFormatSupported", &is_format_supported);
    function("willDeblock", &will_deblock);
    function("getFormatBlockWidth", &get_format_block_width);
    function("getFormatBlockHeight", &get_format_block_height);

    function("getBasisTexFormatBlockWidth", &get_basis_tex_format_block_width);
    function("getBasisTexFormatBlockHeight", &get_basis_tex_format_block_height);

    function("isBasisTexFormatHDR", &is_basis_tex_format_hdr);
    function("isBasisTexFormatLDR", &is_basis_tex_format_ldr);
    function("isBasisTexFormatXUASTCLDR", &is_basis_tex_format_xuastc_ldr);
    function("isBasisTexFormatXUBC7", &is_basis_tex_format_xubc7);
    function("isBasisTexFormatASTCLDR", &is_basis_tex_format_astc_ldr);
    function("getTranscoderTextureFormatFromXUASTCOrASTCLDRBasisTexFormat", &get_transcoder_texture_format_from_xuastc_or_astc_ldr_basis_tex_format); 
    function("getTranscoderTextureFormatFromBasisTexFormat", &get_transcoder_texture_format_from_basis_tex_format);
    	
	function("convertFloatToHalf", &convert_float_to_half);
	function("convertHalfToFloat", &convert_half_to_float);

    // Expose enum basis_texture_type
    enum_<basis_texture_type>("basis_texture_type")
    .value("cBASISTexType2D", cBASISTexType2D)
        .value("cBASISTexType2DArray", cBASISTexType2DArray)
        .value("cBASISTexTypeCubemapArray", cBASISTexTypeCubemapArray)
        .value("cBASISTexTypeVideoFrames", cBASISTexTypeVideoFrames)
        .value("cBASISTexTypeVolume", cBASISTexTypeVolume)
        .value("cBASISTexTypeTotal", cBASISTexTypeTotal)
    ;

    // Expose enum basis_tex_format - supported KTX2/.basis texture types.
    enum_<basis_tex_format>("basis_tex_format")
        .value("cETC1S", basis_tex_format::cETC1S)
        .value("cUASTC4x4", basis_tex_format::cUASTC_LDR_4x4) // name has changed, keeping for backwards compat
        .value("cUASTC_LDR_4x4", basis_tex_format::cUASTC_LDR_4x4)
        .value("cUASTC_HDR_4x4", basis_tex_format::cUASTC_HDR_4x4)
        .value("cASTC_HDR_6x6", basis_tex_format::cASTC_HDR_6x6)
        .value("cUASTC_HDR_6x6_INTERMEDIATE", basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE)
        .value("cUASTC_HDR_6x6", basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE) // the correct name
        .value("cASTC_HDR_6x6_INTERMEDIATE", basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE) // was misnamed in previous release, keeping for backwards compat
        // XUASTC LDR 4x4-12x12
        .value("cXUASTC_LDR_4x4", basis_tex_format::cXUASTC_LDR_4x4)
        .value("cXUASTC_LDR_5x4", basis_tex_format::cXUASTC_LDR_5x4)
        .value("cXUASTC_LDR_5x5", basis_tex_format::cXUASTC_LDR_5x5)
        .value("cXUASTC_LDR_6x5", basis_tex_format::cXUASTC_LDR_6x5)
        .value("cXUASTC_LDR_6x6", basis_tex_format::cXUASTC_LDR_6x6)
        .value("cXUASTC_LDR_8x5", basis_tex_format::cXUASTC_LDR_8x5)
        .value("cXUASTC_LDR_8x6", basis_tex_format::cXUASTC_LDR_8x6)
        .value("cXUASTC_LDR_10x5", basis_tex_format::cXUASTC_LDR_10x5)
        .value("cXUASTC_LDR_10x6", basis_tex_format::cXUASTC_LDR_10x6)
        .value("cXUASTC_LDR_8x8", basis_tex_format::cXUASTC_LDR_8x8)
        .value("cXUASTC_LDR_10x8", basis_tex_format::cXUASTC_LDR_10x8)
        .value("cXUASTC_LDR_10x10", basis_tex_format::cXUASTC_LDR_10x10)
        .value("cXUASTC_LDR_12x10", basis_tex_format::cXUASTC_LDR_12x10)
        .value("cXUASTC_LDR_12x12", basis_tex_format::cXUASTC_LDR_12x12)
        // ASTC LDR 4x4-12x12
        .value("cASTC_LDR_4x4", basis_tex_format::cASTC_LDR_4x4)
        .value("cASTC_LDR_5x4", basis_tex_format::cASTC_LDR_5x4)
        .value("cASTC_LDR_5x5", basis_tex_format::cASTC_LDR_5x5)
        .value("cASTC_LDR_6x5", basis_tex_format::cASTC_LDR_6x5)
        .value("cASTC_LDR_6x6", basis_tex_format::cASTC_LDR_6x6)
        .value("cASTC_LDR_8x5", basis_tex_format::cASTC_LDR_8x5)
        .value("cASTC_LDR_8x6", basis_tex_format::cASTC_LDR_8x6)
        .value("cASTC_LDR_10x5", basis_tex_format::cASTC_LDR_10x5)
        .value("cASTC_LDR_10x6", basis_tex_format::cASTC_LDR_10x6)
        .value("cASTC_LDR_8x8", basis_tex_format::cASTC_LDR_8x8)
        .value("cASTC_LDR_10x8", basis_tex_format::cASTC_LDR_10x8)
        .value("cASTC_LDR_10x10", basis_tex_format::cASTC_LDR_10x10)
        .value("cASTC_LDR_12x10", basis_tex_format::cASTC_LDR_12x10)
        .value("cASTC_LDR_12x12", basis_tex_format::cASTC_LDR_12x12)
		// XUBC7
		.value("cXUBC7", basis_tex_format::cXUBC7)
		// Standard BC1-5/BC7 KTX2 files (KTX2-read-only: not valid for .basis files or the encoder)
		.value("cBC1", basis_tex_format::cBC1)
		.value("cBC2", basis_tex_format::cBC2)
		.value("cBC3", basis_tex_format::cBC3)
		.value("cBC4", basis_tex_format::cBC4)
		.value("cBC5", basis_tex_format::cBC5)
		.value("cBC7", basis_tex_format::cBC7)
		.value("cBC6H", basis_tex_format::cBC6H)
		// Standard ASTC HDR 4x4 KTX2 files (vkFormat ASTC_4x4_SFLOAT_BLOCK, DFD color model ASTC; KTX2-read-only like the BC formats)
		.value("cASTC_HDR_4x4", basis_tex_format::cASTC_HDR_4x4)
		// Standard ASTC HDR KTX2 files at the other 2D block sizes (vkFormat ASTC_WxH_SFLOAT_BLOCK, DFD color model ASTC; KTX2-read-only like cASTC_HDR_4x4)
		.value("cASTC_HDR_5x4", basis_tex_format::cASTC_HDR_5x4)
		.value("cASTC_HDR_5x5", basis_tex_format::cASTC_HDR_5x5)
		.value("cASTC_HDR_6x5", basis_tex_format::cASTC_HDR_6x5)
		.value("cASTC_HDR_8x5", basis_tex_format::cASTC_HDR_8x5)
		.value("cASTC_HDR_8x6", basis_tex_format::cASTC_HDR_8x6)
		.value("cASTC_HDR_10x5", basis_tex_format::cASTC_HDR_10x5)
		.value("cASTC_HDR_10x6", basis_tex_format::cASTC_HDR_10x6)
		.value("cASTC_HDR_8x8", basis_tex_format::cASTC_HDR_8x8)
		.value("cASTC_HDR_10x8", basis_tex_format::cASTC_HDR_10x8)
		.value("cASTC_HDR_10x10", basis_tex_format::cASTC_HDR_10x10)
		.value("cASTC_HDR_12x10", basis_tex_format::cASTC_HDR_12x10)
		.value("cASTC_HDR_12x12", basis_tex_format::cASTC_HDR_12x12)
    ;

  // .basis file transcoder object. If all you want to do is transcode already encoded .basis files, this is all you really need.
  class_<basis_file>("BasisFile")
    .constructor<const emscripten::val&>()
    .function("isValid", optional_override([](basis_file& self) {
      return self.isValid();
    }))
    .function("close", optional_override([](basis_file& self) {
      return self.close();
    }))
    .function("getHasAlpha", optional_override([](basis_file& self) {
      return self.getHasAlpha();
    }))
    .function("getBasisTexFormat", optional_override([](basis_file& self) {
      return self.getBasisTexFormat();
    }))
    .function("isUASTC_LDR_4x4", optional_override([](basis_file& self) {
      return self.isUASTC_LDR_4x4();
    }))
    .function("isUASTC", optional_override([](basis_file& self) {
      return self.isUASTC_LDR_4x4();
    }))
    .function("isETC1S", optional_override([](basis_file& self) {
      return self.isETC1S();
    }))
	.function("isHDR", optional_override([](basis_file& self) {
      return self.isHDR();
    }))
    .function("isHDR4x4", optional_override([](basis_file& self) {
      return self.isHDR4x4();
    }))
    .function("isHDR6x6", optional_override([](basis_file& self) {
      return self.isHDR6x6();
    }))
      .function("isLDR", optional_override([](basis_file& self) {
      return self.isLDR();
    }))
    .function("isASTC_LDR", optional_override([](basis_file& self) {
      return self.isASTC_LDR();
    }))
    .function("isXUASTC_LDR", optional_override([](basis_file& self) {
      return self.isXUASTC_LDR();
    }))
	.function("isXUBC7", optional_override([](basis_file& self) {
      return self.isXUBC7();
    }))
    .function("isBC", optional_override([](basis_file& self) {
      return self.isBC();
    }))
    .function("isSRGB", optional_override([](basis_file& self) {
      return self.isSRGB();
    }))
    .function("getTextureType", optional_override([](basis_file& self) {
      return self.getTextureType();
    }))
    .function("isVideo", optional_override([](basis_file& self) {
      return self.isVideo();
    }))
    .function("isTranscodeFormatSupported", optional_override([](basis_file& self, uint32_t format) {
      return self.isTranscodeFormatSupported(format);
    }))
    .function("hasKey", optional_override([](basis_file& self, std::string key_name) {
      return self.hasKey(key_name);
    }))
    .function("getTotalKeys", optional_override([](basis_file& self) {
      return self.getTotalKeys();
    }))
    .function("getKey", optional_override([](basis_file& self, uint32_t index) {
      return self.getKey(index);
    }))
    .function("getKeyValueSize", optional_override([](basis_file& self, std::string key_name) {
      return self.getKeyValueSize(key_name);
    }))
    .function("getKeyValue", optional_override([](basis_file& self, std::string key_name, const emscripten::val& dst) {
      return self.getKeyValue(key_name, dst);
    }))
    .function("getLDRHDRUpconversionNitMultiplier", optional_override([](basis_file& self) {
      return self.getLDRHDRUpconversionNitMultiplier();
    }))
    .function("getDeblockingFilterIndex", optional_override([](basis_file& self) {
      return self.getDeblockingFilterIndex();
    }))
    .function("willDeblock", optional_override([](basis_file& self, uint32_t format, uint32_t decode_flags) {
      return self.willDeblock(format, decode_flags);
    }))
    .function("getNumImages", optional_override([](basis_file& self) {
      return self.getNumImages();
    }))
    .function("getNumLevels", optional_override([](basis_file& self, uint32_t imageIndex) {
      return self.getNumLevels(imageIndex);
    }))
    .function("getImageWidth", optional_override([](basis_file& self, uint32_t imageIndex, uint32_t levelIndex) {
      return self.getImageWidth(imageIndex, levelIndex);
    }))
    .function("getImageHeight", optional_override([](basis_file& self, uint32_t imageIndex, uint32_t levelIndex) {
      return self.getImageHeight(imageIndex, levelIndex);
    }))
    .function("getBlockWidth", optional_override([](basis_file& self) {
      return self.getBlockWidth();
    }))
    .function("getBlockHeight", optional_override([](basis_file& self) {
      return self.getBlockHeight();
    }))
    // format is enum class transcoder_texture_format
    .function("getImageTranscodedSizeInBytes", optional_override([](basis_file& self, uint32_t imageIndex, uint32_t levelIndex, uint32_t format) {
      return self.getImageTranscodedSizeInBytes(imageIndex, levelIndex, format);
    }))
    .function("startTranscoding", optional_override([](basis_file& self) {
      return self.startTranscoding();
    }))
    // format is enum class transcoder_texture_format
    // transcodeImage/transcodeImageWithFlags: overloaded by argument count (embind dispatches on it): optional trailing (channel0, channel1),
    // pass both or neither; -1 = auto (the default), as on KTX2File/DDSFile and exportToDDS()/exportToKTX().
    .function("transcodeImage", optional_override([](basis_file& self, const emscripten::val& dst, uint32_t imageIndex, uint32_t levelIndex, uint32_t format, uint32_t unused, uint32_t getAlphaForOpaqueFormats) {
      return self.transcodeImage(dst, imageIndex, levelIndex, format, unused, getAlphaForOpaqueFormats);
    }))
    .function("transcodeImage", optional_override([](basis_file& self, const emscripten::val& dst, uint32_t imageIndex, uint32_t levelIndex, uint32_t format, uint32_t unused, uint32_t getAlphaForOpaqueFormats, int channel0, int channel1) {
      return self.transcodeImage(dst, imageIndex, levelIndex, format, unused, getAlphaForOpaqueFormats, channel0, channel1);
    }))
    .function("transcodeImageWithFlags", optional_override([](basis_file& self, const emscripten::val& dst, uint32_t imageIndex, uint32_t levelIndex, uint32_t format, uint32_t flags) {
      return self.transcodeImageWithFlags(dst, imageIndex, levelIndex, format, flags);
    }))
    .function("transcodeImageWithFlags", optional_override([](basis_file& self, const emscripten::val& dst, uint32_t imageIndex, uint32_t levelIndex, uint32_t format, uint32_t flags, int channel0, int channel1) {
      return self.transcodeImageWithFlagsAndChannels(dst, imageIndex, levelIndex, format, flags, channel0, channel1);
    }))
    .function("transcodeImageWithFlagsAndChannels", optional_override([](basis_file& self, const emscripten::val& dst, uint32_t imageIndex, uint32_t levelIndex, uint32_t format, uint32_t flags, int channel0, int channel1) {
      return self.transcodeImageWithFlagsAndChannels(dst, imageIndex, levelIndex, format, flags, channel0, channel1);
    }))
    // Returns low-level information about the basis file.
    .function("getFileDesc", optional_override([](basis_file& self) {
      return self.getFileDesc();
    }))
    // Returns low-level information about a specific image in a basis file. An image can contain 1 or more mipmap levels.
    .function("getImageDesc", optional_override([](basis_file& self, uint32_t imageIndex) {
      return self.getImageDesc(imageIndex);
    }))
    // Returns low-level information about a specific image mipmap level in a basis file.
    .function("getImageLevelDesc", optional_override([](basis_file& self, uint32_t imageIndex, uint32_t levelIndex) {
      return self.getImageLevelDesc(imageIndex, levelIndex);
    }))

  ;

  // Low-level container independent transcoding of ETC1S and UASTC slice data.
  // These functions allow the caller to transcode compressed ETC1S or UASTC texture data that is embedded within arbitrary data files, such as from KTX2.
  enum_<basisu_decode_flags>("basisu_decode_flags")
    .value("cDecodeFlagsPVRTCDecodeToNextPow2", cDecodeFlagsPVRTCDecodeToNextPow2)
    .value("cDecodeFlagsTranscodeAlphaDataToOpaqueFormats", cDecodeFlagsTranscodeAlphaDataToOpaqueFormats)
    .value("cDecodeFlagsBC1ForbidThreeColorBlocks", cDecodeFlagsBC1ForbidThreeColorBlocks)
    .value("cDecodeFlagsOutputHasAlphaIndices", cDecodeFlagsOutputHasAlphaIndices)
    .value("cDecodeFlagsHighQuality", cDecodeFlagsHighQuality)
    .value("cDecodeFlagsDeprecatedNoETC1SChromaFiltering", cDecodeFlagsDeprecatedNoETC1SChromaFiltering) // was cDecodeFlagsNoETC1SChromaFiltering (renamed 2026-11-26 to break old callers; ignored; ETC1S chroma filtering is now opt-in: cDecodeFlagsETC1SHighQualityChromaFiltering)
    .value("cDecodeFlagsNoDeblockFiltering", cDecodeFlagsNoDeblockFiltering)
    .value("cDecodeFlagsForceDeblockFiltering", cDecodeFlagsForceDeblockFiltering)
    .value("cDecodeFlagXUASTCLDRDisableFastBC7Transcoding", cDecodeFlagXUASTCLDRDisableFastBC7Transcoding)
    .value("cDecodeFlagsAllowJobPool", cDecodeFlagsAllowJobPool)
    .value("cDecodeFlagsNoFullETC2Encoder", cDecodeFlagsNoFullETC2Encoder)
    .value("cDecodeFlagsBC7ExactOpaqueAlpha", cDecodeFlagsBC7ExactOpaqueAlpha)
    .value("cDecodeFlagsETC1SHighQualityChromaFiltering", cDecodeFlagsETC1SHighQualityChromaFiltering)
  ;

  // The low-level ETC1S transcoder is a class because it has persistent state (such as the endpoint/selector codebooks and Huffman tables, and transcoder state for video)
  class_<lowlevel_etc1s_image_transcoder>("LowLevelETC1SImageTranscoder")
    .constructor<>()
    .function("decodePalettes", &lowlevel_etc1s_image_transcoder::decode_palettes)
    .function("decodeTables", &lowlevel_etc1s_image_transcoder::decode_tables)
    .function("transcodeImage", &lowlevel_etc1s_image_transcoder::transcode_image)
    // The same without the trailing (channel0, channel1) (-1 = auto (the default)): embind overloads by argument count.
    .function("transcodeImage", optional_override([](lowlevel_etc1s_image_transcoder& self, uint32_t target_format, const emscripten::val& output_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels,
      const emscripten::val& compressed_data, uint32_t num_blocks_x, uint32_t num_blocks_y, uint32_t orig_width, uint32_t orig_height, uint32_t level_index,
      uint32_t rgb_offset, uint32_t rgb_length, uint32_t alpha_offset, uint32_t alpha_length, uint32_t decode_flags, bool basis_file_has_alpha_slices, bool is_video,
      uint32_t output_row_pitch_in_blocks_or_pixels, uint32_t output_rows_in_pixels) {
      return self.transcode_image(target_format, output_blocks, output_blocks_buf_size_in_blocks_or_pixels, compressed_data, num_blocks_x, num_blocks_y, orig_width, orig_height, level_index,
        rgb_offset, rgb_length, alpha_offset, alpha_length, decode_flags, basis_file_has_alpha_slices, is_video, output_row_pitch_in_blocks_or_pixels, output_rows_in_pixels, -1, -1);
    }))
   ;

  // The low-level UASTC transcoder (for UASTC LDR 4x4, HDR 4x4, or ASTC HDR 6x6) is a single function.
  function("transcodeUASTCImage", &transcode_uastc_image);
  function("transcodeUASTCImage2", &transcode_uastc_image2);
  // The same without the trailing (channel0, channel1) (-1 = auto (the default)): embind overloads by argument count.
  function("transcodeUASTCImage", optional_override([](uint32_t basis_tex_format_int, uint32_t target_format_int, const emscripten::val& output_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels, const emscripten::val& compressed_data,
    uint32_t src_num_blocks_x, uint32_t src_num_blocks_y, uint32_t orig_width, uint32_t orig_height, uint32_t level_index, uint32_t slice_offset, uint32_t slice_length,
    uint32_t decode_flags, bool has_alpha, bool is_video, uint32_t output_row_pitch_in_blocks_or_pixels, uint32_t output_rows_in_pixels) {
    return transcode_uastc_image(basis_tex_format_int, target_format_int, output_blocks, output_blocks_buf_size_in_blocks_or_pixels, compressed_data, src_num_blocks_x, src_num_blocks_y, orig_width, orig_height, level_index,
      slice_offset, slice_length, decode_flags, has_alpha, is_video, output_row_pitch_in_blocks_or_pixels, output_rows_in_pixels, -1, -1);
  }));
  function("transcodeUASTCImage2", optional_override([](uint32_t basis_tex_format_int, bool use_astc_srgb_decode_profile, uint32_t target_format_int, const emscripten::val& output_blocks, uint32_t output_blocks_buf_size_in_blocks_or_pixels, const emscripten::val& compressed_data,
    uint32_t src_num_blocks_x, uint32_t src_num_blocks_y, uint32_t orig_width, uint32_t orig_height, uint32_t level_index, uint32_t slice_offset, uint32_t slice_length,
    uint32_t decode_flags, bool has_alpha, bool is_video, uint32_t output_row_pitch_in_blocks_or_pixels, uint32_t output_rows_in_pixels) {
    return transcode_uastc_image2(basis_tex_format_int, use_astc_srgb_decode_profile, target_format_int, output_blocks, output_blocks_buf_size_in_blocks_or_pixels, compressed_data, src_num_blocks_x, src_num_blocks_y, orig_width, orig_height, level_index,
      slice_offset, slice_length, decode_flags, has_alpha, is_video, output_row_pitch_in_blocks_or_pixels, output_rows_in_pixels, -1, -1);
  }));

  function("transcoderSupportsKTX2", &basisu_transcoder_supports_ktx2);
  function("transcoderSupportsKTX2Zstd", &basisu_transcoder_supports_ktx2_zstd);
  // Is the transcoder using WASM SIMD (after initializeBasis())? The kind: "WASM SIMD" or "none".
  function("transcoderSIMDEnabled", &basisu_transcoder_is_simd_enabled);
  function("transcoderSIMDKind", optional_override([]() { return std::string(basisu_transcoder_get_simd_kind()); }));
    
  // Expose ktx2_image_level_info structure (shared by KTX2File and DDSFile)
  value_object<ktx2_image_level_info>("KTX2ImageLevelInfo")
      .field("levelIndex", &ktx2_image_level_info::m_level_index)
      .field("layerIndex", &ktx2_image_level_info::m_layer_index)
      .field("faceIndex", &ktx2_image_level_info::m_face_index)
      .field("origWidth", &ktx2_image_level_info::m_orig_width)
      .field("origHeight", &ktx2_image_level_info::m_orig_height)
      .field("width", &ktx2_image_level_info::m_width)
      .field("height", &ktx2_image_level_info::m_height)
      .field("numBlocksX", &ktx2_image_level_info::m_num_blocks_x)
      .field("numBlocksY", &ktx2_image_level_info::m_num_blocks_y)
      .field("blockWidth", &ktx2_image_level_info::m_block_width)
      .field("blockHeight", &ktx2_image_level_info::m_block_height)
      .field("totalBlocks", &ktx2_image_level_info::m_total_blocks)
      .field("alphaFlag", &ktx2_image_level_info::m_alpha_flag)
      .field("iframeFlag", &ktx2_image_level_info::m_iframe_flag)
      ;

#if BASISD_SUPPORT_KTX2
  // KTX2 enums/constants
  enum_<ktx2_supercompression>("ktx2_supercompression")
      .value("KTX2_SS_NONE", KTX2_SS_NONE)
      .value("KTX2_SS_BASISLZ", KTX2_SS_BASISLZ)
      .value("KTX2_SS_ZSTANDARD", KTX2_SS_ZSTANDARD)
      .value("KTX2_SS_DEFLATE", KTX2_SS_DEFLATE)
      .value("KTX2_SS_UASTC_HDR_6x6I", KTX2_SS_UASTC_HDR_6x6I)
      .value("KTX2_SS_XUASTC_LDR", KTX2_SS_XUASTC_LDR)
      .value("KTX2_SS_XUBC7", KTX2_SS_XUBC7)
      ;

  constant("KTX2_VK_FORMAT_UNDEFINED", KTX2_VK_FORMAT_UNDEFINED);
  constant("KTX2_KDF_DF_MODEL_ASTC", KTX2_KDF_DF_MODEL_ASTC);
  constant("KTX2_KDF_DF_MODEL_ETC1S", KTX2_KDF_DF_MODEL_ETC1S);
  constant("KTX2_KDF_DF_MODEL_UASTC", KTX2_KDF_DF_MODEL_UASTC_LDR_4X4);
  constant("KTX2_KDF_DF_MODEL_UASTC_LDR_4X4", KTX2_KDF_DF_MODEL_UASTC_LDR_4X4);
  constant("KTX2_KDF_DF_MODEL_UASTC_HDR_4X4", KTX2_KDF_DF_MODEL_UASTC_HDR_4X4);
  constant("KTX2_KDF_DF_MODEL_UASTC_HDR_6X6_INTERMEDIATE", KTX2_KDF_DF_MODEL_UASTC_HDR_6X6_INTERMEDIATE);
  constant("KTX2_KDF_DF_MODEL_XUASTC_LDR_INTERMEDIATE", KTX2_KDF_DF_MODEL_XUASTC_LDR_INTERMEDIATE);
  constant("KTX2_KDF_DF_MODEL_XUBC7", KTX2_KDF_DF_MODEL_XUBC7);
  
  constant("KTX2_IMAGE_IS_P_FRAME", KTX2_IMAGE_IS_P_FRAME);
  constant("KTX2_UASTC_BLOCK_SIZE", KTX2_UASTC_BLOCK_SIZE);
  constant("KTX2_MAX_SUPPORTED_LEVEL_COUNT", KTX2_MAX_SUPPORTED_LEVEL_COUNT);

  constant("KTX2_KHR_DF_TRANSFER_LINEAR", KTX2_KHR_DF_TRANSFER_LINEAR);
  constant("KTX2_KHR_DF_TRANSFER_SRGB", KTX2_KHR_DF_TRANSFER_SRGB);

  enum_<ktx2_df_channel_id>("ktx2_df_channel_id")
      .value("KTX2_DF_CHANNEL_ETC1S_RGB", KTX2_DF_CHANNEL_ETC1S_RGB)
      .value("KTX2_DF_CHANNEL_ETC1S_RRR", KTX2_DF_CHANNEL_ETC1S_RRR)
      .value("KTX2_DF_CHANNEL_ETC1S_GGG", KTX2_DF_CHANNEL_ETC1S_GGG)
      .value("KTX2_DF_CHANNEL_ETC1S_AAA", KTX2_DF_CHANNEL_ETC1S_AAA)
      .value("KTX2_DF_CHANNEL_UASTC_DATA", KTX2_DF_CHANNEL_UASTC_DATA)
      .value("KTX2_DF_CHANNEL_UASTC_RGB", KTX2_DF_CHANNEL_UASTC_RGB)
      .value("KTX2_DF_CHANNEL_UASTC_RGBA", KTX2_DF_CHANNEL_UASTC_RGBA)
      .value("KTX2_DF_CHANNEL_UASTC_RRR", KTX2_DF_CHANNEL_UASTC_RRR)
      .value("KTX2_DF_CHANNEL_UASTC_RRRG", KTX2_DF_CHANNEL_UASTC_RRRG)
      .value("KTX2_DF_CHANNEL_UASTC_RG", KTX2_DF_CHANNEL_UASTC_RG)
      ;

  enum_<ktx2_df_color_primaries>("ktx2_df_color_primaries")
      .value("KTX2_DF_PRIMARIES_UNSPECIFIED", KTX2_DF_PRIMARIES_UNSPECIFIED)
      .value("KTX2_DF_PRIMARIES_BT709", KTX2_DF_PRIMARIES_BT709)
      .value("KTX2_DF_PRIMARIES_SRGB", KTX2_DF_PRIMARIES_SRGB)
      .value("KTX2_DF_PRIMARIES_BT601_EBU", KTX2_DF_PRIMARIES_BT601_EBU)
      .value("KTX2_DF_PRIMARIES_BT601_SMPTE", KTX2_DF_PRIMARIES_BT601_SMPTE)
      .value("KTX2_DF_PRIMARIES_BT2020", KTX2_DF_PRIMARIES_BT2020)
      .value("KTX2_DF_PRIMARIES_CIEXYZ", KTX2_DF_PRIMARIES_CIEXYZ)
      .value("KTX2_DF_PRIMARIES_ACES", KTX2_DF_PRIMARIES_ACES)
      .value("KTX2_DF_PRIMARIES_ACESCC", KTX2_DF_PRIMARIES_ACESCC)
      .value("KTX2_DF_PRIMARIES_NTSC1953", KTX2_DF_PRIMARIES_NTSC1953)
      .value("KTX2_DF_PRIMARIES_PAL525", KTX2_DF_PRIMARIES_PAL525)
      .value("KTX2_DF_PRIMARIES_DISPLAYP3", KTX2_DF_PRIMARIES_DISPLAYP3)
      .value("KTX2_DF_PRIMARIES_ADOBERGB", KTX2_DF_PRIMARIES_ADOBERGB)
      ;

  // Expose the ktx2_header_js structure
  value_object<ktx2_header_js>("KTX2Header")
      .field("vkFormat", &ktx2_header_js::m_vk_format)
      .field("typeSize", &ktx2_header_js::m_type_size)
      .field("pixelWidth", &ktx2_header_js::m_pixel_width)
      .field("pixelHeight", &ktx2_header_js::m_pixel_height)
      .field("pixelDepth", &ktx2_header_js::m_pixel_depth)
      .field("layerCount", &ktx2_header_js::m_layer_count)
      .field("faceCount", &ktx2_header_js::m_face_count)
      .field("levelCount", &ktx2_header_js::m_level_count)
      .field("supercompressionScheme", &ktx2_header_js::m_supercompression_scheme)
      .field("dfdByteOffset", &ktx2_header_js::m_dfd_byte_offset)
      .field("dfdByteLength", &ktx2_header_js::m_dfd_byte_length)
      .field("kvdByteOffset", &ktx2_header_js::m_kvd_byte_offset)
      .field("kvdByteLength", &ktx2_header_js::m_kvd_byte_length)
      .field("sgdByteOffset", &ktx2_header_js::m_sgd_byte_offset)
      .field("sgdByteLength", &ktx2_header_js::m_sgd_byte_length)
      ;

  // Expose the ktx2_image_level_stripes_js structure (KTX2File.getImageLevelNumStripes())
  value_object<ktx2_image_level_stripes_js>("KTX2ImageLevelStripes")
      .field("numStripes", &ktx2_image_level_stripes_js::m_num_stripes)
      .field("primedModels", &ktx2_image_level_stripes_js::m_primed_models)
      .field("stripesValid", &ktx2_image_level_stripes_js::m_stripes_valid)
      .field("primingApplies", &ktx2_image_level_stripes_js::m_priming_applies)
      ;

  // KTX2 transcoder class
  class_<ktx2_file>("KTX2File")
      .constructor<const emscripten::val&>()
        .function("isValid", &ktx2_file::isValid)
        .function("close", &ktx2_file::close)
        .function("getDFDSize", &ktx2_file::getDFDSize)
        .function("getDFD", &ktx2_file::getDFD)
        .function("getHeader", &ktx2_file::getHeader)
        .function("hasKey", &ktx2_file::hasKey)
        .function("getTotalKeys", &ktx2_file::getTotalKeys)
        .function("getKey", &ktx2_file::getKey)
        .function("getKeyValueSize", &ktx2_file::getKeyValueSize)
        .function("getKeyValue", &ktx2_file::getKeyValue)
        .function("getWidth", &ktx2_file::getWidth)
        .function("getHeight", &ktx2_file::getHeight)
        .function("getBlockWidth", &ktx2_file::getBlockWidth)
        .function("getBlockHeight", &ktx2_file::getBlockHeight)
        .function("getFaces", &ktx2_file::getFaces)
        .function("getLayers", &ktx2_file::getLayers)
        .function("getLevels", &ktx2_file::getLevels)
        .function("getBasisTexFormat", &ktx2_file::getBasisTexFormat)
        .function("isUASTC_LDR_4x4", &ktx2_file::isUASTC_LDR_4x4)
        .function("isUASTC", &ktx2_file::isUASTC_LDR_4x4)
        .function("isHDR", &ktx2_file::isHDR)
        .function("isHDR4x4", &ktx2_file::isHDR4x4)
        .function("isHDR6x6", &ktx2_file::isHDR6x6)
        .function("isLDR", &ktx2_file::isLDR)
        .function("isETC1S", &ktx2_file::isETC1S)
        .function("isASTC_LDR", &ktx2_file::isASTC_LDR)
        .function("isXUASTC_LDR", &ktx2_file::isXUASTC_LDR)
		.function("isXUBC7", &ktx2_file::isXUBC7)
        .function("isBC", &ktx2_file::isBC)
        .function("getVkFormat", &ktx2_file::getVkFormat)
        .function("isTranscodeFormatSupported", &ktx2_file::isTranscodeFormatSupported)
        .function("getHasAlpha", &ktx2_file::getHasAlpha)
        .function("getDFDColorModel", &ktx2_file::getDFDColorModel)
        .function("getDFDColorPrimaries", &ktx2_file::getDFDColorPrimaries)
        .function("getDFDTransferFunc", &ktx2_file::getDFDTransferFunc)
        .function("isSRGB", &ktx2_file::isSRGB)
        .function("getDFDFlags", &ktx2_file::getDFDFlags)
        .function("getDFDTotalSamples", &ktx2_file::getDFDTotalSamples)
        .function("getDFDChannelID0", &ktx2_file::getDFDChannelID0)
        .function("getDFDChannelID1", &ktx2_file::getDFDChannelID1)
        .function("isVideo", &ktx2_file::isVideo)
        .function("getLDRHDRUpconversionNitMultiplier", &ktx2_file::getLDRHDRUpconversionNitMultiplier)
		.function("getDeblockingFilterIndex", &ktx2_file::getDeblockingFilterIndex)
		.function("willDeblock", &ktx2_file::willDeblock)
        .function("getETC1SImageDescImageFlags", &ktx2_file::getETC1SImageDescImageFlags)
        .function("getImageLevelInfo", &ktx2_file::getImageLevelInfo)
        .function("getImageLevelNumStripes", &ktx2_file::getImageLevelNumStripes)
        .function("getImageTranscodedSizeInBytes", &ktx2_file::getImageTranscodedSizeInBytes)
        .function("startTranscoding", &ktx2_file::startTranscoding)
        // transcodeImage/transcodeImageWithFlags: (channel0, channel1) are optional trailing args (pass both or neither; -1 = auto (the default)):
        // embind overloads by argument count.
        .function("transcodeImage", &ktx2_file::transcodeImage)
        .function("transcodeImage", optional_override([](ktx2_file& self, const emscripten::val& dst, uint32_t levelIndex, uint32_t layerIndex, uint32_t faceIndex, uint32_t format, uint32_t getAlphaForOpaqueFormats) {
          return self.transcodeImage(dst, levelIndex, layerIndex, faceIndex, format, getAlphaForOpaqueFormats, -1, -1);
        }))
        .function("transcodeImageWithFlags", &ktx2_file::transcodeImageWithFlags)
        .function("transcodeImageWithFlags", optional_override([](ktx2_file& self, const emscripten::val& dst, uint32_t levelIndex, uint32_t layerIndex, uint32_t faceIndex, uint32_t format, uint32_t flags) {
          return self.transcodeImageWithFlags(dst, levelIndex, layerIndex, faceIndex, format, flags, -1, -1);
        }))
#if BASISU_SUPPORT_ENCODING
        // DDS/KTX export (encoder build only -- needs the encoder library). Overloaded by argument count (embind dispatches
        // on it): (format, srgb_mode, decode_flags) keeps the default channels; add (channel0, channel1) to pick them.
        .function("exportToDDS", optional_override([](ktx2_file& self, uint32_t format, int srgb_mode, uint32_t decode_flags) {
          return self.exportToDDS(format, srgb_mode, decode_flags);
        }))
        .function("exportToDDS", optional_override([](ktx2_file& self, uint32_t format, int srgb_mode, uint32_t decode_flags, int channel0, int channel1) {
          return self.exportToDDS(format, srgb_mode, decode_flags, channel0, channel1);
        }))
        .function("getDDSData", &ktx2_file::getDDSData)
        .function("exportToKTX", optional_override([](ktx2_file& self, uint32_t format, int srgb_mode, uint32_t decode_flags) {
          return self.exportToKTX(format, srgb_mode, decode_flags);
        }))
        .function("exportToKTX", optional_override([](ktx2_file& self, uint32_t format, int srgb_mode, uint32_t decode_flags, int channel0, int channel1) {
          return self.exportToKTX(format, srgb_mode, decode_flags, channel0, channel1);
        }))
        .function("getKTXData", &ktx2_file::getKTXData)
#endif
      ;
#endif // BASISD_SUPPORT_KTX2

  // The EXACT physical low-level format stored in a .DDS file (basist::dds_format), as reported by
  // DDSFile.getDDSFormat(). Distinct from transcoder_texture_format (the closest transcodable format).
  enum_<basist::dds_format>("dds_format")
      .value("cInvalid", basist::dds_format::cInvalid)
      .value("cBC1", basist::dds_format::cBC1)
      .value("cBC2", basist::dds_format::cBC2)
      .value("cBC3", basist::dds_format::cBC3)
      .value("cBC4", basist::dds_format::cBC4)
      .value("cBC5", basist::dds_format::cBC5)
      .value("cBC7", basist::dds_format::cBC7)
      .value("cR5G6B5", basist::dds_format::cR5G6B5)
      .value("cA1R5G5B5", basist::dds_format::cA1R5G5B5)
      .value("cX1R5G5B5", basist::dds_format::cX1R5G5B5)
      .value("cA4R4G4B4", basist::dds_format::cA4R4G4B4)
      .value("cX4R4G4B4", basist::dds_format::cX4R4G4B4)
      .value("cR8G8B8", basist::dds_format::cR8G8B8)
      .value("cB8G8R8", basist::dds_format::cB8G8R8)
      .value("cA8R8G8B8", basist::dds_format::cA8R8G8B8)
      .value("cX8R8G8B8", basist::dds_format::cX8R8G8B8)
      .value("cA8B8G8R8", basist::dds_format::cA8B8G8R8)
      .value("cX8B8G8R8", basist::dds_format::cX8B8G8R8)
      .value("cR8", basist::dds_format::cR8)
      .value("cR8G8", basist::dds_format::cR8G8)
      .value("cA8", basist::dds_format::cA8)
      .value("cL8", basist::dds_format::cL8)
      .value("cA8L8", basist::dds_format::cA8L8)
      .value("cBC6H", basist::dds_format::cBC6H)
      .value("cTotalDDSFormats", basist::dds_format::cTotalDDSFormats)
      ;

  // What's physically stored in the file (dds_transcoder::source_kind): compressed block kind or generic uncompressed.
  enum_<basist::dds_transcoder::source_kind>("dds_source_kind")
      .value("cInvalid", basist::dds_transcoder::source_kind::cInvalid)
      .value("cBC1", basist::dds_transcoder::source_kind::cBC1)
      .value("cBC2", basist::dds_transcoder::source_kind::cBC2)
      .value("cBC3", basist::dds_transcoder::source_kind::cBC3)
      .value("cBC4", basist::dds_transcoder::source_kind::cBC4)
      .value("cBC5", basist::dds_transcoder::source_kind::cBC5)
      .value("cBC7", basist::dds_transcoder::source_kind::cBC7)
      .value("cUncompressed", basist::dds_transcoder::source_kind::cUncompressed)
      .value("cBC6H", basist::dds_transcoder::source_kind::cBC6H)
      ;

  // DDS source transcoder class (read & transcode a .DDS as a source). Mirrors KTX2File.
  class_<dds_file>("DDSFile")
      .constructor<const emscripten::val&>()
        .function("isValid", &dds_file::isValid)
        .function("close", &dds_file::close)
        .function("getWidth", &dds_file::getWidth)
        .function("getHeight", &dds_file::getHeight)
        .function("getLevels", &dds_file::getLevels)
        .function("getLayers", &dds_file::getLayers)
        .function("getFaces", &dds_file::getFaces)
        .function("getIsCubemap", &dds_file::getIsCubemap)
        .function("getHasAlpha", &dds_file::getHasAlpha)
        .function("isSRGB", &dds_file::isSRGB)
        .function("isHDR", &dds_file::isHDR)
        .function("getFormat", &dds_file::getFormat)
        .function("getDDSFormat", &dds_file::getDDSFormat)
        .function("getSourceKind", &dds_file::getSourceKind)
        .function("isTranscodeFormatSupported", &dds_file::isTranscodeFormatSupported)
        .function("getImageLevelInfo", &dds_file::getImageLevelInfo)
        .function("getImageTranscodedSizeInBytes", &dds_file::getImageTranscodedSizeInBytes)
        .function("startTranscoding", &dds_file::startTranscoding)
        // transcodeImage/transcodeImageWithFlags: (channel0, channel1) are optional trailing args (pass both or neither; -1 = auto (the default)):
        // embind overloads by argument count.
        .function("transcodeImage", &dds_file::transcodeImage)
        .function("transcodeImage", optional_override([](dds_file& self, const emscripten::val& dst, uint32_t levelIndex, uint32_t layerIndex, uint32_t faceIndex, uint32_t format, uint32_t getAlphaForOpaqueFormats) {
          return self.transcodeImage(dst, levelIndex, layerIndex, faceIndex, format, getAlphaForOpaqueFormats, -1, -1);
        }))
        .function("transcodeImageWithFlags", &dds_file::transcodeImageWithFlags)
        .function("transcodeImageWithFlags", optional_override([](dds_file& self, const emscripten::val& dst, uint32_t levelIndex, uint32_t layerIndex, uint32_t faceIndex, uint32_t format, uint32_t flags) {
          return self.transcodeImageWithFlags(dst, levelIndex, layerIndex, faceIndex, format, flags, -1, -1);
        }))
#if BASISU_SUPPORT_ENCODING
        // Encoder build only -- get_dds_format_string() lives in the encoder library.
        .function("getDDSFormatString", &dds_file::getDDSFormatString)
#endif
      ;

  // Image input (ImageFile). Registered in every build; a stub (everything false/0) only with BASISU_IMAGE_INPUT=OFF. Files (JPEG/PNG/WebP/JPEG XL/QOI/TGA/BMP/GIF) need a decoder
  // (isImageInputSupported()); ImageFile.fromRGBA32() doesn't. Enum arguments are passed as .value numbers.
  enum_<js_image_format>("image_format")
      .value("cInvalid", js_image_format::cInvalid)
      .value("cJPEG", js_image_format::cJPEG)
      .value("cPNG", js_image_format::cPNG)
      .value("cWebP", js_image_format::cWebP)
      .value("cJXL", js_image_format::cJXL)
      .value("cRGBA32", js_image_format::cRGBA32)
      .value("cQOI", js_image_format::cQOI)
      .value("cTGA", js_image_format::cTGA)
      .value("cBMP", js_image_format::cBMP)
      .value("cGIF", js_image_format::cGIF)
      ;

  enum_<js_jpeg_decoder>("jpeg_decoder")
      .value("cAuto", js_jpeg_decoder::cAuto)
      .value("cWuffs", js_jpeg_decoder::cWuffs)
      .value("cLibJPEG", js_jpeg_decoder::cLibJPEG)
      .value("cLibJXL", js_jpeg_decoder::cLibJXL)
      .value("cNone", js_jpeg_decoder::cNone)
      ;

  enum_<js_libjpeg_decode_method>("libjpeg_decode_method")
      .value("cAuto", js_libjpeg_decode_method::cAuto)
      .value("cStreaming", js_libjpeg_decode_method::cStreaming)
      .value("cGroups", js_libjpeg_decode_method::cGroups)
      ;

  // ImageFile swizzle values (every build): cImageSwizzleDefault (-1, "this output channel's default source"), cImageSwizzleZero (4, the constant 0),
  // cImageSwizzleOne (5, the constant 255).
  constant("cImageSwizzleDefault", JS_IMAGE_SWIZZLE_DEFAULT);
  constant("cImageSwizzleZero", JS_IMAGE_SWIZZLE_ZERO);
  constant("cImageSwizzleOne", JS_IMAGE_SWIZZLE_ONE);

  // Mip chain (every build): getMipChainInfo()/transcodeMipChain() params values (HDRImage uses only image_mip0_div4_mode of these).
  enum_<js_image_mip0_div4_mode>("image_mip0_div4_mode")
      .value("cNone", js_image_mip0_div4_mode::cNone)
      .value("cReplicate", js_image_mip0_div4_mode::cReplicate)
      .value("cPointResample", js_image_mip0_div4_mode::cPointResample)
      ;
  enum_<js_image_mip_fixup>("image_mip_fixup")
      .value("cNone", js_image_mip_fixup::cNone)
      .value("cNormalizeXYZ", js_image_mip_fixup::cNormalizeXYZ)
      ;
  enum_<js_image_mip_filter>("image_mip_filter")
      .value("cBox", js_image_mip_filter::cBox)
      .value("cCR4", js_image_mip_filter::cCR4)
      ;
  constant("cImageMaxMipLevels", JS_IMAGE_MAX_MIP_LEVELS);
  constant("cImageMipSRGBMaskNone", JS_IMAGE_MIP_SRGB_MASK_NONE);
  constant("cImageMipSRGBMaskRGB", JS_IMAGE_MIP_SRGB_MASK_RGB);
  constant("cImageMipSRGBMaskRGBA", JS_IMAGE_MIP_SRGB_MASK_RGBA);

  function("transcoderSupportsImageInput", &transcoder_supports_image_input);
  // getImageLibJPEGVersion(): "libjpeg-turbo <version>" / "libjpeg <major>.<minor>" if libjpeg is compiled in, else "" (always "" in stub builds).
  function("getImageLibJPEGVersion", &get_image_libjpeg_version_wrapper);
  // getImageLibJXLVersion(): "libjxl <major>.<minor>.<patch>" if libjxl is compiled in, else "" (always "" in stub builds).
  function("getImageLibJXLVersion", &get_image_libjxl_version_wrapper);
  // cImageMaxJXLDimension: the largest JPEG XL width/height ImageFile opens (8192 by default); 0 without JPEG XL support.
  constant("cImageMaxJXLDimension", JS_IMAGE_MAX_JXL_DIMENSION);
  // isImageInputSupported(format[, decoder]): decoder defaults to jpeg_decoder.cAuto (embind overloads by argument count).
  function("isImageInputSupported", &is_image_input_supported_wrapper);
  function("isImageInputSupported", optional_override([](uint32_t format) {
    return is_image_input_supported_wrapper(format, (uint32_t)js_jpeg_decoder::cAuto);
  }));

  // new ImageFile(data, format[, decoder]): decoder defaults to jpeg_decoder.cAuto.
  class_<image_file>("ImageFile")
      .constructor<const emscripten::val&, uint32_t, uint32_t>()
      .constructor(optional_override([](const emscripten::val& data, uint32_t format) {
        return new image_file(data, format, (uint32_t)js_jpeg_decoder::cAuto);
      }), allow_raw_pointers())
        // ImageFile.fromRGBA32(pixels, width, height[, srgb]): raw RGBA pixels (see image_file::from_rgba32()); always a new ImageFile, check isValid().
        .class_function("fromRGBA32", optional_override([](const emscripten::val& pixels, const emscripten::val& width, const emscripten::val& height) {
          return image_file::from_rgba32(pixels, width, height, emscripten::val::undefined(), false);
        }), allow_raw_pointers())
        .class_function("fromRGBA32", optional_override([](const emscripten::val& pixels, const emscripten::val& width, const emscripten::val& height, const emscripten::val& srgb) {
          return image_file::from_rgba32(pixels, width, height, srgb, true);
        }), allow_raw_pointers())
        .function("isValid", &image_file::isValid)
        .function("close", &image_file::close)
        .function("getWidth", &image_file::getWidth)
        .function("getHeight", &image_file::getHeight)
        .function("getNumComps", &image_file::getNumComps)
        .function("getHasAlpha", &image_file::getHasAlpha)
        .function("isSRGB", &image_file::isSRGB)
        .function("isHDR", &image_file::isHDR)
        .function("isAlphaPremultiplied", &image_file::isAlphaPremultiplied)
        .function("getFormat", &image_file::getFormat)
        .function("getDecoder", &image_file::getDecoder)
        .function("isTranscodeFormatSupported", &image_file::isTranscodeFormatSupported)
        .function("getImageTranscodedSizeInBytes", &image_file::getImageTranscodedSizeInBytes)
        .function("startTranscoding", &image_file::startTranscoding)
        // transcodeImageWithFlags(dst, format, flags[, swizzleR, swizzleG, swizzleB, swizzleA[, libjpegMethod[, yFlip]]]): embind overloads by argument
        // count (3, 7, 8 or 9 arguments; any other count throws). Every form is an explicit lambda (the member has 9 parameters). Swizzle values:
        // cImageSwizzleDefault (-1, the default), 0-3, cImageSwizzleZero (4), cImageSwizzleOne (5); libjpegMethod: a libjpeg_decode_method value, default
        // cAuto; yFlip: a bool (JS truthiness), default false: flips the image vertically after the swizzle (the whole image is decoded into memory
        // first; libjpegMethod is then validated but not honored).
        .function("transcodeImageWithFlags", optional_override([](image_file& self, const emscripten::val& dst, uint32_t format, uint32_t flags) {
          return self.transcodeImageWithFlags(dst, format, flags, JS_IMAGE_SWIZZLE_DEFAULT, JS_IMAGE_SWIZZLE_DEFAULT, JS_IMAGE_SWIZZLE_DEFAULT, JS_IMAGE_SWIZZLE_DEFAULT,
            (uint32_t)js_libjpeg_decode_method::cAuto, false);
        }))
        .function("transcodeImageWithFlags", optional_override([](image_file& self, const emscripten::val& dst, uint32_t format, uint32_t flags,
          int swizzleR, int swizzleG, int swizzleB, int swizzleA) {
          return self.transcodeImageWithFlags(dst, format, flags, swizzleR, swizzleG, swizzleB, swizzleA, (uint32_t)js_libjpeg_decode_method::cAuto, false);
        }))
        .function("transcodeImageWithFlags", optional_override([](image_file& self, const emscripten::val& dst, uint32_t format, uint32_t flags,
          int swizzleR, int swizzleG, int swizzleB, int swizzleA, uint32_t libjpegMethod) {
          return self.transcodeImageWithFlags(dst, format, flags, swizzleR, swizzleG, swizzleB, swizzleA, libjpegMethod, false);
        }))
        .function("transcodeImageWithFlags", optional_override([](image_file& self, const emscripten::val& dst, uint32_t format, uint32_t flags,
          int swizzleR, int swizzleG, int swizzleB, int swizzleA, uint32_t libjpegMethod, bool yFlip) {
          return self.transcodeImageWithFlags(dst, format, flags, swizzleR, swizzleG, swizzleB, swizzleA, libjpegMethod, yFlip);
        }))
        // getSwizzledHasAlpha(swizzleR, swizzleG, swizzleB, swizzleA): the swizzled image's alpha (false for an invalid call).
        .function("getSwizzledHasAlpha", &image_file::getSwizzledHasAlpha)
        // The mipmap chain: getMipChainInfo(params) -> info object or null; transcodeMipChain(dsts, params) -> 1/0 (see image_file).
        .function("getMipChainInfo", &image_file::getMipChainInfo)
        .function("transcodeMipChain", &image_file::transcodeMipChain)
      ;

  // HDR image input (HDRImage). Registered in every build; a stub (everything false/0) only with BASISU_HDR_IMAGE_INPUT=OFF.
  enum_<js_hdr_image_pixel_type>("hdr_image_pixel_type")
      .value("cFloat32", js_hdr_image_pixel_type::cFloat32)
      .value("cHalf", js_hdr_image_pixel_type::cHalf)
      ;

  function("transcoderSupportsHDRImageInput", &transcoder_supports_hdr_image_input);

  class_<hdr_image_file>("HDRImage")
        // HDRImage.fromFloat32/fromHalf(pixels, width, height, numComps[, rowPitch]): see hdr_image_file::from_pixels(); always a new HDRImage, check isValid().
        .class_function("fromFloat32", optional_override([](const emscripten::val& pixels, const emscripten::val& width, const emscripten::val& height,
          const emscripten::val& numComps) {
          return hdr_image_file::from_pixels(false, pixels, width, height, numComps, emscripten::val::undefined());
        }), allow_raw_pointers())
        .class_function("fromFloat32", optional_override([](const emscripten::val& pixels, const emscripten::val& width, const emscripten::val& height,
          const emscripten::val& numComps, const emscripten::val& rowPitch) {
          return hdr_image_file::from_pixels(false, pixels, width, height, numComps, rowPitch);
        }), allow_raw_pointers())
        .class_function("fromHalf", optional_override([](const emscripten::val& pixels, const emscripten::val& width, const emscripten::val& height,
          const emscripten::val& numComps) {
          return hdr_image_file::from_pixels(true, pixels, width, height, numComps, emscripten::val::undefined());
        }), allow_raw_pointers())
        .class_function("fromHalf", optional_override([](const emscripten::val& pixels, const emscripten::val& width, const emscripten::val& height,
          const emscripten::val& numComps, const emscripten::val& rowPitch) {
          return hdr_image_file::from_pixels(true, pixels, width, height, numComps, rowPitch);
        }), allow_raw_pointers())
        .class_function("getMaxValue", &hdr_image_file::getMaxValue)
        .function("isValid", &hdr_image_file::isValid)
        .function("close", &hdr_image_file::close)
        .function("getWidth", &hdr_image_file::getWidth)
        .function("getHeight", &hdr_image_file::getHeight)
        .function("getNumComps", &hdr_image_file::getNumComps)
        .function("getPixelType", &hdr_image_file::getPixelType)
        .function("isTranscodeFormatSupported", &hdr_image_file::isTranscodeFormatSupported)
        // getImageTranscodedSizeInBytes(format[, div4Mode])
        .function("getImageTranscodedSizeInBytes", optional_override([](hdr_image_file& self, const emscripten::val& format) {
          return self.getImageTranscodedSizeInBytes(format, emscripten::val::undefined());
        }))
        .function("getImageTranscodedSizeInBytes", &hdr_image_file::getImageTranscodedSizeInBytes)
        // transcodeImageWithFlags(dst, format, flags[, div4Mode[, yFlip]]): embind overloads by argument count (3 to 5; any other count throws).
        .function("transcodeImageWithFlags", optional_override([](hdr_image_file& self, const emscripten::val& dst, const emscripten::val& format,
          const emscripten::val& flags) {
          return self.transcodeImageWithFlags(dst, format, flags, emscripten::val::undefined(), false);
        }))
        .function("transcodeImageWithFlags", optional_override([](hdr_image_file& self, const emscripten::val& dst, const emscripten::val& format,
          const emscripten::val& flags, const emscripten::val& div4Mode) {
          return self.transcodeImageWithFlags(dst, format, flags, div4Mode, false);
        }))
        .function("transcodeImageWithFlags", &hdr_image_file::transcodeImageWithFlags)
        // The mipmap chain: getMipChainInfo(params) -> info object or null; transcodeMipChain(dsts, params[, rowPitches]) -> 1/0.
        .function("getMipChainInfo", &hdr_image_file::getMipChainInfo)
        .function("transcodeMipChain", &hdr_image_file::transcodeMipChain)
      ;

  // Optional encoding/compression support of .basis and .KTX2 files (the same class encodes/compresses to either format).

#if BASISU_SUPPORT_ENCODING

    // Compressor Constants

    constant("BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION", BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION);
    constant("BASISU_DEFAULT_ENDPOINT_RDO_THRESH", BASISU_DEFAULT_ENDPOINT_RDO_THRESH);
    constant("BASISU_DEFAULT_SELECTOR_RDO_THRESH", BASISU_DEFAULT_SELECTOR_RDO_THRESH);
    constant("BASISU_DEFAULT_QUALITY", BASISU_DEFAULT_QUALITY);
    constant("BASISU_DEFAULT_HYBRID_SEL_CB_QUALITY_THRESH", BASISU_DEFAULT_HYBRID_SEL_CB_QUALITY_THRESH);
    constant("BASISU_MAX_IMAGE_DIMENSION", BASISU_MAX_IMAGE_DIMENSION);
    constant("BASISU_QUALITY_MIN", BASISU_QUALITY_MIN);
    constant("BASISU_QUALITY_MAX", BASISU_QUALITY_MAX);
    constant("BASISU_XUASTC_QUALITY_MIN", BASISU_XUASTC_QUALITY_MIN);
    constant("BASISU_XUASTC_QUALITY_MAX", BASISU_XUASTC_QUALITY_MAX);
    constant("BASISU_XUASTC_LDR_DEFAULT_MAX_STRIPES", basisu::astc_ldr::DEFAULT_MAX_STRIPES);
    constant("BASISU_XUASTC_LDR_MAX_STRIPES", basist::astc_ldr_t::XUASTC_LDR_MAX_STRIPES);
    constant("BASISU_MAX_ENDPOINT_CLUSTERS", BASISU_MAX_ENDPOINT_CLUSTERS);
    constant("BASISU_MAX_SELECTOR_CLUSTERS", BASISU_MAX_SELECTOR_CLUSTERS);
    constant("BASISU_MAX_SLICES", BASISU_MAX_SLICES);
    constant("BASISU_RDO_UASTC_DICT_SIZE_DEFAULT", BASISU_RDO_UASTC_DICT_SIZE_DEFAULT);
    constant("BASISU_RDO_UASTC_DICT_SIZE_MIN", BASISU_RDO_UASTC_DICT_SIZE_MIN);
    constant("BASISU_RDO_UASTC_DICT_SIZE_MAX", BASISU_RDO_UASTC_DICT_SIZE_MAX);
    constant("BASISU_MAX_RESAMPLER_FILTERS", g_num_resample_filters);
    constant("BASISU_DEFAULT_ETC1S_COMPRESSION_LEVEL", BASISU_DEFAULT_ETC1S_COMPRESSION_LEVEL);
    constant("BASISU_MAX_ETC1S_COMPRESSION_LEVEL", BASISU_MAX_ETC1S_COMPRESSION_LEVEL);

	// The maximum representable floating point value in a UASTC HDR or ASTC HDR texture (any larger values will get clamped and a warning issued).	
	constant("ASTC_HDR_MAX_VAL", basist::ASTC_HDR_MAX_VAL);

    // UASTC LDR/HDR flags/options
    constant("cPackUASTCLevelFastest", static_cast<uint32_t>(cPackUASTCLevelFastest));
    constant("cPackUASTCLevelFaster", static_cast<uint32_t>(cPackUASTCLevelFaster));
    constant("cPackUASTCLevelDefault", static_cast<uint32_t>(cPackUASTCLevelDefault));
    constant("cPackUASTCLevelSlower", static_cast<uint32_t>(cPackUASTCLevelSlower));
    constant("cPackUASTCLevelVerySlow", static_cast<uint32_t>(cPackUASTCLevelVerySlow));
    constant("cPackUASTCLevelMask", static_cast<uint32_t>(cPackUASTCLevelMask));
    constant("cPackUASTCETC1FasterHints", static_cast<uint32_t>(cPackUASTCETC1FasterHints));
    constant("cPackUASTCETC1FastestHints", static_cast<uint32_t>(cPackUASTCETC1FastestHints));
    constant("cPackUASTCETC1DisableFlipAndIndividual", static_cast<uint32_t>(cPackUASTCETC1DisableFlipAndIndividual));
    
    constant("UASTC_RDO_DEFAULT_MAX_ALLOWED_RMS_INCREASE_RATIO", UASTC_RDO_DEFAULT_MAX_ALLOWED_RMS_INCREASE_RATIO);
    constant("UASTC_RDO_DEFAULT_SKIP_BLOCK_RMS_THRESH", UASTC_RDO_DEFAULT_SKIP_BLOCK_RMS_THRESH);

    constant("cPackASTC6x6MaxUserCompLevel", ::astc_6x6_hdr::ASTC_HDR_6X6_MAX_USER_COMP_LEVEL);
	
	enum_<hdr_image_type>("hdr_image_type")
		.value("cHITRGBAHalfFloat", hdr_image_type::cHITRGBAHalfFloat)
		.value("cHITRGBAFloat", hdr_image_type::cHITRGBAFloat)
		.value("cHITPNGImage", hdr_image_type::cHITPNGImage)
		.value("cHITEXRImage", hdr_image_type::cHITEXRImage)
		.value("cHITHDRImage", hdr_image_type::cHITHDRImage)
        .value("cHITJPGImage", hdr_image_type::cHITJPGImage)
		.value("cHITQOIImage", hdr_image_type::cHITQOIImage)
		.value("cHITRGBA8Image", hdr_image_type::cHITRGBA8Image)
	;

    enum_<ldr_image_type>("ldr_image_type")
        .value("cRGBA32", ldr_image_type::cRGBA32)
        .value("cPNGImage", ldr_image_type::cPNGImage)
        .value("cJPGImage", ldr_image_type::cJPGImage)
		.value("cQOIImage", ldr_image_type::cQOIImage)
	;

    function("isXUASTCLDRSyntaxSupported", optional_override([](const val& syntax) {
        return xuastc_ldr_syntax_param::is_builtin_supported(get_xuastc_ldr_syntax(syntax));
    }));
    enum_<xuastc_ldr_syntax>("xuastc_ldr_syntax")
        .value("cFullArith", xuastc_ldr_syntax::cFullArith)
        .value("cHybridArithZStd", xuastc_ldr_syntax::cHybridArithZStd)
        .value("cFullZStd", xuastc_ldr_syntax::cFullZStd)
        .value("cCustom", xuastc_ldr_syntax::cCustom)
        .value("cTotal", xuastc_ldr_syntax::cTotal)
    ;
	
	enum_<xuastc_ldr_sharpen_mode>("xuastc_ldr_sharpen_mode")
        .value("cDisabled", xuastc_ldr_sharpen_mode::cDisabled)
        .value("cOnlyLargestBlocks", xuastc_ldr_sharpen_mode::cOnlyLargestBlocks)
        .value("cAllBlockSizes", xuastc_ldr_sharpen_mode::cAllBlockSizes)
        .value("cTotal", xuastc_ldr_sharpen_mode::cTotal)
    ;

	// basis_encoder.setEnsureDivisibleBy4Mode() values: pass Module.ensure_div4_mode.cX.value
	// Note: distinct from Module.image_mip0_div4_mode (where cPointResample == 2 because ImageFile has no filtered resize).
	enum_<ensure_div4_mode>("ensure_div4_mode")
        .value("cNone", ensure_div4_mode::cNone)
        .value("cReplicate", ensure_div4_mode::cReplicate)
        .value("cResize", ensure_div4_mode::cResize)
        .value("cPointResample", ensure_div4_mode::cPointResample)
        .value("cTotal", ensure_div4_mode::cTotal)
    ;
	
	enum_<xuastc_ldr_astc_comp_selection>("xuastc_ldr_astc_comp_selection")
	    .value("cAuto", xuastc_ldr_astc_comp_selection::cAuto)
        .value("cBasisU", xuastc_ldr_astc_comp_selection::cBasisU)
        .value("cASTCG", xuastc_ldr_astc_comp_selection::cASTCG)
		.value("cASTCF", xuastc_ldr_astc_comp_selection::cASTCF)
        .value("cBasisU_and_ASTCG", xuastc_ldr_astc_comp_selection::cBasisU_and_ASTCG)
		.value("cBasisU_and_ASTCF", xuastc_ldr_astc_comp_selection::cBasisU_and_ASTCF)
		.value("cUseAll", xuastc_ldr_astc_comp_selection::cUseAll)
		.value("cASTCF_and_ASTCG", xuastc_ldr_astc_comp_selection::cASTCF_and_ASTCG)
		.value("cAutoBasisUOrASTCF", xuastc_ldr_astc_comp_selection::cAutoBasisUOrASTCF)
		.value("cTotal", xuastc_ldr_astc_comp_selection::cTotal)
    ;
	
	enum_<xuastc_ldr_deblocking_mode>("xuastc_ldr_deblocking_mode")
        .value("cDisabled", xuastc_ldr_deblocking_mode::cDisabled)
        .value("cUseSCDAndFilteringOnlyLargestBlocks", xuastc_ldr_deblocking_mode::cUseSCDAndFilteringOnlyLargestBlocks)
        .value("cUseSCDAndFilteringAllBlockSizes", xuastc_ldr_deblocking_mode::cUseSCDAndFilteringAllBlockSizes)
		.value("cUseSCDNoFiltering", xuastc_ldr_deblocking_mode::cUseSCDNoFiltering)
		.value("cNoSCDButEnableFilteringOnLargestBlocks", xuastc_ldr_deblocking_mode::cNoSCDButEnableFilteringOnLargestBlocks)
		.value("cNoSCDButEnableFilteringOnAllBlocks", xuastc_ldr_deblocking_mode::cNoSCDButEnableFilteringOnAllBlocks)
        .value("cTotal", xuastc_ldr_deblocking_mode::cTotal)
    ;

	// Which BC7 base encoder XUBC7 packs with (see setXUBC7Encoder).
	enum_<xbc7::bc7_encoder_type>("xubc7_bc7_encoder_type")
        .value("cBC7F", xbc7::bc7_encoder_type::cBC7F)
        .value("cBC7E_Scalar", xbc7::bc7_encoder_type::cBC7E_Scalar)
    ;

	// The output formats supported by direct DDS export / encodeToDDS (see setDDSFormat/setDDSFormatEnum).
	// NOTE: distinct from the reader-side "dds_format" enum (basist::dds_format) used by the lossy
	// KTX2->DDS exportToDDS() path - use THIS enum (cDDSFmt*) when creating DDS files via encodeToDDS().
	enum_<dds_output_format>("dds_output_format")
        .value("cDDSFmtInvalid", cDDSFmtInvalid)
        .value("cDDSFmtBC1", cDDSFmtBC1)
        .value("cDDSFmtBC2", cDDSFmtBC2)
        .value("cDDSFmtBC3", cDDSFmtBC3)
        .value("cDDSFmtBC4", cDDSFmtBC4)
        .value("cDDSFmtBC5", cDDSFmtBC5)
        .value("cDDSFmtBC7", cDDSFmtBC7)
        .value("cDDSFmtA8R8G8B8", cDDSFmtA8R8G8B8)
        .value("cDDSFmtA8B8G8R8", cDDSFmtA8B8G8R8)
        .value("cDDSFmtR8", cDDSFmtR8)
        .value("cDDSFmtR8G8", cDDSFmtR8G8)
        .value("cDDSFmtR5G6B5", cDDSFmtR5G6B5)
        .value("cDDSFmtA1R5G5B5", cDDSFmtA1R5G5B5)
        .value("cDDSFmtA4R4G4B4", cDDSFmtA4R4G4B4)
        .value("cDDSFmtBC6H", cDDSFmtBC6H)
        .value("cDDSFmtB5G6R5", cDDSFmtB5G6R5)			// the transcoder's BGR565 layout; DDS stores it as R5G6B5 bits
        .value("cDDSFmtR4G4B4A4", cDDSFmtR4G4B4A4)		// the transcoder's RGBA4444 layout; DDS stores it as A4R4G4B4 bits
        .value("cDDSFmtTotal", cDDSFmtTotal)
    ;

	// Which BC7 base packer build_dds() uses for "bc7" DDS output (see setDDSBC7Encoder).
	enum_<dds_bc7_encoder>("dds_bc7_encoder")
        .value("cDDSBC7Encoder_BC7F", cDDSBC7Encoder_BC7F)
        .value("cDDSBC7Encoder_BC7E_Scalar", cDDSBC7Encoder_BC7E_Scalar)
    ;

	// bc7f packer quality level for "bc7" DDS output (see setDDSBC7FLevel).
	enum_<dds_bc7f_level>("dds_bc7f_level")
        .value("cDDSBC7FLevel_Analytical", cDDSBC7FLevel_Analytical)
        .value("cDDSBC7FLevel_PartiallyAnalytical", cDDSBC7FLevel_PartiallyAnalytical)
        .value("cDDSBC7FLevel_NonAnalytical", cDDSBC7FLevel_NonAnalytical)
    ;

	// DDS export helpers: canonical token string for a dds_output_format value, and whether a format has
	// a distinct sRGB DXGI variant (so a caller can label output, e.g. "BC7 (sRGB)"). Take the int value
	// of a dds_output_format (e.g. Module.dds_output_format.cDDSFmtBC7.value).
	function("getDDSOutputFormatString", optional_override([](int format) {
        return std::string(get_dds_output_format_string((dds_output_format)format));
    }));
	function("ddsOutputFormatHasSRGBVariant", optional_override([](int format) {
        return dds_output_format_has_srgb_variant((dds_output_format)format);
    }));

  // Compression/encoding object.
  // You create this object, call the set() methods to fill in the parameters/source images/options, call encode(), and you get back a .basis or .KTX2 file.
  // You can call .encode() multiple times, changing the parameters/options in between calls.
  // By default this class encodes to .basis, but call setCreateKTX2File() with true to get .KTX2 files.
  class_<basis_encoder>("BasisEncoder")
    .constructor<>()

    // Compresses the provided source slice(s) to an output .basis file.
    // At the minimum, you must provided at least 1 source slice by calling setSliceSourceImage() or setSliceSourceImageHDR() (for UASTC HDR) before calling this method.
    .function("encode", optional_override([](basis_encoder& self, const emscripten::val& dst_basis_file_js_val) {
        return self.encode(dst_basis_file_js_val);
    }))

    // Encodes the provided source slice(s) directly to an in-memory DX10 .DDS file (high-quality,
    // single-hop, NOT via KTX2). Configure the output via setDDSFormat()/setDDSBC7*() first. The DDS
    // bytes are written into the caller-provided buffer; returns the file size in bytes (0 on failure).
    // Like encode(), there is no size-query: pass a buffer large enough for the whole .DDS (size depends
    // on the format + mip/array/cubemap layout); if it's too small this fails and returns 0.
    .function("encodeToDDS", optional_override([](basis_encoder& self, const emscripten::val& dst_dds_file_js_val) {
        return self.encode_to_dds(dst_dds_file_js_val);
    }))

    .function("getLastEncodeMip0RGBAPSNR", optional_override([](basis_encoder& self) {
        return self.get_last_encode_mip0_rgba_psnr();
    }))

    .function("getLastEncodeMip0LumaPSNR", optional_override([](basis_encoder& self) {
        return self.get_last_encode_mip0_luma_psnr();
    }))
          
    // Sets the slice's source image, either from a PNG/JPG file or from a raw 32-bit RGBA raster image.
    // If the input is a raster image, the buffer must be width*height*4 bytes in size. The raster image is stored in top down scanline order.
    // The first texel is the top-left texel. The texel byte order in memory is R,G,B,A (R first at offset 0, A last at offset 3).
    // slice_index is the slice to change. Valid range is [0,BASISU_MAX_SLICES-1].
    // All formats, including HDR formats. The compressor will upconvert LDR/SDR content to absolute light HDR as needed. See LDR upconversion options below.
    .function("setSliceSourceImage", optional_override([](basis_encoder& self, uint32_t slice_index, const emscripten::val& src_image_js_val, uint32_t width, uint32_t height, uint32_t img_type) {
        return self.set_slice_source_image(slice_index, src_image_js_val, width, height, (ldr_image_type)img_type);
    }))

    // If true, threaded compression will use the global job pool (see initializeBasisMT()/setGlobalJobPoolThreads()). Without one the encode prints an error
    // and runs single threaded.
    .function("controlThreading", optional_override([](basis_encoder& self, bool enable_threading) {
      return self.control_threading(enable_threading);
    }))

    // HDR targets only
	.function("setSliceSourceImageHDR", optional_override([](basis_encoder& self, uint32_t slice_index, const emscripten::val& src_image_js_val, uint32_t width, uint32_t height, uint32_t img_type, 
        bool ldr_srgb_to_linear_conversion, float ldr_to_hdr_nit_multiplier) {
        return self.set_slice_source_image_hdr(slice_index, src_image_js_val, width, height, (hdr_image_type)img_type, ldr_srgb_to_linear_conversion, ldr_to_hdr_nit_multiplier);
    }))

    // Sets the desired encoding format. This is the preferred way to control which format/ASTC block size the encoder creates.
    // tex_format is a basis_tex_format (cETC1s, cUASTC_LDR_4x4, cUASTC_HDR_4x4 etc.) - see basisu_file_headers.h.
    // This can be used instead of the older setUASTC(), setHDR() etc. methods.
    // All formats
    // Returns false (and changes nothing) if tex_format isn't a format the encoder can produce.
    .function("setFormatMode", optional_override([](basis_encoder& self, int tex_format) {
      if ((tex_format < 0) || (!basis_tex_format_is_encodable((basis_tex_format)tex_format)))
        return false;
      return self.m_params.set_format_mode((basis_tex_format)tex_format);
    }))

	// setFormatModeAndEffortQuality() is like setFormatMode(), except it also sets the effort [0,10] and quality [0,100] parameters to (hopefully) reasonable values for the selected format.
    // If effort==-1, no effort related parameters will be modified.
	// If quality==-1, no quality related parameters will be modified.
    // These values directly correspond to the command line tool's "-effort X" and "-quality X" unified codec compression options. 
	// If set_defaults is true (recommended) and quality is -1, the default quality settings will be used, otherwise the quality settings will remain unchanged. Same for effort.
    .function("setFormatModeAndQualityEffort", optional_override([](basis_encoder& self, int tex_format, int quality, int effort, bool set_defaults) {
      // Returns false (and changes nothing) if tex_format isn't a format the encoder can produce.
      if ((tex_format < 0) || (!basis_tex_format_is_encodable((basis_tex_format)tex_format)))
        return false;
      assert((effort >= -1) && (effort <= 10));
      assert((quality >= -1) && (quality <= 100));
      return self.m_params.set_format_mode_and_quality_effort((basis_tex_format)tex_format, quality, effort, set_defaults);
    }))

    // If true, the encoder will output a UASTC LDR 4x4 texture, otherwise a ETC1S texture.
    // (This is for backwards compatibility, prefer setFormatMode() instead.)
    // All formats
    .function("setUASTC", optional_override([](basis_encoder& self, bool uastc_flag) {
      if (uastc_flag)
          self.m_params.set_format_mode(basis_tex_format::cUASTC_LDR_4x4);
      else
          self.m_params.set_format_mode(basis_tex_format::cETC1S);
    }))

    // If true, the encoder will output a UASTC HDR 4x4 texture, otherwise a ETC1S texture.
    // (This is for backwards compatibility, prefer setFormatMode() instead.)
    // All formats
    .function("setHDR", optional_override([](basis_encoder& self, bool hdr_flag) {
      if (hdr_flag)
          self.m_params.set_format_mode(basis_tex_format::cUASTC_HDR_4x4);
      else
          self.m_params.set_format_mode(basis_tex_format::cETC1S); // don't really know what to set
    }))
	
	// Sets the UASTC HDR 4x4 quality/effort vs. encoder performance tradeoff (0-4, default is 1). Higher=slower but better quality.	
    // TODO: Rename, this is really a compressor "effort" level.
    // UASTC HDR 4x4
    .function("setUASTCHDRQualityLevel", optional_override([](basis_encoder& self, int level) {
		assert((level >= uastc_hdr_4x4_codec_options::cMinLevel) && (level <= uastc_hdr_4x4_codec_options::cMaxLevel));
		self.m_params.m_uastc_hdr_4x4_options.set_quality_level(level);
    }))

    // If true the source images will be Y flipped before compression.
    // All formats
    .function("setYFlip", optional_override([](basis_encoder& self, bool y_flip_flag) {
        self.m_params.m_y_flip = y_flip_flag;
    }))

    // Enables debug output to stdout
    // All formats
    .function("setDebug", optional_override([](basis_encoder& self, bool debug_flag) {
        self.m_params.m_debug = debug_flag;
        g_debug_printf = debug_flag;
    }))

    // If true, the input is assumed to be in sRGB space. Be sure to set this correctly! (Examples: True on photos, albedo/spec maps, and false on normal maps.)
	// In HDR mode, if perceptual is true R and G are weighted higher (2.0, 3.0) than B (1.0). Otherwise the encoder uses equal weightings for each channel.
    // Importantly, also see setKTX2SRGBTransferFunc() and setMipSRGB().
    // ETC1S, UASTC LDR 4x4, UASTC HDR 4x4
    .function("setPerceptual", optional_override([](basis_encoder& self, bool perceptual_flag) {
        self.m_params.m_perceptual = perceptual_flag;
    }))

    // Check source images for active/used alpha channels
    // ETC1S, UASTC LDR 4x4
    .function("setCheckForAlpha", optional_override([](basis_encoder& self, bool check_for_alpha_flag) {
        self.m_params.m_check_for_alpha = check_for_alpha_flag;
    }))

    // Fource output .basis/.ktx2 file to have an alpha channel
    // ETC1S, UASTC LDR 4x4
    .function("setForceAlpha", optional_override([](basis_encoder& self, bool force_alpha_flag) {
        self.m_params.m_force_alpha = force_alpha_flag;
    }))

    // Set source image component swizzle.
    // r,g,b,a - valid range is [0,3]
    // All formats (but formats without alpha will ignore a)
    .function("setSwizzle", optional_override([](basis_encoder& self, uint32_t r, uint32_t g, uint32_t b, uint32_t a) {
        assert((r < 4) && (g < 4) && (b < 4) && (a < 4));
        // Clamp to the valid [0,3] range (the assert flags bad values in debug; the clamp keeps release safe).
        self.m_params.m_swizzle[0] = (uint8_t)clamp<uint32_t>(r, 0u, 3u);
        self.m_params.m_swizzle[1] = (uint8_t)clamp<uint32_t>(g, 0u, 3u);
        self.m_params.m_swizzle[2] = (uint8_t)clamp<uint32_t>(b, 0u, 3u);
        self.m_params.m_swizzle[3] = (uint8_t)clamp<uint32_t>(a, 0u, 3u);
    }))

    // Sets the swizzle for a SINGLE output channel: output channel out_channel reads from source channel
    // src_channel. Both indices are [0,3] (0=R,1=G,2=B,3=A). The full swizzle defaults to identity
    // (0,1,2,3 = no swizzle). Unlike setSwizzle(), this VALIDATES at runtime and returns false (leaving
    // the swizzle unchanged) if either index is out of [0,3]. All formats (formats without alpha ignore
    // the alpha output, index 3).
    .function("setSwizzleComponent", optional_override([](basis_encoder& self, uint32_t out_channel, uint32_t src_channel) {
        if ((out_channel > 3) || (src_channel > 3))
            return false;
        self.m_params.m_swizzle[out_channel] = (uint8_t)src_channel;
        return true;
    }))

    // ASTC HDR 6x6 options
    // Sets ASTC HDR 6x6/6x6 intermediate lambda setting. The higher this setting, the lower the bitrate.
    // ASTC HDR 6x6
    .function("setLambda", optional_override([](basis_encoder& self, float rdo_quality) {
        self.m_params.m_astc_hdr_6x6_options.m_lambda = rdo_quality;
    }))
          
    // ASTC HDR 6x6: Enables REC 2020 delta E ITP vs. REC 709 in the  encoder (and sets the colorspace in the KTX2 header).
    // Note this colorspace always goes into the KTX2 header (DFD), for all modes (ETC1S, UASTC LDR 4x4, etc.)
    .function("setRec2020", optional_override([](basis_encoder& self, bool rec2020) {
        self.m_params.m_astc_hdr_6x6_options.m_rec2020_bt2100_color_gamut = rec2020;
    }))

    // ASTC HDR 6x6: Enables JND (Just Noticeable Difference) optimization
    .function("setJND", optional_override([](basis_encoder& self, float thresh) {
      if (thresh == 0.0f)
      {
          self.m_params.m_astc_hdr_6x6_options.m_jnd_optimization = false;
      }
      else
      {
          self.m_params.m_astc_hdr_6x6_options.m_jnd_optimization = true;
          self.m_params.m_astc_hdr_6x6_options.m_jnd_delta_itp_thresh = thresh;
      }
    }))

    // ASTC HDR 6x6: Compression speed vs. quality level. Ranges from [0,cPackASTC6x6MaxUserCompLevel].
    .function("setASTC_HDR_6x6_Level", optional_override([](basis_encoder& self, int level) {
        self.m_params.m_astc_hdr_6x6_options.set_user_level(level);
    }))

    // ASTC HDR 6x6: Enable extra 2/3 subset patterns (slower)
    .function("setASTC_HDR_6x6_ExtraPats", optional_override([](basis_encoder& self, bool flag) {
        self.m_params.m_astc_hdr_6x6_options.m_extra_patterns_flag = flag;
    }))

    // ASTC HDR 6x6: Enable brute force pattern searching (slower)
    .function("setASTC_HDR_6x6_BruteForcePats", optional_override([](basis_encoder& self, bool flag) {
        self.m_params.m_astc_hdr_6x6_options.m_brute_force_partition_matching = flag;
    }))
	
    // ASTC HDR 6x6: Write v1.6 compatible UASTC HDR 6x6i files (the current default, but eventually this will be changed to default to false, requiring v2.0 or later transcoders)
    .function("setASTC_HDR_6x6_WriteBasisU16CompatibleFiles", optional_override([](basis_encoder& self, bool flag) {
        self.m_params.m_astc_hdr_6x6_options.m_write_basisu_1_6_compatible_files = flag;
    }))

    // ASTC HDR 6x6: Control gaussian filtering on very hard blocks
    .function("setASTC_HDR_6x6_SetGaussian1", optional_override([](basis_encoder& self, float strength) {
        // <= 0 (or NaN) disables the fallback. The strength is the kernel scale of a same-size Gaussian blur: capped at 100 (as basisu's
        // -hdr_6x6_gaussian1), since a huge kernel overflows the resampler's contributor count.
        if (!(strength > 0.0f))
            self.m_params.m_astc_hdr_6x6_options.m_gaussian1_fallback = false;
        else
        {
            self.m_params.m_astc_hdr_6x6_options.m_gaussian1_fallback = true;
            self.m_params.m_astc_hdr_6x6_options.m_gaussian1_strength = basisu::clamp(strength, 0.01f, 100.0f);
        }
    }))

    // ASTC HDR 6x6
    .function("setASTC_HDR_6x6_SetGaussian2", optional_override([](basis_encoder& self, float strength) {
        // <= 0 (or NaN) disables the fallback. The strength is the kernel scale of a same-size Gaussian blur: capped at 100 (as basisu's
        // -hdr_6x6_gaussian2), since a huge kernel overflows the resampler's contributor count.
        if (!(strength > 0.0f))
            self.m_params.m_astc_hdr_6x6_options.m_gaussian2_fallback = false;
        else
        {
            self.m_params.m_astc_hdr_6x6_options.m_gaussian2_fallback = true;
            self.m_params.m_astc_hdr_6x6_options.m_gaussian2_strength = basisu::clamp(strength, 0.01f, 100.0f);
        }
    }))

    // LDR->HDR upconversion options (all HDR modes)
    // All HDR modes
    .function("setLDR_HDR_Upconversion_sRGBToLinear", optional_override([](basis_encoder& self, bool srgb_to_linear) {
        self.m_params.m_ldr_hdr_upconversion_srgb_to_linear = srgb_to_linear;
    }))

    // All HDR modes
    .function("setLDR_HDR_Upconversion_NitMultiplier", optional_override([](basis_encoder& self, float multiplier) {
        self.m_params.m_ldr_hdr_upconversion_nit_multiplier = multiplier;
    }))

    // If true, the input is assumed to be a normal map, and all source texels will be renormalized before encoding.
    // Impacts LDR images only
    .function("setRenormalize", optional_override([](basis_encoder& self, bool renormalize_flag) {
        self.m_params.m_renormalize = renormalize_flag;
    }))

    // Makes each source image's width and height divisible by 4, before compression; the output (KTX2, .basis, DDS) records the new size and
    // generated mips follow it. Some D3D10/11/12 devices need a BC texture's top mip level divisible by 4 (UnalignedBlockTexturesSupported =
    // FALSE, see https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_feature_data_d3d12_options8).
    // mode: Module.ensure_div4_mode.cX.value (basis_compressor_params::m_ensure_div4_mode):
    // - cNone (0, the default): off.
    // - cReplicate (1): enlarge by duplicating the right/bottom edge pixels. Not for tiling textures: use cResize with setMipWrapping(true) for those.
    // - cResize (2): resample to the next multiple of 4 per axis (61x37 -> 64x40) with the tent filter (HDR: tent too). The edges follow
    //   setMipWrapping(): clamped by default, wrapped with true (tiling textures).
    // - cPointResample (3): enlarge to the next multiple of 4 per axis using nearest-neighbor point sampling (no filtering, both LDR and HDR).
    //   Note: do NOT pass Module.image_mip0_div4_mode.cPointResample.value (2) here — that selects cResize.
    // With status output, prints one line per padded, resized, or point-resampled image. Returns false for an invalid mode (the mode is unchanged; Debug builds assert first).
    .function("setEnsureDivisibleBy4Mode", optional_override([](basis_encoder& self, int mode) -> bool {
        if ((mode < 0) || (mode >= (int)ensure_div4_mode::cTotal))
        {
            BASISU_ASSERT_CALLER_ERROR();
            return false;
        }
        self.m_params.m_ensure_div4_mode = (ensure_div4_mode)mode;
        return true;
    }))

    // Sets the max # of endpoint clusters for ETC1S mode. Use instead of setQualityLevel (only used while the quality level is -1).
    // Default is 0 (unset), range is [1,BASISU_MAX_ENDPOINT_CLUSTERS]. Set both cluster counts or neither: with neither (and quality level -1), quality level 128 is used.
    // ETC1S mode
    .function("setMaxEndpointClusters", optional_override([](basis_encoder& self, uint32_t max_endpoint_clusters) {
        assert(max_endpoint_clusters <= BASISU_MAX_ENDPOINT_CLUSTERS);
        self.m_params.m_etc1s_max_endpoint_clusters = max_endpoint_clusters;
    }))

    // Sets the max # of selectors clusters for ETC1S mode. Use instead of setQualityLevel (only used while the quality level is -1).
    // Default is 0 (unset), range is [1,BASISU_MAX_SELECTOR_CLUSTERS]. Set both cluster counts or neither: with neither (and quality level -1), quality level 128 is used.
    // ETC1S mode
    .function("setMaxSelectorClusters", optional_override([](basis_encoder& self, uint32_t max_selector_clusters) {
        assert(max_selector_clusters <= BASISU_MAX_SELECTOR_CLUSTERS);
        self.m_params.m_etc1s_max_selector_clusters = max_selector_clusters;
    }))

    // Sets the ETC1S or XUASTC LDR 4x4-12x12 encoder's quality level, which controls the file size vs. quality tradeoff.
    // Default is -1 (meaning unset). ETC1S mode: the codebook sizes then come from setMaxEndpointClusters()/setMaxSelectorClusters() if both are set,
    // otherwise quality level 128 is used (the basisu command line tool's default). XUASTC LDR 4x4-12x12 mode: no DCT.
    // Range is [1,BASISU_QUALITY_MAX] (ETC1S) or [1,100] (XUASTC LDR 4x4-12x12)
    // For XUASTC LDR, you also need to enable DCT usage, below.
    // ETC1S mode or XUASTC LDR 4x4-12x12
    .function("setQualityLevel", optional_override([](basis_encoder& self, int quality_level) {
        assert(quality_level >= -1 && quality_level <= BASISU_QUALITY_MAX);
        self.m_params.m_quality_level = quality_level;
    }))

    // The unified LRDO (lossy rate-distortion optimization) level: [0,100] (clamped), 0 = off (the default), higher = smaller files with more
    // distortion, 100 = strongest. One setting for every codec that has LRDO; other formats ignore it (see isLRDOSupported(basis_tex_format)):
    // XUASTC LDR 4x4-12x12 (the lossy RDO supercompressor, all profiles: setXUASTCLDRSyntax(xuastc_ldr_syntax.cFullArith, cHybridArithZStd or
    // cFullZStd)), plain ASTC LDR 4x4-12x12 (ASTC LZ RDO: rewrites the ASTC blocks so the file compresses smaller with Zstd) - both ignored with a
    // warning if XUASTC LDR LRDO isn't compiled in - and XUBC7 (its RDO).
    // Command line tool: -lrdo N
    .function("setLRDOLevel", optional_override([](basis_encoder& self, int lrdo_level) {
        self.m_params.m_lrdo_level = lrdo_level;
    }))

    // Returns the unified LRDO level [0,100] (see setLRDOLevel()).
    .function("getLRDOLevel", optional_override([](basis_encoder& self) -> int {
        return (int)self.m_params.m_lrdo_level;
    }))

    // The compression_level parameter controls the encoder perf vs. file size tradeoff for ETC1S files.
    // It does not directly control file size vs. quality - see quality_level().
    // Default is BASISU_DEFAULT_COMPRESSION_LEVEL, range is [0,BASISU_MAX_COMPRESSION_LEVEL]
    // ETC1S mode
    .function("setETC1SCompressionLevel", optional_override([](basis_encoder& self, int comp_level) {
        assert(comp_level >= 0 && comp_level <= BASISU_MAX_ETC1S_COMPRESSION_LEVEL);
        self.m_params.m_etc1s_compression_level = comp_level;
    }))

    // setNormalMapMode is the same as the basisu.exe "-normal_map" option. It tunes several codec parameters so compression works better on normal maps.
    .function("setNormalMapPreset", optional_override([](basis_encoder& self) {
        
		self.m_params.set_srgb_options(false);
		
        self.m_params.m_no_selector_rdo = true;
        self.m_params.m_no_endpoint_rdo = true;
		
		self.m_params.set_ldr_srgb_channel_weights(false);
		
		self.m_params.m_xuastc_ldr_sharpen_mode = (int)xuastc_ldr_sharpen_mode::cDisabled;
		self.m_params.m_xuastc_ldr_deblocking_mode = (int)xuastc_ldr_deblocking_mode::cDisabled;
    }))
	
	// -photo or -srgb option (the codec's defaults)
	.function("setPhotoPreset", optional_override([](basis_encoder& self) {
        
		self.m_params.set_srgb_options(true);
		
        self.m_params.m_no_selector_rdo = false;
        self.m_params.m_no_endpoint_rdo = false;
		
		self.m_params.set_ldr_srgb_channel_weights(true);
		
		self.m_params.m_xuastc_ldr_sharpen_mode = (int)xuastc_ldr_sharpen_mode::cDisabled;
		self.m_params.m_xuastc_ldr_deblocking_mode = (int)xuastc_ldr_deblocking_mode::cUseSCDAndFilteringOnlyLargestBlocks;
    }))

    // -linear option	
	.function("setLinearPreset", optional_override([](basis_encoder& self) {
        
		self.m_params.set_srgb_options(false);
		
		self.m_params.set_ldr_srgb_channel_weights(false);
    }))
	
	// -srgb option	
	.function("setSRGBPreset", optional_override([](basis_encoder& self) {
        
		self.m_params.set_srgb_options(true);
		
		self.m_params.set_ldr_srgb_channel_weights(true);
    }))
        
    // Sets ETC1S selector RDO threshold
    // Default is BASISU_DEFAULT_SELECTOR_RDO_THRESH, range is [0,1e+10]
    // ETC1S
    .function("setSelectorRDOThresh", optional_override([](basis_encoder& self, float selector_rdo_thresh) {
        self.m_params.m_selector_rdo_thresh = selector_rdo_thresh;
    }))

    // Sets ETC1S endpoint RDO threshold
    // Default is BASISU_DEFAULT_ENDPOINT_RDO_THRESH, range is [0,1e+10]
    // ETC1S
    .function("setEndpointRDOThresh", optional_override([](basis_encoder& self, float endpoint_rdo_thresh) {
        self.m_params.m_endpoint_rdo_thresh = endpoint_rdo_thresh;
    }))

#if BASISD_SUPPORT_KTX2
    // --- KTX2 related options
    //
    // Create .KTX2 files instead of .basis files. By default this is FALSE.
    // All formats
    .function("setCreateKTX2File", optional_override([](basis_encoder& self, bool create_ktx2_file) {
    self.m_params.m_create_ktx2_file = create_ktx2_file;
        }))

    // KTX2: Use UASTC Zstandard supercompression. Defaults to disabled or KTX2_SS_NONE.
    // Impacts UASTC LDR 4x4, UASTC HDR 4x4, and ASTC HDR 6x6 (but not ASTC HDR 6x6 intermediate)
    .function("setKTX2UASTCSupercompression", optional_override([](basis_encoder& self, bool use_zstandard) {
    self.m_params.m_ktx2_uastc_supercompression = use_zstandard ? basist::KTX2_SS_ZSTANDARD : basist::KTX2_SS_NONE;
        }))
            
    // TODO: Expose KTX2 key value array, other options to JavaScript. See encoder/basisu_comp.h.
#endif

    // KTX2/.basis: Use sRGB transfer func in the file's header/DFD. Default is FALSE. This should very probably match the "perceptual" and mipRGB settings.
    // All formats
    .function("setKTX2AndBasisSRGBTransferFunc", optional_override([](basis_encoder& self, bool srgb_transfer_func) {
        self.m_params.m_ktx2_and_basis_srgb_transfer_function = srgb_transfer_func;
    }))
		
	// Sets all the sRGB-related options (m_perceptual, m_mip_srgb, m_ktx2_and_basis_srgb_transfer_function) to the specified value, ensuring they are all kept in sync.
	// For ASTC/XUASTC LDR and XUBC7, also see the channel weights below: m_ldr_channel_weights. They default to 9,11,1,11.
    .function("setSRGBOptions", optional_override([](basis_encoder& self, bool srgb_flag) {
        self.m_params.set_srgb_options(srgb_flag);
    }))

    // --- Mip-map options (format independent)

    // If true mipmaps will be generated from the source images
    .function("setMipGen", optional_override([](basis_encoder& self, bool mip_gen_flag) {
        self.m_params.m_mip_gen = mip_gen_flag;
    }))

    // Set mipmap filter's scale factor
    // default is 1, range is [.000125, 4.0]
    .function("setMipScale", optional_override([](basis_encoder& self, float mip_scale) {
        self.m_params.m_mip_scale = mip_scale;
    }))

    // Sets the mipmap filter to apply
    // mip_filter must be < BASISU_MAX_RESAMPLER_FILTERS
    // See the end of basisu_resample_filters.cpp: g_resample_filters[]
    .function("setMipFilter", optional_override([](basis_encoder& self, uint32_t mip_filter) {
        assert(mip_filter < g_num_resample_filters);
        if (mip_filter < g_num_resample_filters)
            self.m_params.m_mip_filter = g_resample_filters[mip_filter].name;
    }))

    // If true mipmap filtering occurs in sRGB space - this generally should match the perceptual parameter.
    .function("setMipSRGB", optional_override([](basis_encoder& self, bool mip_srgb_flag) {
        self.m_params.m_mip_srgb = mip_srgb_flag;
    }))

    // If true, the input is assumed to be a normal map, and the texels of each mipmap will be renormalized before encoding.
    .function("setMipRenormalize", optional_override([](basis_encoder& self, bool mip_renormalize_flag) {
        self.m_params.m_mip_renormalize = mip_renormalize_flag;
    }))

    // If true the source texture will be sampled using wrap addressing during mipmap generation, otherwise clamp. Default false (clamp).
    // Also sets the edges of the setEnsureDivisibleBy4Mode() cResize resize (and of any resampling done with it).
    .function("setMipWrapping", optional_override([](basis_encoder& self, bool mip_wrapping_flag) {
        self.m_params.m_mip_wrapping = mip_wrapping_flag;
    }))

    // Sets m_mip_fast (default true): true generates each mip level from the previous mip level (faster, -mip_fast);
    // false generates every mip level directly from level 0 (slower, higher accuracy, -mip_slow).
    .function("setMipFast", optional_override([](basis_encoder& self, bool mip_fast_flag) {
        self.m_params.m_mip_fast = mip_fast_flag;
    }))

    // Sets the mipmap generator's smallest allowed dimension.
    // default is 1, range is [1,16384]
    .function("setMipSmallestDimension", optional_override([](basis_encoder& self, int mip_smallest_dimension) {
        self.m_params.m_mip_smallest_dimension = mip_smallest_dimension;
    }))

    // Sets the .basis texture type.
    // cBASISTexTypeVideoFrames changes the encoder into video mode.
    // tex_type is enum basis_texture_type
    // default is cBASISTexType2D
    // All formats
    .function("setTexType", optional_override([](basis_encoder& self, uint32_t tex_type) {
        assert(tex_type < cBASISTexTypeTotal);
        self.m_params.m_tex_type = (basist::basis_texture_type)tex_type;
    }))

    // All formats (.basis only)
    .function("setUserData0", optional_override([](basis_encoder& self, uint32_t userdata0) {
        self.m_params.m_userdata0 = userdata0;
    }))

    // All formats (.basis only)
    .function("setUserData1", optional_override([](basis_encoder& self, uint32_t userdata1) {
        self.m_params.m_userdata1 = userdata1;
    }))

    // UASTC LDR 4x4 specific flags.

    // Sets the UASTC encoding performance vs. quality tradeoff, and other lesser used UASTC encoder flags.
    // This is a combination of flags. See cPackUASTCLevelDefault, etc.
    // UASTC LDR 4x4
    .function("setPackUASTCFlags", optional_override([](basis_encoder& self, uint32_t pack_uastc_flags) {
        assert((pack_uastc_flags & cPackUASTCLevelMask) >= cPackUASTCLevelFastest);
        assert((pack_uastc_flags & cPackUASTCLevelMask) <= cPackUASTCLevelVerySlow);
        self.m_params.m_pack_uastc_ldr_4x4_flags = pack_uastc_flags;
    }))

    // If true, the RDO post-processor will be applied to the encoded UASTC texture data.
    // UASTC LDR 4x4
    .function("setRDOUASTC", optional_override([](basis_encoder& self, bool rdo_uastc) {
        self.m_params.m_rdo_uastc_ldr_4x4 = rdo_uastc;
    }))

    // Default is 1.0 range is [0.001, 10.0]
    // UASTC LDR 4x4
    .function("setRDOUASTCQualityScalar", optional_override([](basis_encoder& self, float rdo_quality) {
        self.m_params.m_rdo_uastc_ldr_4x4_quality_scalar = rdo_quality;
    }))
            
    // Default is BASISU_RDO_UASTC_DICT_SIZE_DEFAULT, range is [BASISU_RDO_UASTC_DICT_SIZE_MIN, BASISU_RDO_UASTC_DICT_SIZE_MAX]
    // UASTC LDR 4x4
    .function("setRDOUASTCDictSize", optional_override([](basis_encoder& self, int dict_size) {
        assert((dict_size >= BASISU_RDO_UASTC_DICT_SIZE_MIN) && (dict_size <= BASISU_RDO_UASTC_DICT_SIZE_MAX));
        self.m_params.m_rdo_uastc_ldr_4x4_dict_size = dict_size;
    }))

    // Default is UASTC_RDO_DEFAULT_MAX_ALLOWED_RMS_INCREASE_RATIO, range is [1.0, 100.0]
    // UASTC LDR 4x4
    .function("setRDOUASTCMaxAllowedRMSIncreaseRatio", optional_override([](basis_encoder& self, float rdo_uastc_max_allowed_rms_increase_ratio) {
        self.m_params.m_rdo_uastc_ldr_4x4_max_allowed_rms_increase_ratio = rdo_uastc_max_allowed_rms_increase_ratio;
    }))

    // Default is UASTC_RDO_DEFAULT_SKIP_BLOCK_RMS_THRESH, range is [.01f, 100.0f]
    // UASTC LDR 4x4
    .function("setRDOUASTCSkipBlockRMSThresh", optional_override([](basis_encoder& self, float rdo_uastc_skip_block_rms_thresh) {
        self.m_params.m_rdo_uastc_ldr_4x4_skip_block_rms_thresh = rdo_uastc_skip_block_rms_thresh;
    }))

    // XUASTC/ASTC LDR 4x4-12x12 specific options
    
    // Enable XUASTC LDR DCT usage.
    // DCT quality [1,100] is set via setQualityLevel() above.
    .function("setXUASTCLDRUseDCT", optional_override([](basis_encoder& self, bool xuastc_use_dct) {
        self.m_params.m_xuastc_ldr_use_dct = xuastc_use_dct;
    }))

    // XUASTC LDR: Disable 2-3 subset usage, independent of effort level (for lower quality, for faster transcoding to BC7)
    .function("setXUASTCLDRForceDisableSubsets", optional_override([](basis_encoder& self, bool flag) {
        self.m_params.m_xuastc_ldr_force_disable_subsets = flag;
    }))

    // XUASTC LDR: Disable RGB dual plane usage, indepdnent of effort level (for lower quality, for faster transcoding to BC7)
    .function("setXUASTCLDRForceDisableRGBDualPlane", optional_override([](basis_encoder& self, bool flag) {
        self.m_params.m_xuastc_ldr_force_disable_rgb_dual_plane = flag;
    }))

    // Accept a xuastc_ldr_syntax enum or its numeric ID.
    .function("setXUASTCLDRSyntax", optional_override([](basis_encoder& self, const val& syntax) {
        self.m_params.m_xuastc_ldr_syntax = get_xuastc_ldr_syntax(syntax);
    }))

    // Sets the ASTC/XUASTC LDR: compressor effort level [0,10] (encoding time vs. max achievable quality tradeoff, higher=slower)
    // This is like setCompressionLevel() above, but for only ASTC/UASTC LDR 4x4-12x12, and has a different range.
    .function("setASTCOrXUASTCLDREffortLevel", optional_override([](basis_encoder& self, int effort_level) {
        self.m_params.m_xuastc_ldr_effort_level = effort_level;
    }))

    // Sets the ASTC/XUASTC/XUBC7 LDR channel weights
	// The default channel weights are 9,11,1,11 - so override them for linear content (like normal maps or non-sRGB content).
    .function("setASTCOrXUASTCLDRWeights", optional_override([](basis_encoder& self, uint32_t x, uint32_t y, uint32_t z, uint32_t w) {
        self.m_params.m_ldr_channel_weights[0] = x;
        self.m_params.m_ldr_channel_weights[1] = y;
        self.m_params.m_ldr_channel_weights[2] = z;
        self.m_params.m_ldr_channel_weights[3] = w;
    }))
	
	// Sets the ASTC/XUASTC/XUBC7 LDR channel weights
	// The default channel weights are 9,11,1,11 - so override them for linear content (like normal maps or non-sRGB content).
    .function("setLDRChannelWeights", optional_override([](basis_encoder& self, uint32_t x, uint32_t y, uint32_t z, uint32_t w) {
        self.m_params.m_ldr_channel_weights[0] = x;
        self.m_params.m_ldr_channel_weights[1] = y;
        self.m_params.m_ldr_channel_weights[2] = z;
        self.m_params.m_ldr_channel_weights[3] = w;
    }))

	// Enable/disable XUASTC LDR blur candidates (very slow)
	.function("setXUASTCLDRUseBlurring", optional_override([](basis_encoder& self, bool use_blurring) {
        self.m_params.m_xuastc_ldr_blurring = use_blurring;
    }))
	
	// Select the XUASTC LDR block encoder backend(s), compressor_mode is enum xuastc_ldr_astc_comp_selection
	.function("setXUASTCLDRSelectCompressor", optional_override([](basis_encoder& self, int compressor_mode) {
        self.m_params.m_xuastc_ldr_astc_comp_selection = compressor_mode;
    }))

	// Enable/disable the ASTCG->ASTCF watchdog fallback for invalid or degraded ASTCG blocks (default: true)
	.function("setXUASTCLDRASTCGWatchdog", optional_override([](basis_encoder& self, bool enable_watchdog) {
        self.m_params.m_xuastc_ldr_astcg_watchdog = enable_watchdog;
    }))
	
	.function("setXUASTCLDRSharpenMode", optional_override([](basis_encoder& self, int sharpen_mode) {
        self.m_params.m_xuastc_ldr_sharpen_mode = sharpen_mode;
    }))
	
	.function("setXUASTCLDRSharpenAmount", optional_override([](basis_encoder& self, float sharpen_amount) {
        self.m_params.m_xuastc_ldr_sharpen_amount = sharpen_amount;
    }))

	.function("setXUASTCLDRSharpenSigma", optional_override([](basis_encoder& self, float sharpen_sigma) {
        self.m_params.m_xuastc_ldr_sharpen_sigma = sharpen_sigma;
    }))
	
	// Enable/disable deblocking on large block sizes during encoding (also writes the DeblockFilterID key to the output ktx2 file)
	// deblocking_mode is enum xuastc_ldr_deblocking_mode
	.function("setXUASTCLDRDeblockingMode", optional_override([](basis_encoder& self, int deblocking_mode) {
        self.m_params.m_xuastc_ldr_deblocking_mode = deblocking_mode;
    }))
	
    // Sets the # of deblocking passes utilized [2,256], 256=auto (set automatically from XUASTC LDR effort level)
	.function("setXUASTCLDRNumDeblockingPasses", optional_override([](basis_encoder& self, int num_passes) {
        self.m_params.m_xuastc_ldr_num_deblocking_passes = num_passes;
    }))
	
	// Try simplified latent configs (better low bitrate quality)
	.function("setXUASTCLDRHeavySubsetUsage", optional_override([](basis_encoder& self, bool flag) {
        self.m_params.m_xuastc_ldr_heavy_subset_usage = flag;
    }))

	// XUASTC LDR: the max # of independently decodable (multithreaded transcodable) stripes per level [0,16] (all three profiles), default BASISU_XUASTC_LDR_DEFAULT_MAX_STRIPES (8).
	// 0 or 1 disables striping (even with setXUASTCLDRForceStripes): full ZStd output older transcoders can decode (full arith/hybrid also need setXUASTCLDRModelPriming(false), or call setXUASTCLDR25Compatible(true)).
	// Command line tool: -xuastc_ldr_max_stripes N (and -xuastc_ldr_no_stripes = 0).
	.function("setXUASTCLDRMaxStripes", optional_override([](basis_encoder& self, uint32_t max_stripes) {
        self.m_params.m_xuastc_ldr_max_stripes = max_stripes;
    }))

	// XUASTC LDR: if non-zero, overrides the automatic count from setXUASTCLDRMaxStripes (but is ignored when that disables striping, 0 or 1): every level setXUASTCLDRMaxStripes applies to uses up to this many stripes [0,16] (clamped per level; levels with <= 64 blocks always get 1), default 0 (automatic). Command line tool: -xuastc_ldr_force_stripes N
	.function("setXUASTCLDRForceStripes", optional_override([](basis_encoder& self, uint32_t force_stripes) {
        self.m_params.m_xuastc_ldr_force_stripes = force_stripes;
    }))

	// XUASTC LDR: decode each encoded level back and verify it (default true). Command line tool: -xuastc_ldr_no_self_validate (= false)
	.function("setXUASTCLDRSelfValidate", optional_override([](basis_encoder& self, bool flag) {
        self.m_params.m_xuastc_ldr_self_validate = flag;
    }))

	// XUASTC LDR: arith model priming on the levels of full arith and hybrid files with 3 or more blocks (default true: smaller files, same decoded image up to the known SIMD vs. scalar IDCT rounding difference, needs a transcoder with priming support). false = unprimed models (for files released transcoders decode, also setXUASTCLDRMaxStripes(0), or call setXUASTCLDR25Compatible(true)). Command line tool: -xuastc_ldr_no_model_priming (= false)
	.function("setXUASTCLDRModelPriming", optional_override([](basis_encoder& self, bool flag) {
        self.m_params.m_xuastc_ldr_model_priming = flag;
    }))

	// XUASTC LDR: v2.5 transcoder compatibility (command line tool: -xuastc_25_compatible / -xuastc_ldr_25_compatible).
	// true: disables striping (m_xuastc_ldr_max_stripes = 0, m_xuastc_ldr_force_stripes = 0) and arithmetic/hybrid model priming
	// (m_xuastc_ldr_model_priming = false) so v2.5 transcoders can decode the output (all three profiles: Zstd, hybrid, full arith;
	// .ktx2 output is recommended so v2.5 also honors DeblockFilterID). Disables threaded decoding (striping) and model priming.
	// false: restores default striping (BASISU_XUASTC_LDR_DEFAULT_MAX_STRIPES, force stripes 0) and model priming (true).
	// Note: because this directly writes m_xuastc_ldr_max_stripes, m_xuastc_ldr_force_stripes, and m_xuastc_ldr_model_priming,
	// call it instead of (or after) setXUASTCLDRMaxStripes()/setXUASTCLDRForceStripes()/setXUASTCLDRModelPriming() when true;
	// avoid calling setXUASTCLDR25Compatible(false) after setting custom stripe or priming options.
	.function("setXUASTCLDR25Compatible", optional_override([](basis_encoder& self, bool flag) {
        if (flag)
        {
            self.m_params.m_xuastc_ldr_max_stripes = 0;
            self.m_params.m_xuastc_ldr_force_stripes = 0;
            self.m_params.m_xuastc_ldr_model_priming = false;
        }
        else
        {
            self.m_params.m_xuastc_ldr_max_stripes = basisu::astc_ldr::DEFAULT_MAX_STRIPES;
            self.m_params.m_xuastc_ldr_force_stripes = 0;
            self.m_params.m_xuastc_ldr_model_priming = true;
        }
    }))

	// XUASTC LDR RDO low-level tuning (the level itself is the unified setLRDOLevel()), by name (the field names of basisu::astc_ldr::xuastc_ldr_rdo_tuning
	// in encoder/basisu_astc_ldr_encode.h without "m_", e.g. "seam_weight", "mask_lo"; getXUASTCLDRRDOTuningDefaults() lists them). Values are clamped to
	// each one's range. Returns false (and prints why) for an unknown name, a non-finite value, or when XUASTC LDR RDO isn't compiled in (isLRDOSupported()
	// is false for the XUASTC LDR formats).
	.function("setXUASTCLDRRDOTuning", optional_override([](basis_encoder& self, std::string name, double value) -> bool {
        if (!basisu::astc_ldr::is_xuastc_ldr_rdo_supported())
        {
            printf("setXUASTCLDRRDOTuning: XUASTC LDR RDO isn't compiled into this encoder (BASISU_SUPPORT_XUASTC_LDR_LRDO=0)\n");
            return false;
        }
        if (!self.m_params.m_xuastc_ldr_rdo_tuning.set_value(name.c_str(), value))
        {
            printf("setXUASTCLDRRDOTuning: unknown name \"%s\" or non-finite value. Valid names: %s\n", name.c_str(), get_xuastc_ldr_rdo_tuning_names().c_str());
            return false;
        }
        return true;
    }))

	// Returns a XUASTC LDR RDO tuning value by name (NaN, and a printed message, for an unknown name).
	.function("getXUASTCLDRRDOTuning", optional_override([](basis_encoder& self, std::string name) -> double {
        double v = 0.0;
        if (!self.m_params.m_xuastc_ldr_rdo_tuning.get_value(name.c_str(), v))
        {
            printf("getXUASTCLDRRDOTuning: unknown name \"%s\". Valid names: %s\n", name.c_str(), get_xuastc_ldr_rdo_tuning_names().c_str());
            return std::numeric_limits<double>::quiet_NaN();
        }
        return v;
    }))

	// Returns all of this encoder's XUASTC LDR RDO tuning values as a JSON object string.
	.function("getXUASTCLDRRDOTuningJSON", optional_override([](basis_encoder& self) -> std::string {
        return self.m_params.m_xuastc_ldr_rdo_tuning.get_json();
    }))

	// Resets the XUASTC LDR RDO tuning values to the defaults.
	.function("resetXUASTCLDRRDOTuning", optional_override([](basis_encoder& self) {
        self.m_params.m_xuastc_ldr_rdo_tuning.clear();
    }))
	
	// --- XUBC7 related options
	.function("setXUBC7EffortLevel", optional_override([](basis_encoder& self, int effort_level) {
        self.m_params.m_xubc7_effort_level = effort_level;
    }))	
	
	.function("setXUBC7NumStripes", optional_override([](basis_encoder& self, int num_stripes) {
        self.m_params.m_xubc7_num_stripes = num_stripes;
    }))

	// Selects the BC7 base encoder XUBC7 packs with: cBC7F = built-in fast packer
	// (default), cBC7E_Scalar = slower, higher quality. encoder is enum
	// xubc7_bc7_encoder_type.
	.function("setXUBC7Encoder", optional_override([](basis_encoder& self, int encoder) {
        self.m_params.m_xubc7_encoder = encoder;
    }))

	// bc7e_scalar quality level [0,6] (only used when the encoder is bc7e_scalar).
	.function("setXUBC7BC7EScalarLevel", optional_override([](basis_encoder& self, int level) {
        self.m_params.m_xubc7_bc7e_scalar_level = level;
    }))

	// Exact opaque alpha (bc7f and bc7e_scalar; default false, the same as -xubc7_exact_opaque_alpha): every fully
	// opaque 4x4 block decodes alpha 255 exactly. Off, BC7 mode 6 may decode opaque alpha as 254 for slightly better RGB.
	.function("setXUBC7ExactOpaqueAlpha", optional_override([](basis_encoder& self, bool flag) {
        self.m_params.m_xubc7_exact_opaque_alpha = flag;
    }))

	// --- DDS export options (used by encodeToDDS()) ---

	// Sets the DDS output format from a token (case-insensitive), e.g. "bc1","bc2","bc3","bc4","bc5",
	// "bc7","a8r8g8b8","a8b8g8r8","r8","r8g8","r5g6b5","a1r5g5b5","a4r4g4b4","b5g6r5","r4g4b4a4", or "bc6h" (HDR). (b5g6r5 and
	// r4g4b4a4 are the transcoder's BGR565 / RGBA4444 layouts; DDS stores them losslessly as r5g6b5 / a4r4g4b4 bits.) Returns false on an
	// unrecognized token (and leaves the format unchanged). The sRGB-vs-UNORM DXGI variant is taken
	// from the sRGB transfer-function flag (setKTX2SRGBTransferFunc), not from this token.
	.function("setDDSFormat", optional_override([](basis_encoder& self, std::string token) {
        dds_output_format fmt;
        if (!parse_dds_output_format(token.c_str(), fmt))
            return false;
        if (!dds_output_format_is_dds_writable(fmt))	// basisu_pack's ASTC/ETC formats aren't DDS formats
            return false;
        self.m_dds_params.m_format = fmt;
        return true;
    }))

	// Sets the DDS output format directly from a dds_output_format enum value (e.g.
	// Module.dds_output_format.cDDSFmtBC7.value). Returns false on an out-of-range value (the
	// format is left unchanged); cDDSFmtInvalid/cDDSFmtTotal are not valid selections.
	.function("setDDSFormatEnum", optional_override([](basis_encoder& self, int format) {
        if ((format <= (int)cDDSFmtInvalid) || (format >= (int)cDDSFmtTotal) || !dds_output_format_is_dds_writable((dds_output_format)format))
            return false;
        self.m_dds_params.m_format = (dds_output_format)format;
        return true;
    }))

	// "bc7" DDS only: selects the BC7 base packer. encoder is enum dds_bc7_encoder
	// (cDDSBC7Encoder_BC7F = built-in fast packer (default), cDDSBC7Encoder_BC7E_Scalar = slower/better).
	// Returns false on an unrecognized value (the encoder is left unchanged).
	.function("setDDSBC7Encoder", optional_override([](basis_encoder& self, int encoder) {
        if ((encoder != cDDSBC7Encoder_BC7F) && (encoder != cDDSBC7Encoder_BC7E_Scalar))
            return false;
        self.m_dds_params.m_bc7_encoder = (dds_bc7_encoder)encoder;
        return true;
    }))

	// "bc7" DDS only (bc7f packer): quality level, enum dds_bc7f_level [0,2]
	// (0=analytical, 1=partially analytical (default), 2=non analytical / slowest-best).
	.function("setDDSBC7FLevel", optional_override([](basis_encoder& self, int level) {
        self.m_dds_params.m_bc7f_level = clamp(level, (int)cDDSBC7FLevel_Analytical, (int)cDDSBC7FLevel_NonAnalytical);
    }))

	// "bc7" DDS only (bc7e_scalar packer): quality level [0,6], 0=ultrafast..6=slowest.
	.function("setDDSBC7EScalarLevel", optional_override([](basis_encoder& self, int level) {
        self.m_dds_params.m_bc7e_scalar_level = clamp(level, 0, 6);
    }))

	// "bc7" DDS only (bc7f and bc7e_scalar; default false, the same as basisu -dds / basisu_pack -bc7_exact_opaque_alpha):
	// every fully opaque 4x4 block decodes alpha 255 exactly. Off, BC7 mode 6 may decode opaque alpha as 254.
	.function("setDDSBC7ExactOpaqueAlpha", optional_override([](basis_encoder& self, bool flag) {
        self.m_dds_params.m_bc7_exact_opaque_alpha = flag;
    }))

    // --- Low level options

    // Disables ETC1S selector RDO
    .function("setNoSelectorRDO", optional_override([](basis_encoder& self, bool no_selector_rdo_flag) {
        self.m_params.m_no_selector_rdo = no_selector_rdo_flag;
    }))

    // Disables ETC1S endpoint RDO
    .function("setNoEndpointRDO", optional_override([](basis_encoder& self, bool no_endpoint_rdo_flag) {
        self.m_params.m_no_endpoint_rdo = no_endpoint_rdo_flag;
    }))

    // Display output PSNR statistics
    // All formats
    .function("setComputeStats", optional_override([](basis_encoder& self, bool compute_stats_flag) {
        self.m_params.m_compute_stats = compute_stats_flag;
    }))
	
	.function("setPrintStats", optional_override([](basis_encoder& self, bool print_stats_flag) {
        self.m_params.m_print_stats = print_stats_flag;
    }))

	.function("setUseFastMetrics", optional_override([](basis_encoder& self, bool use_fast_metrics_flag) {
        self.m_params.m_use_fast_metrics = use_fast_metrics_flag ? 1 : 0;
    }))

    // Write output .PNG/.EXR files for debugging
    // All formats
    .function("setDebugImages", optional_override([](basis_encoder& self, bool debug_images_flag) {
        self.m_params.m_debug_images = debug_images_flag;
    }))
	
	.function("setStatusOutput", optional_override([](basis_encoder& self, bool status_output) {
        self.m_params.m_status_output = status_output;
    }))

  ;
#endif // BASISU_SUPPORT_ENCODING

}

// The ImageFile and HDRImage wrappers (js_basisu_wrap_image_class()): installed by this static constructor, which runs after EMSCRIPTEN_BINDINGS'
// (declared above in this file), before the module is handed to any caller code.
static struct js_image_wrap_init
{
    js_image_wrap_init()
    {
        js_basisu_wrap_image_class(0, JS_IMAGE_MAX_MIP_LEVELS);
        js_basisu_wrap_image_class(1, JS_IMAGE_MAX_MIP_LEVELS);
    }
} g_js_image_wrap_init;
