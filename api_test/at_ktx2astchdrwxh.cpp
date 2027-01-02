// File: at_ktx2astchdrwxh.cpp - basisu_api_test: group astchdr, standard ASTC HDR KTX2 files at the 12 other 2D block sizes (vkFormat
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

// VK_FORMAT_ASTC_WxH_SFLOAT_BLOCK, DFD color model ASTC 162: basis_tex_format::cASTC_HDR_5x4-cASTC_HDR_12x12 = 42-53, KTX2-read-only) and their copy
// targets transcoder_texture_format::cTFASTC_HDR_5x4_RGBA-cTFASTC_HDR_12x12_RGBA (42-53).
//
// The enums, tables and helpers (no transcoding):
// - support/table: basis_is_format_supported() for every one of the 55 x 54 (target, source format) pairs equals a hand-written table (default
//   build: every BASISD_SUPPORT_* macro on; otherwise only the build-independent rows are checked), and bt_basis_is_format_supported() agrees.
//   In particular UASTC LDR 4x4 (a deny-list in the library) supports none of the 12 new targets (review finding B1), and each new source format
//   supports exactly its own block size's copy target, BC6H, RGBA/RGB half and RGB 9E5.
// - support/targets: the 12 new targets' block size, bytes per block, HDR, alpha, ASTC, uncompressed, name, basisu::texture_format (and its
//   block size and HDR/ASTC predicates), the transcoded image size, and the C API's answers; bt_basis_transcoder_format_is_compiled_in().
// - support/sources: the 12 new source formats' block size (both helpers), HDR, name, best ASTC target, basis_tex_format_is_std_astc_hdr(),
//   not encodable / not .basis, never deblocked; the C API's answers; bu_compress_texture() rejects them cleanly.
// - support/block_formats: the 12 internal block_format values' block size, HDR, ASTC and name.
//
// The transcode path (plan steps 4-5: basisu_lowlevel_astc_hdr_transcoder). The copy target is the stored blocks; RGBA_HALF / RGB_HALF / RGB_9E5 are
// astc_helpers decodes clipped to the output's pitch and rows (texels past the image but inside the decoded extent num_blocks*W x num_blocks*H are
// written when the pitch/rows reach them, like ASTC HDR 6x6); BC6H re-encodes the decode with astc_6x6_hdr::fast_encode_bc6h() (HQ: 1 two-subset
// pattern, else 0), sign-bit halfs clamped to +0, and a BC6H texel past the decoded extent takes the last decoded texel on that axis (the 6x6/6x6i
// edge rule, plan Q3/S5). Every check is against an oracle written from that definition with a different code shape (the whole image decoded into a
// flat padded buffer [y * ew + x], then clamped per axis and encoded block by block), byte for byte, HQ 0 and 1:
// - files/<name>: the tracked files in <ktx2 files dir>/astc_hdr_allsizes/ (--ktx2-files or BASISU_KTX2_TEST_FILES; quick: <WxH>_desk_64x64 per size
//   and the NEG_ / *_badblock.ktx2 files): every image vs the oracle, every row of <name>.hashes.txt, RGBA_HALF / RGB_HALF vs ARM astcenc 5.7.1 -dh
//   (astcenc_dh_hashes.txt), and a loose level 0 BC6H quality bound per block size (g_bc6h_bound); NEG_ files rejected (or, for a valid container
//   with a bad block, a truncated level or a bad Zstd frame, every decoded target fails cleanly); writer_dfd/<WxH>: this file's KTX2 writer emits
//   the tracked files' DFD byte for byte.
// - shapes/<WxH>/<name>[_zstd]: files from this file's own KTX2 writer (model 162, KTX-Software's DFD) of random valid blocks: 1x1, odd sizes, mips,
//   arrays, cubemaps, cube arrays and the edge-rule sizes (edge_<w>x<h>: dims where the rule fires on each 5/6/10 axis and the image isn't a whole
//   number of blocks, so "replicate the last decoded texel" and "clamp to the image" give different BC6H, which the case requires), NONE == Zstd;
//   BC6H and the halfs/9E5 at wide pitches (and extra rows) into prefilled buffers.
// - crafted/<WxH>/<kind>: LDR/HDR CEMs, dual plane (at exactly 64 weights where the block allows it), 2-4 partitions, the largest weight grids, LDR
//   void extents; negative and -0.0 HDR void extents (BC6H 0x0000 in those channels, the halfs keep the bits, 9E5 0).
// - invalid/<WxH>/<kind>: reserved block mode, NaN/+Inf/-Inf void extents, a weight grid bigger than the block, dual plane with over 64 weights,
//   4 partitions + dual plane (the reserved mode and NaN/Inf void extent reasons asserted via astc_helpers; the others only rejected): the copy succeeds,
//   decoded targets fail cleanly, serial and threaded, the bad block first or last (the last band).
// - thread/<WxH>/<name>: serial == job pools of 1-32 threads for every target and HQ, queueing exactly hdr_bands(cHDRBandStdWxH, W, H, ...) tasks:
//   64 and 65 blocks, bands of exactly P = 4/gcd(H,4) rows, P*3 +- 1 rows, a partial-block image, 64x64 (serial) and 16 x 32 blocks (2 bands
//   at the 256-block minimum of blocks under 32 texels, 4 at the 128-block one, asserted by hand); --extended: 4096 wide.
// - lowlevel/<WxH>/<name>: the class directly (BC6H block strides 16 and 32, pitches, serial and threaded, transcode_image()); lowlevel/caller_errors.
// - rejected/<WxH>/<kind>: init() rejections built in memory (DFD dims, supercompression, vkFormat, DFD model, SGD, depth, DFD samples), truncated
//   level and bad Zstd frame; accepted/<WxH>/...: what isn't checked.
// Tiers: quick = 3 block sizes (6x5, 10x6, 12x12) for the in-memory subgroups and one file per size; --full = all 12 sizes, all files, all APIs;
// --extended = also 4096 wide threading levels.
#include "api_test.h"
#include "../transcoder/basisu_transcoder_internal.h"
#include "../transcoder/basisu_astc_hdr_core.h"
#include "../encoder/basisu_wasm_api.h"
#if BASISD_SUPPORT_KTX2_ZSTD
	#if defined(BASISU_ZSTD_HEADER)
		#include BASISU_ZSTD_HEADER
	#elif BASISD_USE_EXTERNAL_ZSTD
		#include <zstd.h>
	#else
		#include "../zstd/zstd.h"
	#endif
	#if !defined(ZSTD_VERSION_NUMBER) || (ZSTD_VERSION_NUMBER < 10400)
		#error "Basis Universal requires Zstd 1.4.0 or later (ZSTD_VERSION_NUMBER >= 10400)"
	#endif
#endif
#include <algorithm>
#include <array>
#include <math.h>
#include <memory>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

using namespace basist;

namespace at
{
	namespace
	{
		struct astc_hdr_size
		{
			uint32_t m_w, m_h;
			basis_tex_format m_src;
			transcoder_texture_format m_tf;
			basisu::texture_format m_texfmt;
			block_format m_bf;
			const char* m_pSrc_name;	// basis_get_tex_format_name()
			const char* m_pTf_name;		// basis_get_format_name()
			uint32_t m_btf_c, m_bt_tf_c;	// the C API's BTF_* / BT_TF_* values
		};

#define AT_HDR_SIZE(w, h, W, H) { w, h, basis_tex_format::cASTC_HDR_##w##x##h, transcoder_texture_format::cTFASTC_HDR_##w##x##h##_RGBA, \
	basisu::texture_format::cASTC_HDR_##w##x##h, block_format::cASTC_HDR_##w##x##h, "ASTC_HDR_" #w "x" #h, "ASTC_HDR_" #W "X" #H "_RGBA", \
	BTF_ASTC_HDR_##W##X##H, BT_TF_ASTC_HDR_##W##X##H##_RGBA }

		// Hand-written: the 12 sizes in enum order (the ASTC LDR order, by total # of samples), values 42-53.
		const astc_hdr_size g_sizes[12] =
		{
			AT_HDR_SIZE(5, 4, 5, 4), AT_HDR_SIZE(5, 5, 5, 5), AT_HDR_SIZE(6, 5, 6, 5), AT_HDR_SIZE(8, 5, 8, 5),
			AT_HDR_SIZE(8, 6, 8, 6), AT_HDR_SIZE(10, 5, 10, 5), AT_HDR_SIZE(10, 6, 10, 6), AT_HDR_SIZE(8, 8, 8, 8),
			AT_HDR_SIZE(10, 8, 10, 8), AT_HDR_SIZE(10, 10, 10, 10), AT_HDR_SIZE(12, 10, 12, 10), AT_HDR_SIZE(12, 12, 12, 12)
		};
#undef AT_HDR_SIZE

		const uint32_t NUM_TF = 55, NUM_BTF = 54;

		// Most BASISD_SUPPORT_* defaults live in basisu_transcoder.cpp, so this file only sees the ones set on the command line (a compile-out build)
		// or in the headers: g_macros_default is false if any is 0.
#if (defined(BASISD_SUPPORT_UASTC) && !BASISD_SUPPORT_UASTC) || (defined(BASISD_SUPPORT_UASTC_HDR) && !BASISD_SUPPORT_UASTC_HDR) || \
	(!BASISD_SUPPORT_XUASTC) || (!BASISD_SUPPORT_KTX2_ZSTD) || (defined(BASISD_SUPPORT_DXT1) && !BASISD_SUPPORT_DXT1) || \
	(defined(BASISD_SUPPORT_DXT5A) && !BASISD_SUPPORT_DXT5A) || (defined(BASISD_SUPPORT_BC7_MODE5) && !BASISD_SUPPORT_BC7_MODE5) || \
	(defined(BASISD_SUPPORT_ETC2_EAC_A8) && !BASISD_SUPPORT_ETC2_EAC_A8) || (defined(BASISD_SUPPORT_ASTC) && !BASISD_SUPPORT_ASTC) || \
	(defined(BASISD_SUPPORT_ATC) && !BASISD_SUPPORT_ATC) || (defined(BASISD_SUPPORT_FXT1) && !BASISD_SUPPORT_FXT1) || \
	(defined(BASISD_SUPPORT_PVRTC1) && !BASISD_SUPPORT_PVRTC1) || (defined(BASISD_SUPPORT_PVRTC2) && !BASISD_SUPPORT_PVRTC2) || \
	(defined(BASISD_SUPPORT_ETC2_EAC_RG11) && !BASISD_SUPPORT_ETC2_EAC_RG11) || (defined(BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC) && !BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC)
		const bool g_macros_default = false;
#else
		const bool g_macros_default = true;
#endif

		// ASTC HDR compiled in (BASISD_SUPPORT_UASTC_HDR, which this file can't see): UASTC HDR 4x4 -> BC6H.
		bool astc_hdr_compiled_in()
		{
			return basis_is_format_supported(transcoder_texture_format::cTFBC6H, basis_tex_format::cUASTC_HDR_4x4);
		}

		// The default build: every transcoder target (0-41) and source family compiled in, the hand-written table's assumption. Probed at run time; in
		// a build whose macros are the defaults it must hold (check_support_table() fails otherwise), so a broken probe can't silently skip the table.
		bool default_build()
		{
			for (uint32_t t = 0; t < 42; t++)
				if (!bt_basis_transcoder_format_is_compiled_in(t))
					return false;
			return basis_is_format_supported(transcoder_texture_format::cTFBC7_RGBA, basis_tex_format::cUASTC_LDR_4x4) &&	// UASTC LDR
				astc_hdr_compiled_in() &&																					// UASTC/ASTC HDR
				basis_is_format_supported(transcoder_texture_format::cTFRGBA32, basis_tex_format::cXUASTC_LDR_4x4) &&		// XUASTC LDR
				basis_is_format_supported(transcoder_texture_format::cTFBC7_RGBA, basis_tex_format::cXUBC7) &&				// XUBC7 (Zstd)
				basis_is_format_supported(transcoder_texture_format::cTFASTC_HDR_4x4_RGBA, basis_tex_format::cBC6H);		// the ASTC HDR 4x4 RT encoder
		}

		typedef std::vector<uint32_t> tf_list;

		tf_list operator+(tf_list a, const tf_list& b) { a.insert(a.end(), b.begin(), b.end()); return a; }

		// Hand-written expected supported targets (transcoder_texture_format values) of source format b in the default build.
		tf_list expected_targets(uint32_t b)
		{
			// LDR targets every UASTC LDR 4x4 / XUASTC LDR / ASTC LDR / XUBC7 / BC1-5/BC7 KTX2 source has: ETC1, ETC2 RGBA, BC1, BC3, BC4, BC5, BC7 (and its legacy alias 7),
			// PVRTC1 RGB/RGBA, ASTC LDR 4x4, RGBA32, RGB565, BGR565, RGBA4444, EAC R11/RG11, ETC2 RGB.
			const tf_list ldr = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 13, 14, 15, 16, 20, 21, 41 };
			// HDR: BC6H, RGB half, RGBA half, RGB 9E5.
			const tf_list hdr = { 22, 24, 25, 26 };

			switch (b)
			{
			case 0: return ldr + tf_list{ 11, 12, 17, 18, 19 };	// ETC1S: also ATC RGB/RGBA, FXT1, PVRTC2 RGB/RGBA
			case 1: return ldr;									// UASTC LDR 4x4 (no HDR target of any block size: B1)
			case 2: return hdr + tf_list{ 23 };					// UASTC HDR 4x4: + ASTC HDR 4x4
			case 3: case 4: return hdr + tf_list{ 27 };			// ASTC HDR 6x6, UASTC HDR 6x6i: + ASTC HDR 6x6
			// XUASTC LDR 4x4-12x12 (5-18) and ASTC LDR 4x4-12x12 (19-32): + the native ASTC LDR block size (4x4 is 10, already listed; 5x4-12x12 are 28-40)
			case 5: case 19: return ldr;
			case 6: case 20: return ldr + tf_list{ 28 };	// 5x4
			case 7: case 21: return ldr + tf_list{ 29 };	// 5x5
			case 8: case 22: return ldr + tf_list{ 30 };	// 6x5
			case 9: case 23: return ldr + tf_list{ 31 };	// 6x6
			case 10: case 24: return ldr + tf_list{ 32 };	// 8x5
			case 11: case 25: return ldr + tf_list{ 33 };	// 8x6
			case 12: case 26: return ldr + tf_list{ 34 };	// 10x5
			case 13: case 27: return ldr + tf_list{ 35 };	// 10x6
			case 14: case 28: return ldr + tf_list{ 36 };	// 8x8
			case 15: case 29: return ldr + tf_list{ 37 };	// 10x8
			case 16: case 30: return ldr + tf_list{ 38 };	// 10x10
			case 17: case 31: return ldr + tf_list{ 39 };	// 12x10
			case 18: case 32: return ldr + tf_list{ 40 };	// 12x12
			case 33: return ldr;							// XUBC7
			// BC1-5/BC7 KTX2 (34-39): the DDS transcoder's LDR targets, the same as the other LDR sources'
			case 34: case 35: case 36: case 37: case 38: case 39: return ldr;
			case 40: case 41: return hdr + tf_list{ 23 };	// BC6H KTX2, standard ASTC HDR 4x4 KTX2: + ASTC HDR 4x4
			// Standard ASTC HDR 5x4-12x12 KTX2 (42-53): + the copy target of the same block size (42-53), nothing else
			default: break;
			}
			if ((b >= 42) && (b <= 53))
				return hdr + tf_list{ b };
			return {};
		}

		bool contains(const tf_list& l, uint32_t v)
		{
			for (uint32_t x : l)
				if (x == v)
					return true;
			return false;
		}
	} // anonymous namespace

	static void check_support_table()
	{
		if (!case_begin("astchdr/support/table"))
			return;

		static_assert((uint32_t)transcoder_texture_format::cTFTotalTextureFormats == 55, "update this table: transcoder_texture_format changed");
		static_assert((uint32_t)basis_tex_format::cTotalFormats == 54, "update this table: basis_tex_format changed");

		const bool def_build = default_build();
		if ((g_macros_default) && (!def_build))
			case_fail("this build's BASISD_SUPPORT_* macros are the defaults, but some target or source family isn't compiled in");

		uint32_t mismatches = 0;
		for (uint32_t b = 0; b < NUM_BTF; b++)
		{
			const tf_list want = expected_targets(b);
			for (uint32_t t = 0; t < NUM_TF; t++)
			{
				const bool got = basis_is_format_supported((transcoder_texture_format)t, (basis_tex_format)b);
				if (got != (bt_basis_is_format_supported(t, b) != 0))
					case_fail("bt_basis_is_format_supported(%u, %u) disagrees with basis_is_format_supported()", t, b);

				// Build-independent rows: the newer targets (42-53: ASTC HDR WxH; 54: RT-only BC2_RGBA) are never supported by any other source (B1: UASTC LDR 4x4 is a deny-list), and a
				// new source format never supports a target outside its own five.
				const bool new_target = (t >= 42), new_source = (b >= 42);
				if ((new_target || new_source) && got && (!contains(want, t)))
				{
					if (mismatches++ < 32)
						case_fail("basis_is_format_supported(%u (%s), %u (%s)) is true, expected false", t, basis_get_format_name((transcoder_texture_format)t),
							b, basis_get_tex_format_name((basis_tex_format)b));
					continue;
				}

				// The whole table: the default build only (a compiled out target or source family supports less).
				if ((def_build) && (got != contains(want, t)))
				{
					if (mismatches++ < 32)
						case_fail("basis_is_format_supported(%u (%s), %u (%s)) is %d, expected %d", t, basis_get_format_name((transcoder_texture_format)t),
							b, basis_get_tex_format_name((basis_tex_format)b), (int)got, (int)contains(want, t));
				}
			}
		}

		// B1 by name (the table above covers it too): UASTC LDR 4x4 supports none of the 12 new ASTC HDR targets or RT-only cTFBC2_RGBA.
		for (const astc_hdr_size& s : g_sizes)
			if (basis_is_format_supported(s.m_tf, basis_tex_format::cUASTC_LDR_4x4))
				case_fail("B1: UASTC LDR 4x4 claims %s", s.m_pTf_name);
		if (basis_is_format_supported(transcoder_texture_format::cTFBC2_RGBA, basis_tex_format::cUASTC_LDR_4x4))
			case_fail("B1: UASTC LDR 4x4 claims BC2_RGBA");

		// The new source formats in a build with ASTC HDR: exactly their five targets.
		if (astc_hdr_compiled_in())
		{
			for (const astc_hdr_size& s : g_sizes)
			{
				for (transcoder_texture_format t : { s.m_tf, transcoder_texture_format::cTFBC6H, transcoder_texture_format::cTFRGBA_HALF,
					transcoder_texture_format::cTFRGB_HALF, transcoder_texture_format::cTFRGB_9E5 })
					if (!basis_is_format_supported(t, s.m_src))
						case_fail("%s doesn't support %s", s.m_pSrc_name, basis_get_format_name(t));
			}
		}
		else
		{
			for (const astc_hdr_size& s : g_sizes)
				for (uint32_t t = 0; t < NUM_TF; t++)
					if (basis_is_format_supported((transcoder_texture_format)t, s.m_src))
						case_fail("ASTC HDR compiled out, yet %s supports target %u", s.m_pSrc_name, t);
		}

		if (!def_build)
			vlog("astchdr/support/table: not the default build (a BASISD_SUPPORT_* macro is 0): only the build-independent rows were checked\n");
		case_end();
	}

	static void check_support_targets()
	{
		if (!case_begin("astchdr/support/targets"))
			return;

		for (uint32_t i = 0; i < 12; i++)
		{
			const astc_hdr_size& s = g_sizes[i];
			const uint32_t t = (uint32_t)s.m_tf;
			if ((t != 42 + i) || (s.m_bt_tf_c != t))
				case_fail("%s: value %u, BT_TF_* %u, expected %u", s.m_pTf_name, t, s.m_bt_tf_c, 42 + i);
			if ((basis_get_block_width(s.m_tf) != s.m_w) || (basis_get_block_height(s.m_tf) != s.m_h))
				case_fail("%s: block size %ux%u, expected %ux%u", s.m_pTf_name, basis_get_block_width(s.m_tf), basis_get_block_height(s.m_tf), s.m_w, s.m_h);
			if (basis_get_bytes_per_block_or_pixel(s.m_tf) != 16)
				case_fail("%s: %u bytes per block", s.m_pTf_name, basis_get_bytes_per_block_or_pixel(s.m_tf));
			if ((!basis_transcoder_format_is_hdr(s.m_tf)) || (basis_transcoder_format_is_ldr(s.m_tf)) || (!basis_transcoder_format_has_alpha(s.m_tf)) ||
				(!basis_is_transcoder_texture_format_astc(s.m_tf)) || (!basis_transcoder_format_is_astc_hdr(s.m_tf)) ||
				(basis_transcoder_format_is_uncompressed(s.m_tf)) || (basis_get_uncompressed_bytes_per_pixel(s.m_tf) != 0))
				case_fail("%s: a wrong HDR/LDR/alpha/ASTC/uncompressed answer", s.m_pTf_name);
			if (strcmp(basis_get_format_name(s.m_tf), s.m_pTf_name) != 0)
				case_fail("%s: named %s", s.m_pTf_name, basis_get_format_name(s.m_tf));

			const basisu::texture_format tf = basis_get_basisu_texture_format(s.m_tf);
			if (tf != s.m_texfmt)
				case_fail("%s: basis_get_basisu_texture_format() is %d", s.m_pTf_name, (int)tf);
			if ((basisu::get_block_width(tf) != s.m_w) || (basisu::get_block_height(tf) != s.m_h) || (basisu::get_bytes_per_block_or_pixel(tf) != 16) ||
				(!basisu::is_hdr_texture_format(tf)) || (!basisu::is_astc(tf)) || (!basisu::is_hdr_astc(tf)) || (basisu::is_ldr_astc(tf)) ||
				(!basisu::is_block_based_texture_format(tf)))
				case_fail("%s: a wrong basisu::texture_format helper answer", s.m_pTf_name);

			// The transcoded size comes from the target's own block size: 13x7 texels.
			const uint32_t want_size = ((13 + s.m_w - 1) / s.m_w) * ((7 + s.m_h - 1) / s.m_h) * 16;
			if (basis_compute_transcoded_image_size_in_bytes(s.m_tf, 13, 7) != want_size)
				case_fail("%s: basis_compute_transcoded_image_size_in_bytes(13x7) is %u, expected %u", s.m_pTf_name,
					basis_compute_transcoded_image_size_in_bytes(s.m_tf, 13, 7), want_size);
			if ((!basis_validate_output_buffer_size(s.m_tf, want_size / 16, 13, 7, 0, 0)) || (basis_validate_output_buffer_size(s.m_tf, want_size / 16 - 1, 13, 7, 0, 0)))
				case_fail("%s: basis_validate_output_buffer_size() is wrong at 13x7", s.m_pTf_name);

			// The C API.
			if ((bt_basis_get_block_width(t) != s.m_w) || (bt_basis_get_block_height(t) != s.m_h) || (bt_basis_get_bytes_per_block_or_pixel(t) != 16) ||
				(!bt_basis_transcoder_format_is_hdr(t)) || (bt_basis_transcoder_format_is_ldr(t)) || (!bt_basis_transcoder_format_has_alpha(t)) ||
				(!bt_basis_transcoder_texture_format_is_astc(t)) || (bt_basis_transcoder_format_is_uncompressed(t)))
				case_fail("%s: a wrong C API answer", s.m_pTf_name);
			// Reachable only from the KTX2-read-only standard ASTC HDR file of the same size: compiled in exactly with the ASTC HDR code (plan Q7).
			if ((bt_basis_transcoder_format_is_compiled_in(t) != 0) != astc_hdr_compiled_in())
				case_fail("%s: bt_basis_transcoder_format_is_compiled_in() is %u", s.m_pTf_name, (uint32_t)bt_basis_transcoder_format_is_compiled_in(t));
		}

		// basis_transcoder_format_is_astc_hdr(): exactly 23, 27 and 42-53.
		for (uint32_t t = 0; t < NUM_TF; t++)
		{
			const bool want = (t == 23) || (t == 27) || ((t >= 42) && (t <= 53));
			if (basis_transcoder_format_is_astc_hdr((transcoder_texture_format)t) != want)
				case_fail("basis_transcoder_format_is_astc_hdr(%u) is %d", t, (int)!want);
		}
		if (bt_basis_transcoder_format_is_compiled_in((uint32_t)transcoder_texture_format::cTFBC2_RGBA))
			case_fail("bt_basis_transcoder_format_is_compiled_in(cTFBC2_RGBA) is true (RT/image-only)");

		// bt_basis_transcoder_format_is_compiled_in() for the older targets: still "reachable from a Basis-encoded (non KTX2-read-only) format".
		for (uint32_t t = 0; t < 42; t++)
		{
			bool want = false;
			for (uint32_t b = 0; b < NUM_BTF; b++)
				if ((!basis_tex_format_is_bc((basis_tex_format)b)) && (!basis_tex_format_is_std_astc_hdr((basis_tex_format)b)) &&
					(basis_is_format_supported((transcoder_texture_format)t, (basis_tex_format)b)))
					want = true;
			if ((bt_basis_transcoder_format_is_compiled_in(t) != 0) != want)
				case_fail("bt_basis_transcoder_format_is_compiled_in(%u) is %d, expected %d", t, (int)!want, (int)want);
		}
		if (bt_basis_transcoder_format_is_compiled_in(NUM_TF))
			case_fail("bt_basis_transcoder_format_is_compiled_in(%u) (out of range) is true", NUM_TF);
		case_end();
	}

	static void check_support_sources()
	{
		if (!case_begin("astchdr/support/sources"))
			return;

		for (uint32_t i = 0; i < 12; i++)
		{
			const astc_hdr_size& s = g_sizes[i];
			const uint32_t b = (uint32_t)s.m_src;
			if ((b != 42 + i) || (s.m_btf_c != b))
				case_fail("%s: value %u, BTF_* %u, expected %u", s.m_pSrc_name, b, s.m_btf_c, 42 + i);
			uint32_t w = 0, h = 0;
			get_basis_tex_format_block_size(s.m_src, w, h);
			if ((w != s.m_w) || (h != s.m_h) || (basis_tex_format_get_block_width(s.m_src) != s.m_w) || (basis_tex_format_get_block_height(s.m_src) != s.m_h))
				case_fail("%s: a wrong block size", s.m_pSrc_name);
			if ((!basis_tex_format_is_hdr(s.m_src)) || (basis_tex_format_is_ldr(s.m_src)) || (!basis_tex_format_is_std_astc_hdr(s.m_src)) ||
				(basis_tex_format_is_astc_ldr(s.m_src)) || (basis_tex_format_is_xuastc_ldr(s.m_src)) || (basis_tex_format_is_bc(s.m_src)) ||
				(basis_tex_format_is_xubc7(s.m_src)))
				case_fail("%s: a wrong format family answer", s.m_pSrc_name);
			if (strcmp(basis_get_tex_format_name(s.m_src), s.m_pSrc_name) != 0)
				case_fail("%s: named %s", s.m_pSrc_name, basis_get_tex_format_name(s.m_src));
			if (basis_get_transcoder_texture_format_from_basis_tex_format(s.m_src) != s.m_tf)
				case_fail("%s: the best ASTC target is %u", s.m_pSrc_name, (uint32_t)basis_get_transcoder_texture_format_from_basis_tex_format(s.m_src));
			if (basisu::basis_tex_format_is_encodable(s.m_src))
				case_fail("%s is encodable", s.m_pSrc_name);
			for (uint32_t t = 0; t < NUM_TF; t++)
				for (uint32_t f : { 0u, (uint32_t)cDecodeFlagsForceDeblockFiltering, (uint32_t)cDecodeFlagsNoDeblockFiltering })
					if (basis_will_deblock((transcoder_texture_format)t, s.m_src, f))
						case_fail("%s: basis_will_deblock(%u, flags 0x%x) is true (HDR is never deblocked)", s.m_pSrc_name, t, f);

			// The C API.
			if ((bt_basis_tex_format_get_block_width(b) != s.m_w) || (bt_basis_tex_format_get_block_height(b) != s.m_h) ||
				(!bt_basis_tex_format_is_hdr(b)) || (bt_basis_tex_format_is_ldr(b)) || (bt_basis_tex_format_is_astc_ldr(b)) ||
				(bt_basis_tex_format_is_xuastc_ldr(b)) || (bt_basis_tex_format_is_xubc7(b)) ||
				(bt_basis_get_transcoder_texture_format_from_basis_tex_format(b) != s.m_bt_tf_c))
				case_fail("%s: a wrong C API answer", s.m_pSrc_name);

			// bu_compress_texture(): not a format the encoder can produce, a clean failure (no assert).
			const uint64_t params = bu_new_comp_params();
			const uint64_t ofs = bu_alloc(16 * 16 * 4);
			memset((void*)(uintptr_t)ofs, 0x80, 16 * 16 * 4);
			bu_comp_params_set_image_rgba32(params, 0, ofs, 16, 16, 16 * 4);
			if (bu_compress_texture(params, b, 75, 2, (uint64_t)BU_COMP_FLAGS_KTX2_OUTPUT, 0.0f))
				case_fail("bu_compress_texture() accepted %s", s.m_pSrc_name);
			else if (bu_comp_params_get_error(params) != BU_COMP_ERROR_FAILED_INVALID_PARAMETERS)
				case_fail("bu_compress_texture(%s): error %u, expected BU_COMP_ERROR_FAILED_INVALID_PARAMETERS", s.m_pSrc_name, bu_comp_params_get_error(params));
			bu_free(ofs);
			bu_delete_comp_params(params);
		}

		// basis_tex_format_is_std_astc_hdr(): exactly 41 and 42-53 (not ASTC HDR 6x6, 3, nor UASTC HDR 4x4, 2).
		for (uint32_t b = 0; b < 300; b++)
		{
			const bool want = (b >= 41) && (b <= 53);
			if (basis_tex_format_is_std_astc_hdr((basis_tex_format)b) != want)
				case_fail("basis_tex_format_is_std_astc_hdr(%u) is %d", b, (int)!want);
		}
		case_end();
	}

	static void check_support_block_formats()
	{
		if (!case_begin("astchdr/support/block_formats"))
			return;

		for (uint32_t i = 0; i < 12; i++)
		{
			const astc_hdr_size& s = g_sizes[i];
			if ((get_block_width(s.m_bf) != s.m_w) || (get_block_height(s.m_bf) != s.m_h) || (!block_format_is_hdr(s.m_bf)) || (!block_format_is_astc(s.m_bf)) ||
				(basis_block_format_is_uncompressed(s.m_bf)))
				case_fail("block_format %s: a wrong helper answer", s.m_pSrc_name);
			if (strcmp(basis_get_block_format_name(s.m_bf), s.m_pSrc_name) != 0)
				case_fail("block_format %s: named %s", s.m_pSrc_name, basis_get_block_format_name(s.m_bf));
			// Appended after cETC2_RGB, in order (no existing value moved).
			if ((uint32_t)s.m_bf != (uint32_t)block_format::cETC2_RGB + 1 + i)
				case_fail("block_format %s: value %u", s.m_pSrc_name, (uint32_t)s.m_bf);
		}
		if ((uint32_t)block_format::cTotalBlockFormats != (uint32_t)block_format::cASTC_HDR_12x12 + 1)
			case_fail("block_format::cASTC_HDR_12x12 isn't the last value");
		case_end();
	}

	// ================================================================================================================================================
	// The transcode path.
	namespace
	{
		const transcoder_texture_format k_bc6h = transcoder_texture_format::cTFBC6H, k_rgba_half = transcoder_texture_format::cTFRGBA_HALF,
			k_rgb_half = transcoder_texture_format::cTFRGB_HALF, k_9e5 = transcoder_texture_format::cTFRGB_9E5;

		uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
		uint64_t rd64(const uint8_t* p) { return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32); }
		void wr32(uint8_t* p, uint32_t v) { for (uint32_t i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
		void wr64(uint8_t* p, uint64_t v) { wr32(p, (uint32_t)v); wr32(p + 4, (uint32_t)(v >> 32)); }

		uint32_t xrand(uint32_t& s)
		{
			s ^= s << 13;
			s ^= s >> 17;
			s ^= s << 5;
			return s;
		}

		uint32_t div_up(uint32_t a, uint32_t b) { return (a + b - 1) / b; }
		uint32_t level_dim(uint32_t d, uint32_t level) { return basisu::maximum<uint32_t>(d >> level, 1); }

		uint32_t full_levels(uint32_t w, uint32_t h)
		{
			uint32_t n = 1;
			while ((w > 1) || (h > 1))
			{
				w = basisu::maximum<uint32_t>(w >> 1, 1);
				h = basisu::maximum<uint32_t>(h >> 1, 1);
				n++;
			}
			return n;
		}

		// Hand-written (Vulkan, EXT_texture_compression_astc_hdr): VK_FORMAT_ASTC_<W>x<H>_SFLOAT_BLOCK. The vkFormat order puts 8x8 before 10x5 (the enum
		// order doesn't).
		uint32_t vk_format_of(uint32_t w, uint32_t h)
		{
			static const uint32_t s_vk[][3] =
			{
				{ 4, 4, 1000066000 }, { 5, 4, 1000066001 }, { 5, 5, 1000066002 }, { 6, 5, 1000066003 }, { 6, 6, 1000066004 }, { 8, 5, 1000066005 },
				{ 8, 6, 1000066006 }, { 8, 8, 1000066007 }, { 10, 5, 1000066008 }, { 10, 6, 1000066009 }, { 10, 8, 1000066010 }, { 10, 10, 1000066011 },
				{ 12, 10, 1000066012 }, { 12, 12, 1000066013 }
			};
			for (const auto& v : s_vk)
				if ((v[0] == w) && (v[1] == h))
					return v[2];
			return 0;
		}

		std::string size_name(const astc_hdr_size& s) { char buf[16]; snprintf(buf, sizeof(buf), "%ux%u", s.m_w, s.m_h); return buf; }

		// Quick: the in-memory subgroups at 3 block sizes (a 6 axis W and H, a 5 axis, a 10 axis, 12x12: the edge rule's axes and the biggest block).
		bool quick_size(const astc_hdr_size& s) { return ((s.m_w == 6) && (s.m_h == 5)) || ((s.m_w == 10) && (s.m_h == 6)) || ((s.m_w == 12) && (s.m_h == 12)); }
		bool size_enabled(const astc_hdr_size& s) { return g_opts.full() || quick_size(s); }

		// The BC6H edge rule fires on an axis of block dimension D at image dimension d when the BC6H blocks reach past the decoded extent.
		bool edge_rule_fires(uint32_t D, uint32_t d) { return 4 * div_up(d, 4) > div_up(d, D) * D; }
		bool is_edge_axis(uint32_t D) { return (D == 5) || (D == 6) || (D == 10); }
		// P / Q: the source block rows (columns) that hold whole BC6H block rows (columns).
		uint32_t bc6h_multiple(uint32_t D) { return ((D & 3) == 0) ? 1 : (((D & 1) == 0) ? 2 : 4); }
		// The documented default band minimum of a size (source blocks; independent of the hdr_bands() copy): 256 for blocks under 32 texels (5x4, 5x5, 6x5),
		// else 128 (BASISU_ASTC_HDR_WXH_SMALL_MIN_BLOCKS_PER_BAND / BASISU_ASTC_HDR_WXH_MIN_BLOCKS_PER_BAND in basisu_transcoder.h).
		uint32_t default_min_blocks(const astc_hdr_size& s) { return ((s.m_w * s.m_h) < 32) ? 256 : 128; }
		// The build's band minimums are the defaults.
		const bool g_wxh_default_minimums = ((BASISU_ASTC_HDR_WXH_MIN_BLOCKS_PER_BAND) == 128) && ((BASISU_ASTC_HDR_WXH_SMALL_MIN_BLOCKS_PER_BAND) == 256);

		typedef std::vector<std::array<uint8_t, 16>> block_pool;

		// ---- A KTX2 writer for standard ASTC HDR W x H (basisu::write_ktx2_from_packed() has no such format): KTX-Software's DFD for the vkFormat (model
		// ASTC 162, BT709, linear, qualifiers SIGNED|FLOAT, sampleLower -1.0f, upper 1.0f; checked against the tracked files by files/writer_dfd/), no
		// key/value data, levels smallest first, each on a 16 byte boundary without supercompression.
		struct image_set
		{
			uint32_t m_w = 0, m_h = 0, m_levels = 1, m_layers = 1, m_faces = 1;
			std::vector<bytes> m_level_data;	// per level: every image's blocks, layer major then face (the KTX2 order)
		};

		void build_dfd(const astc_hdr_size& s, uint8_t* pDFD)
		{
			const uint32_t dfd[11] = { 44, 0, 2 | (40u << 16), (uint32_t)KTX2_KDF_DF_MODEL_ASTC | (1u << 8) | (1u << 16), (s.m_w - 1) | ((s.m_h - 1) << 8), 16, 0,
				(127u << 16) | (0xC0u << 24), 0, 0xBF800000, 0x3F800000 };
			for (uint32_t i = 0; i < 11; i++)
				wr32(pDFD + 4 * i, dfd[i]);
		}

		bool write_ktx2(const astc_hdr_size& s, const image_set& set, bool zstd, bytes& out)
		{
			const uint32_t levels = set.m_levels;
			std::vector<bytes> stored(levels);
			for (uint32_t l = 0; l < levels; l++)
			{
				if (!zstd)
				{
					stored[l] = set.m_level_data[l];
					continue;
				}
#if BASISD_SUPPORT_KTX2_ZSTD
				const bytes& src = set.m_level_data[l];
				stored[l].resize(ZSTD_compressBound(src.size()));
				const size_t r = ZSTD_compress(stored[l].data(), stored[l].size(), src.data(), src.size(), 9);
				if (ZSTD_isError(r))
				{
					setup_fail("astchdr: ZSTD_compress() failed");
					return false;
				}
				stored[l].resize(r);
#else
				return false;
#endif
			}

			static const uint8_t s_id[12] = { 0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32, 0x30, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A };
			const uint32_t dfd_ofs = 80 + 24 * levels;
			out.assign(dfd_ofs + 44, 0);
			memcpy(out.data(), s_id, 12);
			wr32(&out[12], vk_format_of(s.m_w, s.m_h));
			wr32(&out[16], 1);								// typeSize
			wr32(&out[20], set.m_w);
			wr32(&out[24], set.m_h);
			wr32(&out[28], 0);								// pixelDepth
			wr32(&out[32], (set.m_layers > 1) ? set.m_layers : 0);
			wr32(&out[36], set.m_faces);
			wr32(&out[40], levels);
			wr32(&out[44], zstd ? (uint32_t)KTX2_SS_ZSTANDARD : (uint32_t)KTX2_SS_NONE);
			wr32(&out[48], dfd_ofs);
			wr32(&out[52], 44);								// kvd and sgd: none
			build_dfd(s, &out[dfd_ofs]);
			for (int l = (int)levels - 1; l >= 0; l--)
			{
				while ((!zstd) && (out.size() & 15))
					out.push_back(0);
				const uint64_t ofs = out.size();
				out.append(stored[l]);
				wr64(&out[80 + 24 * l], ofs);
				wr64(&out[80 + 24 * l + 8], stored[l].size());
				wr64(&out[80 + 24 * l + 16], set.m_level_data[l].size());
			}
			return true;
		}

		// no_solid: only the pool's crafted blocks (not its NUM_SOLID_POOL_BLOCKS void extents, which build_block_pool() appends last).
		const uint32_t NUM_SOLID_POOL_BLOCKS = 5;

		image_set random_set(const astc_hdr_size& s, const block_pool& pool, uint32_t w, uint32_t h, uint32_t levels, uint32_t layers, uint32_t faces, uint32_t seed,
			bool no_solid = false)
		{
			image_set set;
			set.m_w = w;
			set.m_h = h;
			set.m_levels = levels;
			set.m_layers = layers;
			set.m_faces = faces;
			set.m_level_data.resize(levels);
			for (uint32_t l = 0; l < levels; l++)
			{
				const uint32_t nb = div_up(level_dim(w, l), s.m_w) * div_up(level_dim(h, l), s.m_h) * layers * faces;
				bytes& b = set.m_level_data[l];
				b.resize((size_t)nb * 16);
				const uint32_t n = (uint32_t)pool.size() - (no_solid ? NUM_SOLID_POOL_BLOCKS : 0);
				for (uint32_t i = 0; i < nb; i++)
					memcpy(&b[(size_t)i * 16], pool[xrand(seed) % n].data(), 16);
			}
			return set;
		}

		// A 1-level 2D file of these blocks, NONE.
		bool blocks_file(const astc_hdr_size& s, const bytes& blocks, uint32_t w, uint32_t h, bytes& out)
		{
			image_set set;
			set.m_w = w;
			set.m_h = h;
			set.m_level_data.push_back(blocks);
			return write_ktx2(s, set, false, out);
		}

		// ---- KTX2 level data (Zstd decoded), straight from the file: the oracle's block source.
		struct ktx2_layout { uint32_t w = 0, h = 0, levels = 0, layers = 1, faces = 1, ss = 0; };

		bool parse_layout(const bytes& f, ktx2_layout& l)
		{
			if (f.size() < 80)
				return false;
			l.w = rd32(&f[20]);
			l.h = rd32(&f[24]);
			l.layers = basisu::maximum<uint32_t>(rd32(&f[32]), 1);
			l.faces = rd32(&f[36]);
			l.levels = basisu::maximum<uint32_t>(rd32(&f[40]), 1);
			l.ss = rd32(&f[44]);
			return (uint64_t)80 + 24ull * l.levels <= f.size();
		}

		bool level_data(const bytes& f, uint32_t level, bytes& out)
		{
			ktx2_layout l;
			if ((!parse_layout(f, l)) || (level >= l.levels))
				return false;
			const uint8_t* pI = &f[80 + 24 * level];
			const uint64_t ofs = rd64(pI), len = rd64(pI + 8), ulen = rd64(pI + 16);
			if ((ofs > f.size()) || (len > f.size() - ofs) || (ulen > (1u << 30)))
				return false;
			if (l.ss == KTX2_SS_ZSTANDARD)
			{
#if BASISD_SUPPORT_KTX2_ZSTD
				out.resize((size_t)ulen);
				const size_t r = ZSTD_decompress(out.data(), out.size(), &f[(size_t)ofs], (size_t)len);
				return (!ZSTD_isError(r)) && (r == ulen);
#else
				return false;
#endif
			}
			out.resize((size_t)len);
			if (len)
				memcpy(out.data(), &f[(size_t)ofs], (size_t)len);
			return true;
		}

		// ---- The oracle of one w x h image (its W x H blocks). The whole image is decoded into a flat buffer of the decoded extent ew x eh (= the
		// block counts times W / H), indexed [y * ew + x]; BC6H block (bx, by) is fast_encode_bc6h() of texels (min(4bx + x, ew - 1), min(4by + y, eh - 1))
		// with sign-bit halfs as +0.
		struct oracle
		{
			bool m_valid = true;				// every block unpacks and decodes
			uint32_t m_ew = 0, m_eh = 0;		// the decoded extent
			std::vector<uint16_t> m_half;		// ew x eh RGBA halfs
			std::vector<uint32_t> m_e9;			// ew x eh RGB 9E5
			uint32_t m_neg_blocks = 0;			// blocks with a sign-bit half in RGB
			bytes m_bc6h[2];					// [hq]
			// [x, y axis]: some BC6H block (HQ 0) differs from "a texel past the decoded extent takes the image's last texel on that axis" (alt in
			// make_oracle()).
			bool m_edge_distinct[2] = { false, false };
		};

		uint16_t unsigned_half(uint16_t v) { return (v & 0x8000) ? (uint16_t)0 : v; }

		void encode_bc6h(const half_float px[4][4][3], bool hq, uint8_t* pOut)
		{
#if !defined(BASISD_SUPPORT_UASTC_HDR) || BASISD_SUPPORT_UASTC_HDR
			basist::astc_6x6_hdr::fast_bc6h_params p;
			p.m_max_2subset_pats_to_try = hq ? 1 : 0;
			basist::astc_6x6_hdr::fast_encode_bc6h(&px[0][0][0], reinterpret_cast<bc6h_block*>(pOut), p);
#else
			BASISU_NOTE_UNUSED(px); BASISU_NOTE_UNUSED(hq);
			memset(pOut, 0, 16);
#endif
		}

		void make_oracle(const astc_hdr_size& s, const uint8_t* pBlocks, uint32_t w, uint32_t h, oracle& o)
		{
			const uint32_t W = s.m_w, H = s.m_h, nbx = div_up(w, W), nby = div_up(h, H), ew = nbx * W, eh = nby * H;
			o.m_ew = ew;
			o.m_eh = eh;
			o.m_half.assign((size_t)ew * eh * 4, 0);
			o.m_e9.assign((size_t)ew * eh, 0);
			for (uint32_t by = 0; by < nby; by++)
				for (uint32_t bx = 0; bx < nbx; bx++)
				{
					astc_helpers::log_astc_block lb;
					uint16_t tex[astc_helpers::MAX_BLOCK_PIXELS][4];
					uint32_t tex9[astc_helpers::MAX_BLOCK_PIXELS];
					const uint8_t* pB = pBlocks + ((size_t)by * nbx + bx) * 16;
					if ((!astc_helpers::unpack_block(pB, lb, W, H)) || (!astc_helpers::decode_block(lb, tex, W, H, astc_helpers::cDecodeModeHDR16)) ||
						(!astc_helpers::decode_block(lb, tex9, W, H, astc_helpers::cDecodeModeRGB9E5)))
					{
						o.m_valid = false;
						continue;
					}
					bool neg = false;
					for (uint32_t y = 0; y < H; y++)
						for (uint32_t x = 0; x < W; x++)
						{
							const size_t i = (size_t)(by * H + y) * ew + bx * W + x;
							for (uint32_t c = 0; c < 4; c++)
								o.m_half[i * 4 + c] = tex[y * W + x][c];
							for (uint32_t c = 0; c < 3; c++)
								neg = neg || ((tex[y * W + x][c] & 0x8000) != 0);
							o.m_e9[i] = tex9[y * W + x];
						}
					o.m_neg_blocks += neg ? 1 : 0;
				}
			if (!o.m_valid)
				return;

			const uint32_t dbx = div_up(w, 4), dby = div_up(h, 4);
			for (uint32_t hq = 0; hq < 2; hq++)
				o.m_bc6h[hq].assign((size_t)dbx * dby * 16, 0);
			for (uint32_t dy = 0; dy < dby; dy++)
				for (uint32_t dx = 0; dx < dbx; dx++)
				{
					// alt[axis]: on that axis, a texel past the decoded extent takes the image's last texel (w - 1 / h - 1) instead of the last decoded one
					// (ew - 1 / eh - 1); decoded texels (inside the extent, past the image included) stay as they are; the other axis by the rule. So
					// alt differs from px only where the rule itself acts, and m_edge_distinct proves the BC6H output depends on it.
					half_float px[4][4][3], alt[2][4][4][3];
					for (uint32_t y = 0; y < 4; y++)
						for (uint32_t x = 0; x < 4; x++)
						{
							const uint32_t sx = basisu::minimum<uint32_t>(dx * 4 + x, ew - 1), sy = basisu::minimum<uint32_t>(dy * 4 + y, eh - 1);
							const uint32_t ax = ((dx * 4 + x) >= ew) ? (w - 1) : (dx * 4 + x), ay = ((dy * 4 + y) >= eh) ? (h - 1) : (dy * 4 + y);
							for (uint32_t c = 0; c < 3; c++)
							{
								px[y][x][c] = unsigned_half(o.m_half[((size_t)sy * ew + sx) * 4 + c]);
								alt[0][y][x][c] = unsigned_half(o.m_half[((size_t)sy * ew + ax) * 4 + c]);
								alt[1][y][x][c] = unsigned_half(o.m_half[((size_t)ay * ew + sx) * 4 + c]);
							}
						}
					const size_t ofs = ((size_t)dy * dbx + dx) * 16;
					encode_bc6h(px, false, &o.m_bc6h[0][ofs]);
					encode_bc6h(px, true, &o.m_bc6h[1][ofs]);
					for (uint32_t axis = 0; axis < 2; axis++)
						if ((!o.m_edge_distinct[axis]) && memcmp(px, alt[axis], sizeof(px)))
						{
							uint8_t a[16];
							encode_bc6h(alt[axis], false, a);
							o.m_edge_distinct[axis] = memcmp(a, &o.m_bc6h[0][ofs], 16) != 0;
						}
				}
		}

		// The oracle's w x h pixels (tight), in the target's layout.
		bytes oracle_pixels(const oracle& o, uint32_t w, uint32_t h, transcoder_texture_format fmt)
		{
			const uint32_t bpp = unit_bytes(fmt);
			bytes out((size_t)w * h * bpp);
			for (uint32_t y = 0; y < h; y++)
				for (uint32_t x = 0; x < w; x++)
				{
					const size_t i = (size_t)y * o.m_ew + x;
					uint8_t* pD = &out[((size_t)y * w + x) * bpp];
					if (fmt == k_9e5)
						memcpy(pD, &o.m_e9[i], 4);
					else
						memcpy(pD, &o.m_half[i * 4], bpp);	// RGBA_HALF: 8 bytes, RGB_HALF: the first 6
				}
			return out;
		}

		// The whole output buffer of an uncompressed target at a row pitch of pitch pixels and rows rows (both >= the image's), prefilled with fill:
		// decoded texels are written wherever the pitch and rows reach inside the decoded extent (past the image too), nothing else.
		bytes oracle_pitched(const oracle& o, uint32_t pitch, uint32_t rows, transcoder_texture_format fmt, uint8_t fill)
		{
			const uint32_t bpp = unit_bytes(fmt);
			bytes out((size_t)pitch * rows * bpp, fill);
			for (uint32_t y = 0; y < basisu::minimum<uint32_t>(rows, o.m_eh); y++)
				for (uint32_t x = 0; x < basisu::minimum<uint32_t>(pitch, o.m_ew); x++)
				{
					const size_t i = (size_t)y * o.m_ew + x;
					uint8_t* pD = &out[((size_t)y * pitch + x) * bpp];
					if (fmt == k_9e5)
						memcpy(pD, &o.m_e9[i], 4);
					else
						memcpy(pD, &o.m_half[i * 4], bpp);
				}
			return out;
		}

		struct file_stats { uint32_t m_images = 0, m_blocks = 0, m_neg_blocks = 0, m_invalid_images = 0, m_edge_distinct[2] = { 0, 0 }; };

		// Every level/layer/face of an opened file against the oracle. apis: every KTX2 API (--full) or ktx2 + capi. pitched: also BC6H and the
		// uncompressed targets at wider pitches / more rows into prefilled buffers (ktx2 API).
		void check_against_oracle(opened& o, const astc_hdr_size& s, const bytes& file, file_stats& st, bool pitched)
		{
			ktx2_layout l;
			if (!parse_layout(file, l))
			{
				case_fail("can't parse the KTX2 header");
				return;
			}
			std::vector<api> apis;
			for (api a : o.apis())
				if ((g_opts.full()) || (a == api::cKTX2) || (a == api::cCAPI))
					apis.push_back(a);

			for (uint32_t level = 0; level < o.levels(); level++)
			{
				bytes ld;
				if (!level_data(file, level, ld))
				{
					case_fail("level %u: can't read the level data", level);
					return;
				}
				const uint32_t w = level_dim(l.w, level), h = level_dim(l.h, level), nbx = div_up(w, s.m_w), nby = div_up(h, s.m_h);
				const uint32_t dbx = div_up(w, 4), dby = div_up(h, 4);
				const size_t img_bytes = (size_t)nbx * nby * 16;
				for (uint32_t layer = 0; layer < o.layers(); layer++)
					for (uint32_t face = 0; face < o.faces(); face++)
					{
						const size_t ofs = ((size_t)layer * o.faces() + face) * img_bytes;
						if (ofs + img_bytes > ld.size())
						{
							case_fail("level %u: the level data is too small", level);
							return;
						}
						const uint8_t* pBlocks = ld.data() + ofs;
						oracle orc;
						make_oracle(s, pBlocks, w, h, orc);
						st.m_images++;
						st.m_blocks += nbx * nby;
						st.m_neg_blocks += orc.m_neg_blocks;
						st.m_invalid_images += orc.m_valid ? 0 : 1;
						for (uint32_t axis = 0; axis < 2; axis++)
							st.m_edge_distinct[axis] += orc.m_edge_distinct[axis] ? 1 : 0;

						xcode x;
						x.m_level = level;
						x.m_layer = layer;
						x.m_face = face;
						for (api a : apis)
						{
							// The copy: the stored blocks, also at a wider pitch (the pitch's padding blocks untouched).
							bytes out;
							x.m_fmt = s.m_tf;
							x.m_pitch = 0;
							if ((!run(o, a, x, nbx * nby, out)) || (out.size() != img_bytes) || memcmp(out.data(), pBlocks, img_bytes))
								case_fail("%s L%u/%u/%u: the %s copy isn't the stored blocks", api_name(a), level, layer, face, s.m_pTf_name);
							x.m_pitch = nbx + 3;
							if (!run(o, a, x, (nbx + 3) * nby, out, 0x3C))
								case_fail("%s L%u/%u/%u: the copy at pitch %u failed", api_name(a), level, layer, face, nbx + 3);
							else
								for (uint32_t by = 0; by < nby; by++)
								{
									const uint8_t* pRow = &out[(size_t)by * (nbx + 3) * 16];
									bool pad_ok = true;
									for (uint32_t k = 0; k < 3 * 16; k++)
										pad_ok = pad_ok && (pRow[nbx * 16 + k] == 0x3C);
									if (memcmp(pRow, pBlocks + (size_t)by * nbx * 16, (size_t)nbx * 16) || (!pad_ok))
									{
										case_fail("%s L%u/%u/%u: the copy at pitch %u: row %u is wrong or wrote the padding", api_name(a), level, layer, face, nbx + 3, by);
										break;
									}
								}
							x.m_pitch = 0;

							if (!orc.m_valid)
							{
								// An undecodable block: every decoded target fails (the copy above succeeded).
								for (transcoder_texture_format f : { k_bc6h, k_rgba_half, k_rgb_half, k_9e5 })
								{
									x.m_fmt = f;
									if (run(o, a, x, out_units(f, w, h), out))
										case_fail("%s L%u/%u/%u: %s of an invalid block succeeded", api_name(a), level, layer, face, fmt_name(f));
								}
								continue;
							}

							for (uint32_t hq = 0; hq < 2; hq++)
							{
								x.m_fmt = k_bc6h;
								x.m_flags = hq ? (uint32_t)cDecodeFlagsHighQuality : 0;
								if ((!run(o, a, x, dbx * dby, out)) || (!same(out, orc.m_bc6h[hq])))
									case_fail("%s L%u/%u/%u: BC6H (HQ %u) isn't the real-time encoder's output of the decoded image (edge rule: replicate the last decoded texel)",
										api_name(a), level, layer, face, hq);
							}
							x.m_flags = 0;
							for (transcoder_texture_format f : { k_rgba_half, k_rgb_half, k_9e5 })
							{
								x.m_fmt = f;
								if ((!run(o, a, x, w * h, out)) || (!same(out, oracle_pixels(orc, w, h, f))))
									case_fail("%s L%u/%u/%u: %s isn't the astc_helpers decode", api_name(a), level, layer, face, fmt_name(f));
							}

							if ((!pitched) || (a != api::cKTX2))
								continue;
							// BC6H at a pitch of dbx + 2 blocks: the image's blocks, the padding untouched.
							x.m_fmt = k_bc6h;
							x.m_pitch = dbx + 2;
							if (!run(o, a, x, (dbx + 2) * dby, out, 0x3C))
								case_fail("L%u/%u/%u: BC6H at pitch %u failed", level, layer, face, dbx + 2);
							else
								for (uint32_t by = 0; by < dby; by++)
								{
									const uint8_t* pRow = &out[(size_t)by * (dbx + 2) * 16];
									bool pad_ok = true;
									for (uint32_t k = 0; k < 2 * 16; k++)
										pad_ok = pad_ok && (pRow[dbx * 16 + k] == 0x3C);
									if (memcmp(pRow, &orc.m_bc6h[0][(size_t)by * dbx * 16], (size_t)dbx * 16) || (!pad_ok))
									{
										case_fail("L%u/%u/%u: BC6H at pitch %u: row %u is wrong or wrote the padding", level, layer, face, dbx + 2, by);
										break;
									}
								}
							// The uncompressed targets at a pitch of w + 3 pixels and h + 2 rows.
							for (transcoder_texture_format f : { k_rgba_half, k_rgb_half, k_9e5 })
							{
								x.m_fmt = f;
								x.m_pitch = w + 3;
								x.m_rows = h + 2;
								if ((!run(o, a, x, (w + 3) * (h + 2), out, 0x3C)) || (!same(out, oracle_pitched(orc, w + 3, h + 2, f, 0x3C))))
									case_fail("L%u/%u/%u: %s at pitch %u, %u rows isn't the decode clipped to the pitch and rows", level, layer, face, fmt_name(f), w + 3, h + 2);
							}
							x.m_pitch = 0;
							x.m_rows = 0;
						}
					}
			}
		}

		// The format queries of a standard ASTC HDR W x H file (KTX2 and C API).
		void check_queries(opened& o, const astc_hdr_size& s)
		{
			ktx2_transcoder& k = o.m_ktx2;
			if (k.get_basis_tex_format() != s.m_src)
				case_fail("get_basis_tex_format() is %u, expected %u", (uint32_t)k.get_basis_tex_format(), (uint32_t)s.m_src);
			if (bt_ktx2_get_basis_tex_format(o.m_capi) != (uint32_t)s.m_src)
				case_fail("bt_ktx2_get_basis_tex_format() is %u, expected %u", bt_ktx2_get_basis_tex_format(o.m_capi), (uint32_t)s.m_src);
			if ((!k.is_hdr()) || (k.is_hdr_4x4()) || (k.is_hdr_6x6()) || (k.get_block_width() != s.m_w) || (k.get_block_height() != s.m_h) || (k.get_has_alpha()) ||
				(k.get_vk_format() != vk_format_of(s.m_w, s.m_h)) || (k.is_etc1s()) || (k.is_uastc()) || (k.is_bc()))
				case_fail("format queries: hdr %u hdr_4x4 %u hdr_6x6 %u block %ux%u alpha %u vk %u etc1s %u uastc %u bc %u", (uint32_t)k.is_hdr(), (uint32_t)k.is_hdr_4x4(),
					(uint32_t)k.is_hdr_6x6(), k.get_block_width(), k.get_block_height(), (uint32_t)k.get_has_alpha(), k.get_vk_format(), (uint32_t)k.is_etc1s(),
					(uint32_t)k.is_uastc(), (uint32_t)k.is_bc());
			if ((!bt_ktx2_is_hdr(o.m_capi)) || (bt_ktx2_is_hdr_4x4(o.m_capi)) || (bt_ktx2_is_hdr_6x6(o.m_capi)) || (bt_ktx2_has_alpha(o.m_capi)) ||
				(bt_ktx2_get_block_width(o.m_capi) != s.m_w) || (bt_ktx2_get_block_height(o.m_capi) != s.m_h))
				case_fail("C API queries: hdr %u hdr_4x4 %u hdr_6x6 %u alpha %u block %ux%u", bt_ktx2_is_hdr(o.m_capi), bt_ktx2_is_hdr_4x4(o.m_capi),
					bt_ktx2_is_hdr_6x6(o.m_capi), bt_ktx2_has_alpha(o.m_capi), bt_ktx2_get_block_width(o.m_capi), bt_ktx2_get_block_height(o.m_capi));
			for (uint32_t f = 0; f < NUM_TF; f++)
			{
				const transcoder_texture_format fmt = (transcoder_texture_format)f;
				const bool want_sup = (fmt == s.m_tf) || (fmt == k_bc6h) || (fmt == k_rgba_half) || (fmt == k_rgb_half) || (fmt == k_9e5);
				if ((k.is_transcode_format_supported(fmt) != want_sup) || (basis_is_format_supported(fmt, s.m_src) != want_sup) ||
					((bt_basis_is_format_supported(f, (uint32_t)s.m_src) != 0) != want_sup))
					case_fail("%s: supported by the KTX2 / basis / C API queries %u/%u/%u, expected %u", fmt_name(fmt), (uint32_t)k.is_transcode_format_supported(fmt),
						(uint32_t)basis_is_format_supported(fmt, s.m_src), bt_basis_is_format_supported(f, (uint32_t)s.m_src), (uint32_t)want_sup);
			}
		}

		input make_input(const char* pName, const bytes& data, basis_tex_format fmt)
		{
			input in;
			in.m_name = pName;
			in.m_content = pName;
			in.m_kind = container::cKTX2;
			in.m_fmt = fmt;
			in.m_hdr = true;
			in.m_data = data;
			in.m_zstd = (data.size() >= 48) && (rd32(&data[44]) == KTX2_SS_ZSTANDARD);
			return in;
		}

		// ---- Crafted blocks: a random block with this configuration (the endpoint ISE range is the one the block's bits leave).
		struct craft_cfg { const char* m_pName; uint8_t m_cems[4]; uint8_t m_parts; bool m_dual; uint8_t m_ccs; uint8_t m_gw, m_gh, m_wrange; };

		bool craft_block(const craft_cfg& c, uint32_t& seed, uint8_t* pOut)
		{
			astc_helpers::log_astc_block lb;
			lb.clear();
			lb.m_grid_width = c.m_gw;
			lb.m_grid_height = c.m_gh;
			lb.m_dual_plane = c.m_dual;
			lb.m_color_component_selector = c.m_ccs;
			lb.m_weight_ise_range = c.m_wrange;
			lb.m_num_partitions = c.m_parts;
			lb.m_partition_id = (c.m_parts > 1) ? (uint16_t)(xrand(seed) % 1024) : 0;
			for (uint32_t p = 0; p < c.m_parts; p++)
				lb.m_color_endpoint_modes[p] = c.m_cems[p];
			lb.m_endpoint_ise_range = (uint8_t)astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE;
			astc_helpers::astc_block phys;
			int expected = -1;
			if (!astc_helpers::pack_astc_block(phys, lb, &expected))
			{
				if (expected < 0)
					return false;
				lb.m_endpoint_ise_range = (uint8_t)expected;
			}
			const uint32_t total_weights = (c.m_dual ? 2 : 1) * c.m_gw * c.m_gh;
			const uint32_t wl = astc_helpers::get_ise_levels(c.m_wrange), el = astc_helpers::get_ise_levels(lb.m_endpoint_ise_range);
			for (uint32_t i = 0; i < total_weights; i++)
				lb.m_weights[i] = (uint8_t)(xrand(seed) % wl);
			uint32_t total_vals = 0;
			for (uint32_t p = 0; p < c.m_parts; p++)
				total_vals += 2 + 2 * (c.m_cems[p] >> 2);
			for (uint32_t i = 0; i < total_vals; i++)
				lb.m_endpoints[i] = (uint8_t)(xrand(seed) % el);
			if (!astc_helpers::pack_astc_block(phys, lb))
				return false;
			memcpy(pOut, &phys, 16);
			return true;
		}

		// Weight grids of 4x4 or less fit every block size here.
		const craft_cfg g_valid_cfgs[] =
		{
			// LDR CEMs (legal in the HDR profile; decode to [0, 1])
			{ "ldr_cem0_l",			{ 0 },			1, false, 0, 4, 4, 5 },
			{ "ldr_cem4_la",		{ 4 },			1, false, 0, 4, 4, 5 },
			{ "ldr_cem6_rgb_scale",	{ 6 },			1, false, 0, 4, 4, 5 },
			{ "ldr_cem8_rgb",		{ 8 },			1, false, 0, 4, 4, 5 },
			{ "ldr_cem10_rgba_scale",	{ 10 },		1, false, 0, 4, 4, 5 },
			{ "ldr_cem12_rgba",		{ 12 },			1, false, 0, 4, 4, 4 },
			{ "ldr_cem13_rgba_bs",	{ 13 },			1, false, 0, 4, 4, 4 },
			// HDR CEMs
			{ "hdr_cem2_l",			{ 2 },			1, false, 0, 4, 4, 5 },
			{ "hdr_cem3_l_small",	{ 3 },			1, false, 0, 4, 4, 5 },
			{ "hdr_cem7_rgb_scale",	{ 7 },			1, false, 0, 4, 4, 5 },
			{ "hdr_cem11_rgb",		{ 11 },			1, false, 0, 4, 4, 5 },
			{ "hdr_cem14_rgb_ldra",	{ 14 },			1, false, 0, 4, 4, 3 },
			{ "hdr_cem15_rgba",		{ 15 },			1, false, 0, 4, 4, 3 },
			// dual plane
			{ "dual_plane_hdr11_ccs1",	{ 11 },		1, true,  1, 4, 4, 1 },
			{ "dual_plane_ldr12_ccs3",	{ 12 },		1, true,  3, 3, 3, 3 },
			{ "dual_plane_hdr7_2parts",	{ 7, 7 },	2, true,  2, 3, 3, 2 },
			// 2-4 partitions
			{ "parts2_hdr11",		{ 11, 11 },		2, false, 0, 4, 4, 2 },
			{ "parts2_mixed_7_11",	{ 7, 11 },		2, false, 0, 4, 4, 2 },
			{ "parts3_hdr11",		{ 11, 11, 11 },	3, false, 0, 4, 4, 1 },
			{ "parts3_ldr8",		{ 8, 8, 8 },	3, false, 0, 4, 4, 1 },
			{ "parts4_hdr7",		{ 7, 7, 7, 7 },	4, false, 0, 4, 4, 1 },
			{ "parts4_ldr_mixed_4_6",	{ 4, 6, 4, 6 },	4, false, 0, 4, 4, 1 },
			{ "parts4_hdr_mixed_7_11",	{ 7, 7, 7, 11 },	4, false, 0, 4, 4, 1 },
		};

		// The per-size configurations: the biggest single plane grid (W x min(H, 64 / W)) and the biggest dual plane grid (8x4 = exactly 64 weights where
		// the block is 8+ wide, else W x H), at the highest weight range (5 down to 0) whose bits fit.
		std::vector<craft_cfg> size_cfgs(const astc_hdr_size& s)
		{
			std::vector<craft_cfg> v;
			craft_cfg big = { "grid_max_single_hdr11", { 11 }, 1, false, 0, (uint8_t)s.m_w, (uint8_t)basisu::minimum<uint32_t>(s.m_h, 64 / s.m_w), 5 };
			v.push_back(big);
			craft_cfg dual = { (s.m_w >= 8) ? "dual_plane_64_weights_hdr11" : "grid_max_dual_hdr11", { 11 }, 1, true, 2, (uint8_t)((s.m_w >= 8) ? 8 : s.m_w),
				(uint8_t)((s.m_w >= 8) ? 4 : s.m_h), 5 };
			v.push_back(dual);
			craft_cfg dual15 = { (s.m_w >= 8) ? "dual_plane_64_weights_hdr15_ccs3" : "grid_max_dual_hdr15_ccs3", { 15 }, 1, true, 3, dual.m_gw, dual.m_gh, 5 };
			v.push_back(dual15);
			return v;
		}

		// craft_block() at the highest weight range <= c.m_wrange that packs.
		bool craft_block_any_range(craft_cfg c, uint32_t& seed, uint8_t* pOut)
		{
			for (int r = (int)c.m_wrange; r >= 0; r--)
			{
				c.m_wrange = (uint8_t)r;
				uint32_t s2 = seed;
				if (craft_block(c, s2, pOut))
				{
					seed = s2;
					return true;
				}
			}
			return false;
		}

		void build_block_pool(const astc_hdr_size& s, block_pool& pool)
		{
			uint32_t seed = 0x1234567u ^ (s.m_w * 0x9E3779B1u) ^ (s.m_h << 4);
			std::vector<craft_cfg> cfgs(std::begin(g_valid_cfgs), std::end(g_valid_cfgs));
			for (const craft_cfg& c : size_cfgs(s))
				cfgs.push_back(c);
			for (const craft_cfg& c : cfgs)
				for (uint32_t i = 0; i < 8; i++)
				{
					std::array<uint8_t, 16> b;
					if (craft_block_any_range(c, seed, b.data()))
						pool.push_back(b);
					else
						setup_fail("astchdr: crafting a %s %s block failed", size_name(s).c_str(), c.m_pName);
				}
			const uint16_t ve[][4] = { { 0x4000, 0x3C00, 0x3800, 0x3C00 }, { 0x5A00, 0x4900, 0x2000, 0x3C00 }, { 0, 0, 0, 0x3C00 }, { 0x7BFF, 0x7BFF, 0x7BFF, 0x3C00 } };
			for (const auto& v : ve)
			{
				astc_helpers::astc_block b;
				astc_helpers::pack_void_extent_hdr(b, v[0], v[1], v[2], v[3]);
				std::array<uint8_t, 16> a;
				memcpy(a.data(), &b, 16);
				pool.push_back(a);
			}
			astc_helpers::astc_block b;
			astc_helpers::pack_void_extent_ldr(b, 0x8080, 0x4040, 0xFFFF, 0xFFFF);
			std::array<uint8_t, 16> a;
			memcpy(a.data(), &b, 16);
			pool.push_back(a);
		}

		// ---- shapes/
		struct shape { std::string m_name; uint32_t m_w, m_h; bool m_mips; uint32_t m_layers, m_faces; bool m_full_only, m_edge; };

		// Image dims for the edge shapes on an axis of block dimension D (variant 0-2). 5, 6, 10: dims where the edge rule fires and that aren't a whole
		// number of blocks (the decoded extent reaches past the image, so the rule differs from "clamp to the image"): 5 at 13, 9, 34; 6 at 17, 5, 29
		// (not multiples of 6: carry-forward from step 3); 10 at 29, 9, 49. 4, 8, 12 (the rule never fires): partial blocks.
		uint32_t edge_dim(uint32_t D, uint32_t v)
		{
			switch (D)
			{
			case 5: { const uint32_t d[3] = { 13, 9, 34 }; return d[v]; }
			case 6: { const uint32_t d[3] = { 17, 5, 29 }; return d[v]; }
			case 10: { const uint32_t d[3] = { 29, 9, 49 }; return d[v]; }
			default: break;
			}
			const uint32_t d[3] = { D + 3, 2 * D + 1, 33 };
			return d[v];
		}

		std::vector<shape> shapes_for(const astc_hdr_size& s)
		{
			std::vector<shape> v = {
				{ "1x1", 1, 1, false, 1, 1, false, false },
				{ "2x3", 2, 3, false, 1, 1, false, false },
				{ "13x7", 13, 7, false, 1, 1, false, false },
				{ "mips_61x37", 61, 37, true, 1, 1, false, false },
				{ "array3_mips_16x12", 16, 12, true, 3, 1, false, false },
				{ "cube_mips_8x8", 8, 8, true, 1, 6, false, false },
				{ "64x64", 64, 64, false, 1, 1, true, false },
				{ "mips_127x129", 127, 129, true, 1, 1, true, false },
				{ "cubearray2_mips_12x12", 12, 12, true, 2, 6, true, false },
				{ "array2_1x7", 1, 7, false, 2, 1, true, false },
			};
			for (uint32_t e = 0; e < 3; e++)
			{
				const uint32_t w = edge_dim(s.m_w, e), h = edge_dim(s.m_h, e);
				char name[32];
				snprintf(name, sizeof(name), "edge_%ux%u", w, h);
				v.push_back({ name, w, h, false, 2, 1, e == 2, true });	// 2 layers of crafted (non-solid) blocks
			}
			return v;
		}

		void check_shapes(const astc_hdr_size& s, const block_pool& pool)
		{
			uint32_t seed = 0xA57C4D4u ^ (s.m_w * 0x01000193u) ^ (s.m_h << 12);
			for (const shape& sh : shapes_for(s))
			{
				const uint32_t levels = sh.m_mips ? full_levels(sh.m_w, sh.m_h) : 1;
				const image_set set = random_set(s, pool, sh.m_w, sh.m_h, levels, sh.m_layers, sh.m_faces, xrand(seed), sh.m_edge);
				if ((sh.m_full_only) && (!g_opts.full()))
					continue;
				bytes files[2];
				for (uint32_t z = 0; z < (BASISD_SUPPORT_KTX2_ZSTD ? 2u : 1u); z++)
				{
					if (!case_begin("astchdr/shapes/%s/%s%s", size_name(s).c_str(), sh.m_name.c_str(), z ? "_zstd" : ""))
						continue;
					if (!write_ktx2(s, set, z != 0, files[z]))
					{
						case_fail("writing the file failed");
						case_end();
						continue;
					}
					const input in = make_input(sh.m_name.c_str(), files[z], s.m_src);
					opened o(in);
					if ((!o.ok()) || (o.levels() != levels) || (o.layers() != sh.m_layers) || (o.faces() != sh.m_faces))
					{
						case_fail("didn't open, or the levels/layers/faces are wrong");
						case_end();
						continue;
					}
					check_queries(o, s);
					file_stats st;
					check_against_oracle(o, s, files[z], st, true);
					if (st.m_invalid_images)
						case_fail("%u images of valid pool blocks didn't decode", st.m_invalid_images);
					vlog("  %u images, %u blocks; images where the edge rule changes BC6H on the x / y axis: %u / %u\n", st.m_images, st.m_blocks, st.m_edge_distinct[0],
						st.m_edge_distinct[1]);
					if (sh.m_edge)
					{
						// The shape table itself: on a 5/6/10 axis the rule must fire at a dim that isn't a whole number of blocks; and then some BC6H block
						// must differ from "clamp that axis to the image", so the case tells the two rules apart on that axis.
						for (uint32_t axis = 0; axis < 2; axis++)
						{
							const uint32_t D = axis ? s.m_h : s.m_w, d = axis ? sh.m_h : sh.m_w;
							if (!is_edge_axis(D))
								continue;
							if ((!edge_rule_fires(D, d)) || (!(d % D)))
								case_fail("shape table: the edge rule doesn't fire at %u on a %u axis, or %u is a whole number of blocks", d, D, d);
							else if (!st.m_edge_distinct[axis])
								case_fail("%c axis: no BC6H block differs between the edge rule and \"clamp to the image\": the check can't tell them apart", axis ? 'y' : 'x');
						}
					}
					// Zstd: the outputs are the NONE file's.
					if (z && files[0].size())
					{
						const input in0 = make_input("none", files[0], s.m_src);
						opened o0(in0);
						for (uint32_t level = 0; level < levels; level++)
							for (uint32_t layer = 0; layer < sh.m_layers; layer++)
								for (uint32_t face = 0; face < sh.m_faces; face++)
									for (transcoder_texture_format f : { s.m_tf, k_bc6h, k_rgba_half, k_rgb_half, k_9e5 })
									{
										uint32_t w, h;
										o.dims(level, layer, face, w, h);
										xcode x;
										x.m_level = level;
										x.m_layer = layer;
										x.m_face = face;
										x.m_fmt = f;
										bytes a, b;
										if ((!run(o, api::cKTX2, x, out_units(f, w, h), a)) || (!run(o0, api::cKTX2, x, out_units(f, w, h), b)) || (!same(a, b)))
											case_fail("L%u/%u/%u %s: the Zstd file's output differs from the NONE file's", level, layer, face, fmt_name(f));
									}
					}
					case_end();
				}
			}
		}

		// ---- crafted/
		void check_crafted(const astc_hdr_size& s, const block_pool& pool)
		{
			const std::string sn = size_name(s);
			uint32_t seed = 0xC0FFEEu ^ (s.m_w * 0x2545F491u) ^ s.m_h;
			std::vector<craft_cfg> cfgs(std::begin(g_valid_cfgs), std::end(g_valid_cfgs));
			for (const craft_cfg& c : size_cfgs(s))
				cfgs.push_back(c);
			// Every valid configuration: a 2W x 2H image of 4 random blocks of that kind.
			for (const craft_cfg& c : cfgs)
			{
				bytes blocks(4 * 16), file;
				bool ok = true;
				for (uint32_t i = 0; i < 4; i++)
					ok = ok && craft_block_any_range(c, seed, &blocks[(size_t)i * 16]);
				if (!case_begin("astchdr/crafted/%s/%s", sn.c_str(), c.m_pName))
					continue;
				if (!ok)
					case_fail("crafting the blocks failed");
				else if (blocks_file(s, blocks, 2 * s.m_w, 2 * s.m_h, file))
				{
					for (uint32_t i = 0; i < 4; i++)
					{
						astc_helpers::log_astc_block lb;
						if ((!astc_helpers::unpack_block(&blocks[(size_t)i * 16], lb, s.m_w, s.m_h)) || (lb.m_num_partitions != c.m_parts) || (lb.m_dual_plane != c.m_dual) ||
							(lb.m_color_endpoint_modes[0] != c.m_cems[0]) || (lb.m_grid_width != c.m_gw) || (lb.m_grid_height != c.m_gh))
							case_fail("block %u doesn't unpack as crafted", i);
					}
					const input in = make_input(c.m_pName, file, s.m_src);
					opened o(in);
					file_stats st;
					if (!o.ok())
						case_fail("didn't open");
					else
					{
						check_against_oracle(o, s, file, st, false);
						if (st.m_invalid_images)
							case_fail("a crafted valid block didn't decode");
					}
				}
				case_end();
			}

			// LDR void extent: the 16-bit UNORM color / 65535 as halfs.
			if (case_begin("astchdr/crafted/%s/ldr_void_extent", sn.c_str()))
			{
				astc_helpers::astc_block b;
				astc_helpers::pack_void_extent_ldr(b, 0xFFFF, 0x8080, 0x0000, 0x4040);
				bytes blocks(16), file;
				memcpy(blocks.data(), &b, 16);
				if (blocks_file(s, blocks, s.m_w, s.m_h, file))
				{
					const input in = make_input("ldr_ve", file, s.m_src);
					opened o(in);
					file_stats st;
					check_against_oracle(o, s, file, st, false);
					bytes half;
					xcode x;
					x.m_fmt = k_rgba_half;
					if ((!run(o, api::cKTX2, x, s.m_w * s.m_h, half)) || (half.size() != (size_t)s.m_w * s.m_h * 8))
						case_fail("RGBA_HALF failed");
					else
					{
						uint16_t px[4];
						memcpy(px, half.data(), 8);
						if ((px[0] != 0x3C00) || (px[2] != 0))
							case_fail("RGBA_HALF texel 0 is %04X %04X %04X %04X, expected R 1.0 and B 0", px[0], px[1], px[2], px[3]);
					}
				}
				case_end();
			}

			// Negative and -0.0 HDR void extents (block 0 of a 2W x H image): BC6H block 0 (inside it) decodes +0 in those channels, the others exactly;
			// RGBA_HALF keeps the bits; RGB_9E5 is 0 in those channels.
			struct nve { const char* m_pName; uint16_t m_c[4]; };
			static const nve s_nve[] =
			{
				{ "neg_zero_r", { 0x8000, 0x3C00, 0x4000, 0x3C00 } },
				{ "neg_zero_rgb", { 0x8000, 0x8000, 0x8000, 0x3C00 } },
				{ "neg_one_rgb", { 0xBC00, 0xBC00, 0xBC00, 0x3C00 } },
				{ "neg_max_g", { 0x3800, 0xFBFF, 0x3800, 0x3C00 } },
				{ "neg_denormal_b", { 0x4500, 0x0001, 0x8001, 0x3C00 } },
				{ "neg_mixed_alpha", { 0xC000, 0x3C00, 0x8000, 0xBC00 } },
			};
			for (const nve& n : s_nve)
			{
				if (!case_begin("astchdr/crafted/%s/negative_void_extent_%s", sn.c_str(), n.m_pName))
					continue;
				astc_helpers::astc_block b;
				astc_helpers::pack_void_extent_hdr(b, n.m_c[0], n.m_c[1], n.m_c[2], n.m_c[3]);
				bytes blocks(2 * 16), file;
				memcpy(blocks.data(), &b, 16);
				memcpy(blocks.data() + 16, pool[0].data(), 16);	// plus a normal block
				const uint32_t w = 2 * s.m_w, h = s.m_h;
				if (blocks_file(s, blocks, w, h, file))
				{
					const input in = make_input(n.m_pName, file, s.m_src);
					opened o(in);
					file_stats st;
					if (!o.ok())
						case_fail("didn't open");
					else
					{
						check_against_oracle(o, s, file, st, false);
						if (st.m_neg_blocks != 1)
							case_fail("expected 1 block with a sign bit, the oracle found %u", st.m_neg_blocks);
						xcode x;
						bytes bc, half, e9;
						for (uint32_t hq = 0; hq < 2; hq++)
						{
							x.m_fmt = k_bc6h;
							x.m_flags = hq ? (uint32_t)cDecodeFlagsHighQuality : 0;
							if (!run(o, api::cKTX2, x, out_units(k_bc6h, w, h), bc))
							{
								case_fail("BC6H (HQ %u) failed", hq);
								continue;
							}
							uint16_t dec[4][4][3];
							if (!bcu::unpack_bc6h(bc.data(), dec, false))
								case_fail("unpack_bc6h() failed");
							for (uint32_t i = 0; i < 16; i++)
								for (uint32_t c = 0; c < 3; c++)
								{
									const uint16_t want = (n.m_c[c] & 0x8000) ? 0 : n.m_c[c];
									if (dec[i / 4][i % 4][c] != want)
									{
										case_fail("HQ %u: BC6H texel %u channel %u decodes to %04X, expected %04X (source %04X)", hq, i, c, dec[i / 4][i % 4][c], want, n.m_c[c]);
										i = 16;
										break;
									}
								}
						}
						x.m_flags = 0;
						x.m_fmt = k_rgba_half;
						if (run(o, api::cKTX2, x, w * h, half))
						{
							uint16_t px[4];
							memcpy(px, half.data(), 8);
							if (memcmp(px, n.m_c, 8))
								case_fail("RGBA_HALF texel 0 is %04X %04X %04X %04X, expected the void extent's bits", px[0], px[1], px[2], px[3]);
						}
						x.m_fmt = k_9e5;
						if (run(o, api::cKTX2, x, w * h, e9))
						{
							uint32_t v;
							memcpy(&v, e9.data(), 4);
							for (uint32_t c = 0; c < 3; c++)
								if ((n.m_c[c] & 0x8000) && ((v >> (9 * c)) & 511))
									case_fail("RGB_9E5 channel %u of a negative color isn't 0 (0x%08X)", c, v);
						}
					}
				}
				case_end();
			}
		}

		// ---- invalid/
		// The name says how the block was built. The case asserts the specific reason where astc_helpers exposes it: reserved_block_mode doesn't
		// unpack; the void extents unpack as HDR void extents of exactly that color only with unpack_block()'s NaN/Inf rejection off (so the color is
		// what's rejected). grid_*, dual_plane_* and parts4_dual_plane: their header fields are checked when built (craft_block_any_range() /
		// illegal_block()); the case only asserts that astc_helpers rejects the block, not which rule fires. m_kind: 0 other, 1 reserved, 2 void extent.
		struct bad_block { std::string m_name; uint8_t m_b[16]; uint32_t m_kind = 0; uint16_t m_ve[4] = { 0, 0, 0, 0 }; };

		// The config bits pack_astc_block() writes before it refuses an illegal block (it writes the 11 block mode bits first, then the partition count,
		// partition id and CEM bits), the rest zero: the block mode / partition fields of an encoding pack_astc_block() won't produce.
		bool illegal_block(const astc_hdr_size& s, uint32_t gw, uint32_t gh, uint32_t parts, uint8_t* pOut)
		{
			astc_helpers::log_astc_block lb;
			lb.clear();
			lb.m_grid_width = (uint8_t)gw;
			lb.m_grid_height = (uint8_t)gh;
			lb.m_dual_plane = true;
			lb.m_color_component_selector = 1;
			lb.m_weight_ise_range = (parts > 1) ? 1 : 0;
			lb.m_num_partitions = (uint8_t)parts;
			lb.m_partition_id = (parts > 1) ? 5 : 0;
			for (uint32_t p = 0; p < parts; p++)
				lb.m_color_endpoint_modes[p] = 7;
			lb.m_endpoint_ise_range = (uint8_t)astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE;
			astc_helpers::astc_block phys;
			if (astc_helpers::pack_astc_block(phys, lb))
				return false;	// it must refuse it
			memcpy(pOut, &phys, 16);
			const uint32_t lo = rd32(pOut);
			// The block mode is written (not all zero: a reserved block), the dual plane bit (bit 10 in these modes) is set, and the partition count field
			// (bits 11-12) holds parts - 1.
			BASISU_NOTE_UNUSED(s);
			return ((lo & 0x7FF) != 0) && ((lo & 0x400) != 0) && (((lo >> 11) & 3) == parts - 1);
		}

		std::vector<bad_block> bad_blocks_for(const astc_hdr_size& s)
		{
			std::vector<bad_block> v;
			bad_block b;
			b.m_name = "reserved_block_mode";
			memset(b.m_b, 0, 16);
			b.m_kind = 1;
			v.push_back(b);
			b.m_kind = 0;
			const struct { const char* m_pName; uint16_t m_c[4]; } ves[] =
			{
				{ "nan_void_extent", { 0x7E00, 0x3C00, 0x3C00, 0x3C00 } },
				{ "pinf_void_extent", { 0x7C00, 0, 0, 0x3C00 } },
				{ "ninf_void_extent", { 0, 0xFC00, 0, 0x3C00 } },
			};
			for (const auto& ve : ves)
			{
				astc_helpers::astc_block a;
				astc_helpers::pack_void_extent_hdr(a, ve.m_c[0], ve.m_c[1], ve.m_c[2], ve.m_c[3]);
				b.m_name = ve.m_pName;
				memcpy(b.m_b, &a, 16);
				b.m_kind = 2;
				memcpy(b.m_ve, ve.m_c, sizeof(b.m_ve));
				v.push_back(b);
			}
			b.m_kind = 0;

			// A weight grid one texel wider (or, 12 wide, taller) than the block: pack_astc_block() doesn't check the grid against the block. 12x12 has none
			// (no ASTC weight grid exceeds 12).
			uint32_t seed = 99 + s.m_w * 16 + s.m_h;
			if ((s.m_w < 12) || (s.m_h < 12))
			{
				const uint32_t gw = (s.m_w < 12) ? s.m_w + 1 : 2, gh = (s.m_w < 12) ? 2 : s.m_h + 1;
				char name[48];
				snprintf(name, sizeof(name), "grid_%ux%u_in_%ux%u", gw, gh, s.m_w, s.m_h);
				const craft_cfg big = { "big", { 8 }, 1, false, 0, (uint8_t)gw, (uint8_t)gh, 5 };
				b.m_name = name;
				if (craft_block_any_range(big, seed, b.m_b))
					v.push_back(b);
				else
					setup_fail("astchdr: packing the %s block failed", name);
			}

			// Dual plane with more than 64 weights: the first of 11x3 (66), 7x5 (70), 8x5 (80) inside the block, else 11x3 (also wider than the block).
			{
				static const uint32_t s_grids[3][2] = { { 11, 3 }, { 7, 5 }, { 8, 5 } };
				uint32_t gw = 11, gh = 3;
				for (const auto& g : s_grids)
					if ((g[0] <= s.m_w) && (g[1] <= s.m_h))
					{
						gw = g[0];
						gh = g[1];
						break;
					}
				char name[48];
				snprintf(name, sizeof(name), "dual_plane_%u_weights_%ux%u", 2 * gw * gh, gw, gh);
				b.m_name = name;
				if (illegal_block(s, gw, gh, 1, b.m_b))
					v.push_back(b);
				else
					setup_fail("astchdr: building the %s block failed", name);
			}

			// 4 partitions + dual plane (illegal), a 4x4 grid.
			b.m_name = "parts4_dual_plane";
			if (illegal_block(s, 4, 4, 4, b.m_b))
				v.push_back(b);
			else
				setup_fail("astchdr: building the 4 partitions + dual plane block failed");
			return v;
		}

		void check_invalid(const astc_hdr_size& s, const block_pool& pool, const std::vector<counting_pool*>& pools)
		{
			const std::string sn = size_name(s);
			const std::vector<bad_block> bbs = bad_blocks_for(s);
			for (uint32_t bi = 0; bi < bbs.size(); bi++)
			{
				// The block alone (and verified undecodable by astc_helpers), then first in a small image, then last in a big image (its last band; quick:
				// the first kind only, the threaded failures are the slow part).
				const bad_block& bb = bbs[bi];
				uint32_t seed = (0xBADB10Cu ^ (s.m_w << 8) ^ s.m_h) + bi * 0x9E3779B1u;
				if (!case_begin("astchdr/invalid/%s/%s", sn.c_str(), bb.m_name.c_str()))
					continue;
				astc_helpers::log_astc_block lb;
				uint16_t tex[astc_helpers::MAX_BLOCK_PIXELS][4];
				const bool unpacked = astc_helpers::unpack_block(bb.m_b, lb, s.m_w, s.m_h);
				if (unpacked && astc_helpers::decode_block(lb, tex, s.m_w, s.m_h, astc_helpers::cDecodeModeHDR16))
					case_fail("astc_helpers decodes the bad block");
				if ((bb.m_kind == 1) && unpacked)
					case_fail("the reserved block mode unpacks");
				else if (bb.m_kind == 2)
				{
					// Unpacked without the NaN/Inf rejection it's an HDR void extent of exactly that color; with it (the default) it fails.
					astc_helpers::log_astc_block lv;
					if ((!astc_helpers::unpack_block(bb.m_b, lv, s.m_w, s.m_h, false)) || (!lv.m_solid_color_flag_hdr) ||
						memcmp(lv.m_solid_color, bb.m_ve, sizeof(bb.m_ve)) || unpacked)
						case_fail("not rejected as an HDR void extent of the intended NaN/Inf color");
				}
				for (uint32_t big = 0; big < ((g_opts.full() || (!bi)) ? 2u : 1u); big++)
				{
					// big: 40 x 40 blocks (1600), partial blocks on both axes: 2+ bands at the default band size.
					const uint32_t nbx = big ? 40 : 2, nby = big ? 40 : 2, w = nbx * s.m_w - (big ? 1 : 0), h = nby * s.m_h - (big ? 2 : 0), nb = nbx * nby;
					bytes blocks((size_t)nb * 16), file;
					for (uint32_t i = 0; i < nb; i++)
						memcpy(&blocks[(size_t)i * 16], pool[xrand(seed) % pool.size()].data(), 16);
					memcpy(&blocks[big ? ((size_t)nb - 1) * 16 : 0], bb.m_b, 16);
					if (!blocks_file(s, blocks, w, h, file))
						continue;
					const input in = make_input(bb.m_name.c_str(), file, s.m_src);
					opened o(in);
					if (!o.ok())
					{
						case_fail("didn't open (blocks aren't checked at init)");
						continue;
					}
					file_stats st;
					check_against_oracle(o, s, file, st, false);
					if (st.m_invalid_images != 1)
						case_fail("the oracle found %u invalid images", st.m_invalid_images);
					// Threaded: every pool size fails the decoded targets too.
					for (counting_pool* pPool : pools)
					{
						basisu::transcoder_job_pool_scope scope(pPool);
						for (transcoder_texture_format f : { k_bc6h, k_rgba_half, k_rgb_half, k_9e5 })
						{
							xcode x;
							x.m_fmt = f;
							x.m_flags = cDecodeFlagsAllowJobPool;
							bytes out;
							if (run(o, api::cKTX2, x, out_units(f, w, h), out))
								case_fail("%ux%u, %u threads: %s of an image with a bad block succeeded", w, h, pPool->get_total_threads(), fmt_name(f));
						}
					}
				}
				case_end();
			}
		}

		// ---- thread/ and lowlevel/
		struct tsize { std::string m_name; uint32_t m_w, m_h; bool m_full_only, m_extended_only; };

		std::vector<tsize> thread_sizes(const astc_hdr_size& s)
		{
			const uint32_t W = s.m_w, H = s.m_h, P = bc6h_multiple(H), M = default_min_blocks(s);
			// nbx = ceil(M / P) blocks wide, M the size's default band minimum (128 or 256 blocks, a multiple of P): the band minimum is exactly P rows, so
			// with 2+ threads every band of a BC6H transcode (and of the others) is P rows; P*3 rows give 3 full bands, P*3 + 1 a 1-row last band, P*3 - 1
			// a short last band.
			const uint32_t nbx = div_up(M, P);
			std::vector<tsize> v;
			v.push_back({ "64_blocks", 8 * W, 8 * H, false, false });					// never threaded (<= 64 blocks)
			v.push_back({ "65_blocks", 13 * W, 5 * H - 1, false, false });			// 65 blocks, under the band minimum (128 or 256): serial
			v.push_back({ "partial_40x30_blocks", 40 * W - 3, 30 * H - 1, false, false });	// 1200 blocks, partial on both axes
			char name[64];
			for (int d = -1; d <= 1; d++)
			{
				const uint32_t rows = 3 * P + d;
				if (!rows)
					continue;
				snprintf(name, sizeof(name), "p_rows_%ux%u_blocks", nbx, rows);
				v.push_back({ name, nbx * W, rows * H, d != 0, false });
			}
			// The band minimum itself: a 64x64 level is serial at every size (5x4: 13x16 = 208 blocks, under 2 bands of 256), and 16 x 32 blocks give
			// 2 bands of 16 rows with the 256-block minimum (blocks under 32 texels) but 4 bands of 8 rows with the 128-block one (8 divides by every P).
			v.push_back({ "64x64", 64, 64, false, false });
			v.push_back({ "band_min_16x32_blocks", 16 * W, 32 * H, false, false });
			snprintf(name, sizeof(name), "4096x%u", 16 * P * H + 3);
			v.push_back({ name, 4096, 16 * P * H + 3, true, true });
			return v;
		}

		void check_threads(const astc_hdr_size& s, const block_pool& pool, const std::vector<counting_pool*>& pools)
		{
			const std::string sn = size_name(s);
			uint32_t seed = 0x7EAD5u ^ (s.m_w * 0x9E3779B1u) ^ (s.m_h << 20);
			const transcoder_texture_format targets[5] = { s.m_tf, k_bc6h, k_rgba_half, k_rgb_half, k_9e5 };
			for (const tsize& ts : thread_sizes(s))
			{
				if (((ts.m_full_only) && (!g_opts.full())) || ((ts.m_extended_only) && (!g_opts.extended())))
					continue;
				const uint32_t nbx = div_up(ts.m_w, s.m_w), nby = div_up(ts.m_h, s.m_h), dbx = div_up(ts.m_w, 4), dby = div_up(ts.m_h, 4);
				bytes blocks((size_t)nbx * nby * 16), file;
				for (uint32_t i = 0; i < nbx * nby; i++)
					memcpy(&blocks[(size_t)i * 16], pool[xrand(seed) % pool.size()].data(), 16);
				if (!blocks_file(s, blocks, ts.m_w, ts.m_h, file))
					continue;
				const input in = make_input(ts.m_name.c_str(), file, s.m_src);
				oracle orc;
				bool have_orc = false;
				if (case_begin("astchdr/thread/%s/%s", sn.c_str(), ts.m_name.c_str()))
				{
					make_oracle(s, blocks.data(), ts.m_w, ts.m_h, orc);
					have_orc = true;
					opened o(in);
					for (transcoder_texture_format f : targets)
						for (uint32_t hq = 0; hq < ((f == k_bc6h) ? 2u : 1u); hq++)
						{
							const bool bc6h = (f == k_bc6h), threaded = (f != s.m_tf);
							xcode x;
							x.m_fmt = f;
							x.m_flags = hq ? (uint32_t)cDecodeFlagsHighQuality : 0;
							bytes ref;
							if (!run(o, api::cKTX2, x, out_units(f, ts.m_w, ts.m_h), ref))
							{
								case_fail("%s: the serial transcode failed", fmt_name(f));
								continue;
							}
							if (bc6h && (!same(ref, orc.m_bc6h[hq])))
								case_fail("BC6H HQ %u: serial output isn't the oracle's", hq);
							else if ((f == k_rgba_half) && (!same(ref, oracle_pixels(orc, ts.m_w, ts.m_h, f))))
								case_fail("RGBA_HALF: serial output isn't the oracle's");
							x.m_flags |= cDecodeFlagsAllowJobPool;
							for (counting_pool* pPool : pools)
							{
								const uint32_t threads = pPool->get_total_threads();
								const uint64_t before = pPool->m_tasks;
								bytes out;
								bool ok;
								{
									basisu::transcoder_job_pool_scope scope(pPool);
									ok = run(o, api::cKTX2, x, out_units(f, ts.m_w, ts.m_h), out);
								}
								const uint32_t tasks = (uint32_t)(pPool->m_tasks - before);
								const uint32_t expected = threaded ? hdr_bands(cHDRBandStdWxH, s.m_w, s.m_h, nbx, nby, threads, bc6h) : 0;
								if ((!ok) || (!same(out, ref)))
									case_fail("%s HQ %u, %u threads: threaded output differs from serial output", fmt_name(f), hq, threads);
								if (tasks != expected)
									case_fail("%s HQ %u, %u threads: queued %u tasks, expected %u (hdr_bands())", fmt_name(f), hq, threads, tasks, expected);
								else if ((threads >= 8) && (threaded) && (!expected) && (nbx * nby >= default_min_blocks(s) * 3) && (g_hdr_wxh_default_banding))
									case_fail("%s, %u threads: not threaded", fmt_name(f), threads);
								// Independent of the hdr_bands() copy: exactly 3P rows of ceil(M / P) blocks at the size's default band minimum M are 3 bands
								// of P rows for every threaded target and every pool of 2+ threads (P is a multiple of the BC6H row rounding).
								if (threaded && (threads >= 2) && (g_wxh_default_minimums) && (ts.m_name.compare(0, 7, "p_rows_") == 0) &&
									(nby == 3 * bc6h_multiple(s.m_h)) && (tasks != 3))
									case_fail("%s HQ %u, %u threads: %u x %u blocks queued %u tasks, expected exactly 3 bands", fmt_name(f), hq, threads, nbx, nby, tasks);
								// Independent of the copy, the new minimums by hand: a 64x64 level queues nothing; 16 x 32 blocks queue exactly 2 tasks for blocks
								// under 32 texels (256-block minimum: 16 rows) and exactly 4 for the others (128-block minimum: 8 rows), with every pool of 2+ threads
								// (~4 bands per thread never asks for more than 4 rows per band here).
								if (threaded && (g_wxh_default_minimums) && (ts.m_name == "64x64") && (tasks != 0))
									case_fail("%s HQ %u, %u threads: a 64x64 level queued %u tasks, expected 0 (serial)", fmt_name(f), hq, threads, tasks);
								if (threaded && (threads >= 2) && (g_wxh_default_minimums) && (ts.m_name == "band_min_16x32_blocks"))
								{
									const uint32_t want = ((s.m_w * s.m_h) < 32) ? 2u : 4u;
									if ((nbx != 16) || (nby != 32) || (tasks != want))
										case_fail("%s HQ %u, %u threads: %u x %u blocks queued %u tasks, expected exactly %u (the %u-block minimum)", fmt_name(f), hq, threads,
											nbx, nby, tasks, want, (want == 2) ? 256u : 128u);
								}
							}
						}
					case_end();
				}

				// The low-level class: BC6H at block strides 16 and 32 with a row pitch of dbx + 1 BC6H blocks, the copy at a pitch of nbx + 2, RGBA_HALF at
				// pitch w + 2 with 1 extra row; serial and threaded; transcode_image() to every target.
				// (Quick: not on the P-row band sizes, those are for the banding.)
				if (((!g_opts.full()) && (ts.m_name.compare(0, 7, "p_rows_") == 0)) || (!case_begin("astchdr/lowlevel/%s/%s", sn.c_str(), ts.m_name.c_str())))
					continue;
				if (!have_orc)
					make_oracle(s, blocks.data(), ts.m_w, ts.m_h, orc);
				basisu_lowlevel_astc_hdr_transcoder ll;
				for (uint32_t stride : { 16u, 32u })
					for (uint32_t hq = 0; hq < 2; hq++)
						for (int pi = -1; pi < (int)pools.size(); pi++)
						{
							guarded g;
							g.init((size_t)(dbx + 1) * dby * stride, 0x6B);
							const uint32_t flags = (hq ? (uint32_t)cDecodeFlagsHighQuality : 0) | ((pi >= 0) ? (uint32_t)cDecodeFlagsAllowJobPool : 0);
							bool ok;
							{
								basisu::transcoder_job_pool_scope scope((pi >= 0) ? pools[pi] : nullptr);
								ok = ll.transcode_slice(s.m_src, g.data(), nbx, nby, blocks.data(), blocks.size_u32(), block_format::cBC6H, stride, false, false, ts.m_w, ts.m_h,
									dbx + 1, nullptr, 0, -1, -1, flags);
							}
							bool m = ok && g.guard_ok();
							for (uint32_t by = 0; m && (by < dby); by++)
								for (uint32_t bx = 0; m && (bx < dbx + 1); bx++)
								{
									const uint8_t* pQ = g.data() + ((size_t)by * (dbx + 1) + bx) * stride;
									if (bx < dbx)
										m = !memcmp(pQ, &orc.m_bc6h[hq][((size_t)by * dbx + bx) * 16], 16);
									for (uint32_t k = (bx < dbx) ? 16 : 0; m && (k < stride); k++)
										m = (pQ[k] == 0x6B);
								}
							if (!m)
								case_fail("BC6H stride %u HQ %u pitch %u (%d threads): wrong output, or it wrote between blocks", stride, hq, dbx + 1,
									(pi >= 0) ? (int)pools[pi]->get_total_threads() : 0);
						}
				{
					guarded g;
					g.init((size_t)(nbx + 2) * nby * 16, 0x6B);
					bool m = ll.transcode_slice(s.m_src, g.data(), nbx, nby, blocks.data(), blocks.size_u32(), s.m_bf, 16, false, false, ts.m_w, ts.m_h, nbx + 2) && g.guard_ok();
					for (uint32_t by = 0; m && (by < nby); by++)
					{
						const uint8_t* pRow = g.data() + (size_t)by * (nbx + 2) * 16;
						m = !memcmp(pRow, &blocks[(size_t)by * nbx * 16], (size_t)nbx * 16);
						for (uint32_t k = 0; m && (k < 32); k++)
							m = (pRow[nbx * 16 + k] == 0x6B);
					}
					if (!m)
						case_fail("the copy at pitch %u: wrong output, or it wrote the padding", nbx + 2);
				}
				for (int pi = -1; pi < (int)pools.size(); pi++)
				{
					const uint32_t pitch = ts.m_w + 2, rows = ts.m_h + 1;
					guarded g;
					g.init((size_t)pitch * rows * 8, 0x6B);
					bool ok;
					{
						basisu::transcoder_job_pool_scope scope((pi >= 0) ? pools[pi] : nullptr);
						ok = ll.transcode_slice(s.m_src, g.data(), nbx, nby, blocks.data(), blocks.size_u32(), block_format::cRGBA_HALF, 8, false, false, ts.m_w, ts.m_h, pitch,
							nullptr, rows, -1, -1, (pi >= 0) ? (uint32_t)cDecodeFlagsAllowJobPool : 0);
					}
					if ((!ok) || (!g.guard_ok()) || (!same(g.payload(), oracle_pitched(orc, pitch, rows, k_rgba_half, 0x6B))))
						case_fail("RGBA_HALF pitch %u rows %u (%d threads): isn't the decode clipped to the pitch and rows", pitch, rows,
							(pi >= 0) ? (int)pools[pi]->get_total_threads() : 0);
				}
				// transcode_image() (the container-independent entry point) to every target.
				for (transcoder_texture_format f : targets)
					for (uint32_t hq = 0; hq < 2; hq++)
					{
						const uint32_t units = out_units(f, ts.m_w, ts.m_h);
						bytes out((size_t)units * unit_bytes(f), 0);
						bytes want;
						if (f == s.m_tf)
							want = blocks;
						else if (f == k_bc6h)
							want = orc.m_bc6h[hq];
						else
							want = oracle_pixels(orc, ts.m_w, ts.m_h, f);
						if ((!ll.transcode_image(s.m_src, f, out.data(), units, blocks.data(), blocks.size_u32(), nbx, nby, ts.m_w, ts.m_h, 0, 0, blocks.size_u32(),
							hq ? (uint32_t)cDecodeFlagsHighQuality : 0)) || (!same(out, want)))
							case_fail("transcode_image() %s HQ %u isn't the oracle's", fmt_name(f), hq);
					}
				case_end();
			}
		}

		// Caller errors of the low-level class: sources other than 42-53 (ASTC HDR 4x4 and 6x6 have their own classes), a copy target of another size.
		void check_lowlevel_caller_errors(const block_pool* pPools[12])
		{
			if (!case_begin("astchdr/lowlevel/caller_errors"))
				return;
			basisu_lowlevel_astc_hdr_transcoder ll;
			for (uint32_t i = 0; i < 12; i++)
			{
				const astc_hdr_size& s = g_sizes[i];
				const astc_hdr_size& other = g_sizes[(i + 1) % 12];
				if (!pPools[i])
					continue;
				bytes blocks(4 * 16);
				for (uint32_t k = 0; k < 4; k++)
					memcpy(&blocks[(size_t)k * 16], (*pPools[i])[k].data(), 16);
				const uint32_t w = 2 * s.m_w, h = 2 * s.m_h;
				bytes out((size_t)64 * 1024, 0);
				for (basis_tex_format bad : { basis_tex_format::cASTC_HDR_4x4, basis_tex_format::cASTC_HDR_6x6, basis_tex_format::cUASTC_HDR_4x4,
					basis_tex_format::cASTC_LDR_5x4, basis_tex_format::cXUASTC_LDR_12x12, basis_tex_format::cBC6H })
				{
					if (ll.transcode_slice(bad, out.data(), 2, 2, blocks.data(), blocks.size_u32(), block_format::cRGBA_HALF, 8, false, false, w, h))
						case_fail("transcode_slice() accepted source format %u", (uint32_t)bad);
					expect_caller_error("basisu_transcoder.cpp", "transcode_slice");
					if (ll.transcode_image(bad, k_rgba_half, out.data(), w * h, blocks.data(), blocks.size_u32(), 2, 2, w, h, 0, 0, blocks.size_u32()))
						case_fail("transcode_image() accepted source format %u", (uint32_t)bad);
					expect_caller_error("basisu_transcoder.cpp", "transcode_image");
				}
				// Another size's copy block format / copy target, and the ASTC HDR 4x4 / 6x6 copy targets.
				if (ll.transcode_slice(s.m_src, out.data(), 2, 2, blocks.data(), blocks.size_u32(), other.m_bf, 16, false, false, w, h))
					case_fail("%s: transcode_slice() accepted %s's copy block format", s.m_pSrc_name, other.m_pSrc_name);
				expect_caller_error("basisu_transcoder.cpp", "transcode_slice");
				for (transcoder_texture_format t : { other.m_tf, transcoder_texture_format::cTFASTC_HDR_4x4_RGBA, transcoder_texture_format::cTFASTC_HDR_6x6_RGBA,
					transcoder_texture_format::cTFRGBA32 })
				{
					if (ll.transcode_image(s.m_src, t, out.data(), 4096, blocks.data(), blocks.size_u32(), 2, 2, w, h, 0, 0, blocks.size_u32()))
						case_fail("%s: transcode_image() accepted target %s", s.m_pSrc_name, fmt_name(t));
					expect_caller_error("basisu_transcoder.cpp", "transcode_image");
				}
				// Not a caller error: a source buffer smaller than the blocks fails cleanly.
				if (ll.transcode_slice(s.m_src, out.data(), 2, 2, blocks.data(), 3 * 16, block_format::cRGBA_HALF, 8, false, false, w, h))
					case_fail("%s: transcode_slice() of 3 blocks' data for 4 blocks succeeded", s.m_pSrc_name);
			}
			case_end();
		}

		// ---- rejected/: init() rejections of an in-memory file, and clean transcode failures on bad level data.
		void check_rejected(const astc_hdr_size& s, const block_pool& pool)
		{
			const std::string sn = size_name(s);
			const uint32_t w = 3 * s.m_w - 1, h = 2 * s.m_h + 1;
			const image_set set = random_set(s, pool, w, h, 1, 1, 1, 77 + s.m_w * 13 + s.m_h);
			bytes base, zbase;
			if (!write_ktx2(s, set, false, base))
				return;
			const uint32_t dfd = rd32(&base[48]);
			const transcoder_texture_format targets[5] = { s.m_tf, k_bc6h, k_rgba_half, k_rgb_half, k_9e5 };

			// Positive control: the unpatched base file is accepted (else every rejection below proves nothing).
			if (case_begin("astchdr/rejected/%s/base_accepted", sn.c_str()))
			{
				ktx2_transcoder k;
				if ((!k.init(base.data(), base.size_u32())) || (k.get_basis_tex_format() != s.m_src))
					case_fail("the unpatched base file isn't accepted as %s", s.m_pSrc_name);
				case_end();
			}

			// (The DFD's texelBlockDimension0..3 at +16..+19 are stored minus 1.)
			struct rcase { std::string m_name; uint32_t m_ofs; uint32_t m_val; uint32_t m_bytes; };
			const astc_hdr_size& other = g_sizes[((&s - g_sizes) + 1) % 12];
			const uint32_t other_vk = vk_format_of(other.m_w, other.m_h);
			std::vector<rcase> cases =
			{
				{ "dfd_dims_4x4", dfd + 16, 0x0303, 2 },
				{ "dfd_dims_6x6", dfd + 16, 0x0505, 2 },
				{ "dfd_dims_wxhx2", dfd + 18, 0x01, 1 },
				{ "dfd_dims_wxhx1x2", dfd + 19, 0x01, 1 },
				{ "dfd_model_uastc_hdr_4x4", dfd + 12, KTX2_KDF_DF_MODEL_UASTC_HDR_4X4, 1 },
				{ "supercompression_basislz", 44, KTX2_SS_BASISLZ, 4 },
				{ "supercompression_zlib", 44, KTX2_SS_DEFLATE, 4 },
				{ "supercompression_uastc_hdr_6x6i", 44, KTX2_SS_UASTC_HDR_6x6I, 4 },
				{ "supercompression_xuastc_ldr", 44, KTX2_SS_XUASTC_LDR, 4 },
				{ "supercompression_xubc7", 44, KTX2_SS_XUBC7, 4 },
				{ "vk_undefined", 12, 0, 4 },
				{ "vk_astc_4x4_sfloat", 12, 1000066000, 4 },
				{ "sgd_8_bytes", 72, 8, 4 },
				{ "depth_1", 28, 1, 4 },
			};
			if (s.m_w != s.m_h)
				cases.push_back({ "dfd_dims_swapped", dfd + 16, (s.m_h - 1) | ((s.m_w - 1) << 8), 2 });
			if (other_vk && (other_vk != vk_format_of(s.m_w, s.m_h)))
				cases.push_back({ "vk_other_size", 12, other_vk, 4 });
			for (const rcase& rc : cases)
			{
				if (!case_begin("astchdr/rejected/%s/%s", sn.c_str(), rc.m_name.c_str()))
					continue;
				bytes f = base;
				for (uint32_t i = 0; i < rc.m_bytes; i++)
					f[rc.m_ofs + i] = (uint8_t)(rc.m_val >> (8 * i));
				if (rc.m_ofs == 72)
					wr32(&f[64], dfd);	// the SGD "points" at the DFD: inside the file
				ktx2_transcoder k;
				if (k.init(f.data(), f.size_u32()))
					case_fail("init() accepted it (basis_tex_format %u)", (uint32_t)k.get_basis_tex_format());
				case_end();
			}

			// A 60-byte DFD (a second sample), the header and level offsets moved to match: rejected (one sample only).
			if (case_begin("astchdr/rejected/%s/dfd_two_samples", sn.c_str()))
			{
				bytes f;
				f.append(base.data(), dfd + 44);
				const uint8_t extra[16] = { 0x40, 0x00, 0x3F, 0xCF, 0, 0, 0, 0, 0x00, 0x00, 0x80, 0xBF, 0x00, 0x00, 0x80, 0x3F };	// alpha sample
				f.append(extra, 16);
				f.append(base.data() + dfd + 44, base.size() - dfd - 44);
				wr32(&f[dfd], 60);
				wr32(&f[52], 60);
				uint8_t* pBlk = &f[dfd + 4 + 4];
				wr32(pBlk, (rd32(pBlk) & 0xFFFF) | (56u << 16));	// descriptorBlockSize 24 + 16 * 2
				wr64(&f[80], rd64(&f[80]) + 16);
				ktx2_transcoder k;
				if (k.init(f.data(), f.size_u32()))
					case_fail("init() accepted a DFD with 2 samples");
				case_end();
			}

			// A truncated level: init() or the transcode fails, for every target.
			if (case_begin("astchdr/rejected/%s/truncated_level", sn.c_str()))
			{
				bytes f = base;
				f.resize(f.size() - 16);
				ktx2_transcoder k;
				if (k.init(f.data(), f.size_u32()) && k.start_transcoding())
					for (transcoder_texture_format t : targets)
					{
						bytes out((size_t)out_units(t, w, h) * unit_bytes(t), 0);
						if (k.transcode_image_level(0, 0, 0, out.data(), out_units(t, w, h), t))
							case_fail("%s of a truncated level succeeded", fmt_name(t));
					}
				case_end();
			}

#if BASISD_SUPPORT_KTX2_ZSTD
			if ((write_ktx2(s, set, true, zbase)) && (case_begin("astchdr/rejected/%s/bad_zstd_frame", sn.c_str())))
			{
				bytes f = zbase;
				const uint64_t ofs = rd64(&f[80]), len = rd64(&f[88]);
				for (uint64_t i = ofs + 4; i < ofs + len; i += 3)
					f[(size_t)i] ^= 0x5A;
				ktx2_transcoder k;
				if (k.init(f.data(), f.size_u32()) && k.start_transcoding())
					for (transcoder_texture_format t : targets)
					{
						bytes out((size_t)out_units(t, w, h) * unit_bytes(t), 0);
						if (k.transcode_image_level(0, 0, 0, out.data(), out_units(t, w, h), t))
							case_fail("%s of a corrupt Zstd level succeeded", fmt_name(t));
					}
				case_end();
			}
#endif

			// Not rejections: the sampleLower/sampleUpper values aren't checked (owner, 2026-11-11), nor the transfer function or the qualifiers.
			if (case_begin("astchdr/accepted/%s/dfd_sample_lower_0_srgb_transfer_unsigned", sn.c_str()))
			{
				bytes f = base;
				wr32(&f[dfd + 36], 0);
				f[dfd + 14] = 2;	// KHR_DF_TRANSFER_SRGB
				f[dfd + 31] = 0x80;	// FLOAT only
				ktx2_transcoder k;
				if ((!k.init(f.data(), f.size_u32())) || (k.get_basis_tex_format() != s.m_src))
					case_fail("init() rejected it");
				case_end();
			}
		}

		// ---- files/: the tracked files (<ktx2 files dir>/astc_hdr_allsizes).
		bool read_text_lines(const std::string& path, std::vector<std::string>& lines)
		{
			basisu::uint8_vec d;
			if (!basisu::read_file_to_vec(path.c_str(), d))
				return false;
			std::string cur;
			for (uint8_t c : d)
			{
				if ((c == '\n') || (c == '\r'))
				{
					if (cur.size())
						lines.push_back(cur);
					cur.clear();
				}
				else
					cur += (char)c;
			}
			if (cur.size())
				lines.push_back(cur);
			return true;
		}

		// "<target id> <decode flags> <result> <FNV-1a 64 of every level/layer/face at the default layout, buffers prefilled with 0>" (rowhash.cpp, gcc
		// x86-64 Release). BC6H rows are float math: an x87/FMA build's difference is expected (case_expected_diff()); every other row is exact.
		void check_hash_rows(opened& o, const std::string& rows_path)
		{
			std::vector<std::string> lines;
			if (!read_text_lines(rows_path, lines))
			{
				case_fail("can't read %s", rows_path.c_str());
				return;
			}
			uint32_t rows = 0;
			for (const std::string& line : lines)
			{
				if (line[0] == '#')
					continue;
				const char* p = line.c_str();
				char* pEnd = nullptr;
				const unsigned long t = strtoul(p, &pEnd, 10);
				const bool f1 = (pEnd != p);
				p = pEnd;
				const unsigned long flags = strtoul(p, &pEnd, 10);
				const bool f2 = (pEnd != p);
				p = pEnd;
				const unsigned long result = strtoul(p, &pEnd, 10);
				const bool f3 = (pEnd != p);
				p = pEnd;
				const unsigned long long want = strtoull(p, &pEnd, 16);
				if ((!f1) || (!f2) || (!f3) || (pEnd == p) || (t >= NUM_TF))
				{
					case_fail("bad row: %s", line.c_str());
					continue;
				}
				rows++;
				const transcoder_texture_format fmt = (transcoder_texture_format)t;
				uint64_t hsh = fnv1a64(nullptr, 0);
				bool all = true;
				for (uint32_t level = 0; level < o.levels(); level++)
					for (uint32_t layer = 0; layer < o.layers(); layer++)
						for (uint32_t face = 0; face < o.faces(); face++)
						{
							uint32_t w, h;
							o.dims(level, layer, face, w, h);
							const uint32_t units = out_units(fmt, w, h);
							bytes out((size_t)units * unit_bytes(fmt), 0);
							if (!o.m_ktx2.transcode_image_level(level, layer, face, out.data(), units, fmt, (uint32_t)flags))
								all = false;
							hsh = fnv1a64(out.data(), out.size(), hsh);
						}
				if (((all ? 1ul : 0ul) != result) || (hsh != want))
				{
					if ((fmt == k_bc6h) && ((all ? 1ul : 0ul) == result))
						case_expected_diff("%s flags %u: hash %016llx, the recorded row's %016llx", fmt_name(fmt), (uint32_t)flags, (unsigned long long)hsh, want);
					else
						case_fail("%s flags %u: result %u hash %016llx, the recorded row: %u %016llx", fmt_name(fmt), (uint32_t)flags, all ? 1 : 0, (unsigned long long)hsh,
							(uint32_t)result, want);
				}
			}
			if (rows != 10)
				case_fail("%u rows in %s, expected 10 (5 targets x flags 0 / HQ)", rows, rows_path.c_str());
		}

		// astcenc_dh_hashes.txt: "<file> <level> <layer> <face> <FNV-1a 64 of the RGBA halfs> <of the RGB halfs>", ARM astcenc 5.7.1 -dh decodes.
		void check_astcenc_rows(opened& o, const std::vector<std::string>& lines, const std::string& fname)
		{
			uint32_t rows = 0;
			for (const std::string& line : lines)
			{
				if ((line[0] == '#') || (line.compare(0, fname.size() + 1, fname + " ") != 0))
					continue;
				const char* p = line.c_str() + fname.size();
				char* pEnd = nullptr;
				uint32_t v[3];
				bool ok = true;
				for (uint32_t i = 0; i < 3; i++)
				{
					v[i] = (uint32_t)strtoul(p, &pEnd, 10);
					ok = ok && (pEnd != p);
					p = pEnd;
				}
				const unsigned long long want_rgba = strtoull(p, &pEnd, 16);
				ok = ok && (pEnd != p);
				p = pEnd;
				const unsigned long long want_rgb = strtoull(p, &pEnd, 16);
				ok = ok && (pEnd != p);
				if ((!ok) || (v[0] >= o.levels()) || (v[1] >= o.layers()) || (v[2] >= o.faces()))
				{
					case_fail("bad astcenc row: %s", line.c_str());
					continue;
				}
				rows++;
				uint32_t w, h;
				o.dims(v[0], v[1], v[2], w, h);
				xcode x;
				x.m_level = v[0];
				x.m_layer = v[1];
				x.m_face = v[2];
				bytes rgba, rgb;
				x.m_fmt = k_rgba_half;
				const bool ok_rgba = run(o, api::cKTX2, x, w * h, rgba, 0);
				x.m_fmt = k_rgb_half;
				const bool ok_rgb = run(o, api::cKTX2, x, w * h, rgb, 0);
				if ((!ok_rgba) || (fnv1a64(rgba.data(), rgba.size()) != want_rgba))
					case_fail("L%u/%u/%u: RGBA_HALF differs from astcenc -dh's decode", v[0], v[1], v[2]);
				if ((!ok_rgb) || (fnv1a64(rgb.data(), rgb.size()) != want_rgb))
					case_fail("L%u/%u/%u: RGB_HALF differs from astcenc -dh's decode", v[0], v[1], v[2]);
			}
			if (rows != o.levels() * o.layers() * o.faces())
				case_fail("%u astcenc -dh rows for %u images", rows, o.levels() * o.layers() * o.faces());
		}

		// Level 0 BC6H quality (loose: it only catches gross breakage): bcu::unpack_bc6h() of the BC6H output vs RGBA_HALF (sign-bit halfs as 0), the
		// log2(1 + x) RMSE over the image's RGB texels, flags 0 and cDecodeFlagsHighQuality, each against the size's absolute bound. No "HQ no worse"
		// rule (owner, 2026-11-12: no guarantee; HQ measured very slightly worse on some images). Bounds: about 2x the worst measured on the tracked files
		// (MSVC x64 Release, every non-NEG_ file of that size, level 0, flags 0 and HQ; see DESIGN.md), indexed like g_sizes.
		// Worst measured (flags 0 / HQ): 5x4 0.0410/0.0353, 5x5 0.0411/0.0364, 6x5 0.0422/0.0388, 8x5 0.0395/0.0345, 8x6 0.0365/0.0301, 10x5 0.0498/0.0443,
		// 10x6 0.0488/0.0401, 8x8 0.0331/0.0244, 10x8 0.0418/0.0338, 10x10 0.0384/0.0349, 12x10 0.0261/0.0258, 12x12 0.0265/0.0199.
		const double g_bc6h_bound[12] = { 0.08, 0.08, 0.085, 0.08, 0.075, 0.10, 0.10, 0.07, 0.085, 0.08, 0.055, 0.055 };

		bool bc6h_rmse(opened& o, double rmse[2])
		{
			uint32_t w, h;
			o.dims(0, 0, 0, w, h);
			const uint32_t dbx = div_up(w, 4), dby = div_up(h, 4);
			bytes half;
			xcode x;
			x.m_fmt = k_rgba_half;
			if (!run(o, api::cKTX2, x, w * h, half))
			{
				case_fail("RGBA_HALF failed");
				return false;
			}
			for (uint32_t hq = 0; hq < 2; hq++)
			{
				bytes bc;
				x.m_fmt = k_bc6h;
				x.m_flags = hq ? (uint32_t)cDecodeFlagsHighQuality : 0;
				if (!run(o, api::cKTX2, x, dbx * dby, bc))
				{
					case_fail("BC6H (HQ %u) failed", hq);
					return false;
				}
				double se = 0;
				for (uint32_t by = 0; by < dby; by++)
					for (uint32_t bx = 0; bx < dbx; bx++)
					{
						uint16_t dec[4][4][3];
						if (!bcu::unpack_bc6h(&bc[((size_t)by * dbx + bx) * 16], dec, false))
						{
							case_fail("unpack_bc6h() failed");
							return false;
						}
						for (uint32_t y = 0; y < 4; y++)
							for (uint32_t xx = 0; xx < 4; xx++)
							{
								const uint32_t px = bx * 4 + xx, py = by * 4 + y;
								if ((px >= w) || (py >= h))
									continue;
								for (uint32_t c = 0; c < 3; c++)
								{
									uint16_t hv;
									memcpy(&hv, &half[((size_t)py * w + px) * 8 + c * 2], 2);
									const uint16_t bh = dec[y][xx][c];
									if ((bh & 0x8000u) || ((bh & 0x7C00u) == 0x7C00u))
									{
										case_fail("BC6H (HQ %u) decoded negative/Inf/NaN half 0x%04X at (%u,%u) ch %u", hq, bh, px, py, c);
										return false;
									}
									const double a = (hv & 0x8000) ? 0.0 : (double)astc_helpers::half_to_float(hv);
									const double b = (double)astc_helpers::half_to_float(bh);
									const double e = log2(1.0 + a) - log2(1.0 + b);
									se += e * e;
								}
							}
					}
				rmse[hq] = sqrt(se / ((double)w * h * 3));
			}
			return true;
		}

		// The block size of a tracked file from its name: "<W>x<H>_..." (and NEG_<W>x<H>_...), or desk_64x64_5x5_legacy.ktx2 (5x5).
		const astc_hdr_size* size_of_file(const std::string& fname)
		{
			const std::string n = (fname.compare(0, 4, "NEG_") == 0) ? fname.substr(4) : fname;
			for (const astc_hdr_size& s : g_sizes)
				if (n.compare(0, size_name(s).size() + 1, size_name(s) + "_") == 0)
					return &s;
			if (n.find("_5x5_legacy") != std::string::npos)
				return &g_sizes[1];
			return nullptr;
		}

		void check_tracked_files()
		{
			std::string dir = ktx2_files_dir();
			while ((dir.size() > 1) && ((dir.back() == '/') || (dir.back() == '\\')))
				dir.pop_back();
			const std::string folder = "astc_hdr_allsizes";
			std::vector<std::string> rels;
			if (dir.size())
			{
				std::vector<std::string> all;
				list_ktx2_files(dir, folder, all);
				// Only the folder's own files, not its subfolders.
				for (const std::string& r : all)
					if (r.find('/', folder.size() + 1) == std::string::npos)
						rels.push_back(r);
			}
			if (rels.empty())
			{
				if (case_begin("astchdr/files"))
				{
					// No dir: skip. A dir given (--ktx2-files / BASISU_KTX2_TEST_FILES) without astc_hdr_allsizes/*.ktx2: a stale or wrong test-file
					// checkout, so fail (as basisu_unpack -test does).
					if (dir.size())
						case_fail("%s/%s/ is missing or has no .ktx2 files", dir.c_str(), folder.c_str());
					else
						case_skip("no tracked ASTC HDR all-sizes files: pass --ktx2-files <dir> or set BASISU_KTX2_TEST_FILES (the dir with astc_hdr_allsizes/)");
					case_end();
				}
				return;
			}
			basisu::sort(rels.begin(), rels.end());
			std::vector<std::string> dh_lines;
			const bool have_dh = read_text_lines(dir + "/" + folder + "/astcenc_dh_hashes.txt", dh_lines);
			uint32_t accepted = 0, rejected = 0, bad_block_files = 0;
			double worst[12][2] = {};
			for (const std::string& rel : rels)
			{
				const std::string path = dir + "/" + rel, fname = rel.substr(rel.find('/') + 1);
				const astc_hdr_size* pS = size_of_file(fname);
				// Negatives: NEG_*, and <WxH>_*_badblock.ktx2 (README_badblock.txt: a valid container with one undecodable block, no NEG_ prefix).
				const bool bad_block = (fname.size() > 14) && (fname.compare(fname.size() - 14, 14, "_badblock.ktx2") == 0);
				const bool neg = (fname.compare(0, 4, "NEG_") == 0) || bad_block;
				// Quick: one file per size (<WxH>_desk_64x64.ktx2) and the NEG_ files.
				if ((!g_opts.full()) && (!neg) && ((!pS) || (fname != size_name(*pS) + "_desk_64x64.ktx2")))
					continue;
				// Count discovered files independently of per-file case_begin() so --case/--filter on astchdr/files/counts works cleanly.
				if (pS)
				{
					if (neg)
					{
						rejected++;
						bad_block_files += bad_block;
					}
					else
						accepted++;
				}
				if (!case_begin("astchdr/files/%s", fname.c_str()))
					continue;
				basisu::uint8_vec d;
				if (!basisu::read_file_to_vec(path.c_str(), d))
				{
					case_fail("can't read %s", path.c_str());
					case_end();
					continue;
				}
				const bytes data(d);
				if (!pS)
				{
					case_fail("can't tell the block size from the name");
					case_end();
					continue;
				}
				const astc_hdr_size& s = *pS;
				if (neg)
				{
					// Rejected by init(); or a valid container whose level data is bad (a bad block, truncated, a bad Zstd frame): every decoded target of
					// every image fails cleanly (a bad block's copy succeeds: blocks aren't validated). Each target runs with flags 0 and with
					// cDecodeFlagsAllowJobPool, but no pool is installed here (and the bad-block file's 56 blocks are too few to split into bands), so both
					// run serially: the threaded bad-block paths are invalid/'s. A bad-block file must open (init() and the API) with 1+ levels.
					const uint32_t vk = (data.size() >= 16) ? rd32(&data[12]) : 0;
					if ((vk < 1000066001) || (vk > 1000066013))
					{
						// Not a standard ASTC HDR W x H vkFormat: only a bad-block ASTC LDR file of the named size may be here (10x8_ldr_kodim03_64x64_badblock,
						// for basisu_unpack's ASTC LDR decoders). init() takes it as that ASTC LDR format, never as standard ASTC HDR.
						ktx2_transcoder k;
						const bool ok = k.init(data.data(), data.size_u32());
						if (!bad_block)
							case_fail("vkFormat %u: a NEG_ file must carry a standard ASTC HDR W x H vkFormat", vk);
						else if ((!ok) || (!basis_tex_format_is_astc_ldr(k.get_basis_tex_format())) || (k.get_block_width() != s.m_w) ||
							(k.get_block_height() != s.m_h))
							case_fail("vkFormat %u: init() %s, %s: expected ASTC LDR %ux%u", vk, ok ? "succeeded" : "failed",
								ok ? basis_get_tex_format_name(k.get_basis_tex_format()) : "-", s.m_w, s.m_h);
						vlog("  vkFormat %u: a bad-block ASTC LDR file, only checked that init() reads it as ASTC LDR %ux%u\n", vk, s.m_w, s.m_h);
						case_end();
						continue;
					}
					const bool bad_data = bad_block || (fname.find("truncated") != std::string::npos) || (fname.find("badzstd") != std::string::npos);
					ktx2_transcoder k;
					const bool init_ok = k.init(data.data(), data.size_u32());
					if (init_ok && (!bad_data))
						case_fail("init() accepted it");
					else if ((!init_ok) && bad_block)
						case_fail("init() rejected a valid container with one bad block");
					else if (init_ok)
					{
						if (!k.start_transcoding())
							case_fail("start_transcoding() failed");
						const input in = make_input(fname.c_str(), data, s.m_src);
						opened o(in);
						if (bad_block && ((!o.ok()) || (!o.levels())))
							case_fail("a valid container with one bad block didn't open, or has no levels");
						for (uint32_t level = 0; o.ok() && (level < o.levels()); level++)
							for (uint32_t layer = 0; layer < o.layers(); layer++)
								for (uint32_t face = 0; face < o.faces(); face++)
								{
									uint32_t w, h;
									o.dims(level, layer, face, w, h);
									xcode x;
									x.m_level = level;
									x.m_layer = layer;
									x.m_face = face;
									for (transcoder_texture_format f : { s.m_tf, k_bc6h, k_rgba_half, k_rgb_half, k_9e5 })
										for (uint32_t pool_on = 0; pool_on < 2; pool_on++)
										{
											x.m_fmt = f;
											x.m_flags = pool_on ? (uint32_t)cDecodeFlagsAllowJobPool : 0;
											bytes out;
											const bool ok = run(o, api::cKTX2, x, out_units(f, w, h), out);
											if ((f == s.m_tf) && bad_block)
											{
												if (!ok)
													case_fail("L%u/%u/%u: the copy of a file with a bad block failed", level, layer, face);
											}
											else if (ok)
												case_fail("L%u/%u/%u: %s (flags 0x%X) succeeded", level, layer, face, fmt_name(f), x.m_flags);
										}
								}
					}
					case_end();
					continue;
				}

				const input in = make_input(fname.c_str(), data, s.m_src);
				opened o(in);
				if (!o.ok())
					case_fail("didn't open");
				else
				{
					check_queries(o, s);
					file_stats st;
					check_against_oracle(o, s, data, st, false);
					if (st.m_invalid_images)
						case_fail("%u images have undecodable blocks", st.m_invalid_images);
					check_hash_rows(o, dir + "/" + folder + "/" + fname.substr(0, fname.size() - 5) + ".hashes.txt");
					if (!have_dh)
						case_fail("astcenc_dh_hashes.txt is missing");
					else
						check_astcenc_rows(o, dh_lines, fname);
					double rmse[2];
					const uint32_t si = (uint32_t)(pS - g_sizes);
					if (bc6h_rmse(o, rmse))
					{
						vlog("  BC6H level 0 log2 RMSE: %.5f, HQ %.5f (bound %.3f)\n", rmse[0], rmse[1], g_bc6h_bound[si]);
						for (uint32_t hq = 0; hq < 2; hq++)
						{
							worst[si][hq] = basisu::maximum(worst[si][hq], rmse[hq]);
							if (!(rmse[hq] <= g_bc6h_bound[si]))
								case_fail("BC6H level 0 (HQ %u) log2 RMSE %.5f is above the %s bound %.3f", hq, rmse[hq], s.m_pSrc_name, g_bc6h_bound[si]);
						}
					}
				}
				case_end();
			}
			for (uint32_t i = 0; i < 12; i++)
				if (worst[i][0] > 0)
					vlog("  %s: worst level 0 BC6H log2 RMSE %.5f, HQ %.5f (bound %.3f)\n", g_sizes[i].m_pSrc_name, worst[i][0], worst[i][1], g_bc6h_bound[i]);

			// <WxH>_desk_64x64_zstd.ktx2 holds <WxH>_desk_64x64.ktx2's blocks; this file's KTX2 writer emits the tracked files' DFD.
			for (const astc_hdr_size& s : g_sizes)
			{
				const std::string base = dir + "/" + folder + "/" + size_name(s) + "_desk_64x64";
				basisu::uint8_vec a, b;
				const bool have_a = basisu::read_file_to_vec((base + ".ktx2").c_str(), a), have_b = basisu::read_file_to_vec((base + "_zstd.ktx2").c_str(), b);
				if (case_begin("astchdr/files/zstd_blocks_match/%s", size_name(s).c_str()))
				{
					bytes la, lb;
					if ((!have_a) || (!have_b))
						case_fail("%s_desk_64x64(_zstd).ktx2 missing", size_name(s).c_str());
					else if ((!level_data(bytes(a), 0, la)) || (!level_data(bytes(b), 0, lb)) || (!same(la, lb)))
						case_fail("the Zstd file's blocks differ");
					case_end();
				}
				if (case_begin("astchdr/files/writer_dfd/%s", size_name(s).c_str()))
				{
					uint8_t dfd[44];
					build_dfd(s, dfd);
					if ((!have_a) || (a.size() < 80) || (rd32(&a[52]) != 44) || ((uint64_t)rd32(&a[48]) + 44 > a.size()) || memcmp(&a[rd32(&a[48])], dfd, 44) ||
						(rd32(&a[12]) != vk_format_of(s.m_w, s.m_h)))
						case_fail("the tracked file's vkFormat or DFD differs from this file's KTX2 writer's (or the file is missing)");
					case_end();
				}
			}

			vlog("  tracked files: %u accepted, %u rejected\n", accepted, rejected);
			if (case_begin("astchdr/files/counts"))
			{
				const uint32_t want_accepted = g_opts.full() ? 132 : 12;
				// 8+ NEG_ files and the 2 *_badblock.ktx2 files (10x8 HDR and LDR sRGB, ktx2_test_files 1488639).
				if ((accepted < want_accepted) || (rejected < 10) || (bad_block_files != 2))
					case_fail("expected %u+ accepted files, 10+ negatives and 2 bad-block files, found %u/%u/%u", want_accepted, accepted, rejected,
						bad_block_files);
				case_end();
			}
		}
	} // anonymous namespace

	void check_ktx2_astc_hdr_wxh()
	{
		if (!group_enabled("astchdr"))
			return;

		check_support_table();
		check_support_targets();
		check_support_sources();
		check_support_block_formats();

		if (!astc_hdr_compiled_in())
		{
			if (case_begin("astchdr/transcode"))
			{
				case_skip("ASTC HDR is compiled out (BASISD_SUPPORT_UASTC_HDR=0)");
				case_end();
			}
			return;
		}

		static const uint32_t s_threads[] = { 1, 2, 3, 8, 32 };
		std::vector<std::unique_ptr<basisu::job_pool>> jps;
		std::vector<std::unique_ptr<counting_pool>> cps;
		std::vector<counting_pool*> pools;
		for (uint32_t t : s_threads)
		{
			if ((!g_opts.full()) && ((t == 2) || (t == 32)))
				continue;
			jps.emplace_back(new basisu::job_pool(t));
			cps.emplace_back(new counting_pool(*jps.back()));
			pools.push_back(cps.back().get());
		}

		block_pool block_pools[12];
		const block_pool* pPools[12] = {};
		for (uint32_t i = 0; i < 12; i++)
		{
			const astc_hdr_size& s = g_sizes[i];
			build_block_pool(s, block_pools[i]);
			if (block_pools[i].empty())
				continue;
			pPools[i] = &block_pools[i];
			if (!size_enabled(s))
				continue;
			check_shapes(s, block_pools[i]);
			check_crafted(s, block_pools[i]);
			check_invalid(s, block_pools[i], pools);
			check_threads(s, block_pools[i], pools);
			check_rejected(s, block_pools[i]);
		}
		check_lowlevel_caller_errors(pPools);
		check_tracked_files();
	}
} // namespace at
