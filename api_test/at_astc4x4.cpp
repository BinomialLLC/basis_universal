// File: at_astc4x4.cpp - basisu_api_test group "astc4x4": ASTC LDR 4x4 output (cTFASTC_LDR_4x4_RGBA) is ALWAYS supported from XUASTC LDR and plain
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

// ASTC LDR files, every block size, deblocking or not (FT-XUASTC-ASTC4X4-DEBLOCK-1). 4x4 files: a passthrough unless the caller passes
// cDecodeFlagsForceDeblockFiltering (then a decode, CPU deblock and real-time 4x4 re-encode); NxN (N > 4) files: always a decode, optional deblock (the
// normal policy: KTX2 DeblockFilterID or the flags; .basis: block sizes >= 80 texels) and real-time 4x4 re-encode (bc7f::fast_pack_astc()).
// The group encodes its own inputs (not in g_inputs, so no other group, seed or golden changes): both source kinds x all 14 block sizes, 45x29 with
// mips and alpha and two solid regions; every other block size's file is encoded with the DeblockFilterID key on (also below 80 texels; 4x4: both, a
// keyed twin of the same image, whose KTX2 ASTC 4x4 output must stay the passthrough: the key alone never re-encodes a 4x4 file's native output), and
// sRGB files (XUASTC 6x6 / 12x12, ASTC 5x4 / 10x10, with and without the key; decoded with the sRGB8 profile).
// --full adds opaque variants (alpha must decode 255), a cubemap (XUASTC 6x6) and a 2D array (ASTC 10x8), and the threading inputs (XUASTC 12x12 and 6x6
// striped, ASTC 6x6; quick: the XUASTC 12x12 one only).
// Cases:
// - astc4x4/<input>/queries: basis_is_format_supported() (and the C API's) is true for ASTC LDR 4x4; for every target and decode flag set,
//   ktx2_transcoder::will_deblock(), bt_ktx2_will_deblock(), basis_will_deblock() and bt_basis_will_deblock() equal this file's own model of the policy.
// - astc4x4/<input>/<default|force|no>: every level/layer/face to ASTC LDR 4x4 through every API (KTX2: C++ default state, explicit state, C API x2):
//   succeeds, every byte written (two prefills), identical across APIs (and .basis == KTX2 when both deblock the same way); decoded with the transcoder's
//   ASTC unpacker it's exactly the RGBA32 output of the same flags for passthroughs, and within a PSNR floor of it for re-encodes; every interior 4x4 block
//   whose RGBA32 pixels are all equal is a void extent block of that color (solid in, solid out); deblocking changes the output; the level 0 PSNR vs the
//   source image is at most 1 dB below BC7's (same flags); cDecodeFlagsHighQuality, cDecodeFlagsBC7ExactOpaqueAlpha, cDecodeFlagsNoFullETC2Encoder and
//   cDecodeFlagXUASTCLDRDisableFastBC7Transcoding change nothing; opaque files decode alpha 255.
// - astc4x4/<input>/lowlevel (.basis): basisu_lowlevel_xuastc_ldr_transcoder::transcode_image() and transcode_slice() (block_format::cASTC_LDR_4x4, a
//   padded pitch and a 32-byte stride) equal basisu_transcoder's level 0 output.
// - astc4x4/<input>/thread: with job pools of 2 and 8 threads, cDecodeFlagsAllowJobPool output == serial, every level, each deblocking flag set;
//   the threading inputs must queue tasks, exactly as many as the BC7 output of the same level and flags.
// - astc4x4/key_4x4/<kind>: the keyed 4x4 KTX2 twin: ASTC 4x4 with flags 0 is the passthrough (== its cDecodeFlagsNoDeblockFiltering output and == the
//   unkeyed twin's output, byte for byte), will_deblock() is false; with cDecodeFlagsForceDeblockFiltering it's a different (re-encoded) output.
// - astc4x4/mismatched_astc: other ASTC block sizes stay unsupported (6x6 -> 8x8: a caller error).
#include "api_test.h"
#include "../transcoder/basisu_transcoder_internal.h"
#include <map>
#include <math.h>

using namespace basist;

namespace at
{
#if BASISD_SUPPORT_XUASTC
	static const transcoder_texture_format ASTC4 = transcoder_texture_format::cTFASTC_LDR_4x4_RGBA;
	static const transcoder_texture_format A_RGBA32 = transcoder_texture_format::cTFRGBA32;
	static const uint32_t TOTAL_TFS = (uint32_t)transcoder_texture_format::cTFTotalTextureFormats;

	struct a4_input
	{
		input m_in;			// m_source: index into m_srcs
		bool m_opaque = false;
		bool m_srgb = false;	// sRGB: decode the ASTC output with the sRGB8 profile
	};

	static std::vector<a4_input> g_a4;
	static std::vector<basisu::image> g_a4_srcs;

	struct a4_recipe
	{
		uint32_t m_w, m_h, m_bw, m_bh;
		bool m_xuastc;
		const char* m_pShape;	// "mips", "cube", "array"
		bool m_opaque, m_key, m_thread, m_quick;
		bool m_srgb = false;
		uint32_t m_seed = 0;	// 0: the recipe's own (7000 + index * 8); else this seed (the keyed 4x4 twins reuse their unkeyed twin's image)
	};

	static uint32_t a4_rand(uint32_t& s)
	{
		s ^= s << 13;
		s ^= s >> 17;
		s ^= s << 5;
		return s;
	}

	static int a4_clamp(int v) { return (v < 0) ? 0 : ((v > 255) ? 255 : v); }

	// Gradients, mild noise, an alpha ramp (unless opaque), and two solid rectangles (one opaque, one half transparent), so some 4x4 blocks are solid.
	static basisu::image a4_make_image(uint32_t w, uint32_t h, uint32_t seed, bool opaque)
	{
		basisu::image img(w, h);
		uint32_t s = 0x6C078965u ^ (seed * 0x9E3779B9u);
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++)
			{
				const int n = (int)(a4_rand(s) % 13) - 6;
				const int r = (int)((x * 255) / basisu::maximum<uint32_t>(w - 1, 1));
				const int g = (int)((y * 255) / basisu::maximum<uint32_t>(h - 1, 1));
				const int b = 128 + (int)(64.0 * sin((double)(x + 2 * y) * 0.21));
				const int a = opaque ? 255 : (int)(96 + ((x + y) * 159) / basisu::maximum<uint32_t>(w + h - 2, 1));
				img(x, y).set(a4_clamp(r + n), a4_clamp(g - n), a4_clamp(b + n / 2), a4_clamp(a));
			}
		const uint32_t sw = basisu::minimum<uint32_t>(w / 2, 28), sh = basisu::minimum<uint32_t>(h / 2, 26);
		for (uint32_t y = 0; y < sh; y++)
			for (uint32_t x = 0; x < sw; x++)
			{
				img(x, y).set(200, 60, 30, 255);
				img(w - 1 - x, h - 1 - y).set(20, 140, 220, opaque ? 255 : 128);
			}
		return img;
	}

	static basis_tex_format a4_fmt(bool xuastc, uint32_t bw, uint32_t bh)
	{
		for (uint32_t f = 0; f < (uint32_t)basis_tex_format::cTotalFormats; f++)
		{
			const basis_tex_format b = (basis_tex_format)f;
			if (((xuastc) ? basis_tex_format_is_xuastc_ldr(b) : basis_tex_format_is_astc_ldr(b)) &&
				(basis_tex_format_get_block_width(b) == bw) && (basis_tex_format_get_block_height(b) == bh))
				return b;
		}
		return basis_tex_format::cETC1S;
	}

	static const uint32_t g_a4_sizes[14][2] = { { 4, 4 }, { 5, 4 }, { 5, 5 }, { 6, 5 }, { 6, 6 }, { 8, 5 }, { 8, 6 }, { 10, 5 }, { 10, 6 }, { 8, 8 },
		{ 10, 8 }, { 10, 10 }, { 12, 10 }, { 12, 12 } };

	static void a4_build_inputs()
	{
		if (g_a4.size())
			return;
		std::vector<a4_recipe> recipes;
		for (uint32_t k = 0; k < 2; k++)
			for (uint32_t i = 0; i < 14; i++)
				recipes.push_back({ 45, 29, g_a4_sizes[i][0], g_a4_sizes[i][1], k == 0, "mips", false, (i & 1) != 0, false, true });
		// The keyed 4x4 twins (the same images as recipes 0 and 14, the unkeyed 4x4 ones), and the sRGB files.
		for (uint32_t k = 0; k < 2; k++)
		{
			a4_recipe t = recipes[k * 14];
			t.m_key = true;
			t.m_seed = 7000 + k * 14 * 8;
			recipes.push_back(t);
		}
		recipes.push_back({ 45, 29, 6, 6, true, "mips", false, false, false, true, true });
		recipes.push_back({ 45, 29, 12, 12, true, "mips", false, true, false, true, true });
		recipes.push_back({ 45, 29, 5, 4, false, "mips", false, true, false, true, true });
		recipes.push_back({ 45, 29, 10, 10, false, "mips", false, false, false, true, true });
		// The threading input (quick and --full), then (--full) opaque files, a cubemap, a 2D array and more threading inputs.
		recipes.push_back({ 300, 200, 12, 12, true, "2d", false, true, true, true });
		recipes.push_back({ 61, 37, 6, 6, true, "mips", true, false, false, false });
		recipes.push_back({ 61, 37, 10, 8, false, "mips", true, true, false, false });
		recipes.push_back({ 61, 37, 4, 4, true, "mips", true, false, false, false });
		recipes.push_back({ 24, 24, 6, 6, true, "cube", false, true, false, false });
		recipes.push_back({ 33, 21, 10, 8, false, "array", false, false, false, false });
		recipes.push_back({ 300, 200, 6, 6, true, "2d", false, true, true, false });
		recipes.push_back({ 300, 200, 6, 6, false, "2d", false, true, true, false });

		basisu::job_pool jpool(4);
		for (uint32_t r = 0; r < recipes.size(); r++)
		{
			const a4_recipe& rc = recipes[r];
			if ((!rc.m_quick) && (!g_opts.full()))
				continue;
			const basis_tex_format fmt = a4_fmt(rc.m_xuastc, rc.m_bw, rc.m_bh);
			const bool cube = !strcmp(rc.m_pShape, "cube"), arr = !strcmp(rc.m_pShape, "array");
			const uint32_t total = cube ? 6 : (arr ? 3 : 1);

			basisu::basis_compressor_params params;
			params.set_format_mode_and_quality_effort(fmt, -1, 1);
			params.set_srgb_options(rc.m_srgb);
			params.m_status_output = false;
			params.m_create_ktx2_file = true;
			params.m_mip_gen = !strcmp(rc.m_pShape, "mips");
			params.m_tex_type = cube ? cBASISTexTypeCubemapArray : (arr ? cBASISTexType2DArray : cBASISTexType2D);
			// The key below 80 texels too (no SCD, so the content is the same as without the key); at >= 80 texels the default writes it.
			if ((rc.m_key) && (rc.m_bw * rc.m_bh < BASISU_DEBLOCKING_BLOCK_SIZE_THRESHOLD))
				params.m_xuastc_ldr_deblocking_mode = (int)basisu::xuastc_ldr_deblocking_mode::cNoSCDButEnableFilteringOnAllBlocks;
			if ((rc.m_thread) && (rc.m_xuastc))
				params.m_xuastc_ldr_force_stripes = 4;
			params.m_multithreading = true;
			params.m_pJob_pool = &jpool;
			for (uint32_t i = 0; i < total; i++)
				params.m_source_images.push_back(a4_make_image(rc.m_w, rc.m_h, (rc.m_seed ? rc.m_seed : (7000 + r * 8)) + i, rc.m_opaque));

			basisu::basis_compressor comp;
			if ((!comp.init(params)) || (comp.process() != basisu::basis_compressor::cECSuccess))
			{
				setup_fail("astc4x4: encoding recipe %u failed", r);
				continue;
			}

			g_a4_srcs.push_back(params.m_source_images[0]);
			char name[96];
			snprintf(name, sizeof(name), "a4_%s%ux%u_%s%s%s%s_%ux%u", rc.m_xuastc ? "xuastc" : "astc", rc.m_bw, rc.m_bh, rc.m_pShape, rc.m_opaque ? "_opaque" : "",
				rc.m_key ? "_key" : "", rc.m_srgb ? "_srgb" : "", rc.m_w, rc.m_h);

			a4_input a;
			a.m_opaque = rc.m_opaque;
			a.m_srgb = rc.m_srgb;
			a.m_in.m_content = name;
			a.m_in.m_fmt = fmt;
			a.m_in.m_thread_input = rc.m_thread;
			a.m_in.m_source = (int)g_a4_srcs.size() - 1;
			basist::ktx2_transcoder kt;
			a.m_in.m_deblock_key = kt.init(comp.get_output_ktx2_file().data(), comp.get_output_ktx2_file().size_u32()) && (kt.get_deblocking_filter_index() != 0);
			if (a.m_in.m_deblock_key != (rc.m_key || (rc.m_bw * rc.m_bh >= BASISU_DEBLOCKING_BLOCK_SIZE_THRESHOLD)))
				setup_fail("astc4x4: %s: DeblockFilterID is %s, expected the opposite", name, a.m_in.m_deblock_key ? "set" : "missing");

			a.m_in.m_name = std::string(name) + ".basis";
			a.m_in.m_kind = container::cBasis;
			a.m_in.m_data = comp.get_output_basis_file();
			g_a4.push_back(a);
			a.m_in.m_name = std::string(name) + ".ktx2";
			a.m_in.m_kind = container::cKTX2;
			a.m_in.m_data = comp.get_output_ktx2_file();
			g_a4.push_back(a);
		}
	}

	// This group's own model of the deblocking policy. files: the containers (.basis: basisu_transcoder::will_deblock(), KTX2: ktx2_transcoder::will_deblock()),
	// which follow the file's DeblockFilterID key with neither flag; !files: the container-less low level (basis_will_deblock()), block sizes >= 80 texels.
	static bool a4_model_deblock(const input& in, transcoder_texture_format fmt, uint32_t flags, bool files = true)
	{
		if (!basis_is_format_supported(fmt, in.m_fmt))
			return false;
		const uint32_t bw = basis_tex_format_get_block_width(in.m_fmt), bh = basis_tex_format_get_block_height(in.m_fmt);
		if ((basis_is_transcoder_texture_format_astc(fmt)) && (fmt != ASTC4))
			return false;	// the native ASTC NxN passthrough
		if (flags & cDecodeFlagsNoDeblockFiltering)
			return false;
		if (flags & cDecodeFlagsForceDeblockFiltering)
			return true;
		if (files)
			return (in.m_deblock_key) && (!((bw == 4) && (bh == 4) && (fmt == ASTC4)));
		return bw * bh >= BASISU_DEBLOCKING_BLOCK_SIZE_THRESHOLD;
	}

	static bool a4_is_4x4(const input& in) { return (basis_tex_format_get_block_width(in.m_fmt) == 4) && (basis_tex_format_get_block_height(in.m_fmt) == 4); }

	// Decodes ASTC 4x4 blocks (w x h image, tight) with the transcoder's ASTC unpacker (linear inputs: LDR8; sRGB inputs: the sRGB8 profile, like the transcoder's own decode). Also returns the solid (void extent) flags.
	static bool a4_decode(const bytes& blocks, uint32_t w, uint32_t h, basisu::image& img, bool srgb, std::vector<uint8_t>* pSolid = nullptr, std::vector<basisu::color_rgba>* pSolid_colors = nullptr)
	{
		const uint32_t bx = (w + 3) / 4, by = (h + 3) / 4;
		if (blocks.size() != (size_t)bx * by * 16)
			return false;
		img.resize(w, h);
		if (pSolid)
		{
			pSolid->assign((size_t)bx * by, 0);
			pSolid_colors->assign((size_t)bx * by, basisu::color_rgba(0, 0, 0, 0));
		}
		for (uint32_t y = 0; y < by; y++)
			for (uint32_t x = 0; x < bx; x++)
			{
				astc_helpers::log_astc_block lb;
				basisu::color_rgba px[16];
				if ((!astc_helpers::unpack_block(&blocks[(y * bx + x) * 16], lb, 4, 4)) || (!astc_helpers::decode_block(lb, px, 4, 4, srgb ? astc_helpers::cDecodeModeSRGB8 : astc_helpers::cDecodeModeLDR8)))
					return false;
				if (pSolid)
				{
					(*pSolid)[y * bx + x] = lb.m_solid_color_flag_ldr ? 1 : 0;
					(*pSolid_colors)[y * bx + x] = px[0];
				}
				for (uint32_t yy = 0; yy < 4; yy++)
					for (uint32_t xx = 0; xx < 4; xx++)
						if ((x * 4 + xx < w) && (y * 4 + yy < h))
							img(x * 4 + xx, y * 4 + yy) = px[yy * 4 + xx];
			}
		return true;
	}

	static double a4_psnr(const basisu::image& a, const basisu::image& b, uint32_t chans)
	{
		double sse = 0;
		for (uint32_t y = 0; y < a.get_height(); y++)
			for (uint32_t x = 0; x < a.get_width(); x++)
				for (uint32_t c = 0; c < chans; c++)
				{
					const double d = (double)a(x, y)[c] - (double)b(x, y)[c];
					sse += d * d;
				}
		if (sse == 0)
			return 99.0;
		return 10.0 * log10(255.0 * 255.0 / (sse / ((double)a.get_total_pixels() * chans)));
	}

	static bool a4_rgba32_image(const bytes& px, uint32_t w, uint32_t h, basisu::image& img)
	{
		if (px.size() != (size_t)w * h * 4)
			return false;
		img.resize(w, h);
		memcpy(img.get_ptr(), px.data(), px.size());
		return true;
	}

	// The re-encode floors of ASTC 4x4 decoded vs. the RGBA32 output of the same flags (measured with gcc x64 Release, -v prints them): level 0 at least
	// A4_REENCODE_FLOOR_DB (measured min 35.5 dB on these busy 45x29 images, ~44 dB at 300x200), and every level at most A4_BC7_GAP_DB below the BC7
	// re-encode of the same pixels (measured gaps: mean 1.1-1.5 dB, max 2.4 dB at 22x14+, 5.5 dB at 11x7, 3.9 dB at 300x200; vs. the source image
	// the level 0 gap is at most 0.9 dB, checked against 1 dB below). Levels smaller than 8x8 (1-2 blocks) aren't compared with BC7: one block decides,
	// and the gap measured up to 12 dB there (31.9 vs 38.8 dB, 38.3 vs 50.5 dB).
	static const double A4_REENCODE_FLOOR_DB = 32.0;
	static const double A4_BC7_GAP_DB = 6.0;

	struct a4_stats { double m_min_reencode_db = 99.0, m_max_bc7_gap_db = -99.0, m_max_bc7_ref_gap_db = -99.0; uint32_t m_solid_blocks = 0, m_reencodes = 0, m_passthroughs = 0; };
	static a4_stats g_a4_stats;

	static void a4_queries(const a4_input& a)
	{
		const input& in = a.m_in;
		if (!case_begin("astc4x4/%s/queries", in.m_name.c_str()))
			return;
		opened o(in);
		if (!o.ok())
		{
			case_fail("open failed");
			case_end();
			return;
		}
		if ((!basis_is_format_supported(ASTC4, in.m_fmt)) || (!bt_basis_is_format_supported((uint32_t)ASTC4, (uint32_t)in.m_fmt)))
			case_fail("ASTC LDR 4x4 isn't reported supported");
		static const uint32_t s_flags[] = { 0, cDecodeFlagsForceDeblockFiltering, cDecodeFlagsNoDeblockFiltering, cDecodeFlagsForceDeblockFiltering | cDecodeFlagsNoDeblockFiltering,
			cDecodeFlagsHighQuality, cDecodeFlagsAllowJobPool | cDecodeFlagsForceDeblockFiltering };
		for (uint32_t f = 0; f < TOTAL_TFS; f++)
		{
			const transcoder_texture_format fmt = (transcoder_texture_format)f;
			// The other ASTC LDR sizes: unsupported (only the native one and 4x4).
			const bool astc_ldr = basis_is_transcoder_texture_format_astc(fmt) && (!basis_transcoder_format_is_hdr(fmt));
			const bool native = (basis_get_block_width(fmt) == basis_tex_format_get_block_width(in.m_fmt)) && (basis_get_block_height(fmt) == basis_tex_format_get_block_height(in.m_fmt));
			if ((astc_ldr) && (basis_is_format_supported(fmt, in.m_fmt) != ((fmt == ASTC4) || (native))))
				case_fail("basis_is_format_supported(%s) is wrong", fmt_name(fmt));
			for (uint32_t flags : s_flags)
			{
				const bool expect = a4_model_deblock(in, fmt, flags);
				const bool basis_answer = basis_will_deblock(fmt, in.m_fmt, flags);
				if (basis_answer != (bt_basis_will_deblock(f, (uint32_t)in.m_fmt, flags) != 0))
					case_fail("bt_basis_will_deblock(%s, flags %u) disagrees with basis_will_deblock()", fmt_name(fmt), flags);
				if (basis_answer != a4_model_deblock(in, fmt, flags, false))
					case_fail("basis_will_deblock(%s, flags %u) returned %d, expected the low-level policy's %d", fmt_name(fmt), flags, basis_answer, !basis_answer);
				if (in.m_kind == container::cKTX2)
				{
					const bool expect_sup = basis_is_format_supported(fmt, in.m_fmt) && (!pvrtc1_npot(fmt, in.m_fmt, o.m_ktx2.get_width(), o.m_ktx2.get_height()));
					if (o.m_ktx2.is_transcode_format_supported(fmt) != expect_sup)
						case_fail("ktx2_transcoder::is_transcode_format_supported(%s) returned %d, expected %d", fmt_name(fmt), o.m_ktx2.is_transcode_format_supported(fmt), expect_sup);
					const bool expect_ktx2 = expect && expect_sup;
					const bool k = o.m_ktx2.will_deblock(fmt, flags);
					if (k != expect_ktx2)
						case_fail("ktx2_transcoder::will_deblock(%s, flags %u) returned %d, expected %d", fmt_name(fmt), flags, k, expect_ktx2);
					if (k != (bt_ktx2_will_deblock(o.m_capi, f, flags) != 0))
						case_fail("bt_ktx2_will_deblock(%s, flags %u) disagrees with ktx2_transcoder::will_deblock()", fmt_name(fmt), flags);
				}
				else
				{
					const bool b = o.m_basis.will_deblock(in.m_data.data(), in.m_data.size_u32(), fmt, flags);
					if (b != expect)
						case_fail("basisu_transcoder::will_deblock(%s, flags %u) returned %d, expected %d", fmt_name(fmt), flags, b, expect);
				}
			}
		}
		case_end();
	}

	// "<content>/<flag set>" -> level 0 outputs of the first container seen, with whether it deblocked.
	struct a4_ref { bytes m_out; bool m_deblocked; };
	static std::map<std::string, a4_ref> g_a4_refs;

	static void a4_transcodes(const a4_input& a, const char* pFlag_name, uint32_t flags)
	{
		const input& in = a.m_in;
		if (!case_begin("astc4x4/%s/%s", in.m_name.c_str(), pFlag_name))
			return;
		opened o(in);
		if (!o.ok())
		{
			case_fail("open failed");
			case_end();
			return;
		}
		const bool deblock = a4_model_deblock(in, ASTC4, flags);
		const bool passthrough = a4_is_4x4(in) && (!deblock);
		bytes level0_out;
		for (uint32_t level = 0; level < o.levels(); level++)
			for (uint32_t layer = 0; layer < o.layers(); layer++)
				for (uint32_t face = 0; face < o.faces(); face++)
				{
					uint32_t w = 0, h = 0;
					if (!o.dims(level, layer, face, w, h))
					{
						case_fail("dims failed");
						continue;
					}
					xcode x;
					x.m_level = level;
					x.m_layer = layer;
					x.m_face = face;
					x.m_fmt = ASTC4;
					x.m_flags = flags;
					bytes first;
					for (api ap : o.apis())
					{
						bytes out, out2;
						if ((!run(o, ap, x, out_units(ASTC4, w, h), out, 0xCD)) || (!run(o, ap, x, out_units(ASTC4, w, h), out2, 0x32)))
						{
							case_fail("%s level %u layer %u face %u: the transcode failed", api_name(ap), level, layer, face);
							continue;
						}
						expect_all_written(api_name(ap), out, out2, out.size());
						if (!first.size())
							first = out;
						else if (!same(first, out))
							case_fail("%s level %u layer %u face %u: output differs from %s's", api_name(ap), level, layer, face, api_name(o.apis()[0]));
					}
					if (!first.size())
						continue;
					if ((!level) && (!layer) && (!face))
						level0_out = first;

					// The reference: RGBA32 with the same flags (the decoded, and if deblocking deblocked, pixels).
					// (RGBA32 with the ASTC transcode's resolved deblocking: for a keyed 4x4 KTX2 file RGBA32 deblocks by default, its ASTC 4x4 passthrough doesn't.)
					xcode xr = x;
					xr.m_fmt = A_RGBA32;
					xr.m_flags = deblock ? ((flags & ~(uint32_t)cDecodeFlagsNoDeblockFiltering) | cDecodeFlagsForceDeblockFiltering) :
						((flags & ~(uint32_t)cDecodeFlagsForceDeblockFiltering) | cDecodeFlagsNoDeblockFiltering);
					bytes ref_px;
					basisu::image ref, dec;
					std::vector<uint8_t> solid;
					std::vector<basisu::color_rgba> solid_colors;
					if ((!run(o, o.apis()[0], xr, out_units(A_RGBA32, w, h), ref_px)) || (!a4_rgba32_image(ref_px, w, h, ref)))
					{
						case_fail("level %u layer %u face %u: the RGBA32 reference transcode failed", level, layer, face);
						continue;
					}
					if (!a4_decode(first, w, h, dec, a.m_srgb, &solid, &solid_colors))
					{
						case_fail("level %u layer %u face %u: the ASTC 4x4 output doesn't decode", level, layer, face);
						continue;
					}
					const double db = a4_psnr(dec, ref, 4);
					if (passthrough)
					{
						g_a4_stats.m_passthroughs++;
						if (db != 99.0)
							case_fail("level %u layer %u face %u: the passthrough doesn't decode to exactly the RGBA32 output (%.2f dB)", level, layer, face, db);
					}
					else
					{
						// The re-encode error: vs. the same pixels' BC7 re-encode (the same flags), and an absolute floor at level 0 (small mips of this busy
						// content re-encode worse, in BC7 too).
						g_a4_stats.m_reencodes++;
						xcode xb = x;
						xb.m_fmt = transcoder_texture_format::cTFBC7_RGBA;
						xb.m_flags = xr.m_flags;
						bytes bc7;
						basisu::image bc7_img;
						basisu::gpu_image gi(basisu::texture_format::cBC7, w, h);
						double bc7_db = 0;
						if ((!run(o, o.apis()[0], xb, out_units(xb.m_fmt, w, h), bc7)) || (bc7.size() != gi.get_size_in_bytes()))
							case_fail("level %u layer %u face %u: the BC7 transcode failed", level, layer, face);
						else
						{
							memcpy(gi.get_ptr(), bc7.data(), bc7.size());
							if (!gi.unpack(bc7_img, false))
								case_fail("decoding the BC7 output failed");
							bc7_img.crop(w, h);
							bc7_db = a4_psnr(bc7_img, ref, 4);
						}
						if (!level)
							g_a4_stats.m_min_reencode_db = basisu::minimum(g_a4_stats.m_min_reencode_db, db);
						g_a4_stats.m_max_bc7_ref_gap_db = basisu::maximum(g_a4_stats.m_max_bc7_ref_gap_db, bc7_db - db);
						vlog("  level %u layer %u face %u %ux%u: re-encode %.2f dB vs RGBA32 (BC7 %.2f dB)\n", level, layer, face, w, h, db, bc7_db);
						if ((!level) && (db < A4_REENCODE_FLOOR_DB))
							case_fail("level %u layer %u face %u: the re-encode is %.2f dB vs the RGBA32 output (floor %.0f dB)", level, layer, face, db, A4_REENCODE_FLOOR_DB);
						if ((w >= 8) && (h >= 8) && (db < bc7_db - A4_BC7_GAP_DB))
							case_fail("level %u layer %u face %u: the re-encode is %.2f dB vs the RGBA32 output, BC7's %.2f dB", level, layer, face, db, bc7_db);
					}
					// Solid in, solid out: interior 4x4 blocks whose pixels are all equal must be void extent blocks of that exact color.
					for (uint32_t by = 0; by < h / 4; by++)
						for (uint32_t bx = 0; bx < w / 4; bx++)
						{
							const basisu::color_rgba c = ref(bx * 4, by * 4);
							bool all = true;
							for (uint32_t i = 0; (all) && (i < 16); i++)
								all = (ref(bx * 4 + (i & 3), by * 4 + (i >> 2)) == c);
							if (!all)
								continue;
							g_a4_stats.m_solid_blocks++;
							const uint32_t bi = by * ((w + 3) / 4) + bx;
							if ((!solid[bi]) || (!(solid_colors[bi] == c)))
							{
								case_fail("level %u layer %u face %u: solid block (%u, %u) isn't a solid (void extent) block of its color", level, layer, face, bx, by);
								by = h;
								break;
							}
						}
					// Opaque files must decode opaque.
					if (a.m_opaque)
					{
						bool opaque = true;
						for (uint32_t y = 0; y < h; y++)
							for (uint32_t xx = 0; xx < w; xx++)
								opaque = opaque && (dec(xx, y).a == 255);
						if (!opaque)
							case_fail("level %u layer %u face %u: an opaque file's ASTC 4x4 output decodes alpha != 255", level, layer, face);
					}
				}

		uint32_t w = 0, h = 0;
		o.dims(0, 0, 0, w, h);
		if (level0_out.size())
		{
			// Flags that must not change this output: HQ (always cPackBC7FlagDefault), BC7 exact opaque alpha (BC7 only), no full ETC2, no fast BC7.
			static const uint32_t s_extra[] = { cDecodeFlagsHighQuality, cDecodeFlagsBC7ExactOpaqueAlpha, cDecodeFlagsNoFullETC2Encoder, cDecodeFlagXUASTCLDRDisableFastBC7Transcoding };
			for (uint32_t extra : s_extra)
			{
				xcode x;
				x.m_fmt = ASTC4;
				x.m_flags = flags | extra;
				bytes out;
				if ((!run(o, o.apis()[0], x, out_units(ASTC4, w, h), out)) || (!same(out, level0_out)))
					case_fail("decode flag %u changed the ASTC 4x4 output (or failed)", extra);
			}

			// Deblocking must change the output (vs. the same transcode with cDecodeFlagsNoDeblockFiltering).
			if (deblock)
			{
				xcode x;
				x.m_fmt = ASTC4;
				x.m_flags = (flags & ~(uint32_t)cDecodeFlagsForceDeblockFiltering) | cDecodeFlagsNoDeblockFiltering;
				bytes out;
				if ((!run(o, o.apis()[0], x, out_units(ASTC4, w, h), out)) || (same(out, level0_out)))
					case_fail("deblocking didn't change the ASTC 4x4 output (or the no-deblocking transcode failed)");
			}

			// Not much worse than BC7 of the same flags vs. the source image (re-encodes; 4x4 passthroughs are better than any re-encode).
			if ((!passthrough) && (in.m_source >= 0) && (!o.m_in.m_video))
			{
				const basisu::image& src = g_a4_srcs[in.m_source];
				xcode x;
				x.m_fmt = transcoder_texture_format::cTFBC7_RGBA;
				x.m_flags = flags;
				bytes bc7;
				basisu::image bc7_img, astc_img;
				basisu::gpu_image gi(basisu::texture_format::cBC7, w, h);
				if ((!run(o, o.apis()[0], x, out_units(x.m_fmt, w, h), bc7)) || (bc7.size() != gi.get_size_in_bytes()))
					case_fail("the BC7 transcode failed");
				else
				{
					memcpy(gi.get_ptr(), bc7.data(), bc7.size());
					if ((!gi.unpack(bc7_img, false)) || (!a4_decode(level0_out, w, h, astc_img, a.m_srgb)))
						case_fail("decoding the BC7 or ASTC output failed");
					else
					{
						bc7_img.crop(w, h);
						const double astc_db = a4_psnr(astc_img, src, 4), bc7_db = a4_psnr(bc7_img, src, 4);
						g_a4_stats.m_max_bc7_gap_db = basisu::maximum(g_a4_stats.m_max_bc7_gap_db, bc7_db - astc_db);
						vlog("  level 0 vs source: ASTC 4x4 %.2f dB, BC7 %.2f dB\n", astc_db, bc7_db);
						if (astc_db < bc7_db - 1.0)
							case_fail("ASTC 4x4 is %.2f dB vs the source, more than 1 dB below BC7's %.2f dB", astc_db, bc7_db);
					}
				}
			}

			// .basis and KTX2 (one encode, the same DeblockFilterID key) must deblock the same way and match.
			const std::string key = in.m_content + "/" + pFlag_name;
			auto it = g_a4_refs.find(key);
			if (it == g_a4_refs.end())
				g_a4_refs[key] = { level0_out, deblock };
			else if ((it->second.m_deblocked != deblock) || (!same(it->second.m_out, level0_out)))
				case_fail(".basis and KTX2 outputs differ (the first container's output %sdeblocked, this one %sdeblocked)", it->second.m_deblocked ? "" : "not ", deblock ? "" : "not ");
		}
		case_end();
	}

	// .basis: the low-level transcoder (transcode_image() and transcode_slice() with a padded layout) must equal basisu_transcoder's output.
	static void a4_lowlevel(const a4_input& a)
	{
		const input& in = a.m_in;
		if ((in.m_kind != container::cBasis) || (!case_begin("astc4x4/%s/lowlevel", in.m_name.c_str())))
			return;
		opened o(in);
		const uint8_t* p = in.m_data.data();
		const basis_file_header& hdr = *reinterpret_cast<const basis_file_header*>(p);
		const basis_slice_desc* pSlices = reinterpret_cast<const basis_slice_desc*>(p + hdr.m_slice_desc_file_ofs);
		uint32_t si = 0;
		while ((si < hdr.m_total_slices) && ((pSlices[si].m_image_index != 0) || (pSlices[si].m_level_index != 0)))
			si++;
		if ((!o.ok()) || (si >= hdr.m_total_slices))
		{
			case_fail("open failed, or no level 0 slice");
			case_end();
			return;
		}
		const basis_slice_desc& s = pSlices[si];
		const bool srgb = (hdr.m_flags & cBASISHeaderFlagSRGB) != 0, alpha = (hdr.m_flags & cBASISHeaderFlagHasAlphaSlices) != 0;
		const uint32_t w = s.m_orig_width, h = s.m_orig_height, dbx = (w + 3) / 4, dby = (h + 3) / 4;
		bytes ref_def, ref_force, ref_no;
		auto run_ref = [&](uint32_t f, bytes& dst) -> bool {
			xcode x;
			x.m_fmt = ASTC4;
			x.m_flags = f;
			if (!run(o, api::cBasis, x, out_units(ASTC4, w, h), dst))
			{
				case_fail("basisu_transcoder failed (flags %u)", f);
				return false;
			}
			return true;
		};
		const bool ok_def = run_ref(0, ref_def);
		const bool ok_force = run_ref(cDecodeFlagsForceDeblockFiltering, ref_force);
		const bool ok_no = run_ref(cDecodeFlagsNoDeblockFiltering, ref_no);
		auto check_ll = [&](uint32_t ll_flags, const bytes& ref, const char* pTag) {
			basisu_lowlevel_xuastc_ldr_transcoder ll;
			guarded g;
			g.init(ref.size(), 0xCD);
			if ((!ll.transcode_image(in.m_fmt, srgb, ASTC4, g.data(), dbx * dby, p, in.m_data.size_u32(), s.m_num_blocks_x, s.m_num_blocks_y, w, h, 0,
				s.m_file_ofs, s.m_file_size, ll_flags, alpha)) || (!g.guard_ok()) || (!same(g.payload(), ref)))
				case_fail("transcode_image() differs from basisu_transcoder (%s, flags %u)", pTag, ll_flags);

			// transcode_slice(): pitch dbx + 3 blocks, stride 32 bytes (each block at the start of its 32 byte slot; all padding must remain 0x5A).
			const uint32_t pitch = dbx + 3, stride = 32;
			guarded g2;
			g2.init((size_t)pitch * dby * stride, 0x5A);
			if (!ll.transcode_slice(in.m_fmt, srgb, g2.data(), s.m_num_blocks_x, s.m_num_blocks_y, p + s.m_file_ofs, s.m_file_size, block_format::cASTC_LDR_4x4,
				stride, false, alpha, w, h, pitch, nullptr, 0, -1, -1, ll_flags))
				case_fail("transcode_slice() failed (%s, flags %u)", pTag, ll_flags);
			else
			{
				bool ok = g2.guard_ok(), pad_ok = true;
				for (uint32_t y = 0; (ok && pad_ok) && (y < dby); y++)
					for (uint32_t xx = 0; (ok && pad_ok) && (xx < pitch); xx++)
					{
						const uint8_t* pSlot = g2.data() + ((size_t)y * pitch + xx) * stride;
						if (xx < dbx)
							ok = !memcmp(pSlot, &ref[((size_t)y * dbx + xx) * 16], 16);
						for (uint32_t k = (xx < dbx) ? 16 : 0; pad_ok && (k < stride); k++)
							pad_ok = (pSlot[k] == 0x5A);
					}
				if (!ok)
					case_fail("transcode_slice() with pitch %u and stride %u differs from basisu_transcoder (%s, flags %u)", pitch, stride, pTag, ll_flags);
				else if (!pad_ok)
					case_fail("transcode_slice() with pitch %u and stride %u clobbered 0x5A padding (%s, flags %u)", pitch, stride, pTag, ll_flags);
			}
		};
		if (ok_force)
			check_ll(cDecodeFlagsForceDeblockFiltering, ref_force, "force");
		if (ok_no)
			check_ll(cDecodeFlagsNoDeblockFiltering, ref_no, "no");
		if (ok_def)
		{
			// The low level has no container key: give it the flag basisu_transcoder resolved from DeblockFilterID.
			const uint32_t resolved = a4_model_deblock(in, ASTC4, 0) ? (uint32_t)cDecodeFlagsForceDeblockFiltering : (uint32_t)cDecodeFlagsNoDeblockFiltering;
			check_ll(resolved, ref_def, "key_resolved");
		}
		// Direct low-level flags == 0: follows the container-less block-size default (bw * bh >= BASISU_DEBLOCKING_BLOCK_SIZE_THRESHOLD).
		const bool ll_def_deblock = a4_model_deblock(in, ASTC4, 0, false);
		if (ll_def_deblock ? ok_force : ok_no)
			check_ll(0, ll_def_deblock ? ref_force : ref_no, "ll_default_flags0");
		case_end();
	}

	static void a4_threading(const a4_input& a, counting_pool& pool2, counting_pool& pool8)
	{
		const input& in = a.m_in;
		if ((!g_opts.full()) && (!in.m_thread_input) && (strncmp(in.m_name.c_str(), "a4_xuastc", 9) || (in.m_kind != container::cKTX2)))
			return;
		if (!case_begin("astc4x4/%s/thread", in.m_name.c_str()))
			return;
		opened o(in);
		if ((!o.ok()) || (!o.apis().size()))
		{
			case_fail("open failed");
			case_end();
			return;
		}
		static const uint32_t s_flags[] = { 0, cDecodeFlagsForceDeblockFiltering, cDecodeFlagsNoDeblockFiltering };
		for (counting_pool* pPool : { &pool2, &pool8 })
		{
			basisu::transcoder_job_pool_scope scope(pPool);
			for (uint32_t flags : s_flags)
				for (uint32_t level = 0; level < o.levels(); level++)
					for (uint32_t layer = 0; layer < o.layers(); layer++)
						for (uint32_t face = 0; face < o.faces(); face++)
						{
							uint32_t w = 0, h = 0;
							if (!o.dims(level, layer, face, w, h))
							{
								case_fail("level %u layer %u face %u: dims failed", level, layer, face);
								continue;
							}
							xcode x;
							x.m_level = level;
							x.m_layer = layer;
							x.m_face = face;
							x.m_fmt = ASTC4;
							x.m_flags = flags;
							bytes serial, threaded, bc7;
							const bool ok_s = run(o, o.apis()[0], x, out_units(ASTC4, w, h), serial, 0xCD);
							x.m_flags = flags | cDecodeFlagsAllowJobPool;
							const uint64_t before = pPool->m_tasks;
							const bool ok_t = run(o, o.apis()[0], x, out_units(ASTC4, w, h), threaded, 0x5A);
							const uint64_t astc_tasks = pPool->m_tasks - before;
							if ((!ok_s) || (!ok_t) || (!same(serial, threaded)))
								case_fail("level %u layer %u face %u flags %u: threaded output differs from serial (or failed)", level, layer, face, flags);
							// The same tasks as the BC7 output of the same level and flags (the shared decode/deblock/encode banding).
							x.m_fmt = transcoder_texture_format::cTFBC7_RGBA;
							const uint64_t before_bc7 = pPool->m_tasks;
							if (!run(o, o.apis()[0], x, out_units(x.m_fmt, w, h), bc7, 0x5A))
								case_fail("the threaded BC7 transcode failed");
							const uint64_t bc7_tasks = pPool->m_tasks - before_bc7;
							const bool passthrough = a4_is_4x4(in) && (!a4_model_deblock(in, ASTC4, flags));
							vlog("  %u threads level %u flags %u: ASTC 4x4 %u tasks, BC7 %u tasks\n", pPool == &pool2 ? 2 : 8, level, flags, (uint32_t)astc_tasks, (uint32_t)bc7_tasks);
							if ((!passthrough) && (astc_tasks != bc7_tasks))
								case_fail("level %u flags %u: ASTC 4x4 queued %u tasks, BC7 %u", level, flags, (uint32_t)astc_tasks, (uint32_t)bc7_tasks);
							if ((in.m_thread_input) && (!level) && (!astc_tasks))
								case_fail("flags %u: the threading input queued no tasks", flags);
						}
		}
		case_end();
	}

	void check_astc4x4()
	{
		if (!group_enabled("astc4x4"))
			return;
		a4_build_inputs();

		basisu::job_pool jp2(2), jp8(8);
		counting_pool pool2(jp2), pool8(jp8);
		g_a4_refs.clear();
		g_a4_stats = a4_stats();

		for (const a4_input& a : g_a4)
		{
			a4_queries(a);
			a4_transcodes(a, "default", 0);
			a4_transcodes(a, "force", cDecodeFlagsForceDeblockFiltering);
			a4_transcodes(a, "no", cDecodeFlagsNoDeblockFiltering);
			a4_lowlevel(a);
			a4_threading(a, pool2, pool8);
		}

		// The keyed 4x4 twins (.basis and KTX2): the DeblockFilterID key alone never re-encodes a 4x4 file's native ASTC 4x4 output
		// (resolve_deblock_flags_from_key()).
		for (const a4_input& keyed : g_a4)
		{
			const input& kin = keyed.m_in;
			if ((!a4_is_4x4(kin)) || (!kin.m_deblock_key) || (keyed.m_srgb) || (keyed.m_opaque))
				continue;
			const bool is_ktx2 = (kin.m_kind == container::cKTX2);
			const api ap = is_ktx2 ? api::cKTX2 : api::cBasis;
			if (!case_begin("astc4x4/key_4x4/%s%s", basis_tex_format_is_xuastc_ldr(kin.m_fmt) ? "xuastc" : "astc", is_ktx2 ? "" : "_basis"))
				continue;
			const a4_input* pTwin = nullptr;
			for (const a4_input& u : g_a4)
				if ((u.m_in.m_kind == kin.m_kind) && (u.m_in.m_fmt == kin.m_fmt) && (!u.m_in.m_deblock_key) && (!u.m_srgb) && (!u.m_opaque) &&
					(u.m_in.m_content == std::string(kin.m_content).replace(kin.m_content.find("_key"), 4, "")))
					pTwin = &u;
			opened o(kin);
			if ((!pTwin) || (!o.ok()))
			{
				case_fail("no unkeyed twin, or open failed");
				case_end();
				continue;
			}
			opened ot(pTwin->m_in);
			const uint8_t* pK = kin.m_data.data();
			const uint32_t k_size = kin.m_data.size_u32();
			if (is_ktx2 ? ((o.m_ktx2.will_deblock(ASTC4, 0)) || (!o.m_ktx2.will_deblock(ASTC4, cDecodeFlagsForceDeblockFiltering)) || (bt_ktx2_will_deblock(o.m_capi, (uint32_t)ASTC4, 0))) :
				((o.m_basis.will_deblock(pK, k_size, ASTC4, 0)) || (!o.m_basis.will_deblock(pK, k_size, ASTC4, cDecodeFlagsForceDeblockFiltering))))
				case_fail("will_deblock(ASTC 4x4) of the keyed 4x4 file is wrong (expected false, true with force)");
			if (!(is_ktx2 ? o.m_ktx2.will_deblock(transcoder_texture_format::cTFBC7_RGBA, 0) : o.m_basis.will_deblock(pK, k_size, transcoder_texture_format::cTFBC7_RGBA, 0)))
				case_fail("the key doesn't deblock BC7 output (expected it to)");
			for (uint32_t level = 0; level < o.levels(); level++)
			{
				uint32_t w = 0, h = 0;
				o.dims(level, 0, 0, w, h);
				xcode x;
				x.m_level = level;
				x.m_fmt = ASTC4;
				bytes def, no, force, twin;
				x.m_flags = 0;
				const bool ok0 = run(o, ap, x, out_units(ASTC4, w, h), def) && ((!is_ktx2) || (run(o, api::cCAPI, x, out_units(ASTC4, w, h), twin) && same(def, twin))) &&
					run(ot, ap, x, out_units(ASTC4, w, h), twin);
				x.m_flags = cDecodeFlagsNoDeblockFiltering;
				const bool ok1 = run(o, ap, x, out_units(ASTC4, w, h), no);
				x.m_flags = cDecodeFlagsForceDeblockFiltering;
				const bool ok2 = run(o, ap, x, out_units(ASTC4, w, h), force);
				if ((!ok0) || (!ok1) || (!ok2))
					case_fail("level %u: a transcode failed (or the C API differs)", level);
				else if ((!same(def, no)) || (!same(def, twin)))
					case_fail("level %u: the keyed 4x4 file's default ASTC 4x4 output isn't the passthrough (its no-deblocking output / the unkeyed twin's)", level);
				else if ((w >= 4) && (h >= 4) && (same(def, force)))
					case_fail("level %u: forced deblocking didn't change the keyed 4x4 file's ASTC 4x4 output", level);
			}
			case_end();
		}

		// Other ASTC block sizes stay unsupported: XUASTC 6x6 -> ASTC 8x8 is a caller error.
		for (const a4_input& a : g_a4)
		{
			if ((a.m_in.m_fmt != basis_tex_format::cXUASTC_LDR_6x6) || (a.m_in.m_kind != container::cKTX2) || (!case_begin("astc4x4/mismatched_astc")))
				continue;
			opened o(a.m_in);
			uint32_t w = 0, h = 0;
			if ((!o.ok()) || (!o.dims(0, 0, 0, w, h)))
			{
				case_fail("open failed");
				case_end();
				break;
			}
			const transcoder_texture_format fmt8 = transcoder_texture_format::cTFASTC_LDR_8x8_RGBA;
			if (basis_is_format_supported(fmt8, a.m_in.m_fmt))
				case_fail("ASTC 8x8 from XUASTC 6x6 is reported supported");
			xcode x;
			x.m_fmt = fmt8;
			bytes out;
			if (run(o, api::cKTX2, x, out_units(fmt8, w, h), out))
				case_fail("ASTC 8x8 from XUASTC 6x6 succeeded");
			expect_caller_error("basisu_transcoder.cpp", "transcode_slice");
			case_end();
			break;
		}

		if (!g_opts.m_list)
			printf("ASTC4X4 re-encodes=%u (level 0 min %.2f dB vs RGBA32, max BC7-ASTC gap %.2f dB), passthroughs=%u, solid blocks=%u, level 0 vs source: max BC7-ASTC gap %.2f dB\n",
				g_a4_stats.m_reencodes, g_a4_stats.m_min_reencode_db, g_a4_stats.m_max_bc7_ref_gap_db, g_a4_stats.m_passthroughs, g_a4_stats.m_solid_blocks, g_a4_stats.m_max_bc7_gap_db);
	}
#else
	void check_astc4x4()
	{
		// XUASTC/ASTC LDR is compiled out: ASTC LDR 4x4 must be unsupported from them.
		if (case_begin("astc4x4/compiled_out"))
		{
			if (basis_is_format_supported(transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, basis_tex_format::cXUASTC_LDR_12x12) ||
				basis_will_deblock(transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, basis_tex_format::cXUASTC_LDR_12x12, cDecodeFlagsForceDeblockFiltering))
				case_fail("XUASTC LDR is compiled out, but ASTC LDR 4x4 is reported supported");
			case_end();
		}
	}
#endif
} // namespace at
