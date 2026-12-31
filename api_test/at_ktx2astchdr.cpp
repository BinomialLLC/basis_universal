// File: at_ktx2astchdr.cpp - basisu_api_test: group astchdr4x4, standard ASTC HDR 4x4 KTX2 files (vkFormat VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK, DFD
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

// color model ASTC 162: basis_tex_format::cASTC_HDR_4x4, KTX2-read-only) and the permanent UASTC HDR 4x4 routing requirement.
//
// The library path (basisu_lowlevel_astc_hdr_4x4_transcoder): the ASTC HDR 4x4 target is a straight copy; RGBA_HALF / RGB_HALF / RGB_9E5 are
// astc_helpers decodes; BC6H decodes each block (astc_helpers unpack_block() + decode_block(cDecodeModeHDR16)), clamps every half with the sign bit
// set to +0 (only HDR void extents can carry one) and re-encodes it with the real-time encoder basist::astc_6x6_hdr::fast_encode_bc6h(), HQ: 1 two-subset
// pattern, else 0. Every check here is against an independent oracle written from that definition:
// - uastc_route/<input>: STANDING TEST (owner requirement, 2026-11-11, permanent): a UASTC HDR 4x4 KTX2 (DFD model 167) must report
//   cUASTC_HDR_4x4 and its BC6H output must equal the direct UASTC -> BC6H transcoder (astc_hdr_transcode_to_bc6h() per block), never the generic
//   path; its DFD-flip twin (model 162, SIGNED|FLOAT qualifiers, sampleLower -1.0f: the standard 44-byte DFD, same blocks) reports cASTC_HDR_4x4
//   and gives the real-time encoder's BC6H. Some block must differ between the two, so the check can tell the paths apart.
// - twin/<input>: the twin's copy, RGBA_HALF, RGB_HALF and RGB_9E5 are byte-identical to the UASTC original's (the same code), and every target
//   matches the oracle (every level/layer/face, every KTX2 API incl. the C API, both cDecodeFlagsHighQuality values).
// - shapes/<name>: files written by basisu::write_ktx2_from_packed() from a pool of valid blocks: odd sizes, mips, arrays, cubemaps, cube arrays,
//   NONE and Zstd (same outputs), wide pitches into prefilled buffers.
// - crafted/<kind>: LDR CEMs, HDR CEMs, dual plane, 3 and 4 partitions, LDR void extents: all decode; negative and -0.0 HDR void extents: BC6H
//   succeeds and decodes 0x0000 in those channels (the others exact); the halfs keep the sign bits.
// - invalid/<kind>: reserved block mode, NaN/Inf HDR void extents, a weight grid bigger than the block: the copy succeeds, every decoded target fails
//   cleanly (no caller error, no assert), serial and threaded, with the bad block first or in the last band.
// - thread/<name>, lowlevel/<name>: cDecodeFlagsAllowJobPool with job pools of 1-32 threads gives the serial output byte for byte and queues exactly
//   hdr_bands() tasks; the low-level class with odd pitches and a BC6H block stride of 32.
// - rejected/<kind>: init() rejects DFD texel block dims 6x6 / 5x5, ZLIB / BasisLZ / our codec supercompression schemes, vkFormat UNDEFINED, and
//   ASTC_5x5_SFLOAT with model 162 and DFD texel block dims 4x4 (a valid 5x5 file has 5x5 dims: standard ASTC HDR 5x5), pixelDepth 1 (depth_1),
//   2 DFD samples; a truncated level or a bad Zstd frame fails cleanly.
// - files/<rel>: the third-party files in <ktx2 files dir>/astc_hdr_4x4/ (astcenc + ktx create --raw, PVRTexToolCLI, KTX-Software UASTC HDR 4x4;
//   see its README.txt), with --ktx2-files <dir> or BASISU_KTX2_TEST_FILES: NEG_* rejected; uastc_hdr_4x4_* routed to UASTC HDR 4x4 and equal to the
//   rows of <name>.hashes.txt (recorded with the transcoder before standard ASTC HDR 4x4 support: the old-vs-new check); the others vs the oracle.
//   Every non-NEG_ file's RGBA_HALF / RGB_HALF also equal ARM astcenc 5.7.1's -dh decode (astcenc_dh_hashes.txt: a decoder-independent oracle), and
//   the standard files' level 0 BC6H passes a loose quality bound (log2 RMSE vs the halfs; cDecodeFlagsHighQuality no worse than without).
#include "api_test.h"
#include "../transcoder/basisu_transcoder_internal.h"
#include "../transcoder/basisu_astc_hdr_core.h"
#include "../encoder/basisu_astc_hdr_common.h"
#include "../encoder/basisu_tex_pack_containers.h"
#if !defined(BASISD_SUPPORT_UASTC_HDR) || BASISD_SUPPORT_UASTC_HDR
#define AT_ASTC_HDR_4X4_UASTC_HDR 1
#else
#define AT_ASTC_HDR_4X4_UASTC_HDR 0
#endif
#if AT_ASTC_HDR_4X4_UASTC_HDR && (!defined(BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC) || BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC)
#define AT_ASTC_HDR_4X4_RT_ENC 1
#include "../transcoder/basisu_astc_hdr_4x4_rt_enc.h"
#else
#define AT_ASTC_HDR_4X4_RT_ENC 0
#endif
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

using namespace basist;

namespace at
{
	static const transcoder_texture_format k_copy = transcoder_texture_format::cTFASTC_HDR_4x4_RGBA, k_bc6h = transcoder_texture_format::cTFBC6H,
		k_rgba_half = transcoder_texture_format::cTFRGBA_HALF, k_rgb_half = transcoder_texture_format::cTFRGB_HALF, k_9e5 = transcoder_texture_format::cTFRGB_9E5;
	static const transcoder_texture_format g_targets[5] = { k_copy, k_bc6h, k_rgba_half, k_rgb_half, k_9e5 };
	static const uint32_t VK_ASTC_4x4_SFLOAT = 1000066000, VK_ASTC_5x5_SFLOAT = 1000066002;

	static uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
	static uint64_t rd64(const uint8_t* p) { return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32); }
	static void wr32(uint8_t* p, uint32_t v) { for (uint32_t i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
	static void wr64(uint8_t* p, uint64_t v) { wr32(p, (uint32_t)v); wr32(p + 4, (uint32_t)(v >> 32)); }

	static uint32_t xrand(uint32_t& s)
	{
		s ^= s << 13;
		s ^= s >> 17;
		s ^= s << 5;
		return s;
	}

	// ---- The DFD flip: a UASTC HDR 4x4 KTX2 (vkFormat ASTC_4x4_SFLOAT, model 167, qualifiers 0x80) -> standard ASTC HDR 4x4 (model 162, qualifiers
	// SIGNED|FLOAT 0xC0, sampleLower -1.0f, sampleUpper 1.0f: KTX-Software's DFD for the vkFormat). The blocks, levels and supercompression stay.
	bool astc_hdr4x4_dfd_flip(bytes& f)
	{
		if ((f.size() < 80) || (rd32(&f[12]) != VK_ASTC_4x4_SFLOAT))
			return false;
		const uint32_t dfd_ofs = rd32(&f[48]), dfd_len = rd32(&f[52]);
		if ((dfd_len != 44) || ((uint64_t)dfd_ofs + 44 > f.size()) || (rd32(&f[dfd_ofs]) != 44))
			return false;
		uint8_t* pD = &f[dfd_ofs];
		if ((pD[12] != KTX2_KDF_DF_MODEL_UASTC_HDR_4X4) || ((pD[31] & 0xF0) != 0x80))
			return false;
		pD[12] = (uint8_t)KTX2_KDF_DF_MODEL_ASTC;
		pD[31] = (uint8_t)((pD[31] & 0x0F) | 0xC0);
		wr32(pD + 36, 0xBF800000);
		wr32(pD + 40, 0x3F800000);
		return true;
	}

	// ---- KTX2 level data (Zstd decoded), straight from the file: the oracle's block source.
	struct ktx2_layout { uint32_t w = 0, h = 0, levels = 0, layers = 1, faces = 1, ss = 0; };

	static bool parse_layout(const bytes& f, ktx2_layout& l)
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

	static bool level_data(const bytes& f, uint32_t level, bytes& out)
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

	static uint32_t level_dim(uint32_t d, uint32_t level) { return basisu::maximum<uint32_t>(d >> level, 1); }

	// ---- The oracle of one image (nbx x nby blocks).
	struct oracle
	{
		bool m_valid = true;					// every block unpacks and decodes
		bytes m_bc6h[2];						// [hq]
		std::vector<uint16_t> m_half;			// (nbx * 4) x (nby * 4) RGBA halfs
		std::vector<uint32_t> m_e9;				// (nbx * 4) x (nby * 4) RGB 9E5
		uint32_t m_neg_blocks = 0;				// blocks with a sign-bit half in RGB
	};

	static void encode_bc6h_oracle(const uint16_t tex[4][4][4], bool hq, uint8_t* pOut)
	{
#if AT_ASTC_HDR_4X4_UASTC_HDR
		half_float px[4][4][3];
		for (uint32_t y = 0; y < 4; y++)
			for (uint32_t x = 0; x < 4; x++)
				for (uint32_t c = 0; c < 3; c++)
					px[y][x][c] = (tex[y][x][c] & 0x8000) ? (half_float)0 : (half_float)tex[y][x][c];
		basist::astc_6x6_hdr::fast_bc6h_params p;
		p.m_max_2subset_pats_to_try = hq ? 1 : 0;
		basist::astc_6x6_hdr::fast_encode_bc6h(&px[0][0][0], reinterpret_cast<bc6h_block*>(pOut), p);
#else
		BASISU_NOTE_UNUSED(tex);
		BASISU_NOTE_UNUSED(hq);
		memset(pOut, 0, 16);
#endif
	}

	static void make_oracle(const uint8_t* pBlocks, uint32_t nbx, uint32_t nby, oracle& o)
	{
		const uint32_t pw = nbx * 4;
		o.m_bc6h[0].assign((size_t)nbx * nby * 16, 0);
		o.m_bc6h[1].assign((size_t)nbx * nby * 16, 0);
		o.m_half.assign((size_t)pw * nby * 4 * 4, 0);
		o.m_e9.assign((size_t)pw * nby * 4, 0);
		for (uint32_t by = 0; by < nby; by++)
			for (uint32_t bx = 0; bx < nbx; bx++)
			{
				const uint8_t* pB = pBlocks + ((size_t)by * nbx + bx) * 16;
				astc_helpers::log_astc_block lb;
				uint16_t tex[4][4][4];
				uint32_t tex9[4][4];
				if ((!astc_helpers::unpack_block(pB, lb, 4, 4)) || (!astc_helpers::decode_block(lb, tex, 4, 4, astc_helpers::cDecodeModeHDR16)) ||
					(!astc_helpers::decode_block(lb, tex9, 4, 4, astc_helpers::cDecodeModeRGB9E5)))
				{
					o.m_valid = false;
					continue;
				}
				bool neg = false;
				for (uint32_t y = 0; y < 4; y++)
					for (uint32_t x = 0; x < 4; x++)
					{
						const size_t i = (size_t)(by * 4 + y) * pw + bx * 4 + x;
						for (uint32_t c = 0; c < 4; c++)
							o.m_half[i * 4 + c] = tex[y][x][c];
						for (uint32_t c = 0; c < 3; c++)
							neg = neg || ((tex[y][x][c] & 0x8000) != 0);
						o.m_e9[i] = tex9[y][x];
					}
				o.m_neg_blocks += neg ? 1 : 0;
				for (uint32_t hq = 0; hq < 2; hq++)
					encode_bc6h_oracle(tex, hq != 0, &o.m_bc6h[hq][((size_t)by * nbx + bx) * 16]);
			}
	}

	// The oracle's pixels of a w x h image (the padded rows cropped), in the target's layout.
	static bytes oracle_pixels(const oracle& o, uint32_t nbx, uint32_t w, uint32_t h, transcoder_texture_format fmt)
	{
		const uint32_t pw = nbx * 4, bpp = unit_bytes(fmt);
		bytes out((size_t)w * h * bpp);
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++)
			{
				const size_t i = (size_t)y * pw + x;
				uint8_t* pD = &out[((size_t)y * w + x) * bpp];
				if (fmt == k_9e5)
					memcpy(pD, &o.m_e9[i], 4);
				else
					memcpy(pD, &o.m_half[i * 4], bpp);	// RGBA_HALF: 8 bytes, RGB_HALF: the first 6
			}
		return out;
	}

	// ---- Checks of one opened file against the oracle (every level/layer/face). apis: every KTX2 API (--full) or ktx2 + capi.
	struct file_stats { uint32_t m_images = 0, m_blocks = 0, m_neg_blocks = 0, m_invalid_images = 0; };

	static void check_against_oracle(opened& o, const bytes& file, file_stats& st)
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
			const uint32_t w = level_dim(l.w, level), h = level_dim(l.h, level), nbx = (w + 3) / 4, nby = (h + 3) / 4;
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
					make_oracle(pBlocks, nbx, nby, orc);
					st.m_images++;
					st.m_blocks += nbx * nby;
					st.m_neg_blocks += orc.m_neg_blocks;
					st.m_invalid_images += orc.m_valid ? 0 : 1;

					xcode x;
					x.m_level = level;
					x.m_layer = layer;
					x.m_face = face;
					for (api a : apis)
					{
						// The copy: the stored blocks, also at a wider pitch (the pitch's padding blocks untouched).
						bytes out;
						x.m_fmt = k_copy;
						x.m_pitch = 0;
						if ((!run(o, a, x, nbx * nby, out)) || (out.size() != img_bytes) || memcmp(out.data(), pBlocks, img_bytes))
							case_fail("%s L%u/%u/%u: the ASTC HDR 4x4 copy isn't the stored blocks", api_name(a), level, layer, face);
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
								const uint32_t units = out_units(f, w, h);
								if (run(o, a, x, units, out))
									case_fail("%s L%u/%u/%u: %s of an invalid block succeeded", api_name(a), level, layer, face, fmt_name(f));
							}
							continue;
						}

						for (uint32_t hq = 0; hq < 2; hq++)
						{
							x.m_fmt = k_bc6h;
							x.m_flags = hq ? (uint32_t)cDecodeFlagsHighQuality : 0;
							if ((!run(o, a, x, nbx * nby, out)) || (!same(out, orc.m_bc6h[hq])))
								case_fail("%s L%u/%u/%u: BC6H (HQ %u) isn't the real-time encoder's output of the decoded blocks", api_name(a), level, layer, face, hq);
						}
						x.m_flags = 0;
						for (transcoder_texture_format f : { k_rgba_half, k_rgb_half, k_9e5 })
						{
							x.m_fmt = f;
							if ((!run(o, a, x, w * h, out)) || (!same(out, oracle_pixels(orc, nbx, w, h, f))))
								case_fail("%s L%u/%u/%u: %s isn't the astc_helpers decode", api_name(a), level, layer, face, fmt_name(f));
						}
					}
				}
		}
	}

	// The format queries of a standard ASTC HDR 4x4 file (KTX2 and C API).
	static void check_queries(opened& o, bool expect_std)
	{
		const basis_tex_format want = expect_std ? basis_tex_format::cASTC_HDR_4x4 : basis_tex_format::cUASTC_HDR_4x4;
		ktx2_transcoder& k = o.m_ktx2;
		if (k.get_basis_tex_format() != want)
			case_fail("get_basis_tex_format() is %u, expected %u", (uint32_t)k.get_basis_tex_format(), (uint32_t)want);
		if (bt_ktx2_get_basis_tex_format(o.m_capi) != (uint32_t)want)
			case_fail("bt_ktx2_get_basis_tex_format() is %u, expected %u", bt_ktx2_get_basis_tex_format(o.m_capi), (uint32_t)want);
		if ((!k.is_hdr()) || (!k.is_hdr_4x4()) || (k.is_hdr_6x6()) || (k.get_block_width() != 4) || (k.get_block_height() != 4) || (k.get_has_alpha()) ||
			(k.get_vk_format() != VK_ASTC_4x4_SFLOAT) || (k.is_etc1s()) || (k.is_uastc()) || (k.is_bc()))
			case_fail("format queries: hdr %u hdr_4x4 %u hdr_6x6 %u block %ux%u alpha %u vk %u etc1s %u uastc %u bc %u", (uint32_t)k.is_hdr(), (uint32_t)k.is_hdr_4x4(),
				(uint32_t)k.is_hdr_6x6(), k.get_block_width(), k.get_block_height(), (uint32_t)k.get_has_alpha(), k.get_vk_format(), (uint32_t)k.is_etc1s(),
				(uint32_t)k.is_uastc(), (uint32_t)k.is_bc());
		if ((!bt_ktx2_is_hdr(o.m_capi)) || (!bt_ktx2_is_hdr_4x4(o.m_capi)) || (bt_ktx2_has_alpha(o.m_capi)))
			case_fail("C API queries: hdr %u hdr_4x4 %u alpha %u", bt_ktx2_is_hdr(o.m_capi), bt_ktx2_is_hdr_4x4(o.m_capi), bt_ktx2_has_alpha(o.m_capi));
		for (uint32_t f = 0; f < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats; f++)
		{
			const transcoder_texture_format fmt = (transcoder_texture_format)f;
			const bool want_sup = std::find(std::begin(g_targets), std::end(g_targets), fmt) != std::end(g_targets);
			if ((k.is_transcode_format_supported(fmt) != want_sup) || (basis_is_format_supported(fmt, want) != want_sup) ||
				((bt_basis_is_format_supported(f, (uint32_t)want) != 0) != want_sup))
				case_fail("%s: supported by the KTX2 / basis / C API queries %u/%u/%u, expected %u", fmt_name(fmt), (uint32_t)k.is_transcode_format_supported(fmt),
					(uint32_t)basis_is_format_supported(fmt, want), bt_basis_is_format_supported(f, (uint32_t)want), (uint32_t)want_sup);
		}
	}

	static input make_input(const char* pName, const bytes& data, basis_tex_format fmt)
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

	// ---- STANDING TEST: model 167 -> UASTC HDR 4x4 path (direct UASTC -> BC6H); its twin -> the generic path.
	static void check_uastc_route(const input& uin)
	{
		if (!case_begin("astchdr4x4/uastc_route/%s", uin.m_name.c_str()))
			return;
		opened u(uin);
		bytes twin_data = uin.m_data;
		if ((!u.ok()) || (!astc_hdr4x4_dfd_flip(twin_data)))
		{
			case_fail("didn't open, or isn't a UASTC HDR 4x4 KTX2 (model 167)");
			case_end();
			return;
		}
		check_queries(u, false);
		const input tin = make_input("twin", twin_data, basis_tex_format::cASTC_HDR_4x4);
		opened t(tin);
		if (!t.ok())
		{
			case_fail("the DFD-flip twin didn't open");
			case_end();
			return;
		}
		check_queries(t, true);

		ktx2_layout l;
		parse_layout(uin.m_data, l);
		uint32_t blocks = 0, differ = 0;
		basisu::job_pool jp(4);
		counting_pool pool(jp);
		for (uint32_t level = 0; level < u.levels(); level++)
		{
			bytes ld;
			if (!level_data(uin.m_data, level, ld))
			{
				case_fail("level %u: can't read the level data", level);
				break;
			}
			const uint32_t w = level_dim(l.w, level), h = level_dim(l.h, level), nbx = (w + 3) / 4, nby = (h + 3) / 4;
			for (uint32_t layer = 0; layer < u.layers(); layer++)
				for (uint32_t face = 0; face < u.faces(); face++)
				{
					const uint8_t* pBlocks = ld.data() + ((size_t)layer * u.faces() + face) * nbx * nby * 16;
					// The direct UASTC HDR 4x4 -> BC6H transcoder, block by block.
					bytes direct((size_t)nbx * nby * 16);
					bool direct_ok = true;
					for (uint32_t i = 0; i < nbx * nby; i++)
					{
						astc_blk src;
						memcpy(&src, pBlocks + (size_t)i * 16, 16);
#if AT_ASTC_HDR_4X4_UASTC_HDR
						direct_ok = direct_ok && astc_hdr_transcode_to_bc6h(src, *reinterpret_cast<bc6h_block*>(&direct[(size_t)i * 16]));
#else
						BASISU_NOTE_UNUSED(src);
						direct_ok = false;
#endif
					}
					if (!direct_ok)
					{
						case_fail("L%u/%u/%u: astc_hdr_transcode_to_bc6h() failed on a UASTC block", level, layer, face);
						continue;
					}
					oracle orc;
					make_oracle(pBlocks, nbx, nby, orc);

					xcode x;
					x.m_level = level;
					x.m_layer = layer;
					x.m_face = face;
					x.m_fmt = k_bc6h;
					for (uint32_t v = 0; v < 4; v++)
					{
						// HQ off/on (the direct path ignores it), serial and with an opt-in 4-thread pool.
						x.m_flags = ((v & 1) ? (uint32_t)cDecodeFlagsHighQuality : 0) | ((v & 2) ? (uint32_t)cDecodeFlagsAllowJobPool : 0);
						for (api a : u.apis())
						{
							bytes uo, to;
							bool uok, tok;
							{
								basisu::transcoder_job_pool_scope scope((v & 2) ? &pool : nullptr);
								uok = run(u, a, x, nbx * nby, uo);
								tok = run(t, a, x, nbx * nby, to);
							}
							if ((!uok) || (!same(uo, direct)))
								case_fail("%s L%u/%u/%u flags 0x%X: the UASTC HDR 4x4 file's BC6H isn't the direct UASTC -> BC6H transcode (wrong path?)", api_name(a), level,
									layer, face, x.m_flags);
							if ((!tok) || (!same(to, orc.m_bc6h[v & 1])))
								case_fail("%s L%u/%u/%u flags 0x%X: the twin's BC6H isn't the real-time encoder's", api_name(a), level, layer, face, x.m_flags);
						}
					}
					blocks += nbx * nby;
					for (uint32_t i = 0; i < nbx * nby; i++)
						differ += memcmp(&direct[(size_t)i * 16], &orc.m_bc6h[0][(size_t)i * 16], 16) ? 1 : 0;
				}
		}
		vlog("  %u blocks, %u differ between the direct UASTC -> BC6H and the real-time encoder\n", blocks, differ);
		if ((blocks >= 16) && (!differ))
			case_fail("the direct and real-time BC6H outputs are identical on all %u blocks: the check can't tell the paths apart", blocks);
		case_end();
	}

	// The twin's copy / halfs / 9E5 are the UASTC original's (the same code), and every target matches the oracle.
	static void check_twin(const input& uin)
	{
		if (!case_begin("astchdr4x4/twin/%s", uin.m_name.c_str()))
			return;
		bytes twin_data = uin.m_data;
		opened u(uin);
		if ((!u.ok()) || (!astc_hdr4x4_dfd_flip(twin_data)))
		{
			case_fail("didn't open, or isn't a UASTC HDR 4x4 KTX2");
			case_end();
			return;
		}
		const input tin = make_input("twin", twin_data, basis_tex_format::cASTC_HDR_4x4);
		opened t(tin);
		if (!t.ok())
		{
			case_fail("the twin didn't open");
			case_end();
			return;
		}
		for (uint32_t level = 0; level < u.levels(); level++)
			for (uint32_t layer = 0; layer < u.layers(); layer++)
				for (uint32_t face = 0; face < u.faces(); face++)
				{
					uint32_t w, h;
					u.dims(level, layer, face, w, h);
					xcode x;
					x.m_level = level;
					x.m_layer = layer;
					x.m_face = face;
					for (transcoder_texture_format f : { k_copy, k_rgba_half, k_rgb_half, k_9e5 })
					{
						x.m_fmt = f;
						bytes uo, to;
						if ((!run(u, api::cKTX2, x, out_units(f, w, h), uo)) || (!run(t, api::cKTX2, x, out_units(f, w, h), to)) || (!same(uo, to)))
							case_fail("L%u/%u/%u: %s differs from the UASTC HDR 4x4 original's", level, layer, face, fmt_name(f));
					}
				}
		file_stats st;
		check_against_oracle(t, twin_data, st);
		case_end();
	}

	// ---- Crafted blocks.
	// A random block with this configuration (4x4 block): the endpoint ISE range is the one the block's bits leave (pack_astc_block() tells us).
	struct craft_cfg { const char* m_pName; uint8_t m_cems[4]; uint8_t m_parts; bool m_dual; uint8_t m_ccs; uint8_t m_gw, m_gh, m_wrange; };

	static bool craft_block(const craft_cfg& c, uint32_t& seed, uint8_t* pOut)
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

	static const craft_cfg g_valid_cfgs[] =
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

	// A pool of valid blocks: crafted ones, plus solid blocks (HDR and LDR void extents).
	static void build_block_pool(std::vector<std::array<uint8_t, 16>>& pool)
	{
		uint32_t seed = 0x1234567u;
		for (const craft_cfg& c : g_valid_cfgs)
			for (uint32_t i = 0; i < 8; i++)
			{
				std::array<uint8_t, 16> b;
				if (craft_block(c, seed, b.data()))
					pool.push_back(b);
				else
					setup_fail("astchdr4x4: crafting a %s block failed", c.m_pName);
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

	// ---- Synthetic files: basisu::write_ktx2_from_packed() (KTX-Software's DFD for VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK).
	static bool write_file(uint32_t w, uint32_t h, uint32_t levels, uint32_t layers, uint32_t faces, bool zstd, const std::vector<bytes>& images, bytes& out)
	{
		basisu::packed_texture tex;
		tex.m_format = basisu::cDDSFmtASTC_HDR_4x4;
		tex.m_width = w;
		tex.m_height = h;
		tex.m_levels = levels;
		tex.m_layers = layers;
		tex.m_faces = faces;
		tex.m_hdr = true;
		tex.m_subresources.resize(levels * layers * faces);
		for (uint32_t i = 0; i < tex.m_subresources.size(); i++)
			tex.m_subresources[i] = images[i];
		basisu::ktx2_write_params p;
		p.m_zstd = zstd;
		p.m_writer = "basisu_api_test";
		std::string err;
		basisu::uint8_vec v;
		if (!basisu::write_ktx2_from_packed(v, tex, p, err))
		{
			setup_fail("astchdr4x4: write_ktx2_from_packed() failed: %s", err.c_str());
			return false;
		}
		out = v;
		return true;
	}

	// images[(layer * faces + face) * levels + level] of random pool blocks (the packed_texture order).
	static std::vector<bytes> random_images(const std::vector<std::array<uint8_t, 16>>& pool, uint32_t w, uint32_t h, uint32_t levels, uint32_t layers,
		uint32_t faces, uint32_t seed)
	{
		std::vector<bytes> imgs((size_t)levels * layers * faces);
		for (uint32_t layer = 0; layer < layers; layer++)
			for (uint32_t face = 0; face < faces; face++)
				for (uint32_t level = 0; level < levels; level++)
				{
					const uint32_t nb = ((level_dim(w, level) + 3) / 4) * ((level_dim(h, level) + 3) / 4);
					bytes& b = imgs[((size_t)layer * faces + face) * levels + level];
					b.resize((size_t)nb * 16);
					for (uint32_t i = 0; i < nb; i++)
						memcpy(&b[(size_t)i * 16], pool[xrand(seed) % pool.size()].data(), 16);
				}
		return imgs;
	}

	static uint32_t full_levels(uint32_t w, uint32_t h)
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

	static void check_shapes(const std::vector<std::array<uint8_t, 16>>& pool)
	{
		struct shape { const char* m_pName; uint32_t m_w, m_h; bool m_mips; uint32_t m_layers, m_faces; bool m_full_only; };
		static const shape s_shapes[] =
		{
			{ "1x1", 1, 1, false, 1, 1, false },
			{ "2x3", 2, 3, false, 1, 1, false },
			{ "5x5", 5, 5, false, 1, 1, false },
			{ "13x7", 13, 7, false, 1, 1, false },
			{ "mips_61x37", 61, 37, true, 1, 1, false },
			{ "array3_mips_16x12", 16, 12, true, 3, 1, false },
			{ "cube_mips_8x8", 8, 8, true, 1, 6, false },
			{ "64x64", 64, 64, false, 1, 1, true },
			{ "mips_127x129", 127, 129, true, 1, 1, true },
			{ "cubearray2_mips_12x12", 12, 12, true, 2, 6, true },
			{ "array2_1x7", 1, 7, false, 2, 1, true },
		};
		uint32_t seed = 0xA57C4D4u;
		for (const shape& s : s_shapes)
		{
			const uint32_t levels = s.m_mips ? full_levels(s.m_w, s.m_h) : 1;
			const std::vector<bytes> imgs = random_images(pool, s.m_w, s.m_h, levels, s.m_layers, s.m_faces, xrand(seed));
			if ((s.m_full_only) && (!g_opts.full()))
				continue;
			bytes files[2];
			for (uint32_t z = 0; z < (BASISD_SUPPORT_KTX2_ZSTD ? 2u : 1u); z++)
			{
				if (!case_begin("astchdr4x4/shapes/%s%s", s.m_pName, z ? "_zstd" : ""))
					continue;
				if (write_file(s.m_w, s.m_h, levels, s.m_layers, s.m_faces, z != 0, imgs, files[z]))
				{
					const input in = make_input(s.m_pName, files[z], basis_tex_format::cASTC_HDR_4x4);
					opened o(in);
					if ((!o.ok()) || (o.levels() != levels) || (o.layers() != s.m_layers) || (o.faces() != s.m_faces))
						case_fail("didn't open, or the levels/layers/faces are wrong");
					else
					{
						check_queries(o, true);
						file_stats st;
						check_against_oracle(o, files[z], st);
						vlog("  %u images, %u blocks\n", st.m_images, st.m_blocks);
						// Zstd: the outputs are the NONE file's.
						if (z && files[0].size())
						{
							const input in0 = make_input("none", files[0], basis_tex_format::cASTC_HDR_4x4);
							opened o0(in0);
							for (uint32_t level = 0; level < levels; level++)
								for (uint32_t layer = 0; layer < s.m_layers; layer++)
									for (uint32_t face = 0; face < s.m_faces; face++)
										for (transcoder_texture_format f : g_targets)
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
					}
				}
				case_end();
			}
		}
	}

	// A 1-level 2D file of these blocks (nbx x nby), NONE.
	static bool blocks_file(const bytes& blocks, uint32_t w, uint32_t h, bytes& out)
	{
		return write_file(w, h, 1, 1, 1, false, std::vector<bytes>(1, blocks), out);
	}

	static void check_crafted(const std::vector<std::array<uint8_t, 16>>& pool)
	{
		BASISU_NOTE_UNUSED(pool);
		// Every valid configuration: an 8x8 image of 4 random blocks of that kind.
		uint32_t seed = 0xC0FFEEu;
		for (const craft_cfg& c : g_valid_cfgs)
		{
			if (!case_begin("astchdr4x4/crafted/%s", c.m_pName))
				continue;
			bytes blocks(4 * 16), file;
			bool ok = true;
			for (uint32_t i = 0; i < 4; i++)
				ok = ok && craft_block(c, seed, &blocks[(size_t)i * 16]);
			if (!ok)
				case_fail("crafting the blocks failed");
			else if (blocks_file(blocks, 8, 8, file))
			{
				// The blocks themselves must unpack with this configuration.
				for (uint32_t i = 0; i < 4; i++)
				{
					astc_helpers::log_astc_block lb;
					if ((!astc_helpers::unpack_block(&blocks[(size_t)i * 16], lb, 4, 4)) || (lb.m_num_partitions != c.m_parts) || (lb.m_dual_plane != c.m_dual) ||
						(lb.m_color_endpoint_modes[0] != c.m_cems[0]))
						case_fail("block %u doesn't unpack as crafted", i);
				}
				const input in = make_input(c.m_pName, file, basis_tex_format::cASTC_HDR_4x4);
				opened o(in);
				file_stats st;
				if (!o.ok())
					case_fail("didn't open");
				else
				{
					check_against_oracle(o, file, st);
					if (st.m_invalid_images)
						case_fail("a crafted valid block didn't decode");
				}
			}
			case_end();
		}

		// LDR void extent: the decode is the 16-bit UNORM color / 65535 as halfs; BC6H is the oracle (checked above via the pool shapes too).
		if (case_begin("astchdr4x4/crafted/ldr_void_extent"))
		{
			astc_helpers::astc_block b;
			astc_helpers::pack_void_extent_ldr(b, 0xFFFF, 0x8080, 0x0000, 0x4040);
			bytes blocks(16), file;
			memcpy(blocks.data(), &b, 16);
			if (blocks_file(blocks, 4, 4, file))
			{
				const input in = make_input("ldr_ve", file, basis_tex_format::cASTC_HDR_4x4);
				opened o(in);
				file_stats st;
				check_against_oracle(o, file, st);
				bytes half;
				xcode x;
				x.m_fmt = k_rgba_half;
				if ((!run(o, api::cKTX2, x, 16, half)) || (half.size() != 128))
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

		// Negative and -0.0 HDR void extents: BC6H succeeds and decodes +0 in those channels, the other channels exactly; RGBA_HALF keeps the bits;
		// RGB_9E5 is 0 in those channels.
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
			if (!case_begin("astchdr4x4/negative_void_extent/%s", n.m_pName))
				continue;
			astc_helpers::astc_block b;
			astc_helpers::pack_void_extent_hdr(b, n.m_c[0], n.m_c[1], n.m_c[2], n.m_c[3]);
			bytes blocks(2 * 16), file;
			memcpy(blocks.data(), &b, 16);
			memcpy(blocks.data() + 16, pool[0].data(), 16);	// plus a normal block
			if (blocks_file(blocks, 8, 4, file))
			{
				const input in = make_input(n.m_pName, file, basis_tex_format::cASTC_HDR_4x4);
				opened o(in);
				file_stats st;
				if (!o.ok())
					case_fail("didn't open");
				else
				{
					check_against_oracle(o, file, st);
					if (st.m_neg_blocks != 1)
						case_fail("expected 1 block with a sign bit, the oracle found %u", st.m_neg_blocks);
					xcode x;
					bytes bc, half, e9;
					for (uint32_t hq = 0; hq < 2; hq++)
					{
						x.m_fmt = k_bc6h;
						x.m_flags = hq ? (uint32_t)cDecodeFlagsHighQuality : 0;
						if (!run(o, api::cKTX2, x, 2, bc))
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
					if (run(o, api::cKTX2, x, 32, half))
					{
						uint16_t px[4];
						memcpy(px, half.data(), 8);
						if (memcmp(px, n.m_c, 8))
							case_fail("RGBA_HALF texel 0 is %04X %04X %04X %04X, expected the void extent's bits", px[0], px[1], px[2], px[3]);
					}
					x.m_fmt = k_9e5;
					if (run(o, api::cKTX2, x, 32, e9))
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

	// ---- Invalid blocks.
	struct bad_block { const char* m_pName; uint8_t m_b[16]; };

	static std::vector<bad_block> bad_blocks()
	{
		std::vector<bad_block> v;
		bad_block b;
		b.m_pName = "reserved_block_mode";
		memset(b.m_b, 0, 16);
		v.push_back(b);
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
			b.m_pName = ve.m_pName;
			memcpy(b.m_b, &a, 16);
			v.push_back(b);
		}
		// A 6x6 weight grid: legal for 6x6+ blocks, not in a 4x4 block.
		uint32_t seed = 99;
		const craft_cfg big = { "grid_6x6_in_4x4", { 8 }, 1, false, 0, 6, 6, 0 };
		b.m_pName = big.m_pName;
		if (craft_block(big, seed, b.m_b))
			v.push_back(b);
		else
			setup_fail("astchdr4x4: packing the 6x6 grid block failed");
		return v;
	}

	static void check_invalid(const std::vector<std::array<uint8_t, 16>>& pool, const std::vector<counting_pool*>& pools)
	{
		uint32_t seed = 0xBADB10C;
		for (const bad_block& bb : bad_blocks())
		{
			// The block alone (and verified undecodable by astc_helpers), then first in a small image, then last in a big image (its last band).
			if (!case_begin("astchdr4x4/invalid/%s", bb.m_pName))
				continue;
			astc_helpers::log_astc_block lb;
			uint16_t tex[4][4][4];
			if (astc_helpers::unpack_block(bb.m_b, lb, 4, 4) && astc_helpers::decode_block(lb, tex, 4, 4, astc_helpers::cDecodeModeHDR16))
				case_fail("astc_helpers decodes the bad block");
			for (uint32_t big = 0; big < 2; big++)
			{
				const uint32_t w = big ? 520 : 8, h = big ? 260 : 8, nb = ((w + 3) / 4) * ((h + 3) / 4);
				bytes blocks((size_t)nb * 16), file;
				for (uint32_t i = 0; i < nb; i++)
					memcpy(&blocks[(size_t)i * 16], pool[xrand(seed) % pool.size()].data(), 16);
				memcpy(&blocks[big ? ((size_t)nb - 1) * 16 : 0], bb.m_b, 16);
				if (!blocks_file(blocks, w, h, file))
					continue;
				const input in = make_input(bb.m_pName, file, basis_tex_format::cASTC_HDR_4x4);
				opened o(in);
				if (!o.ok())
				{
					case_fail("didn't open (blocks aren't checked at init)");
					continue;
				}
				file_stats st;
				check_against_oracle(o, file, st);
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

	// ---- Threading: serial == every pool, exactly hdr_bands() tasks (copy: none). Low-level class: odd pitches, BC6H stride 32.
	static void check_threads(const std::vector<std::array<uint8_t, 16>>& pool, const std::vector<counting_pool*>& pools)
	{
		struct tsize { const char* m_pName; uint32_t m_w, m_h; bool m_full_only; };
		static const tsize s_sizes[] =
		{
			{ "32x32", 32, 32, false },			// 64 blocks: never threaded
			{ "260x199", 260, 199, false },		// 65x50 blocks, partial last row and column: 2 bands of 2048+ blocks
			{ "512x512", 512, 512, true },		// 128x128 blocks: up to 8 bands
			{ "4100x13", 4100, 13, true },		// 1025x4 blocks: 2 rows per band
		};
		uint32_t seed = 0x7EAD5u;
		for (const tsize& s : s_sizes)
		{
			if ((s.m_full_only) && (!g_opts.full()))
				continue;
			const uint32_t nbx = (s.m_w + 3) / 4, nby = (s.m_h + 3) / 4;
			bytes blocks((size_t)nbx * nby * 16), file;
			for (uint32_t i = 0; i < nbx * nby; i++)
				memcpy(&blocks[(size_t)i * 16], pool[xrand(seed) % pool.size()].data(), 16);
			if (!blocks_file(blocks, s.m_w, s.m_h, file))
				continue;
			const input in = make_input(s.m_pName, file, basis_tex_format::cASTC_HDR_4x4);

			if (case_begin("astchdr4x4/thread/%s", s.m_pName))
			{
				opened o(in);
				oracle orc;
				make_oracle(blocks.data(), nbx, nby, orc);
				for (transcoder_texture_format f : g_targets)
					for (uint32_t hq = 0; hq < ((f == k_bc6h) ? 2u : 1u); hq++)
					{
						const bool bc6h = (f == k_bc6h), threaded = (f != k_copy);
						xcode x;
						x.m_fmt = f;
						x.m_flags = hq ? (uint32_t)cDecodeFlagsHighQuality : 0;
						bytes ref;
						if (!run(o, api::cKTX2, x, out_units(f, s.m_w, s.m_h), ref))
						{
							case_fail("%s: the serial transcode failed", fmt_name(f));
							continue;
						}
						if (bc6h && (!same(ref, orc.m_bc6h[hq])))
							case_fail("BC6H HQ %u: serial output isn't the oracle's", hq);
						x.m_flags |= cDecodeFlagsAllowJobPool;
						for (counting_pool* pPool : pools)
						{
							const uint32_t threads = pPool->get_total_threads();
							const uint64_t before = pPool->m_tasks;
							bytes out;
							bool ok;
							{
								basisu::transcoder_job_pool_scope scope(pPool);
								ok = run(o, api::cKTX2, x, out_units(f, s.m_w, s.m_h), out);
							}
							const uint32_t tasks = (uint32_t)(pPool->m_tasks - before), expected = threaded ? hdr_bands(cHDRBandStd4x4, 4, 4, nbx, nby, threads, bc6h) : 0;
							if ((!ok) || (!same(out, ref)))
								case_fail("%s HQ %u, %u threads: threaded output differs from serial output", fmt_name(f), hq, threads);
							if (tasks != expected)
								case_fail("%s HQ %u, %u threads: queued %u tasks, expected %u (hdr_bands())", fmt_name(f), hq, threads, tasks, expected);
							else if ((threads > 1) && (threaded) && (!expected) && (nbx * nby > 2048 * 2) && (g_hdr_default_banding))
								case_fail("%s, %u threads: not threaded", fmt_name(f), threads);
						}
					}
				case_end();
			}

			// The low-level class: BC6H at block strides 16 and 32 with a row pitch of nbx + 1, and RGBA_HALF at pitch w + 2 with 1 extra row; serial and threaded.
			if (case_begin("astchdr4x4/lowlevel/%s", s.m_pName))
			{
				oracle orc;
				make_oracle(blocks.data(), nbx, nby, orc);
				basisu_lowlevel_astc_hdr_4x4_transcoder ll;
				for (uint32_t stride : { 16u, 32u })
					for (uint32_t hq = 0; hq < 2; hq++)
						for (int pi = -1; pi < (int)pools.size(); pi++)
						{
							guarded g;
							g.init((size_t)(nbx + 1) * nby * stride, 0x6B);
							const uint32_t flags = (hq ? (uint32_t)cDecodeFlagsHighQuality : 0) | ((pi >= 0) ? (uint32_t)cDecodeFlagsAllowJobPool : 0);
							bool ok;
							{
								basisu::transcoder_job_pool_scope scope((pi >= 0) ? pools[pi] : nullptr);
								ok = ll.transcode_slice(g.data(), nbx, nby, blocks.data(), blocks.size_u32(), block_format::cBC6H, stride, false, false, s.m_w, s.m_h, nbx + 1,
									nullptr, 0, -1, -1, flags);
							}
							bool m = ok && g.guard_ok();
							for (uint32_t by = 0; m && (by < nby); by++)
								for (uint32_t bx = 0; m && (bx < nbx + 1); bx++)
								{
									const uint8_t* pQ = g.data() + ((size_t)by * (nbx + 1) + bx) * stride;
									if (bx < nbx)
										m = !memcmp(pQ, &orc.m_bc6h[hq][((size_t)by * nbx + bx) * 16], 16);
									for (uint32_t k = (bx < nbx) ? 16 : 0; m && (k < stride); k++)
										m = (pQ[k] == 0x6B);
								}
							if (!m)
								case_fail("BC6H stride %u HQ %u pitch %u (%d threads): wrong output, or it wrote between blocks", stride, hq, nbx + 1, (pi >= 0) ? (int)pools[pi]->get_total_threads() : 0);
						}
				for (int pi = -1; pi < (int)pools.size(); pi++)
				{
					const uint32_t ew = nbx * 4, eh = nby * 4;
					const uint32_t pitch = ew + 2, rows = eh + 1;
					guarded g;
					g.init((size_t)pitch * rows * 8, 0x6B);
					bool ok;
					{
						basisu::transcoder_job_pool_scope scope((pi >= 0) ? pools[pi] : nullptr);
						ok = ll.transcode_slice(g.data(), nbx, nby, blocks.data(), blocks.size_u32(), block_format::cRGBA_HALF, 8, false, false, s.m_w, s.m_h, pitch,
							nullptr, rows, -1, -1, (pi >= 0) ? (uint32_t)cDecodeFlagsAllowJobPool : 0);
					}
					const bytes want = oracle_pixels(orc, nbx, ew, eh, k_rgba_half);
					bool m = ok && g.guard_ok(), pad_ok = true;
					for (uint32_t y = 0; (m && pad_ok) && (y < eh); y++)
					{
						m = !memcmp(g.data() + (size_t)y * pitch * 8, &want[(size_t)y * ew * 8], (size_t)ew * 8);
						pad_ok = g.range_is_fill(((size_t)y * pitch + ew) * 8, ((size_t)(y + 1) * pitch) * 8);
					}
					if (m && pad_ok)
						pad_ok = g.range_is_fill((size_t)eh * pitch * 8, (size_t)rows * pitch * 8);
					if (!m)
						case_fail("RGBA_HALF pitch %u rows %u (%d threads): wrong output", pitch, rows, (pi >= 0) ? (int)pools[pi]->get_total_threads() : 0);
					else if (!pad_ok)
						case_fail("RGBA_HALF pitch %u rows %u (%d threads): clobbered 0x6B pitch/extra-row padding", pitch, rows, (pi >= 0) ? (int)pools[pi]->get_total_threads() : 0);
				}
				// transcode_image() (the container-independent entry point) to BC6H.
				for (uint32_t hq = 0; hq < 2; hq++)
				{
					bytes out((size_t)nbx * nby * 16, 0);
					if ((!ll.transcode_image(k_bc6h, out.data(), nbx * nby, blocks.data(), blocks.size_u32(), nbx, nby, s.m_w, s.m_h, 0, 0, blocks.size_u32(),
						hq ? (uint32_t)cDecodeFlagsHighQuality : 0)) || (!same(out, orc.m_bc6h[hq])))
						case_fail("transcode_image() BC6H HQ %u isn't the oracle's", hq);
				}
				case_end();
			}
		}
	}

	// ---- init() rejections, and clean transcode failures on bad level data.
	static void check_rejected(const std::vector<std::array<uint8_t, 16>>& pool)
	{
		const std::vector<bytes> imgs = random_images(pool, 16, 16, 1, 1, 1, 77);
		bytes base, zbase;
		if (!write_file(16, 16, 1, 1, 1, false, imgs, base))
			return;
		const uint32_t dfd = rd32(&base[48]);

		// Positive control: the unpatched base file is accepted as standard ASTC HDR 4x4 (else every rejection below proves nothing).
		if (case_begin("astchdr4x4/rejected/base_accepted"))
		{
			ktx2_transcoder k;
			if ((!k.init(base.data(), base.size_u32())) || (k.get_basis_tex_format() != basis_tex_format::cASTC_HDR_4x4))
				case_fail("the unpatched base file isn't accepted as cASTC_HDR_4x4");
			case_end();
		}

		// (The DFD's texelBlockDimension0..3 at +16..+19 are stored minus 1: 0x0505 is 6x6.)
		struct rcase { const char* m_pName; uint32_t m_ofs; uint32_t m_val; uint32_t m_bytes; };
		const rcase cases[] =
		{
			{ "dfd_dims_6x6", dfd + 16, 0x0505, 2 },
			{ "dfd_dims_5x5", dfd + 16, 0x0404, 2 },
			{ "dfd_dims_4x4x2", dfd + 18, 0x01, 1 },
			{ "supercompression_basislz", 44, KTX2_SS_BASISLZ, 4 },
			{ "supercompression_zlib", 44, KTX2_SS_DEFLATE, 4 },
			{ "supercompression_uastc_hdr_6x6i", 44, KTX2_SS_UASTC_HDR_6x6I, 4 },
			{ "supercompression_xuastc_ldr", 44, KTX2_SS_XUASTC_LDR, 4 },
			{ "supercompression_xubc7", 44, KTX2_SS_XUBC7, 4 },
			{ "vk_undefined", 12, 0, 4 },
			{ "vk_astc_5x5_sfloat_dfd_4x4", 12, VK_ASTC_5x5_SFLOAT, 4 },	// the DFD's 4x4 dims don't match the vkFormat's 5x5 blocks
			{ "depth_1", 28, 1, 4 },
		};
		for (const rcase& rc : cases)
		{
			if (!case_begin("astchdr4x4/rejected/%s", rc.m_pName))
				continue;
			bytes f = base;
			for (uint32_t i = 0; i < rc.m_bytes; i++)
				f[rc.m_ofs + i] = (uint8_t)(rc.m_val >> (8 * i));
			ktx2_transcoder k;
			if (k.init(f.data(), f.size_u32()))
				case_fail("init() accepted it (basis_tex_format %u)", (uint32_t)k.get_basis_tex_format());
			case_end();
		}

		// A 60-byte DFD (a second sample), the header and level offsets moved to match: rejected (one sample only).
		if (case_begin("astchdr4x4/rejected/dfd_two_samples"))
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
			if (rd32(&f[56]))
				wr32(&f[56], rd32(&f[56]) + 16);
			wr64(&f[80], rd64(&f[80]) + 16);
			ktx2_transcoder k;
			if (k.init(f.data(), f.size_u32()))
				case_fail("init() accepted a DFD with 2 samples");
			case_end();
		}

		// A truncated level: init() or the transcode fails, for every target.
		if (case_begin("astchdr4x4/rejected/truncated_level"))
		{
			bytes f = base;
			f.resize(f.size() - 16);
			ktx2_transcoder k;
			if (k.init(f.data(), f.size_u32()) && k.start_transcoding())
				for (transcoder_texture_format t : g_targets)
				{
					bytes out((size_t)256 * 16, 0);
					if (k.transcode_image_level(0, 0, 0, out.data(), out_units(t, 16, 16), t))
						case_fail("%s of a truncated level succeeded", fmt_name(t));
				}
			case_end();
		}

#if BASISD_SUPPORT_KTX2_ZSTD
		if ((write_file(16, 16, 1, 1, 1, true, imgs, zbase)) && (case_begin("astchdr4x4/rejected/bad_zstd_frame")))
		{
			bytes f = zbase;
			const uint64_t ofs = rd64(&f[80]), len = rd64(&f[88]);
			for (uint64_t i = ofs + 4; i < ofs + len; i += 3)
				f[(size_t)i] ^= 0x5A;
			ktx2_transcoder k;
			if (k.init(f.data(), f.size_u32()) && k.start_transcoding())
				for (transcoder_texture_format t : g_targets)
				{
					bytes out((size_t)256 * 16, 0);
					if (k.transcode_image_level(0, 0, 0, out.data(), out_units(t, 16, 16), t))
						case_fail("%s of a corrupt Zstd level succeeded", fmt_name(t));
				}
			case_end();
		}
#endif

		// Not a rejection: the sampleLower/sampleUpper values aren't checked (owner, 2026-11-11), and neither is the transfer function.
		if (case_begin("astchdr4x4/accepted/dfd_sample_lower_0_srgb_transfer"))
		{
			bytes f = base;
			wr32(&f[dfd + 36], 0);
			f[dfd + 14] = 2;	// KHR_DF_TRANSFER_SRGB
			ktx2_transcoder k;
			if ((!k.init(f.data(), f.size_u32())) || (k.get_basis_tex_format() != basis_tex_format::cASTC_HDR_4x4))
				case_fail("init() rejected it");
			case_end();
		}
	}

	// ---- The tracked third-party files (<ktx2 files dir>/astc_hdr_4x4).
	static bool read_text_lines(const std::string& path, std::vector<std::string>& lines)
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

	// One row per supported target and flags (0, HQ): the FNV-1a 64 of every level/layer/face at the default layout, buffers prefilled with 0.
	static void check_hash_rows(opened& o, const std::string& rows_path)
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
			// "<target id> <decode flags> <result> <hash, hex>"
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
			if ((!f1) || (!f2) || (!f3) || (pEnd == p) || (t >= (uint32_t)transcoder_texture_format::cTFTotalTextureFormats))
			{
				case_fail("bad row: %s", line.c_str());
				continue;
			}
			rows++;
			const transcoder_texture_format fmt = (transcoder_texture_format)t;
			uint64_t h = fnv1a64(nullptr, 0);
			bool all = true;
			for (uint32_t level = 0; level < o.levels(); level++)
				for (uint32_t layer = 0; layer < o.layers(); layer++)
					for (uint32_t face = 0; face < o.faces(); face++)
					{
						uint32_t w, hh;
						o.dims(level, layer, face, w, hh);
						const uint32_t units = out_units(fmt, w, hh);
						bytes out((size_t)units * unit_bytes(fmt), 0);
						if (!o.m_ktx2.transcode_image_level(level, layer, face, out.data(), units, fmt, (uint32_t)flags))
							all = false;
						h = fnv1a64(out.data(), out.size(), h);
					}
			if (((all ? 1ul : 0ul) != result) || (h != want))
				case_fail("%s flags %u: result %u hash %016llx, the pre-change transcoder's: %u %016llx", fmt_name(fmt), (uint32_t)flags, all ? 1 : 0, (unsigned long long)h,
					(uint32_t)result, want);
		}
		if (rows < 10)
			case_fail("only %u rows in %s", rows, rows_path.c_str());
	}

	// astcenc_dh_hashes.txt: "<file> <level> <layer> <face> <FNV-1a 64 of the RGBA halfs> <of the RGB halfs>", ARM astcenc 5.7.1 -dh decodes of every image
	// (ktx2_test_files/scripts/astcenc_dh_hashes.py). basisu's RGBA_HALF / RGB_HALF (default layout) must hash the same: a decoder-independent oracle.
	static void check_astcenc_rows(opened& o, const std::vector<std::string>& lines, const std::string& fname)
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

	// Level 0 BC6H sanity (loose: it only catches gross breakage): bcu::unpack_bc6h() of the BC6H output vs RGBA_HALF (sign-bit halfs as 0), the
	// log2(1 + x) RMSE over the image's RGB texels, for flags 0 and cDecodeFlagsHighQuality. Bound: BC6H_SANITY_BOUND, about 2x the worst measured
	// (MSVC x64 Release, the tracked files: 0.0 (1x1) to 0.0384 (desk_64x64, HQ 0.0309)); HQ no worse than flags 0 (1e-9).
	static const double BC6H_SANITY_BOUND = 0.08;

	static void check_bc6h_sanity(opened& o)
	{
		uint32_t w, h;
		o.dims(0, 0, 0, w, h);
		const uint32_t nbx = (w + 3) / 4, nby = (h + 3) / 4;
		bytes half;
		xcode x;
		x.m_fmt = k_rgba_half;
		if (!run(o, api::cKTX2, x, w * h, half))
		{
			case_fail("RGBA_HALF failed");
			return;
		}
		double rmse[2] = { 0, 0 };
		for (uint32_t hq = 0; hq < 2; hq++)
		{
			bytes bc;
			x.m_fmt = k_bc6h;
			x.m_flags = hq ? (uint32_t)cDecodeFlagsHighQuality : 0;
			if (!run(o, api::cKTX2, x, nbx * nby, bc))
			{
				case_fail("BC6H (HQ %u) failed", hq);
				return;
			}
			double se = 0;
			for (uint32_t by = 0; by < nby; by++)
				for (uint32_t bx = 0; bx < nbx; bx++)
				{
					uint16_t dec[4][4][3];
					if (!bcu::unpack_bc6h(&bc[((size_t)by * nbx + bx) * 16], dec, false))
					{
						case_fail("unpack_bc6h() failed");
						return;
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
									return;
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
		vlog("  BC6H level 0 log2 RMSE: %.5f, HQ %.5f\n", rmse[0], rmse[1]);
		if ((!(rmse[0] <= BC6H_SANITY_BOUND)) || (!(rmse[1] <= BC6H_SANITY_BOUND)))
			case_fail("BC6H level 0 log2 RMSE %.5f / HQ %.5f is above the bound %.3f", rmse[0], rmse[1], BC6H_SANITY_BOUND);
		if (!(rmse[1] <= rmse[0] + 1e-9))
			case_fail("BC6H with cDecodeFlagsHighQuality is worse than without (log2 RMSE %.6f > %.6f)", rmse[1], rmse[0]);
	}

	static void check_tracked_files()
	{
		std::string dir = ktx2_files_dir();
		while ((dir.size() > 1) && ((dir.back() == '/') || (dir.back() == '\\')))
			dir.pop_back();
		std::vector<std::string> rels;
		if (dir.size())
		{
			std::vector<std::string> all;
			list_ktx2_files(dir, "astc_hdr_4x4", all);
			// Only the folder's own files, not its subfolders (to_del/, work/, ...).
			for (const std::string& r : all)
				if (r.find('/', 13) == std::string::npos)
					rels.push_back(r);
		}
		if (rels.empty())
		{
			if (case_begin("astchdr4x4/files"))
			{
				// No dir: skip. A dir given (--ktx2-files / BASISU_KTX2_TEST_FILES) without astc_hdr_4x4/*.ktx2: fail (as group astchdr does).
				if (dir.size())
					case_fail("%s/astc_hdr_4x4/ is missing or has no .ktx2 files", dir.c_str());
				else
					case_skip("no tracked ASTC HDR 4x4 files: pass --ktx2-files <dir> or set BASISU_KTX2_TEST_FILES (the dir with astc_hdr_4x4/)");
				case_end();
			}
			return;
		}
		basisu::sort(rels.begin(), rels.end());
		std::vector<std::string> dh_lines;
		const bool have_dh = read_text_lines(dir + "/astc_hdr_4x4/astcenc_dh_hashes.txt", dh_lines);
		uint32_t accepted = 0, rejected = 0, uastc = 0;
		for (const std::string& rel : rels)
		{
			const std::string path = dir + "/" + rel, fname = rel.substr(rel.find('/') + 1);
			basisu::uint8_vec d;
			const bool read_ok = basisu::read_file_to_vec(path.c_str(), d);
			const bytes data(d);
			const bool is_uastc = (fname.compare(0, 13, "uastc_hdr_4x4") == 0);
			const bool is_neg = (fname.compare(0, 4, "NEG_") == 0);

			// Count discovered files independently of per-file case_begin() so --case/--filter on astchdr4x4/files/counts works cleanly.
			if (read_ok)
			{
				if (is_neg)
					rejected++;
				else if (is_uastc)
					uastc++;
				else
					accepted++;
			}

			// The model 167 file is also the standing routing check's third-party input: its own cases (listable, selectable with --case/--filter).
			if (read_ok && is_uastc)
			{
				const input in = make_input(fname.c_str(), data, basis_tex_format::cUASTC_HDR_4x4);
				check_uastc_route(in);
				check_twin(in);
			}

			if (!case_begin("astchdr4x4/files/%s", fname.c_str()))
				continue;
			if (!read_ok)
			{
				case_fail("can't read %s", path.c_str());
				case_end();
				continue;
			}
			if (is_neg)
			{
				ktx2_transcoder k;
				if (k.init(data.data(), data.size_u32()))
					case_fail("init() accepted it");
			}
			else if (is_uastc)
			{
				const input in = make_input(fname.c_str(), data, basis_tex_format::cUASTC_HDR_4x4);
				opened o(in);
				if (!o.ok())
					case_fail("didn't open");
				else
				{
					check_queries(o, false);
					check_hash_rows(o, dir + "/astc_hdr_4x4/" + fname.substr(0, fname.size() - 5) + ".hashes.txt");
					if (!have_dh)
						case_fail("astcenc_dh_hashes.txt is missing");
					else
						check_astcenc_rows(o, dh_lines, fname);
				}
			}
			else
			{
				const input in = make_input(fname.c_str(), data, basis_tex_format::cASTC_HDR_4x4);
				opened o(in);
				if (!o.ok())
					case_fail("didn't open");
				else
				{
					check_queries(o, true);
					file_stats st;
					check_against_oracle(o, data, st);
					if (st.m_invalid_images)
						case_fail("%u images have undecodable blocks", st.m_invalid_images);
					if (!have_dh)
						case_fail("astcenc_dh_hashes.txt is missing");
					else
						check_astcenc_rows(o, dh_lines, fname);
					check_bc6h_sanity(o);
				}
			}
			case_end();
		}

		// desk_64x64_zstd.ktx2 holds desk_64x64.ktx2's blocks.
		if (case_begin("astchdr4x4/files/zstd_blocks_match"))
		{
			basisu::uint8_vec a, b;
			bytes la, lb;
			if ((!basisu::read_file_to_vec((dir + "/astc_hdr_4x4/desk_64x64.ktx2").c_str(), a)) || (!basisu::read_file_to_vec((dir + "/astc_hdr_4x4/desk_64x64_zstd.ktx2").c_str(), b)))
				case_fail("desk_64x64(_zstd).ktx2 missing");
			else if ((!level_data(bytes(a), 0, la)) || (!level_data(bytes(b), 0, lb)) || (!same(la, lb)))
				case_fail("the Zstd file's blocks differ");
			case_end();
		}
		vlog("  tracked files: %u accepted, %u rejected, %u UASTC HDR 4x4\n", accepted, rejected, uastc);
		if ((case_begin("astchdr4x4/files/counts")))
		{
			if ((accepted < 8) || (rejected < 1) || (uastc < 1))
				case_fail("expected 8+ standard files, 1+ NEG_ files and 1+ uastc_hdr_4x4 files, found %u/%u/%u", accepted, rejected, uastc);
			case_end();
		}
	}

	// ---- Direct CEM 11 Mode 5 & real-time HDR 4x4 / BC6H unit checks.
#if AT_ASTC_HDR_4X4_RT_ENC
	static bool check_decoded_astc_hdr_block(const astc_helpers::astc_block& phys, uint16_t dec[16][4], const char* pTag)
	{
		astc_helpers::log_astc_block lb;
		if ((!astc_helpers::unpack_block(&phys, lb, 4, 4)) || (!astc_helpers::decode_block(lb, dec, 4, 4, astc_helpers::cDecodeModeHDR16)))
		{
			case_fail("%s: unpack_block/decode_block failed", pTag);
			return false;
		}
		for (uint32_t i = 0; i < 16; i++)
		{
			for (uint32_t c = 0; c < 3; c++)
			{
				const uint16_t h = dec[i][c];
				if ((h & 0x8000u) || ((h & 0x7C00u) == 0x7C00u))
				{
					case_fail("%s: texel %u ch %u decoded non-finite/negative half 0x%04X", pTag, i, c, h);
					return false;
				}
			}
			if (dec[i][3] != 0x3C00u)
			{
				case_fail("%s: texel %u alpha is 0x%04X, expected 0x3C00", pTag, i, dec[i][3]);
				return false;
			}
		}
		return true;
	}

	static double compute_astc_hdr_log2_rmse(const half_float src[16][3], const uint16_t dec[16][4])
	{
		double se = 0.0;
		for (uint32_t i = 0; i < 16; i++)
			for (uint32_t c = 0; c < 3; c++)
			{
				const double a = log2(1.0 + (double)half_to_float(src[i][c]));
				const double b = log2(1.0 + (double)half_to_float(dec[i][c]));
				const double d = a - b;
				se += d * d;
			}
		return sqrt(se / 48.0);
	}
#endif

#if AT_ASTC_HDR_4X4_UASTC_HDR
	static bool check_decoded_bc6h_block(const bc6h_block& blk, uint16_t dec[16][3], const char* pTag)
	{
		if (!bcu::unpack_bc6h(&blk, dec, false))
		{
			case_fail("%s: unpack_bc6h() failed", pTag);
			return false;
		}
		for (uint32_t i = 0; i < 16; i++)
			for (uint32_t c = 0; c < 3; c++)
			{
				const uint16_t h = dec[i][c];
				if ((h & 0x8000u) || ((h & 0x7C00u) == 0x7C00u))
				{
					case_fail("%s: BC6H texel %u ch %u decoded non-finite/negative half 0x%04X", pTag, i, c, h);
					return false;
				}
			}
		return true;
	}

	static double compute_bc6h_log2_rmse(const half_float src[16][3], const uint16_t dec[16][3])
	{
		double se = 0.0;
		for (uint32_t i = 0; i < 16; i++)
			for (uint32_t c = 0; c < 3; c++)
			{
				const double a = log2(1.0 + (double)half_to_float(src[i][c]));
				const double b = log2(1.0 + (double)half_to_float(dec[i][c]));
				const double d = a - b;
				se += d * d;
			}
		return sqrt(se / 48.0);
	}
#endif

	// CEM 11 Mode 5: 11-bit a, 6-bit b (<= 63), 8-bit c (<= 255, X2=c7 and X3=c6), 6-bit signed d ([-32..31]).
	static void check_cem11_mode5()
	{
		if (!case_begin("astchdr4x4/cem11_mode5"))
			return;

#if AT_ASTC_HDR_4X4_UASTC_HDR
		// Part 1: Offline basisu::pack_astc_mode11_submode(5, ...) + basist::decode_mode11_to_qlog12() exact recovery.
		static const int s_a_vals[] = { 800, 1200, 1600, 1983 };
		static const int s_c_vals[] = { 127, 128, 192, 255 };
		static const int s_b_pairs[][2] = { { 0, 63 }, { 1, 17 }, { 32, 63 }, { 63, 1 } };
		static const int s_d_pairs[][2] = { { -32, 31 }, { -17, 15 }, { 0, 0 }, { 31, -32 } };

		uint32_t offline_tested = 0;
		for (uint32_t maj = 0; maj < 3; maj++)
		{
			const uint32_t o1 = (maj == 1) ? 0u : 1u;
			const uint32_t o2 = (maj == 2) ? 0u : 2u;
			for (int a : s_a_vals)
				for (int c_val : s_c_vals)
					for (const auto& bp : s_b_pairs)
					{
						// Keep hi[maj] strictly the unique maximum when maj > 0 (pack_astc_mode11_submode breaks ties toward lower channel index).
						const int b0 = ((bp[0] == 0) && (maj != 0)) ? 1 : bp[0];
						const int b1 = ((bp[1] == 0) && (maj != 0)) ? 1 : bp[1];
						for (const auto& dp : s_d_pairs)
						{
							int orig[2][3] = {};
							orig[1][maj] = a;
							orig[1][o1] = a - b0;
							orig[1][o2] = a - b1;
							orig[0][maj] = a - c_val;
							orig[0][o1] = a - b0 - c_val - dp[0];
							orig[0][o2] = a - b1 - c_val - dp[1];

							int val_q[2][3];
							memcpy(val_q, orig, sizeof(val_q));

							uint8_t ep[6] = {};
							int max_clamp_mag = -1;
							const bool did_clamp = basisu::pack_astc_mode11_submode(5, ep, val_q, max_clamp_mag, false, 0);
							if (did_clamp || (max_clamp_mag != 0))
							{
								case_fail("offline Mode 5 (maj=%u a=%d b=(%d,%d) c=%d d=(%d,%d)): clamped (did_clamp=%u max_clamp_mag=%d)",
									maj, a, b0, b1, c_val, dp[0], dp[1], (uint32_t)did_clamp, max_clamp_mag);
								break;
							}

							int dec_e[2][3] = {};
							if (!basist::decode_mode11_to_qlog12(ep, dec_e, astc_helpers::BISE_256_LEVELS))
							{
								case_fail("offline Mode 5 (maj=%u a=%d c=%d): decode_mode11_to_qlog12 failed", maj, a, c_val);
								break;
							}

							bool exact = true;
							for (uint32_t v = 0; v < 2; v++)
								for (uint32_t ch = 0; ch < 3; ch++)
									if (dec_e[v][ch] != (orig[v][ch] << 1))
										exact = false;
							if (!exact)
							{
								case_fail("offline Mode 5 (maj=%u a=%d b=(%d,%d) c=%d d=(%d,%d)): qlog12 mismatch", maj, a, b0, b1, c_val, dp[0], dp[1]);
								break;
							}

							basisu::mode11_log_desc desc;
							basisu::unpack_mode11(ep, desc);
							if ((desc.m_submode != 5) || (desc.m_maj_comp != (int)maj) || (desc.m_a != a) || (desc.m_c != c_val) ||
								(desc.m_b0 != b0) || (desc.m_b1 != b1) || (desc.m_d0 != dp[0]) || (desc.m_d1 != dp[1]))
							{
								case_fail("offline Mode 5 (maj=%u a=%d c=%d): unpack_mode11 mismatch (got submode=%d maj=%d a=%d c=%d)",
									maj, a, c_val, desc.m_submode, desc.m_maj_comp, desc.m_a, desc.m_c);
								break;
							}
							offline_tested++;
						}
					}
		}

		// Part 2: RT astc_hdr_4x4_rt::encode_block() on matching 4x4 half-float blocks preserving high c >= 128 without truncation.
		uint32_t rt_tested = 0;
#if AT_ASTC_HDR_4X4_RT_ENC
		static const int s_rt_c_vals[] = { 128, 160, 192, 240 };
		for (uint32_t maj = 0; maj < 3; maj++)
		{
			const uint32_t o1 = (maj == 1) ? 0u : 1u;
			const uint32_t o2 = (maj == 2) ? 0u : 2u;
			for (int c_val : s_rt_c_vals)
			{
				const int a = 1400, b0 = 12, b1 = 28, d0 = -20, d1 = 18;
				int ep_q11[2][3] = {};
				ep_q11[1][maj] = a;
				ep_q11[1][o1] = a - b0;
				ep_q11[1][o2] = a - b1;
				ep_q11[0][maj] = a - c_val;
				ep_q11[0][o1] = a - b0 - c_val - d0;
				ep_q11[0][o2] = a - b1 - c_val - d1;

				half_float lo_h[3], hi_h[3];
				for (uint32_t ch = 0; ch < 3; ch++)
				{
					lo_h[ch] = astc_helpers::qlog16_to_half(ep_q11[0][ch] << 5);
					hi_h[ch] = astc_helpers::qlog16_to_half(ep_q11[1][ch] << 5);
				}

				half_float px[16][3];
				for (uint32_t i = 0; i < 16; i++)
					for (uint32_t ch = 0; ch < 3; ch++)
						px[i][ch] = (i < 8) ? lo_h[ch] : hi_h[ch];

				astc_hdr_4x4_rt::encoder_params ep_params;
				ep_params.set_high_quality(true);
				astc_helpers::astc_block phys;
				astc_hdr_4x4_rt::encoder_block_info info;
				if (!astc_hdr_4x4_rt::encode_block(&px[0][0], phys, ep_params, &info))
				{
					case_fail("RT Mode 5 (maj=%u c=%d): encode_block failed", maj, c_val);
					continue;
				}
				if (info.m_solid || (info.m_submode != 5))
					case_fail("RT Mode 5 (maj=%u c=%d): expected submode 5 (non-solid), got submode=%d solid=%u", maj, c_val, info.m_submode, (uint32_t)info.m_solid);

				astc_helpers::log_astc_block lb;
				if (!astc_helpers::unpack_block(&phys, lb, 4, 4))
				{
					case_fail("RT Mode 5 (maj=%u c=%d): unpack_block failed", maj, c_val);
					continue;
				}
				int dec_e[2][3] = {};
				if (!basist::decode_mode11_to_qlog12(lb.m_endpoints, dec_e, lb.m_endpoint_ise_range))
					case_fail("RT Mode 5 (maj=%u c=%d): decode_mode11_to_qlog12 failed", maj, c_val);

				basisu::mode11_log_desc desc;
				basisu::unpack_mode11(lb.m_endpoints, desc);
				if ((desc.m_submode != 5) || (desc.m_c < 128) || (abs(desc.m_c - c_val) > 4))
					case_fail("RT Mode 5 (maj=%u c=%d): unpacked submode=%d c=%d (high c truncated?)", maj, c_val, desc.m_submode, desc.m_c);

				uint16_t dec_half[16][4] = {};
				if (check_decoded_astc_hdr_block(phys, dec_half, "cem11_mode5_rt"))
				{
					const double rmse = compute_astc_hdr_log2_rmse(px, dec_half);
					if (rmse > 0.02)
						case_fail("RT Mode 5 (maj=%u c=%d): log2 RMSE %.5f > 0.02", maj, c_val, rmse);
				}
				rt_tested++;
			}
		}
#endif
		vlog("  CEM 11 Mode 5: %u offline endpoint pairs, %u RT blocks verified\n", offline_tested, rt_tested);
#endif
		case_end();
	}

	// Direct unit tests for astc_hdr_4x4_rt::encode_block() and basist::astc_6x6_hdr::fast_encode_bc6h().
	static void check_rt_enc_unit()
	{
		if (!case_begin("astchdr4x4/rt_enc_unit"))
			return;

#if AT_ASTC_HDR_4X4_RT_ENC
		uint32_t seed = 0x51A7C404u;
		// 1. set_high_quality(false/true) preserves custom bias/weights/full_submode_search, and HQ differs from Normal on complex blocks;
		//    physical vs logical overload bit-exact parity; m_full_submode_search false vs true.
		{
			astc_hdr_4x4_rt::encoder_params ep;
			ep.m_msle_log_bias = 0.25f;
			ep.m_msle_channel_weights[0] = 1.5f;
			ep.m_msle_channel_weights[1] = 2.5f;
			ep.m_msle_channel_weights[2] = 0.5f;
			ep.m_full_submode_search = true;

			ep.set_high_quality(false);
			if ((ep.m_num_ls_passes != 1) || ep.m_refine_weights || (ep.m_msle_log_bias != 0.25f) ||
				(ep.m_msle_channel_weights[0] != 1.5f) || (ep.m_msle_channel_weights[1] != 2.5f) || (ep.m_msle_channel_weights[2] != 0.5f) ||
				(!ep.m_full_submode_search))
				case_fail("set_high_quality(false) did not preserve custom params or set Normal preset");

			ep.set_high_quality(true);
			if ((ep.m_num_ls_passes != 2) || (!ep.m_refine_weights) || (ep.m_msle_log_bias != 0.25f) ||
				(ep.m_msle_channel_weights[0] != 1.5f) || (ep.m_msle_channel_weights[1] != 2.5f) || (ep.m_msle_channel_weights[2] != 0.5f) ||
				(!ep.m_full_submode_search))
				case_fail("set_high_quality(true) did not preserve custom params or set HQ preset");

			uint32_t hq_diff_count = 0;
			for (uint32_t bi = 0; bi < 24; bi++)
			{
				half_float px[16][3];
				if (bi == 0)
				{
					// Exact solid block
					for (uint32_t i = 0; i < 16; i++)
					{
						px[i][0] = 0x4200u; px[i][1] = 0x3C00u; px[i][2] = 0x3400u;
					}
				}
				else
				{
					// Complex curved / wide-range HDR block
					for (uint32_t i = 0; i < 16; i++)
					{
						const float t = (float)i / 15.0f;
						const float j0 = (float)(xrand(seed) & 255u) * (1.0f / 255.0f);
						const float j1 = (float)(xrand(seed) & 255u) * (1.0f / 255.0f);
						const float j2 = (float)(xrand(seed) & 255u) * (1.0f / 255.0f);
						px[i][0] = float_to_half(powf(2.0f, t * 10.0f - 2.0f) * (0.5f + j0));
						px[i][1] = float_to_half(powf(2.0f, (1.0f - t) * 8.0f - 1.0f) * (0.5f + j1));
						px[i][2] = float_to_half(powf(2.0f, (float)((i * 5 + bi) & 15u) * 0.7f - 2.0f) * (0.5f + j2));
					}
				}

				astc_hdr_4x4_rt::encoder_params ep_norm, ep_hq, ep_full;
				ep_norm.set_high_quality(false);
				ep_hq.set_high_quality(true);
				ep_full.set_high_quality(true);
				ep_full.m_full_submode_search = true;

				astc_helpers::log_astc_block lb_hq;
				astc_helpers::astc_block phys_hq, packed_hq, phys_norm, phys_full;
				astc_hdr_4x4_rt::encoder_block_info info_log, info_phys, info_norm, info_full;

				if ((!astc_hdr_4x4_rt::encode_block(&px[0][0], lb_hq, ep_hq, &info_log)) ||
					(!astc_hdr_4x4_rt::encode_block(&px[0][0], phys_hq, ep_hq, &info_phys)) ||
					(!astc_hdr_4x4_rt::encode_block(&px[0][0], phys_norm, ep_norm, &info_norm)) ||
					(!astc_hdr_4x4_rt::encode_block(&px[0][0], phys_full, ep_full, &info_full)))
				{
					case_fail("rt_enc parity block %u: encode_block failed", bi);
					continue;
				}
				if ((!astc_helpers::pack_astc_block(packed_hq, lb_hq)) || (memcmp(&packed_hq, &phys_hq, 16) != 0) ||
					(info_log.m_solid != info_phys.m_solid) || (info_log.m_submode != info_phys.m_submode) ||
					(info_log.m_ls_passes_kept != info_phys.m_ls_passes_kept))
					case_fail("rt_enc block %u: physical vs logical overload mismatch", bi);

				uint16_t dec[16][4];
				check_decoded_astc_hdr_block(phys_hq, dec, "rt_enc_hq");
				check_decoded_astc_hdr_block(phys_norm, dec, "rt_enc_norm");
				check_decoded_astc_hdr_block(phys_full, dec, "rt_enc_full_search");

				if (memcmp(&phys_hq, &phys_norm, 16) != 0)
					hq_diff_count++;
			}
			if (!hq_diff_count)
				case_fail("rt_enc: HQ and Normal produced identical blocks on all 24 test blocks");
		}

		// 2. Direct raw unsanitized half-floats (NaN, sNaN, -0.0, -1.0, -Inf, +Inf, 0x7BF7..0x7BFF).
		{
			static const half_float s_specials[] = {
				0x7E00u, 0x7C01u, 0x7FFFu, 0xFFFFu, 0x8000u, 0xBC00u, 0xFC00u, 0x7C00u,
				0x7BF7u, 0x7BF8u, 0x7BF9u, 0x7BFAu, 0x7BFBu, 0x7BFCu, 0x7BFDu, 0x7BFEu, 0x7BFFu,
				0x0000u, 0x0001u, 0x3C00u
			};
			const uint32_t num_spec = (uint32_t)(sizeof(s_specials) / sizeof(s_specials[0]));
			astc_hdr_4x4_rt::encoder_params ep;
			ep.set_high_quality(true);
			for (uint32_t si = 0; si < num_spec; si++)
			{
				half_float px[16][3];
				for (uint32_t i = 0; i < 16; i++)
					for (uint32_t c = 0; c < 3; c++)
						px[i][c] = s_specials[si];
				astc_helpers::astc_block phys;
				uint16_t dec[16][4];
				if (!astc_hdr_4x4_rt::encode_block(&px[0][0], phys, ep))
					case_fail("rt_enc special solid 0x%04X: encode_block failed", s_specials[si]);
				else
					check_decoded_astc_hdr_block(phys, dec, "rt_enc_special_solid");
			}
			for (uint32_t m = 0; m < 8; m++)
			{
				half_float px[16][3];
				for (uint32_t i = 0; i < 16; i++)
					for (uint32_t c = 0; c < 3; c++)
						px[i][c] = s_specials[(i * 3 + c + m * 5) % num_spec];
				astc_helpers::astc_block phys;
				uint16_t dec[16][4];
				if (!astc_hdr_4x4_rt::encode_block(&px[0][0], phys, ep))
					case_fail("rt_enc special mixed %u: encode_block failed", m);
				else
					check_decoded_astc_hdr_block(phys, dec, "rt_enc_special_mixed");
			}
		}

		// 3. PCA nullspace blocks (variance orthogonal to (.9, 1.0, .7) hitting len < 1e-10f / low_idx == high_idx guard).
		{
			// In the middle mantissa range [192..703], +1 half mantissa == +2 qlog16 exact.
			// Block 0: dr = +-20, dg = -+18, db = 0 => 0.9*dr + 1.0*dg == 0 exact in float32.
			// Block 1: dr = 0, dg = +-14, db = -+20 => 1.0*dg + 0.7*db == 0 exact in float32.
			const half_float null_pairs[2][2][3] = {
				{ { 0x3D31u, 0x3D23u, 0x3D2Cu }, { 0x3D27u, 0x3D35u, 0x3D2Cu } },
				{ { 0x3D2Cu, 0x3D33u, 0x3D22u }, { 0x3D2Cu, 0x3D25u, 0x3D36u } }
			};
			astc_hdr_4x4_rt::encoder_params ep;
			ep.set_high_quality(true);
			for (uint32_t k = 0; k < 2; k++)
			{
				half_float px[16][3];
				for (uint32_t i = 0; i < 16; i++)
					for (uint32_t c = 0; c < 3; c++)
						px[i][c] = null_pairs[k][i & 1u][c];
				astc_helpers::astc_block phys;
				uint16_t dec[16][4];
				if (!astc_hdr_4x4_rt::encode_block(&px[0][0], phys, ep))
					case_fail("rt_enc PCA nullspace %u: encode_block failed", k);
				else if (check_decoded_astc_hdr_block(phys, dec, "rt_enc_pca_nullspace"))
				{
					const double rmse = compute_astc_hdr_log2_rmse(px, dec);
					if (rmse > 0.05)
						case_fail("rt_enc PCA nullspace %u: log2 RMSE %.5f > 0.05", k, rmse);
				}
			}
		}

		// 4. One-sided LS slab-test block (15 texels near one endpoint + 1 extreme outlier -> finite low MSLE, no collapse).
		{
			half_float px[16][3];
			for (uint32_t i = 0; i < 15; i++)
			{
				px[i][0] = (half_float)(0x3C00u + (i % 7u));
				px[i][1] = (half_float)(0x3C00u + ((i * 2u) % 7u));
				px[i][2] = (half_float)(0x3C00u + ((i * 3u) % 7u));
			}
			px[15][0] = 0x7BF6u;	// 65216.0
			px[15][1] = 0x0000u;	// 0.0
			px[15][2] = 0x7400u;	// 16384.0

			astc_hdr_4x4_rt::encoder_params ep;
			ep.set_high_quality(true);
			astc_helpers::astc_block phys;
			astc_hdr_4x4_rt::encoder_block_info info;
			uint16_t dec[16][4];
			if (!astc_hdr_4x4_rt::encode_block(&px[0][0], phys, ep, &info))
				case_fail("rt_enc one-sided LS slab block: encode_block failed");
			else if (!((info.m_error == info.m_error) && (info.m_error >= 0.0) && (info.m_error < 10.0)))
				case_fail("rt_enc one-sided LS slab block: non-finite or collapsed error %g", info.m_error);
			else if (check_decoded_astc_hdr_block(phys, dec, "rt_enc_ls_slab"))
			{
				const double rmse = compute_astc_hdr_log2_rmse(px, dec);
				if (rmse > 0.35)
					case_fail("rt_enc one-sided LS slab block: log2 RMSE %.5f > 0.35", rmse);
			}
		}

		// 5. Near-solid void-extent fallback (15 texels at 0x7BFF + 1 at 0x7BFE -> info.m_solid == true, valid unpack & decode).
		{
			half_float px[16][3];
			for (uint32_t i = 0; i < 16; i++)
			{
				px[i][0] = (i == 0) ? 0x7BFEu : 0x7BFFu;
				px[i][1] = 0x7BFFu;
				px[i][2] = 0x7BFFu;
			}
			astc_hdr_4x4_rt::encoder_params ep;
			ep.set_high_quality(true);
			astc_helpers::astc_block phys;
			astc_hdr_4x4_rt::encoder_block_info info;
			uint16_t dec[16][4];
			if (!astc_hdr_4x4_rt::encode_block(&px[0][0], phys, ep, &info))
				case_fail("rt_enc near-solid fallback: encode_block failed");
			else
			{
				if ((!info.m_solid) || (info.m_submode != -2) || (!(info.m_error > 0.0)))
					case_fail("rt_enc near-solid fallback: expected m_solid=true, m_submode=-2, m_error>0 (got solid=%u submode=%d err=%g)",
						(uint32_t)info.m_solid, info.m_submode, info.m_error);
				astc_helpers::log_astc_block lb;
				if ((!astc_helpers::unpack_block(&phys, lb, 4, 4)) || (!lb.m_solid_color_flag_hdr))
					case_fail("rt_enc near-solid fallback: unpacked block is not HDR void extent");
				check_decoded_astc_hdr_block(phys, dec, "rt_enc_near_solid");
			}
		}

		// 6. Random half-float fuzz blocks (512 quick / 4096 --full).
		{
			const uint32_t num_fuzz = g_opts.full() ? 4096u : 512u;
			for (uint32_t bi = 0; bi < num_fuzz; bi++)
			{
				half_float px[16][3];
				const uint32_t kind = bi & 3u;
				if (kind == 0)
				{
					// Arbitrary raw 16-bit half patterns (incl. NaN/Inf/neg/denorm)
					for (uint32_t i = 0; i < 16; i++)
						for (uint32_t c = 0; c < 3; c++)
							px[i][c] = (half_float)(xrand(seed) & 0xFFFFu);
				}
				else if (kind == 1)
				{
					// Positive finite halfs across full [0, 65504] range
					for (uint32_t i = 0; i < 16; i++)
						for (uint32_t c = 0; c < 3; c++)
							px[i][c] = (half_float)(xrand(seed) % 0x7C00u);
				}
				else if (kind == 2)
				{
					// Narrow-range HDR around a random base exponent
					const uint32_t base = (xrand(seed) % 0x7A00u);
					for (uint32_t i = 0; i < 16; i++)
						for (uint32_t c = 0; c < 3; c++)
							px[i][c] = (half_float)(base + (xrand(seed) & 0x1FFu));
				}
				else
				{
					// Smooth base + sparse bright spike
					const half_float base_h = (half_float)(xrand(seed) % 0x5000u);
					for (uint32_t i = 0; i < 16; i++)
						for (uint32_t c = 0; c < 3; c++)
							px[i][c] = (half_float)(base_h + (xrand(seed) & 0x3Fu));
					px[xrand(seed) & 15u][xrand(seed) % 3u] = (half_float)(0x7000u + (xrand(seed) % 0x0C00u));
				}

				astc_hdr_4x4_rt::encoder_params ep;
				ep.set_high_quality((bi & 1u) != 0);
				ep.m_full_submode_search = ((bi & 15u) == 0);
				astc_helpers::astc_block phys;
				uint16_t dec[16][4];
				if (!astc_hdr_4x4_rt::encode_block(&px[0][0], phys, ep))
				{
					case_fail("rt_enc fuzz %u: encode_block failed", bi);
					break;
				}
				if (!check_decoded_astc_hdr_block(phys, dec, "rt_enc_fuzz"))
					break;
			}
			vlog("  astc_hdr_4x4_rt fuzz: %u blocks verified\n", num_fuzz);
		}
#endif

		// 7. Direct fast_encode_bc6h tests: pattern sweep {0, 1, 2, 16, 31, 32, 33, 64}, anti-correlated low-variance,
		//    asymmetric 2-subset splits (12+4 & 15+1), and extreme [0, 65504] full-range block.
#if AT_ASTC_HDR_4X4_UASTC_HDR
		{
			// 7a. Sweep m_max_2subset_pats_to_try over {0, 1, 2, 16, 31, 32, 33, 64} (guards >= 32 OOB fix).
			half_float two_sub[16][3];
			for (uint32_t y = 0; y < 4; y++)
				for (uint32_t x = 0; x < 4; x++)
				{
					const uint32_t i = y * 4 + x;
					if (x < 2)
					{
						two_sub[i][0] = float_to_half(256.0f + (float)y * 32.0f);
						two_sub[i][1] = float_to_half(32.0f + (float)x * 16.0f);
						two_sub[i][2] = float_to_half(1.0f + (float)y * 0.5f);
					}
					else
					{
						two_sub[i][0] = float_to_half(0.5f + (float)y * 0.25f);
						two_sub[i][1] = float_to_half(64.0f + (float)x * 16.0f);
						two_sub[i][2] = float_to_half(512.0f + (float)y * 64.0f);
					}
				}

			static const uint32_t s_pats[] = { 0u, 1u, 2u, 16u, 31u, 32u, 33u, 64u };
			bc6h_block blk32 = {};
			for (uint32_t pats : s_pats)
			{
				basist::astc_6x6_hdr::fast_bc6h_params bp;
				bp.m_max_2subset_pats_to_try = pats;
				bc6h_block blk = {};
				basist::astc_6x6_hdr::fast_encode_bc6h(&two_sub[0][0], &blk, bp);
				uint16_t dec[16][3];
				if (check_decoded_bc6h_block(blk, dec, "bc6h_pat_sweep"))
				{
					const double rmse = compute_bc6h_log2_rmse(two_sub, dec);
					if (rmse > 0.5)
						case_fail("bc6h_pat_sweep (pats=%u): log2 RMSE %.5f > 0.5", pats, rmse);
				}
				if (pats == 32u)
					blk32 = blk;
				else if ((pats > 32u) && (memcmp(&blk, &blk32, sizeof(blk)) != 0))
					case_fail("bc6h_pat_sweep: pats=%u differs from pats=32", pats);
			}

			// 7b. Anti-correlated low-variance block.
			half_float anti[16][3];
			for (uint32_t i = 0; i < 16; i++)
			{
				anti[i][0] = float_to_half(1.0f + (float)i * 0.002f);
				anti[i][1] = float_to_half(1.032f - (float)i * 0.002f);
				anti[i][2] = float_to_half(1.0f);
			}
			for (uint32_t pats : { 0u, 4u })
			{
				basist::astc_6x6_hdr::fast_bc6h_params bp;
				bp.m_max_2subset_pats_to_try = pats;
				bc6h_block blk = {};
				basist::astc_6x6_hdr::fast_encode_bc6h(&anti[0][0], &blk, bp);
				uint16_t dec[16][3];
				if (check_decoded_bc6h_block(blk, dec, "bc6h_anticorr"))
				{
					const double rmse = compute_bc6h_log2_rmse(anti, dec);
					if (rmse > 0.05)
						case_fail("bc6h_anticorr (pats=%u): log2 RMSE %.5f > 0.05", pats, rmse);
				}
			}

			// 7c. Asymmetric 2-subset splits (12+4 and 15+1).
			half_float split12_4[16][3], split15_1[16][3];
			for (uint32_t i = 0; i < 16; i++)
			{
				if (i < 12)
				{
					split12_4[i][0] = float_to_half(120.0f + (float)i * 2.0f);
					split12_4[i][1] = float_to_half(16.0f + (float)i * 0.5f);
					split12_4[i][2] = float_to_half(2.0f + (float)(i & 3u) * 0.25f);
				}
				else
				{
					split12_4[i][0] = float_to_half(0.25f + (float)(i - 12u) * 0.125f);
					split12_4[i][1] = float_to_half(8.0f + (float)(i - 12u) * 1.0f);
					split12_4[i][2] = float_to_half(200.0f + (float)(i - 12u) * 16.0f);
				}

				if (i < 15)
				{
					split15_1[i][0] = float_to_half(2.0f + (float)i * 0.1f);
					split15_1[i][1] = float_to_half(3.0f + (float)i * 0.1f);
					split15_1[i][2] = float_to_half(4.0f + (float)i * 0.1f);
				}
				else
				{
					split15_1[i][0] = float_to_half(4096.0f);
					split15_1[i][1] = float_to_half(64.0f);
					split15_1[i][2] = float_to_half(0.25f);
				}
			}
			for (uint32_t pats : { 0u, 4u, 32u })
			{
				basist::astc_6x6_hdr::fast_bc6h_params bp;
				bp.m_max_2subset_pats_to_try = pats;
				bc6h_block blk = {};
				uint16_t dec[16][3];

				basist::astc_6x6_hdr::fast_encode_bc6h(&split12_4[0][0], &blk, bp);
				if (check_decoded_bc6h_block(blk, dec, "bc6h_split_12_4"))
				{
					const double rmse = compute_bc6h_log2_rmse(split12_4, dec);
					if (rmse > 0.45)
						case_fail("bc6h_split_12_4 (pats=%u): log2 RMSE %.5f > 0.45", pats, rmse);
				}

				basist::astc_6x6_hdr::fast_encode_bc6h(&split15_1[0][0], &blk, bp);
				if (check_decoded_bc6h_block(blk, dec, "bc6h_split_15_1"))
				{
					const double rmse = compute_bc6h_log2_rmse(split15_1, dec);
					if (rmse > 0.6)
						case_fail("bc6h_split_15_1 (pats=%u): log2 RMSE %.5f > 0.6", pats, rmse);
				}
			}

			// 7d. Extreme [0, 65504] full-range blocks (int64_t icov overflow guard).
			half_float extreme[2][16][3];
			for (uint32_t y = 0; y < 4; y++)
				for (uint32_t x = 0; x < 4; x++)
				{
					const uint32_t i = y * 4 + x;
					const half_float hi = 0x7BFFu, lo = 0x0000u;
					const bool chk = ((x ^ y) & 1u) != 0;
					extreme[0][i][0] = chk ? hi : lo;
					extreme[0][i][1] = chk ? hi : lo;
					extreme[0][i][2] = chk ? hi : lo;

					const uint32_t q = ((y >= 2) ? 2u : 0u) | ((x >= 2) ? 1u : 0u);
					extreme[1][i][0] = (q == 1u || q == 2u) ? hi : lo;
					extreme[1][i][1] = (q == 0u || q == 2u) ? hi : lo;
					extreme[1][i][2] = (q == 1u || q == 3u) ? hi : lo;
				}
			for (uint32_t k = 0; k < 2; k++)
				for (uint32_t pats : { 0u, 4u })
					for (uint32_t hqls = 0; hqls < 2; hqls++)
					{
						basist::astc_6x6_hdr::fast_bc6h_params bp;
						bp.m_max_2subset_pats_to_try = pats;
						bp.m_hq_ls = (hqls != 0);
						bc6h_block blk = {};
						basist::astc_6x6_hdr::fast_encode_bc6h(&extreme[k][0][0], &blk, bp);
						uint16_t dec[16][3];
						if (check_decoded_bc6h_block(blk, dec, "bc6h_extreme_full_range"))
						{
							const double rmse = compute_bc6h_log2_rmse(extreme[k], dec);
							// Block 0 (checkerboard 0 vs 65504) is representable with very low error; block 1 (4 distinct corners) is bounded loosely.
							const double limit = (k == 0) ? 0.25 : 6.5;
							if (rmse > limit)
								case_fail("bc6h_extreme %u (pats=%u hqls=%u): log2 RMSE %.5f > %.2f", k, pats, hqls, rmse, limit);
						}
					}
		}
#endif

		case_end();
	}

	static bool astc_hdr4x4_compiled_in()
	{
		return basis_is_format_supported(transcoder_texture_format::cTFBC6H, basis_tex_format::cUASTC_HDR_4x4);
	}

	void check_ktx2_astc_hdr()
	{
		if (!group_enabled("astchdr4x4"))
			return;

		if (!astc_hdr4x4_compiled_in())
		{
			if (case_begin("astchdr4x4/transcode"))
			{
				case_skip("ASTC HDR is compiled out (BASISD_SUPPORT_UASTC_HDR=0)");
				case_end();
			}
			return;
		}

		check_cem11_mode5();
		check_rt_enc_unit();

		std::vector<std::array<uint8_t, 16>> pool;
		build_block_pool(pool);
		if (pool.empty())
			return;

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

		// The encoder-made UASTC HDR 4x4 KTX2 inputs: the standing routing check, and their twins. It must never silently run on nothing.
		for (const char* pName : { "uastc_hdr_40x24.ktx2", "t_uastc_hdr_260x199.ktx2" })
			if (!find_input(pName))
				setup_fail("astchdr4x4: %s, an input of the standing UASTC HDR 4x4 routing check, is missing from g_inputs", pName);
		for (const input& in : g_inputs)
			if ((in.m_kind == container::cKTX2) && (in.m_fmt == basis_tex_format::cUASTC_HDR_4x4))
			{
				check_uastc_route(in);
				check_twin(in);
			}

		check_shapes(pool);
		check_crafted(pool);
		check_invalid(pool, pools);
		check_threads(pool, pools);
		check_rejected(pool);
		check_tracked_files();
	}
} // namespace at
