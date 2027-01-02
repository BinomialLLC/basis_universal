// File: at_div4.cpp - basisu_api_test groups "div4" and "div4resize": basis_compressor_params::m_ensure_div4_mode.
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

// Group div4: ensure_div4_mode::cReplicate (CLI -ensure_divisible_by_4_replicate, C API BU_OPT_ENSURE_DIV4_MODE = BU_ENSURE_DIV4_REPLICATE): each
// source image without supplied mipmap levels is enlarged by edge duplication to the next width and height divisible by 4 before compression,
// and the padded image IS the texture. Cases:
// - div4/identity/<format>: every encodable format at 61x37 with generated mips: the option's output (.ktx2 and .basis) is byte-identical to the
//   option-off output of the same image pre-padded with crop_dup_borders(); the KTX2 header says 64x40 with 7 levels; BC7 (BC6H for HDR) and BC1
//   level 0 transcodes fill a buffer of exactly 16x10 blocks; the one "Enlarged ..." line is printed (and nothing with the option off).
// - div4/types/<type>: the same identity for a 2D array (61x37 + 63x39 layers), a cubemap (61x62 faces), ETC1S video and ETC1S with alpha; the
//   unpadded array and cubemap fail validation with the option off.
// - div4/sizes/<format>/<WxH>: level 0 = ceil4(S), level l = max(1, D >> l), from the KTX2 header and level infos and the .basis level descs;
//   a size already divisible by 4 encodes byte-identically with the option on and off and prints nothing; 16381x1 -> 16384x4.
// - div4/pixels/<format>[/y_flip]: the decoded padded level 0 matches the option-off decode inside the source area (exactly: the block padding
//   duplicates the same edge pixels either way); with the 4x4 codecs and a solid edge the border decodes to exactly the edge color; with Y flip
//   the content stays at the stored origin.
// - div4/supplied_chains: an image with supplied levels (C++ params, the C API, the 2D extra-images form) isn't padded: its output equals the
//   option-off output, with the warning when it isn't divisible by 4 (none for 64x64); a 2D .basis mixing it with a plain image pads only the
//   plain one (1 level), and with status output off it prints the warning but not the "Enlarged ..." status line; the same mix as a KTX2
//   array fails with the same error code with the option on and off. (The encodes run with status output on and keep only these lines.)
// - div4/edges: 16385 wide and 0x0 inputs still fail cleanly; resampling then padding; supplied levels + resampling still fail; the HDR
//   KTXmapRange key is unchanged by the padding.
// - div4/dds_files: real uncompressed .DDS input files (written to the temp directory, fixed names): a mipless 61x37 file is padded to 64x40 and
//   the message names the file; one with its own mips stays 61x37 and the warning names the file; both equal the same images from memory.
// - div4/capi: BU_OPT_ENSURE_DIV4_MODE set/get (0/1), invalid values, bu_comp_params_clear(), and a bu_compress_texture() encode.
// Group div4resize: ensure_div4_mode::cResize (CLI -ensure_divisible_by_4_resize, BU_ENSURE_DIV4_RESIZE): each such image is resampled to the next
// multiple of 4 per axis (m_resample_filter, default tent; HDR always tent; edges per m_mip_wrapping, default clamp), in one pass with m_resample_width/height or
// m_resample_factor. The reference is the same image_resample() call made in memory, encoded with the mode off (byte-identical output). Cases:
// - div4resize/identity/<format>: ETC1S, UASTC LDR 4x4, ASTC/XUASTC LDR 4x4/6x6/12x12, XUBC7, UASTC HDR 4x4, ASTC HDR 6x6, UASTC HDR 6x6i at 61x37
//   with mips: 64x40, 7 levels, BC7/BC6H and BC1 level 0 = exactly 16x10 blocks, one "Resized ...: rounded up to multiples of 4; tent filter, ..." line; HDR with
//   m_resample_filter kaiser: the same output plus one warning.
// - div4resize/settings/<srgb|alpha|renorm|renorm_rg_owner|solid|y_flip|mip_wrapping>, div4resize/status_lines (the full lines): linear light for sRGB data; opaque stays opaque, alpha is resized;
//   -renorm renormalizes once after the resize, before the swizzle (X of an rrrg normal map survives); solids (linear LDR exact; the sRGB/HDR spread is logged); y flip
//   then resize; the resize follows m_mip_wrapping (default clamp = the old output; wrap = the wrapped in-memory resize; with -resample too, even when its size is already divisible by 4).
// - div4resize/sizes/<format>/<WxH>: 1x1 -> 4x4 ... 61x37 -> 64x40, level l = max(1, D >> l); 64x40 untouched, no line; 16381x1 (full tier).
// - div4resize/resample: -resample 61 37 == the resize alone; -resample 122 74 -> 124x76 in one pass; -resample 128 80 == plain -resample;
//   -resample_factor 0.5 on 122x74 -> 64x40 ("from 122x74"); kaiser is used and named; HDR one pass.
// - div4resize/types/<type>: arrays, cubemaps (61x62 faces become 64x64), ETC1S video, ETC1S alpha array; .basis-only too.
// - div4resize/supplied_chains, div4resize/dds_files, div4resize/edges: as for div4, with the resize's warning ("can't be resized").
// - div4resize/mode_range (Release only): m_ensure_div4_mode cTotal (4) fails init() and basis_compress_internal() (cECFailedInvalidParameters).
// - div4resize/capi: BU_OPT_ENSURE_DIV4_MODE 0/1/2/3, 4 rejected, clear; bu_compress_texture() 61x37 -> 64x40, the line only with PRINT_STATUS;
//   BU_COMP_FLAGS_GEN_MIPS_WRAP wraps the resize (level 0 differs from GEN_MIPS_CLAMP, "wrapped edges").
// - div4resize/point_identity, div4resize/point_pitch_and_pipeline, div4resize/point_chain_and_capi: ensure_div4_mode::cPointResample (3) bit-exact
//   parity vs 64-bit integer point-resample (LDR & HDR), non-tight pitch, -resample + point, wrap/filter independence, chains, and C API BU_ENSURE_DIV4_POINT.
#include "api_test.h"
#include "../encoder/basisu_wasm_api.h"
#include <functional>
#include <string>
#include <vector>
#include <cmath>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>	// GetTempPathA(), GetCurrentProcessId()
#else
#include <unistd.h>		// getpid()
#endif
#include "at_stdout_capture.h"

using namespace basist;

namespace at
{
	static basisu::image div4_ldr_image(uint32_t w, uint32_t h, uint32_t seed, bool with_alpha)
	{
		basisu::image img(w, h);
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++)
			{
				const uint32_t n = (x * 7919u + y * 104729u + seed * 1299709u) * 2654435761u;
				img(x, y).set((int)((x * 255) / basisu::maximum<uint32_t>(1, w - 1) + (n >> 29)) & 255, (int)(y * 255 / basisu::maximum<uint32_t>(1, h - 1)) & 255,
					(int)((x ^ y) * 9 + seed * 40) & 255, with_alpha ? (int)((x * 5 + y * 3 + seed * 17) & 255) : 255);
			}
		return img;
	}

	// The temp directory, '/' terminated ("" = the current directory). Temp filenames include the PID so concurrent test runs don't race.
	static std::string div4_temp_dir()
	{
#ifdef _WIN32
		char buf[MAX_PATH + 1] = {};
		const DWORD n = GetTempPathA(MAX_PATH, buf);
		return ((n) && (n <= MAX_PATH)) ? std::string(buf, n) : std::string();
#else
		const char* pDir = getenv("TMPDIR");
		if ((!pDir) || (!pDir[0]))
			pDir = "/tmp";
		return std::string(pDir) + "/";
#endif
	}

	static unsigned long div4_pid()
	{
#ifdef _WIN32
		return (unsigned long)GetCurrentProcessId();
#else
		return (unsigned long)getpid();
#endif
	}

	// Writes an uncompressed RGBA8 .DDS file (DX10 header, DXGI_FORMAT_R8G8B8A8_UNORM, 2D) with the given levels (level 0 first, then each
	// halving), as a texture tool would. Returns false if the file can't be written.
	static bool write_rgba8_dds(const std::string& path, const std::vector<const basisu::image*>& levels)
	{
		basisu::uint8_vec f;
		auto put32 = [&f](uint32_t v) { for (uint32_t i = 0; i < 4; i++) f.push_back((uint8_t)(v >> (i * 8))); };
		const uint32_t w = levels[0]->get_width(), h = levels[0]->get_height(), n = (uint32_t)levels.size();
		put32(0x20534444);										// "DDS "
		put32(124);												// DDS_HEADER: dwSize
		put32(0x1 | 0x2 | 0x4 | 0x8 | 0x1000 | ((n > 1) ? 0x20000 : 0));	// CAPS | HEIGHT | WIDTH | PITCH | PIXELFORMAT [| MIPMAPCOUNT]
		put32(h);
		put32(w);
		put32(w * 4);											// dwPitchOrLinearSize
		put32(0);												// dwDepth
		put32(n);												// dwMipMapCount
		for (uint32_t i = 0; i < 11; i++)
			put32(0);											// dwReserved1
		put32(32);												// DDS_PIXELFORMAT: dwSize
		put32(0x4);												// DDPF_FOURCC
		put32(0x30315844);										// "DX10"
		for (uint32_t i = 0; i < 5; i++)
			put32(0);											// bit count and masks
		put32(0x1000 | ((n > 1) ? (0x8 | 0x400000) : 0));		// DDSCAPS_TEXTURE [| COMPLEX | MIPMAP]
		for (uint32_t i = 0; i < 4; i++)
			put32(0);											// dwCaps2-4, dwReserved2
		put32(28);												// DDS_HEADER_DXT10: DXGI_FORMAT_R8G8B8A8_UNORM
		put32(3);												// D3D10_RESOURCE_DIMENSION_TEXTURE2D
		put32(0);												// miscFlag
		put32(1);												// arraySize
		put32(0);												// miscFlags2
		for (const basisu::image* pImg : levels)
			for (uint32_t y = 0; y < pImg->get_height(); y++)
				for (uint32_t x = 0; x < pImg->get_width(); x++)
					for (uint32_t c = 0; c < 4; c++)
						f.push_back((*pImg)(x, y)[c]);
		return basisu::write_vec_to_file(path.c_str(), f);
	}

	static basisu::imagef div4_hdr_image(uint32_t w, uint32_t h, uint32_t seed, float peak = 4.0f)
	{
		basisu::imagef img(w, h);
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++)
				img(x, y).set(0.01f + peak * (float)x / (float)basisu::maximum<uint32_t>(1, w - 1), 0.5f + 0.25f * (float)y / (float)basisu::maximum<uint32_t>(1, h - 1),
					0.1f + 0.05f * (float)((x ^ y ^ seed) & 7), 1.0f);
		return img;
	}

	static uint32_t ceil4(uint32_t v) { return (v + 3) & ~3u; }

	// basis_get_tex_format_name() with '_' for spaces (for case ids), e.g. "XUASTC_LDR_6x6".
	static std::string fmt_id(basis_tex_format fmt)
	{
		std::string s(basis_get_tex_format_name(fmt));
		for (char& c : s)
			if (c == ' ')
				c = '_';
		return s;
	}

	struct div4_job
	{
		basis_tex_format m_fmt = basis_tex_format::cETC1S;
		basist::basis_texture_type m_type = basist::cBASISTexType2D;
		bool m_ktx2 = true;			// also write the KTX2 file (the .basis file is always made)
		bool m_on = false;			// m_ensure_div4_mode = m_kind (false: cNone)
		basisu::ensure_div4_mode m_kind = basisu::ensure_div4_mode::cReplicate;
		bool m_mips = false;		// m_mip_gen
		std::vector<basisu::image> m_ldr;
		std::vector<basisu::imagef> m_hdr;
		std::vector<std::vector<basisu::image>> m_ldr_chains;	// supplied levels 1+ (m_source_mipmap_images), empty = none
		std::vector<std::vector<basisu::imagef>> m_hdr_chains;
		std::function<void(basisu::basis_compressor_params&)> m_setup;
		bool m_status = true;		// m_status_output (the "Enlarged ..." line is status output: hidden when false; the skip warning always prints)
	};

	struct div4_result
	{
		basisu::basis_compressor::error_code m_ec = basisu::basis_compressor::cECFailedInitializing;
		bytes m_basis, m_ktx2;
		std::string m_out;		// the lines of this option the encode printed to stdout (div4_lines(): status lines cut at their first "; ")
		std::string m_out_full;	// the same lines in full (div4_lines(out, true))
	};

	// Keeps only the lines this option prints from captured stdout, so the encodes can run with status output on: the "Enlarged ...",
	// "Resized ..." and "Resampled ..." status lines, the "-ensure_divisible_by_4_* skipped" warnings, and the resampling warnings (HDR
	// filter, a -resample_filter_scale too narrow).
	// Unless full, a status line is cut at its first "; " (the filter details: checked in full by div4resize/status_lines).
	static std::string div4_lines(const std::string& out, bool full = false)
	{
		std::string res;
		size_t pos = 0;
		while (pos < out.size())
		{
			size_t e = out.find('\n', pos);
			e = (e == std::string::npos) ? out.size() : (e + 1);
			std::string line(out, pos, e - pos);
			const bool status = (line.compare(0, 21, "Enlarged source image") == 0) || (line.compare(0, 20, "Resized source image") == 0) ||
				(line.compare(0, 22, "Resampled source image") == 0) || (line.compare(0, 33, "Resampled and padded source image") == 0) ||
				(line.compare(0, 42, "Resampled and point-resampled source image") == 0);
			const size_t semi = line.find("; ");
			if ((status) && (!full) && (semi != std::string::npos))
				line = line.substr(0, semi) + "\n";
			if ((status) ||
				((line.find("-ensure_divisible_by_4_") != std::string::npos) && (line.find(" skipped for source image") != std::string::npos)) ||
				(line.find("ignored for HDR images") != std::string::npos) || (line.find("-resample_filter_scale ") != std::string::npos))
				res += line;
			pos = e;
		}
		return res;
	}

	static div4_result div4_encode(const div4_job& j)
	{
		div4_result r;
		basisu::job_pool jpool(2);
		basisu::basis_compressor_params params;
		const bool etc1s = (j.m_fmt == basis_tex_format::cETC1S);
		// (ASTC LDR and UASTC HDR 4x4 have no quality setting: -1, which also avoids their warning)
		const bool no_quality = basis_tex_format_is_astc_ldr(j.m_fmt) || (j.m_fmt == basis_tex_format::cUASTC_HDR_4x4);
		params.set_format_mode_and_quality_effort(j.m_fmt, etc1s ? 100 : (no_quality ? -1 : 75), 1);
		params.set_srgb_options(false);
		params.m_status_output = j.m_status;
		params.m_create_ktx2_file = j.m_ktx2;
		params.m_tex_type = j.m_type;
		params.m_multithreading = true;
		params.m_pJob_pool = &jpool;
		params.m_mip_gen = j.m_mips;
		params.m_ensure_div4_mode = j.m_on ? j.m_kind : basisu::ensure_div4_mode::cNone;
		for (const basisu::image& img : j.m_ldr)
			params.m_source_images.push_back(img);
		for (const basisu::imagef& img : j.m_hdr)
			params.m_source_images_hdr.push_back(img);
		for (const auto& c : j.m_ldr_chains)
		{
			params.m_source_mipmap_images.enlarge(1);
			for (const basisu::image& img : c)
				params.m_source_mipmap_images.back().push_back(img);
		}
		for (const auto& c : j.m_hdr_chains)
		{
			params.m_source_mipmap_images_hdr.enlarge(1);
			for (const basisu::imagef& img : c)
				params.m_source_mipmap_images_hdr.back().push_back(img);
		}
		if (j.m_setup)
			j.m_setup(params);
		basisu::basis_compressor comp;
		stdout_capture cap;
		if (!comp.init(params))
		{
			const std::string out = cap.finish();
			r.m_out = div4_lines(out);
			r.m_out_full = div4_lines(out, true);
			return r;
		}
		r.m_ec = comp.process();
		const std::string out = cap.finish();
		r.m_out = div4_lines(out);
		r.m_out_full = div4_lines(out, true);
		if (r.m_ec == basisu::basis_compressor::cECSuccess)
		{
			r.m_basis = comp.get_output_basis_file();
			if (j.m_ktx2)
				r.m_ktx2 = comp.get_output_ktx2_file();
		}
		return r;
	}

	// The same job with the option off and every source image pre-padded (crop_dup_borders(), as the option does).
	static div4_result div4_encode_prepadded(div4_job j)
	{
		j.m_on = false;
		for (basisu::image& img : j.m_ldr)
			img.crop_dup_borders(ceil4(img.get_width()), ceil4(img.get_height()));
		for (basisu::imagef& img : j.m_hdr)
			img.crop_dup_borders(ceil4(img.get_width()), ceil4(img.get_height()));
		return div4_encode(j);
	}

	static std::string div4_msg(uint32_t index, uint32_t w, uint32_t h)
	{
		return basisu::string_format("Enlarged source image %u from %ux%u to %ux%u: padded to multiples of 4 by duplicating the last column and row (no filtering)\n",
			index, w, h, ceil4(w), ceil4(h));
	}

	static std::string div4_warning(uint32_t index, uint32_t w, uint32_t h)
	{
		return basisu::string_format("Warning: -ensure_divisible_by_4_replicate skipped for source image %u (%ux%u): it has its own mipmap levels, which can't be padded\n", index, w, h);
	}

	static uint32_t rd32(const bytes& f, uint32_t ofs)
	{
		return (f.size() >= ofs + 4) ? (f[ofs] | (f[ofs + 1] << 8) | (f[ofs + 2] << 16) | ((uint32_t)f[ofs + 3] << 24)) : 0;
	}

	// The KTX2 header's pixelWidth, pixelHeight and levelCount, read straight from the file (KTX 2.0 spec section 3).
	static void ktx2_header_size(const bytes& f, uint32_t& w, uint32_t& h, uint32_t& levels)
	{
		w = rd32(f, 20);
		h = rd32(f, 24);
		levels = rd32(f, 40);
	}

	static uint32_t full_chain_levels(uint32_t w, uint32_t h)
	{
		uint32_t n = 1;
		for (uint32_t d = basisu::maximum(w, h); d > 1; d >>= 1)
			n++;
		return n;
	}

	static bool is_hdr_fmt(basis_tex_format f)
	{
		return (f == basis_tex_format::cUASTC_HDR_4x4) || (f == basis_tex_format::cASTC_HDR_6x6) || (f == basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE);
	}

	// Checks the KTX2 and .basis level sizes of every image: level 0 is exactly (w0, h0) and level l is max(1, w0 >> l) x max(1, h0 >> l), with
	// num_levels levels. Returns false (and reports) on a mismatch.
	static bool check_level_sizes(const div4_result& r, uint32_t w0, uint32_t h0, uint32_t num_levels, const char* pWhat)
	{
		bool ok = true;
		if (r.m_ktx2.size())
		{
			uint32_t kw, kh, kl;
			ktx2_header_size(r.m_ktx2, kw, kh, kl);
			if ((kw != w0) || (kh != h0) || (basisu::maximum<uint32_t>(1, kl) != num_levels))
			{
				case_fail("%s: KTX2 header %ux%u, %u levels; expected %ux%u, %u levels", pWhat, kw, kh, kl, w0, h0, num_levels);
				ok = false;
			}
			ktx2_transcoder t;
			if (!t.init(r.m_ktx2.data(), r.m_ktx2.size_u32()))
			{
				case_fail("%s: ktx2_transcoder::init() failed", pWhat);
				return false;
			}
			for (uint32_t l = 0; l < t.get_levels(); l++)
			{
				ktx2_image_level_info info;
				if ((!t.get_image_level_info(info, l, 0, 0)) || (info.m_orig_width != basisu::maximum<uint32_t>(1, w0 >> l)) || (info.m_orig_height != basisu::maximum<uint32_t>(1, h0 >> l)))
				{
					case_fail("%s: KTX2 level %u is %ux%u, expected %ux%u", pWhat, l, info.m_orig_width, info.m_orig_height, basisu::maximum<uint32_t>(1, w0 >> l), basisu::maximum<uint32_t>(1, h0 >> l));
					ok = false;
				}
			}
		}
		basisu_transcoder bt;
		const uint32_t images = bt.get_total_images(r.m_basis.data(), r.m_basis.size_u32());
		if (!images)
		{
			case_fail("%s: no .basis images", pWhat);
			return false;
		}
		for (uint32_t i = 0; i < images; i++)
		{
			const uint32_t levels = bt.get_total_image_levels(r.m_basis.data(), r.m_basis.size_u32(), i);
			if (levels != num_levels)
			{
				case_fail("%s: .basis image %u has %u levels, expected %u", pWhat, i, levels, num_levels);
				ok = false;
			}
			for (uint32_t l = 0; l < levels; l++)
			{
				uint32_t ow = 0, oh = 0, tb = 0;
				if ((!bt.get_image_level_desc(r.m_basis.data(), r.m_basis.size_u32(), i, l, ow, oh, tb)) || (ow != basisu::maximum<uint32_t>(1, w0 >> l)) || (oh != basisu::maximum<uint32_t>(1, h0 >> l)))
				{
					case_fail("%s: .basis image %u level %u is %ux%u, expected %ux%u", pWhat, i, l, ow, oh, basisu::maximum<uint32_t>(1, w0 >> l), basisu::maximum<uint32_t>(1, h0 >> l));
					ok = false;
				}
			}
		}
		return ok;
	}

	// Transcodes KTX2 level 0 (layer 0, face 0) to a BC format into a buffer of exactly (w / 4) x (h / 4) blocks.
	static bool transcode_exact_blocks(const bytes& ktx2, transcoder_texture_format fmt, uint32_t w, uint32_t h)
	{
		ktx2_transcoder t;
		if ((!t.init(ktx2.data(), ktx2.size_u32())) || (!t.start_transcoding()))
			return false;
		const uint32_t bytes_per_block = basis_get_bytes_per_block_or_pixel(fmt);
		std::vector<uint8_t> buf((size_t)(w / 4) * (h / 4) * bytes_per_block);
		return t.transcode_image_level(0, 0, 0, buf.data(), (w / 4) * (h / 4), fmt);
	}

	// Decodes KTX2 level 0 (layer 0, face 0) to RGBA32.
	static bool decode_level0(const bytes& ktx2, basisu::image& img)
	{
		ktx2_transcoder t;
		ktx2_image_level_info info;
		if ((!t.init(ktx2.data(), ktx2.size_u32())) || (!t.start_transcoding()) || (!t.get_image_level_info(info, 0, 0, 0)))
			return false;
		img.resize(info.m_orig_width, info.m_orig_height);
		return t.transcode_image_level(0, 0, 0, img.get_ptr(), img.get_total_pixels(), transcoder_texture_format::cTFRGBA32);
	}

	// The identity check shared by div4/identity and div4/types: option on vs the pre-padded option-off encode.
	static void check_identity(const div4_job& j, uint32_t w, uint32_t h, uint32_t num_levels, const char* pWhat)
	{
		const div4_result on = div4_encode(j), off = div4_encode_prepadded(j);
		if ((on.m_ec != basisu::basis_compressor::cECSuccess) || (off.m_ec != basisu::basis_compressor::cECSuccess))
		{
			case_fail("%s: encode failed (on %u, pre-padded off %u)", pWhat, (uint32_t)on.m_ec, (uint32_t)off.m_ec);
			return;
		}
		if (on.m_basis != off.m_basis)
			case_fail("%s: the .basis output differs from the pre-padded source's", pWhat);
		if (j.m_ktx2 && ((!on.m_ktx2.size()) || (on.m_ktx2 != off.m_ktx2)))
			case_fail("%s: the .ktx2 output differs from the pre-padded source's", pWhat);
		std::string expected;
		const uint32_t n = (uint32_t)(j.m_ldr.size() ? j.m_ldr.size() : j.m_hdr.size());
		for (uint32_t i = 0; i < n; i++)
		{
			const uint32_t iw = j.m_ldr.size() ? j.m_ldr[i].get_width() : j.m_hdr[i].get_width();
			const uint32_t ih = j.m_ldr.size() ? j.m_ldr[i].get_height() : j.m_hdr[i].get_height();
			if ((iw & 3) || (ih & 3))
				expected += div4_msg(i, iw, ih);
		}
		if (on.m_out != expected)
			case_fail("%s: printed \"%s\", expected \"%s\"", pWhat, on.m_out.c_str(), expected.c_str());
		if (off.m_out.size())
			case_fail("%s: the option-off encode printed \"%s\"", pWhat, off.m_out.c_str());
		check_level_sizes(on, w, h, num_levels, pWhat);
	}

	void check_div4()
	{
		if (!group_enabled("div4"))
			return;

		// ---- div4/identity/<format>
		for (uint32_t f = 0; f <= (uint32_t)basis_tex_format::cXUBC7; f++)
		{
			const basis_tex_format fmt = (basis_tex_format)f;
			if (!case_begin("div4/identity/%s", fmt_id(fmt).c_str()))
				continue;
			div4_job j;
			j.m_fmt = fmt;
			j.m_on = true;
			j.m_mips = true;
			if (is_hdr_fmt(fmt))
				j.m_hdr.push_back(div4_hdr_image(61, 37, 1));
			else
				j.m_ldr.push_back(div4_ldr_image(61, 37, 1, false));
			check_identity(j, 64, 40, 7, basis_get_tex_format_name(fmt));

			// BC transcodes of level 0 fill exactly 16x10 blocks.
			const div4_result on = div4_encode(j);
			if (on.m_ktx2.size())
			{
				const transcoder_texture_format bc = is_hdr_fmt(fmt) ? transcoder_texture_format::cTFBC6H : transcoder_texture_format::cTFBC7_RGBA;
				if (!transcode_exact_blocks(on.m_ktx2, bc, 64, 40))
					case_fail("%s: level 0 didn't transcode to BC7/BC6H into exactly 16x10 blocks", basis_get_tex_format_name(fmt));
				if ((!is_hdr_fmt(fmt)) && (!transcode_exact_blocks(on.m_ktx2, transcoder_texture_format::cTFBC1_RGB, 64, 40)))
					case_fail("%s: level 0 didn't transcode to BC1 into exactly 16x10 blocks", basis_get_tex_format_name(fmt));
			}
			case_end();
		}

		// ---- div4/types/<type>
		{
			struct type_case { const char* m_pName; basist::basis_texture_type m_type; basis_tex_format m_fmt; std::vector<std::pair<uint32_t, uint32_t>> m_sizes; bool m_alpha; bool m_off_fails; };
			const type_case cases[] =
			{
				{ "array", basist::cBASISTexType2DArray, basis_tex_format::cXUASTC_LDR_6x6, { { 61, 37 }, { 63, 39 } }, false, true },
				{ "cubemap", basist::cBASISTexTypeCubemapArray, basis_tex_format::cUASTC_LDR_4x4, { { 61, 62 }, { 61, 62 }, { 61, 62 }, { 61, 62 }, { 61, 62 }, { 61, 62 } }, false, true },
				{ "cubemap_hdr", basist::cBASISTexTypeCubemapArray, basis_tex_format::cUASTC_HDR_4x4, { { 61, 62 }, { 61, 62 }, { 61, 62 }, { 61, 62 }, { 61, 62 }, { 61, 62 } }, false, true },
				{ "video", basist::cBASISTexTypeVideoFrames, basis_tex_format::cETC1S, { { 61, 37 }, { 61, 37 } }, false, false },
				{ "etc1s_alpha", basist::cBASISTexType2D, basis_tex_format::cETC1S, { { 61, 37 } }, true, false },
				{ "etc1s_alpha_array", basist::cBASISTexType2DArray, basis_tex_format::cETC1S, { { 61, 37 }, { 62, 38 } }, true, true },
			};
			for (const type_case& tc : cases)
			{
				if (!case_begin("div4/types/%s", tc.m_pName))
					continue;
				div4_job j;
				j.m_fmt = tc.m_fmt;
				j.m_type = tc.m_type;
				j.m_on = true;
				j.m_mips = true;
				uint32_t w = 0, h = 0;
				for (uint32_t i = 0; i < tc.m_sizes.size(); i++)
				{
					if (is_hdr_fmt(tc.m_fmt))
						j.m_hdr.push_back(div4_hdr_image(tc.m_sizes[i].first, tc.m_sizes[i].second, i));
					else
						j.m_ldr.push_back(div4_ldr_image(tc.m_sizes[i].first, tc.m_sizes[i].second, i, tc.m_alpha));
					w = ceil4(tc.m_sizes[i].first);
					h = ceil4(tc.m_sizes[i].second);
				}
				check_identity(j, w, h, full_chain_levels(w, h), tc.m_pName);
				if (tc.m_off_fails)
				{
					div4_job off = j;
					off.m_on = false;
					const div4_result r = div4_encode(off);
					if (r.m_ec != basisu::basis_compressor::cECFailedValidating)
						case_fail("%s: the unpadded option-off encode returned %u, expected cECFailedValidating", tc.m_pName, (uint32_t)r.m_ec);
				}
				case_end();
			}
		}

		// ---- div4/sizes/<format>/<WxH>
		{
			const uint32_t sizes[][2] = { { 1, 1 }, { 2, 2 }, { 3, 5 }, { 13, 7 }, { 61, 37 }, { 64, 40 } };
			for (basis_tex_format fmt : { basis_tex_format::cETC1S, basis_tex_format::cXUASTC_LDR_12x12 })
				for (const auto& s : sizes)
				{
					if (!case_begin("div4/sizes/%s/%ux%u", fmt_id(fmt).c_str(), s[0], s[1]))
						continue;
					div4_job j;
					j.m_fmt = fmt;
					j.m_on = true;
					j.m_mips = true;
					j.m_ldr.push_back(div4_ldr_image(s[0], s[1], 3, false));
					const div4_result on = div4_encode(j);
					const uint32_t w = ceil4(s[0]), h = ceil4(s[1]);
					if (on.m_ec != basisu::basis_compressor::cECSuccess)
						case_fail("encode failed: %u", (uint32_t)on.m_ec);
					else
					{
						check_level_sizes(on, w, h, full_chain_levels(w, h), "sizes");
						const std::string expected = ((s[0] & 3) || (s[1] & 3)) ? div4_msg(0, s[0], s[1]) : std::string();
						if (on.m_out != expected)
							case_fail("printed \"%s\", expected \"%s\"", on.m_out.c_str(), expected.c_str());
						if (!((s[0] & 3) || (s[1] & 3)))
						{
							// already divisible by 4: a no-op
							div4_job off = j;
							off.m_on = false;
							const div4_result r = div4_encode(off);
							if ((r.m_basis != on.m_basis) || (r.m_ktx2 != on.m_ktx2))
								case_fail("a size divisible by 4 encodes differently with the option on");
						}
					}
					case_end();
				}

			if (case_begin("div4/sizes/16381x1"))
			{
				div4_job j;
				j.m_fmt = basis_tex_format::cETC1S;
				j.m_on = true;
				j.m_ldr.push_back(div4_ldr_image(16381, 1, 4, false));
				const div4_result on = div4_encode(j);
				if (on.m_ec != basisu::basis_compressor::cECSuccess)
					case_fail("encode failed: %u", (uint32_t)on.m_ec);
				else
				{
					check_level_sizes(on, 16384, 4, 1, "16381x1");
					if (on.m_out != div4_msg(0, 16381, 1))
						case_fail("printed \"%s\"", on.m_out.c_str());
				}
				case_end();
			}
		}

		// ---- div4/pixels/<format>[/y_flip]
		for (basis_tex_format fmt : { basis_tex_format::cUASTC_LDR_4x4, basis_tex_format::cXUASTC_LDR_6x6, basis_tex_format::cASTC_LDR_12x12, basis_tex_format::cETC1S, basis_tex_format::cXUBC7 })
			for (bool y_flip : { false, true })
			{
				if (!case_begin("div4/pixels/%s%s", fmt_id(fmt).c_str(), y_flip ? "/y_flip" : ""))
					continue;
				div4_job j;
				j.m_fmt = fmt;
				// The right 4 columns and bottom 4 rows (in the stored orientation) are one color, so every 4x4 block touching the border is solid.
				basisu::image src = div4_ldr_image(61, 37, 5, false);
				const basisu::color_rgba edge_color(200, 60, 30, 255);
				for (uint32_t y = 0; y < 37; y++)
					for (uint32_t x = 0; x < 61; x++)
						if ((x >= 57) || ((y_flip ? (36 - y) : y) >= 33))
							src(x, y) = edge_color;
				j.m_ldr.push_back(src);
				if (y_flip)
					j.m_setup = [](basisu::basis_compressor_params& p) { p.m_y_flip = true; };
				div4_job on_job = j;
				on_job.m_on = true;
				const div4_result on = div4_encode(on_job), off = div4_encode(j);
				basisu::image a, b;
				if ((on.m_ec != basisu::basis_compressor::cECSuccess) || (off.m_ec != basisu::basis_compressor::cECSuccess) || (!decode_level0(on.m_ktx2, a)) || (!decode_level0(off.m_ktx2, b)))
					case_fail("encode or decode failed");
				else if ((a.get_width() != 64) || (a.get_height() != 40) || (b.get_width() != 61) || (b.get_height() != 37))
					case_fail("decoded sizes %ux%u (on) and %ux%u (off)", a.get_width(), a.get_height(), b.get_width(), b.get_height());
				else
				{
					uint32_t diffs = 0, border_diffs = 0;
					for (uint32_t y = 0; y < 37; y++)
						for (uint32_t x = 0; x < 61; x++)
							diffs += (a(x, y) != b(x, y));
					// The border (x >= 61 or y >= 37, stored orientation) duplicates the solid edge: with the 4x4 codecs its blocks are solid and
					// decode to exactly the edge color. (Every format's border content is also covered by div4/identity's byte identity.)
					const bool four_by_four = (fmt == basis_tex_format::cUASTC_LDR_4x4) || (fmt == basis_tex_format::cXUBC7);
					for (uint32_t y = 0; four_by_four && (y < 40); y++)
						for (uint32_t x = 0; x < 64; x++)
							if (((x >= 61) || (y >= 37)) && (a(x, y) != edge_color))
								border_diffs++;
					vlog("  %s: %u texels differ inside 61x37, %u border texels aren't the edge color\n", basis_get_tex_format_name(fmt), diffs, border_diffs);
					if (diffs)
						case_fail("%u decoded texels inside the 61x37 source area differ from the option-off decode", diffs);
					if (border_diffs)
						case_fail("%u decoded border texels aren't the duplicated edge color", border_diffs);
					// Y flip: the content stays at the stored origin (the padding goes after the flipped image, at the bottom): the decoded top-left
					// texel is the source's bottom-left (flipped), not the edge color.
					if (y_flip && (a(0, 0) == edge_color))
						case_fail("Y flip: the stored origin holds the edge color");
				}
				case_end();
			}

		// ---- div4/supplied_chains
		if (case_begin("div4/supplied_chains"))
		{
			auto chain_of = [](uint32_t w, uint32_t h, uint32_t seed) {
				std::vector<basisu::image> c;
				for (uint32_t l = 1; l < full_chain_levels(w, h); l++)
					c.push_back(div4_ldr_image(basisu::maximum<uint32_t>(1, w >> l), basisu::maximum<uint32_t>(1, h >> l), seed + l, false));
				return c;
			};

			// C++ params: not padded, the same output as the option off, the warning only when it isn't divisible by 4.
			for (uint32_t s = 0; s < 2; s++)
			{
				const uint32_t w = s ? 64 : 61, h = s ? 64 : 37;
				div4_job j;
				j.m_fmt = basis_tex_format::cUASTC_LDR_4x4;
				j.m_ldr.push_back(div4_ldr_image(w, h, 6, false));
				j.m_ldr_chains.push_back(chain_of(w, h, 6));
				div4_job on_job = j;
				on_job.m_on = true;
				const div4_result on = div4_encode(on_job), off = div4_encode(j);
				if ((on.m_ec != basisu::basis_compressor::cECSuccess) || (on.m_basis != off.m_basis) || (on.m_ktx2 != off.m_ktx2))
					case_fail("%ux%u with supplied levels: encode failed (%u) or differs from the option-off output", w, h, (uint32_t)on.m_ec);
				const std::string expected = s ? std::string() : div4_warning(0, w, h);
				if (on.m_out != expected)
					case_fail("%ux%u with supplied levels: printed \"%s\", expected \"%s\"", w, h, on.m_out.c_str(), expected.c_str());
				if (on.m_ec == basisu::basis_compressor::cECSuccess)
					check_level_sizes(on, w, h, full_chain_levels(w, h), "supplied levels");
			}

			// HDR supplied levels: the same.
			{
				div4_job j;
				j.m_fmt = basis_tex_format::cUASTC_HDR_4x4;
				j.m_hdr.push_back(div4_hdr_image(61, 37, 1));
				j.m_hdr_chains.resize(1);
				for (uint32_t l = 1; l < full_chain_levels(61, 37); l++)
					j.m_hdr_chains[0].push_back(div4_hdr_image(basisu::maximum<uint32_t>(1, 61 >> l), basisu::maximum<uint32_t>(1, 37 >> l), l));
				div4_job on_job = j;
				on_job.m_on = true;
				const div4_result on = div4_encode(on_job), off = div4_encode(j);
				if ((on.m_ec != basisu::basis_compressor::cECSuccess) || (on.m_basis != off.m_basis) || (on.m_ktx2 != off.m_ktx2) || (on.m_out != div4_warning(0, 61, 37)))
					case_fail("HDR 61x37 with supplied levels: encode failed (%u), differs from the option-off output, or printed \"%s\"", (uint32_t)on.m_ec, on.m_out.c_str());
			}

			// The 2D extra-images form of basis_compress_internal() (extra images = levels 1+), with basis_compress_extra_params.
			{
				basisu::vector<basisu::image> src;
				src.push_back(div4_ldr_image(61, 37, 7, false));
				for (const basisu::image& img : chain_of(61, 37, 7))
					src.push_back(img);
				bytes out[2];
				std::string printed[2];
				for (uint32_t on = 0; on < 2; on++)
				{
					basisu::basis_compress_extra_params extra;
					extra.m_ensure_div4_mode = on ? basisu::ensure_div4_mode::cReplicate : basisu::ensure_div4_mode::cNone;
					size_t size = 0;
					basisu::basis_compressor::error_code ec = basisu::basis_compressor::cECSuccess;
					stdout_capture cap;
					void* p = basisu::basis_compress_internal(basis_tex_format::cUASTC_LDR_4x4, &src, nullptr, basisu::cFlagKTX2 | basisu::cFlagPrintStatus, 0.0f, &size, nullptr, -1, 0, &ec, &extra);
					printed[on] = div4_lines(cap.finish());
					if (p)
					{
						out[on].resize(size);
						memcpy(out[on].data(), p, size);
						basisu::basis_free_data(p);
					}
				}
				if ((!out[0].size()) || (out[0] != out[1]))
					case_fail("extra-images form: encode failed or the option changed the output");
				if ((printed[0] != "") || (printed[1] != div4_warning(0, 61, 37)))
					case_fail("extra-images form: printed \"%s\" / \"%s\"", printed[0].c_str(), printed[1].c_str());
			}

			// A 2D .basis mixing an image with supplied levels and a plain image: only the plain one is padded. Once any image has supplied levels,
			// every image takes the supplied-levels path, so the plain image has level 0 only (today's behaviour, unchanged by the option).
			{
				div4_job j;
				j.m_fmt = basis_tex_format::cETC1S;
				j.m_ktx2 = false;
				j.m_on = true;
				j.m_ldr.push_back(div4_ldr_image(61, 37, 8, false));
				j.m_ldr.push_back(div4_ldr_image(61, 37, 9, false));
				j.m_ldr_chains.push_back(chain_of(61, 37, 8));
				j.m_ldr_chains.push_back(std::vector<basisu::image>());
				const div4_result r = div4_encode(j);
				basisu_transcoder bt;
				uint32_t w0 = 0, h0 = 0, w1 = 0, h1 = 0, tb = 0;
				if (r.m_ec != basisu::basis_compressor::cECSuccess)
					case_fail("mixed 2D .basis: encode failed: %u", (uint32_t)r.m_ec);
				else if ((!bt.get_image_level_desc(r.m_basis.data(), r.m_basis.size_u32(), 0, 0, w0, h0, tb)) || (!bt.get_image_level_desc(r.m_basis.data(), r.m_basis.size_u32(), 1, 0, w1, h1, tb)))
					case_fail("mixed 2D .basis: get_image_level_desc() failed");
				else if ((w0 != 61) || (h0 != 37) || (w1 != 64) || (h1 != 40))
					case_fail("mixed 2D .basis: images are %ux%u and %ux%u, expected 61x37 and 64x40", w0, h0, w1, h1);
				else if ((bt.get_total_image_levels(r.m_basis.data(), r.m_basis.size_u32(), 0) != 6) || (bt.get_total_image_levels(r.m_basis.data(), r.m_basis.size_u32(), 1) != 1))
					case_fail("mixed 2D .basis: level counts %u and %u, expected 6 and 1", bt.get_total_image_levels(r.m_basis.data(), r.m_basis.size_u32(), 0),
						bt.get_total_image_levels(r.m_basis.data(), r.m_basis.size_u32(), 1));
				if (r.m_out != div4_warning(0, 61, 37) + div4_msg(1, 61, 37))
					case_fail("mixed 2D .basis: printed \"%s\"", r.m_out.c_str());

				// Status output off (-quiet): the "Enlarged ..." status line goes, the skip warning stays (warnings always print), and the output is unchanged.
				div4_job q = j;
				q.m_status = false;
				const div4_result qr = div4_encode(q);
				if ((qr.m_ec != r.m_ec) || (qr.m_basis != r.m_basis) || (qr.m_out != div4_warning(0, 61, 37)))
					case_fail("mixed 2D .basis, status output off: encode %u, output %s, printed \"%s\"", (uint32_t)qr.m_ec, (qr.m_basis == r.m_basis) ? "same" : "differs", qr.m_out.c_str());

				// The same mix as a KTX2 array: rejected by the existing uniformity rules, with the option on and off (a regression check).
				div4_job a = j;
				a.m_type = basist::cBASISTexType2DArray;
				a.m_ktx2 = true;
				const div4_result ra = div4_encode(a);
				a.m_on = false;
				const div4_result rb = div4_encode(a);
				if ((ra.m_ec == basisu::basis_compressor::cECSuccess) || (ra.m_ec != rb.m_ec))
					case_fail("mixed KTX2 array: error %u with the option on, %u off (expected the same failure)", (uint32_t)ra.m_ec, (uint32_t)rb.m_ec);
			}
			case_end();
		}

		// ---- div4/edges
		if (case_begin("div4/edges"))
		{
			// Too wide, and zero size: still clean failures (the padding comes after the size checks).
			for (uint32_t t = 0; t < 2; t++)
			{
				div4_job j;
				j.m_fmt = basis_tex_format::cETC1S;
				j.m_on = true;
				j.m_ldr.push_back(t ? basisu::image() : div4_ldr_image(16385, 1, 1, false));
				const div4_result r = div4_encode(j);
				if (r.m_ec != basisu::basis_compressor::cECFailedReadingSourceImages)
					case_fail("%s input: error %u, expected cECFailedReadingSourceImages", t ? "a 0x0" : "a 16385x1", (uint32_t)r.m_ec);
			}

			// Resampling first, then padding the resampled size.
			{
				div4_job j;
				j.m_fmt = basis_tex_format::cUASTC_LDR_4x4;
				j.m_on = true;
				j.m_mips = true;
				j.m_ldr.push_back(div4_ldr_image(50, 30, 2, false));
				j.m_setup = [](basisu::basis_compressor_params& p) { p.m_resample_width = 61; p.m_resample_height = 37; };
				const div4_result r = div4_encode(j);
				if (r.m_ec != basisu::basis_compressor::cECSuccess)
					case_fail("resample + pad: encode failed: %u", (uint32_t)r.m_ec);
				else
				{
					check_level_sizes(r, 64, 40, 7, "resample + pad");
					// One line: "from" is the size before the resample (50x30), as in the "Resized" line, and the resample is described in it.
					if (r.m_out != "Resampled and padded source image 0 from 50x30 to 64x40: -resample 61 37 (tent filter, scale 1.0, clamped edges, plain-value filtering (no sRGB conversion), 4 channels (opaque)), "
						"then padded to multiples of 4 by duplicating the last column and row (no filtering)\n")
						case_fail("resample + pad: printed \"%s\"", r.m_out.c_str());
				}
			}

			// Supplied levels + resampling still fail (the per-image warning may print first).
			{
				div4_job j;
				j.m_fmt = basis_tex_format::cUASTC_LDR_4x4;
				j.m_on = true;
				j.m_ldr.push_back(div4_ldr_image(61, 37, 2, false));
				j.m_ldr_chains.resize(1);
				j.m_ldr_chains[0].push_back(div4_ldr_image(30, 18, 3, false));
				j.m_setup = [](basisu::basis_compressor_params& p) { p.m_resample_factor = 0.5f; };
				const div4_result r = div4_encode(j);
				if (r.m_ec != basisu::basis_compressor::cECFailedReadingSourceImages)
					case_fail("supplied levels + resample: error %u, expected cECFailedReadingSourceImages", (uint32_t)r.m_ec);
			}

			// HDR KTXmapRange: an image too bright for ASTC HDR is scaled, and the key is the same with the option (the scale comes from the
			// unpadded image; edge duplication can't change its maximum).
			{
				div4_job j;
				j.m_fmt = basis_tex_format::cUASTC_HDR_4x4;
				j.m_on = true;
				j.m_hdr.push_back(div4_hdr_image(61, 37, 1, 200000.0f));
				div4_job off_job = j;
				off_job.m_on = false;
				const div4_result on = div4_encode(j), off = div4_encode(off_job);
				ktx2_transcoder ta, tb;
				const basisu::uint8_vec* pa = nullptr, * pb = nullptr;
				if ((on.m_ec != basisu::basis_compressor::cECSuccess) || (off.m_ec != basisu::basis_compressor::cECSuccess) ||
					(!ta.init(on.m_ktx2.data(), on.m_ktx2.size_u32())) || (!tb.init(off.m_ktx2.data(), off.m_ktx2.size_u32())))
					case_fail("HDR KTXmapRange: encode failed");
				else if ((pa = ta.find_key("KTXmapRange")) == nullptr)
					case_fail("HDR KTXmapRange: no KTXmapRange key (the image wasn't scaled, so the case proves nothing)");
				else if (((pb = tb.find_key("KTXmapRange")) == nullptr) || (*pa != *pb))
					case_fail("HDR KTXmapRange: the key differs with the option on");
			}
			case_end();
		}

		// ---- div4/dds_files
		if (case_begin("div4/dds_files"))
		{
			// Real .DDS input files (m_read_source_images, as the CLI reads them): a mipless 61x37 file is padded, and the message names the file;
			// a 61x37 file with its own mips isn't padded and gets the warning, naming the file. read_dds_source_images() clears
			// m_source_filenames, so this is the path that used to print no name.
			const basisu::image src = div4_ldr_image(61, 37, 12, false);
			std::vector<basisu::image> chain;
			for (uint32_t l = 1; l < full_chain_levels(61, 37); l++)
				chain.push_back(div4_ldr_image(basisu::maximum<uint32_t>(1, 61 >> l), basisu::maximum<uint32_t>(1, 37 >> l), 12 + l, false));

			for (uint32_t mipped = 0; mipped < 2; mipped++)
			{
				std::vector<const basisu::image*> levels(1, &src);
				if (mipped)
					for (const basisu::image& img : chain)
						levels.push_back(&img);

				const std::string path = div4_temp_dir() + basisu::string_format(mipped ? "basisu_api_test_div4_%lu_61x37_mips.dds" : "basisu_api_test_div4_%lu_61x37.dds", div4_pid());
				if (!write_rgba8_dds(path, levels))
				{
					case_skip("can't write a .dds file in the temp directory");
					break;
				}

				div4_job j;
				j.m_fmt = basis_tex_format::cUASTC_LDR_4x4;
				j.m_on = true;
				j.m_setup = [&path](basisu::basis_compressor_params& p) { p.m_read_source_images = true; p.m_source_filenames.push_back(path); };
				const div4_result r = div4_encode(j);
				const char* pWhat = mipped ? "mipped .dds" : "mipless .dds";
				if (r.m_ec != basisu::basis_compressor::cECSuccess)
				{
					case_fail("%s: encode failed: %u (printed \"%s\")", pWhat, (uint32_t)r.m_ec, r.m_out.c_str());
					continue;
				}

				const std::string expected = mipped ?
					basisu::string_format("Warning: -ensure_divisible_by_4_replicate skipped for source image 0 \"%s\" (61x37): it has its own mipmap levels, which can't be padded\n", path.c_str()) :
					basisu::string_format("Enlarged source image 0 \"%s\" from 61x37 to 64x40: padded to multiples of 4 by duplicating the last column and row (no filtering)\n", path.c_str());
				if (r.m_out != expected)
					case_fail("%s: printed \"%s\", expected \"%s\"", pWhat, r.m_out.c_str(), expected.c_str());

				// The same image (and levels) from memory with the option on: the output from the file is identical.
				div4_job m;
				m.m_fmt = j.m_fmt;
				m.m_on = true;
				m.m_ldr.push_back(src);
				if (mipped)
					m.m_ldr_chains.push_back(chain);
				const div4_result mr = div4_encode(m);
				if ((mr.m_ec != basisu::basis_compressor::cECSuccess) || (mr.m_basis != r.m_basis) || (mr.m_ktx2 != r.m_ktx2))
					case_fail("%s: the output differs from the same image encoded from memory", pWhat);

				if (mipped)
					check_level_sizes(r, 61, 37, full_chain_levels(61, 37), pWhat);
				else
					check_level_sizes(r, 64, 40, 1, pWhat);
			}
			case_end();
		}

		// ---- div4/capi
		if (case_begin("div4/capi"))
		{
			const uint64_t params = bu_new_comp_params();
			if (bu_comp_params_get_option_u32(params, BU_OPT_ENSURE_DIV4_MODE) != BU_ENSURE_DIV4_NONE)
				case_fail("the default isn't 0");
			if ((!bu_comp_params_set_option_u32(params, BU_OPT_ENSURE_DIV4_MODE, BU_ENSURE_DIV4_REPLICATE)) || (bu_comp_params_get_option_u32(params, BU_OPT_ENSURE_DIV4_MODE) != 1))
				case_fail("set 1 / get failed");
			if ((bu_comp_params_set_option_u32(params, BU_OPT_ENSURE_DIV4_MODE, (uint32_t)basisu::ensure_div4_mode::cTotal)) || (bu_comp_params_get_option_u32(params, BU_OPT_ENSURE_DIV4_MODE) != 1))
				case_fail("the value %u was accepted, or changed the setting", (uint32_t)basisu::ensure_div4_mode::cTotal);
			if ((!bu_comp_params_set_option_u32(params, BU_OPT_ENSURE_DIV4_MODE, 0)) || (bu_comp_params_get_option_u32(params, BU_OPT_ENSURE_DIV4_MODE) != 0))
				case_fail("set 0 / get failed");
			bu_comp_params_set_option_u32(params, BU_OPT_ENSURE_DIV4_MODE, 1);
			if ((!bu_comp_params_clear(params)) || (bu_comp_params_get_option_u32(params, BU_OPT_ENSURE_DIV4_MODE) != 0))
				case_fail("bu_comp_params_clear() didn't reset it");
			if ((BU_OPT_ENSURE_DIV4_MODE != 9) || (BU_OPT_TOTAL != 10) || (bu_comp_params_set_option_u32(params, BU_OPT_TOTAL, 0)))
				case_fail("the id isn't 9 / BU_OPT_TOTAL isn't 10, or BU_OPT_TOTAL was accepted");

			// Encodes through the C API (a plain image, and one with supplied levels) with the option on and off.
			const basisu::image img = div4_ldr_image(61, 37, 11, false);
			bytes out[2][2];
			std::string printed[2][2];
			for (uint32_t chain = 0; chain < 2; chain++)
				for (uint32_t on = 0; on < 2; on++)
				{
					bu_comp_params_clear(params);
					const uint64_t ofs = bu_alloc((uint64_t)img.get_total_pixels() * 4);
					memcpy((void*)(uintptr_t)ofs, img.get_ptr(), (size_t)img.get_total_pixels() * 4);
					bool ok = bu_comp_params_set_image_rgba32(params, 0, ofs, 61, 37, 61 * 4) && bu_comp_params_set_option_u32(params, BU_OPT_ENSURE_DIV4_MODE, on);
					std::vector<uint64_t> level_ofs;
					if (chain)
						for (uint32_t l = 1; l < full_chain_levels(61, 37); l++)
						{
							const basisu::image li = div4_ldr_image(basisu::maximum<uint32_t>(1, 61 >> l), basisu::maximum<uint32_t>(1, 37 >> l), 11 + l, false);
							const uint64_t lo = bu_alloc((uint64_t)li.get_total_pixels() * 4);
							memcpy((void*)(uintptr_t)lo, li.get_ptr(), (size_t)li.get_total_pixels() * 4);
							level_ofs.push_back(lo);
							ok = ok && bu_comp_params_set_image_level_rgba32(params, 0, l, lo, li.get_width(), li.get_height(), li.get_width() * 4);
						}
					stdout_capture cap;
					ok = ok && bu_compress_texture(params, (uint32_t)basis_tex_format::cXUASTC_LDR_6x6, 75, 1, (uint64_t)BU_COMP_FLAGS_KTX2_OUTPUT | BU_COMP_FLAGS_THREADED | BU_COMP_FLAGS_PRINT_STATUS | (chain ? 0 : BU_COMP_FLAGS_GEN_MIPS_CLAMP), 0.0f);
					printed[chain][on] = div4_lines(cap.finish());
					if (ok)
					{
						out[chain][on].resize((size_t)bu_comp_params_get_comp_data_size(params));
						memcpy(out[chain][on].data(), (const void*)(uintptr_t)bu_comp_params_get_comp_data_ofs(params), out[chain][on].size());
					}
					else
						case_fail("C API encode failed (supplied levels %u, option %u)", chain, on);
					bu_free(ofs);
					for (uint64_t lo : level_ofs)
						bu_free(lo);
				}
			uint32_t w, h, l;
			ktx2_header_size(out[0][1], w, h, l);
			if ((w != 64) || (h != 40) || (l != 7))
				case_fail("C API, option on: KTX2 is %ux%u with %u levels, expected 64x40 with 7", w, h, l);
			if (printed[0][1] != div4_msg(0, 61, 37))
				case_fail("C API, option on: printed \"%s\"", printed[0][1].c_str());
			ktx2_header_size(out[0][0], w, h, l);
			if ((w != 61) || (h != 37) || printed[0][0].size())
				case_fail("C API, option off: KTX2 is %ux%u, or it printed \"%s\"", w, h, printed[0][0].c_str());
			if ((!out[1][0].size()) || (out[1][0] != out[1][1]))
				case_fail("C API with supplied levels: the option changed the output");
			if ((printed[1][0].size()) || (printed[1][1] != div4_warning(0, 61, 37)))
				case_fail("C API with supplied levels: printed \"%s\" / \"%s\"", printed[1][0].c_str(), printed[1][1].c_str());
			bu_delete_comp_params(params);
			case_end();
		}
	}

	// ======== Group div4resize: m_ensure_div4_mode cResize (CLI -ensure_divisible_by_4_resize, C API BU_ENSURE_DIV4_RESIZE). Each image without
	// supplied mipmap levels is resampled to the next multiple of 4 per axis (m_resample_filter, default tent; HDR always tent; edges clamped,
	// or wrapped with m_mip_wrapping),
	// in one pass with -resample/-resample_factor. The reference is the same image_resample() call made in memory (rs_ref_ldr/_hdr()).

	// A "Resized" line as div4_lines() keeps it (cut before the filter details). pRequest: the -resample/-resample_factor part, e.g. "-resample 122 74".
	static std::string rs_msg(uint32_t index, uint32_t w0, uint32_t h0, uint32_t w, uint32_t h, const char* pName = nullptr, const char* pRequest = nullptr)
	{
		const std::string req = pRequest ? (std::string(pRequest) + " ") : std::string();
		if (pName)
			return basisu::string_format("Resized source image %u \"%s\" from %ux%u to %ux%u: %srounded up to multiples of 4\n", index, pName, w0, h0, w, h, req.c_str());
		return basisu::string_format("Resized source image %u from %ux%u to %ux%u: %srounded up to multiples of 4\n", index, w0, h0, w, h, req.c_str());
	}

	static std::string rs_warning(uint32_t index, uint32_t w, uint32_t h)
	{
		return basisu::string_format("Warning: -ensure_divisible_by_4_resize skipped for source image %u (%ux%u): it has its own mipmap levels, which can't be resized\n", index, w, h);
	}

	static const char* const RS_HDR_FILTER_WARNING = "Warning: -resample_filter \"kaiser\" ignored for HDR images: HDR resampling always uses tent\n";

	// The encoder's resize, made in memory: image_resample() with the filter, kernel scale 1.0, 4 components (LDR in linear light when
	// perceptual), as resample_source_ldr()/_hdr() in basisu_comp.cpp do. wrap: wrapped edges (the resize with m_mip_wrapping), else clamped.
	static basisu::image rs_ref_ldr(const basisu::image& src, uint32_t w, uint32_t h, bool perceptual, const char* pFilter = "tent", bool wrap = false)
	{
		basisu::image dst(w, h);
		if (!basisu::image_resample(src, dst, perceptual, pFilter, 1.0f, wrap, 0, 4))
			case_fail("image_resample() failed: %ux%u -> %ux%u (%s)", src.get_width(), src.get_height(), w, h, pFilter);
		return dst;
	}

	static basisu::imagef rs_ref_hdr(const basisu::imagef& src, uint32_t w, uint32_t h, bool wrap = false)
	{
		basisu::imagef dst(w, h);
		if (!basisu::image_resample(src, dst, "tent", 1.0f, wrap, 0, 4))
			case_fail("image_resample() (HDR) failed: %ux%u -> %ux%u", src.get_width(), src.get_height(), w, h);
		return dst;
	}

	static div4_job rs_job(basis_tex_format fmt)
	{
		div4_job j;
		j.m_fmt = fmt;
		j.m_on = true;
		j.m_kind = basisu::ensure_div4_mode::cResize;
		return j;
	}

	// The same job with the mode off and every source image already resized in memory (perceptual must match the encode's m_perceptual).
	static div4_result rs_encode_preresized(div4_job j, bool perceptual, const char* pFilter = "tent")
	{
		j.m_on = false;
		for (basisu::image& img : j.m_ldr)
			if ((img.get_width() | img.get_height()) & 3)
				img = rs_ref_ldr(img, ceil4(img.get_width()), ceil4(img.get_height()), perceptual, pFilter);
		for (basisu::imagef& img : j.m_hdr)
			if ((img.get_width() | img.get_height()) & 3)
				img = rs_ref_hdr(img, ceil4(img.get_width()), ceil4(img.get_height()));
		return div4_encode(j);
	}

	// cResize vs the in-memory pre-resized mode-off encode: byte-identical .basis and .ktx2, one "Resized" line per resized image (nothing with
	// the mode off), and the level sizes.
	static void check_rs_identity(const div4_job& j, bool perceptual, uint32_t w, uint32_t h, uint32_t num_levels, const char* pWhat, const char* pFilter = "tent",
		const std::string& prefix = std::string())
	{
		const div4_result on = div4_encode(j), off = rs_encode_preresized(j, perceptual, pFilter);
		if ((on.m_ec != basisu::basis_compressor::cECSuccess) || (off.m_ec != basisu::basis_compressor::cECSuccess))
		{
			case_fail("%s: encode failed (resize %u, pre-resized off %u)", pWhat, (uint32_t)on.m_ec, (uint32_t)off.m_ec);
			return;
		}
		if (on.m_basis != off.m_basis)
			case_fail("%s: the .basis output differs from the pre-resized source's", pWhat);
		if (j.m_ktx2 && ((!on.m_ktx2.size()) || (on.m_ktx2 != off.m_ktx2)))
			case_fail("%s: the .ktx2 output differs from the pre-resized source's", pWhat);
		std::string expected(prefix);
		const uint32_t n = (uint32_t)(j.m_ldr.size() ? j.m_ldr.size() : j.m_hdr.size());
		for (uint32_t i = 0; i < n; i++)
		{
			const uint32_t iw = j.m_ldr.size() ? j.m_ldr[i].get_width() : j.m_hdr[i].get_width();
			const uint32_t ih = j.m_ldr.size() ? j.m_ldr[i].get_height() : j.m_hdr[i].get_height();
			if ((iw & 3) || (ih & 3))
				expected += rs_msg(i, iw, ih, ceil4(iw), ceil4(ih));
		}
		if (on.m_out != expected)
			case_fail("%s: printed \"%s\", expected \"%s\"", pWhat, on.m_out.c_str(), expected.c_str());
		if (off.m_out.size())
			case_fail("%s: the mode-off encode printed \"%s\"", pWhat, off.m_out.c_str());
		check_level_sizes(on, w, h, num_levels, pWhat);
	}

	// Decodes KTX2 level `level` (layer 0, face 0) to RGBA32.
	static bool decode_level(const bytes& ktx2, uint32_t level, basisu::image& img)
	{
		ktx2_transcoder t;
		ktx2_image_level_info info;
		if ((!t.init(ktx2.data(), ktx2.size_u32())) || (!t.start_transcoding()) || (!t.get_image_level_info(info, level, 0, 0)))
			return false;
		img.resize(info.m_orig_width, info.m_orig_height);
		return t.transcode_image_level(level, 0, 0, img.get_ptr(), img.get_total_pixels(), transcoder_texture_format::cTFRGBA32);
	}

	static bool rs_same(const basisu::image& a, const basisu::image& b)
	{
		if ((a.get_width() != b.get_width()) || (a.get_height() != b.get_height()))
			return false;
		for (uint32_t y = 0; y < a.get_height(); y++)
			for (uint32_t x = 0; x < a.get_width(); x++)
				if (a(x, y) != b(x, y))
					return false;
		return true;
	}

	static basisu::image rs_flip(basisu::image img)
	{
		img.flip_y();
		return img;
	}

	// A 90-degree step normal map: +X (255,128,128) on the left, +Y (128,255,128) on the right.
	static basisu::image rs_step_normals(uint32_t w, uint32_t h)
	{
		basisu::image img(w, h);
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++)
				img(x, y) = (x < w / 2) ? basisu::color_rgba(255, 128, 128, 255) : basisu::color_rgba(128, 255, 128, 255);
		return img;
	}

	// The largest |length - 1| of the image's normals (RGB in [0,255] -> [-1,1]).
	static float rs_max_normal_error(const basisu::image& img)
	{
		float m = 0.0f;
		for (uint32_t y = 0; y < img.get_height(); y++)
			for (uint32_t x = 0; x < img.get_width(); x++)
			{
				const basisu::color_rgba& c = img(x, y);
				const float nx = c.r / 127.5f - 1.0f, ny = c.g / 127.5f - 1.0f, nz = c.b / 127.5f - 1.0f;
				m = basisu::maximum(m, fabsf(sqrtf(nx * nx + ny * ny + nz * nz) - 1.0f));
			}
		return m;
	}

	void check_div4resize()
	{
		if (!group_enabled("div4resize"))
			return;

		// ---- div4resize/identity/<format>: 61x37 with generated mips -> 64x40, 7 levels; BC7/BC6H and BC1 level 0 = exactly 16x10 blocks
		{
			const basis_tex_format fmts[] = { basis_tex_format::cETC1S, basis_tex_format::cUASTC_LDR_4x4, basis_tex_format::cASTC_LDR_4x4, basis_tex_format::cXUASTC_LDR_4x4,
				basis_tex_format::cASTC_LDR_6x6, basis_tex_format::cXUASTC_LDR_6x6, basis_tex_format::cASTC_LDR_12x12, basis_tex_format::cXUASTC_LDR_12x12,
				basis_tex_format::cXUBC7, basis_tex_format::cUASTC_HDR_4x4, basis_tex_format::cASTC_HDR_6x6, basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE };
			for (basis_tex_format fmt : fmts)
			{
				if (!case_begin("div4resize/identity/%s", fmt_id(fmt).c_str()))
					continue;
				div4_job j = rs_job(fmt);
				j.m_mips = true;
				if (is_hdr_fmt(fmt))
					j.m_hdr.push_back(div4_hdr_image(61, 37, 1));
				else
					j.m_ldr.push_back(div4_ldr_image(61, 37, 1, false));
				check_rs_identity(j, false, 64, 40, 7, basis_get_tex_format_name(fmt));

				const div4_result on = div4_encode(j);
				if (on.m_ktx2.size())
				{
					const transcoder_texture_format bc = is_hdr_fmt(fmt) ? transcoder_texture_format::cTFBC6H : transcoder_texture_format::cTFBC7_RGBA;
					if (!transcode_exact_blocks(on.m_ktx2, bc, 64, 40))
						case_fail("%s: level 0 didn't transcode to BC7/BC6H into exactly 16x10 blocks", basis_get_tex_format_name(fmt));
					if ((!is_hdr_fmt(fmt)) && (!transcode_exact_blocks(on.m_ktx2, transcoder_texture_format::cTFBC1_RGB, 64, 40)))
						case_fail("%s: level 0 didn't transcode to BC1 into exactly 16x10 blocks", basis_get_tex_format_name(fmt));
				}

				// HDR: a non-tent m_resample_filter is ignored (the same output) with one warning.
				if (is_hdr_fmt(fmt))
				{
					div4_job k = j;
					k.m_setup = [](basisu::basis_compressor_params& p) { p.m_resample_filter = "kaiser"; };
					const div4_result kr = div4_encode(k);
					if ((kr.m_ec != basisu::basis_compressor::cECSuccess) || (kr.m_basis != on.m_basis) || (kr.m_ktx2 != on.m_ktx2))
						case_fail("%s: -resample_filter kaiser changed the HDR output (or failed: %u)", basis_get_tex_format_name(fmt), (uint32_t)kr.m_ec);
					if (kr.m_out != std::string(RS_HDR_FILTER_WARNING) + rs_msg(0, 61, 37, 64, 40))
						case_fail("%s: kaiser printed \"%s\"", basis_get_tex_format_name(fmt), kr.m_out.c_str());
				}
				case_end();
			}
		}

		// ---- div4resize/settings/<name>
		if (case_begin("div4resize/settings/srgb"))
		{
			// sRGB data is filtered in linear light: the encode equals the in-memory perceptual resize, and the transition texels of a black/white
			// step come out brighter than with -linear.
			basisu::image step(61, 37);
			for (uint32_t y = 0; y < 37; y++)
				for (uint32_t x = 0; x < 61; x++)
					step(x, y) = (x < 30) ? basisu::color_rgba(0, 0, 0, 255) : basisu::color_rgba(255, 255, 255, 255);
			const basisu::image s = rs_ref_ldr(step, 64, 40, true), l = rs_ref_ldr(step, 64, 40, false);
			int brighter = 0, darker = 0;
			for (uint32_t x = 0; x < 64; x++)
			{
				if (s(x, 0).g > l(x, 0).g)
					brighter++;
				else if (s(x, 0).g < l(x, 0).g)
					darker++;
			}
			vlog("  step 61 -> 64: %d transition texels brighter in sRGB, %d darker\n", brighter, darker);
			if ((!brighter) || (darker))
				case_fail("sRGB vs linear on the step: %d texels brighter, %d darker (expected some brighter, none darker)", brighter, darker);

			div4_job j = rs_job(basis_tex_format::cUASTC_LDR_4x4);
			j.m_ldr.push_back(div4_ldr_image(61, 37, 2, false));
			j.m_setup = [](basisu::basis_compressor_params& p) { p.set_srgb_options(true); };
			check_rs_identity(j, true, 64, 40, 1, "sRGB");
			div4_job lin = j;
			lin.m_setup = nullptr;
			if (div4_encode(j).m_ktx2 == div4_encode(lin).m_ktx2)
				case_fail("sRGB and linear resizes gave the same .ktx2");
			case_end();
		}

		if (case_begin("div4resize/settings/alpha"))
		{
			// Opaque input stays exactly opaque (normalized weights, clamped): no alpha in the output (ETC1S: no alpha slice). Alpha input: resized too.
			const basisu::image opaque = div4_ldr_image(61, 37, 3, false);
			for (bool perceptual : { false, true })
			{
				const basisu::image r = rs_ref_ldr(opaque, 64, 40, perceptual);
				uint32_t not_255 = 0;
				for (uint32_t y = 0; y < 40; y++)
					for (uint32_t x = 0; x < 64; x++)
						not_255 += (r(x, y).a != 255);
				if (not_255)
					case_fail("opaque %s resize: %u texels with alpha != 255", perceptual ? "sRGB" : "linear", not_255);
			}
			div4_job e = rs_job(basis_tex_format::cETC1S);
			e.m_ldr.push_back(opaque);
			const div4_result er = div4_encode(e);
			ktx2_transcoder t;
			if ((er.m_ec != basisu::basis_compressor::cECSuccess) || (!t.init(er.m_ktx2.data(), er.m_ktx2.size_u32())) || (t.get_has_alpha()))
				case_fail("ETC1S opaque resize: encode failed (%u), or the file has alpha", (uint32_t)er.m_ec);

			div4_job a = rs_job(basis_tex_format::cUASTC_LDR_4x4);
			a.m_ldr.push_back(div4_ldr_image(61, 37, 3, true));
			check_rs_identity(a, false, 64, 40, 1, "alpha");
			ktx2_transcoder ta;
			const div4_result ar = div4_encode(a);
			if ((!ta.init(ar.m_ktx2.data(), ar.m_ktx2.size_u32())) || (!ta.get_has_alpha()))
				case_fail("alpha resize: the file has no alpha");
			div4_job ae = rs_job(basis_tex_format::cETC1S);
			ae.m_mips = true;
			ae.m_ldr.push_back(div4_ldr_image(61, 37, 4, true));
			check_rs_identity(ae, false, 64, 40, 7, "ETC1S alpha");
			case_end();
		}

		if (case_begin("div4resize/settings/renorm"))
		{
			// -renorm: the normals are resized, then renormalized once (at the final size), then swizzled; no warning.
			const basisu::image src = rs_step_normals(61, 37);
			basisu::image ref = rs_ref_ldr(src, 64, 40, false);
			const float err_before = rs_max_normal_error(ref);
			ref.renormalize_normal_map();
			const float err_after = rs_max_normal_error(ref);
			vlog("  step normal map 61x37 -> 64x40: max |len-1| %f after the resize, %f renormalized\n", err_before, err_after);
			if ((err_before <= 0.077f) || (err_after > 0.077f))
				case_fail("renorm reference: max |len-1| %f before, %f after (expected > and <= 0.077)", err_before, err_after);

			div4_job j = rs_job(basis_tex_format::cUASTC_LDR_4x4);
			j.m_ldr.push_back(src);
			j.m_setup = [](basisu::basis_compressor_params& p) { p.m_renormalize = true; };
			div4_job off = j;
			off.m_on = false;
			off.m_ldr[0] = ref;
			const div4_result on = div4_encode(j), o = div4_encode(off);
			if ((on.m_ec != basisu::basis_compressor::cECSuccess) || (on.m_ktx2 != o.m_ktx2) || (on.m_basis != o.m_basis))
				case_fail("renorm: the resize differs from resize-then-renormalize (encode %u)", (uint32_t)on.m_ec);
			if (on.m_out != rs_msg(0, 61, 37, 64, 40))
				case_fail("renorm: printed \"%s\"", on.m_out.c_str());
			div4_job no = j;
			no.m_setup = nullptr;
			if (div4_encode(no).m_ktx2 == on.m_ktx2)
				case_fail("renorm: the output is the same without -renorm");

			// With a swizzle (rrrg), in a 2-image array: resized, renormalized on the source XYZ, then swizzled; only the "Resized" lines.
			basisu::image swref = ref;
			for (uint32_t y = 0; y < swref.get_height(); y++)
				for (uint32_t x = 0; x < swref.get_width(); x++)
				{
					const basisu::color_rgba c = swref(x, y);
					swref(x, y).set(c.r, c.r, c.r, c.g);
				}
			div4_job sw = j;
			sw.m_type = basist::cBASISTexType2DArray;
			sw.m_ldr.push_back(rs_step_normals(61, 37));
			sw.m_setup = [](basisu::basis_compressor_params& p) { p.m_renormalize = true; p.m_swizzle[0] = 0; p.m_swizzle[1] = 0; p.m_swizzle[2] = 0; p.m_swizzle[3] = 1; };
			div4_job swoff = sw;
			swoff.m_on = false;
			swoff.m_setup = nullptr;
			swoff.m_ldr[0] = swref;
			swoff.m_ldr[1] = swref;
			const div4_result swr = div4_encode(sw), swo = div4_encode(swoff);
			if ((swr.m_ec != basisu::basis_compressor::cECSuccess) || (swr.m_ktx2 != swo.m_ktx2) || (swr.m_basis != swo.m_basis))
				case_fail("renorm + swizzle: differs from resize, renormalize, swizzle (encode %u)", (uint32_t)swr.m_ec);
			if (swr.m_out != rs_msg(0, 61, 37, 64, 40) + rs_msg(1, 61, 37, 64, 40))
				case_fail("renorm + swizzle: printed \"%s\"", swr.m_out.c_str());
			case_end();
		}

		// The owner's case (B1): a smooth XYZ normal map, -linear, -separate_rg_to_color_alpha (rrrg), -renorm, sized up to 64x40 by
		// -resample 64 40 and by -ensure_divisible_by_4_resize. X (R) must survive: the prepared image equals the independent order (resample
		// XYZ, renormalize, swizzle), and keeps far more distinct X values than renormalizing the swizzled RRR (the old order) would.
		if (case_begin("div4resize/settings/renorm_rg_owner"))
		{
			basisu::image src(61, 37);
			for (uint32_t y = 0; y < 37; y++)
				for (uint32_t x = 0; x < 61; x++)
				{
					basisu::vec3F n(sinf(x * 0.31f) * 0.5f + cosf(y * 0.17f) * 0.3f, cosf(x * 0.13f) * 0.4f + sinf(y * 0.29f) * 0.45f, 0.0f);
					n[2] = sqrtf(basisu::maximum(0.0f, 1.0f - n[0] * n[0] - n[1] * n[1]));
					n.normalize_in_place();
					src(x, y).set((int)floorf((n[0] + 1.0f) * 127.5f + .5f), (int)floorf((n[1] + 1.0f) * 127.5f + .5f), (int)floorf((n[2] + 1.0f) * 127.5f + .5f), 255);
				}
			basisu::image ref = rs_ref_ldr(src, 64, 40, false);
			ref.renormalize_normal_map();
			basisu::image old_order = rs_ref_ldr(src, 64, 40, false);	// the old order's result: renormalize the swizzled RRR
			for (uint32_t y = 0; y < 40; y++)
				for (uint32_t x = 0; x < 64; x++)
				{
					const basisu::color_rgba c = ref(x, y);
					ref(x, y).set(c.r, c.r, c.r, c.g);
					const basisu::color_rgba o = old_order(x, y);
					old_order(x, y).set(o.r, o.r, o.r, o.g);
				}
			old_order.renormalize_normal_map();
			auto distinct_r = [](const basisu::image& img) {
				bool seen[256] = { };
				uint32_t n = 0;
				for (uint32_t y = 0; y < img.get_height(); y++)
					for (uint32_t x = 0; x < img.get_width(); x++)
						if (!seen[img(x, y).r]) { seen[img(x, y).r] = true; n++; }
				return n;
			};
			vlog("  owner case: distinct X values %u (new order), %u (old order)\n", distinct_r(ref), distinct_r(old_order));
			if ((distinct_r(ref) < 150) || (distinct_r(old_order) * 4 > distinct_r(ref)))
				case_fail("owner case reference: distinct X %u (new order) vs %u (old order): the case proves nothing", distinct_r(ref), distinct_r(old_order));

			for (int resample = 0; resample < 2; resample++)
			{
				div4_job j = rs_job(basis_tex_format::cUASTC_LDR_4x4);
				j.m_on = (resample == 0);
				j.m_ldr.push_back(src);
				j.m_setup = [resample](basisu::basis_compressor_params& p) {
					p.m_renormalize = true; p.m_swizzle[0] = 0; p.m_swizzle[1] = 0; p.m_swizzle[2] = 0; p.m_swizzle[3] = 1;
					if (resample) { p.m_resample_width = 64; p.m_resample_height = 40; } };
				div4_job o = j;
				o.m_on = false;
				o.m_setup = nullptr;
				o.m_ldr[0] = ref;
				const div4_result a = div4_encode(j), b = div4_encode(o);
				if ((a.m_ec != basisu::basis_compressor::cECSuccess) || (a.m_ktx2 != b.m_ktx2) || (a.m_basis != b.m_basis))
					case_fail("owner case (%s): differs from resample XYZ, renormalize, swizzle (encode %u)", resample ? "-resample 64 40" : "resize", (uint32_t)a.m_ec);
			}
			case_end();
		}

		// ---- div4resize/status_lines: the full "Resized"/"Resampled"/"Enlarged" lines (what the resample really did), one per image, and
		// the narrow-kernel retry warning (once per output file, naming the option).
		if (case_begin("div4resize/status_lines"))
		{
			const std::string tail_srgb_opaque = ", clamped edges, linear-light (sRGB) filtering, 4 channels (opaque)\n";
			const std::string tail_lin_opaque = ", clamped edges, plain-value filtering (no sRGB conversion), 4 channels (opaque)\n";
			struct sl_case
			{
				const char* m_pWhat;
				div4_job m_job;
				std::string m_expected;
			};
			std::vector<sl_case> cases;
			auto add = [&](const char* pWhat, bool on, basisu::ensure_div4_mode kind, bool hdr, uint32_t w, uint32_t h, bool alpha,
				const std::function<void(basisu::basis_compressor_params&)>& setup, const std::string& expected, uint32_t images = 1)
			{
				sl_case c;
				c.m_pWhat = pWhat;
				c.m_job = rs_job(hdr ? basis_tex_format::cUASTC_HDR_4x4 : basis_tex_format::cUASTC_LDR_4x4);
				c.m_job.m_on = on;
				c.m_job.m_kind = kind;
				if (images > 1)
					c.m_job.m_type = basist::cBASISTexType2DArray;
				for (uint32_t i = 0; i < images; i++)
				{
					if (hdr)
						c.m_job.m_hdr.push_back(div4_hdr_image(w, h, 3 + i));
					else
						c.m_job.m_ldr.push_back(div4_ldr_image(w, h, 5 + i, alpha));
				}
				c.m_job.m_setup = setup;
				c.m_expected = expected;
				cases.push_back(c);
			};
			const basisu::ensure_div4_mode RS = basisu::ensure_div4_mode::cResize, RP = basisu::ensure_div4_mode::cReplicate;
			const std::string head = "Resized source image 0 from 61x37 to 64x40: rounded up to multiples of 4; ";

			add("sRGB", true, RS, false, 61, 37, false, [](basisu::basis_compressor_params& p) { p.set_srgb_options(true); },
				head + "tent filter, scale 1.0" + tail_srgb_opaque);
			add("linear alpha", true, RS, false, 61, 37, true, nullptr,
				head + "tent filter, scale 1.0, clamped edges, plain-value filtering (no sRGB conversion), 4 channels (alpha resampled)\n");
			add("alpha forced opaque", true, RS, false, 61, 37, true, [](basisu::basis_compressor_params& p) { p.m_check_for_alpha = false; },
				head + "tent filter, scale 1.0, clamped edges, plain-value filtering (no sRGB conversion), 4 channels (alpha then set to 255)\n");
			add("renorm rrrg", true, RS, false, 61, 37, false, [](basisu::basis_compressor_params& p) {
					p.m_renormalize = true; p.m_swizzle[0] = 0; p.m_swizzle[1] = 0; p.m_swizzle[2] = 0; p.m_swizzle[3] = 1; },
				head + "tent filter, scale 1.0, clamped edges, plain-value filtering (no sRGB conversion), 4 channels, normals re-normalized, then swizzled rrrg\n");
			add("HDR", true, RS, true, 61, 37, false, nullptr,
				head + "tent filter (HDR always tent), scale 1.0, clamped edges, linear float filtering, 4 channels (HDR alpha is always 1.0)\n");
			add("wrap", true, RS, false, 61, 37, false, [](basisu::basis_compressor_params& p) { p.m_mip_wrapping = true; },
				head + "tent filter, scale 1.0, wrapped edges, plain-value filtering (no sRGB conversion), 4 channels (opaque)\n");
			add("HDR wrap", true, RS, true, 61, 37, false, [](basisu::basis_compressor_params& p) { p.m_mip_wrapping = true; },
				head + "tent filter (HDR always tent), scale 1.0, wrapped edges, linear float filtering, 4 channels (HDR alpha is always 1.0)\n");
			add("-resample + resize, wrap", true, RS, false, 61, 37, false, [](basisu::basis_compressor_params& p) { p.m_resample_width = 122; p.m_resample_height = 74; p.m_mip_wrapping = true; },
				"Resized source image 0 from 61x37 to 124x76: -resample 122 74 rounded up to multiples of 4; tent filter, scale 1.0, wrapped edges, plain-value filtering (no sRGB conversion), 4 channels (opaque)\n");
			add("-resample 128 80 (no rounding) + resize, wrap", true, RS, false, 61, 37, false, [](basisu::basis_compressor_params& p) { p.m_resample_width = 128; p.m_resample_height = 80; p.m_mip_wrapping = true; },
				"Resampled source image 0 from 61x37 to 128x80: -resample 128 80; tent filter, scale 1.0, wrapped edges, plain-value filtering (no sRGB conversion), 4 channels (opaque)\n");
			add("-resample + replicate, wrap", true, RP, false, 122, 74, false, [](basisu::basis_compressor_params& p) { p.m_resample_width = 61; p.m_resample_height = 37; p.m_mip_wrapping = true; },
				"Resampled and padded source image 0 from 122x74 to 64x40: -resample 61 37 (tent filter, scale 1.0, clamped edges, plain-value filtering (no sRGB conversion), 4 channels (opaque)), then padded to multiples of 4 by duplicating the last column and row (no filtering)\n");
			add("plain -resample_factor, wrap", false, RS, false, 122, 74, false, [](basisu::basis_compressor_params& p) { p.m_resample_factor = 0.5f; p.m_mip_wrapping = true; },
				"Resampled source image 0 from 122x74 to 61x37: -resample_factor 0.5 (61x37); tent filter, scale 1.0" + tail_lin_opaque);
			add("kaiser 1.5", true, RS, false, 61, 37, false, [](basisu::basis_compressor_params& p) { p.m_resample_filter = "kaiser"; p.m_resample_filter_scale = 1.5f; },
				head + "kaiser filter, scale 1.5" + tail_lin_opaque);
			add("-resample + resize", true, RS, false, 61, 37, false, [](basisu::basis_compressor_params& p) { p.m_resample_width = 122; p.m_resample_height = 74; },
				"Resized source image 0 from 61x37 to 124x76: -resample 122 74 rounded up to multiples of 4; tent filter, scale 1.0" + tail_lin_opaque);
			add("-resample_factor + resize", true, RS, false, 122, 74, false, [](basisu::basis_compressor_params& p) { p.m_resample_factor = 0.5f; },
				"Resized source image 0 from 122x74 to 64x40: -resample_factor 0.5 (61x37) rounded up to multiples of 4; tent filter, scale 1.0" + tail_lin_opaque);
			add("narrow kernel retry, 2 images", true, RS, false, 122, 74, false, [](basisu::basis_compressor_params& p) {
					p.m_resample_width = 61; p.m_resample_height = 37; p.m_resample_filter_scale = 0.000125f; },
				std::string("Warning: -resample_filter_scale 0.000125 is too narrow to resample source image 0 from 122x74 to 64x40 (no source pixels fall under ") +
				"the \"tent\" kernel); retrying with kernel scale 1.0 (shown once)\n" +
				"Resized source image 0 from 122x74 to 64x40: -resample 61 37 rounded up to multiples of 4; tent filter, scale 1.0 (0.000125 was too narrow)" + tail_lin_opaque +
				"Resized source image 1 from 122x74 to 64x40: -resample 61 37 rounded up to multiples of 4; tent filter, scale 1.0 (0.000125 was too narrow)" + tail_lin_opaque, 2);
			add("plain -resample_factor", false, RS, false, 122, 74, false, [](basisu::basis_compressor_params& p) { p.m_resample_factor = 0.5f; },
				"Resampled source image 0 from 122x74 to 61x37: -resample_factor 0.5 (61x37); tent filter, scale 1.0" + tail_lin_opaque);
			add("plain -resample, same size", false, RS, false, 61, 37, false, [](basisu::basis_compressor_params& p) { p.m_resample_width = 61; p.m_resample_height = 37; },
				"Resampled source image 0 from 61x37 to 61x37: -resample 61 37; same size as the source, copied without filtering\n");
			add("-resample + replicate", true, RP, false, 122, 74, false, [](basisu::basis_compressor_params& p) { p.m_resample_width = 61; p.m_resample_height = 37; },
				"Resampled and padded source image 0 from 122x74 to 64x40: -resample 61 37 (tent filter, scale 1.0, clamped edges, plain-value filtering (no sRGB conversion), 4 channels (opaque)), then padded to multiples of 4 by duplicating the last column and row (no filtering)\n");
			add("-resample_factor + replicate, renorm", true, RP, false, 122, 74, false, [](basisu::basis_compressor_params& p) { p.m_resample_factor = 0.5f; p.m_renormalize = true; },
				"Resampled and padded source image 0 from 122x74 to 64x40: -resample_factor 0.5 to 61x37 (tent filter, scale 1.0, clamped edges, plain-value filtering (no sRGB conversion), 4 channels (opaque)), then padded to multiples of 4 by duplicating the last column and row (no filtering), normals re-normalized\n");
			add("HDR swizzle", true, RS, true, 61, 37, false, [](basisu::basis_compressor_params& p) { p.m_swizzle[0] = 1; p.m_swizzle[1] = 2; p.m_swizzle[2] = 0; p.m_swizzle[3] = 3; },
				head + "tent filter (HDR always tent), scale 1.0, clamped edges, linear float filtering, 4 channels (HDR alpha is always 1.0), then swizzled gbr, alpha 1.0\n");
			add("replicate", true, RP, false, 61, 37, false, nullptr,
				"Enlarged source image 0 from 61x37 to 64x40: padded to multiples of 4 by duplicating the last column and row (no filtering)\n");

			for (const sl_case& c : cases)
			{
				const div4_result r = div4_encode(c.m_job);
				if (r.m_ec != basisu::basis_compressor::cECSuccess)
					case_fail("%s: encode failed (%u)", c.m_pWhat, (uint32_t)r.m_ec);
				else if (r.m_out_full != c.m_expected)
					case_fail("%s: printed\n\"%s\"\nexpected\n\"%s\"", c.m_pWhat, r.m_out_full.c_str(), c.m_expected.c_str());
				div4_job q = c.m_job;
				q.m_status = false;
				const div4_result qr = div4_encode(q);
				const bool want_warning = (c.m_expected.compare(0, 9, "Warning: ") == 0);
				if ((qr.m_ec != r.m_ec) || (qr.m_basis != r.m_basis) || (qr.m_ktx2 != r.m_ktx2) ||
					(qr.m_out_full != (want_warning ? c.m_expected.substr(0, c.m_expected.find('\n') + 1) : std::string())))
					case_fail("%s: without status output: a different output, or printed \"%s\"", c.m_pWhat, qr.m_out_full.c_str());
			}
			case_end();
		}

		if (case_begin("div4resize/settings/solid"))
		{
			// A solid linear LDR image stays exact; sRGB LDR and HDR solids: the spread is only reported (expected <= 1 LSB / tiny).
			const basisu::color_rgba colors[] = { { 100, 150, 200, 255 }, { 0, 0, 0, 255 }, { 255, 255, 255, 255 }, { 13, 77, 251, 128 } };
			uint32_t srgb_max_spread = 0;
			for (const basisu::color_rgba& c : colors)
			{
				basisu::image solid(61, 37);
				solid.set_all(c);
				for (bool perceptual : { false, true })
				{
					const basisu::image r = rs_ref_ldr(solid, 64, 40, perceptual);
					uint32_t spread = 0;
					for (uint32_t y = 0; y < 40; y++)
						for (uint32_t x = 0; x < 64; x++)
							for (uint32_t k = 0; k < 4; k++)
								spread = basisu::maximum<uint32_t>(spread, (uint32_t)abs((int)r(x, y)[k] - (int)c[k]));
					if (perceptual)
						srgb_max_spread = basisu::maximum(srgb_max_spread, spread);
					else if (spread)
						case_fail("solid linear (%u,%u,%u,%u): off by up to %u", c.r, c.g, c.b, c.a, spread);
				}
			}
			basisu::imagef hsolid(61, 37);
			hsolid.set_all(basisu::vec4F(3.25f, 0.125f, 70.0f, 1.0f));
			const basisu::imagef hr = rs_ref_hdr(hsolid, 64, 40);
			float hdr_rel = 0.0f;
			bool hdr_finite = true;
			for (uint32_t y = 0; y < 40; y++)
				for (uint32_t x = 0; x < 64; x++)
					for (uint32_t k = 0; k < 3; k++)
					{
						const float rel = fabsf(hr(x, y)[k] - hsolid(0, 0)[k]) / hsolid(0, 0)[k];
						if (!std::isfinite(rel))
							hdr_finite = false;
						else if (rel > hdr_rel)
							hdr_rel = rel;
					}
			vlog("  solids 61x37 -> 64x40: sRGB LDR max spread %u LSB, HDR max relative error %g\n", srgb_max_spread, hdr_rel);
			if (srgb_max_spread > 1)
				case_fail("solid sRGB LDR max spread %u LSB > 1", srgb_max_spread);
			if ((!hdr_finite) || (!std::isfinite(hdr_rel)) || (!(hdr_rel <= 1e-4f)))
				case_fail("solid HDR max relative error %g (finite=%u) exceeds 1e-4", hdr_rel, (uint32_t)hdr_finite);
			case_end();
		}

		if (case_begin("div4resize/settings/y_flip"))
		{
			// -y_flip, then the resize: the same as an image that is flipped, resized and flipped back, encoded with -y_flip and the mode off.
			const basisu::image src = div4_ldr_image(61, 37, 5, false);
			div4_job j = rs_job(basis_tex_format::cUASTC_LDR_4x4);
			j.m_ldr.push_back(src);
			j.m_setup = [](basisu::basis_compressor_params& p) { p.m_y_flip = true; };
			div4_job off = j;
			off.m_on = false;
			off.m_ldr[0] = rs_flip(rs_ref_ldr(rs_flip(src), 64, 40, false));
			const div4_result on = div4_encode(j), o = div4_encode(off);
			if ((on.m_ec != basisu::basis_compressor::cECSuccess) || (on.m_ktx2 != o.m_ktx2) || (on.m_basis != o.m_basis))
				case_fail("y_flip: the output differs from flip, resize (encode %u)", (uint32_t)on.m_ec);
			case_end();
		}

		if (case_begin("div4resize/settings/mip_wrapping"))
		{
			// The resize follows m_mip_wrapping (default clamp): the default equals an explicit m_mip_wrapping = false encode and the clamped
			// in-memory resize; m_mip_wrapping = true equals the wrapped in-memory resize (encoded with the mode off and m_mip_wrapping = true,
			// so the mips wrap too), and its level 0 differs from the clamped one. LDR and HDR.
			auto set_wrap = [](bool wrap) { return [wrap](basisu::basis_compressor_params& p) { p.m_mip_wrapping = wrap; }; };
			for (bool hdr : { false, true })
			{
				const char* pKind = hdr ? "HDR" : "LDR";
				div4_job d = rs_job(hdr ? basis_tex_format::cUASTC_HDR_4x4 : basis_tex_format::cUASTC_LDR_4x4);
				d.m_mips = true;
				if (hdr)
					d.m_hdr.push_back(div4_hdr_image(61, 37, 6));
				else
					d.m_ldr.push_back(div4_ldr_image(61, 37, 6, false));
				div4_job c = d, w = d;
				c.m_setup = set_wrap(false);
				w.m_setup = set_wrap(true);
				div4_job c_ref = d, w_ref = w;
				c_ref.m_on = false;
				w_ref.m_on = false;
				if (hdr)
				{
					c_ref.m_hdr[0] = rs_ref_hdr(d.m_hdr[0], 64, 40, false);
					w_ref.m_hdr[0] = rs_ref_hdr(d.m_hdr[0], 64, 40, true);
				}
				else
				{
					c_ref.m_ldr[0] = rs_ref_ldr(d.m_ldr[0], 64, 40, false, "tent", false);
					w_ref.m_ldr[0] = rs_ref_ldr(d.m_ldr[0], 64, 40, false, "tent", true);
				}
				const div4_result rd = div4_encode(d), rc = div4_encode(c), rw = div4_encode(w), rcr = div4_encode(c_ref), rwr = div4_encode(w_ref);
				if ((rd.m_ec != basisu::basis_compressor::cECSuccess) || (rc.m_ec != basisu::basis_compressor::cECSuccess) || (rw.m_ec != basisu::basis_compressor::cECSuccess) ||
					(rcr.m_ec != basisu::basis_compressor::cECSuccess) || (rwr.m_ec != basisu::basis_compressor::cECSuccess))
				{
					case_fail("mip_wrapping %s: an encode failed", pKind);
					continue;
				}
				if ((rd.m_ktx2 != rc.m_ktx2) || (rd.m_basis != rc.m_basis))
					case_fail("mip_wrapping %s: the default differs from m_mip_wrapping = false (the default must clamp)", pKind);
				if ((rd.m_ktx2 != rcr.m_ktx2) || (rd.m_basis != rcr.m_basis))
					case_fail("mip_wrapping %s: the default differs from the clamped in-memory resize", pKind);
				if ((rw.m_ktx2 != rwr.m_ktx2) || (rw.m_basis != rwr.m_basis))
					case_fail("mip_wrapping %s: m_mip_wrapping = true differs from the wrapped in-memory resize", pKind);
				if (!hdr)
				{
					basisu::image c0, w0;
					if ((!decode_level(rc.m_ktx2, 0, c0)) || (!decode_level(rw.m_ktx2, 0, w0)))
						case_fail("mip_wrapping LDR: decode failed");
					else if (rs_same(c0, w0))
						case_fail("mip_wrapping LDR: level 0 is the same with m_mip_wrapping (the case proves nothing)");
				}
				else
				{
					// The wrapped and clamped files must differ, and so must the two in-memory resizes (so the identities above show that the
					// resize itself wraps, not only the mips).
					if (rw.m_ktx2 == rc.m_ktx2)
						case_fail("mip_wrapping HDR: m_mip_wrapping = true gave the same file as clamp");
					bool same = true;
					for (uint32_t y = 0; (y < 40) && same; y++)
						for (uint32_t x = 0; (x < 64) && same; x++)
							for (uint32_t k = 0; k < 3; k++)
								if (c_ref.m_hdr[0](x, y)[k] != w_ref.m_hdr[0](x, y)[k])
									same = false;
					if (same)
						case_fail("mip_wrapping HDR: the wrapped resize equals the clamped one (the case proves nothing)");
				}
			}

			// With -resample, the one pass follows m_mip_wrapping whether or not it rounds up: -resample 122 74 (-> 124x76) and -resample 128 80
			// (already divisible) both wrap. No mips here, so m_mip_wrapping only reaches the resample. Without the resize mode -resample always
			// clamps (resample/clamp_not_mip_wrapping in at_checks.cpp).
			{
				const basisu::image src = div4_ldr_image(61, 37, 7, false);
				div4_job up = rs_job(basis_tex_format::cUASTC_LDR_4x4);
				up.m_ldr.push_back(src);
				up.m_setup = [](basisu::basis_compressor_params& p) { p.m_resample_width = 122; p.m_resample_height = 74; p.m_mip_wrapping = true; };
				div4_job up_ref = rs_job(basis_tex_format::cUASTC_LDR_4x4);
				up_ref.m_on = false;
				up_ref.m_ldr.push_back(rs_ref_ldr(src, 124, 76, false, "tent", true));
				const div4_result ru = div4_encode(up), rur = div4_encode(up_ref);
				if ((ru.m_ec != basisu::basis_compressor::cECSuccess) || (ru.m_ktx2 != rur.m_ktx2) || (ru.m_basis != rur.m_basis))
					case_fail("mip_wrapping: -resample 122 74 + resize differs from the wrapped one-pass 124x76 resize (encode %u)", (uint32_t)ru.m_ec);
				if (rs_same(rs_ref_ldr(src, 124, 76, false, "tent", true), rs_ref_ldr(src, 124, 76, false, "tent", false)))
					case_fail("mip_wrapping: a wrapped 61x37 -> 124x76 resample equals the clamped one (the case proves nothing)");

				div4_job dw = rs_job(basis_tex_format::cUASTC_LDR_4x4), dc, dw_ref;
				dw.m_ldr.push_back(src);
				dc = dw;
				dw.m_setup = [](basisu::basis_compressor_params& p) { p.m_resample_width = 128; p.m_resample_height = 80; p.m_mip_wrapping = true; };
				dc.m_setup = [](basisu::basis_compressor_params& p) { p.m_resample_width = 128; p.m_resample_height = 80; };
				dw_ref = rs_job(basis_tex_format::cUASTC_LDR_4x4);
				dw_ref.m_on = false;
				dw_ref.m_ldr.push_back(rs_ref_ldr(src, 128, 80, false, "tent", true));
				const div4_result rdw = div4_encode(dw), rdc = div4_encode(dc), rdwr = div4_encode(dw_ref);
				if ((rdw.m_ec != basisu::basis_compressor::cECSuccess) || (rdw.m_ktx2 != rdwr.m_ktx2) || (rdw.m_basis != rdwr.m_basis))
					case_fail("mip_wrapping: -resample 128 80 (no rounding) + resize differs from the wrapped in-memory 128x80 resample (encode %u)", (uint32_t)rdw.m_ec);
				if ((rdc.m_ec != basisu::basis_compressor::cECSuccess) || (rdc.m_ktx2 == rdw.m_ktx2))
					case_fail("mip_wrapping: -resample 128 80 + resize gave the same file with and without m_mip_wrapping");
				if (rs_same(rs_ref_ldr(src, 128, 80, false, "tent", true), rs_ref_ldr(src, 128, 80, false, "tent", false)))
					case_fail("mip_wrapping: a wrapped 61x37 -> 128x80 resample equals the clamped one (the case proves nothing)");
			}

			// The same one-pass rule for HDR -resample, and for -resample_factor (LDR and HDR): with m_mip_wrapping the output equals the
			// wrapped in-memory resample (encoded with the mode off) and differs from the clamped default.
			{
				auto check_wrap = [&](const char* pWhat, div4_job on, div4_job ref)
				{
					div4_job job_clamp = on;
					const std::function<void(basisu::basis_compressor_params&)> setup = on.m_setup;
					on.m_setup = [setup](basisu::basis_compressor_params& p) { setup(p); p.m_mip_wrapping = true; };
					ref.m_on = false;
					ref.m_setup = nullptr;
					const div4_result ro = div4_encode(on), rr = div4_encode(ref), rc = div4_encode(job_clamp);
					if ((ro.m_ec != basisu::basis_compressor::cECSuccess) || (rr.m_ec != basisu::basis_compressor::cECSuccess) || (rc.m_ec != basisu::basis_compressor::cECSuccess))
						case_fail("mip_wrapping %s: an encode failed (%u %u %u)", pWhat, (uint32_t)ro.m_ec, (uint32_t)rr.m_ec, (uint32_t)rc.m_ec);
					else
					{
						if ((ro.m_ktx2 != rr.m_ktx2) || (ro.m_basis != rr.m_basis))
							case_fail("mip_wrapping %s: differs from the wrapped in-memory resample", pWhat);
						if (ro.m_ktx2 == rc.m_ktx2)
							case_fail("mip_wrapping %s: the same file with and without m_mip_wrapping", pWhat);
					}
				};

				const basisu::imagef hsrc = div4_hdr_image(61, 37, 9);
				div4_job h = rs_job(basis_tex_format::cUASTC_HDR_4x4);
				h.m_hdr.push_back(hsrc);
				h.m_setup = [](basisu::basis_compressor_params& p) { p.m_resample_width = 122; p.m_resample_height = 74; };
				div4_job h_ref = h;
				h_ref.m_hdr[0] = rs_ref_hdr(hsrc, 124, 76, true);
				check_wrap("HDR -resample 122 74", h, h_ref);

				const basisu::image big = div4_ldr_image(122, 74, 8, false);
				div4_job f = rs_job(basis_tex_format::cUASTC_LDR_4x4);
				f.m_ldr.push_back(big);
				f.m_setup = [](basisu::basis_compressor_params& p) { p.m_resample_factor = 0.5f; };
				div4_job f_ref = f;
				f_ref.m_ldr[0] = rs_ref_ldr(big, 64, 40, false, "tent", true);
				check_wrap("LDR -resample_factor 0.5", f, f_ref);

				const basisu::imagef hbig = div4_hdr_image(122, 74, 10);
				div4_job hf = rs_job(basis_tex_format::cUASTC_HDR_4x4);
				hf.m_hdr.push_back(hbig);
				hf.m_setup = [](basisu::basis_compressor_params& p) { p.m_resample_factor = 0.5f; };
				div4_job hf_ref = hf;
				hf_ref.m_hdr[0] = rs_ref_hdr(hbig, 64, 40, true);
				check_wrap("HDR -resample_factor 0.5", hf, hf_ref);
			}
			case_end();
		}

		// ---- div4resize/sizes/<format>/<WxH>: level 0 = ceil4(S), level l = max(1, D >> l); a size divisible by 4 is untouched and prints nothing
		{
			const uint32_t sizes[][2] = { { 1, 1 }, { 2, 2 }, { 3, 5 }, { 13, 7 }, { 61, 37 }, { 64, 40 } };
			for (basis_tex_format fmt : { basis_tex_format::cETC1S, basis_tex_format::cXUASTC_LDR_12x12 })
				for (const auto& s : sizes)
				{
					if (!case_begin("div4resize/sizes/%s/%ux%u", fmt_id(fmt).c_str(), s[0], s[1]))
						continue;
					div4_job j = rs_job(fmt);
					j.m_mips = true;
					j.m_ldr.push_back(div4_ldr_image(s[0], s[1], 3, false));
					const div4_result on = div4_encode(j);
					const uint32_t w = ceil4(s[0]), h = ceil4(s[1]);
					if (on.m_ec != basisu::basis_compressor::cECSuccess)
						case_fail("encode failed: %u", (uint32_t)on.m_ec);
					else
					{
						check_level_sizes(on, w, h, full_chain_levels(w, h), "sizes");
						const bool divisible = !((s[0] & 3) || (s[1] & 3));
						const std::string expected = divisible ? std::string() : rs_msg(0, s[0], s[1], w, h);
						if (on.m_out != expected)
							case_fail("printed \"%s\", expected \"%s\"", on.m_out.c_str(), expected.c_str());
						div4_job off = j;
						off.m_on = false;
						if (divisible)
						{
							const div4_result r = div4_encode(off);
							if ((r.m_basis != on.m_basis) || (r.m_ktx2 != on.m_ktx2))
								case_fail("a size divisible by 4 encodes differently with the mode on");
						}
						else
						{
							const div4_result r = rs_encode_preresized(j, false);
							if ((r.m_basis != on.m_basis) || (r.m_ktx2 != on.m_ktx2))
								case_fail("the output differs from the pre-resized source's");
						}
					}
					case_end();
				}

			if (g_opts.full() && case_begin("div4resize/sizes/16381x1"))
			{
				div4_job j = rs_job(basis_tex_format::cETC1S);
				j.m_ldr.push_back(div4_ldr_image(16381, 1, 4, false));
				const div4_result on = div4_encode(j);
				if (on.m_ec != basisu::basis_compressor::cECSuccess)
					case_fail("encode failed: %u", (uint32_t)on.m_ec);
				else
				{
					check_level_sizes(on, 16384, 4, 1, "16381x1");
					if (on.m_out != rs_msg(0, 16381, 1, 16384, 4))
						case_fail("printed \"%s\"", on.m_out.c_str());
				}
				case_end();
			}
		}

		// ---- div4resize/resample: with m_resample_width/height or m_resample_factor it's one pass to their size rounded up to multiples of 4
		if (case_begin("div4resize/resample"))
		{
			const basisu::image src = div4_ldr_image(61, 37, 7, false);
			auto with_resample = [](int w, int h) { return [w, h](basisu::basis_compressor_params& p) { p.m_resample_width = w; p.m_resample_height = h; }; };

			// -resample 61 37 + the resize == the resize alone ("from 61x37").
			div4_job alone = rs_job(basis_tex_format::cUASTC_LDR_4x4);
			alone.m_ldr.push_back(src);
			div4_job same = alone;
			same.m_setup = with_resample(61, 37);
			const div4_result ra = div4_encode(alone), rs = div4_encode(same);
			if ((ra.m_ec != basisu::basis_compressor::cECSuccess) || (ra.m_ktx2 != rs.m_ktx2) || (ra.m_basis != rs.m_basis) || (rs.m_out != rs_msg(0, 61, 37, 64, 40, nullptr, "-resample 61 37")))
				case_fail("-resample 61 37: differs from the resize alone, or printed \"%s\"", rs.m_out.c_str());

			// -resample 122 74 + the resize: one pass from 61x37 straight to 124x76.
			div4_job up = alone;
			up.m_setup = with_resample(122, 74);
			div4_job up_ref = alone;
			up_ref.m_on = false;
			up_ref.m_ldr[0] = rs_ref_ldr(src, 124, 76, false);
			const div4_result ru = div4_encode(up), rur = div4_encode(up_ref);
			if ((ru.m_ec != basisu::basis_compressor::cECSuccess) || (ru.m_ktx2 != rur.m_ktx2) || (ru.m_basis != rur.m_basis))
				case_fail("-resample 122 74: differs from the one-pass 124x76 resize (encode %u)", (uint32_t)ru.m_ec);
			if (ru.m_out != rs_msg(0, 61, 37, 124, 76, nullptr, "-resample 122 74"))
				case_fail("-resample 122 74: printed \"%s\"", ru.m_out.c_str());
			check_level_sizes(ru, 124, 76, 1, "-resample 122 74");

			// -resample 128 80 (already divisible): byte-identical to plain -resample, and the same single "Resampled" line.
			div4_job d = alone;
			d.m_setup = with_resample(128, 80);
			div4_job d_off = d;
			d_off.m_on = false;
			const div4_result rd = div4_encode(d), rdo = div4_encode(d_off);
			if ((rd.m_ec != basisu::basis_compressor::cECSuccess) || (rd.m_ktx2 != rdo.m_ktx2) || (rd.m_basis != rdo.m_basis) ||
				(rd.m_out != "Resampled source image 0 from 61x37 to 128x80: -resample 128 80\n") || (rd.m_out_full != rdo.m_out_full))
				case_fail("-resample 128 80: differs from plain -resample, or printed \"%s\" / \"%s\"", rd.m_out.c_str(), rdo.m_out.c_str());

			// -resample_factor 0.5 on 122x74: 61x37 rounded up to 64x40 in one pass; the message says "from 122x74".
			const basisu::image big = div4_ldr_image(122, 74, 8, false);
			div4_job f = rs_job(basis_tex_format::cUASTC_LDR_4x4);
			f.m_ldr.push_back(big);
			f.m_setup = [](basisu::basis_compressor_params& p) { p.m_resample_factor = 0.5f; };
			div4_job f_ref = f;
			f_ref.m_on = false;
			f_ref.m_setup = nullptr;
			f_ref.m_ldr[0] = rs_ref_ldr(big, 64, 40, false);
			const div4_result rf = div4_encode(f), rfr = div4_encode(f_ref);
			if ((rf.m_ec != basisu::basis_compressor::cECSuccess) || (rf.m_ktx2 != rfr.m_ktx2) || (rf.m_basis != rfr.m_basis))
				case_fail("-resample_factor 0.5: differs from the one-pass 64x40 resize (encode %u)", (uint32_t)rf.m_ec);
			if (rf.m_out != rs_msg(0, 122, 74, 64, 40, nullptr, "-resample_factor 0.5 (61x37)"))
				case_fail("-resample_factor 0.5: printed \"%s\"", rf.m_out.c_str());

			// The filter: m_resample_filter kaiser is used (and named); it differs from tent.
			div4_job k = alone;
			k.m_setup = [](basisu::basis_compressor_params& p) { p.m_resample_filter = "kaiser"; };
			check_rs_identity(k, false, 64, 40, 1, "kaiser", "kaiser");
			if (div4_encode(k).m_ktx2 == ra.m_ktx2)
				case_fail("kaiser: the same output as tent");

			// HDR: -resample 122 74 + the resize: one pass (tent) to 124x76.
			const basisu::imagef hsrc = div4_hdr_image(61, 37, 2);
			div4_job h = rs_job(basis_tex_format::cUASTC_HDR_4x4);
			h.m_hdr.push_back(hsrc);
			h.m_setup = with_resample(122, 74);
			div4_job h_ref = h;
			h_ref.m_on = false;
			h_ref.m_setup = nullptr;
			h_ref.m_hdr[0] = rs_ref_hdr(hsrc, 124, 76);
			const div4_result rh = div4_encode(h), rhr = div4_encode(h_ref);
			if ((rh.m_ec != basisu::basis_compressor::cECSuccess) || (rh.m_ktx2 != rhr.m_ktx2) || (rh.m_out != rs_msg(0, 61, 37, 124, 76, nullptr, "-resample 122 74")))
				case_fail("HDR -resample 122 74: differs from the one-pass 124x76 resize (encode %u), or printed \"%s\"", (uint32_t)rh.m_ec, rh.m_out.c_str());
			case_end();
		}

		// ---- div4resize/types/<type>: each image rounds up on its own; the same identity for arrays, cubemaps, video, ETC1S alpha
		{
			struct type_case { const char* m_pName; basist::basis_texture_type m_type; basis_tex_format m_fmt; std::vector<std::pair<uint32_t, uint32_t>> m_sizes; bool m_alpha; bool m_off_fails; };
			const type_case cases[] =
			{
				{ "array", basist::cBASISTexType2DArray, basis_tex_format::cXUASTC_LDR_6x6, { { 61, 37 }, { 63, 39 } }, false, true },
				{ "cubemap", basist::cBASISTexTypeCubemapArray, basis_tex_format::cUASTC_LDR_4x4, { { 61, 61 }, { 61, 61 }, { 61, 61 }, { 61, 61 }, { 61, 61 }, { 61, 61 } }, false, false },
				{ "cubemap_nonsquare", basist::cBASISTexTypeCubemapArray, basis_tex_format::cUASTC_LDR_4x4, { { 61, 62 }, { 61, 62 }, { 61, 62 }, { 61, 62 }, { 61, 62 }, { 61, 62 } }, false, true },
				{ "cubemap_hdr", basist::cBASISTexTypeCubemapArray, basis_tex_format::cUASTC_HDR_4x4, { { 61, 62 }, { 61, 62 }, { 61, 62 }, { 61, 62 }, { 61, 62 }, { 61, 62 } }, false, true },
				{ "video", basist::cBASISTexTypeVideoFrames, basis_tex_format::cETC1S, { { 61, 37 }, { 61, 37 } }, false, false },
				{ "etc1s_alpha_array", basist::cBASISTexType2DArray, basis_tex_format::cETC1S, { { 61, 37 }, { 62, 38 } }, true, true },
			};
			for (const type_case& tc : cases)
			{
				if (!case_begin("div4resize/types/%s", tc.m_pName))
					continue;
				div4_job j = rs_job(tc.m_fmt);
				j.m_type = tc.m_type;
				j.m_mips = true;
				uint32_t w = 0, h = 0;
				for (uint32_t i = 0; i < tc.m_sizes.size(); i++)
				{
					if (is_hdr_fmt(tc.m_fmt))
						j.m_hdr.push_back(div4_hdr_image(tc.m_sizes[i].first, tc.m_sizes[i].second, i));
					else
						j.m_ldr.push_back(div4_ldr_image(tc.m_sizes[i].first, tc.m_sizes[i].second, i, tc.m_alpha));
					w = ceil4(tc.m_sizes[i].first);
					h = ceil4(tc.m_sizes[i].second);
				}
				check_rs_identity(j, false, w, h, full_chain_levels(w, h), tc.m_pName);
				// .basis only too (the KTX2 file is optional)
				div4_job b = j;
				b.m_ktx2 = false;
				const div4_result rb = div4_encode(b), rk = div4_encode(j);
				if ((rb.m_ec != basisu::basis_compressor::cECSuccess) || (rb.m_basis != rk.m_basis))
					case_fail("%s: the .basis-only encode differs (%u)", tc.m_pName, (uint32_t)rb.m_ec);
				if (tc.m_off_fails)
				{
					div4_job off = j;
					off.m_on = false;
					const div4_result r = div4_encode(off);
					if (r.m_ec != basisu::basis_compressor::cECFailedValidating)
						case_fail("%s: the unresized mode-off encode returned %u, expected cECFailedValidating", tc.m_pName, (uint32_t)r.m_ec);
				}
				case_end();
			}
		}

		// ---- div4resize/supplied_chains: images with supplied levels are left alone, with the warning when they aren't divisible by 4
		if (case_begin("div4resize/supplied_chains"))
		{
			auto chain_of = [](uint32_t w, uint32_t h, uint32_t seed) {
				std::vector<basisu::image> c;
				for (uint32_t l = 1; l < full_chain_levels(w, h); l++)
					c.push_back(div4_ldr_image(basisu::maximum<uint32_t>(1, w >> l), basisu::maximum<uint32_t>(1, h >> l), seed + l, false));
				return c;
			};

			for (uint32_t s = 0; s < 2; s++)
			{
				const uint32_t w = s ? 64 : 61, h = s ? 64 : 37;
				div4_job j = rs_job(basis_tex_format::cUASTC_LDR_4x4);
				j.m_ldr.push_back(div4_ldr_image(w, h, 6, false));
				j.m_ldr_chains.push_back(chain_of(w, h, 6));
				div4_job off = j;
				off.m_on = false;
				const div4_result on = div4_encode(j), o = div4_encode(off);
				if ((on.m_ec != basisu::basis_compressor::cECSuccess) || (on.m_basis != o.m_basis) || (on.m_ktx2 != o.m_ktx2))
					case_fail("%ux%u with supplied levels: encode failed (%u) or differs from the mode-off output", w, h, (uint32_t)on.m_ec);
				const std::string expected = s ? std::string() : rs_warning(0, w, h);
				if (on.m_out != expected)
					case_fail("%ux%u with supplied levels: printed \"%s\", expected \"%s\"", w, h, on.m_out.c_str(), expected.c_str());
			}

			// HDR supplied levels.
			{
				div4_job j = rs_job(basis_tex_format::cUASTC_HDR_4x4);
				j.m_hdr.push_back(div4_hdr_image(61, 37, 1));
				j.m_hdr_chains.resize(1);
				for (uint32_t l = 1; l < full_chain_levels(61, 37); l++)
					j.m_hdr_chains[0].push_back(div4_hdr_image(basisu::maximum<uint32_t>(1, 61 >> l), basisu::maximum<uint32_t>(1, 37 >> l), l));
				div4_job off = j;
				off.m_on = false;
				const div4_result on = div4_encode(j), o = div4_encode(off);
				if ((on.m_ec != basisu::basis_compressor::cECSuccess) || (on.m_basis != o.m_basis) || (on.m_ktx2 != o.m_ktx2) || (on.m_out != rs_warning(0, 61, 37)))
					case_fail("HDR 61x37 with supplied levels: encode failed (%u), differs from the mode-off output, or printed \"%s\"", (uint32_t)on.m_ec, on.m_out.c_str());
			}

			// The 2D extra-images form of basis_compress_internal(), with basis_compress_extra_params.
			{
				basisu::vector<basisu::image> src;
				src.push_back(div4_ldr_image(61, 37, 7, false));
				for (const basisu::image& img : chain_of(61, 37, 7))
					src.push_back(img);
				bytes out[2];
				std::string printed[2];
				for (uint32_t on = 0; on < 2; on++)
				{
					basisu::basis_compress_extra_params extra;
					extra.m_ensure_div4_mode = on ? basisu::ensure_div4_mode::cResize : basisu::ensure_div4_mode::cNone;
					size_t size = 0;
					basisu::basis_compressor::error_code ec = basisu::basis_compressor::cECSuccess;
					stdout_capture cap;
					void* p = basisu::basis_compress_internal(basis_tex_format::cUASTC_LDR_4x4, &src, nullptr, basisu::cFlagKTX2 | basisu::cFlagPrintStatus, 0.0f, &size, nullptr, -1, 0, &ec, &extra);
					printed[on] = div4_lines(cap.finish());
					if (p)
					{
						out[on].resize(size);
						memcpy(out[on].data(), p, size);
						basisu::basis_free_data(p);
					}
				}
				if ((!out[0].size()) || (out[0] != out[1]))
					case_fail("extra-images form: encode failed or the mode changed the output");
				if ((printed[0] != "") || (printed[1] != rs_warning(0, 61, 37)))
					case_fail("extra-images form: printed \"%s\" / \"%s\"", printed[0].c_str(), printed[1].c_str());
			}

			// A 2D .basis mixing an image with supplied levels and a plain image: only the plain one is resized (and has level 0 only).
			{
				div4_job j = rs_job(basis_tex_format::cETC1S);
				j.m_ktx2 = false;
				j.m_ldr.push_back(div4_ldr_image(61, 37, 8, false));
				j.m_ldr.push_back(div4_ldr_image(61, 37, 9, false));
				j.m_ldr_chains.push_back(chain_of(61, 37, 8));
				j.m_ldr_chains.push_back(std::vector<basisu::image>());
				const div4_result r = div4_encode(j);
				basisu_transcoder bt;
				uint32_t w0 = 0, h0 = 0, w1 = 0, h1 = 0, tb = 0;
				if (r.m_ec != basisu::basis_compressor::cECSuccess)
					case_fail("mixed 2D .basis: encode failed: %u", (uint32_t)r.m_ec);
				else if ((!bt.get_image_level_desc(r.m_basis.data(), r.m_basis.size_u32(), 0, 0, w0, h0, tb)) || (!bt.get_image_level_desc(r.m_basis.data(), r.m_basis.size_u32(), 1, 0, w1, h1, tb)))
					case_fail("mixed 2D .basis: get_image_level_desc() failed");
				else if ((w0 != 61) || (h0 != 37) || (w1 != 64) || (h1 != 40))
					case_fail("mixed 2D .basis: images are %ux%u and %ux%u, expected 61x37 and 64x40", w0, h0, w1, h1);
				if (r.m_out != rs_warning(0, 61, 37) + rs_msg(1, 61, 37, 64, 40))
					case_fail("mixed 2D .basis: printed \"%s\"", r.m_out.c_str());

				// Status output off: the "Resized" line goes, the warning stays, the output is unchanged.
				div4_job q = j;
				q.m_status = false;
				const div4_result qr = div4_encode(q);
				if ((qr.m_ec != r.m_ec) || (qr.m_basis != r.m_basis) || (qr.m_out != rs_warning(0, 61, 37)))
					case_fail("mixed 2D .basis, status output off: encode %u, output %s, printed \"%s\"", (uint32_t)qr.m_ec, (qr.m_basis == r.m_basis) ? "same" : "differs", qr.m_out.c_str());
			}

			// Resampling + supplied levels still fails, and no "Resized" line is printed before the error.
			{
				div4_job j = rs_job(basis_tex_format::cUASTC_LDR_4x4);
				j.m_ldr.push_back(div4_ldr_image(61, 37, 2, false));
				j.m_ldr_chains.resize(1);
				j.m_ldr_chains[0].push_back(div4_ldr_image(30, 18, 3, false));
				j.m_setup = [](basisu::basis_compressor_params& p) { p.m_resample_factor = 0.5f; };
				const div4_result r = div4_encode(j);
				if (r.m_ec != basisu::basis_compressor::cECFailedReadingSourceImages)
					case_fail("supplied levels + resample: error %u, expected cECFailedReadingSourceImages", (uint32_t)r.m_ec);
				// Checked before resampling: no status line before the error.
				if (r.m_out.find(" source image ") != std::string::npos)
					case_fail("supplied levels + resample: printed a status line: \"%s\"", r.m_out.c_str());
			}
			case_end();
		}

		// ---- div4resize/dds_files: a mipless .DDS input is resized and named; one with its own mips stays 61x37 with the warning naming it
		if (case_begin("div4resize/dds_files"))
		{
			const basisu::image src = div4_ldr_image(61, 37, 12, false);
			std::vector<basisu::image> chain;
			for (uint32_t l = 1; l < full_chain_levels(61, 37); l++)
				chain.push_back(div4_ldr_image(basisu::maximum<uint32_t>(1, 61 >> l), basisu::maximum<uint32_t>(1, 37 >> l), 12 + l, false));

			for (uint32_t mipped = 0; mipped < 2; mipped++)
			{
				std::vector<const basisu::image*> levels(1, &src);
				if (mipped)
					for (const basisu::image& img : chain)
						levels.push_back(&img);

				const std::string path = div4_temp_dir() + basisu::string_format(mipped ? "basisu_api_test_div4resize_%lu_61x37_mips.dds" : "basisu_api_test_div4resize_%lu_61x37.dds", div4_pid());
				if (!write_rgba8_dds(path, levels))
				{
					case_skip("can't write a .dds file in the temp directory");
					break;
				}

				div4_job j = rs_job(basis_tex_format::cUASTC_LDR_4x4);
				j.m_setup = [&path](basisu::basis_compressor_params& p) { p.m_read_source_images = true; p.m_source_filenames.push_back(path); };
				const div4_result r = div4_encode(j);
				const char* pWhat = mipped ? "mipped .dds" : "mipless .dds";
				if (r.m_ec != basisu::basis_compressor::cECSuccess)
				{
					case_fail("%s: encode failed: %u (printed \"%s\")", pWhat, (uint32_t)r.m_ec, r.m_out.c_str());
					continue;
				}
				const std::string expected = mipped ?
					basisu::string_format("Warning: -ensure_divisible_by_4_resize skipped for source image 0 \"%s\" (61x37): it has its own mipmap levels, which can't be resized\n", path.c_str()) :
					rs_msg(0, 61, 37, 64, 40, path.c_str());
				if (r.m_out != expected)
					case_fail("%s: printed \"%s\", expected \"%s\"", pWhat, r.m_out.c_str(), expected.c_str());

				div4_job m = rs_job(j.m_fmt);
				m.m_ldr.push_back(src);
				if (mipped)
					m.m_ldr_chains.push_back(chain);
				const div4_result mr = div4_encode(m);
				if ((mr.m_ec != basisu::basis_compressor::cECSuccess) || (mr.m_basis != r.m_basis) || (mr.m_ktx2 != r.m_ktx2))
					case_fail("%s: the output differs from the same image encoded from memory", pWhat);
				if (mipped)
					check_level_sizes(r, 61, 37, full_chain_levels(61, 37), pWhat);
				else
					check_level_sizes(r, 64, 40, 1, pWhat);
			}
			case_end();
		}

		// ---- div4resize/edges: 16385 wide and 0x0 inputs still fail cleanly (the size checks come first)
		if (case_begin("div4resize/edges"))
		{
			for (uint32_t t = 0; t < 2; t++)
			{
				div4_job j = rs_job(basis_tex_format::cETC1S);
				j.m_ldr.push_back(t ? basisu::image() : div4_ldr_image(16385, 1, 1, false));
				const div4_result r = div4_encode(j);
				if (r.m_ec != basisu::basis_compressor::cECFailedReadingSourceImages)
					case_fail("%s input: error %u, expected cECFailedReadingSourceImages", t ? "a 0x0" : "a 16385x1", (uint32_t)r.m_ec);
			}
			case_end();
		}

#ifdef NDEBUG
		// ---- div4resize/mode_range (Release only: Debug asserts, a caller error): an invalid mode fails init() and basis_compress_internal().
		if (case_begin("div4resize/mode_range"))
		{
			div4_job j = rs_job(basis_tex_format::cETC1S);
			j.m_ldr.push_back(div4_ldr_image(61, 37, 1, false));
			j.m_setup = [](basisu::basis_compressor_params& p) { p.m_ensure_div4_mode = basisu::ensure_div4_mode::cTotal; };
			const div4_result r = div4_encode(j);
			if (r.m_ec != basisu::basis_compressor::cECFailedInitializing)
				case_fail("m_ensure_div4_mode cTotal: error %u, expected init() to fail", (uint32_t)r.m_ec);

			basisu::vector<basisu::image> src;
			src.push_back(div4_ldr_image(61, 37, 1, false));
			basisu::basis_compress_extra_params extra;
			extra.m_ensure_div4_mode = basisu::ensure_div4_mode::cTotal;
			size_t size = 0;
			basisu::basis_compressor::error_code ec = basisu::basis_compressor::cECSuccess;
			void* p = basisu::basis_compress_internal(basis_tex_format::cETC1S, &src, nullptr, basisu::cFlagKTX2, 0.0f, &size, nullptr, -1, 0, &ec, &extra);
			if (p)
				basisu::basis_free_data(p);
			if ((p) || (ec != basisu::basis_compressor::cECFailedInvalidParameters))
				case_fail("extra params m_ensure_div4_mode cTotal: %s, error %u (expected cECFailedInvalidParameters)", p ? "succeeded" : "failed", (uint32_t)ec);
			case_end();
		}
#endif

		// ---- div4resize/capi: BU_OPT_ENSURE_DIV4_MODE 0/1/2/3, 4 rejected, clear; bu_compress_texture() with BU_ENSURE_DIV4_RESIZE
		if (case_begin("div4resize/capi"))
		{
			const uint64_t params = bu_new_comp_params();
			if ((BU_ENSURE_DIV4_NONE != 0) || (BU_ENSURE_DIV4_REPLICATE != 1) || (BU_ENSURE_DIV4_RESIZE != 2) || (BU_ENSURE_DIV4_POINT != 3) ||
				(BU_ENSURE_DIV4_RESIZE != (int)basisu::ensure_div4_mode::cResize) ||
				(BU_ENSURE_DIV4_REPLICATE != (int)basisu::ensure_div4_mode::cReplicate) ||
				(BU_ENSURE_DIV4_POINT != (int)basisu::ensure_div4_mode::cPointResample))
				case_fail("the BU_ENSURE_DIV4_* values aren't 0/1/2/3 (= ensure_div4_mode)");
			if (bu_comp_params_get_option_u32(params, BU_OPT_ENSURE_DIV4_MODE) != BU_ENSURE_DIV4_NONE)
				case_fail("the default isn't BU_ENSURE_DIV4_NONE");
			for (uint32_t v : { 0u, 1u, 2u, 3u })
				if ((!bu_comp_params_set_option_u32(params, BU_OPT_ENSURE_DIV4_MODE, v)) || (bu_comp_params_get_option_u32(params, BU_OPT_ENSURE_DIV4_MODE) != v))
					case_fail("set %u / get failed", v);
			if ((bu_comp_params_set_option_u32(params, BU_OPT_ENSURE_DIV4_MODE, 4)) || (bu_comp_params_get_option_u32(params, BU_OPT_ENSURE_DIV4_MODE) != 3))
				case_fail("the value 4 was accepted, or changed the setting");
			if ((!bu_comp_params_clear(params)) || (bu_comp_params_get_option_u32(params, BU_OPT_ENSURE_DIV4_MODE) != 0))
				case_fail("bu_comp_params_clear() didn't reset it");
			if ((BU_OPT_ENSURE_DIV4_MODE != 9) || (BU_OPT_TOTAL != 10))
				case_fail("the id isn't 9, or BU_OPT_TOTAL isn't 10");

			// 61x37 with mode 2: 64x40 with 7 levels; the "Resized" line only with BU_COMP_FLAGS_PRINT_STATUS.
			const basisu::image img = div4_ldr_image(61, 37, 11, false);
			for (uint32_t status = 0; status < 2; status++)
			{
				bu_comp_params_clear(params);
				const uint64_t ofs = bu_alloc((uint64_t)img.get_total_pixels() * 4);
				memcpy((void*)(uintptr_t)ofs, img.get_ptr(), (size_t)img.get_total_pixels() * 4);
				bool ok = bu_comp_params_set_image_rgba32(params, 0, ofs, 61, 37, 61 * 4) && bu_comp_params_set_option_u32(params, BU_OPT_ENSURE_DIV4_MODE, BU_ENSURE_DIV4_RESIZE);
				stdout_capture cap;
				ok = ok && bu_compress_texture(params, (uint32_t)basis_tex_format::cXUASTC_LDR_6x6, 75, 1,
					(uint64_t)BU_COMP_FLAGS_KTX2_OUTPUT | BU_COMP_FLAGS_THREADED | BU_COMP_FLAGS_GEN_MIPS_CLAMP | (status ? BU_COMP_FLAGS_PRINT_STATUS : 0), 0.0f);
				const std::string printed = div4_lines(cap.finish());
				if (!ok)
					case_fail("C API encode failed (status %u)", status);
				else
				{
					bytes out((size_t)bu_comp_params_get_comp_data_size(params));
					memcpy(out.data(), (const void*)(uintptr_t)bu_comp_params_get_comp_data_ofs(params), out.size());
					uint32_t w, h, l;
					ktx2_header_size(out, w, h, l);
					if ((w != 64) || (h != 40) || (l != 7))
						case_fail("C API resize: KTX2 is %ux%u with %u levels, expected 64x40 with 7", w, h, l);
				}
				if (printed != (status ? rs_msg(0, 61, 37, 64, 40) : std::string()))
					case_fail("C API resize, status %u: printed \"%s\"", status, printed.c_str());
				bu_free(ofs);
			}

			// BU_COMP_FLAGS_GEN_MIPS_WRAP + BU_ENSURE_DIV4_RESIZE wraps the resize: level 0 differs from GEN_MIPS_CLAMP's (mips never change
			// level 0), and the status line says "wrapped edges" (UASTC LDR 4x4).
			{
				basisu::image l0[2];
				std::string lines[2];
				for (uint32_t wrap = 0; wrap < 2; wrap++)
				{
					bu_comp_params_clear(params);
					const uint64_t ofs = bu_alloc((uint64_t)img.get_total_pixels() * 4);
					memcpy((void*)(uintptr_t)ofs, img.get_ptr(), (size_t)img.get_total_pixels() * 4);
					bool ok = bu_comp_params_set_image_rgba32(params, 0, ofs, 61, 37, 61 * 4) && bu_comp_params_set_option_u32(params, BU_OPT_ENSURE_DIV4_MODE, BU_ENSURE_DIV4_RESIZE);
					stdout_capture cap;
					ok = ok && bu_compress_texture(params, (uint32_t)basis_tex_format::cUASTC_LDR_4x4, 75, 1,
						(uint64_t)BU_COMP_FLAGS_KTX2_OUTPUT | BU_COMP_FLAGS_THREADED | BU_COMP_FLAGS_PRINT_STATUS | (wrap ? BU_COMP_FLAGS_GEN_MIPS_WRAP : BU_COMP_FLAGS_GEN_MIPS_CLAMP), 0.0f);
					lines[wrap] = div4_lines(cap.finish(), true);
					bytes out;
					if (ok)
					{
						out.resize((size_t)bu_comp_params_get_comp_data_size(params));
						memcpy(out.data(), (const void*)(uintptr_t)bu_comp_params_get_comp_data_ofs(params), out.size());
					}
					if ((!ok) || (!decode_level(out, 0, l0[wrap])))
						case_fail("C API wrap %u: encode or decode failed", wrap);
					bu_free(ofs);
				}
				if ((l0[0].get_width() == 64) && (l0[1].get_width() == 64) && rs_same(l0[0], l0[1]))
					case_fail("C API: GEN_MIPS_WRAP gave the same level 0 as GEN_MIPS_CLAMP (the resize didn't wrap)");
				if ((lines[0].find("clamped edges") == std::string::npos) || (lines[1].find("wrapped edges") == std::string::npos))
					case_fail("C API: status lines \"%s\" / \"%s\" don't say clamped / wrapped", lines[0].c_str(), lines[1].c_str());
			}
			bu_delete_comp_params(params);
			case_end();
		}

		// ---- div4resize/point_identity: ensure_div4_mode::cPointResample bit-exact parity vs in-memory 64-bit integer point-resample (LDR & HDR)
		auto point_ref_ldr = [](const basisu::image& src, uint32_t dst_w, uint32_t dst_h) -> basisu::image
		{
			basisu::image dst(dst_w, dst_h);
			for (uint32_t y = 0; y < dst_h; y++)
			{
				const uint32_t sy = (uint32_t)(((2ULL * y + 1) * src.get_height()) / (2ULL * dst_h));
				for (uint32_t x = 0; x < dst_w; x++)
				{
					const uint32_t sx = (uint32_t)(((2ULL * x + 1) * src.get_width()) / (2ULL * dst_w));
					dst(x, y) = src(sx, sy);
				}
			}
			return dst;
		};
		auto point_ref_hdr = [](const basisu::imagef& src, uint32_t dst_w, uint32_t dst_h) -> basisu::imagef
		{
			basisu::imagef dst(dst_w, dst_h);
			for (uint32_t y = 0; y < dst_h; y++)
			{
				const uint32_t sy = (uint32_t)(((2ULL * y + 1) * src.get_height()) / (2ULL * dst_h));
				for (uint32_t x = 0; x < dst_w; x++)
				{
					const uint32_t sx = (uint32_t)(((2ULL * x + 1) * src.get_width()) / (2ULL * dst_w));
					dst(x, y) = src(sx, sy);
				}
			}
			return dst;
		};

		if (case_begin("div4resize/point_identity"))
		{
			// LDR: 1x1, 61x37, 64x37, 61x40, and already-div4 64x64 (untouched == cNone) across UASTC LDR 4x4 and XUASTC LDR 6x6.
			struct shape_t { uint32_t w, h; basis_tex_format fmt; bool alpha; };
			const shape_t ldr_shapes[] = {
				{ 1, 1, basis_tex_format::cUASTC_LDR_4x4, false },
				{ 61, 37, basis_tex_format::cUASTC_LDR_4x4, true },
				{ 64, 37, basis_tex_format::cUASTC_LDR_4x4, false },
				{ 61, 40, basis_tex_format::cXUASTC_LDR_6x6, false },
				{ 64, 64, basis_tex_format::cUASTC_LDR_4x4, false },
			};
			for (const shape_t& s : ldr_shapes)
			{
				const basisu::image src = div4_ldr_image(s.w, s.h, 19 + s.w, s.alpha);
				div4_job on;
				on.m_fmt = s.fmt;
				on.m_on = true;
				on.m_kind = basisu::ensure_div4_mode::cPointResample;
				on.m_mips = true;
				on.m_ldr.push_back(src);

				div4_job off = on;
				off.m_on = false;
				const uint32_t w4 = ceil4(s.w), h4 = ceil4(s.h);
				if ((w4 != s.w) || (h4 != s.h))
					off.m_ldr[0] = point_ref_ldr(src, w4, h4);

				const div4_result r_on = div4_encode(on), r_off = div4_encode(off);
				if ((r_on.m_ec != basisu::basis_compressor::cECSuccess) || (r_off.m_ec != basisu::basis_compressor::cECSuccess))
					case_fail("LDR %ux%u: encode failed (%u vs %u)", s.w, s.h, (uint32_t)r_on.m_ec, (uint32_t)r_off.m_ec);
				else if ((r_on.m_basis != r_off.m_basis) || (r_on.m_ktx2 != r_off.m_ktx2))
					case_fail("LDR %ux%u: cPointResample differs from pre-point-resampled source", s.w, s.h);

				const std::string expected_out = ((w4 != s.w) || (h4 != s.h)) ?
					basisu::string_format("Enlarged source image 0 from %ux%u to %ux%u: point-resampled to multiples of 4 (nearest-neighbor, no filtering)\n", s.w, s.h, w4, h4) :
					std::string();
				if (r_on.m_out != expected_out)
					case_fail("LDR %ux%u: status \"%s\", expected \"%s\"", s.w, s.h, r_on.m_out.c_str(), expected_out.c_str());
				check_level_sizes(r_on, w4, h4, full_chain_levels(w4, h4), "LDR point");
			}

			// HDR: UASTC HDR 4x4 and ASTC HDR 6x6 with sharp 0.0 / 100.0 step (verifies zero ringing/overshoot/NaN and bit-exact parity).
			basisu::imagef hdr_src = div4_hdr_image(61, 37, 23, 100.0f);
			for (uint32_t y = 0; y < 10; y++)
				for (uint32_t x = 0; x < 10; x++)
					hdr_src(x, y).set(0.0f, 0.0f, 0.0f, 1.0f);
			for (basis_tex_format fmt : { basis_tex_format::cUASTC_HDR_4x4, basis_tex_format::cASTC_HDR_6x6 })
			{
				div4_job on;
				on.m_fmt = fmt;
				on.m_on = true;
				on.m_kind = basisu::ensure_div4_mode::cPointResample;
				on.m_hdr.push_back(hdr_src);

				div4_job off = on;
				off.m_on = false;
				off.m_hdr[0] = point_ref_hdr(hdr_src, 64, 40);

				const div4_result r_on = div4_encode(on), r_off = div4_encode(off);
				if ((r_on.m_ec != basisu::basis_compressor::cECSuccess) || (r_off.m_ec != basisu::basis_compressor::cECSuccess))
					case_fail("HDR %s: encode failed (%u vs %u)", fmt_id(fmt).c_str(), (uint32_t)r_on.m_ec, (uint32_t)r_off.m_ec);
				else if ((r_on.m_basis != r_off.m_basis) || (r_on.m_ktx2 != r_off.m_ktx2))
					case_fail("HDR %s: cPointResample differs from pre-point-resampled source", fmt_id(fmt).c_str());
				check_level_sizes(r_on, 64, 40, 1, "HDR point");
			}
			case_end();
		}

		// ---- div4resize/point_pitch_and_pipeline: non-tight pitch, -resample + cPointResample, m_mip_wrapping / -resample_filter independence
		if (case_begin("div4resize/point_pitch_and_pipeline"))
		{
			// Non-tightly-packed caller images (pitch > width) for both LDR and HDR.
			{
				const basisu::image tight = div4_ldr_image(61, 37, 31, true);
				basisu::image pitched(61, 37, 80);
				for (uint32_t y = 0; y < 37; y++)
					for (uint32_t x = 0; x < 61; x++)
						pitched(x, y) = tight(x, y);

				div4_job j_tight, j_pitched;
				j_tight.m_fmt = j_pitched.m_fmt = basis_tex_format::cUASTC_LDR_4x4;
				j_tight.m_on = j_pitched.m_on = true;
				j_tight.m_kind = j_pitched.m_kind = basisu::ensure_div4_mode::cPointResample;
				j_tight.m_ldr.push_back(tight);
				j_pitched.m_ldr.push_back(pitched);
				const div4_result r1 = div4_encode(j_tight), r2 = div4_encode(j_pitched);
				if ((r1.m_ec != basisu::basis_compressor::cECSuccess) || (r2.m_ec != basisu::basis_compressor::cECSuccess) || (r1.m_ktx2 != r2.m_ktx2))
					case_fail("LDR pitched image cPointResample mismatch");

				const basisu::imagef hdr_tight = div4_hdr_image(61, 37, 33, 8.0f);
				basisu::imagef hdr_pitched(61, 37, 80);
				for (uint32_t y = 0; y < 37; y++)
					for (uint32_t x = 0; x < 61; x++)
						hdr_pitched(x, y) = hdr_tight(x, y);

				div4_job h1, h2;
				h1.m_fmt = h2.m_fmt = basis_tex_format::cUASTC_HDR_4x4;
				h1.m_on = h2.m_on = true;
				h1.m_kind = h2.m_kind = basisu::ensure_div4_mode::cPointResample;
				h1.m_hdr.push_back(hdr_tight);
				h2.m_hdr.push_back(hdr_pitched);
				const div4_result rh1 = div4_encode(h1), rh2 = div4_encode(h2);
				if ((rh1.m_ec != basisu::basis_compressor::cECSuccess) || (rh2.m_ec != basisu::basis_compressor::cECSuccess) || (rh1.m_ktx2 != rh2.m_ktx2))
					case_fail("HDR pitched image cPointResample mismatch");
			}

			// Independent of m_mip_wrapping (wrap == clamp) and non-tent m_resample_filter emits no HDR warning when -resample is off.
			{
				div4_job j_clamp, j_wrap;
				j_clamp.m_fmt = j_wrap.m_fmt = basis_tex_format::cUASTC_LDR_4x4;
				j_clamp.m_on = j_wrap.m_on = true;
				j_clamp.m_kind = j_wrap.m_kind = basisu::ensure_div4_mode::cPointResample;
				j_clamp.m_ldr.push_back(div4_ldr_image(61, 37, 41, false));
				j_wrap.m_ldr.push_back(j_clamp.m_ldr[0]);
				j_clamp.m_setup = [](basisu::basis_compressor_params& p) { p.m_mip_wrapping = false; };
				j_wrap.m_setup = [](basisu::basis_compressor_params& p) { p.m_mip_wrapping = true; };
				const div4_result rc = div4_encode(j_clamp), rw = div4_encode(j_wrap);
				if ((rc.m_ec != basisu::basis_compressor::cECSuccess) || (rw.m_ec != basisu::basis_compressor::cECSuccess) || (rc.m_ktx2 != rw.m_ktx2))
					case_fail("cPointResample output changed with m_mip_wrapping");

				div4_job j_hdr;
				j_hdr.m_fmt = basis_tex_format::cUASTC_HDR_4x4;
				j_hdr.m_on = true;
				j_hdr.m_kind = basisu::ensure_div4_mode::cPointResample;
				j_hdr.m_hdr.push_back(div4_hdr_image(61, 37, 43, 4.0f));
				j_hdr.m_setup = [](basisu::basis_compressor_params& p) { p.m_resample_filter = "kaiser"; };
				const div4_result rh = div4_encode(j_hdr);
				if (rh.m_ec != basisu::basis_compressor::cECSuccess)
					case_fail("HDR cPointResample with kaiser filter failed");
				if (rh.m_out.find("ignored for HDR") != std::string::npos)
					case_fail("HDR cPointResample emitted spurious HDR filter warning: %s", rh.m_out.c_str());
			}

			// Combined with -resample: prints "Resampled and point-resampled source image ...", and matches point_ref_ldr(rs_ref_ldr()) encoded with cNone byte-for-byte.
			{
				const basisu::image src = div4_ldr_image(80, 60, 47, false);
				div4_job j;
				j.m_fmt = basis_tex_format::cUASTC_LDR_4x4;
				j.m_on = true;
				j.m_kind = basisu::ensure_div4_mode::cPointResample;
				j.m_ldr.push_back(src);
				j.m_setup = [](basisu::basis_compressor_params& p) { p.m_resample_width = 61; p.m_resample_height = 37; };
				const div4_result r = div4_encode(j);
				if (r.m_ec != basisu::basis_compressor::cECSuccess)
					case_fail("-resample + cPointResample failed (%u)", (uint32_t)r.m_ec);
				if (r.m_out.find("Resampled and point-resampled source image 0 from 80x60 to 64x40:") == std::string::npos)
					case_fail("-resample + cPointResample status mismatch: \"%s\"", r.m_out.c_str());
				check_level_sizes(r, 64, 40, 1, "-resample + cPointResample");

				div4_job ref;
				ref.m_fmt = basis_tex_format::cUASTC_LDR_4x4;
				ref.m_on = false;
				ref.m_ldr.push_back(point_ref_ldr(rs_ref_ldr(src, 61, 37, false), 64, 40));
				const div4_result rr = div4_encode(ref);
				if ((rr.m_ec != basisu::basis_compressor::cECSuccess) || (r.m_basis != rr.m_basis) || (r.m_ktx2 != rr.m_ktx2))
					case_fail("-resample + cPointResample differs from point_ref_ldr(rs_ref_ldr()) encoded with cNone (ec=%u)", (uint32_t)rr.m_ec);
			}
			case_end();
		}

		// ---- div4resize/point_chain_and_capi: supplied mipmap chain warning + C API BU_ENSURE_DIV4_POINT + basis_compress_internal HDR
		if (case_begin("div4resize/point_chain_and_capi"))
		{
			// Supplied mipmap chain on 61x37 skips with warning; 64x64 chain emits no warning.
			{
				div4_job j;
				j.m_fmt = basis_tex_format::cUASTC_LDR_4x4;
				j.m_on = true;
				j.m_kind = basisu::ensure_div4_mode::cPointResample;
				j.m_ldr.push_back(div4_ldr_image(61, 37, 51, false));
				j.m_ldr_chains.push_back({ div4_ldr_image(30, 18, 52, false) });
				const div4_result r = div4_encode(j);
				if (r.m_ec != basisu::basis_compressor::cECSuccess)
					case_fail("chain 61x37 failed (%u)", (uint32_t)r.m_ec);
				if (r.m_out.find("-ensure_divisible_by_4_point skipped for source image 0 (61x37):") == std::string::npos)
					case_fail("chain 61x37 missing skip warning: \"%s\"", r.m_out.c_str());
				check_level_sizes(r, 61, 37, 2, "chain 61x37");

				div4_job j64;
				j64.m_fmt = basis_tex_format::cUASTC_LDR_4x4;
				j64.m_on = true;
				j64.m_kind = basisu::ensure_div4_mode::cPointResample;
				j64.m_ldr.push_back(div4_ldr_image(64, 64, 53, false));
				j64.m_ldr_chains.push_back({ div4_ldr_image(32, 32, 54, false) });
				const div4_result r64 = div4_encode(j64);
				if ((r64.m_ec != basisu::basis_compressor::cECSuccess) || (r64.m_out.size() != 0))
					case_fail("chain 64x64 failed or printed warning: \"%s\"", r64.m_out.c_str());
			}

			// C API bu_compress_texture() with BU_ENSURE_DIV4_POINT (3) on 61x37 -> 64x40 with 7 levels.
			{
				const uint64_t params = bu_new_comp_params();
				const basisu::image img = div4_ldr_image(61, 37, 55, false);
				for (uint32_t status = 0; status < 2; status++)
				{
					bu_comp_params_clear(params);
					const uint64_t ofs = bu_alloc((uint64_t)img.get_total_pixels() * 4);
					memcpy((void*)(uintptr_t)ofs, img.get_ptr(), (size_t)img.get_total_pixels() * 4);
					bool ok = bu_comp_params_set_image_rgba32(params, 0, ofs, 61, 37, 61 * 4) && bu_comp_params_set_option_u32(params, BU_OPT_ENSURE_DIV4_MODE, BU_ENSURE_DIV4_POINT);
					stdout_capture cap;
					ok = ok && bu_compress_texture(params, (uint32_t)basis_tex_format::cXUASTC_LDR_6x6, 75, 1,
						(uint64_t)BU_COMP_FLAGS_KTX2_OUTPUT | BU_COMP_FLAGS_THREADED | BU_COMP_FLAGS_GEN_MIPS_CLAMP | (status ? BU_COMP_FLAGS_PRINT_STATUS : 0), 0.0f);
					const std::string printed = div4_lines(cap.finish());
					if (!ok)
						case_fail("C API point encode failed (status %u)", status);
					else
					{
						bytes out((size_t)bu_comp_params_get_comp_data_size(params));
						memcpy(out.data(), (const void*)(uintptr_t)bu_comp_params_get_comp_data_ofs(params), out.size());
						uint32_t w, h, l;
						ktx2_header_size(out, w, h, l);
						if ((w != 64) || (h != 40) || (l != 7))
							case_fail("C API point: KTX2 is %ux%u with %u levels, expected 64x40 with 7", w, h, l);
					}
					const std::string expected = status ?
						"Enlarged source image 0 from 61x37 to 64x40: point-resampled to multiples of 4 (nearest-neighbor, no filtering)\n" :
						std::string();
					if (printed != expected)
						case_fail("C API point, status %u: printed \"%s\"", status, printed.c_str());
					bu_free(ofs);
				}
				bu_delete_comp_params(params);
			}

			// basis_compress_internal() HDR with extra.m_ensure_div4_mode = cPointResample.
			{
				basisu::vector<basisu::imagef> hdr;
				hdr.push_back(div4_hdr_image(61, 37, 57, 4.0f));
				basisu::basis_compress_extra_params extra;
				extra.m_ensure_div4_mode = basisu::ensure_div4_mode::cPointResample;
				size_t size = 0;
				basisu::basis_compressor::error_code ec = basisu::basis_compressor::cECSuccess;
				void* p = basisu::basis_compress_internal(basis_tex_format::cUASTC_HDR_4x4, nullptr, &hdr, basisu::cFlagKTX2, 0.0f, &size, nullptr, -1, 0, &ec, &extra);
				if ((!p) || (ec != basisu::basis_compressor::cECSuccess))
					case_fail("basis_compress_internal HDR point failed (ec=%u)", (uint32_t)ec);
				else
				{
					bytes out(size);
					memcpy(out.data(), p, size);
					uint32_t w, h, l;
					ktx2_header_size(out, w, h, l);
					if ((w != 64) || (h != 40) || (l != 1))
						case_fail("basis_compress_internal HDR point: KTX2 is %ux%u with %u levels, expected 64x40 with 1", w, h, l);
				}
				if (p)
					basisu::basis_free_data(p);
			}
			case_end();
		}
	}
} // namespace at
