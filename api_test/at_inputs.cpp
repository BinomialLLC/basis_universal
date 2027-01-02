// File: at_inputs.cpp - basisu_api_test inputs: small procedural images, encoded in-process to .basis + KTX2 (one compressor run gives both,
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

// so they hold the same content), plus DDS files made from some of the KTX2 files with basisu::transcode_ktx2_to_dds().
#include "api_test.h"

using namespace basisu;

namespace at
{
	std::vector<input> g_inputs, g_ll_inputs, g_ext_inputs;
	std::vector<source_image> g_sources;

	enum class shape { c2D, cMips, cCube, cVideo, cArray };

	struct recipe
	{
		const char* m_name;
		basis_tex_format m_fmt;
		uint32_t m_w, m_h;
		shape m_shape;
		bool m_zstd;
		bool m_full_only;		// --full only
		bool m_thread_input;	// big enough to be transcoded multithreaded (see transcoder_job_pool in basisu_transcoder.h)
		const char* m_dds_fmt;	// if not nullptr: also make a DDS file from the KTX2, in this format ("bc7", "bc1", "bc6h", "rgba32")
	};

	// Sizes include non-power of 2 and 1x1. The threading inputs: UASTC LDR needs 2 bands of 2048 blocks (256x256), plain ASTC LDR 2 bands of
	// 512 source blocks (200x200 at 6x6 is 34x34 blocks), XUASTC 256x256 has striped levels, UASTC HDR 4x4 2 bands of 2048 blocks and ASTC HDR 6x6 2 bands
	// of 512 source blocks (hdr_bands() in api_test.h).
	static const recipe g_recipes[] =
	{
		{ "etc1s_mips_64x64",		basis_tex_format::cETC1S,			64, 64,		shape::cMips,	false, false, false, "bc1" },
		{ "etc1s_61x37",			basis_tex_format::cETC1S,			61, 37,		shape::c2D,		false, false, false, "rgba32" },
		{ "etc1s_1x1",				basis_tex_format::cETC1S,			1, 1,		shape::c2D,		false, false, false, nullptr },
		{ "etc1s_video_32x32",		basis_tex_format::cETC1S,			32, 32,		shape::cVideo,	false, false, false, nullptr },
		{ "uastc_61x37",			basis_tex_format::cUASTC_LDR_4x4,	61, 37,		shape::c2D,		false, false, false, "bc7" },
		{ "uastc_zstd_64x64",		basis_tex_format::cUASTC_LDR_4x4,	64, 64,		shape::cMips,	true,  false, false, nullptr },
		{ "uastc_zstd_cube_32x32",	basis_tex_format::cUASTC_LDR_4x4,	32, 32,		shape::cCube,	true,  false, false, nullptr },
		{ "uastc_256x256",			basis_tex_format::cUASTC_LDR_4x4,	256, 256,	shape::c2D,		false, false, true,  nullptr },
		{ "uastc_hdr_40x24",		basis_tex_format::cUASTC_HDR_4x4,	40, 24,		shape::c2D,		false, false, false, "bc6h" },
		{ "xuastc4x4_61x37",		basis_tex_format::cXUASTC_LDR_4x4,	61, 37,		shape::c2D,		false, false, false, nullptr },
		{ "xuastc6x6_64x64",		basis_tex_format::cXUASTC_LDR_6x6,	64, 64,		shape::cMips,	false, false, false, nullptr },
		{ "xuastc6x6_256x256",		basis_tex_format::cXUASTC_LDR_6x6,	256, 256,	shape::c2D,		false, false, true,  nullptr },
		{ "astc6x6_50x30",			basis_tex_format::cASTC_LDR_6x6,	50, 30,		shape::c2D,		false, false, false, nullptr },
		{ "astc6x6_200x200",		basis_tex_format::cASTC_LDR_6x6,	200, 200,	shape::c2D,		false, false, true,  nullptr },
		// --full only
		{ "etc1s_127x65",			basis_tex_format::cETC1S,			127, 65,	shape::c2D,		false, true,  false, nullptr },
		{ "uastc_1x1",				basis_tex_format::cUASTC_LDR_4x4,	1, 1,		shape::c2D,		false, true,  false, nullptr },
		{ "uastc_zstd_mips_127x65",	basis_tex_format::cUASTC_LDR_4x4,	127, 65,	shape::cMips,	true,  true,  false, "bc7" },
		{ "uastc_hdr_1x1",			basis_tex_format::cUASTC_HDR_4x4,	1, 1,		shape::c2D,		false, true,  false, nullptr },
		{ "uastc_hdr_mips_67x33",	basis_tex_format::cUASTC_HDR_4x4,	67, 33,		shape::cMips,	false, true,  false, nullptr },
		{ "xuastc4x4_1x1",			basis_tex_format::cXUASTC_LDR_4x4,	1, 1,		shape::c2D,		false, true,  false, nullptr },
		{ "xuastc6x6_cube_48x48",	basis_tex_format::cXUASTC_LDR_6x6,	48, 48,		shape::cCube,	false, true,  false, nullptr },
		{ "astc6x6_1x1",			basis_tex_format::cASTC_LDR_6x6,	1, 1,		shape::c2D,		false, true,  false, nullptr },
		{ "astc6x6_mips_97x71",		basis_tex_format::cASTC_LDR_6x6,	97, 71,		shape::cMips,	false, true,  false, nullptr },
		// Deblocked by default: block sizes >= 80 texels, and xuastc8x6_q50 (a medium block size at XUASTC quality < 60, no LRDO) - see encode()
		{ "xuastc10x8_mips_83x45",	basis_tex_format::cXUASTC_LDR_10x8,	83, 45,		shape::cMips,	false, true,  false, nullptr },
		{ "xuastc10x10_53x37",		basis_tex_format::cXUASTC_LDR_10x10,	53, 37,		shape::c2D,		false, true,  false, nullptr },
		{ "xuastc12x10_61x37",		basis_tex_format::cXUASTC_LDR_12x10,	61, 37,		shape::c2D,		false, true,  false, nullptr },
		{ "xuastc12x12_61x37",		basis_tex_format::cXUASTC_LDR_12x12,	61, 37,		shape::c2D,		false, true,  false, nullptr },
		{ "xuastc8x6_q50_61x37",		basis_tex_format::cXUASTC_LDR_8x6,	61, 37,		shape::c2D,		false, true,  false, nullptr },
		// Flat tiles: BC1 output with 3 color blocks by default, which BC3 output must never have (expect_bc3_four_color()), see encode()
		{ "etc1s_flat_64x32",		basis_tex_format::cETC1S,			64, 32,		shape::c2D,		false, true,  false, nullptr },
		// sRGB: the DFD transfer function, and the ASTC sRGB decode profile of XUASTC
		{ "xuastc4x4_srgb_61x37",	basis_tex_format::cXUASTC_LDR_4x4,	61, 37,		shape::c2D,		false, true,  false, nullptr },
		// --full only; --quick encodes them (.basis only) for the low-level group alone, see ll_quick_input()
		{ "xubc7_61x37",			basis_tex_format::cXUBC7,			61, 37,		shape::c2D,		false, true,  false, nullptr },
		{ "astc_hdr6x6_40x24",		basis_tex_format::cASTC_HDR_6x6,	40, 24,		shape::c2D,		false, true,  false, nullptr },
		{ "uastc_hdr6x6i_40x24",	basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE, 40, 24, shape::c2D, false, true, false, nullptr },
		// --quick: opaque (no alpha slices) with saturated color tiles, for the ETC1S HQ chroma filter's opaque paths (RGBA32's cRGBA32 color pass,
		// opaque ASTC LDR 4x4), see encode(). Last, so the other recipes keep their seeds.
		{ "etc1s_opaque_62x38",		basis_tex_format::cETC1S,			62, 38,		shape::c2D,		false, false, false, nullptr },
		// The ETC1S cDecodeFlagsETC1SHighQualityChromaFiltering chroma filter threading inputs (thread/<input>/etc1s_hq_chroma/<target>): color tiles like "_opaque" (a
		// "_tiles" recipe keeps the alpha ramp, so the file has alpha slices), with level 0 big enough for 2 or more chroma filter bands at the
		// default BASISU_ETC1S_CHROMA_FILTER_MIN_BLOCKS_PER_BAND (1024 blocks: more than ceil(1024 / blocks per row) block rows). Non-multiple of 4 sizes, mips, video,
		// a cubemap and a 2D array. Last, so the other recipes keep their seeds. --quick: the first three.
		{ "etc1s_tiles_mips_256x256",	basis_tex_format::cETC1S,			256, 256,	shape::cMips,	false, false, true,  nullptr },
		{ "etc1s_opaque_254x174",		basis_tex_format::cETC1S,			254, 174,	shape::c2D,		false, false, true,  nullptr },
		{ "etc1s_tiles_video_258x130",	basis_tex_format::cETC1S,			258, 130,	shape::cVideo,	false, false, true,  nullptr },
		{ "etc1s_tiles_cube_192x192",	basis_tex_format::cETC1S,			192, 192,	shape::cCube,	false, true,  true,  nullptr },
		{ "etc1s_tiles_array_257x131",	basis_tex_format::cETC1S,			257, 131,	shape::cArray,	false, true,  true,  nullptr },
		// --quick: plain ASTC LDR 4x4 (the transcoder's direct 4x4 block path, not the 6x6 one), serial and a threading input (128x128: 1024
		// source blocks, 2 bands of 512). Last, so the other recipes keep their seeds.
		{ "astc4x4_61x37",			basis_tex_format::cASTC_LDR_4x4,	61, 37,		shape::c2D,		false, false, false, nullptr },
		{ "astc4x4_128x128",		basis_tex_format::cASTC_LDR_4x4,	128, 128,	shape::c2D,		false, false, true,  nullptr },
		// --quick: UASTC HDR 4x4 and ASTC HDR 6x6 threading inputs (hdr_bands() in api_test.h: 2+ bands at the default band sizes). 260x199 is 65x50 blocks
		// with a partial last block row and column (2 bands of 2048+ blocks); 203x197 is 34x33 6x6 blocks: BC6H uses even band row counts, so its last band
		// is a single source block row (half a 2x2 superblock row), and 197 isn't a multiple of 12. Last, so the other recipes keep their seeds.
		{ "t_uastc_hdr_260x199",	basis_tex_format::cUASTC_HDR_4x4,	260, 199,	shape::c2D,		false, false, true,  nullptr },
		{ "t_astc_hdr6x6_203x197",	basis_tex_format::cASTC_HDR_6x6,	203, 197,	shape::c2D,		false, false, true,  nullptr },
	};

	// A deterministic pseudo random generator (xorshift32), so every run and platform gets the same images.
	static uint32_t next_rand(uint32_t& s)
	{
		s ^= s << 13;
		s ^= s >> 17;
		s ^= s << 5;
		return s;
	}

	static int clamp255(int v) { return (v < 0) ? 0 : ((v > 255) ? 255 : v); }

	// Gradients plus noise plus an alpha ramp. offset moves the pattern (video frames).
	static image make_ldr(uint32_t w, uint32_t h, uint32_t seed, uint32_t offset)
	{
		image img(w, h);
		uint32_t s = 0x9E3779B9u ^ (seed * 0x85EBCA6Bu);
		for (uint32_t y = 0; y < h; y++)
		{
			for (uint32_t x = 0; x < w; x++)
			{
				const int noise = (int)(next_rand(s) % 25) - 12;
				const int r = (int)(((x + offset) * 255) / maximum<uint32_t>(w - 1, 1)) & 255;
				const int g = (int)((y * 255) / maximum<uint32_t>(h - 1, 1));
				const int b = (int)(((x + y) * 255) / maximum<uint32_t>(w + h - 2, 1));
				const int a = (int)(64 + ((x * 191) / maximum<uint32_t>(w - 1, 1)));
				img(x, y).set(clamp255(r + noise), clamp255(g - noise), clamp255(b + noise / 2), clamp255(a));
			}
		}
		return img;
	}

	static imagef make_hdr(uint32_t w, uint32_t h, uint32_t seed)
	{
		imagef img(w, h);
		uint32_t s = 0x7F4A7C15u ^ (seed * 0x85EBCA6Bu);
		for (uint32_t y = 0; y < h; y++)
		{
			for (uint32_t x = 0; x < w; x++)
			{
				const float noise = (float)(next_rand(s) % 1000) / 10000.0f;
				const float r = 8.0f * (float)x / (float)maximum<uint32_t>(w - 1, 1);
				const float g = 2.0f * (float)y / (float)maximum<uint32_t>(h - 1, 1);
				img(x, y).set(r + noise, g + noise, 0.25f + noise, 1.0f);
			}
		}
		return img;
	}

	static bool encode(const recipe& r, uint32_t seed, job_pool& jpool, bytes& basis_file, bytes& ktx2_file, source_image& src)
	{
		const bool hdr = basist::basis_tex_format_is_hdr(r.m_fmt);
		const uint32_t total_images = (r.m_shape == shape::cCube) ? 6 : (((r.m_shape == shape::cVideo) || (r.m_shape == shape::cArray)) ? 3 : 1);

		basis_compressor_params params;
		// ETC1S uses quality 75 (smaller/faster than its quality 128 default when -1); the other formats get their defaults (no RDO). A "_q50" XUASTC recipe
		// uses quality 50 (DCT, no LRDO): at 40-64 texel block sizes, a quality below 60 turns on SCD + the deblocking filter (DeblockFilterID).
		const int quality = (r.m_fmt == basis_tex_format::cETC1S) ? 75 : (strstr(r.m_name, "_q50") ? 50 : -1);
		params.set_format_mode_and_quality_effort(r.m_fmt, quality, 2);
		// Linear (the ASTC decode for the PSNR checks then needs no sRGB profile), except the "_srgb" recipes.
		params.set_srgb_options(strstr(r.m_name, "_srgb") != nullptr);
		params.m_status_output = false;
		params.m_create_ktx2_file = true;
		params.m_ktx2_uastc_supercompression = r.m_zstd ? basist::KTX2_SS_ZSTANDARD : basist::KTX2_SS_NONE;
		params.m_mip_gen = (r.m_shape == shape::cMips);
		params.m_tex_type = (r.m_shape == shape::cCube) ? basist::cBASISTexTypeCubemapArray :
			((r.m_shape == shape::cVideo) ? basist::cBASISTexTypeVideoFrames : ((r.m_shape == shape::cArray) ? basist::cBASISTexType2DArray : basist::cBASISTexType2D));
		// XUASTC: a 256x256 level isn't striped by default; force stripes so the threaded transcodes really use the job pool.
		if ((r.m_thread_input) && (basist::basis_tex_format_is_xuastc_ldr(r.m_fmt)))
			params.m_xuastc_ldr_force_stripes = 4;
		params.m_multithreading = true;
		params.m_pJob_pool = &jpool;

		for (uint32_t i = 0; i < total_images; i++)
		{
			if (hdr)
				params.m_source_images_hdr.push_back(make_hdr(r.m_w, r.m_h, seed + i));
			else if (r.m_shape == shape::cVideo)
				params.m_source_images.push_back(make_ldr(r.m_w, r.m_h, seed, i * 3));
			else
				params.m_source_images.push_back(make_ldr(r.m_w, r.m_h, seed + i, 0));
		}

		// A "_flat" recipe: the left half is flat 8x8 tiles (incl. black), which give solid color blocks (in BC1: color0 == color1, a 3 color block).
		for (image& img : params.m_source_images)
			for (uint32_t y = 0; (strstr(r.m_name, "_flat")) && (y < r.m_h); y++)
				for (uint32_t x = 0; x < r.m_w / 2; x++)
				{
					const int v = (int)(((x / 8) + (y / 8)) % 3) * 100;
					img(x, y).set(v, v / 2, v, 255);
				}

		// An "_opaque" recipe: alpha 255 everywhere (so the file has no alpha slices), and 18x18 color tiles (offset, so not aligned to the 4x4 blocks)
		// over the gradient and noise, so neighboring ETC1S blocks have very different chroma (what the cDecodeFlagsETC1SHighQualityChromaFiltering chroma filter smooths).
		// A "_tiles" recipe: the same tiles, keeping the alpha ramp (so the file has alpha slices).
		const bool tiles_keep_alpha = strstr(r.m_name, "_tiles") != nullptr;
		for (image& img : params.m_source_images)
		{
			if ((!strstr(r.m_name, "_opaque")) && (!tiles_keep_alpha))
				break;
			static const uint8_t s_tile_colors[6][3] = { { 170, 100, 100 }, { 100, 165, 105 }, { 105, 110, 175 }, { 175, 165, 90 }, { 160, 100, 160 }, { 95, 160, 165 } };
			for (uint32_t y = 0; y < r.m_h; y++)
				for (uint32_t x = 0; x < r.m_w; x++)
				{
					const uint8_t* pC = s_tile_colors[(((x + 2) / 18) + 2 * ((y + 1) / 18)) % 6];
					const int luma_noise = (int)img(x, y).g / 16 - 8;
					img(x, y).set(clamp255(pC[0] + luma_noise), clamp255(pC[1] + luma_noise), clamp255(pC[2] + luma_noise), tiles_keep_alpha ? img(x, y).a : 255);
				}
		}

		if (hdr)
			src.m_hdr = params.m_source_images_hdr[0];
		else
			src.m_ldr = params.m_source_images[0];

		basis_compressor comp;
		if ((!comp.init(params)) || (comp.process() != basis_compressor::cECSuccess))
			return false;

		basis_file = comp.get_output_basis_file();
		ktx2_file = comp.get_output_ktx2_file();
		return basis_file.size() && ktx2_file.size();
	}

	static bool make_dds(const bytes& ktx2_file, const char* pFmt, bytes& dds_file)
	{
		transcoder_texture_format fmt = transcoder_texture_format::cTFRGBA32;
		if (!strcmp(pFmt, "bc7"))
			fmt = transcoder_texture_format::cTFBC7_RGBA;
		else if (!strcmp(pFmt, "bc1"))
			fmt = transcoder_texture_format::cTFBC1_RGB;
		else if (!strcmp(pFmt, "bc6h"))
			fmt = transcoder_texture_format::cTFBC6H;

		basist::ktx2_transcoder t;
		return t.init(ktx2_file.data(), ktx2_file.size_u32()) && transcode_ktx2_to_dds(t, fmt, dds_file);
	}

	// --quick has no XUBC7 or ASTC/UASTC HDR 6x6 input, but the low-level group needs one input per low-level transcoder class.
	static bool ll_quick_input(const recipe& r)
	{
		return (r.m_fmt == basis_tex_format::cXUBC7) || (r.m_fmt == basis_tex_format::cASTC_HDR_6x6) || (r.m_fmt == basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE);
	}

	const input* find_input(const char* pName)
	{
		for (const std::vector<input>* pList : { &g_inputs, &g_ll_inputs })
			for (const input& in : *pList)
				if (in.m_name == pName)
					return &in;
		return nullptr;
	}

	// --extended only: the seed files of the corrupt/<input>/xmut_<k> mutants (128x128, mips and alpha where the format has them, DDS copies
	// of three of them). Kept out of g_inputs, so every other group, and quick and --full, are unchanged.
	static const recipe g_ext_recipes[] =
	{
		{ "x_etc1s_mips_128x128",		basis_tex_format::cETC1S,			128, 128,	shape::cMips,	false, true,  false, "bc1" },
		{ "x_uastc_zstd_mips_128x128",	basis_tex_format::cUASTC_LDR_4x4,	128, 128,	shape::cMips,	true,  true,  false, "bc7" },
		{ "x_uastc_128x128",			basis_tex_format::cUASTC_LDR_4x4,	128, 128,	shape::c2D,		false, true,  false, nullptr },
		{ "x_xuastc6x6_mips_128x128",	basis_tex_format::cXUASTC_LDR_6x6,	128, 128,	shape::cMips,	false, true,  false, nullptr },
		{ "x_xuastc12x12_128x128",		basis_tex_format::cXUASTC_LDR_12x12,	128, 128,	shape::c2D,		false, true,  false, nullptr },
		{ "x_astc4x4_128x128",			basis_tex_format::cASTC_LDR_4x4,	128, 128,	shape::c2D,		false, true,  false, nullptr },
		{ "x_xubc7_128x128",			basis_tex_format::cXUBC7,			128, 128,	shape::c2D,		false, true,  false, nullptr },
		{ "x_uastc_hdr_mips_128x128",	basis_tex_format::cUASTC_HDR_4x4,	128, 128,	shape::cMips,	false, true,  false, "bc6h" },
		{ "x_astc_hdr6x6_128x128",		basis_tex_format::cASTC_HDR_6x6,	128, 128,	shape::c2D,		false, true,  false, nullptr },
	};

	// Encodes recipe r (seed: its index) into list: its .basis, KTX2 and (if any) DDS file; ll_only: the .basis only, into g_ll_inputs.
	static void add_recipe(const recipe& r, uint32_t seed, job_pool& jpool, std::vector<input>& list, bool ll_only)
	{
		bytes basis_file, ktx2_file;
		source_image src;
		if (!encode(r, seed, jpool, basis_file, ktx2_file, src))
		{
			setup_fail("encoding %s failed", r.m_name);
			return;
		}

		g_sources.push_back(src);

		input in;
		in.m_content = r.m_name;
		in.m_fmt = r.m_fmt;
		in.m_hdr = basist::basis_tex_format_is_hdr(r.m_fmt);
		in.m_video = (r.m_shape == shape::cVideo);
		in.m_thread_input = r.m_thread_input;
		in.m_source = (int)g_sources.size() - 1;
		basist::ktx2_transcoder kt;
		in.m_deblock_key = kt.init(ktx2_file.data(), ktx2_file.size_u32()) && (kt.get_deblocking_filter_index() != 0);

		in.m_name = std::string(r.m_name) + ".basis";
		in.m_kind = container::cBasis;
		in.m_data = basis_file;
		if (ll_only)
		{
			g_ll_inputs.push_back(in);
			return;
		}
		list.push_back(in);

		in.m_name = std::string(r.m_name) + ".ktx2";
		in.m_kind = container::cKTX2;
		in.m_zstd = r.m_zstd;
		in.m_data = ktx2_file;
		list.push_back(in);

		if (r.m_dds_fmt)
		{
			in.m_name = std::string(r.m_name) + "_" + r.m_dds_fmt + ".dds";
			in.m_content = in.m_name;
			in.m_dds_source = r.m_name;
			in.m_kind = container::cDDS;
			in.m_zstd = false;
			in.m_thread_input = false;
			in.m_deblock_key = false;
			if (!make_dds(ktx2_file, r.m_dds_fmt, in.m_data))
				setup_fail("transcode_ktx2_to_dds() failed for %s", in.m_name.c_str());
			else
				list.push_back(in);
		}
	}

	void build_inputs()
	{
		job_pool jpool(4);
		interval_timer tm;
		tm.start();

		for (uint32_t i = 0; i < sizeof(g_recipes) / sizeof(g_recipes[0]); i++)
		{
			const recipe& r = g_recipes[i];
			const bool ll_only = (r.m_full_only) && (!g_opts.full());
			if ((!ll_only) || (ll_quick_input(r)))
				add_recipe(r, i, jpool, g_inputs, ll_only);
		}

		// Standard ASTC HDR 4x4 (basis_tex_format::cASTC_HDR_4x4, KTX2 only): DFD-flip twins of UASTC HDR 4x4 KTX2 inputs (astc_hdr4x4_dfd_flip(): model
		// 162, the same blocks), so the generic groups (supported, quality, thread, layout, quiet, misuse, stale, corrupt) cover the format. Their own
		// content name: their BC6H output (the real-time encoder) differs from the UASTC original's (the direct transcoder). Added last, after every
		// encode, so the other inputs keep their seeds. --quick: the 40x24 and the threading input; --full: also the 67x33 mip chain.
		static const char* s_twins[][2] = { { "uastc_hdr_40x24.ktx2", "astc_hdr4x4_twin_40x24" }, { "t_uastc_hdr_260x199.ktx2", "t_astc_hdr4x4_twin_260x199" },
			{ "uastc_hdr_mips_67x33.ktx2", "astc_hdr4x4_twin_mips_67x33" } };
		for (const auto& tw : s_twins)
		{
			const input* pSrc = find_input(tw[0]);
			if (!pSrc)
			{
				if (g_opts.full() || strcmp(tw[0], "uastc_hdr_mips_67x33.ktx2"))
					setup_fail("the ASTC HDR 4x4 twin's source %s is missing", tw[0]);
				continue;
			}
			input in = *pSrc;
			if (!astc_hdr4x4_dfd_flip(in.m_data))
			{
				setup_fail("the DFD flip of %s failed", tw[0]);
				continue;
			}
			in.m_name = std::string(tw[1]) + ".ktx2";
			in.m_content = tw[1];
			in.m_fmt = basis_tex_format::cASTC_HDR_4x4;
			in.m_deblock_key = false;
			g_inputs.push_back(in);
		}

		for (uint32_t i = 0; (g_opts.extended()) && (i < sizeof(g_ext_recipes) / sizeof(g_ext_recipes[0])); i++)
			add_recipe(g_ext_recipes[i], 1000 + i, jpool, g_ext_inputs, false);

		if (!g_opts.m_list)
		{
			printf("Encoded %u inputs (+%u for the low-level group) in %.1fs\n", (uint32_t)g_inputs.size(), (uint32_t)g_ll_inputs.size(), tm.get_elapsed_secs());
			if (g_opts.extended())
				printf("Encoded %u --extended mutant seed inputs\n", (uint32_t)g_ext_inputs.size());
		}
	}
} // namespace at
