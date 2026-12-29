/**
 * Basis Universal single file library. Generated using:
 * \code
 *	./combine.py -r ../../transcoder -k ../../zstd/zstd.h -o basisu_transcoder.cpp basisu_transcoder-in.cpp
 * \endcode
 *
 * Compiler notes: requires C++17 (-std=c++17 on GCC/Clang, /std:c++17 on MSVC) and -fno-strict-aliasing on
 * GCC/Clang. Fast-math (-ffast-math, -Ofast, -ffinite-math-only, /fp:fast) is unsupported. Recommended for
 * bit-exact scalar-vs-SIMD and cross-ISA / cross-compiler output on FMA-capable targets (ARM64/AArch64, RISC-V,
 * or x86-64 with -mfma/-march=native): pass -ffp-contract=off on GCC/Clang (MSVC's default /fp:precise already
 * disables FMA contraction; #pragma STDC FP_CONTRACT OFF alone is ignored by GCC and overridden by Clang's
 * -ffp-contract=fast). Omitting -ffp-contract=off is completely safe and preserves full quality; only rare float
 * rounding tie-breaks may differ by a bit.
 */

/*
 * Transcoder build options for known platforms (iOS has ETC, ASTC and PVRTC;
 * Emscripten adds DXT to iOS's options; Android adds PVRTC2 and ATC to
 * Emscripten's options; other platforms build all except FXT1).
 *
 * All defaults are guarded with #ifndef so callers can override them via -D.
 *
 * See https://github.com/BinomialLLC/basis_universal#shrinking-the-transcoders-compiled-size
 */
#ifdef __APPLE__
	#include <TargetConditionals.h>
#endif
#if defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE
	#ifndef BASISD_SUPPORT_DXT1
		#define BASISD_SUPPORT_DXT1  0
	#endif
	#ifndef BASISD_SUPPORT_DXT5A
		#define BASISD_SUPPORT_DXT5A 0
	#endif
#endif
#if (defined(TARGET_OS_IPHONE) && TARGET_OS_IPHONE) || defined(__EMSCRIPTEN__) || defined(__ANDROID__)
	#ifndef BASISD_SUPPORT_BC7
		#define BASISD_SUPPORT_BC7 0
	#endif
	#ifndef __ANDROID__
		#ifndef BASISD_SUPPORT_ATC
			#define BASISD_SUPPORT_ATC 0
		#endif
		#ifndef BASISD_SUPPORT_PVRTC2
			#define BASISD_SUPPORT_PVRTC2 0
		#endif
	#endif
#endif
#ifndef BASISD_SUPPORT_FXT1
	#define BASISD_SUPPORT_FXT1 0
#endif

/*
 * KTX2 support enabled by default.
 */
#ifndef BASISD_SUPPORT_KTX2
	#define BASISD_SUPPORT_KTX2 1
#endif

#ifndef BASISU_ASTC_HELPERS_IMPLEMENTATION
	#define BASISU_ASTC_HELPERS_IMPLEMENTATION
#endif

#include "basisu_transcoder.cpp"

/**
 * Collection of unused functions and const variables to work around \c
 * -Wunused-function and \c -Wunused-const-variable warnings.
 *
 * \todo LTO does its thing so any unused are removed but is there a better way?
 */
void _basisu_translib_dummy() {
	// These first ones are not used at all
	BASISU_NOTE_UNUSED(&basisu::byteswap16);
	BASISU_NOTE_UNUSED(&basisu::byteswap32);
	BASISU_NOTE_UNUSED(basisu::BASISU_PATH_SEPERATOR_CHAR);
	BASISU_NOTE_UNUSED(basisu::cHuffmanTotalSortedCodelengthCodes);
	BASISU_NOTE_UNUSED(basist::COLOR5_PAL0_DELTA_LO);
	BASISU_NOTE_UNUSED(basist::COLOR5_PAL0_DELTA_HI);
	BASISU_NOTE_UNUSED(basist::COLOR5_PAL1_DELTA_LO);
	BASISU_NOTE_UNUSED(basist::COLOR5_PAL1_DELTA_HI);
	BASISU_NOTE_UNUSED(basist::COLOR5_PAL2_DELTA_LO);
	BASISU_NOTE_UNUSED(basist::COLOR5_PAL2_DELTA_HI);
	BASISU_NOTE_UNUSED(basist::COLOR5_PAL2_PREV_HI);
	BASISU_NOTE_UNUSED(basist::COLOR5_PAL_MIN_DELTA_B_RUNLEN);
	BASISU_NOTE_UNUSED(basist::COLOR5_PAL_DELTA_5_RUNLEN_VLC_BITS);
	BASISU_NOTE_UNUSED(basist::NO_ENDPOINT_PRED_INDEX);
	BASISU_NOTE_UNUSED(basist::MAX_SELECTOR_HISTORY_BUF_SIZE);
#if BASISD_SUPPORT_ETC2_EAC_A8
	// Unused but only when building with EAC
	BASISU_NOTE_UNUSED(basist::g_eac_modifier_table);
#endif
#if BASISD_SUPPORT_PVRTC1 == 0
	// Unused only when not building with PVRTC
	BASISU_NOTE_UNUSED(basist::g_etc1_inten_tables16);
	BASISU_NOTE_UNUSED(basist::g_etc1_inten_tables48);
	BASISU_NOTE_UNUSED(basist::g_etc_5_to_8);
	BASISU_NOTE_UNUSED(basist::g_etc1_x_selector_unpack);
#endif
}
