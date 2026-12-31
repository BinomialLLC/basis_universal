// File: at_astclrdo.cpp - basisu_api_test group "astclrdo": the unified LRDO level drives plain ASTC LDR's LZ-RDO stage (encoder/basisu_astc_ldr_lzrdo.inl,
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

// Drives plain ASTC LDR's LZ-RDO stage through every encoder API: basis_compress2() (the LRDO level in flags bits 34-40), the C FFI used by Python
// (bu_compress_texture(), bu_comp_flags_lrdo_level()) and the C++ params (basis_compressor_params::m_lrdo_level). The group encodes its own input: a crop
// of test_files/tough.png (128x96 quick, 384x288 --full; skipped without test_files), sRGB, effort 2; the alpha cases a 128x96 crop of
// test_files/bicycle_alpha.qoi.
// Every LZ-RDO output check ("valid") covers every block of every level/layer/face: it unpacks and repacks to itself (astc_helpers::unpack_block() ->
// pack_astc_block()), is LDR (no error/HDR flag, LDR CEMs), and astc_helpers::decode_block() decodes it in the file's profile (sRGB8 for sRGB files,
// LDR8 for linear) and in the other profile; ktx2_transcoder transcodes every image to RGBA32. The XUASTC LDR subset is required too wherever full ASTC
// candidates can't occur (astclrdo_full_cands_possible(): LRDO 0, a selection without astcg, or m_astc_lzrdo_full_cands off). By default (astcg, the option
// on) plain ASTC LZ-RDO also offers astcg's full ASTC blocks, which can be outside the subset (e.g. 4 partitions, mixed CEMs).
// Cases (<fmt>: astc4x4, astc8x8, and astc6x6 with --full):
// - astclrdo/queries: bu_is_lrdo_supported() is astc_ldr::is_xuastc_ldr_rdo_supported() for all 14 plain ASTC LDR block sizes.
// - astclrdo/<fmt>/apis: LRDO 0 and 40, KTX2 with Zstd: basis_compress2() and bu_compress_texture() give byte-identical files, and the C++ params give
//   the same ASTC blocks.
// - astclrdo/<fmt>/effect: with LRDO compiled in, level 40 changes the blocks and makes the level's Zstd size (level 6) smaller than level 0's; valid
//   blocks; the RGBA32 decode's RGB PSNR is at least 20 dB and at most astclrdo_max_drop_db() below level 0's (cASTCF same-encoder pair: 4x4 3.5 dB,
//   6x6 2 dB, re-baselined 2026-12-08 for the no-deblocking seam rule; 8x8: 6 dB, as its LRDO > 20 also turns on SCD/deblocking). Without LRDO compiled in, level 40 == level 0. Opaque sources must decode to alpha 255.
// - astclrdo/<fmt>/zstd_level (LRDO compiled in): the rate model follows the file's Zstd level (C++ params, m_ktx2_zstd_supercompression_level): KTX2
//   without Zstd gives the blocks of Zstd level 6 (no Zstd: the model assumes level 6); Zstd level 19 (min match 3) gives different blocks that pass
//   the effect checks (valid blocks, RGB PSNR >= 20 dB and at most max(6 dB, astclrdo_max_drop_db()) below LRDO 0, the level's Zstd 19 size smaller
//   than LRDO 0's).
// The cases below need LRDO compiled in (else skipped):
// - astclrdo/strips: 4x4, m_xuastc_ldr_force_stripes = 4 (quick: 24 block rows, 4 strips of 6 rows; --full: 72 rows, 4 strips by the default rule too). Byte-identical files from a 4-thread
//   job pool (twice), a 1-thread job pool and m_xuastc_ldr_parallel_stripes = false; different blocks than m_xuastc_ldr_max_stripes = 0 (the strip path
//   ran), whose blocks equal basis_compress2() with cFlagXUASTCLDRNoStripes; valid, and a smaller Zstd 6 level than LRDO 0.
//   At effort 6 (the seam pass runs only at effort 6+): the same 4-thread / 1-thread / non-parallel identity, and valid.
// - astclrdo/<astc4x4|astc8x8 (--full)>/linear: linear (no sRGB transfer function, linear weights): UNORM vkFormat, LRDO 40 changes the blocks, valid
//   (LDR8 profile), smaller Zstd 6 level, RGB PSNR >= 20 dB and at most astclrdo_max_drop_db(..., linear) below linear LRDO 0
//   (4x4: 3.0 dB).
// - astclrdo/<astc6x6|astc4x4, astc8x8 (--full)>/alpha: the bicycle_alpha crop: valid, smaller Zstd 6 level, RGB and alpha PSNR >= 20 dB and at most
//   6 dB below LRDO 0; at LRDO 0 every block whose source texels are all opaque decodes (astc_helpers, no deblocking) to alpha 255 (at LRDO 40 the
//   count of such blocks that don't is only logged: not a rule for this lossy RDO, measured 1-2 blocks with alpha 254; owner decision).
// - astclrdo/<astc6x6|astc12x12 (--full)>/mips: a 101x67 crop with m_mip_gen (down to 1x1): every level valid and transcoded, level 0's Zstd 6 size
//   smaller than LRDO 0's, RGB PSNR at most 6 dB below LRDO 0 (and >= 20 dB, 12x12: 15 dB). --full also astclrdo/astc6x6/cubemap (6 faces of 37x37, mips) and astclrdo/astc6x6/array (3 layers of 37x29, mips): valid.
// - astclrdo/zstd_field: basis_compressor_params::m_lz_rdo_zstd_level, 4x4: -1 == the default (the file's level); 6 in a Zstd 19 file gives the Zstd 6
//   file's blocks; 19 in a KTX2 without Zstd gives the Zstd 19 file's blocks; -2 (invalid) is ignored where the field isn't used (plain ASTC at LRDO 0,
//   XUASTC LDR 6x6 at LRDO 40: the same files as -1). Release only: -2 at plain ASTC LRDO 40 fails with cECFailedInvalidParameters (Debug builds assert,
//   BASISU_ASSERT_CALLER_ERROR(), so that part is skipped there).
// - astclrdo/astc4x4/full_cands_off: m_astc_lzrdo_full_cands = false (C++ params only; the C API, basis_compress2() and Python always use the default, on):
//   valid and in the XUASTC LDR subset, a smaller Zstd 6 level than LRDO 0; if the default encode has blocks outside the subset, the blocks differ.
// Note: at LRDO > 20 the 8x8 cases also turn on SCD/deblocking (the default deblocking rule, as for XUASTC LDR), so their changes aren't only the
// LZ-RDO stage's; the 4x4 (and 6x6) cases isolate the LZ-RDO stage.
#include "api_test.h"
#include "at_stdout_capture.h"
#include "../encoder/basisu_astc_ldr_encode.h"
#include "../encoder/basisu_wasm_api.h"
#include "../transcoder/basisu_astc_helpers.h"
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
#include <cmath>
#include <math.h>
#include <limits.h>

using namespace basist;

namespace at
{
#if BASISD_SUPPORT_KTX2_ZSTD
	static const uint32_t cLrdoLevel = 40, cEffort = 2;

	struct astclrdo_ktx2_info
	{
		uint32_t m_vk_format = 0, m_width = 0, m_height = 0, m_layers = 0, m_faces = 0, m_levels = 0, m_scheme = 0;
	};

	static bool astclrdo_info(const bytes& f, astclrdo_ktx2_info& i)
	{
		if (f.size() < 80 + 24)
			return false;
		uint32_t h[9];
		memcpy(h, &f[12], sizeof(h));
		i.m_vk_format = h[0];
		i.m_width = h[2];
		i.m_height = h[3];
		i.m_layers = h[5];
		i.m_faces = h[6];
		i.m_levels = h[7];
		i.m_scheme = h[8];
		return (i.m_levels >= 1) && (i.m_levels <= 16) && (f.size() >= 80 + 24 * (size_t)i.m_levels);
	}

	// A level's ASTC blocks of a KTX2 file (Zstd-decompressed). False if it isn't readable.
	static bool astclrdo_level(const bytes& f, uint32_t level, bytes& out, uint32_t& scheme, uint32_t& stored_size)
	{
		astclrdo_ktx2_info inf;
		if ((!astclrdo_info(f, inf)) || (level >= inf.m_levels))
			return false;
		uint64_t ofs = 0, len = 0, ulen = 0;
		memcpy(&ofs, &f[80 + 24 * (size_t)level], 8);
		memcpy(&len, &f[88 + 24 * (size_t)level], 8);
		memcpy(&ulen, &f[96 + 24 * (size_t)level], 8);
		if ((ofs > f.size()) || (len > f.size() - ofs) || (ulen > (1u << 28)))
			return false;
		scheme = inf.m_scheme;
		stored_size = (uint32_t)len;
		if (inf.m_scheme == KTX2_SS_ZSTANDARD)
		{
			out.resize((size_t)ulen);
			const size_t r = ZSTD_decompress(out.data(), out.size(), &f[(size_t)ofs], (size_t)len);
			return (!ZSTD_isError(r)) && (r == ulen);
		}
		if (inf.m_scheme != KTX2_SS_NONE)
			return false;
		out.resize((size_t)len);
		if (len)
			memcpy(out.data(), &f[(size_t)ofs], (size_t)len);
		return true;
	}

	// Level 0's ASTC blocks of a KTX2 file (Zstd-decompressed). False if it isn't readable.
	static bool astclrdo_level0(const bytes& f, bytes& out, uint32_t& scheme, uint32_t& stored_size)
	{
		return astclrdo_level(f, 0, out, scheme, stored_size);
	}

	static uint32_t zstd_size(const bytes& b, int level)
	{
		bytes c(ZSTD_compressBound(b.size()));
		const size_t r = ZSTD_compress(c.data(), c.size(), b.data(), b.size(), level);
		return ZSTD_isError(r) ? 0 : (uint32_t)r;
	}

	// PSNR of channels [c0, c1] (RGB: 0-2, alpha: 3-3)
	static double astclrdo_psnr(const basisu::image& a, const basisu::image& b, uint32_t c0, uint32_t c1)
	{
		double se = 0;
		for (uint32_t y = 0; y < a.get_height(); y++)
			for (uint32_t x = 0; x < a.get_width(); x++)
				for (uint32_t c = c0; c <= c1; c++)
				{
					const double d = (double)a(x, y)[c] - (double)b(x, y)[c];
					se += d * d;
				}
		const double mse = se / ((double)a.get_total_pixels() * (double)(c1 - c0 + 1));
		return (mse <= 0.0) ? 100.0 : 10.0 * log10(255.0 * 255.0 / mse);
	}

	static double astclrdo_psnr_rgb(const basisu::image& a, const basisu::image& b)
	{
		return astclrdo_psnr(a, b, 0, 2);
	}

	// Every 16-byte block of blks: unpacks and repacks to itself, LDR (no error/HDR flag, LDR CEMs), optionally in the XUASTC LDR subset
	// (false where full ASTC blocks are legal: full-mode plain ASTC at LRDO 0 with SCD off, and astclrdo_full_cands_possible() at LRDO > 0), and decodes with astc_helpers::decode_block() in both profiles (the file's one first);
	// opaque: every decoded texel has alpha 255. Returns the number of bad blocks.
	static uint32_t astclrdo_bad_blocks(const bytes& blks, uint32_t bw, uint32_t bh, bool srgb, bool opaque, bool require_xuastc_subset = true)
	{
		uint32_t bad = 0;
		const astc_helpers::decode_mode modes[2] = { srgb ? astc_helpers::cDecodeModeSRGB8 : astc_helpers::cDecodeModeLDR8,
			srgb ? astc_helpers::cDecodeModeLDR8 : astc_helpers::cDecodeModeSRGB8 };
		for (size_t i = 0; i < blks.size() / 16; i++)
		{
			astc_helpers::log_astc_block lb;
			astc_helpers::astc_block pb;
			bool ok = (astc_helpers::unpack_block(&blks[i * 16], lb, bw, bh)) && (astc_helpers::pack_astc_block(pb, lb)) && (memcmp(&pb, &blks[i * 16], 16) == 0);
			ok = ok && (!lb.m_error_flag) && (!lb.m_solid_color_flag_hdr) && ((!require_xuastc_subset) || astc_helpers::is_block_xuastc_ldr(lb));
			if ((ok) && (!lb.m_solid_color_flag_ldr))
				for (uint32_t p = 0; p < lb.m_num_partitions; p++)
					ok = ok && astc_helpers::is_cem_ldr(lb.m_color_endpoint_modes[p]);
			uint8_t pixels[astc_helpers::MAX_BLOCK_PIXELS * 4];
			for (uint32_t m = 0; (ok) && (m < 2); m++)
			{
				ok = astc_helpers::decode_block(lb, pixels, bw, bh, modes[m]);
				for (uint32_t t = 0; (ok) && (opaque) && (t < bw * bh); t++)
					ok = (pixels[t * 4 + 3] == 255);
			}
			if (!ok)
				bad++;
		}
		return bad;
	}

	// The checks every LZ-RDO output must pass, for every level/layer/face: valid blocks (astclrdo_bad_blocks(); an opaque src (no alpha < 255; all the
	// opaque cases' images are opaque) must also decode to alpha 255 everywhere), the expected level sizes, and ktx2_transcoder transcodes every image to RGBA32. src = level 0's source (layer 0, face 0): psnr = that RGBA32 decode's RGB PSNR, pDec (optional)
	// = the decode.
	static bool astclrdo_check_file(const bytes& f, const basisu::image& src, uint32_t bw, uint32_t bh, double& psnr, const char* pWhat, bool srgb = true,
		basisu::image* pDec = nullptr, bool require_xuastc_subset = true)
	{
		astclrdo_ktx2_info inf;
		if ((!astclrdo_info(f, inf)) || (inf.m_width != src.get_width()) || (inf.m_height != src.get_height()))
		{
			case_fail("%s: can't read the KTX2 header, or the wrong size", pWhat);
			return false;
		}
		const uint32_t num_images = basisu::maximum<uint32_t>(1, inf.m_layers) * inf.m_faces;
		const bool opaque = !src.has_alpha();
		ktx2_transcoder kt;
		if ((!kt.init(f.data(), f.size_u32())) || (!kt.start_transcoding()))
		{
			case_fail("%s: ktx2_transcoder init failed", pWhat);
			return false;
		}
		bool ok = true;
		for (uint32_t level = 0; level < inf.m_levels; level++)
		{
			const uint32_t w = basisu::maximum<uint32_t>(1, inf.m_width >> level), h = basisu::maximum<uint32_t>(1, inf.m_height >> level);
			bytes blks;
			uint32_t ss = 0, stored = 0;
			if (!astclrdo_level(f, level, blks, ss, stored))
			{
				case_fail("%s: can't read level %u's data", pWhat, level);
				return false;
			}
			const uint32_t nbx = (w + bw - 1) / bw, nby = (h + bh - 1) / bh;
			if (blks.size() != (size_t)nbx * nby * 16 * num_images)
			{
				case_fail("%s: level %u data is %u bytes, expected %u", pWhat, level, blks.size_u32(), nbx * nby * 16 * num_images);
				return false;
			}
			const uint32_t bad = astclrdo_bad_blocks(blks, bw, bh, srgb, opaque, require_xuastc_subset);
			if (bad)
			{
				case_fail("%s: level %u: %u of %u blocks aren't valid (unpack -> repack identity, LDR%s, decode in both profiles)", pWhat, level, bad,
					nbx * nby * num_images, require_xuastc_subset ? ", XUASTC subset" : "");
				if (opaque)
					case_fail("%s: (the source is opaque: a block that decodes to alpha < 255 counts as bad)", pWhat);
				ok = false;
			}
			for (uint32_t layer = 0; layer < basisu::maximum<uint32_t>(1, inf.m_layers); layer++)
				for (uint32_t face = 0; face < inf.m_faces; face++)
				{
					basisu::image dec(w, h);
					if (!kt.transcode_image_level(level, layer, face, dec.get_ptr(), w * h, transcoder_texture_format::cTFRGBA32, 0, w, h))
					{
						case_fail("%s: ktx2_transcoder RGBA32 transcode of level %u layer %u face %u failed", pWhat, level, layer, face);
						ok = false;
						continue;
					}
					if ((!level) && (!layer) && (!face))
					{
						psnr = astclrdo_psnr_rgb(src, dec);
						if (pDec)
							*pDec = dec;
					}
				}
		}
		return ok;
	}

	static bool astclrdo_compress2(basis_tex_format fmt, const basisu::image& img, uint32_t lrdo, bytes& out, uint64_t extra_flags = 0)
	{
		basisu::vector<basisu::image> srcs;
		srcs.push_back(img);
		const uint64_t flags = (uint64_t)basisu::cFlagKTX2 | basisu::cFlagKTX2UASTCSuperCompression | basisu::cFlagSRGB | basisu::cFlagThreaded | cEffort |
			basisu::basis_lrdo_level_to_flags(lrdo) | extra_flags;
		size_t size = 0;
		void* pData = basisu::basis_compress2(fmt, srcs, flags, 100, (int)cEffort, &size);
		if (!pData)
			return false;
		out.resize(size);
		memcpy(out.data(), pData, size);
		basisu::basis_free_data(pData);
		return true;
	}

	static bool astclrdo_ffi(basis_tex_format fmt, const basisu::image& img, uint32_t lrdo, bytes& out)
	{
		const uint64_t params = bu_new_comp_params();
		const uint64_t n = (uint64_t)img.get_total_pixels() * 4;
		const uint64_t ofs = bu_alloc(n);
		if (!ofs)
		{
			bu_delete_comp_params(params);
			return false;
		}
		memcpy((void*)(uintptr_t)ofs, img.get_ptr(), (size_t)n);
		const uint64_t bu_flags = (uint64_t)BU_COMP_FLAGS_KTX2_OUTPUT | BU_COMP_FLAGS_KTX2_UASTC_ZSTD | BU_COMP_FLAGS_SRGB | BU_COMP_FLAGS_THREADED |
			bu_comp_flags_lrdo_level(lrdo);
		bool ok = false;
		if ((bu_comp_params_set_image_rgba32(params, 0, ofs, img.get_width(), img.get_height(), img.get_width() * 4)) &&
			(bu_compress_texture(params, (uint32_t)fmt, 100, (int)cEffort, bu_flags, 0.0f)))
		{
			out.resize((size_t)bu_comp_params_get_comp_data_size(params));
			memcpy(out.data(), (const void*)(uintptr_t)bu_comp_params_get_comp_data_ofs(params), out.size());
			ok = out.size() != 0;
		}
		bu_free(ofs);
		bu_delete_comp_params(params);
		return ok;
	}

	// C++ params options (the defaults are astclrdo_params()'s)
	struct astclrdo_opts
	{
		int m_zstd_level = 6;					// < 0: KTX2 without Zstd supercompression
		bool m_srgb = true;						// false: linear (no sRGB transfer function, linear metrics and weights, linear mips)
		bool m_mips = false;					// m_mip_gen
		basist::basis_texture_type m_tex_type = basist::cBASISTexType2D;
		uint32_t m_force_stripes = 0;			// m_xuastc_ldr_force_stripes
		int m_max_stripes = -1;					// m_xuastc_ldr_max_stripes (-1: the default)
		bool m_parallel_stripes = true;			// m_xuastc_ldr_parallel_stripes
		int m_lz_rdo_zstd_level = INT_MAX;		// m_lz_rdo_zstd_level (INT_MAX: leave the params default)
		int m_comp_sel = -1;					// < 0: default (cAuto)
		int m_effort = -1;						// < 0: cEffort
		bool m_full_cands = true;				// m_astc_lzrdo_full_cands (the default: on)
		int m_deblocking_mode = -1;				// < 0: default (cUseSCDAndFilteringOnlyLargestBlocks)
		float m_seam_weight = -1.0f;			// < 0: default (0.5f)
		bool m_astcg_watchdog = true;			// m_xuastc_ldr_astcg_watchdog
		bool m_status_output = false;			// m_status_output
		bool m_debug_output = false;			// m_debug
		bool m_use_dct = false;					// m_xuastc_ldr_use_dct
		int m_quality_level = -1;				// >= 0: m_quality_level (for XUASTC DCT)
	};

	// True if a plain ASTC LDR LZ-RDO encode may emit blocks outside the XUASTC LDR subset: LRDO compiled in, lrdo > 0, astcg among the selected encoders
	// (comp_sel < 0: the default cAuto == cASTCG) and m_astc_lzrdo_full_cands on. Only then is the XUASTC LDR subset not required of its output.
	static bool astclrdo_full_cands_possible(basis_tex_format fmt, uint32_t lrdo, int comp_sel = -1, bool full_cands = true)
	{
		using sel = basisu::xuastc_ldr_astc_comp_selection;
		const sel s = (comp_sel < 0) ? sel::cAuto : (sel)comp_sel;
		const bool astcg = (s == sel::cAuto) || (s == sel::cASTCG) || (s == sel::cBasisU_and_ASTCG) || (s == sel::cUseAll) || (s == sel::cASTCF_and_ASTCG);
		return basis_tex_format_is_astc_ldr(fmt) && (lrdo > 0) && basisu::astc_ldr::is_xuastc_ldr_rdo_supported() && astcg && full_cands;
	}

	// The C++ params path: process()'s error code (cECSuccess with a nonempty KTX2 in out). srcs: the source images (cubemap: 6 faces, ...).
	static basisu::basis_compressor::error_code astclrdo_params_ex(basis_tex_format fmt, const basisu::vector<basisu::image>& srcs, uint32_t lrdo,
		const astclrdo_opts& o, basisu::job_pool* pPool, bytes& out)
	{
		out.clear();
		basisu::basis_compressor_params p;
		p.set_format_mode(fmt);
		p.m_source_images = srcs;
		p.m_tex_type = o.m_tex_type;
		p.set_srgb_options(o.m_srgb);
		p.set_ldr_srgb_channel_weights(o.m_srgb);
		p.m_mip_gen = o.m_mips;
		p.m_create_ktx2_file = true;
		p.m_ktx2_uastc_supercompression = (o.m_zstd_level < 0) ? KTX2_SS_NONE : KTX2_SS_ZSTANDARD;
		if (o.m_zstd_level >= 0)
			p.m_ktx2_zstd_supercompression_level = o.m_zstd_level;
		p.m_write_output_basis_or_ktx2_files = false;
		p.m_status_output = o.m_status_output;
		p.m_debug = o.m_debug_output;
		p.m_compute_stats = false;
		p.m_multithreading = true;
		p.m_pJob_pool = pPool;
		p.m_xuastc_ldr_effort_level = (o.m_effort >= 0) ? o.m_effort : (int)cEffort;
		p.m_lrdo_level = (int)lrdo;
		if (o.m_comp_sel >= 0)
			p.m_xuastc_ldr_astc_comp_selection = o.m_comp_sel;
		p.m_xuastc_ldr_force_stripes = o.m_force_stripes;
		if (o.m_max_stripes >= 0)
			p.m_xuastc_ldr_max_stripes = (uint32_t)o.m_max_stripes;
		p.m_xuastc_ldr_parallel_stripes = o.m_parallel_stripes;
		if (o.m_lz_rdo_zstd_level != INT_MAX)
			p.m_lz_rdo_zstd_level = o.m_lz_rdo_zstd_level;
		p.m_astc_lzrdo_full_cands = o.m_full_cands;
		if (o.m_deblocking_mode >= 0)
			p.m_xuastc_ldr_deblocking_mode = o.m_deblocking_mode;
		if (o.m_seam_weight >= 0.0f)
			p.m_xuastc_ldr_rdo_tuning.m_seam_weight = o.m_seam_weight;
		p.m_xuastc_ldr_astcg_watchdog = o.m_astcg_watchdog;
		if (o.m_use_dct)
		{
			p.m_xuastc_ldr_use_dct = true;
			if (o.m_quality_level >= 0)
				p.m_quality_level = o.m_quality_level;
		}
		basisu::basis_compressor comp;
		if (!comp.init(p))
			return basisu::basis_compressor::cECFailedInitializing;
		const basisu::basis_compressor::error_code ec = comp.process();
		if (ec != basisu::basis_compressor::cECSuccess)
			return ec;
		out = comp.get_output_ktx2_file();
		return out.size() ? ec : basisu::basis_compressor::cECFailedCreateKTX2File;
	}

	static bool astclrdo_params_o(basis_tex_format fmt, const basisu::image& img, uint32_t lrdo, const astclrdo_opts& o, basisu::job_pool* pPool, bytes& out)
	{
		basisu::vector<basisu::image> srcs;
		srcs.push_back(img);
		return astclrdo_params_ex(fmt, srcs, lrdo, o, pPool, out) == basisu::basis_compressor::cECSuccess;
	}

	// The C++ params: zstd_level < 0 = KTX2 without Zstd supercompression.
	static bool astclrdo_params(basis_tex_format fmt, const basisu::image& img, uint32_t lrdo, int zstd_level, basisu::job_pool* pPool, bytes& out)
	{
		astclrdo_opts o;
		o.m_zstd_level = zstd_level;
		return astclrdo_params_o(fmt, img, lrdo, o, pPool, out);
	}

	static bool astclrdo_blocks(const bytes& f, bytes& blks)
	{
		uint32_t ss = 0, stored = 0;
		return astclrdo_level0(f, blks, ss, stored);
	}

	// The most RGB PSNR LRDO 40 may lose vs LRDO 0 on the tough.png crops (the effect, strips, zstd_level (there: at least 6.0) and linear cases).
	// Same-encoder cASTCF (default_full_l0 == false): 4x4 = 3.5 dB, 6x6 = 2.0 dB, other sizes = 6.0 dB (8x8 turns on SCD at LRDO > 20).
	// Default cAuto (default_full_l0 == true): LRDO 0 uses full 2D ASTC LDR on 4x4/6x6/8x8 while LRDO 40 uses astcg + LZ-RDO with full ASTC candidates (+ SCD on 8x8):
	// 4x4 = 9.5 dB (linear: 3.0 dB, not re-baselined), 6x6 = 2.5 dB, 8x8 = 7.5 dB (measured 2026-12-07: 8x8 6.25 dB).
	// Measured 2026-12-08 (effort 2, MSVC x64 / WSL gcc 13 / clang 18; quick / --full): cAuto 4x4 8.37 / 7.29 dB (gcc 8.34 / 7.25; strips 8.32 / 7.29, gcc 8.51;
	// Zstd 19 8.58 / 7.55), linear 4x4 2.43 / 2.81 (gcc 2.46 / 2.77), 6x6 1.55 / 1.57 (--full, MSVC / gcc); cASTCF 4x4 2.44 / 2.83, 6x6 1.20 (--full).
	// (Before the seam-off rule: cAuto 4x4 <= 2.26, 6x6 <= 1.0; cASTCF <= 0.36.)
	// Measured 2026-12-09 after the LZ-RDO effort retune (effort 2, MSVC x64, quick): cAuto 4x4 6.73 dB (strips 6.76), 8x8 6.26, linear 4x4 1.92;
	// cASTCF 4x4 1.80, 8x8 3.67.
	static double astclrdo_max_drop_db(basis_tex_format fmt, bool default_full_l0 = false, bool linear = false)
	{
		if (default_full_l0)
		{
			if (fmt == basis_tex_format::cASTC_LDR_4x4)
				return linear ? 3.0 : 9.5;	// sRGB: re-baselined 2026-12-08 for the plain-ASTC LZ-RDO seam-off rule (owner OK); was 3.0
			if (fmt == basis_tex_format::cASTC_LDR_6x6)
				return 2.5;		// re-baselined 2026-12-08 for the plain-ASTC LZ-RDO seam-off rule (owner OK); was 1.5
			return 7.5;
		}
		if (fmt == basis_tex_format::cASTC_LDR_4x4)
			return 3.5;			// re-baselined 2026-12-08 for the plain-ASTC LZ-RDO seam-off rule (owner OK); was 1.0
		if (fmt == basis_tex_format::cASTC_LDR_6x6)
			return 2.0;			// re-baselined 2026-12-08 for the plain-ASTC LZ-RDO seam-off rule (owner OK); was 1.0
		return 6.0;
	}
	// Compact crop of src if large enough, else a deterministic synthetic colorful gradient+edge+texture image.
	static basisu::image astclrdo_crop_or_synth(const basisu::image& src, uint32_t w, uint32_t h)
	{
		basisu::image out(w, h);
		if ((src.get_width() >= w) && (src.get_height() >= h))
		{
			const uint32_t ox = (src.get_width() - w) / 2, oy = (src.get_height() - h) / 2;
			for (uint32_t y = 0; y < h; y++)
				for (uint32_t x = 0; x < w; x++)
				{
					out(x, y) = src(x + ox, y + oy);
					out(x, y).a = 255;
				}
			return out;
		}
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++)
			{
				const uint32_t hsh = (x * 73u ^ y * 151u) + (x * y);
				const int edge = (((x + y) / 12u) & 1u) ? 28 : -28;
				const int r = basisu::clamp<int>((int)((x * 200u) / basisu::maximum<uint32_t>(w, 1u)) + edge + (int)(hsh & 15u), 8, 248);
				const int g = basisu::clamp<int>((int)((y * 200u) / basisu::maximum<uint32_t>(h, 1u)) - edge + (int)((hsh >> 4) & 15u), 8, 248);
				const int b = basisu::clamp<int>(128 + (int)((x * 5u + y * 3u) % 80u) - 40 + (int)((hsh >> 8) & 15u), 8, 248);
				out(x, y).r = (uint8_t)r;
				out(x, y).g = (uint8_t)g;
				out(x, y).b = (uint8_t)b;
				out(x, y).a = 255;
			}
		return out;
	}

	static bool astclrdo_decode_xuastc_rgba32(const bytes& f, uint32_t w, uint32_t h, basisu::image& dec, const char* pWhat)
	{
		ktx2_transcoder kt;
		dec.resize(w, h);
		if ((!kt.init(f.data(), f.size_u32())) || (!kt.start_transcoding()) ||
			(!kt.transcode_image_level(0, 0, 0, dec.get_ptr(), w * h, transcoder_texture_format::cTFRGBA32, 0, w, h)))
		{
			case_fail("%s: XUASTC RGBA32 transcode failed", pWhat);
			return false;
		}
		return true;
	}
#endif

	void check_astc_lrdo()
	{
		if (!group_enabled("astclrdo"))
			return;
#if !BASISD_SUPPORT_KTX2_ZSTD
		if (case_begin("astclrdo/queries"))
		{
			case_skip("no KTX2 Zstd support in this build");
			case_end();
		}
#else
		const bool supported = basisu::astc_ldr::is_xuastc_ldr_rdo_supported();
		if (case_begin("astclrdo/queries"))
		{
			for (uint32_t i = 0; i < (uint32_t)basis_tex_format::cTotalFormats; i++)
			{
				const basis_tex_format fmt = (basis_tex_format)i;
				if (!basis_tex_format_is_astc_ldr(fmt))
					continue;
				if ((bu_is_lrdo_supported(i) != 0) != supported)
					case_fail("bu_is_lrdo_supported(%s) = %u, expected %u", basis_get_tex_format_name(fmt), (uint32_t)bu_is_lrdo_supported(i), (uint32_t)supported);
			}
			case_end();
		}

		const std::string dir = test_files_dir();
		basisu::image t;
		basisu::image img;
		if ((dir.size()) && (basisu::load_image((dir + "/tough.png").c_str(), t)) && (t.get_width() >= 400) && (t.get_height() >= 300))
		{
			const uint32_t w = g_opts.full() ? 384 : 128, h = g_opts.full() ? 288 : 96;
			img.resize(w, h);
			for (uint32_t y = 0; y < h; y++)
				for (uint32_t x = 0; x < w; x++)
				{
					img(x, y) = t(x + (t.get_width() - w) / 2, y + (t.get_height() - h) / 2);
					img(x, y).a = 255;
				}
		}

		basisu::job_pool jp(4);
		struct fmt_case { const char* m_pName; basis_tex_format m_fmt; bool m_full_only; };
		static const fmt_case s_fmts[] = { { "astc4x4", basis_tex_format::cASTC_LDR_4x4, false }, { "astc8x8", basis_tex_format::cASTC_LDR_8x8, false },
			{ "astc6x6", basis_tex_format::cASTC_LDR_6x6, true } };
		for (const fmt_case& fc : s_fmts)
		{
			if ((fc.m_full_only) && (!g_opts.full()))
				continue;
			const uint32_t bw = basis_tex_format_get_block_width(fc.m_fmt), bh = basis_tex_format_get_block_height(fc.m_fmt);

			// The LRDO 0 / 40 encodes through the three APIs, made on first use (every case below may run alone: --case, --filter)
			bytes c2[2], ffi[2], pp[2];
			bool encoded = false, enc_ok[2] = { false, false };
			auto encode_all = [&]()
			{
				if (encoded)
					return;
				encoded = true;
				for (uint32_t k = 0; k < 2; k++)
				{
					const uint32_t lrdo = k ? cLrdoLevel : 0;
					enc_ok[k] = (astclrdo_compress2(fc.m_fmt, img, lrdo, c2[k])) && (astclrdo_ffi(fc.m_fmt, img, lrdo, ffi[k])) &&
						(astclrdo_params(fc.m_fmt, img, lrdo, 6, &jp, pp[k]));
				}
			};
			if (case_begin("astclrdo/%s/apis", fc.m_pName))
			{
				if (!img.get_width())
					case_skip("test_files/tough.png not found");
				else
				{
					encode_all();
					for (uint32_t k = 0; k < 2; k++)
					{
						const uint32_t lrdo = k ? cLrdoLevel : 0;
						if (!enc_ok[k])
						{
							case_fail("LRDO %u: an encode failed", lrdo);
							continue;
						}
						if (c2[k] != ffi[k])
							case_fail("LRDO %u: basis_compress2() and bu_compress_texture() differ (%u vs %u bytes)", lrdo, c2[k].size_u32(), ffi[k].size_u32());
						bytes a, b;
						if ((!astclrdo_blocks(c2[k], a)) || (!astclrdo_blocks(pp[k], b)) || (a != b))
							case_fail("LRDO %u: the C++ params' ASTC blocks differ from basis_compress2()'s", lrdo);
					}
				}
				case_end();
			}

			if (case_begin("astclrdo/%s/effect", fc.m_pName))
			{
				bytes b0, b1;
				if (!img.get_width())
					case_skip("test_files/tough.png not found");
				else if ((encode_all(), !enc_ok[0]) || (!enc_ok[1]) || (!astclrdo_blocks(c2[0], b0)) || (!astclrdo_blocks(c2[1], b1)))
					case_fail("an encode failed");
				else if (!supported)
				{
					if (b0 != b1)
						case_fail("LRDO isn't compiled in, but level %u changed the blocks", cLrdoLevel);
				}
				else
				{
					double p0 = 0, p1 = 0;
					// At effort 2, blocks with area < 80 have SCD off by default -> LRDO 0 uses full 2D ASTC LDR (non-subset blocks legal); LRDO 40 uses astcg + LZ-RDO with full ASTC candidates (non-subset blocks legal too).
					const bool l0_subset = (bw * bh >= 80);
					const bool ok0 = astclrdo_check_file(c2[0], img, bw, bh, p0, "LRDO 0", true, nullptr, l0_subset);
					const bool ok1 = astclrdo_check_file(c2[1], img, bw, bh, p1, "LRDO 40", true, nullptr, !astclrdo_full_cands_possible(fc.m_fmt, cLrdoLevel));
					const uint32_t z0 = zstd_size(b0, 6), z1 = zstd_size(b1, 6);
					const double max_drop = astclrdo_max_drop_db(fc.m_fmt, !l0_subset);
					const double max_drop_same_enc = astclrdo_max_drop_db(fc.m_fmt, false);
					vlog("  %s (default): LRDO 0: %u bytes Zstd 6, RGB PSNR %.3f dB; LRDO %u: %u bytes, %.3f dB (drop %.3f dB, bound %.1f)\n", fc.m_pName, z0, p0, cLrdoLevel, z1, p1,
						p0 - p1, max_drop);
					if (b0 == b1)
						case_fail("LRDO %u didn't change the ASTC blocks", cLrdoLevel);
					if ((!z0) || (!z1) || (z1 >= z0))
						case_fail("LRDO %u didn't make the Zstd 6 level smaller (%u vs %u bytes)", cLrdoLevel, z1, z0);
					if ((ok0) && (ok1) && ((p1 < 20.0) || (p1 < p0 - max_drop)))
						case_fail("LRDO %u RGB PSNR %.3f dB (LRDO 0: %.3f dB): below 20 dB or more than %.1f dB lower", cLrdoLevel, p1, p0, max_drop);

					// Same-encoder LRDO regression pair (explicit cASTCF, both sides subset): the LZ-RDO stage's own bound (astclrdo_max_drop_db(fmt, false)), independent of full-ASTC LRDO 0 gains.
					astclrdo_opts of;
					of.m_comp_sel = (int)basisu::xuastc_ldr_astc_comp_selection::cASTCF;
					bytes f0f, f1f, b0f, b1f;
					if ((!astclrdo_params_o(fc.m_fmt, img, 0, of, &jp, f0f)) || (!astclrdo_params_o(fc.m_fmt, img, cLrdoLevel, of, &jp, f1f)) ||
						(!astclrdo_blocks(f0f, b0f)) || (!astclrdo_blocks(f1f, b1f)))
						case_fail("cASTCF same-encoder pair encode failed");
					else
					{
						double pf0 = 0, pf1 = 0;
						const bool okf0 = astclrdo_check_file(f0f, img, bw, bh, pf0, "cASTCF LRDO 0");
						const bool okf1 = astclrdo_check_file(f1f, img, bw, bh, pf1, "cASTCF LRDO 40");
						const uint32_t zf0 = zstd_size(b0f, 6), zf1 = zstd_size(b1f, 6);
						vlog("  %s (cASTCF): LRDO 0: %u bytes Zstd 6, RGB PSNR %.3f dB; LRDO %u: %u bytes, %.3f dB (drop %.3f dB, bound %.1f)\n", fc.m_pName, zf0, pf0, cLrdoLevel, zf1, pf1,
							pf0 - pf1, max_drop_same_enc);
						if ((!zf0) || (!zf1) || (zf1 >= zf0))
							case_fail("cASTCF: LRDO %u didn't make the Zstd 6 level smaller (%u vs %u bytes)", cLrdoLevel, zf1, zf0);
						if ((okf0) && (okf1) && ((pf1 < 20.0) || (pf1 < pf0 - max_drop_same_enc)))
							case_fail("cASTCF: LRDO %u RGB PSNR %.3f dB (LRDO 0: %.3f dB): below 20 dB or more than %.1f dB lower", cLrdoLevel, pf1, pf0, max_drop_same_enc);
					}
				}
				case_end();
			}

			if (case_begin("astclrdo/%s/zstd_level", fc.m_pName))
			{
				bytes nz, z19, b6, bnz, b19, b0;
				if (!img.get_width())
					case_skip("test_files/tough.png not found");
				else if (!supported)
					case_skip("LRDO isn't compiled in");
				else if ((encode_all(), !enc_ok[0]) || (!enc_ok[1]) || (!astclrdo_params(fc.m_fmt, img, cLrdoLevel, -1, &jp, nz)) || (!astclrdo_params(fc.m_fmt, img, cLrdoLevel, 19, &jp, z19)))
					case_fail("an encode failed");
				else if ((!astclrdo_blocks(pp[1], b6)) || (!astclrdo_blocks(nz, bnz)) || (!astclrdo_blocks(z19, b19)) || (!astclrdo_blocks(c2[0], b0)))
					case_fail("can't read the level data");
				else
				{
					uint32_t ss = 0, stored = 0;
					bytes tmp;
					if ((!astclrdo_level0(nz, tmp, ss, stored)) || (ss != KTX2_SS_NONE))
						case_fail("the no-Zstd file is Zstd-supercompressed");
					if (bnz != b6)
						case_fail("KTX2 without Zstd: the blocks differ from Zstd level 6's (the model must assume level 6)");
					if (b19 == b6)
						case_fail("Zstd level 19: the same blocks as level 6 (the model must follow the file's level)");
					// The same effect checks as .../effect, against LRDO 0 (whose blocks don't depend on the Zstd level): valid blocks, PSNR bounds, smaller at Zstd 19
					double p = 0, p0 = 0;
					const bool ok0 = astclrdo_check_file(c2[0], img, bw, bh, p0, "LRDO 0", true, nullptr, (bw * bh >= 80));
					const bool ok = astclrdo_check_file(z19, img, bw, bh, p, "Zstd 19", true, nullptr, !astclrdo_full_cands_possible(fc.m_fmt, cLrdoLevel));
					const uint32_t s0 = zstd_size(b0, 19), s19 = zstd_size(b19, 19);
					const double max_drop_z19 = (bw * bh < 80) ? astclrdo_max_drop_db(fc.m_fmt, true) : 6.0;
					vlog("  %s: Zstd 19 file: %u bytes level data at 19 (level-6 model blocks: %u, LRDO 0: %u), RGB PSNR %.3f dB (LRDO 0: %.3f dB)\n", fc.m_pName, s19, zstd_size(b6, 19), s0, p, p0);
					if ((ok0) && (ok) && ((p < 20.0) || (p < p0 - basisu::maximum(6.0, max_drop_z19))))
						case_fail("Zstd 19: LRDO %u RGB PSNR %.3f dB (LRDO 0: %.3f dB): below 20 dB or more than %.1f dB lower", cLrdoLevel, p, p0, basisu::maximum(6.0, max_drop_z19));
					if ((!s0) || (!s19) || (s19 >= s0))
						case_fail("Zstd 19: LRDO %u didn't make the Zstd 19 level smaller (%u vs %u bytes)", cLrdoLevel, s19, s0);
				}
				case_end();
			}
		}

		// ---- Strips: several strips + the seam pass (effort 6+), and thread-count identity
		if (case_begin("astclrdo/strips"))
		{
			const basis_tex_format fmt = basis_tex_format::cASTC_LDR_4x4;
			if (!img.get_width())
				case_skip("test_files/tough.png not found");
			else if (!supported)
				case_skip("LRDO isn't compiled in");
			else
			{
				basisu::job_pool jp1(1);
				astclrdo_opts o;
				o.m_force_stripes = 4;
				bytes a, a2, b, c, ns, ns2, l0, ba, bns, bns2, bl0;
				astclrdo_opts os = o;
				os.m_parallel_stripes = false;
				astclrdo_opts on;
				on.m_max_stripes = 0;
				if ((!astclrdo_params_o(fmt, img, cLrdoLevel, o, &jp, a)) || (!astclrdo_params_o(fmt, img, cLrdoLevel, o, &jp, a2)) ||
					(!astclrdo_params_o(fmt, img, cLrdoLevel, o, &jp1, b)) || (!astclrdo_params_o(fmt, img, cLrdoLevel, os, &jp, c)) ||
					(!astclrdo_params_o(fmt, img, cLrdoLevel, on, &jp, ns)) || (!astclrdo_compress2(fmt, img, cLrdoLevel, ns2, basisu::cFlagXUASTCLDRNoStripes)) ||
					(!astclrdo_params(fmt, img, 0, 6, &jp, l0)))
					case_fail("an encode failed");
				else if ((!astclrdo_blocks(a, ba)) || (!astclrdo_blocks(ns, bns)) || (!astclrdo_blocks(ns2, bns2)) || (!astclrdo_blocks(l0, bl0)))
					case_fail("can't read the level data");
				else
				{
					if (a != a2)
						case_fail("4-thread job pool: two encodes differ");
					if (a != b)
						case_fail("4 strips: a 1-thread job pool gives a different file than a 4-thread one");
					if (a != c)
						case_fail("4 strips: m_xuastc_ldr_parallel_stripes = false gives a different file");
					if (ba == bns)
						case_fail("4 strips give the same blocks as m_xuastc_ldr_max_stripes = 0 (the strip path didn't run)");
					if (bns != bns2)
						case_fail("cFlagXUASTCLDRNoStripes (basis_compress2) gives other blocks than m_xuastc_ldr_max_stripes = 0");
					double p = 0, p0 = 0;
					const bool ok0 = astclrdo_check_file(l0, img, 4, 4, p0, "LRDO 0", true, nullptr, false);
					const bool ok = astclrdo_check_file(a, img, 4, 4, p, "4 strips", true, nullptr, !astclrdo_full_cands_possible(fmt, cLrdoLevel));
					const uint32_t z0 = zstd_size(bl0, 6), z1 = zstd_size(ba, 6), zn = zstd_size(bns, 6);
					const double max_drop = astclrdo_max_drop_db(fmt, true);
					vlog("  4 strips: %u bytes Zstd 6 (1 strip: %u, LRDO 0: %u), RGB PSNR %.3f dB (LRDO 0: %.3f dB, drop %.3f)\n", z1, zn, z0, p, p0, p0 - p);
					if ((!z0) || (!z1) || (z1 >= z0))
						case_fail("4 strips: LRDO %u didn't make the Zstd 6 level smaller (%u vs %u bytes)", cLrdoLevel, z1, z0);
					if ((ok0) && (ok) && ((p < 20.0) || (p < p0 - max_drop)))
						case_fail("4 strips: RGB PSNR %.3f dB (LRDO 0: %.3f dB): below 20 dB or more than %.1f dB lower", p, p0, max_drop);

					// The seam pass runs only at effort 6+: the same thread-count identity at effort 6, plus validity
					astclrdo_opts o6 = o;
					o6.m_effort = 6;
					astclrdo_opts os6 = o6;
					os6.m_parallel_stripes = false;
					bytes a6, b6, c6;
					if ((!astclrdo_params_o(fmt, img, cLrdoLevel, o6, &jp, a6)) || (!astclrdo_params_o(fmt, img, cLrdoLevel, o6, &jp1, b6)) ||
						(!astclrdo_params_o(fmt, img, cLrdoLevel, os6, &jp, c6)))
						case_fail("an effort 6 encode failed");
					else
					{
						if (a6 != b6)
							case_fail("4 strips, effort 6 (seam pass): a 1-thread job pool gives a different file than a 4-thread one");
						if (a6 != c6)
							case_fail("4 strips, effort 6 (seam pass): m_xuastc_ldr_parallel_stripes = false gives a different file");
						double p6 = 0;
						astclrdo_check_file(a6, img, 4, 4, p6, "4 strips, effort 6", true, nullptr, !astclrdo_full_cands_possible(fmt, cLrdoLevel));
						vlog("  4 strips, effort 6: %u bytes, RGB PSNR %.3f dB\n", (uint32_t)a6.size(), p6);
					}
				}
			}
			case_end();
		}

		// ---- Full ASTC candidates off (m_astc_lzrdo_full_cands = false, C++ params only): astcg + LZ-RDO keeps to the XUASTC LDR subset
		if (case_begin("astclrdo/astc4x4/full_cands_off"))
		{
			const basis_tex_format fmt = basis_tex_format::cASTC_LDR_4x4;
			if (!img.get_width())
				case_skip("test_files/tough.png not found");
			else if (!supported)
				case_skip("LRDO isn't compiled in");
			else
			{
				astclrdo_opts on, off;
				off.m_full_cands = false;
				bytes f_on, f_off, f0, b_on, b_off, b0;
				if ((!astclrdo_params_o(fmt, img, cLrdoLevel, on, &jp, f_on)) || (!astclrdo_params_o(fmt, img, cLrdoLevel, off, &jp, f_off)) ||
					(!astclrdo_params(fmt, img, 0, 6, &jp, f0)))
					case_fail("an encode failed");
				else if ((!astclrdo_blocks(f_on, b_on)) || (!astclrdo_blocks(f_off, b_off)) || (!astclrdo_blocks(f0, b0)))
					case_fail("can't read the level data");
				else
				{
					// Blocks of the default (full candidates on) encode outside the XUASTC LDR subset (is_block_xuastc_ldr(): a lower bound)
					uint32_t non_subset = 0;
					for (size_t i = 0; i < b_on.size() / 16; i++)
					{
						astc_helpers::log_astc_block lb;
						if ((astc_helpers::unpack_block(&b_on[i * 16], lb, 4, 4)) && (!astc_helpers::is_block_xuastc_ldr(lb)))
							non_subset++;
					}
					double p = 0, p_on = 0;
					const bool ok = astclrdo_check_file(f_off, img, 4, 4, p, "full candidates off", true, nullptr, true);
					astclrdo_check_file(f_on, img, 4, 4, p_on, "full candidates on", true, nullptr, false);
					const uint32_t z0 = zstd_size(b0, 6), z_off = zstd_size(b_off, 6), z_on = zstd_size(b_on, 6);
					vlog("  full candidates off: %u bytes Zstd 6, RGB PSNR %.3f dB; on (default): %u bytes, %.3f dB, %u of %u blocks outside the XUASTC LDR subset; LRDO 0: %u bytes\n",
						z_off, p, z_on, p_on, non_subset, b_on.size_u32() / 16, z0);
					if ((ok) && ((!z0) || (!z_off) || (z_off >= z0)))
						case_fail("full candidates off: LRDO %u didn't make the Zstd 6 level smaller (%u vs %u bytes)", cLrdoLevel, z_off, z0);
					if (!non_subset)
						case_fail("the default encode has 0 blocks outside the XUASTC LDR subset (proves nothing)");
					if (b_on == b_off)
						case_fail("m_astc_lzrdo_full_cands = false gave the same blocks as the default (%u blocks outside the XUASTC LDR subset)", non_subset);
				}
			}
			case_end();
		}

		// ---- Linear profile
		{
			static const fmt_case s_lin[] = { { "astc4x4", basis_tex_format::cASTC_LDR_4x4, false }, { "astc8x8", basis_tex_format::cASTC_LDR_8x8, true } };
			for (const fmt_case& fc : s_lin)
			{
				if ((fc.m_full_only) && (!g_opts.full()))
					continue;
				if (!case_begin("astclrdo/%s/linear", fc.m_pName))
					continue;
				const uint32_t bw = basis_tex_format_get_block_width(fc.m_fmt), bh = basis_tex_format_get_block_height(fc.m_fmt);
				if (!img.get_width())
					case_skip("test_files/tough.png not found");
				else if (!supported)
					case_skip("LRDO isn't compiled in");
				else
				{
					astclrdo_opts o;
					o.m_srgb = false;
					bytes f0, f1, b0, b1;
					astclrdo_ktx2_info i0, i1;
					if ((!astclrdo_params_o(fc.m_fmt, img, 0, o, &jp, f0)) || (!astclrdo_params_o(fc.m_fmt, img, cLrdoLevel, o, &jp, f1)))
						case_fail("an encode failed");
					else if ((!astclrdo_blocks(f0, b0)) || (!astclrdo_blocks(f1, b1)) || (!astclrdo_info(f0, i0)) || (!astclrdo_info(f1, i1)))
						case_fail("can't read the level data");
					else
					{
						// VK_FORMAT_ASTC_<w>x<h>_UNORM_BLOCK = 157 + 2 * size index (odd), _SRGB_BLOCK = UNORM + 1
						for (uint32_t vk : { i0.m_vk_format, i1.m_vk_format })
							if ((vk < 157) || (vk > 184) || (!(vk & 1)))
								case_fail("vkFormat %u isn't an ASTC UNORM format", vk);
						double p0 = 0, p1 = 0;
						const bool ok0 = astclrdo_check_file(f0, img, bw, bh, p0, "linear LRDO 0", false, nullptr, (bw * bh >= 80));
						const bool ok1 = astclrdo_check_file(f1, img, bw, bh, p1, "linear LRDO 40", false, nullptr, !astclrdo_full_cands_possible(fc.m_fmt, cLrdoLevel));
						const uint32_t z0 = zstd_size(b0, 6), z1 = zstd_size(b1, 6);
						const double max_drop = astclrdo_max_drop_db(fc.m_fmt, (bw * bh < 80), true);
						vlog("  %s linear: LRDO 0: %u bytes Zstd 6, RGB PSNR %.3f dB; LRDO %u: %u bytes, %.3f dB (drop %.3f dB, bound %.1f)\n", fc.m_pName, z0, p0, cLrdoLevel,
							z1, p1, p0 - p1, max_drop);
						if (b0 == b1)
							case_fail("linear: LRDO %u didn't change the ASTC blocks", cLrdoLevel);
						if ((!z0) || (!z1) || (z1 >= z0))
							case_fail("linear: LRDO %u didn't make the Zstd 6 level smaller (%u vs %u bytes)", cLrdoLevel, z1, z0);
						if ((ok0) && (ok1) && ((p1 < 20.0) || (p1 < p0 - max_drop)))
							case_fail("linear: LRDO %u RGB PSNR %.3f dB (LRDO 0: %.3f dB): below 20 dB or more than %.1f dB lower", cLrdoLevel, p1, p0, max_drop);
					}
				}
				case_end();
			}
		}

		// ---- Alpha: a crop of bicycle_alpha.qoi (opaque, transparent and partly transparent texels)
		{
			basisu::image ta, aimg;
			if ((dir.size()) && (basisu::load_image((dir + "/bicycle_alpha.qoi").c_str(), ta)) && (ta.get_width() >= 128) && (ta.get_height() >= 96))
			{
				aimg.resize(128, 96);
				for (uint32_t y = 0; y < 96; y++)
					for (uint32_t x = 0; x < 128; x++)
						aimg(x, y) = ta(x + (ta.get_width() - 128) / 2, y + (ta.get_height() - 96) / 2);
			}
			static const fmt_case s_alpha[] = { { "astc6x6", basis_tex_format::cASTC_LDR_6x6, false }, { "astc4x4", basis_tex_format::cASTC_LDR_4x4, true },
				{ "astc8x8", basis_tex_format::cASTC_LDR_8x8, true } };
			for (const fmt_case& fc : s_alpha)
			{
				if ((fc.m_full_only) && (!g_opts.full()))
					continue;
				if (!case_begin("astclrdo/%s/alpha", fc.m_pName))
					continue;
				const uint32_t bw = basis_tex_format_get_block_width(fc.m_fmt), bh = basis_tex_format_get_block_height(fc.m_fmt);
				if (!aimg.get_width())
					case_skip("test_files/bicycle_alpha.qoi not found");
				else if (!supported)
					case_skip("LRDO isn't compiled in");
				else
				{
					astclrdo_opts o;
					bytes f0, f1, b0, b1;
					if ((!astclrdo_params_o(fc.m_fmt, aimg, 0, o, &jp, f0)) || (!astclrdo_params_o(fc.m_fmt, aimg, cLrdoLevel, o, &jp, f1)))
						case_fail("an encode failed");
					else if ((!astclrdo_blocks(f0, b0)) || (!astclrdo_blocks(f1, b1)))
						case_fail("can't read the level data");
					else
					{
						double p0 = 0, p1 = 0;
						basisu::image d0, d1;
						const bool ok0 = astclrdo_check_file(f0, aimg, bw, bh, p0, "alpha LRDO 0", true, &d0, (bw * bh >= 80));
						const bool ok1 = astclrdo_check_file(f1, aimg, bw, bh, p1, "alpha LRDO 40", true, &d1, !astclrdo_full_cands_possible(fc.m_fmt, cLrdoLevel));
						const uint32_t z0 = zstd_size(b0, 6), z1 = zstd_size(b1, 6);
						const double a0 = ok0 ? astclrdo_psnr(aimg, d0, 3, 3) : 0.0, a1 = ok1 ? astclrdo_psnr(aimg, d1, 3, 3) : 0.0;
						vlog("  %s alpha: LRDO 0: %u bytes Zstd 6, RGB %.3f dB, A %.3f dB; LRDO %u: %u bytes, RGB %.3f dB, A %.3f dB\n", fc.m_pName, z0, p0, a0, cLrdoLevel, z1, p1, a1);
						if (b0 == b1)
							case_fail("alpha: LRDO %u didn't change the ASTC blocks", cLrdoLevel);
						if ((!z0) || (!z1) || (z1 >= z0))
							case_fail("alpha: LRDO %u didn't make the Zstd 6 level smaller (%u vs %u bytes)", cLrdoLevel, z1, z0);
						if ((ok0) && (ok1) && ((p1 < 20.0) || (p1 < p0 - 6.0) || (a1 < 20.0) || (a1 < a0 - 6.0)))
							case_fail("alpha: LRDO %u RGB %.3f dB / A %.3f dB (LRDO 0: %.3f / %.3f dB): below 20 dB or more than 6 dB lower", cLrdoLevel, p1, a1, p0, a0);
						// Opaque source blocks decode (no deblocking) to alpha 255
						const uint32_t nbx = (aimg.get_width() + bw - 1) / bw, nby = (aimg.get_height() + bh - 1) / bh;
						uint32_t opaque_blocks = 0, bad[2] = { 0, 0 }, min_a = 255;
						for (uint32_t by = 0; by < nby; by++)
							for (uint32_t bx = 0; bx < nbx; bx++)
							{
								bool opaque = true;
								for (uint32_t y = by * bh; y < basisu::minimum((by + 1) * bh, aimg.get_height()); y++)
									for (uint32_t x = bx * bw; x < basisu::minimum((bx + 1) * bw, aimg.get_width()); x++)
										opaque = opaque && (aimg(x, y).a == 255);
								if (!opaque)
									continue;
								opaque_blocks++;
								for (uint32_t k = 0; k < 2; k++)
								{
									astc_helpers::log_astc_block lb;
									uint8_t px[astc_helpers::MAX_BLOCK_PIXELS * 4];
									if ((!astc_helpers::unpack_block(&(k ? b1 : b0)[((size_t)by * nbx + bx) * 16], lb, bw, bh)) ||
										(!astc_helpers::decode_block(lb, px, bw, bh, astc_helpers::cDecodeModeSRGB8)))
									{
										bad[k]++;
										continue;
									}
									bool b = false;
									for (uint32_t i = 0; i < bw * bh; i++)
									{
										b = b || (px[i * 4 + 3] != 255);
										if (k)
											min_a = basisu::minimum<uint32_t>(min_a, px[i * 4 + 3]);
									}
									bad[k] += b ? 1 : 0;
								}
							}
						// At LRDO 0 opaque source blocks decode (no deblocking) to alpha 255. At LRDO 40 that isn't a rule for this lossy RDO (it may copy a
						// neighbour's block with alpha into one, trading alpha error for rate): measured and logged only (owner decision pending).
						vlog("  %s alpha: %u opaque source blocks; decoding to alpha < 255: LRDO 0: %u, LRDO %u: %u (lowest alpha %u; measured, not a rule)\n", fc.m_pName,
							opaque_blocks, bad[0], cLrdoLevel, bad[1], min_a);
						if ((!opaque_blocks) || (opaque_blocks == nbx * nby))
							case_fail("alpha: the crop has %u of %u opaque blocks (the test needs both kinds)", opaque_blocks, nbx * nby);
						if (bad[0])
							case_fail("alpha: %u of %u opaque source blocks don't decode to alpha 255 at LRDO 0", bad[0], opaque_blocks);
					}
				}
				case_end();
			}
		}

		// ---- Mipmaps (odd size, down to 1x1), and with --full a cubemap and a 2D array
		{
			basisu::image mimg;
			if (img.get_width())
			{
				mimg.resize(101, 67);
				for (uint32_t y = 0; y < 67; y++)
					for (uint32_t x = 0; x < 101; x++)
						mimg(x, y) = img(x + 3, y + 5);
			}
			struct mip_case { const char* m_pName; basis_tex_format m_fmt; basist::basis_texture_type m_type; uint32_t m_num_images; bool m_full_only; };
			static const mip_case s_mips[] = {
				{ "astc6x6/mips", basis_tex_format::cASTC_LDR_6x6, basist::cBASISTexType2D, 1, false },
				{ "astc12x12/mips", basis_tex_format::cASTC_LDR_12x12, basist::cBASISTexType2D, 1, true },
				{ "astc6x6/cubemap", basis_tex_format::cASTC_LDR_6x6, basist::cBASISTexTypeCubemapArray, 6, true },
				{ "astc6x6/array", basis_tex_format::cASTC_LDR_6x6, basist::cBASISTexType2DArray, 3, true } };
			for (const mip_case& mc : s_mips)
			{
				if ((mc.m_full_only) && (!g_opts.full()))
					continue;
				if (!case_begin("astclrdo/%s", mc.m_pName))
					continue;
				const uint32_t bw = basis_tex_format_get_block_width(mc.m_fmt), bh = basis_tex_format_get_block_height(mc.m_fmt);
				if (!img.get_width())
					case_skip("test_files/tough.png not found");
				else if (!supported)
					case_skip("LRDO isn't compiled in");
				else
				{
					// 2D: the 101x67 crop; cubemap: distinct 37x37 crops (square faces), array: distinct 37x29 crops
					basisu::vector<basisu::image> srcs;
					const uint32_t sw = 37, sh = (mc.m_type == basist::cBASISTexTypeCubemapArray) ? 37 : 29;
					for (uint32_t i = 0; i < mc.m_num_images; i++)
					{
						if (mc.m_num_images == 1)
						{
							srcs.push_back(mimg);
							continue;
						}
						basisu::image s(sw, sh);
						for (uint32_t y = 0; y < sh; y++)
							for (uint32_t x = 0; x < sw; x++)
								s(x, y) = img((x + i * 13) % img.get_width(), (y + i * 11) % img.get_height());
						srcs.push_back(s);
					}
					astclrdo_opts o;
					o.m_mips = true;
					o.m_tex_type = mc.m_type;
					bytes f0, f1, b0, b1;
					astclrdo_ktx2_info inf;
					if ((astclrdo_params_ex(mc.m_fmt, srcs, 0, o, &jp, f0) != basisu::basis_compressor::cECSuccess) ||
						(astclrdo_params_ex(mc.m_fmt, srcs, cLrdoLevel, o, &jp, f1) != basisu::basis_compressor::cECSuccess))
						case_fail("an encode failed");
					else if ((!astclrdo_blocks(f0, b0)) || (!astclrdo_blocks(f1, b1)) || (!astclrdo_info(f1, inf)))
						case_fail("can't read the level data");
					else
					{
						const uint32_t want_levels = basisu::get_max_mip_levels(srcs[0].get_width(), srcs[0].get_height());
						if (inf.m_levels != want_levels)
							case_fail("%u levels, expected %u (down to 1x1)", inf.m_levels, want_levels);
						double p0 = 0, p1 = 0;
						const bool ok0 = astclrdo_check_file(f0, srcs[0], bw, bh, p0, "LRDO 0", true, nullptr, (bw * bh >= 80));
						const bool ok1 = astclrdo_check_file(f1, srcs[0], bw, bh, p1, "LRDO 40", true, nullptr, !astclrdo_full_cands_possible(mc.m_fmt, cLrdoLevel));
						const uint32_t z0 = zstd_size(b0, 6), z1 = zstd_size(b1, 6);
						vlog("  %s: %u levels, level 0: LRDO 0: %u bytes Zstd 6, RGB %.3f dB; LRDO %u: %u bytes, %.3f dB\n", mc.m_pName, inf.m_levels, z0, p0, cLrdoLevel, z1, p1);
						if (b0 == b1)
							case_fail("LRDO %u didn't change level 0's ASTC blocks", cLrdoLevel);
						if ((!z0) || (!z1) || (z1 >= z0))
							case_fail("LRDO %u didn't make level 0's Zstd 6 size smaller (%u vs %u bytes)", cLrdoLevel, z1, z0);
						const double floor_db = (bw * bh >= 100) ? 15.0 : 20.0; // (12x12 on this small tough.png crop: about 18.4 dB at LRDO 0)
						if ((ok0) && (ok1) && ((p1 < floor_db) || (p1 < p0 - 6.0)))
							case_fail("LRDO %u RGB PSNR %.3f dB (LRDO 0: %.3f dB): below %.0f dB or more than 6 dB lower", cLrdoLevel, p1, p0, floor_db);
					}
				}
				case_end();
			}
		}

		// ---- basis_compressor_params::m_lz_rdo_zstd_level
		if (case_begin("astclrdo/zstd_field"))
		{
			const basis_tex_format fmt = basis_tex_format::cASTC_LDR_4x4;
			if (!img.get_width())
				case_skip("test_files/tough.png not found");
			else if (!supported)
				case_skip("LRDO isn't compiled in");
			else
			{
				astclrdo_opts o6, o19, om1, o6in19, o19nz, obad;
				o19.m_zstd_level = 19;
				om1.m_lz_rdo_zstd_level = -1;
				o6in19.m_zstd_level = 19;
				o6in19.m_lz_rdo_zstd_level = 6;
				o19nz.m_zstd_level = -1;
				o19nz.m_lz_rdo_zstd_level = 19;
				obad.m_lz_rdo_zstd_level = -2;
				bytes f6, f19, fm1, f6in19, f19nz, b6, b19, b6in19, b19nz, f0, f0bad, x, xbad;
				if ((!astclrdo_params_o(fmt, img, cLrdoLevel, o6, &jp, f6)) || (!astclrdo_params_o(fmt, img, cLrdoLevel, o19, &jp, f19)) ||
					(!astclrdo_params_o(fmt, img, cLrdoLevel, om1, &jp, fm1)) || (!astclrdo_params_o(fmt, img, cLrdoLevel, o6in19, &jp, f6in19)) ||
					(!astclrdo_params_o(fmt, img, cLrdoLevel, o19nz, &jp, f19nz)))
					case_fail("an encode failed");
				else if ((!astclrdo_blocks(f6, b6)) || (!astclrdo_blocks(f19, b19)) || (!astclrdo_blocks(f6in19, b6in19)) || (!astclrdo_blocks(f19nz, b19nz)))
					case_fail("can't read the level data");
				else
				{
					if (basisu::basis_compressor_params().m_lz_rdo_zstd_level != -1)
						case_fail("basis_compressor_params::m_lz_rdo_zstd_level defaults to %i, expected -1", (int)basisu::basis_compressor_params().m_lz_rdo_zstd_level);
					if (fm1 != f6)
						case_fail("m_lz_rdo_zstd_level -1 gives another file than the default");
					if (b6 == b19)
						case_fail("Zstd 6 and Zstd 19 files have the same blocks");
					if (b6in19 != b6)
						case_fail("m_lz_rdo_zstd_level 6 in a Zstd 19 file: the blocks differ from the Zstd 6 file's");
					if (b19nz != b19)
						case_fail("m_lz_rdo_zstd_level 19 in a KTX2 without Zstd: the blocks differ from the Zstd 19 file's");
					double p = 0;
					astclrdo_check_file(f6in19, img, 4, 4, p, "m_lz_rdo_zstd_level 6, Zstd 19 file", true, nullptr, !astclrdo_full_cands_possible(fmt, cLrdoLevel));
					astclrdo_check_file(f19nz, img, 4, 4, p, "m_lz_rdo_zstd_level 19, no Zstd", true, nullptr, !astclrdo_full_cands_possible(fmt, cLrdoLevel));
				}

				// -2 where the field isn't used: plain ASTC at LRDO 0, XUASTC LDR at LRDO 40 (same files as -1)
				if ((!astclrdo_params_o(fmt, img, 0, om1, &jp, f0)) || (!astclrdo_params_o(fmt, img, 0, obad, &jp, f0bad)) || (f0 != f0bad))
					case_fail("m_lz_rdo_zstd_level -2 at plain ASTC LRDO 0: the encode failed or differs from -1 (the field is unused there)");
				if ((!astclrdo_params_o(basis_tex_format::cXUASTC_LDR_6x6, img, cLrdoLevel, om1, &jp, x)) ||
					(!astclrdo_params_o(basis_tex_format::cXUASTC_LDR_6x6, img, cLrdoLevel, obad, &jp, xbad)) || (x != xbad))
					case_fail("m_lz_rdo_zstd_level -2 with XUASTC LDR 6x6: the encode failed or differs from -1 (XUASTC ignores the field)");

#ifdef NDEBUG
				// Invalid where it's used: process() fails with cECFailedInvalidParameters
				bytes bad;
				basisu::vector<basisu::image> srcs;
				srcs.push_back(img);
				for (int v : { -2, -5, INT_MIN })
				{
					obad.m_lz_rdo_zstd_level = v;
					basisu::basis_compressor::error_code ec;
					std::string out;
					{
						stdout_capture cap, cap_err(stderr);
						ec = astclrdo_params_ex(fmt, srcs, cLrdoLevel, obad, &jp, bad);
						out = cap.finish() + cap_err.finish();
					}
					if (ec != basisu::basis_compressor::cECFailedInvalidParameters)
						case_fail("m_lz_rdo_zstd_level %i at plain ASTC LRDO %u: error code %u, expected cECFailedInvalidParameters", v, cLrdoLevel, (uint32_t)ec);
					if (out.find("m_lz_rdo_zstd_level is") == std::string::npos)
						case_fail("m_lz_rdo_zstd_level %i: no error message naming the field (got \"%s\")", v, out.c_str());
				}
#else
				vlog("  Debug build: the invalid m_lz_rdo_zstd_level part is Release only (BASISU_ASSERT_CALLER_ERROR() asserts)\n");
#endif
			}
			case_end();
		}

		// ---- Explicit ASTC encoder backend coverage (cAuto == cASTCG, so keep explicit coverage of cBasisU e0 4x4, cASTCF, cBasisU_and_ASTCF, cASTCF_and_ASTCG, and cAutoBasisUOrASTCF)
		if (case_begin("astclrdo/explicit_comp_modes"))
		{
			if (!img.get_width())
				case_skip("test_files/tough.png not found");
			else
			{
				struct mode_case
				{
					const char* m_pName;
					basis_tex_format m_fmt;
					basisu::xuastc_ldr_astc_comp_selection m_sel;
					int m_effort;
					bool m_full_astc;
					double m_min_psnr;
				};
				static const mode_case s_modes[] = {
					{ "basisu_4x4_e0", basis_tex_format::cASTC_LDR_4x4, basisu::xuastc_ldr_astc_comp_selection::cBasisU, 0, false, 24.0 },
					{ "astcf_6x6_e3", basis_tex_format::cASTC_LDR_6x6, basisu::xuastc_ldr_astc_comp_selection::cASTCF, 3, false, 24.0 },
					{ "merge_astcf_6x6_e3", basis_tex_format::cASTC_LDR_6x6, basisu::xuastc_ldr_astc_comp_selection::cBasisU_and_ASTCF, 3, false, 24.0 },
					{ "astcf_astcg_astc4x4_e3", basis_tex_format::cASTC_LDR_4x4, basisu::xuastc_ldr_astc_comp_selection::cASTCF_and_ASTCG, 3, true, 26.0 },
					{ "astcf_astcg_astc12x12_e3", basis_tex_format::cASTC_LDR_12x12, basisu::xuastc_ldr_astc_comp_selection::cASTCF_and_ASTCG, 3, false, 15.0 },
					{ "astcf_astcg_xuastc6x6_e3", basis_tex_format::cXUASTC_LDR_6x6, basisu::xuastc_ldr_astc_comp_selection::cASTCF_and_ASTCG, 3, false, 24.0 },
					{ "astcf_astcg_xuastc12x12_e3", basis_tex_format::cXUASTC_LDR_12x12, basisu::xuastc_ldr_astc_comp_selection::cASTCF_and_ASTCG, 3, false, 15.0 },
					{ "auto_basisu_astcf_4x4_e0", basis_tex_format::cASTC_LDR_4x4, basisu::xuastc_ldr_astc_comp_selection::cAutoBasisUOrASTCF, 0, false, 24.0 },
					{ "auto_basisu_astcf_6x6_e2", basis_tex_format::cASTC_LDR_6x6, basisu::xuastc_ldr_astc_comp_selection::cAutoBasisUOrASTCF, 2, false, 24.0 },
					{ "auto_basisu_astcf_6x6_e4", basis_tex_format::cASTC_LDR_6x6, basisu::xuastc_ldr_astc_comp_selection::cAutoBasisUOrASTCF, 4, false, 24.0 },
				};
				for (const mode_case& mc : s_modes)
				{
					astclrdo_opts o;
					o.m_comp_sel = (int)mc.m_sel;
					o.m_effort = mc.m_effort;
					bytes f;
					if (!astclrdo_params_o(mc.m_fmt, img, 0, o, &jp, f))
					{
						case_fail("%s: encode failed", mc.m_pName);
						continue;
					}
					const uint32_t bw = basis_tex_format_get_block_width(mc.m_fmt), bh = basis_tex_format_get_block_height(mc.m_fmt);
					if (basis_tex_format_is_astc_ldr(mc.m_fmt))
					{
						double psnr = 0;
						if (astclrdo_check_file(f, img, bw, bh, psnr, mc.m_pName, true, nullptr, !mc.m_full_astc) && (psnr < mc.m_min_psnr))
							case_fail("%s: RGB PSNR %.3f dB below floor %.1f dB", mc.m_pName, psnr, mc.m_min_psnr);
					}
					else
					{
						ktx2_transcoder kt;
						basisu::image dec(img.get_width(), img.get_height());
						if ((!kt.init(f.data(), f.size_u32())) || (!kt.start_transcoding()) ||
							(!kt.transcode_image_level(0, 0, 0, dec.get_ptr(), img.get_total_pixels(), transcoder_texture_format::cTFRGBA32, 0, img.get_width(), img.get_height())))
							case_fail("%s: XUASTC RGBA32 transcode failed", mc.m_pName);
						else
						{
							const double psnr = astclrdo_psnr_rgb(img, dec);
							if (psnr < mc.m_min_psnr)
								case_fail("%s: XUASTC RGB PSNR %.3f dB below floor %.1f dB", mc.m_pName, psnr, mc.m_min_psnr);
						}
					}
				}
				// Verify cASTCF_and_ASTCG == cASTCG byte-identical on full_astc_path (plain ASTC 4x4, LRDO 0, SCD off)
				astclrdo_opts og, of, ofg;
				og.m_comp_sel = (int)basisu::xuastc_ldr_astc_comp_selection::cASTCG;
				og.m_effort = 3;
				of.m_comp_sel = (int)basisu::xuastc_ldr_astc_comp_selection::cASTCF;
				of.m_effort = 3;
				ofg.m_comp_sel = (int)basisu::xuastc_ldr_astc_comp_selection::cASTCF_and_ASTCG;
				ofg.m_effort = 3;
				bytes fg, ffg;
				if ((!astclrdo_params_o(basis_tex_format::cASTC_LDR_4x4, img, 0, og, &jp, fg)) ||
					(!astclrdo_params_o(basis_tex_format::cASTC_LDR_4x4, img, 0, ofg, &jp, ffg)) || (fg != ffg))
					case_fail("cASTCF_and_ASTCG != cASTCG on plain ASTC 4x4 full path");

				// Verify cASTCF_and_ASTCG merges both backends outside full_astc_path (XUASTC 6x6 e3: PSNR >= max(cASTCG, cASTCF) - 0.05 dB)
				auto decode_xuastc_psnr = [&](const bytes &buf, double &out_psnr) -> bool
				{
					ktx2_transcoder kt;
					basisu::image dec(img.get_width(), img.get_height());
					if ((!kt.init(buf.data(), buf.size_u32())) || (!kt.start_transcoding()) ||
						(!kt.transcode_image_level(0, 0, 0, dec.get_ptr(), img.get_total_pixels(), transcoder_texture_format::cTFRGBA32, 0, img.get_width(), img.get_height())))
						return false;
					out_psnr = astclrdo_psnr_rgb(img, dec);
					return true;
				};
				bytes xg, xf, xfg;
				double pg = 0, pf = 0, pfg = 0;
				if ((!astclrdo_params_o(basis_tex_format::cXUASTC_LDR_6x6, img, 0, og, &jp, xg)) ||
					(!astclrdo_params_o(basis_tex_format::cXUASTC_LDR_6x6, img, 0, of, &jp, xf)) ||
					(!astclrdo_params_o(basis_tex_format::cXUASTC_LDR_6x6, img, 0, ofg, &jp, xfg)) ||
					(!decode_xuastc_psnr(xg, pg)) || (!decode_xuastc_psnr(xf, pf)) || (!decode_xuastc_psnr(xfg, pfg)))
					case_fail("XUASTC 6x6 cASTCF_and_ASTCG relative quality encode/decode failed");
				else if (pfg < std::max(pg, pf) - 0.05)
					case_fail("XUASTC 6x6 cASTCF_and_ASTCG PSNR %.3f dB < max(cASTCG %.3f, cASTCF %.3f) - 0.05 dB", pfg, pg, pf);

				// Verify cAutoBasisUOrASTCF exact routing parity against the legacy cAuto policy (never uses ASTCG):
				// 4x4 e0 -> cBasisU; non-4x4 e0, e1/e2, opaque <=64-texel (incl. 8x8=64) e3 -> cASTCF;
				// >64-texel e3 (10x8=80), alpha e3, and e4+ (incl. e5 default) -> cBasisU_and_ASTCF.
				// Also verify plain ASTC LZ-RDO (LRDO 40, default m_full_cands=true) matches cASTCF byte-for-byte and stays in XUASTC subset.
				auto check_legacy_auto_eq = [&](const char* pTag, basis_tex_format fmt, const basisu::image& src_img, int effort, basisu::xuastc_ldr_astc_comp_selection want_sel, uint32_t lrdo = 0)
				{
					astclrdo_opts o_auto, o_ref;
					o_auto.m_comp_sel = (int)basisu::xuastc_ldr_astc_comp_selection::cAutoBasisUOrASTCF;
					o_auto.m_effort = effort;
					o_ref.m_comp_sel = (int)want_sel;
					o_ref.m_effort = effort;
					bytes ba, br;
					if ((!astclrdo_params_o(fmt, src_img, lrdo, o_auto, &jp, ba)) ||
						(!astclrdo_params_o(fmt, src_img, lrdo, o_ref, &jp, br)) || (ba != br))
						case_fail("cAutoBasisUOrASTCF %s: output differs from expected legacy target", pTag);
					else if ((lrdo > 0) && basis_tex_format_is_astc_ldr(fmt))
					{
						double psnr = 0;
						astclrdo_check_file(ba, src_img, basis_tex_format_get_block_width(fmt), basis_tex_format_get_block_height(fmt), psnr, pTag, true, nullptr, true);
					}
				};
				basisu::image small_opaque(64, 64), small_alpha(64, 64);
				for (uint32_t y = 0; y < 64; y++)
					for (uint32_t x = 0; x < 64; x++)
					{
						small_opaque(x, y) = img(x, y);
						small_alpha(x, y) = img(x, y);
						small_alpha(x, y).a = (uint8_t)(((x * 3 + y * 5) & 0x7F) + 64);
					}
				check_legacy_auto_eq("4x4_e0", basis_tex_format::cASTC_LDR_4x4, small_opaque, 0, basisu::xuastc_ldr_astc_comp_selection::cBasisU);
				check_legacy_auto_eq("6x6_e0", basis_tex_format::cASTC_LDR_6x6, small_opaque, 0, basisu::xuastc_ldr_astc_comp_selection::cASTCF);
				check_legacy_auto_eq("6x6_e2", basis_tex_format::cASTC_LDR_6x6, small_opaque, 2, basisu::xuastc_ldr_astc_comp_selection::cASTCF);
				check_legacy_auto_eq("6x6_e3_opaque", basis_tex_format::cASTC_LDR_6x6, small_opaque, 3, basisu::xuastc_ldr_astc_comp_selection::cASTCF);
				check_legacy_auto_eq("8x8_e3_opaque_64", basis_tex_format::cASTC_LDR_8x8, small_opaque, 3, basisu::xuastc_ldr_astc_comp_selection::cASTCF);
				check_legacy_auto_eq("10x8_e3_large", basis_tex_format::cASTC_LDR_10x8, small_opaque, 3, basisu::xuastc_ldr_astc_comp_selection::cBasisU_and_ASTCF);
				check_legacy_auto_eq("6x6_e3_alpha", basis_tex_format::cASTC_LDR_6x6, small_alpha, 3, basisu::xuastc_ldr_astc_comp_selection::cBasisU_and_ASTCF);
				check_legacy_auto_eq("6x6_e4", basis_tex_format::cASTC_LDR_6x6, small_opaque, 4, basisu::xuastc_ldr_astc_comp_selection::cBasisU_and_ASTCF);
				check_legacy_auto_eq("6x6_e5", basis_tex_format::cASTC_LDR_6x6, small_opaque, 5, basisu::xuastc_ldr_astc_comp_selection::cBasisU_and_ASTCF);
				check_legacy_auto_eq("xuastc6x6_e2", basis_tex_format::cXUASTC_LDR_6x6, small_opaque, 2, basisu::xuastc_ldr_astc_comp_selection::cASTCF);
				if (supported)
					check_legacy_auto_eq("6x6_e2_lrdo40", basis_tex_format::cASTC_LDR_6x6, small_opaque, 2, basisu::xuastc_ldr_astc_comp_selection::cASTCF, 40);
			}
			case_end();
		}

		// ---- Plain ASTC full / LZ-RDO seam weight vs deblocking rule
		if (case_begin("astclrdo/plain_full/seam_weight_deblock_rule"))
		{
			if (!supported)
				case_skip("LRDO isn't compiled in");
			else
			{
				const basisu::image s = astclrdo_crop_or_synth(img, 48, 48);
				// Plain ASTC LDR (4x4, 6x6) LZ-RDO with SCD=off & deblock=off: m_seam_weight 0.0f vs 2.0f must be byte-identical.
				for (basis_tex_format fmt : { basis_tex_format::cASTC_LDR_4x4, basis_tex_format::cASTC_LDR_6x6 })
				{
					astclrdo_opts o0, o2;
					o0.m_deblocking_mode = (int)basisu::xuastc_ldr_deblocking_mode::cDisabled;
					o0.m_seam_weight = 0.0f;
					o2 = o0;
					o2.m_seam_weight = 2.0f;
					bytes f0, f2;
					if ((!astclrdo_params_o(fmt, s, cLrdoLevel, o0, &jp, f0)) || (!astclrdo_params_o(fmt, s, cLrdoLevel, o2, &jp, f2)))
						case_fail("%s (deblock off): encode failed", basis_get_tex_format_name(fmt));
					else if (f0 != f2)
						case_fail("%s (SCD=off, deblock=off): m_seam_weight 0.0 vs 2.0 should be byte-identical", basis_get_tex_format_name(fmt));

					// Plain ASTC LDR LZ-RDO with deblock=on: 0.0f vs 2.0f must differ.
					o0.m_deblocking_mode = (int)basisu::xuastc_ldr_deblocking_mode::cNoSCDButEnableFilteringOnAllBlocks;
					o2.m_deblocking_mode = o0.m_deblocking_mode;
					bytes fd0, fd2, bd0, bd2;
					if ((!astclrdo_params_o(fmt, s, cLrdoLevel, o0, &jp, fd0)) || (!astclrdo_params_o(fmt, s, cLrdoLevel, o2, &jp, fd2)) ||
						(!astclrdo_blocks(fd0, bd0)) || (!astclrdo_blocks(fd2, bd2)))
						case_fail("%s (deblock on): encode failed", basis_get_tex_format_name(fmt));
					else if (bd0 == bd2)
						case_fail("%s (deblock=on): m_seam_weight 0.0 vs 2.0 produced identical blocks", basis_get_tex_format_name(fmt));
				}

				// XUASTC LDR (6x6) LRDO with SCD=off & deblock=off: m_seam_weight 0.0f vs 2.0f must differ.
				{
					astclrdo_opts x0, x2;
					x0.m_deblocking_mode = (int)basisu::xuastc_ldr_deblocking_mode::cDisabled;
					x0.m_seam_weight = 0.0f;
					x2 = x0;
					x2.m_seam_weight = 2.0f;
					bytes fx0, fx2;
					if ((!astclrdo_params_o(basis_tex_format::cXUASTC_LDR_6x6, s, cLrdoLevel, x0, &jp, fx0)) ||
						(!astclrdo_params_o(basis_tex_format::cXUASTC_LDR_6x6, s, cLrdoLevel, x2, &jp, fx2)))
						case_fail("XUASTC 6x6 (deblock off): encode failed");
					else if (fx0 == fx2)
						case_fail("XUASTC 6x6 (SCD=off, deblock=off): m_seam_weight 0.0 vs 2.0 produced identical files");
				}
			}
			case_end();
		}

		// ---- Luminance + high-contrast varying alpha & tiled 4-partition/mixed-CEM copy across strip seams
		if (case_begin("astclrdo/plain_full/lum_dual_plane_and_tiled_copy"))
		{
			if (!supported)
				case_skip("LRDO isn't compiled in");
			else
			{
				static const uint8_t s_qcol[4][3] = {
					{ 230, 35, 45 }, { 30, 215, 60 }, { 45, 70, 235 }, { 235, 210, 35 }
				};
				const std::vector<int> efforts = g_opts.full() ? std::vector<int>{ 2, 4, 6 } : std::vector<int>{ 2, 6 };
				const std::vector<basis_tex_format> fmts = g_opts.full()
					? std::vector<basis_tex_format>{ basis_tex_format::cASTC_LDR_4x4, basis_tex_format::cASTC_LDR_8x8 }
					: std::vector<basis_tex_format>{ basis_tex_format::cASTC_LDR_4x4 };

				for (basis_tex_format fmt : fmts)
				{
					const uint32_t bw = basis_tex_format_get_block_width(fmt), bh = basis_tex_format_get_block_height(fmt);
					const uint32_t hw = bw / 2u, hh = bh / 2u;

					// (1) 48x48 grayscale + high-contrast varying alpha (aligned to block half-cells for CEM 4/5 & dual-plane)
					basisu::image lum_alpha(48, 48);
					for (uint32_t y = 0; y < 48; y++)
						for (uint32_t x = 0; x < 48; x++)
						{
							const uint8_t l = (uint8_t)basisu::clamp<int>((int)((x * 180u + y * 60u) / 48u) + ((((x / bw) ^ (y / bh)) & 1u) ? 20 : 0), 10, 245);
							const bool hi_a = ((((x % bw) < hw) ^ ((y % bh) < hh)) != 0);
							const uint8_t a = (y < 24u)
								? (hi_a ? (uint8_t)(224u + ((x + y) & 15u)) : (uint8_t)(16u + ((x * 3u + y) & 15u)))
								: (uint8_t)(24u + (((x % bw) * 200u) / bw) + ((y & 3u) * 4u));
							lum_alpha(x, y).r = l;
							lum_alpha(x, y).g = l;
							lum_alpha(x, y).b = l;
							lum_alpha(x, y).a = a;
						}

					// (2) 64x48 tiled/repeated 4-quadrant high-contrast colorful blocks across strip seams
					basisu::image tiled(64, 48);
					for (uint32_t y = 0; y < 48; y++)
						for (uint32_t x = 0; x < 64; x++)
						{
							const uint32_t tx = x % bw, ty = y % bh;
							const uint32_t q = ((ty >= hh) ? 2u : 0u) | ((tx >= hw) ? 1u : 0u);
							const uint32_t rot = ((x / bw) + (y / bh)) & 3u;
							const uint32_t ci = (q + rot) & 3u;
							const int tweak = (int)((tx & 1u) * 6u + (ty & 1u) * 4u) - 5;
							tiled(x, y).r = (uint8_t)basisu::clamp<int>((int)s_qcol[ci][0] + tweak, 0, 255);
							tiled(x, y).g = (uint8_t)basisu::clamp<int>((int)s_qcol[ci][1] + tweak, 0, 255);
							tiled(x, y).b = (uint8_t)basisu::clamp<int>((int)s_qcol[ci][2] + tweak, 0, 255);
							tiled(x, y).a = 255;
						}

					for (int eff : efforts)
					{
						astclrdo_opts o;
						o.m_effort = eff;
						o.m_full_cands = true;
						o.m_debug_output = true;

						bytes fl, ft;
						bool ok_l = false, ok_t = false;
						{
							stdout_capture cap, cap_err(stderr);
							ok_l = astclrdo_params_o(fmt, lum_alpha, cLrdoLevel, o, &jp, fl);
							astclrdo_opts ot = o;
							ot.m_force_stripes = 2;
							ok_t = astclrdo_params_o(fmt, tiled, cLrdoLevel, ot, &jp, ft);
							(void)cap.finish();
							(void)cap_err.finish();
						}

						if (!ok_l)
							case_fail("%s e%d lum_alpha: encode failed", basis_get_tex_format_name(fmt), eff);
						else
						{
							double psnr = 0;
							basisu::image dec;
							if (astclrdo_check_file(fl, lum_alpha, bw, bh, psnr, "lum_alpha", true, &dec, false))
							{
								const double apsnr = astclrdo_psnr(lum_alpha, dec, 3, 3);
								const double a_floor = (bw >= 8) ? 15.0 : 20.0;
								if ((psnr < 20.0) || (apsnr < a_floor))
									case_fail("%s e%d lum_alpha: RGB %.3f / A %.3f dB below floor (20 / %.0f dB)", basis_get_tex_format_name(fmt), eff, psnr, apsnr, a_floor);
							}
						}

						if (!ok_t)
							case_fail("%s e%d tiled: encode failed", basis_get_tex_format_name(fmt), eff);
						else
						{
							double psnr = 0;
							if (astclrdo_check_file(ft, tiled, bw, bh, psnr, "tiled", true, nullptr, false) && (psnr < 20.0))
								case_fail("%s e%d tiled: RGB %.3f dB below 20 dB", basis_get_tex_format_name(fmt), eff, psnr);
						}
					}
				}
			}
			case_end();
		}

		// ---- Direct astc_ldr::compress_image_plain_astc_full() API + contract misuse checks
		if (case_begin("astclrdo/plain_full/contract_misuse_and_direct_api"))
		{
			basisu::image s = astclrdo_crop_or_synth(img, 32, 32);
			for (uint32_t y = 0; y < 32; y++)
				for (uint32_t x = 0; x < 32; x++)
					s(x, y).a = (x < 16) ? 255 : (uint8_t)(48u + ((x * 7u + y * 5u) & 0x7Fu));

			basisu::astc_ldr::astc_ldr_encode_config cfg;
			cfg.m_astc_block_width = 4;
			cfg.m_astc_block_height = 4;
			cfg.m_effort_level = 2;
			cfg.m_plain_astc_output = true;
			cfg.m_rdo_level = 0;
			cfg.m_scd_enabled = false;
			cfg.m_use_astcg = true;
			cfg.m_debug_output = true;
			cfg.m_debug_output_image_metrics = false;

			basisu::vector2D<astc_helpers::log_astc_block> coded_blocks;
			bool ok = false;
			{
				stdout_capture cap, cap_err(stderr);
				ok = basisu::astc_ldr::compress_image_plain_astc_full(s, coded_blocks, cfg, jp);
				(void)cap.finish();
				(void)cap_err.finish();
			}
			if ((!ok) || (coded_blocks.get_width() != 8) || (coded_blocks.get_height() != 8))
				case_fail("direct compress_image_plain_astc_full() failed or wrong dims (%ux%u)", coded_blocks.get_width(), coded_blocks.get_height());
			else
			{
				bytes packed((size_t)8 * 8 * 16, 0);
				basisu::image dec(32, 32);
				for (uint32_t by = 0; by < 8; by++)
					for (uint32_t bx = 0; bx < 8; bx++)
					{
						astc_helpers::astc_block pb = {};
						if (!astc_helpers::pack_astc_block(pb, coded_blocks(bx, by)))
						{
							case_fail("direct plain_astc_full: pack_astc_block failed at (%u,%u)", bx, by);
							continue;
						}
						memcpy(&packed[((size_t)by * 8 + bx) * 16], &pb, 16);
						uint8_t px[16 * 4];
						if (!astc_helpers::decode_block(coded_blocks(bx, by), px, 4, 4, astc_helpers::cDecodeModeSRGB8))
							case_fail("direct plain_astc_full: decode_block failed at (%u,%u)", bx, by);
						else
							for (uint32_t py = 0; py < 4; py++)
								for (uint32_t px_i = 0; px_i < 4; px_i++)
								{
									const uint32_t idx = (py * 4 + px_i) * 4;
									dec(bx * 4 + px_i, by * 4 + py).r = px[idx + 0];
									dec(bx * 4 + px_i, by * 4 + py).g = px[idx + 1];
									dec(bx * 4 + px_i, by * 4 + py).b = px[idx + 2];
									dec(bx * 4 + px_i, by * 4 + py).a = px[idx + 3];
								}
					}
				const uint32_t bad = astclrdo_bad_blocks(packed, 4, 4, true, false, false);
				if (bad)
					case_fail("direct plain_astc_full: %u invalid blocks", bad);
				const double psnr_rgb = astclrdo_psnr_rgb(s, dec);
				const double psnr_a = astclrdo_psnr(s, dec, 3, 3);
				if ((psnr_rgb < 20.0) || (psnr_a < 20.0))
					case_fail("direct plain_astc_full: RGB %.3f / A %.3f dB below 20 dB", psnr_rgb, psnr_a);
			}

#ifdef NDEBUG
			auto expect_fail = [&](const char* pTag, const basisu::image& im, const basisu::astc_ldr::astc_ldr_encode_config& bad_cfg)
			{
				basisu::vector2D<astc_helpers::log_astc_block> blks;
				bool res = true;
				{
					stdout_capture cap, cap_err(stderr);
					res = basisu::astc_ldr::compress_image_plain_astc_full(im, blks, bad_cfg, jp);
					(void)cap.finish();
					(void)cap_err.finish();
				}
				if (res || blks.get_width() || blks.get_height())
					case_fail("contract misuse %s: expected false + empty output (got res=%u, dims=%ux%u)", pTag, (uint32_t)res, blks.get_width(), blks.get_height());
			};

			basisu::astc_ldr::astc_ldr_encode_config base_cfg = cfg;
			base_cfg.m_debug_output = false;

			{
				basisu::astc_ldr::astc_ldr_encode_config c = base_cfg;
				c.m_plain_astc_output = false;
				expect_fail("not_plain_astc_output", s, c);
			}
			{
				basisu::astc_ldr::astc_ldr_encode_config c = base_cfg;
				c.m_rdo_level = 20;
				expect_fail("rdo_level_20", s, c);
			}
			{
				basisu::astc_ldr::astc_ldr_encode_config c = base_cfg;
				c.m_scd_enabled = true;
				expect_fail("scd_enabled", s, c);
			}
			{
				basisu::image empty_img;
				expect_fail("dims_0x0", empty_img, base_cfg);
			}
			{
				basisu::astc_ldr::astc_ldr_encode_config c = base_cfg;
				c.m_astc_block_width = 7;
				c.m_astc_block_height = 7;
				expect_fail("block_size_7x7", s, c);
			}
			{
				basisu::astc_ldr::astc_ldr_encode_config c = base_cfg;
				c.m_comp_weights[0] = 0; c.m_comp_weights[1] = 1; c.m_comp_weights[2] = 1; c.m_comp_weights[3] = 1;
				expect_fail("comp_weights_0", s, c);
			}
			{
				basisu::astc_ldr::astc_ldr_encode_config c = base_cfg;
				c.m_comp_weights[0] = 257; c.m_comp_weights[1] = 1; c.m_comp_weights[2] = 1; c.m_comp_weights[3] = 1;
				expect_fail("comp_weights_257", s, c);
			}
#else
			vlog("  Debug build: compress_image_plain_astc_full contract misuse checks are Release only (BASISU_ASSERT_CALLER_ERROR() asserts)\n");
#endif
			case_end();
		}

		// ---- ASTCG->ASTCF watchdog toggle, status output gating, and Tier-2 suppression under cASTCF_and_ASTCG
		if (case_begin("astclrdo/watchdog/toggle_and_tier2_suppression"))
		{
			const basisu::image crop = astclrdo_crop_or_synth(img, 48, 48);

			// Smooth gradient image (guaranteed 0 watchdog trips for deterministic stdout status-line checks).
			basisu::image clean(48, 48);
			for (uint32_t y = 0; y < 48; y++)
				for (uint32_t x = 0; x < 48; x++)
				{
					clean(x, y).r = (uint8_t)(40u + x * 4u);
					clean(x, y).g = (uint8_t)(40u + y * 4u);
					clean(x, y).b = (uint8_t)(220u - (x + y) * 2u);
					clean(x, y).a = 255;
				}

			// Adversarial high-contrast checkerboard + extreme uncorrelated RGB/alpha transitions.
			basisu::image adv(48, 48);
			for (uint32_t y = 0; y < 48; y++)
				for (uint32_t x = 0; x < 48; x++)
				{
					const uint32_t mode = ((x / 16u) + (y / 16u) * 3u) % 4u;
					if (mode == 0)
					{
						const bool c = ((x ^ y) & 1u) != 0;
						adv(x, y).r = c ? 255 : 0;
						adv(x, y).g = c ? 0 : 255;
						adv(x, y).b = ((x & 1u) != 0) ? 255 : 0;
						adv(x, y).a = ((y & 1u) != 0) ? 255 : 0;
					}
					else if (mode == 1)
					{
						const bool c = (((x >> 1) ^ (y >> 1)) & 1u) != 0;
						adv(x, y).r = c ? 250 : 5;
						adv(x, y).g = c ? 5 : 250;
						adv(x, y).b = (uint8_t)((x * 37u + y * 91u) & 255u);
						adv(x, y).a = ((x ^ y) & 1u) ? 254 : 1;
					}
					else if (mode == 2)
					{
						// Independent full-range 0/255 per-channel white noise (variance 127.5^2 = 16256 > Tier-2c 8186 threshold),
						// ensuring plain cASTCG trips the Tier-2 watchdog while cASTCF_and_ASTCG suppresses it.
						uint32_t h = (x * 73856093u) ^ (y * 19349663u) ^ 0xA53C91F7u;
						h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
						adv(x, y).r = (h & 1u) ? 255 : 0;
						adv(x, y).g = (h & 2u) ? 255 : 0;
						adv(x, y).b = (h & 4u) ? 255 : 0;
						adv(x, y).a = (h & 8u) ? 255 : 0;
					}
					else
					{
						adv(x, y).r = (x & 2u) ? 255 : 0;
						adv(x, y).g = (y & 2u) ? 255 : 0;
						adv(x, y).b = ((x + y) & 2u) ? 255 : 0;
						adv(x, y).a = 255;
					}
				}

			// 1. Toggle m_xuastc_ldr_astcg_watchdog true vs false on XUASTC (6x6) and plain ASTC full (4x4, 8x8).
			for (int wd = 0; wd < 2; wd++)
			{
				astclrdo_opts o;
				o.m_astcg_watchdog = (wd != 0);
				o.m_effort = 2;

				bytes fx, f4, f8;
				{
					stdout_capture cap, cap_err(stderr);
					if (!astclrdo_params_o(basis_tex_format::cXUASTC_LDR_6x6, crop, 0, o, &jp, fx))
						case_fail("XUASTC 6x6 watchdog=%d: encode failed", wd);
					if (!astclrdo_params_o(basis_tex_format::cASTC_LDR_4x4, crop, 0, o, &jp, f4))
						case_fail("ASTC 4x4 full watchdog=%d: encode failed", wd);
					if (!astclrdo_params_o(basis_tex_format::cASTC_LDR_8x8, crop, 0, o, &jp, f8))
						case_fail("ASTC 8x8 full watchdog=%d: encode failed", wd);
					(void)cap.finish();
					(void)cap_err.finish();
				}

				basisu::image dec;
				if (fx.size() && astclrdo_decode_xuastc_rgba32(fx, 48, 48, dec, "XUASTC 6x6 watchdog"))
				{
					const double p = astclrdo_psnr_rgb(crop, dec);
					if (p < 20.0)
						case_fail("XUASTC 6x6 watchdog=%d: RGB PSNR %.3f dB < 20 dB", wd, p);
				}
				double p4 = 0, p8 = 0;
				if (f4.size() && astclrdo_check_file(f4, crop, 4, 4, p4, "ASTC 4x4 full watchdog", true, nullptr, false) && (p4 < 20.0))
					case_fail("ASTC 4x4 full watchdog=%d: RGB PSNR %.3f dB < 20 dB", wd, p4);
				if (f8.size() && astclrdo_check_file(f8, crop, 8, 8, p8, "ASTC 8x8 full watchdog", true, nullptr, false) && (p8 < 20.0))
					case_fail("ASTC 8x8 full watchdog=%d: RGB PSNR %.3f dB < 20 dB", wd, p8);
			}

			// 2. Status output gating: 0-trip encodes emit no [astcg-watchdog] line; Tier-2 Note appears iff m_status_output == true && watchdog == true.
			for (basis_tex_format fmt : { basis_tex_format::cXUASTC_LDR_6x6, basis_tex_format::cASTC_LDR_4x4 })
			{
				astclrdo_opts o_on, o_off, o_wd_off;
				o_on.m_effort = 2; o_on.m_astcg_watchdog = true; o_on.m_status_output = true;
				o_off.m_effort = 2; o_off.m_astcg_watchdog = true; o_off.m_status_output = false;
				o_wd_off.m_effort = 2; o_wd_off.m_astcg_watchdog = false; o_wd_off.m_status_output = true;

				bytes f;
				std::string out_clean, out_off, out_wd_off;
				{
					stdout_capture cap, cap_err(stderr);
					if (!astclrdo_params_o(fmt, clean, 0, o_on, &jp, f))
						case_fail("%s status=true: encode failed", basis_get_tex_format_name(fmt));
					out_clean = cap.finish() + cap_err.finish();
				}
				{
					stdout_capture cap, cap_err(stderr);
					if (!astclrdo_params_o(fmt, adv, 0, o_off, &jp, f))
						case_fail("%s status=false: encode failed", basis_get_tex_format_name(fmt));
					out_off = cap.finish() + cap_err.finish();
				}
				{
					stdout_capture cap, cap_err(stderr);
					if (!astclrdo_params_o(fmt, adv, 0, o_wd_off, &jp, f))
						case_fail("%s watchdog=false status=true: encode failed", basis_get_tex_format_name(fmt));
					out_wd_off = cap.finish() + cap_err.finish();
				}

				if (out_clean.find("[astcg-watchdog]") != std::string::npos)
					case_fail("%s: unexpected [astcg-watchdog] line on 0-trip clean image", basis_get_tex_format_name(fmt));
				if (out_off.find("[astcg-watchdog]") != std::string::npos)
					case_fail("%s: unexpected [astcg-watchdog] line with m_status_output=false", basis_get_tex_format_name(fmt));
				if (out_wd_off.find("[astcg-watchdog]") != std::string::npos)
					case_fail("%s: unexpected [astcg-watchdog] line with m_xuastc_ldr_astcg_watchdog=false", basis_get_tex_format_name(fmt));
			}

			// 3. Tier-2 suppression under cASTCF_and_ASTCG (m_use_astcf=true) + positive control under plain cASTCG + adversarial blocks at effort 0 & 2.
			uint32_t tier2_pos_hits = 0;
			for (int eff : { 0, 2 })
			{
				astclrdo_opts o_merge;
				o_merge.m_comp_sel = (int)basisu::xuastc_ldr_astc_comp_selection::cASTCF_and_ASTCG;
				o_merge.m_effort = eff;
				o_merge.m_astcg_watchdog = true;
				o_merge.m_status_output = true;

				bytes fm;
				std::string out_m;
				bool ok_m = false;
				{
					stdout_capture cap, cap_err(stderr);
					ok_m = astclrdo_params_o(basis_tex_format::cXUASTC_LDR_6x6, adv, 0, o_merge, &jp, fm);
					out_m = cap.finish() + cap_err.finish();
				}
				if (!ok_m)
					case_fail("cASTCF_and_ASTCG adv e%d: encode failed", eff);
				else
				{
					basisu::image dec;
					astclrdo_decode_xuastc_rgba32(fm, 48, 48, dec, "cASTCF_and_ASTCG adv");
					if (out_m.find("tier2_probes=") != std::string::npos)
						case_fail("cASTCF_and_ASTCG adv e%d: Tier-2 watchdog should be suppressed when m_use_astcf=true (got: %s)", eff, out_m.c_str());
					if (out_m.find("[astcg-watchdog]") != std::string::npos)
						case_fail("cASTCF_and_ASTCG adv e%d: unexpected [astcg-watchdog] line when 0 blocks tripped (got: %s)", eff, out_m.c_str());
				}

				// Positive control: plain cASTCG (m_use_astcf=false, wd=1) on adv should fire Tier-2 probes (so suppression above proves something).
				// Also verify adversarial blocks cleanly encode under plain ASTC full & XUASTC with watchdog on/off.
				for (int wd = 0; wd < 2; wd++)
				{
					astclrdo_opts oa;
					oa.m_effort = eff;
					oa.m_astcg_watchdog = (wd != 0);
					oa.m_status_output = (wd != 0);
					bytes fa4, fax;
					bool ok4 = false, okx = false;
					std::string out_x;
					{
						stdout_capture cap, cap_err(stderr);
						ok4 = astclrdo_params_o(basis_tex_format::cASTC_LDR_4x4, adv, 0, oa, &jp, fa4);
						(void)cap.finish();
						(void)cap_err.finish();
					}
					{
						stdout_capture cap, cap_err(stderr);
						okx = astclrdo_params_o(basis_tex_format::cXUASTC_LDR_6x6, adv, 0, oa, &jp, fax);
						out_x = cap.finish() + cap_err.finish();
					}
					if (wd && okx && (out_x.find("Note: [astcg-watchdog]") != std::string::npos) && (out_x.find("tier2_probes=") != std::string::npos))
						tier2_pos_hits++;
					double p4 = 0;
					if ((!ok4) || (!astclrdo_check_file(fa4, adv, 4, 4, p4, "adv plain 4x4", true, nullptr, false)))
						case_fail("adv plain 4x4 e%d wd=%d failed", eff, wd);
					basisu::image dec;
					if ((!okx) || (!astclrdo_decode_xuastc_rgba32(fax, 48, 48, dec, "adv XUASTC 6x6")))
						case_fail("adv XUASTC 6x6 e%d wd=%d failed", eff, wd);
				}
			}
			if (!tier2_pos_hits)
				case_fail("positive control: plain cASTCG (wd=1) on adv never logged tier2_probes= (Tier-2 suppression test proves nothing)");
			case_end();
		}

		// ---- Retuned LZ-RDO efforts & solid-candidate tests
		if (case_begin("astclrdo/efforts_and_solid"))
		{
			if (!supported)
				case_skip("LRDO isn't compiled in");
			else
			{
				const basisu::image s = astclrdo_crop_or_synth(img, 64, 48);
				basisu::job_pool jp1(1);

				const std::vector<basis_tex_format> fmts = g_opts.full()
					? std::vector<basis_tex_format>{ basis_tex_format::cASTC_LDR_4x4, basis_tex_format::cASTC_LDR_6x6 }
					: std::vector<basis_tex_format>{ basis_tex_format::cASTC_LDR_4x4 };
				const std::vector<int> efforts = g_opts.full()
					? std::vector<int>{ 0, 1, 2, 5, 6 }
					: std::vector<int>{ 0, 2, 5 };

				for (basis_tex_format fmt : fmts)
				{
					const uint32_t bw = basis_tex_format_get_block_width(fmt), bh = basis_tex_format_get_block_height(fmt);
					for (int eff : efforts)
					{
						astclrdo_opts o;
						o.m_effort = eff;
						bytes f0, f4, f1, b0, b4;
						if ((!astclrdo_params_o(fmt, s, 0, o, &jp, f0)) || (!astclrdo_params_o(fmt, s, cLrdoLevel, o, &jp, f4)) ||
							(!astclrdo_params_o(fmt, s, cLrdoLevel, o, &jp1, f1)) || (!astclrdo_blocks(f0, b0)) || (!astclrdo_blocks(f4, b4)))
						{
							case_fail("%s e%d: encode failed", basis_get_tex_format_name(fmt), eff);
							continue;
						}
						if (f4 != f1)
							case_fail("%s e%d: 1T vs 4T output differs", basis_get_tex_format_name(fmt), eff);
						double psnr = 0;
						const bool ok = astclrdo_check_file(f4, s, bw, bh, psnr, "efforts", true, nullptr, !astclrdo_full_cands_possible(fmt, cLrdoLevel));
						const uint32_t z0 = zstd_size(b0, 6), z1 = zstd_size(b4, 6);
						if ((!z0) || (!z1) || (z1 >= z0))
							case_fail("%s e%d: Zstd 6 size did not shrink (%u vs %u)", basis_get_tex_format_name(fmt), eff, z1, z0);
						if (ok && (psnr < 20.0))
							case_fail("%s e%d: RGB PSNR %.3f dB < 20 dB", basis_get_tex_format_name(fmt), eff, psnr);
					}
				}

				// Solid-candidate test: 96x72 flat-color bands with slight 1-2 LSB random speckle (so LRDO 0 encodes non-solid blocks while
				// LZ-RDO at LRDO 60 collapses speckled blocks to exact void-extent solid candidates matching neighboring blocks).
				basisu::image bands(96, 72);
				uint32_t sseed = 0x7A3195C3u;
				for (uint32_t y = 0; y < 72; y++)
					for (uint32_t x = 0; x < 96; x++)
					{
						sseed = sseed * 1664525u + 1013904223u;
						const bool band_b = ((y / 24u) & 1u) != 0;
						int br = band_b ? 180 : 80;
						int bg = band_b ? 90 : 140;
						int bb = band_b ? 60 : 200;
						// Leave first block column exact solid and add tiny +-1 LSB speckle on ~12% of remaining pixels.
						if ((x >= 12u) && ((sseed >> 24) < 32u))
						{
							const int d = ((sseed >> 16) & 1u) ? 1 : -1;
							br += d; bg -= d; bb += d;
						}
						bands(x, y) = basisu::color_rgba((uint8_t)br, (uint8_t)bg, (uint8_t)bb, 255);
					}

				struct solid_cfg { basis_tex_format m_fmt; int m_effort; bool m_full_only; };
				static const solid_cfg s_solids[] = {
					{ basis_tex_format::cASTC_LDR_4x4, 0, false },
					{ basis_tex_format::cASTC_LDR_4x4, 2, false },
					{ basis_tex_format::cASTC_LDR_4x4, 5, false },
					{ basis_tex_format::cASTC_LDR_6x6, 0, false },
					{ basis_tex_format::cASTC_LDR_6x6, 2, false },
					{ basis_tex_format::cASTC_LDR_6x6, 5, false },
					{ basis_tex_format::cASTC_LDR_12x12, 6, true },
				};
				for (const solid_cfg& sc : s_solids)
				{
					if (sc.m_full_only && (!g_opts.full()))
						continue;
					const uint32_t bw = basis_tex_format_get_block_width(sc.m_fmt), bh = basis_tex_format_get_block_height(sc.m_fmt);
					astclrdo_opts o;
					o.m_effort = sc.m_effort;
					bytes f0, f60, b0, b60;
					if ((!astclrdo_params_o(sc.m_fmt, bands, 0, o, &jp, f0)) || (!astclrdo_params_o(sc.m_fmt, bands, 60, o, &jp, f60)) ||
						(!astclrdo_blocks(f0, b0)) || (!astclrdo_blocks(f60, b60)))
					{
						case_fail("solid %s e%d: encode failed", basis_get_tex_format_name(sc.m_fmt), sc.m_effort);
						continue;
					}
					double psnr = 0;
					const bool ok_chk = astclrdo_check_file(f60, bands, bw, bh, psnr, "solid_cand", true, nullptr, !astclrdo_full_cands_possible(sc.m_fmt, 60));
					const uint32_t nbx = (bands.get_width() + bw - 1) / bw;
					uint32_t solid_blks_0 = 0, solid_blks_60 = 0, speckled_solid_0 = 0, speckled_solid_60 = 0;
					const size_t nblks = b60.size() / 16;
					for (size_t i = 0; i < nblks; i++)
					{
						const uint32_t bx = (uint32_t)(i % nbx);
						const bool in_speckled = (bx * bw >= 12u);
						astc_helpers::log_astc_block lb0, lb60;
						if ((i * 16 + 16 <= b0.size()) && astc_helpers::unpack_block(&b0[i * 16], lb0, bw, bh) && lb0.m_solid_color_flag_ldr)
						{
							solid_blks_0++;
							if (in_speckled)
								speckled_solid_0++;
						}
						if (astc_helpers::unpack_block(&b60[i * 16], lb60, bw, bh) && lb60.m_solid_color_flag_ldr)
						{
							solid_blks_60++;
							if (in_speckled)
								speckled_solid_60++;
						}
					}
					const uint32_t z0 = zstd_size(b0, 6), z60 = zstd_size(b60, 6);
					vlog("  solid %s e%d: solid_blks %u -> %u (speckled %u -> %u), Zstd6 %u -> %u, RGB PSNR %.3f dB\n",
						basis_get_tex_format_name(sc.m_fmt), sc.m_effort, solid_blks_0, solid_blks_60, speckled_solid_0, speckled_solid_60, z0, z60, psnr);
					if (solid_blks_60 <= solid_blks_0)
						case_fail("solid %s e%d: expected solid void-extent blocks to increase under LRDO 60 (%u vs LRDO 0 %u)",
							basis_get_tex_format_name(sc.m_fmt), sc.m_effort, solid_blks_60, solid_blks_0);
					if (speckled_solid_60 <= speckled_solid_0)
						case_fail("solid %s e%d: expected speckled-region void-extent blocks to increase under LRDO 60 (%u vs LRDO 0 %u)",
							basis_get_tex_format_name(sc.m_fmt), sc.m_effort, speckled_solid_60, speckled_solid_0);
					if (ok_chk && ((!std::isfinite(psnr)) || (!(psnr >= 25.0))))
						case_fail("solid %s e%d: RGB PSNR %.3f dB < 25 dB (or non-finite)", basis_get_tex_format_name(sc.m_fmt), sc.m_effort, psnr);
					if ((!z0) || (!z60) || (z60 >= z0))
						case_fail("solid %s e%d: Zstd 6 size did not drop (%u vs %u)", basis_get_tex_format_name(sc.m_fmt), sc.m_effort, z60, z0);
				}
			}
			case_end();
		}

		// ---- Comp selection: cAuto == cASTCG parity, cASTCF_and_ASTCG with SCD, out-of-range enum rejection
		if (case_begin("astclrdo/comp_selection/cauto_and_merge"))
		{
			const basisu::image s = astclrdo_crop_or_synth(img, 64, 48);

			auto check_cauto_eq_astcg = [&](const char* pTag, basis_tex_format fmt, int effort, uint32_t lrdo)
			{
				astclrdo_opts oa, og;
				oa.m_comp_sel = (int)basisu::xuastc_ldr_astc_comp_selection::cAuto;
				oa.m_effort = effort;
				og.m_comp_sel = (int)basisu::xuastc_ldr_astc_comp_selection::cASTCG;
				og.m_effort = effort;
				bytes fa, fg;
				if ((!astclrdo_params_o(fmt, s, lrdo, oa, &jp, fa)) || (!astclrdo_params_o(fmt, s, lrdo, og, &jp, fg)))
					case_fail("cAuto==cASTCG %s: encode failed", pTag);
				else if (fa != fg)
					case_fail("cAuto==cASTCG %s: output differs (%u vs %u bytes)", pTag, fa.size_u32(), fg.size_u32());
			};
			check_cauto_eq_astcg("plain_4x4_e0", basis_tex_format::cASTC_LDR_4x4, 0, 0);
			check_cauto_eq_astcg("plain_6x6_e2_lrdo40", basis_tex_format::cASTC_LDR_6x6, 2, cLrdoLevel);
			check_cauto_eq_astcg("xuastc_6x6_e2", basis_tex_format::cXUASTC_LDR_6x6, 2, 0);

			// Exercise cASTCF_and_ASTCG with SCD on 10x8 e3 (80 texels -> default deblocking enables SCD).
			{
				astclrdo_opts om;
				om.m_comp_sel = (int)basisu::xuastc_ldr_astc_comp_selection::cASTCF_and_ASTCG;
				om.m_effort = 3;
				bytes f_plain, f_xu;
				if (!astclrdo_params_o(basis_tex_format::cASTC_LDR_10x8, s, 0, om, &jp, f_plain))
					case_fail("cASTCF_and_ASTCG plain 10x8 e3 SCD: encode failed");
				else
				{
					double psnr = 0;
					if (astclrdo_check_file(f_plain, s, 10, 8, psnr, "cASTCF_and_ASTCG 10x8 SCD", true, nullptr, true) && (psnr < 16.0))
						case_fail("cASTCF_and_ASTCG plain 10x8 e3 SCD: RGB PSNR %.3f dB < 16 dB", psnr);
				}
				if (!astclrdo_params_o(basis_tex_format::cXUASTC_LDR_10x8, s, 0, om, &jp, f_xu))
					case_fail("cASTCF_and_ASTCG XUASTC 10x8 e3 SCD: encode failed");
				else
				{
					basisu::image dec;
					if (astclrdo_decode_xuastc_rgba32(f_xu, 64, 48, dec, "cASTCF_and_ASTCG XUASTC 10x8 SCD"))
					{
						const double psnr = astclrdo_psnr_rgb(s, dec);
						if (psnr < 16.0)
							case_fail("cASTCF_and_ASTCG XUASTC 10x8 e3 SCD: RGB PSNR %.3f dB < 16 dB", psnr);
					}
				}

				if (g_opts.full())
				{
					bytes f12, fx12;
					if (!astclrdo_params_o(basis_tex_format::cASTC_LDR_12x12, s, 0, om, &jp, f12))
						case_fail("cASTCF_and_ASTCG plain 12x12 e3 SCD: encode failed");
					else
					{
						double psnr = 0;
						if (astclrdo_check_file(f12, s, 12, 12, psnr, "cASTCF_and_ASTCG 12x12 SCD", true, nullptr, true) && (psnr < 15.0))
							case_fail("cASTCF_and_ASTCG plain 12x12 e3 SCD: RGB PSNR %.3f dB < 15 dB", psnr);
					}
					astclrdo_opts om_dct = om;
					om_dct.m_use_dct = true;
					om_dct.m_quality_level = 60;
					if (!astclrdo_params_o(basis_tex_format::cXUASTC_LDR_12x12, s, 0, om_dct, &jp, fx12))
						case_fail("cASTCF_and_ASTCG XUASTC 12x12 e3 DCT Q60: encode failed");
					else
					{
						basisu::image dec;
						if (astclrdo_decode_xuastc_rgba32(fx12, 64, 48, dec, "cASTCF_and_ASTCG XUASTC 12x12 DCT Q60"))
						{
							const double psnr = astclrdo_psnr_rgb(s, dec);
							if (psnr < 14.0)
								case_fail("cASTCF_and_ASTCG XUASTC 12x12 DCT Q60: RGB PSNR %.3f dB < 14 dB", psnr);
						}
					}
				}
			}

			// Out-of-range m_xuastc_ldr_astc_comp_selection enum must return cECFailedInvalidParameters.
			for (int bad_sel : { -1, (int)basisu::xuastc_ldr_astc_comp_selection::cTotal, 999 })
			{
				basisu::basis_compressor_params p;
				p.set_format_mode(basis_tex_format::cASTC_LDR_4x4);
				p.m_source_images.push_back(astclrdo_crop_or_synth(s, 16, 16));
				p.m_create_ktx2_file = true;
				p.m_write_output_basis_or_ktx2_files = false;
				p.m_status_output = false;
				p.m_compute_stats = false;
				p.m_multithreading = true;
				p.m_pJob_pool = &jp;
				p.m_xuastc_ldr_effort_level = 0;
				// Bypass param<int>::operator= clamping to exercise the switch default guard in encode_slices_to_xuastc_or_astc_ldr().
				p.m_xuastc_ldr_astc_comp_selection.m_value = bad_sel;

				basisu::basis_compressor comp;
				basisu::basis_compressor::error_code ec = basisu::basis_compressor::cECFailedInitializing;
				{
					stdout_capture cap, cap_err(stderr);
					if (comp.init(p))
						ec = comp.process();
					(void)cap.finish();
					(void)cap_err.finish();
				}
				if (ec != basisu::basis_compressor::cECFailedInvalidParameters)
					case_fail("out-of-range comp_selection %d: got error_code %u, expected cECFailedInvalidParameters", bad_sel, (uint32_t)ec);
			}
			case_end();
		}

		// ---- XUASTC DCT Q50 DC-only & solid patches -> void-extent solid ASTC blocks (both cASTCF & cASTCG)
		if (case_begin("astclrdo/xuastc_dc_only_void_extent_solid"))
		{
			basisu::image patch(48, 48);
			static const uint8_t s_pcol[3][3] = { { 40, 110, 200 }, { 210, 60, 80 }, { 120, 190, 90 } };
			for (uint32_t y = 0; y < 48; y++)
				for (uint32_t x = 0; x < 48; x++)
				{
					const uint32_t q = ((y >= 24u) ? 2u : 0u) | ((x >= 24u) ? 1u : 0u);
					if (q < 3u)
					{
						patch(x, y).r = s_pcol[q][0];
						patch(x, y).g = s_pcol[q][1];
						patch(x, y).b = s_pcol[q][2];
						patch(x, y).a = 255;
					}
					else
					{
						// 1-texel gentle impulse per 6x6 block so post-DCT Q50 AC quantizes to 0 (DC-only -> void-extent solid).
						const bool bump = ((x % 6u) == 0u) && ((y % 6u) == 0u);
						patch(x, y).r = bump ? 152 : 150;
						patch(x, y).g = bump ? 152 : 150;
						patch(x, y).b = bump ? 152 : 150;
						patch(x, y).a = 255;
					}
				}

			for (basisu::xuastc_ldr_astc_comp_selection sel : { basisu::xuastc_ldr_astc_comp_selection::cASTCF, basisu::xuastc_ldr_astc_comp_selection::cASTCG })
			{
				const char* pName = (sel == basisu::xuastc_ldr_astc_comp_selection::cASTCF) ? "cASTCF" : "cASTCG";
				astclrdo_opts o;
				o.m_comp_sel = (int)sel;
				o.m_effort = 2;
				o.m_use_dct = true;
				o.m_quality_level = 50;
				o.m_deblocking_mode = (int)basisu::xuastc_ldr_deblocking_mode::cDisabled;

				bytes f;
				if (!astclrdo_params_o(basis_tex_format::cXUASTC_LDR_6x6, patch, 0, o, &jp, f))
				{
					case_fail("%s: XUASTC 6x6 DCT Q50 encode failed", pName);
					continue;
				}
				ktx2_transcoder kt;
				bytes astc_blks((size_t)8 * 8 * 16, 0);
				basisu::image dec(48, 48);
				if ((!kt.init(f.data(), f.size_u32())) || (!kt.start_transcoding()) ||
					(!kt.transcode_image_level(0, 0, 0, astc_blks.data(), 64, transcoder_texture_format::cTFASTC_LDR_6x6_RGBA, 0)) ||
					(!kt.transcode_image_level(0, 0, 0, dec.get_ptr(), 48 * 48, transcoder_texture_format::cTFRGBA32, 0, 48, 48)))
				{
					case_fail("%s: transcode to ASTC 6x6 / RGBA32 failed", pName);
					continue;
				}

				uint32_t bad_exact_ve = 0, dc_only_ve = 0;
				for (uint32_t by = 0; by < 8; by++)
					for (uint32_t bx = 0; bx < 8; bx++)
					{
						const uint8_t* pBlk = &astc_blks[((size_t)by * 8 + bx) * 16];
						const uint32_t hdr = (uint32_t)pBlk[0] | ((uint32_t)pBlk[1] << 8);
						const bool is_ve = ((hdr & 0x1FFu) == 0x1FCu);
						if ((bx < 4u) || (by < 4u))
						{
							if (!is_ve)
								bad_exact_ve++;
						}
						else if (is_ve)
							dc_only_ve++;
					}
				if (bad_exact_ve)
					case_fail("%s: %u of 48 solid-patch blocks did not emit ASTC void-extent header (0x1FC)", pName, bad_exact_ve);
				if (!dc_only_ve)
					case_fail("%s: 0 of 16 DC-only Q50 blocks emitted ASTC void-extent header (0x1FC)", pName);
				const uint32_t bad = astclrdo_bad_blocks(astc_blks, 6, 6, true, true, true);
				if (bad)
					case_fail("%s: %u invalid transcoded ASTC 6x6 blocks", pName, bad);
				const double psnr = astclrdo_psnr_rgb(patch, dec);
				if (psnr < 35.0)
					case_fail("%s: RGB PSNR %.3f dB < 35 dB", pName, psnr);
			}
			case_end();
		}

		// ---- Odd/tiny shapes through plain ASTC full path (+ 1T vs 4T) & --full Zstd level 1/22 edge cases
		if (case_begin("astclrdo/plain_full/shapes_and_zstd_edges"))
		{
			basisu::job_pool jp1(1);
			static const uint32_t s_shapes[][2] = { { 1, 1 }, { 3, 5 }, { 13, 17 } };
			for (const auto& sz : s_shapes)
			{
				const basisu::image sh = astclrdo_crop_or_synth(img, sz[0], sz[1]);
				for (basis_tex_format fmt : { basis_tex_format::cASTC_LDR_4x4, basis_tex_format::cASTC_LDR_6x6 })
				{
					const uint32_t bw = basis_tex_format_get_block_width(fmt), bh = basis_tex_format_get_block_height(fmt);
					astclrdo_opts o;
					o.m_effort = 2;
					bytes f4, f1;
					if ((!astclrdo_params_o(fmt, sh, 0, o, &jp, f4)) || (!astclrdo_params_o(fmt, sh, 0, o, &jp1, f1)))
						case_fail("%ux%u %s LRDO 0: encode failed", sz[0], sz[1], basis_get_tex_format_name(fmt));
					else
					{
						if (f4 != f1)
							case_fail("%ux%u %s LRDO 0: 1T vs 4T output differs", sz[0], sz[1], basis_get_tex_format_name(fmt));
						double psnr = 0;
						astclrdo_check_file(f4, sh, bw, bh, psnr, "tiny shape LRDO 0", true, nullptr, false);
					}

					if (supported && (fmt == basis_tex_format::cASTC_LDR_4x4))
					{
						bytes r4, r1;
						if ((!astclrdo_params_o(fmt, sh, cLrdoLevel, o, &jp, r4)) || (!astclrdo_params_o(fmt, sh, cLrdoLevel, o, &jp1, r1)))
							case_fail("%ux%u %s LRDO 40: encode failed", sz[0], sz[1], basis_get_tex_format_name(fmt));
						else
						{
							if (r4 != r1)
								case_fail("%ux%u %s LRDO 40: 1T vs 4T output differs", sz[0], sz[1], basis_get_tex_format_name(fmt));
							double psnr = 0;
							astclrdo_check_file(r4, sh, bw, bh, psnr, "tiny shape LRDO 40", true, nullptr, false);
						}
					}
				}
			}

			if (g_opts.full() && supported)
			{
				// Repetitive solid + edge 128x96 image exercising long match/literal runs (RFC 8878 ll_code/ml_code >= 64) & repeat offsets at Zstd levels 1 and 22.
				basisu::image rep(128, 96);
				for (uint32_t y = 0; y < 96; y++)
					for (uint32_t x = 0; x < 128; x++)
					{
						if (y < 48u)
						{
							// Wide near-solid spans across entire 128px rows (32 blocks/row) with +-2 LSB micro-dither
							const uint32_t band = y / 16u;
							const int d = (int)((x * 5u + y * 11u) % 5u) - 2;
							rep(x, y).r = (uint8_t)basisu::clamp<int>(60 + (int)band * 55 + d, 0, 255);
							rep(x, y).g = (uint8_t)basisu::clamp<int>(180 - (int)band * 40 - d, 0, 255);
							rep(x, y).b = (uint8_t)basisu::clamp<int>(110 + (int)band * 30 + d, 0, 255);
							rep(x, y).a = 255;
						}
						else
						{
							// Repeated 16x16 high-contrast edge motif at fixed repeat offsets with subtle variation
							const uint32_t mx = x & 15u, my = y & 15u;
							const bool left = (mx < 8u), top = (my < 8u);
							const int jit = (int)(((x >> 4) + (y >> 4)) & 3u) - 1;
							rep(x, y).r = (uint8_t)basisu::clamp<int>((left ? 210 : 40) + (int)mx * 2 + jit, 0, 255);
							rep(x, y).g = (uint8_t)basisu::clamp<int>((top ? 50 : 200) + (int)my * 2 - jit, 0, 255);
							rep(x, y).b = (uint8_t)basisu::clamp<int>(((left ^ top) ? 220 : 60) + jit, 0, 255);
							rep(x, y).a = 255;
						}
					}

				astclrdo_opts o0;
				o0.m_effort = 2;
				bytes f0, b0;
				if ((!astclrdo_params_o(basis_tex_format::cASTC_LDR_4x4, rep, 0, o0, &jp, f0)) || (!astclrdo_blocks(f0, b0)))
					case_fail("zstd_edges LRDO 0: encode failed");
				else
				{
					for (int zl : { 1, 22 })
					{
						astclrdo_opts oz;
						oz.m_effort = 2;
						oz.m_lz_rdo_zstd_level = zl;
						bytes fz, bz;
						if ((!astclrdo_params_o(basis_tex_format::cASTC_LDR_4x4, rep, cLrdoLevel, oz, &jp, fz)) || (!astclrdo_blocks(fz, bz)))
						{
							case_fail("zstd_edges level %d: encode failed", zl);
							continue;
						}
						double psnr = 0;
						const bool ok = astclrdo_check_file(fz, rep, 4, 4, psnr, "zstd_edges", true, nullptr, false);
						if (ok && (psnr < 20.0))
							case_fail("zstd_edges level %d: RGB PSNR %.3f dB < 20 dB", zl, psnr);
						const uint32_t s0 = zstd_size(b0, zl), sz_z = zstd_size(bz, zl);
						if ((!s0) || (!sz_z) || (sz_z >= s0))
							case_fail("zstd_edges level %d: Zstd %d size did not shrink (%u vs %u)", zl, zl, sz_z, s0);
					}
				}
			}
			case_end();
		}
#endif
	}
}
