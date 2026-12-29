// File: at_rtenc.cpp - basisu_api_test group "rtenc": basist::basisu_rt_encode_image() and basisu_rt_encode_image_etc1_rgb_a(), the real-time raster LDR -> GPU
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

// 4x4 block encode API (transcoder/basisu_rt_encode.inl, declared in basisu_transcoder.h). Its 11 targets plus "two ETC1s" (ETC1_RGB_A here):
// - rtenc/<image>/<target>/c<N>/ref: N = 1-4 source components, rt_encode_params defaults and set_high_quality(true): the output equals a test-side
//   reference (the test's own component expansion and swizzle into a basisu::image, padded by vector2D::extract_block_clamped()), encoded block by
//   block with direct calls to the underlying encoders (encode_bc1(), encode_bc4(), bc7f::fast_pack_bc7_auto_rgba(), bc7f::fast_pack_astc(),
//   etc1f, etc2f, and the EAC encoder through transcode_4x4_block(cETC2_EAC_R11)), AND (both quality settings) the transcoder's own per block
//   dispatcher transcode_4x4_block() with high_quality = that setting. ETC1 RGB output (and both planes of ETC1_RGB_A) must be plain ETC1.
// - rtenc/<image>/<target>/variants: the per encoder settings (BC1 HigherQuality, bc7f presets for BC7 and ASTC, etc2f/EAC quality separately,
//   m_full_etc2 false) against the direct encoder reference; ETC2_RGB with m_full_etc2 false (or without etc2f) equals ETC1_RGB.
// - rtenc/<image>/<target>/psnr: natural images (test_files/ Kodak and alpha images) decoded with basisu::unpack_block(): PSNR over the packed
//   channels must reach the floor measured for that image, target and quality, minus 1 dB.
// - rtenc/swizzle/...: every one of the 256 swizzles equals the identity swizzle on a pre-swizzled image; 1-3 components (and a few constant 0/255 swizzles, 4/5) equal their RGBA
//   expansion; ETC1_RGB_A's planes equal ETC1_RGB with the swizzle s0,s1,s2,s3 and s3,s3,s3,s3 (also with the constants 4/5 in A and RGB: a constant
//   A plane equals ETC1_RGB of a solid image).
// - rtenc/odd/<w>x<h>/<target>: an image that isn't a multiple of 4 equals the encode of its edge-replicated padded copy.
// - rtenc/layout/<target>: guard bytes, exact size buffers, a padded output pitch (the gaps untouched), a padded source pitch (garbage ignored),
//   every output byte written (two prefills).
// - rtenc/misuse/<rule>/<call>: every caller error is rejected with false, nothing written, and (Debug) exactly one caller-error record.
// - rtenc/quiet/is_format_supported, rtenc/solid/<target>, rtenc/determinism.
// - rtenc/bc7_to_astc/<reserved_mode|valid|random_modes>: bc7f::fast_pack_astc() from a BC7 block: invalid (reserved mode) blocks fail without a Debug assert;
//   valid blocks and deterministic random valid-mode (modes 0-7 + targeted Mode 4/5 constant-CCS) blocks always pack to valid physical/logical ASTC blocks.
// - rtenc/bc7_exact_opaque/<default|hq>: BC7 with rt_encode_params::m_bc7_exact_opaque_alpha on opaque sources decodes alpha 255 everywhere (C++ and C API).
// - rtenc/thread/<image>/<target>: rt_encode_params::m_allow_job_pool with job pools of 1, 2, 3, 4, 8 and 16 threads (quick: 1, 2 and 16) equals the
//   serial output byte for byte and queues exactly rt_encode_bands() tasks (api_test.h); no tasks without the opt-in or for a 64 block image.
// - rtenc/capi/...: the C API (bt_rt_encode_image(), bt_rt_encode_image_etc1_rgb_a(), bt_rt_encode_is_format_supported(), BT_RT_ENCODE_FLAGS_*):
//   byte-identical to the C++ API with the documented flag/swizzle mapping, and its own caller errors.
// - rtenc/pack_texture_mt_exact: basisu::pack_texture() multithreaded row-band dispatch vs serial (1T, m_multithreading=false, and MT with
//   1T pool) across compiled-in codecs/variants (including PVRTC1 and uncompressed), boundary/strip shapes, cubemap+mips, 2D array+mips,
//   NaN/Inf HDR inputs, and randomized non-div-4 shapes (guards BC7F/ETC/ASTC_RT under BASISD_SUPPORT_XUASTC, BC6H under
//   BASISD_SUPPORT_UASTC_HDR, and ASTC_HDR_4x4_rt under BASISD_SUPPORT_UASTC_HDR + BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC; quick mode runs a
//   representative subset across every pack_slice* path and --full runs the exhaustive matrix).
#include "api_test.h"
#include "../encoder/basisu_bc7e_scalar.h"
#include "../encoder/basisu_tex_pack.h"
#include <math.h>
#include <limits>
#include <functional>

using namespace basist;

// The old unprefixed constant names stay as aliases of the BT_ ones (basisu_wasm_api_common.h, unless BT_NO_UNPREFIXED_NAMES).
static_assert((TF_RGBA32 == BT_TF_RGBA32) && (TF_ETC2_RGB == BT_TF_ETC2_RGB) && (TF_BC2_RGBA == BT_TF_BC2_RGBA) && (TF_TOTAL_TEXTURE_FORMATS == BT_TF_TOTAL_TEXTURE_FORMATS), "TF_ aliases");
static_assert((DECODE_FLAGS_HIGH_QUALITY == BT_DECODE_FLAGS_HIGH_QUALITY) && (DECODE_FLAGS_ALLOW_JOB_POOL == BT_DECODE_FLAGS_ALLOW_JOB_POOL), "DECODE_FLAGS_ aliases");
static_assert((RT_ENCODE_FLAGS_HIGH_QUALITY == BT_RT_ENCODE_FLAGS_HIGH_QUALITY) && (RT_ENCODE_SWIZZLE_IDENTITY == BT_RT_ENCODE_SWIZZLE_IDENTITY) &&
	(RT_ENCODE_SWIZZLE_DEFAULT == BT_RT_ENCODE_SWIZZLE_DEFAULT) && (RT_ENCODE_BC7F_DEFAULT == BT_RT_ENCODE_BC7F_DEFAULT), "RT_ENCODE_ aliases");

namespace at
{
	// ---- Synthetic images. A private generator: std::uniform_int_distribution (basisu::rand) differs between standard libraries.
	struct lcg
	{
		uint32_t m_s;
		explicit lcg(uint32_t s) : m_s(s * 2654435761u + 12345u) { }
		uint32_t next() { m_s = m_s * 1664525u + 1013904223u; return m_s >> 8; }
		uint32_t below(uint32_t n) { return next() % n; }
	};

	// A noisy gradient with distinct, uncorrelated channels; alpha has soft ramps, a hard edge and some 0/255 runs.
	static basisu::image make_noise(uint32_t w, uint32_t h, uint32_t seed)
	{
		basisu::image img(w, h);
		lcg g(seed);
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++)
			{
				const uint32_t r = (x * 255 / basisu::maximum<uint32_t>(w - 1, 1) + g.below(48)) & 255;
				const uint32_t gg = (y * 255 / basisu::maximum<uint32_t>(h - 1, 1) + g.below(64)) & 255;
				const uint32_t b = (((x ^ y) * 37) + g.below(96)) & 255;
				uint32_t a;
				if (x < w / 3)
					a = (y * 13 + g.below(16)) & 255;
				else if (x < (2 * w) / 3)
					a = ((y / 3) & 1) ? 255 : 0;
				else
					a = (g.below(4) == 0) ? g.below(256) : 255;
				img(x, y).set(r, gg, b, a);
			}
		return img;
	}

#if BASISD_SUPPORT_XUASTC
	typedef transcoder_texture_format tf;

	// The targets, plus ETC1_RGB_A ("two ETC1s", basisu_rt_encode_image_etc1_rgb_a()): a test-only pseudo format, never passed to the library.
	static const tf ETC1X2 = (tf)1000;
	static const tf g_targets[] = { tf::cTFBC1_RGB, tf::cTFBC2_RGBA, tf::cTFBC3_RGBA, tf::cTFBC4_R, tf::cTFBC5_RG, tf::cTFBC7_RGBA, tf::cTFETC1_RGB, ETC1X2, tf::cTFETC2_RGB,
		tf::cTFETC2_RGBA, tf::cTFASTC_LDR_4x4_RGBA, tf::cTFETC2_EAC_R11, tf::cTFETC2_EAC_RG11 };

	static const char* tname(tf f) { return (f == ETC1X2) ? "ETC1_RGB_A" : fmt_name(f); }
	static uint32_t tbytes(tf f) { return (f == ETC1X2) ? 8 : basis_get_bytes_per_block_or_pixel(f); }

	// ---- Source rasters (1-4 components, tightly packed unless m_pitch says otherwise)
	struct raster
	{
		bytes m_pix;
		uint32_t m_w = 0, m_h = 0, m_comps = 4, m_pitch = 0;	// m_pitch 0: tight
		uint32_t pitch() const { return m_pitch ? m_pitch : m_w * m_comps; }
		const uint8_t* texel(uint32_t x, uint32_t y) const { return &m_pix[(size_t)y * pitch() + (size_t)x * m_comps]; }
	};

	// An RGBA image to N components by dropping channels: 1 = R (as gray), 2 = R, A, 3 = R, G, B, 4 = R, G, B, A.
	static raster to_raster(const basisu::image& img, uint32_t comps)
	{
		raster r;
		r.m_w = img.get_width();
		r.m_h = img.get_height();
		r.m_comps = comps;
		r.m_pix.resize((size_t)r.m_w * r.m_h * comps);
		static const uint8_t s_chans[5][4] = { { 0 }, { 0 }, { 0, 3 }, { 0, 1, 2 }, { 0, 1, 2, 3 } };
		size_t o = 0;
		for (uint32_t y = 0; y < r.m_h; y++)
			for (uint32_t x = 0; x < r.m_w; x++)
				for (uint32_t c = 0; c < comps; c++)
					r.m_pix[o++] = img(x, y)[s_chans[comps][c]];
		return r;
	}

	// The documented pipeline, written independently of the library: N components -> RGBA (gray: g,g,g,255; gray+alpha: g,g,g,a; RGB: r,g,b,255),
	// then out[i] = rgba[swizzle[i]] (swizzle 4 / 5: the constants 0 / 255).
	static basisu::image expand(const raster& r, const uint8_t* pSwizzle)
	{
		basisu::image img(r.m_w, r.m_h);
		for (uint32_t y = 0; y < r.m_h; y++)
			for (uint32_t x = 0; x < r.m_w; x++)
			{
				const uint8_t* p = r.texel(x, y);
				uint8_t rgba[6];
				rgba[4] = 0; rgba[5] = 255;
				switch (r.m_comps)
				{
				case 1: rgba[0] = rgba[1] = rgba[2] = p[0]; rgba[3] = 255; break;
				case 2: rgba[0] = rgba[1] = rgba[2] = p[0]; rgba[3] = p[1]; break;
				case 3: rgba[0] = p[0]; rgba[1] = p[1]; rgba[2] = p[2]; rgba[3] = 255; break;
				default: rgba[0] = p[0]; rgba[1] = p[1]; rgba[2] = p[2]; rgba[3] = p[3]; break;
				}
				img(x, y).set(rgba[pSwizzle[0]], rgba[pSwizzle[1]], rgba[pSwizzle[2]], rgba[pSwizzle[3]]);
			}
		return img;
	}

	static const uint8_t g_identity[4] = { 0, 1, 2, 3 };

	static basisu::image make_solid(uint32_t w, uint32_t h, const basisu::color_rgba& c)
	{
		basisu::image img(w, h);
		img.set_all(c);
		return img;
	}

	// ---- The block reference encoders
	static basist::block_format bf_of(tf f)
	{
		switch (f)
		{
		case tf::cTFBC1_RGB: return block_format::cBC1;
		case tf::cTFBC3_RGBA: return block_format::cBC3;
		case tf::cTFBC4_R: return block_format::cBC4;
		case tf::cTFBC5_RG: return block_format::cBC5;
		case tf::cTFBC7_RGBA: return block_format::cBC7;
		case tf::cTFETC2_RGB: return block_format::cETC2_RGB;
		case tf::cTFETC2_RGBA: return block_format::cETC2_RGBA;
		case tf::cTFETC2_EAC_R11: return block_format::cETC2_EAC_R11;
		case tf::cTFETC2_EAC_RG11: return block_format::cETC2_EAC_RG11;
		default: return block_format::cETC1;
		}
	}

	// One EAC block of channel ch at high or normal quality: the transcoder's EAC encoders are file-static, transcode_4x4_block() reaches them.
	static void eac_block(uint8_t* pDst, const color32* px, int ch, bool hq, pack_etc1_etc2_state& st)
	{
		transcode_4x4_block(block_format::cETC2_EAC_R11, 0, 0, pDst, pDst, px, 8, 1, 4, ch, -1, hq, false, true, 0, st, -1);
	}

	static void etc2_color(uint8_t* pDst, const color32* px, const rt_encode_params& p, pack_etc1_etc2_state& st)
	{
#if AT_HQ_ETC2
		if (p.m_full_etc2)
		{
			etc2f::pack_etc2(pDst, (const color_rgba*)px, st, p.m_etc2_high_quality);
			return;
		}
#else
		BASISU_NOTE_UNUSED(p);
#endif
		etc1f::pack_etc1(pDst, (const color_rgba*)px, st);
	}

	// Direct calls to the underlying encoders. pDst2: ETC1_RGB_A's A plane.
	static void ref_direct_block(tf f, const rt_encode_params& p, const color32* px, uint8_t* pDst, uint8_t* pDst2, pack_etc1_etc2_state& st)
	{
		switch (f)
		{
		case tf::cTFBC1_RGB: encode_bc1(pDst, (const uint8_t*)px, p.m_bc1_flags); break;
		case tf::cTFBC2_RGBA:
		{
			// Independent integer-division reference: round(a / 17.0) == (a + 8) / 17 for all a in 0..255.
			for (uint32_t i = 0; i < 8; i++)
			{
				const uint32_t a0 = ((uint32_t)px[i * 2 + 0].c[3] + 8u) / 17u;
				const uint32_t a1 = ((uint32_t)px[i * 2 + 1].c[3] + 8u) / 17u;
				pDst[i] = (uint8_t)(a0 | (a1 << 4));
			}
			encode_bc1(pDst + 8, (const uint8_t*)px, p.m_bc1_flags);
			break;
		}
		case tf::cTFBC3_RGBA: encode_bc4(pDst, &px[0].c[3], 4); encode_bc1(pDst + 8, (const uint8_t*)px, p.m_bc1_flags); break;
		case tf::cTFBC4_R: encode_bc4(pDst, &px[0].c[0], 4); break;
		case tf::cTFBC5_RG: encode_bc4(pDst, &px[0].c[0], 4); encode_bc4(pDst + 8, &px[0].c[1], 4); break;
		case tf::cTFBC7_RGBA: bc7f::fast_pack_bc7_auto_rgba(pDst, (const color_rgba*)px, p.m_bc7f_flags); break;
		case tf::cTFASTC_LDR_4x4_RGBA: bc7f::fast_pack_astc(pDst, (const color_rgba*)px, p.m_astc_bc7f_flags); break;
		case tf::cTFETC1_RGB: etc1f::pack_etc1(pDst, (const color_rgba*)px, st); break;
		case tf::cTFETC2_RGB: etc2_color(pDst, px, p, st); break;
		case tf::cTFETC2_RGBA: eac_block(pDst, px, 3, p.m_eac_high_quality, st); etc2_color(pDst + 8, px, p, st); break;
		case tf::cTFETC2_EAC_R11: eac_block(pDst, px, 0, p.m_eac_high_quality, st); break;
		case tf::cTFETC2_EAC_RG11: eac_block(pDst, px, 0, p.m_eac_high_quality, st); eac_block(pDst + 8, px, 1, p.m_eac_high_quality, st); break;
		default:
		{
			// ETC1X2
			etc1f::pack_etc1(pDst, (const color_rgba*)px, st);
			uint8_t a[16];
			for (uint32_t i = 0; i < 16; i++)
				a[i] = px[i].c[3];
			etc1f::pack_etc1_grayscale(pDst2, a, st);
			break;
		}
		}
	}

	// transcode_4x4_block() with high_quality = hq, for rt_encode_params with set_high_quality(hq): its documented settings are hard-coded here (BC7:
	// cPackBC7FlagDefaultPartiallyAnalytical or cPackBC7FlagDefault, ASTC: cPackBC7FlagDefault, full ETC2), not read from the params.
	static void ref_t4_block(tf f, bool hq, const color32* px, uint8_t* pDst, uint8_t* pDst2, pack_etc1_etc2_state& st)
	{
		if (f == tf::cTFASTC_LDR_4x4_RGBA)
		{
			bc7f::fast_pack_astc(pDst, (const color_rgba*)px, bc7f::cPackBC7FlagDefault);
			return;
		}
		if (f == tf::cTFBC2_RGBA)
		{
			rt_encode_params p;
			p.set_high_quality(hq);
			ref_direct_block(f, p, px, pDst, pDst2, st);
			return;
		}
		const bool two_chan = (f == tf::cTFBC5_RG) || (f == tf::cTFETC2_EAC_RG11);
		const uint32_t bpb = tbytes(f), bc7f_flags = hq ? bc7f::cPackBC7FlagDefaultPartiallyAnalytical : bc7f::cPackBC7FlagDefault;
		transcode_4x4_block(bf_of(f), 0, 0, pDst, pDst, px, bpb, 1, 4, two_chan ? 0 : -1, two_chan ? 1 : -1, hq, false, true, bc7f_flags, st, -1);
		if (f == ETC1X2)
			transcode_4x4_block(block_format::cETC1, 0, 0, pDst2, pDst2, px, 8, 1, 4, -1, -1, hq, true, true, bc7f_flags, st, -1);
	}

	// The reference encode of an already expanded/swizzled image, tight (out2: ETC1_RGB_A's A plane). t4: through transcode_4x4_block(hq).
	static void ref_encode(tf f, const rt_encode_params& p, const basisu::image& img, bool t4, bool hq, bytes& out, bytes& out2)
	{
		const uint32_t nbx = (img.get_width() + 3) / 4, nby = (img.get_height() + 3) / 4, bpb = tbytes(f);
		out.resize((size_t)nbx * nby * bpb);
		out2.resize((f == ETC1X2) ? out.size() : 0);
		pack_etc1_etc2_state st;
		color32 px[16];
		for (uint32_t by = 0; by < nby; by++)
			for (uint32_t bx = 0; bx < nbx; bx++)
			{
				img.extract_block_clamped((basisu::color_rgba*)px, bx * 4, by * 4, 4, 4);
				const size_t o = ((size_t)by * nbx + bx) * bpb;
				uint8_t* pDst2 = (f == ETC1X2) ? &out2[o] : nullptr;
				if (t4)
					ref_t4_block(f, hq, px, &out[o], pDst2, st);
				else
					ref_direct_block(f, p, px, &out[o], pDst2, st);
			}
	}

	// ---- Calling the API
	static uint32_t blocks_needed(uint32_t w, uint32_t h, uint32_t pitch)
	{
		const uint32_t nbx = (w + 3) / 4, nby = (h + 3) / 4;
		return (nby - 1) * (pitch ? pitch : nbx) + nbx;
	}

	struct enc_result
	{
		bool m_ok = false;
		bytes m_out, m_out2;	// payloads (ETC1X2: RGB, A)
	};

	// Encodes r to f into fresh guarded buffers of buf_blocks blocks (0: the needed size) prefilled with fill. Fails the case if a guard was written.
	static enc_result api_encode(const raster& r, tf f, const rt_encode_params& p, uint32_t dst_pitch = 0, uint8_t fill = 0xCD, uint32_t buf_blocks = 0)
	{
		enc_result res;
		const uint32_t bpb = tbytes(f);
		if (!buf_blocks)
			buf_blocks = blocks_needed(r.m_w, r.m_h, dst_pitch);
		guarded g1, g2;
		g1.init((size_t)buf_blocks * bpb, fill);
		g2.init((f == ETC1X2) ? (size_t)buf_blocks * bpb : 0, fill);
		if (f == ETC1X2)
			res.m_ok = basisu_rt_encode_image_etc1_rgb_a(r.m_pix.data(), r.m_w, r.m_h, r.m_comps, r.m_pitch, g1.data(), buf_blocks, g2.data(), buf_blocks, p, dst_pitch);
		else
			res.m_ok = basisu_rt_encode_image(r.m_pix.data(), r.m_w, r.m_h, r.m_comps, r.m_pitch, g1.data(), buf_blocks, f, p, dst_pitch);
		if ((!g1.guard_ok()) || (!g2.guard_ok()))
			case_fail("%s: rt_encode wrote past the end of its output buffer", tname(f));
		res.m_out = g1.payload();
		if (f == ETC1X2)
			res.m_out2 = g2.payload();
		return res;
	}

	// The ETC1 validity check (at_etc1valid.cpp) of every ETC1 output plane.
	static void etc1_check(const char* pWhat, tf f, const enc_result& e, uint32_t w, uint32_t h, uint32_t pitch = 0)
	{
		if ((f != tf::cTFETC1_RGB) && (f != ETC1X2))
			return;
		const etc1_ctx c = { pWhat, "basisu_rt_encode_image", "raster (rt_encode)", 0, -1, -1, -1 };
		expect_etc1_valid(c, tf::cTFETC1_RGB, e.m_out.data(), e.m_out.size(), w, h, pitch);
		if (f == ETC1X2)
			expect_etc1_valid(c, tf::cTFETC1_RGB, e.m_out2.data(), e.m_out2.size(), w, h, pitch);
	}

	static bool same_result(const enc_result& a, const bytes& b, const bytes& b2) { return (a.m_ok) && same(a.m_out, b) && same(a.m_out2, b2); }
	static bool same_result(const enc_result& a, const enc_result& b) { return (a.m_ok) && (b.m_ok) && same(a.m_out, b.m_out) && same(a.m_out2, b.m_out2); }

	// ETC1_RGB_A's planes == ETC1_RGB with the resolved swizzle s0,s1,s2,s3 and s3,s3,s3,s3.
	static void check_etc1x2_planes(const char* pWhat, const raster& r, const rt_encode_params& p, const enc_result& e)
	{
		const enc_result rgb = api_encode(r, tf::cTFETC1_RGB, p);
		uint8_t sw[4];
		rt_encode_resolve_swizzle(p, r.m_comps, tf::cTFETC1_RGB, sw);
		rt_encode_params pa = p;
		pa.m_swizzle[0] = pa.m_swizzle[1] = pa.m_swizzle[2] = pa.m_swizzle[3] = sw[3];
		const enc_result a = api_encode(r, tf::cTFETC1_RGB, pa);
		if ((!e.m_ok) || (!rgb.m_ok) || (!a.m_ok) || (!same(e.m_out, rgb.m_out)) || (!same(e.m_out2, a.m_out)))
			case_fail("%s c%u swizzle %u,%u,%u,%u: the planes differ from ETC1_RGB with s0,s1,s2,s3 / s3,s3,s3,s3", pWhat, r.m_comps, p.m_swizzle[0], p.m_swizzle[1],
				p.m_swizzle[2], p.m_swizzle[3]);
	}

	static rt_encode_params params_q(bool hq)
	{
		rt_encode_params p;
		p.set_high_quality(hq);
		return p;
	}

	// ---- Decoding and PSNR
	// The decoded texels of a tight w x h output (ETC1X2: plane 0 or 1).
	static basisu::image decode(tf f, const bytes& blocks, uint32_t w, uint32_t h)
	{
		const tf df = (f == ETC1X2) ? tf::cTFETC1_RGB : f;
		const basisu::texture_format tfmt = basis_get_basisu_texture_format(df);
		const uint32_t nbx = (w + 3) / 4, nby = (h + 3) / 4, bpb = tbytes(f);
		basisu::image img(nbx * 4, nby * 4);
		basisu::color_rgba px[16];
		for (uint32_t by = 0; by < nby; by++)
			for (uint32_t bx = 0; bx < nbx; bx++)
			{
				for (uint32_t i = 0; i < 16; i++)
					px[i].set(0, 0, 0, 255);
				if (!basisu::unpack_block(tfmt, &blocks[((size_t)by * nbx + bx) * bpb], px, false))
					case_fail("%s: unpack_block() failed on block (%u, %u)", tname(f), bx, by);
				img.set_block_clipped(px, bx * 4, by * 4, 4, 4);
			}
		img.crop(w, h);
		return img;
	}

	// The (source channel, decoded channel) pairs a target packs.
	static uint32_t packed_channels(tf f, uint32_t (*pairs)[2])
	{
		switch (f)
		{
		case tf::cTFBC4_R: case tf::cTFETC2_EAC_R11:
			pairs[0][0] = 0; pairs[0][1] = 0; return 1;
		case tf::cTFBC5_RG: case tf::cTFETC2_EAC_RG11:
			pairs[0][0] = 0; pairs[0][1] = 0; pairs[1][0] = 1; pairs[1][1] = 1; return 2;
		case tf::cTFBC1_RGB: case tf::cTFETC1_RGB: case tf::cTFETC2_RGB:
			for (uint32_t i = 0; i < 3; i++) { pairs[i][0] = i; pairs[i][1] = i; }
			return 3;
		default:
			for (uint32_t i = 0; i < 4; i++) { pairs[i][0] = i; pairs[i][1] = i; }
			return 4;	// ETC1X2: channel 3 is checked against plane 1's G
		}
	}

	static double psnr_of(tf f, const basisu::image& src, const enc_result& e)
	{
		const uint32_t w = src.get_width(), h = src.get_height();
		const basisu::image d = decode(f, e.m_out, w, h);
		basisu::image d2;
		if (f == ETC1X2)
			d2 = decode(f, e.m_out2, w, h);
		uint32_t pairs[4][2];
		const uint32_t n = packed_channels(f, pairs);
		double sse = 0;
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++)
				for (uint32_t c = 0; c < n; c++)
				{
					const int dv = ((f == ETC1X2) && (c == 3)) ? d2(x, y)[1] : d(x, y)[pairs[c][1]];
					const int e2 = (int)src(x, y)[pairs[c][0]] - dv;
					sse += (double)(e2 * e2);
				}
		if (sse == 0)
			return 99.0;
		return 10.0 * log10(255.0 * 255.0 * (double)w * h * n / sse);
	}

	// =====================================================================================================================================
	// rtenc/<image>/<target>/c<N>/ref
	// =====================================================================================================================================
	struct named_image
	{
		std::string m_name;
		basisu::image m_img;
	};

	static void check_ref(const named_image& ni, tf f, uint32_t comps)
	{
		if (!case_begin("rtenc/%s/%s/c%u/ref", ni.m_name.c_str(), tname(f), comps))
			return;
		const raster r = to_raster(ni.m_img, comps);
		uint8_t sw[4];
		rt_encode_resolve_swizzle(rt_encode_params(), comps, (f == ETC1X2) ? tf::cTFETC1_RGB : f, sw);
		const basisu::image img = expand(r, sw);
		for (uint32_t hq = 0; hq < 2; hq++)
		{
			const rt_encode_params p = params_q(hq != 0);
			const enc_result e = api_encode(r, f, p);
			bytes d1, d2, t1, t2;
			ref_encode(f, p, img, false, false, d1, d2);
			ref_encode(f, p, img, true, hq != 0, t1, t2);
			if (!e.m_ok)
				case_fail("%s: rt_encode failed", hq ? "hq" : "default");
			else
			{
				if (!same_result(e, d1, d2))
					case_fail("%s: the output differs from the direct encoder calls", hq ? "hq" : "default");
				if (!same_result(e, t1, t2))
					case_fail("%s: the output differs from transcode_4x4_block(high_quality = %u)", hq ? "hq" : "default", hq);
				etc1_check((ni.m_name + "/c" + std::to_string(comps)).c_str(), f, e, r.m_w, r.m_h);
			}
		}
		case_end();
	}

	// =====================================================================================================================================
	// rtenc/<image>/<target>/variants: the per encoder settings
	// =====================================================================================================================================
	static std::vector<std::pair<std::string, rt_encode_params>> variants_of(tf f)
	{
		std::vector<std::pair<std::string, rt_encode_params>> v;
		rt_encode_params p;
		switch (f)
		{
		case tf::cTFBC1_RGB: case tf::cTFBC2_RGBA: case tf::cTFBC3_RGBA:
			for (uint32_t fl : { 0u, (uint32_t)cEncodeBC1HighQuality, (uint32_t)cEncodeBC1HigherQuality, (uint32_t)(cEncodeBC1HighQuality | cEncodeBC1HigherQuality) })
			{
				p.clear();
				p.m_bc1_flags = fl;
				v.push_back(std::make_pair("bc1_flags " + std::to_string(fl), p));
			}
			break;
		case tf::cTFBC7_RGBA: case tf::cTFASTC_LDR_4x4_RGBA:
		{
			static const uint32_t s_presets[] = { bc7f::cPackBC7FlagDefaultFastest, bc7f::cPackBC7FlagDefaultFaster, bc7f::cPackBC7FlagDefaultFast, bc7f::cPackBC7FlagDefault,
				bc7f::cPackBC7FlagDefaultPartiallyAnalytical, bc7f::cPackBC7FlagDefault | bc7f::cPackBC7FlagDisableRGBDualPlane, 0 };
			for (uint32_t fl : s_presets)
			{
				p.clear();
				(f == tf::cTFBC7_RGBA ? p.m_bc7f_flags : p.m_astc_bc7f_flags) = fl;
				v.push_back(std::make_pair("bc7f flags " + std::to_string(fl), p));
			}
			break;
		}
		case tf::cTFETC2_RGB: case tf::cTFETC2_RGBA: case tf::cTFETC2_EAC_R11: case tf::cTFETC2_EAC_RG11:
			for (uint32_t k = 0; k < 8; k++)
			{
				p.clear();
				p.m_etc2_high_quality = (k & 1) != 0;
				p.m_eac_high_quality = (k & 2) != 0;
				p.m_full_etc2 = (k & 4) == 0;
				v.push_back(std::make_pair(std::string("etc2_hq ") + ((k & 1) ? "1" : "0") + " eac_hq " + ((k & 2) ? "1" : "0") + " full_etc2 " + ((k & 4) ? "0" : "1"), p));
			}
			break;
		default:
			// etc1f and the BC4 encoder have no setting; the rest of the params must not change them.
			p.clear();
			v.push_back(std::make_pair("defaults", p));
			p.set_high_quality(true);
			p.m_full_etc2 = false;
			p.m_astc_bc7f_flags = 0;
			p.m_bc1_flags = cEncodeBC1HigherQuality;
			v.push_back(std::make_pair("hq, other settings changed", p));
			break;
		}
		return v;
	}

	static void check_variants(const named_image& ni, tf f)
	{
		if (!case_begin("rtenc/%s/%s/variants", ni.m_name.c_str(), tname(f)))
			return;
		const raster r = to_raster(ni.m_img, 4);
		const basisu::image img = expand(r, g_identity);
		for (const auto& v : variants_of(f))
		{
			const enc_result e = api_encode(r, f, v.second);
			bytes d1, d2;
			ref_encode(f, v.second, img, false, false, d1, d2);
			if (!e.m_ok)
			{
				case_fail("%s: rt_encode failed", v.first.c_str());
				continue;
			}
			if (!same_result(e, d1, d2))
				case_fail("%s: the output differs from the direct encoder calls", v.first.c_str());
			if ((f != tf::cTFETC2_RGB) && (f != tf::cTFETC2_RGBA))
				continue;
			// ETC2 RGB (and ETC2 RGBA's color half) is ETC1 RGB output without etc2f or with m_full_etc2 false; with etc2f, this image gets some
			// ETC2-only blocks (so the identity can't hold by accident).
			const enc_result e1 = api_encode(r, tf::cTFETC1_RGB, v.second);
			bytes color(e1.m_out.size());
			for (size_t i = 0; (i + 8 <= color.size()) && (e.m_out.size() == color.size() * ((f == tf::cTFETC2_RGBA) ? 2 : 1)); i += 8)
				memcpy(&color[i], &e.m_out[(f == tf::cTFETC2_RGBA) ? (i * 2 + 8) : i], 8);
			const bool etc1_out = (!AT_HQ_ETC2) || (!v.second.m_full_etc2);
			if (same(color, e1.m_out) != etc1_out)
				case_fail("%s: the ETC2 color blocks %s ETC1_RGB's output", v.first.c_str(), etc1_out ? "differ from" : "equal");
		}
		case_end();
	}

	// =====================================================================================================================================
	// rtenc/<image>/<target>/psnr: natural images
	// =====================================================================================================================================
	struct psnr_floor { const char* m_pImage; tf m_fmt; float m_def, m_hq; };

	// The floors: measured (gcc 13 Release x64; the comments: default / high quality, in dB) minus 1.0 dB, rounded down to 0.1 dB.
	static const psnr_floor g_psnr_floors[] =
	{
		{ "kodim23_crop", tf::cTFBC1_RGB, 40.3f, 40.4f },	// 41.33 / 41.44
		{ "kodim23_crop", tf::cTFBC2_RGBA, 41.6f, 41.7f },	// 42.65 / 42.78
		{ "kodim23_crop", tf::cTFBC3_RGBA, 41.5f, 41.6f },	// 42.58 / 42.68
		{ "kodim23_crop", tf::cTFBC4_R, 51.0f, 51.0f },	// 52.07 / 52.07
		{ "kodim23_crop", tf::cTFBC5_RG, 51.1f, 51.1f },	// 52.17 / 52.17
		{ "kodim23_crop", tf::cTFBC7_RGBA, 47.7f, 48.0f },	// 48.77 / 49.08
		{ "kodim23_crop", tf::cTFETC1_RGB, 38.6f, 38.6f },	// 39.65 / 39.65
		{ "kodim23_crop", ETC1X2, 39.9f, 39.9f },	// 40.90 / 40.90
		{ "kodim23_crop", tf::cTFETC2_RGB, 39.9f, 40.7f },	// 40.98 / 41.70
		{ "kodim23_crop", tf::cTFETC2_RGBA, 41.2f, 41.9f },	// 42.23 / 42.95
		{ "kodim23_crop", tf::cTFASTC_LDR_4x4_RGBA, 46.2f, 46.2f },	// 47.22 / 47.22
		{ "kodim23_crop", tf::cTFETC2_EAC_R11, 50.3f, 51.1f },	// 51.36 / 52.14
		{ "kodim23_crop", tf::cTFETC2_EAC_RG11, 50.1f, 50.8f },	// 51.12 / 51.84
		{ "bicycle_alpha_crop", tf::cTFBC1_RGB, 44.3f, 44.4f },	// 45.33 / 45.42
		{ "bicycle_alpha_crop", tf::cTFBC2_RGBA, 44.9f, 45.0f },	// 45.94 / 46.02
		{ "bicycle_alpha_crop", tf::cTFBC3_RGBA, 43.8f, 43.8f },	// 44.82 / 44.89
		{ "bicycle_alpha_crop", tf::cTFBC4_R, 46.9f, 46.9f },	// 47.96 / 47.96
		{ "bicycle_alpha_crop", tf::cTFBC5_RG, 50.4f, 50.4f },	// 51.42 / 51.42
		{ "bicycle_alpha_crop", tf::cTFBC7_RGBA, 44.3f, 45.0f },	// 45.37 / 46.00
		{ "bicycle_alpha_crop", tf::cTFETC1_RGB, 36.7f, 36.7f },	// 37.78 / 37.78
		{ "bicycle_alpha_crop", ETC1X2, 36.0f, 36.0f },	// 37.08 / 37.08
		{ "bicycle_alpha_crop", tf::cTFETC2_RGB, 40.3f, 41.0f },	// 41.32 / 42.05
		{ "bicycle_alpha_crop", tf::cTFETC2_RGBA, 40.8f, 41.7f },	// 41.89 / 42.74
		{ "bicycle_alpha_crop", tf::cTFASTC_LDR_4x4_RGBA, 38.0f, 38.0f },	// 39.07 / 39.07
		{ "bicycle_alpha_crop", tf::cTFETC2_EAC_R11, 51.5f, 53.5f },	// 52.57 / 54.58
		{ "bicycle_alpha_crop", tf::cTFETC2_EAC_RG11, 51.5f, 53.5f },	// 52.57 / 54.58
		{ "kodim01", tf::cTFBC1_RGB, 32.6f, 32.9f },	// 33.66 / 33.93
		{ "kodim01", tf::cTFBC2_RGBA, 33.9f, 34.2f },	// 34.93 / 35.20
		{ "kodim01", tf::cTFBC3_RGBA, 33.9f, 34.1f },	// 34.91 / 35.18
		{ "kodim01", tf::cTFBC4_R, 39.2f, 39.2f },	// 40.26 / 40.26
		{ "kodim01", tf::cTFBC5_RG, 39.1f, 39.1f },	// 40.15 / 40.15
		{ "kodim01", tf::cTFBC7_RGBA, 43.7f, 43.8f },	// 44.75 / 44.89
		{ "kodim01", tf::cTFETC1_RGB, 32.4f, 32.4f },	// 33.47 / 33.47
		{ "kodim01", ETC1X2, 33.7f, 33.7f },	// 34.72 / 34.72
		{ "kodim01", tf::cTFETC2_RGB, 32.8f, 32.9f },	// 33.82 / 33.90
		{ "kodim01", tf::cTFETC2_RGBA, 34.0f, 34.1f },	// 35.07 / 35.15
		{ "kodim01", tf::cTFASTC_LDR_4x4_RGBA, 42.2f, 42.2f },	// 43.25 / 43.25
		{ "kodim01", tf::cTFETC2_EAC_R11, 39.4f, 40.4f },	// 40.44 / 41.45
		{ "kodim01", tf::cTFETC2_EAC_RG11, 39.2f, 40.2f },	// 40.22 / 41.24
		{ "kodim03", tf::cTFBC1_RGB, 37.4f, 37.6f },	// 38.44 / 38.62
		{ "kodim03", tf::cTFBC2_RGBA, 38.7f, 38.9f },	// 39.73 / 39.92
		{ "kodim03", tf::cTFBC3_RGBA, 38.6f, 38.8f },	// 39.69 / 39.87
		{ "kodim03", tf::cTFBC4_R, 45.6f, 45.6f },	// 46.65 / 46.65
		{ "kodim03", tf::cTFBC5_RG, 45.9f, 45.9f },	// 46.99 / 46.99
		{ "kodim03", tf::cTFBC7_RGBA, 46.1f, 46.6f },	// 47.12 / 47.60
		{ "kodim03", tf::cTFETC1_RGB, 35.9f, 35.9f },	// 36.90 / 36.90
		{ "kodim03", ETC1X2, 37.1f, 37.1f },	// 38.15 / 38.15
		{ "kodim03", tf::cTFETC2_RGB, 36.5f, 36.9f },	// 37.56 / 37.92
		{ "kodim03", tf::cTFETC2_RGBA, 37.8f, 38.1f },	// 38.81 / 39.17
		{ "kodim03", tf::cTFASTC_LDR_4x4_RGBA, 44.5f, 44.5f },	// 45.53 / 45.53
		{ "kodim03", tf::cTFETC2_EAC_R11, 45.4f, 46.6f },	// 46.40 / 47.61
		{ "kodim03", tf::cTFETC2_EAC_RG11, 45.4f, 46.6f },	// 46.49 / 47.64
		{ "kodim08", tf::cTFBC1_RGB, 30.9f, 31.1f },	// 31.90 / 32.17
		{ "kodim08", tf::cTFBC2_RGBA, 32.1f, 32.4f },	// 33.16 / 33.44
		{ "kodim08", tf::cTFBC3_RGBA, 32.1f, 32.4f },	// 33.15 / 33.42
		{ "kodim08", tf::cTFBC4_R, 37.1f, 37.1f },	// 38.15 / 38.15
		{ "kodim08", tf::cTFBC5_RG, 37.2f, 37.2f },	// 38.27 / 38.27
		{ "kodim08", tf::cTFBC7_RGBA, 41.1f, 41.3f },	// 42.10 / 42.31
		{ "kodim08", tf::cTFETC1_RGB, 30.7f, 30.7f },	// 31.72 / 31.72
		{ "kodim08", ETC1X2, 31.9f, 31.9f },	// 32.97 / 32.97
		{ "kodim08", tf::cTFETC2_RGB, 31.0f, 31.1f },	// 32.03 / 32.19
		{ "kodim08", tf::cTFETC2_RGBA, 32.2f, 32.4f },	// 33.28 / 33.44
		{ "kodim08", tf::cTFASTC_LDR_4x4_RGBA, 39.3f, 39.3f },	// 40.37 / 40.37
		{ "kodim08", tf::cTFETC2_EAC_R11, 37.5f, 38.7f },	// 38.54 / 39.72
		{ "kodim08", tf::cTFETC2_EAC_RG11, 37.4f, 38.6f },	// 38.48 / 39.65
		{ "kodim18", tf::cTFBC1_RGB, 33.1f, 33.3f },	// 34.12 / 34.35
		{ "kodim18", tf::cTFBC2_RGBA, 34.3f, 34.6f },	// 35.39 / 35.63
		{ "kodim18", tf::cTFBC3_RGBA, 34.3f, 34.6f },	// 35.36 / 35.60
		{ "kodim18", tf::cTFBC4_R, 40.3f, 40.3f },	// 41.31 / 41.31
		{ "kodim18", tf::cTFBC5_RG, 40.3f, 40.3f },	// 41.33 / 41.33
		{ "kodim18", tf::cTFBC7_RGBA, 41.4f, 41.7f },	// 42.41 / 42.74
		{ "kodim18", tf::cTFETC1_RGB, 32.6f, 32.6f },	// 33.60 / 33.60
		{ "kodim18", ETC1X2, 33.8f, 33.8f },	// 34.85 / 34.85
		{ "kodim18", tf::cTFETC2_RGB, 32.7f, 32.8f },	// 33.74 / 33.86
		{ "kodim18", tf::cTFETC2_RGBA, 33.9f, 34.1f },	// 34.99 / 35.11
		{ "kodim18", tf::cTFASTC_LDR_4x4_RGBA, 39.7f, 39.7f },	// 40.78 / 40.78
		{ "kodim18", tf::cTFETC2_EAC_R11, 40.3f, 41.1f },	// 41.31 / 42.19
		{ "kodim18", tf::cTFETC2_EAC_RG11, 40.3f, 41.1f },	// 41.30 / 42.17
		{ "kodim23", tf::cTFBC1_RGB, 37.3f, 37.4f },	// 38.30 / 38.49
		{ "kodim23", tf::cTFBC2_RGBA, 38.6f, 38.7f },	// 39.60 / 39.78
		{ "kodim23", tf::cTFBC3_RGBA, 38.5f, 38.7f },	// 39.55 / 39.74
		{ "kodim23", tf::cTFBC4_R, 45.4f, 45.4f },	// 46.48 / 46.48
		{ "kodim23", tf::cTFBC5_RG, 45.7f, 45.7f },	// 46.70 / 46.70
		{ "kodim23", tf::cTFBC7_RGBA, 45.3f, 45.8f },	// 46.37 / 46.81
		{ "kodim23", tf::cTFETC1_RGB, 35.4f, 35.4f },	// 36.45 / 36.45
		{ "kodim23", ETC1X2, 36.7f, 36.7f },	// 37.70 / 37.70
		{ "kodim23", tf::cTFETC2_RGB, 36.4f, 36.8f },	// 37.45 / 37.85
		{ "kodim23", tf::cTFETC2_RGBA, 37.7f, 38.1f },	// 38.70 / 39.10
		{ "kodim23", tf::cTFASTC_LDR_4x4_RGBA, 43.9f, 43.9f },	// 44.93 / 44.93
		{ "kodim23", tf::cTFETC2_EAC_R11, 45.3f, 46.3f },	// 46.35 / 47.31
		{ "kodim23", tf::cTFETC2_EAC_RG11, 45.2f, 46.2f },	// 46.29 / 47.25
		{ "bicycle_alpha", tf::cTFBC1_RGB, 42.6f, 42.7f },	// 43.66 / 43.71
		{ "bicycle_alpha", tf::cTFBC2_RGBA, 43.2f, 43.2f },	// 44.20 / 44.24
		{ "bicycle_alpha", tf::cTFBC3_RGBA, 42.0f, 42.0f },	// 43.02 / 43.06
		{ "bicycle_alpha", tf::cTFBC4_R, 45.1f, 45.1f },	// 46.11 / 46.11
		{ "bicycle_alpha", tf::cTFBC5_RG, 48.4f, 48.4f },	// 49.42 / 49.42
		{ "bicycle_alpha", tf::cTFBC7_RGBA, 42.4f, 43.0f },	// 43.47 / 44.07
		{ "bicycle_alpha", tf::cTFETC1_RGB, 35.0f, 35.0f },	// 36.00 / 36.00
		{ "bicycle_alpha", ETC1X2, 34.1f, 34.1f },	// 35.15 / 35.15
		{ "bicycle_alpha", tf::cTFETC2_RGB, 38.2f, 38.9f },	// 39.21 / 39.94
		{ "bicycle_alpha", tf::cTFETC2_RGBA, 38.7f, 39.6f },	// 39.79 / 40.63
		{ "bicycle_alpha", tf::cTFASTC_LDR_4x4_RGBA, 36.2f, 36.2f },	// 37.21 / 37.21
		{ "bicycle_alpha", tf::cTFETC2_EAC_R11, 49.6f, 51.6f },	// 50.60 / 52.60
		{ "bicycle_alpha", tf::cTFETC2_EAC_RG11, 49.6f, 51.6f },	// 50.60 / 52.60
		{ "alpha0", tf::cTFBC1_RGB, 69.4f, 69.4f },	// 70.45 / 70.45
		{ "alpha0", tf::cTFBC2_RGBA, 39.5f, 39.5f },	// 40.58 / 40.58
		{ "alpha0", tf::cTFBC3_RGBA, 68.7f, 68.7f },	// 69.78 / 69.78
		{ "alpha0", tf::cTFBC4_R, 98.0f, 98.0f },	// 99.00 / 99.00
		{ "alpha0", tf::cTFBC5_RG, 98.0f, 98.0f },	// 99.00 / 99.00
		{ "alpha0", tf::cTFBC7_RGBA, 69.4f, 69.9f },	// 70.43 / 70.98
		{ "alpha0", tf::cTFETC1_RGB, 67.6f, 67.6f },	// 68.69 / 68.69
		{ "alpha0", ETC1X2, 46.0f, 46.0f },	// 47.03 / 47.03
		{ "alpha0", tf::cTFETC2_RGB, 67.6f, 67.6f },	// 68.69 / 68.69
		{ "alpha0", tf::cTFETC2_RGBA, 61.3f, 68.3f },	// 62.39 / 69.34
		{ "alpha0", tf::cTFASTC_LDR_4x4_RGBA, 56.1f, 56.1f },	// 57.10 / 57.10
		{ "alpha0", tf::cTFETC2_EAC_R11, 67.6f, 67.6f },	// 68.69 / 68.69
		{ "alpha0", tf::cTFETC2_EAC_RG11, 67.6f, 67.6f },	// 68.69 / 68.69
	};

	static void check_psnr(const named_image& ni, tf f)
	{
		if (!case_begin("rtenc/%s/%s/psnr", ni.m_name.c_str(), tname(f)))
			return;
		const raster r = to_raster(ni.m_img, 4);
		const psnr_floor* pFloor = nullptr;
		// Without etc2f, ETC2 RGB and ETC2 RGBA's color are ETC1 blocks (the variants cases check it): ETC1_RGB's floor, and for ETC2 RGBA (EAC alpha)
		// ETC1_RGB_A's (whose alpha is an ETC1 gray block, never better than EAC).
		const tf floor_fmt = AT_HQ_ETC2 ? f : ((f == tf::cTFETC2_RGB) ? tf::cTFETC1_RGB : ((f == tf::cTFETC2_RGBA) ? ETC1X2 : f));
		for (const psnr_floor& pf : g_psnr_floors)
			if ((ni.m_name == pf.m_pImage) && (pf.m_fmt == floor_fmt))
				pFloor = &pf;
		double q[2] = { 0, 0 };
		for (uint32_t hq = 0; hq < 2; hq++)
		{
			const enc_result e = api_encode(r, f, params_q(hq != 0));
			if (!e.m_ok)
			{
				case_fail("%s: rt_encode failed", hq ? "hq" : "default");
				continue;
			}
			etc1_check(ni.m_name.c_str(), f, e, r.m_w, r.m_h);
			q[hq] = psnr_of(f, ni.m_img, e);
		}
		vlog("RTENC_PSNR %s %s default %.2f hq %.2f\n", ni.m_name.c_str(), tname(f), q[0], q[1]);
		if (!pFloor)
			case_fail("no PSNR floor for this image and target");
		else
		{
			if (q[0] < pFloor->m_def)
				case_fail("default PSNR %.2f dB is below the floor %.1f dB", q[0], pFloor->m_def);
			if (q[1] < pFloor->m_hq)
				case_fail("high quality PSNR %.2f dB is below the floor %.1f dB", q[1], pFloor->m_hq);
		}
		// High quality is never worse (except ASTC, whose flags set_high_quality() doesn't change: identical).
		if (q[1] + 0.005 < q[0])
			case_fail("high quality PSNR %.2f dB is below the default's %.2f dB", q[1], q[0]);
		case_end();
	}

	// =====================================================================================================================================
	// rtenc/swizzle/...
	// =====================================================================================================================================
	static void check_swizzles(const basisu::image& src)
	{
		// (a) every swizzle == the identity on a pre-swizzled RGBA image (c4); ETC1_RGB_A's planes too.
		for (tf f : g_targets)
		{
			if (!case_begin("rtenc/swizzle/all/%s", tname(f)))
				continue;
			const raster r = to_raster(src, 4);
			for (uint32_t s = 0; (s < 256) && (!case_failed()); s++)
			{
				rt_encode_params p;
				for (uint32_t i = 0; i < 4; i++)
					p.m_swizzle[i] = (uint8_t)((s >> (i * 2)) & 3);
				const enc_result e = api_encode(r, f, p);
				const raster pre = to_raster(expand(r, p.m_swizzle), 4);
				const enc_result e_id = api_encode(pre, f, rt_encode_params());
				if (!same_result(e, e_id))
					case_fail("swizzle %u,%u,%u,%u: differs from the identity swizzle on the pre-swizzled image", p.m_swizzle[0], p.m_swizzle[1], p.m_swizzle[2], p.m_swizzle[3]);
				if (f == ETC1X2)
					check_etc1x2_planes("all", r, p, e);	// (c)
			}
			// BC5 / EAC RG11: explicitly check default (R, G) for c3/c4, default (R, A) for c2 gray+alpha,
			// explicit identity {0,1,2,3} / single-slot identity overrides on c2, and (R, A) via {0,3,2,3}/{0,3,2,1}/partial-default.
			if ((f == tf::cTFBC5_RG) || (f == tf::cTFETC2_EAC_RG11))
			{
				const tf single = (f == tf::cTFBC5_RG) ? tf::cTFBC4_R : tf::cTFETC2_EAC_R11;
				rt_encode_params pg, pa, pra_raba, pra_rabg, p_id, p_partial_ra;
				pg.m_swizzle[0] = 1; pg.m_swizzle[1] = 1; pg.m_swizzle[2] = 1; pg.m_swizzle[3] = 1;
				pa.m_swizzle[0] = 3; pa.m_swizzle[1] = 3; pa.m_swizzle[2] = 3; pa.m_swizzle[3] = 3;
				pra_raba.m_swizzle[0] = 0; pra_raba.m_swizzle[1] = 3; pra_raba.m_swizzle[2] = 2; pra_raba.m_swizzle[3] = 3;
				pra_rabg.m_swizzle[0] = 0; pra_rabg.m_swizzle[1] = 3; pra_rabg.m_swizzle[2] = 2; pra_rabg.m_swizzle[3] = 1;
				p_id.m_swizzle[0] = 0; p_id.m_swizzle[1] = 1; p_id.m_swizzle[2] = 2; p_id.m_swizzle[3] = 3;
				p_partial_ra.m_swizzle[1] = 3;	// only slot 1 set; 0,2,3 stay cRTSwizzleDefault -> resolves to {0,3,2,3}
				const raster r2 = to_raster(src, 2);
				const enc_result def = api_encode(r, f, rt_encode_params());
				const enc_result def_c3 = api_encode(to_raster(src, 3), f, rt_encode_params());
				const enc_result def_c2 = api_encode(r2, f, rt_encode_params());
				const enc_result id_c2 = api_encode(r2, f, p_id);
				const enc_result ra1 = api_encode(r, f, pra_raba), ra2 = api_encode(r, f, pra_rabg);
				const enc_result ra_partial = api_encode(r, f, p_partial_ra);
				const enc_result ra_c2 = api_encode(r2, f, pra_raba);
				const enc_result sr = api_encode(r, single, rt_encode_params()), sg = api_encode(r, single, pg), sa = api_encode(r, single, pa);
				auto split_match = [](const enc_result& two, const enc_result& c0, const enc_result& c1) -> bool
				{
					if ((!two.m_ok) || (!c0.m_ok) || (!c1.m_ok) || (two.m_out.size() != c0.m_out.size() * 2) || (c0.m_out.size() != c1.m_out.size()))
						return false;
					for (size_t i = 0; i < c0.m_out.size(); i += 8)
						if (memcmp(&two.m_out[i * 2], &c0.m_out[i], 8) || memcmp(&two.m_out[i * 2 + 8], &c1.m_out[i], 8))
							return false;
					return true;
				};
				if ((!split_match(def, sr, sg)) || (!same_result(def, def_c3)))
					case_fail("default (R, G) packing differs from single-channel R, G or c3 default");
				if ((!split_match(ra1, sr, sa)) || (!same_result(ra1, ra2)) || (!same_result(ra1, ra_c2)) || (!same_result(ra1, ra_partial)))
					case_fail("(R, A) swizzle {0,3,2,3} / {0,3,2,1} / partial-default (incl. c2) differs from single-channel R, A");
				if (same_result(def, ra1))
					case_fail("default (R, G) unexpectedly equals (R, A) swizzle on distinct channels");
				if ((!split_match(def_c2, sr, sa)) || (!same_result(def_c2, ra_c2)))
					case_fail("c2 default (gray, alpha) packing differs from single-channel R, A or explicit {0,3,2,3}");
				if ((!split_match(id_c2, sr, sr)) || same_result(def_c2, id_c2))
					case_fail("c2 explicit identity {0,1,2,3} failed to pack (gray, gray) or unexpectedly matched c2 default");
				// Setting any single slot i to its own identity i makes the swizzle explicit on c2 -> (gray, gray), not (gray, alpha).
				for (uint32_t slot = 0; slot < 4; slot++)
				{
					rt_encode_params ps;
					ps.m_swizzle[slot] = (uint8_t)slot;
					const enc_result es = api_encode(r2, f, ps);
					if (!same_result(es, id_c2))
						case_fail("c2 single-slot identity m_swizzle[%u]=%u did not match explicit identity", slot, slot);
				}
			}
			// ETC1_RGB_A with the constants (4 = 0, 5 = 255) in A and in RGB: == the pre-swizzled image, the planes rule, and a constant A plane
			// equals plain ETC1 RGB of a solid image of that value.
			if (f == ETC1X2)
			{
				static const uint8_t s_const[3][4] = { { 0, 1, 2, 5 }, { 0, 1, 2, 4 }, { 4, 1, 5, 3 } };
				for (const uint8_t* pS : s_const)
				{
					rt_encode_params p;
					memcpy(p.m_swizzle, pS, 4);
					const enc_result e = api_encode(r, f, p);
					const enc_result e_id = api_encode(to_raster(expand(r, pS), 4), f, rt_encode_params());
					if (!same_result(e, e_id))
						case_fail("swizzle %u,%u,%u,%u: differs from the identity swizzle on the pre-swizzled image", pS[0], pS[1], pS[2], pS[3]);
					check_etc1x2_planes("const", r, p, e);
					if (pS[3] >= 4)
					{
						const uint8_t solid[4] = { pS[3], pS[3], pS[3], pS[3] };
						const enc_result s = api_encode(to_raster(expand(r, solid), 4), tf::cTFETC1_RGB, rt_encode_params());
						if ((!e.m_ok) || (!s.m_ok) || (!same(e.m_out2, s.m_out)))
							case_fail("swizzle %u,%u,%u,%u: the A plane differs from ETC1_RGB of a solid %u image", pS[0], pS[1], pS[2], pS[3], (pS[3] == 5) ? 255u : 0u);
					}
				}
			}
			case_end();
		}

		// (b) 1-3 components (and 4, for the constant swizzles) == the RGBA image of their expansion (identity swizzle), and a few swizzles too,
		// including the constants 4 = 0 and 5 = 255.
		for (tf f : g_targets)
		{
			if (!case_begin("rtenc/swizzle/expand/%s", tname(f)))
				continue;
			for (uint32_t comps = 1; comps <= 4; comps++)
			{
				const raster r = to_raster(src, comps);
				static const uint8_t s_swz[6][4] = { { 0, 1, 2, 3 }, { 3, 2, 1, 0 }, { 2, 3, 3, 1 }, { 0, 1, 2, 5 }, { 4, 1, 5, 3 }, { 5, 5, 5, 4 } };
				for (const uint8_t* pS : s_swz)
				{
					rt_encode_params p;
					memcpy(p.m_swizzle, pS, 4);
					const enc_result e = api_encode(r, f, p);
					const raster r4 = to_raster(expand(r, pS), 4);
					const enc_result e4 = api_encode(r4, f, rt_encode_params());
					if (!same_result(e, e4))
						case_fail("c%u swizzle %u,%u,%u,%u: differs from the RGBA image of its expansion", comps, pS[0], pS[1], pS[2], pS[3]);
					if (f == ETC1X2)
						check_etc1x2_planes("expand", r, p, e);
				}
				// Default swizzle (all cRTSwizzleDefault) across comps 1..4 == RGBA expansion with rt_encode_resolve_swizzle().
				{
					rt_encode_params p_def;
					uint8_t sw[4];
					rt_encode_resolve_swizzle(p_def, comps, (f == ETC1X2) ? tf::cTFETC1_RGB : f, sw);
					const enc_result e_def = api_encode(r, f, p_def);
					const raster r4 = to_raster(expand(r, sw), 4);
					const enc_result e4 = api_encode(r4, f, rt_encode_params());
					if (!same_result(e_def, e4))
						case_fail("c%u default swizzle: differs from the RGBA image of its resolved expansion (%u,%u,%u,%u)", comps, sw[0], sw[1], sw[2], sw[3]);
					if (f == ETC1X2)
						check_etc1x2_planes("expand_default", r, p_def, e_def);
				}
			}
			case_end();
		}

		// (c) Direct unit tests of rt_encode_resolve_swizzle() across num_comps 1..4 x representative formats,
		// plus end-to-end verification across all-default, explicit identity, single-slot identity, constants 4/5,
		// invalid 6..0xFE preservation, and in-place aliasing.
		if (case_begin("rtenc/swizzle/resolve"))
		{
			static const tf s_fmts[] = { tf::cTFBC5_RG, tf::cTFETC2_EAC_RG11, tf::cTFBC1_RGB, tf::cTFBC4_R, tf::cTFETC2_EAC_R11, tf::cTFBC7_RGBA, tf::cTFETC2_RGBA };
			for (tf f : s_fmts)
			{
				const bool is_rg = (f == tf::cTFBC5_RG) || (f == tf::cTFETC2_EAC_RG11);
				for (uint32_t comps = 1; comps <= 4; comps++)
				{
					// 1. All default
					rt_encode_params p_def;
					uint8_t out[4] = { 99, 99, 99, 99 };
					rt_encode_resolve_swizzle(p_def, comps, f, out);
					const uint8_t exp_def[4] = { 0, (uint8_t)((is_rg && (comps == 2)) ? 3 : 1), 2, 3 };
					if (memcmp(out, exp_def, 4) != 0)
						case_fail("%s c%u all-default resolved to {%u,%u,%u,%u}, expected {%u,%u,%u,%u}", tname(f), comps, out[0], out[1], out[2], out[3], exp_def[0], exp_def[1], exp_def[2], exp_def[3]);

					// 2. Explicit identity {0,1,2,3}
					rt_encode_params p_id;
					p_id.m_swizzle[0] = 0; p_id.m_swizzle[1] = 1; p_id.m_swizzle[2] = 2; p_id.m_swizzle[3] = 3;
					rt_encode_resolve_swizzle(p_id, comps, f, out);
					if (memcmp(out, g_identity, 4) != 0)
						case_fail("%s c%u explicit identity resolved to {%u,%u,%u,%u}", tname(f), comps, out[0], out[1], out[2], out[3]);

					// 3. Single-slot explicit identity on each slot 0..3
					for (uint32_t slot = 0; slot < 4; slot++)
					{
						rt_encode_params ps;
						ps.m_swizzle[slot] = (uint8_t)slot;
						rt_encode_resolve_swizzle(ps, comps, f, out);
						if (memcmp(out, g_identity, 4) != 0)
							case_fail("%s c%u single-slot %u identity resolved to {%u,%u,%u,%u}", tname(f), comps, slot, out[0], out[1], out[2], out[3]);
					}

					// 4. Single-slot non-identity (slot 1 = 3)
					{
						rt_encode_params ps;
						ps.m_swizzle[1] = 3;
						rt_encode_resolve_swizzle(ps, comps, f, out);
						const uint8_t exp_ra[4] = { 0, 3, 2, 3 };
						if (memcmp(out, exp_ra, 4) != 0)
							case_fail("%s c%u slot1=3 resolved to {%u,%u,%u,%u}", tname(f), comps, out[0], out[1], out[2], out[3]);
					}

					// 5. Constants 4/5 mixed with cRTSwizzleDefault
					{
						rt_encode_params pc;
						pc.m_swizzle[0] = 4; pc.m_swizzle[2] = 5;
						rt_encode_resolve_swizzle(pc, comps, f, out);
						const uint8_t exp_c[4] = { 4, 1, 5, 3 };
						if (memcmp(out, exp_c, 4) != 0)
							case_fail("%s c%u constants 4/5 resolved to {%u,%u,%u,%u}", tname(f), comps, out[0], out[1], out[2], out[3]);
					}

					// 6. Invalid values 6..0xFE preserved unchanged
					{
						rt_encode_params pi;
						pi.m_swizzle[1] = 6; pi.m_swizzle[2] = 0xFE;
						rt_encode_resolve_swizzle(pi, comps, f, out);
						const uint8_t exp_i[4] = { 0, 6, 0xFE, 3 };
						if (memcmp(out, exp_i, 4) != 0)
							case_fail("%s c%u invalid 6/0xFE resolved to {%u,%u,%u,%u}", tname(f), comps, out[0], out[1], out[2], out[3]);
					}

					// 7. In-place aliasing (out == p.m_swizzle)
					{
						rt_encode_params pa;
						rt_encode_resolve_swizzle(pa, comps, f, pa.m_swizzle);
						if (memcmp(pa.m_swizzle, exp_def, 4) != 0)
							case_fail("%s c%u in-place all-default resolved to {%u,%u,%u,%u}", tname(f), comps, pa.m_swizzle[0], pa.m_swizzle[1], pa.m_swizzle[2], pa.m_swizzle[3]);

						rt_encode_params pb;
						pb.m_swizzle[1] = 2; pb.m_swizzle[3] = 0;
						rt_encode_resolve_swizzle(pb, comps, f, pb.m_swizzle);
						const uint8_t exp_b[4] = { 0, 2, 2, 0 };
						if (memcmp(pb.m_swizzle, exp_b, 4) != 0)
							case_fail("%s c%u in-place partial resolved to {%u,%u,%u,%u}", tname(f), comps, pb.m_swizzle[0], pb.m_swizzle[1], pb.m_swizzle[2], pb.m_swizzle[3]);
					}

					// 8. End-to-end C++ encode matches explicit resolved swizzle across all 7 formats x 1..4 comps
					{
						const raster rc = to_raster(src, comps);
						rt_encode_params p_exp;
						memcpy(p_exp.m_swizzle, exp_def, 4);
						const enc_result e_def = api_encode(rc, f, p_def);
						const enc_result e_exp = api_encode(rc, f, p_exp);
						const enc_result e_id = api_encode(rc, f, p_id);
						if (!same_result(e_def, e_exp))
							case_fail("%s c%u end-to-end default differs from resolved explicit swizzle", tname(f), comps);
						if ((!is_rg || (comps != 2)) && (!same_result(e_def, e_id)))
							case_fail("%s c%u end-to-end default unexpectedly differs from explicit identity", tname(f), comps);
					}
				}
			}
			case_end();
		}
	}

	// =====================================================================================================================================
	// rtenc/odd/<w>x<h>/<target>: edge replication
	// =====================================================================================================================================
	static raster pad_replicated(const raster& r)
	{
		raster p;
		p.m_w = (r.m_w + 3) & ~3u;
		p.m_h = (r.m_h + 3) & ~3u;
		p.m_comps = r.m_comps;
		p.m_pix.resize((size_t)p.m_w * p.m_h * p.m_comps);
		for (uint32_t y = 0; y < p.m_h; y++)
			for (uint32_t x = 0; x < p.m_w; x++)
				memcpy(&p.m_pix[((size_t)y * p.m_w + x) * p.m_comps], r.texel(basisu::minimum(x, r.m_w - 1), basisu::minimum(y, r.m_h - 1)), p.m_comps);
		return p;
	}

	static void check_odd()
	{
		static const uint32_t s_sizes[][2] = { { 1, 1 }, { 1, 7 }, { 7, 1 }, { 2, 3 }, { 5, 5 }, { 6, 10 }, { 61, 37 }, { 13, 4 }, { 4, 9 }, { 7, 8 }, { 8, 7 }, { 11, 12 } };
		for (const auto& sz : s_sizes)
		{
			const basisu::image src = make_noise(sz[0], sz[1], 77 + sz[0] * 7 + sz[1]);
			for (tf f : g_targets)
			{
				if (!case_begin("rtenc/odd/%ux%u/%s", sz[0], sz[1], tname(f)))
					continue;
				for (uint32_t comps = 1; comps <= 4; comps++)
				{
					if ((!g_opts.full()) && (comps != 2) && (comps != 4))
						continue;
					const raster r = to_raster(src, comps);
					const raster padded = pad_replicated(r);
					rt_encode_params p;
					p.m_swizzle[0] = 3; p.m_swizzle[1] = 0; p.m_swizzle[2] = 1; p.m_swizzle[3] = 2;
					for (uint32_t k = 0; k < 2; k++)
					{
						const enc_result e = api_encode(r, f, k ? p : rt_encode_params());
						const enc_result ep = api_encode(padded, f, k ? p : rt_encode_params());
						if (!same_result(e, ep))
							case_fail("c%u%s: differs from the encode of the edge-replicated %ux%u copy", comps, k ? " swizzled" : "", padded.m_w, padded.m_h);
						if ((e.m_out.size() != (size_t)((sz[0] + 3) / 4) * ((sz[1] + 3) / 4) * tbytes(f)))
							case_fail("c%u: wrong output size", comps);
						if (f == ETC1X2)
							check_etc1x2_planes("odd", r, k ? p : rt_encode_params(), e);
						etc1_check("odd", f, e, r.m_w, r.m_h);
					}
				}
				case_end();
			}
		}
	}

	// =====================================================================================================================================
	// rtenc/random/<target>: randomized sizes (mostly not multiples of 4), components, source and output pitches, swizzles and quality.
	// Every source buffer is exactly (h - 1) * pitch + w * comps bytes (no slack), so an ASan build catches any read past the last texel; the
	// output is checked block row by block row against the direct encoder reference (independent edge padding: extract_block_clamped()), and
	// the bytes between padded output rows must be untouched.
	// =====================================================================================================================================
	static void check_random()
	{
		const uint32_t iters = g_opts.full() ? 250 : 25;
		for (tf f : g_targets)
		{
			if (!case_begin("rtenc/random/%s", tname(f)))
				continue;
			lcg g(1000 + (uint32_t)f);
			const uint32_t bpb = tbytes(f);
			for (uint32_t it = 0; it < iters; it++)
			{
				// Sizes 1-70 (1 in 8: up to 300), biased to non-multiples of 4.
				const uint32_t max_dim = (g.below(8) == 0) ? 300 : 70;
				uint32_t w = 1 + g.below(max_dim), h = 1 + g.below(max_dim);
				if (g.below(4) && !(w & 3))
					w = basisu::maximum<uint32_t>(1, w - 1 - g.below(3));
				if (g.below(4) && !(h & 3))
					h = basisu::maximum<uint32_t>(1, h - 1 - g.below(3));
				const uint32_t comps = 1 + g.below(4);

				raster r;
				r.m_w = w;
				r.m_h = h;
				r.m_comps = comps;
				r.m_pitch = g.below(2) ? 0 : (w * comps + 1 + g.below(13));
				r.m_pix.resize((size_t)(h - 1) * r.pitch() + (size_t)w * comps);
				for (uint8_t& b : r.m_pix)
					b = (uint8_t)g.below(256);
				// Smooth areas too, so the solid/near-solid paths run on the edge blocks.
				if (g.below(2))
					for (uint32_t y = 0; y < h; y++)
						for (uint32_t x = (w / 2); x < w; x++)
							for (uint32_t c = 0; c < comps; c++)
								r.m_pix[(size_t)y * r.pitch() + (size_t)x * comps + c] = (uint8_t)(64 + c * 40 + (g.below(8) == 0));

				rt_encode_params p = params_q(g.below(2) != 0);
				const uint32_t swz_mode = g.below(4);
				if (swz_mode == 0)
				{
					// Leave all 4 entries as cRTSwizzleDefault (exercises 2-comp BC5/RG11 default too).
				}
				else if (swz_mode == 1)
				{
					// Partial default: mix cRTSwizzleDefault with explicit 0..3 / 4..5 entries.
					for (uint32_t c = 0; c < 4; c++)
						p.m_swizzle[c] = g.below(2) ? (uint8_t)cRTSwizzleDefault : (uint8_t)g.below(6);
				}
				else
				{
					for (uint32_t c = 0; c < 4; c++)
						p.m_swizzle[c] = (uint8_t)(g.below(3) ? c : g.below(4));
				}

				const uint32_t nbx = (w + 3) / 4, nby = (h + 3) / 4;
				const uint32_t dst_pitch = g.below(2) ? 0 : (nbx + g.below(4));
				const enc_result e = api_encode(r, f, p, dst_pitch, 0xA5);
				uint8_t sw[4];
				rt_encode_resolve_swizzle(p, comps, (f == ETC1X2) ? tf::cTFETC1_RGB : f, sw);
				bytes d1, d2;
				ref_encode(f, p, expand(r, sw), false, false, d1, d2);
				if (!e.m_ok)
				{
					case_fail("%ux%u c%u pitch %u dst pitch %u: failed", w, h, comps, r.m_pitch, dst_pitch);
					continue;
				}
				const uint32_t pitch_blocks = dst_pitch ? dst_pitch : nbx;
				bool ok = true;
				for (uint32_t by = 0; ok && (by < nby); by++)
				{
					const size_t o = (size_t)by * pitch_blocks * bpb, ro = (size_t)by * nbx * bpb, row_bytes = (size_t)nbx * bpb;
					ok = (!memcmp(&e.m_out[o], &d1[ro], row_bytes)) && ((f != ETC1X2) || (!memcmp(&e.m_out2[o], &d2[ro], row_bytes)));
					// The gap after this row (except the last row, where the buffer ends).
					for (size_t i = o + row_bytes; ok && (by + 1 < nby) && (i < o + (size_t)pitch_blocks * bpb); i++)
						ok = (e.m_out[i] == 0xA5) && ((f != ETC1X2) || (e.m_out2[i] == 0xA5));
				}
				if (!ok)
					case_fail("%ux%u c%u pitch %u dst pitch %u swizzle %u,%u,%u,%u: differs from the direct encoder reference, or wrote a row gap", w, h,
						comps, r.m_pitch, dst_pitch, p.m_swizzle[0], p.m_swizzle[1], p.m_swizzle[2], p.m_swizzle[3]);
			}
			case_end();
		}
	}

	// =====================================================================================================================================
	// rtenc/layout/<target>
	// =====================================================================================================================================
	static void check_layout_rt(const basisu::image& src)
	{
		for (tf f : g_targets)
		{
			if (!case_begin("rtenc/layout/%s", tname(f)))
				continue;
			const uint32_t bpb = tbytes(f);
			for (uint32_t comps : { 3u, 4u })
			{
				const raster r = to_raster(src, comps);
				const uint32_t nbx = (r.m_w + 3) / 4, nby = (r.m_h + 3) / 4;
				const rt_encode_params p = params_q(false);

				// Tight, exact size, two prefills: every byte written, identical.
				const enc_result a = api_encode(r, f, p, 0, 0xCD), b = api_encode(r, f, p, 0, 0x5A);
				if ((!a.m_ok) || (!b.m_ok))
				{
					case_fail("c%u: the tight encode failed", comps);
					continue;
				}
				expect_all_written("tight", a.m_out, b.m_out, a.m_out.size());
				if (f == ETC1X2)
					expect_all_written("tight A plane", a.m_out2, b.m_out2, a.m_out2.size());

				// A bigger buffer: the extra blocks are untouched.
				const enc_result big = api_encode(r, f, p, 0, 0xCD, nbx * nby + 5);
				bool ok = big.m_ok && (!memcmp(big.m_out.data(), a.m_out.data(), a.m_out.size())) && ((f != ETC1X2) || (!memcmp(big.m_out2.data(), a.m_out2.data(), a.m_out2.size())));
				for (size_t i = a.m_out.size(); ok && (i < big.m_out.size()); i++)
					ok = (big.m_out[i] == 0xCD) && ((f != ETC1X2) || (big.m_out2[i] == 0xCD));
				if (!ok)
					case_fail("c%u: with a bigger buffer, the output differs or bytes past the image were written", comps);

				// One block too small: rejected (and nothing written).
				{
					guarded g, g2;
					g.init((size_t)(nbx * nby - 1) * bpb, 0x11);
					g2.init((size_t)(nbx * nby) * bpb, 0x11);
					bool res;
					if (f == ETC1X2)
						res = basisu_rt_encode_image_etc1_rgb_a(r.m_pix.data(), r.m_w, r.m_h, comps, 0, g2.data(), nbx * nby, g.data(), nbx * nby - 1, p, 0);
					else
						res = basisu_rt_encode_image(r.m_pix.data(), r.m_w, r.m_h, comps, 0, g.data(), nbx * nby - 1, f, p, 0);
					expect_caller_error("basisu_rt_encode.inl", (f == ETC1X2) ? "basisu_rt_encode_image_etc1_rgb_a" : "basisu_rt_encode_image");
					if ((res) || (!g.untouched()) || (!g2.untouched()))
						case_fail("c%u: a buffer one block too small was accepted or written", comps);
				}

				// A padded output pitch: its rows == the tight rows, the gaps untouched; exact size buffer.
				for (uint32_t extra : { 1u, 3u })
				{
					const uint32_t pitch = nbx + extra;
					const enc_result e = api_encode(r, f, p, pitch, 0x77);
					bool rows_ok = e.m_ok;
					for (uint32_t by = 0; rows_ok && (by < nby); by++)
					{
						rows_ok = (!memcmp(&e.m_out[(size_t)by * pitch * bpb], &a.m_out[(size_t)by * nbx * bpb], (size_t)nbx * bpb));
						if ((rows_ok) && (f == ETC1X2))
							rows_ok = (!memcmp(&e.m_out2[(size_t)by * pitch * bpb], &a.m_out2[(size_t)by * nbx * bpb], (size_t)nbx * bpb));
						if (by + 1 < nby)
							for (size_t i = ((size_t)by * pitch + nbx) * bpb; rows_ok && (i < (size_t)(by + 1) * pitch * bpb); i++)
								rows_ok = (e.m_out[i] == 0x77) && ((f != ETC1X2) || (e.m_out2[i] == 0x77));
					}
					if (!rows_ok)
						case_fail("c%u pitch +%u: the rows differ from the tight output, or a gap byte was written", comps, extra);
				}

				// A padded source pitch with garbage padding: == the tight source.
				raster rp = r;
				rp.m_pitch = r.m_w * comps + 7;
				rp.m_pix.resize((size_t)rp.m_pitch * r.m_h);
				lcg g(comps);
				for (size_t i = 0; i < rp.m_pix.size(); i++)
					rp.m_pix[i] = (uint8_t)g.next();
				for (uint32_t y = 0; y < r.m_h; y++)
					memcpy(&rp.m_pix[(size_t)y * rp.m_pitch], r.texel(0, y), (size_t)r.m_w * comps);
				const enc_result ps = api_encode(rp, f, p);
				if (!same_result(ps, a))
					case_fail("c%u: a padded source pitch changed the output", comps);
			}
			case_end();
		}
	}

	// =====================================================================================================================================
	// rtenc/misuse/<rule>/<call>
	// =====================================================================================================================================
	static void check_misuse_rt()
	{
		static const char* const s_file = "basisu_rt_encode.inl";
		const uint32_t w = 13, h = 9, nbx = 4, nby = 3;
		const basisu::image src = make_noise(w, h, 3);
		const raster r = to_raster(src, 4);

		struct call
		{
			const void* m_pSrc = nullptr;
			uint32_t m_w = 0, m_h = 0, m_comps = 4, m_src_pitch = 0;
			uint32_t m_buf_blocks = 0, m_buf2_blocks = 0, m_dst_pitch = 0;
			tf m_fmt = tf::cTFBC7_RGBA;
			rt_encode_params m_p;
			bool m_null_dst = false, m_null_dst2 = false;
			int m_overlap = -1;	// two ETC1s: the A plane starts this many bytes into the RGB plane's buffer (-1: after every RGB span the rules use)
			uint32_t m_rgb_ofs = 0;	// two ETC1s: the RGB plane's offset in the buffer
			bool m_32bit_only = false;	// a size_t rule only a 32-bit build can reach (64-bit: skipped)
		};
		struct rule { const char* m_pName; call m_c; bool m_etc1x2_too; };

		std::vector<rule> rules;
		auto add = [&](const char* pName, bool both, std::function<void(call&)> fn) { call c; c.m_pSrc = r.m_pix.data(); c.m_w = w; c.m_h = h; c.m_buf_blocks = c.m_buf2_blocks = nbx * nby; fn(c); rules.push_back({ pName, c, both }); };
		add("bad_fmt_rgba32", false, [](call& c) { c.m_fmt = tf::cTFRGBA32; });
		add("bad_fmt_pvrtc1", false, [](call& c) { c.m_fmt = tf::cTFPVRTC1_4_RGBA; });
		add("bad_fmt_astc6x6", false, [](call& c) { c.m_fmt = tf::cTFASTC_LDR_6x6_RGBA; });
		add("bad_fmt_bc6h", false, [](call& c) { c.m_fmt = tf::cTFBC6H; });
		add("bad_fmt_bogus", false, [](call& c) { c.m_fmt = (tf)999; });
		add("null_src", true, [](call& c) { c.m_pSrc = nullptr; });
		add("null_dst", true, [](call& c) { c.m_null_dst = true; });
		add("null_dst_alpha", true, [](call& c) { c.m_null_dst2 = true; });
		add("width_0", true, [](call& c) { c.m_w = 0; });
		add("height_0", true, [](call& c) { c.m_h = 0; });
		add("comps_0", true, [](call& c) { c.m_comps = 0; });
		add("comps_5", true, [](call& c) { c.m_comps = 5; });
		for (uint32_t i = 0; i < 4; i++)
		{
			// 4 and 5 are the constants 0 and 255, and 0xFF is cRTSwizzleDefault: invalid values are 6..254.
			static const char* const s_names[4] = { "swizzle0_6", "swizzle1_6", "swizzle2_6", "swizzle3_254" };
			add(s_names[i], true, [i](call& c) { c.m_p.m_swizzle[i] = (i == 3) ? 254 : 6; });
		}
		add("bc1_use_selectors", true, [](call& c) { c.m_p.m_bc1_flags = cEncodeBC1UseSelectors; c.m_fmt = tf::cTFBC1_RGB; });
		add("bc1_bit3", true, [](call& c) { c.m_p.m_bc1_flags = 8; });
		add("bc7f_unknown_bit", true, [](call& c) { c.m_p.m_bc7f_flags = bc7f::cPackBC7FlagDefault | (bc7f::cPackBC7FlagExactOpaqueAlpha << 1); });
		add("bc7f_3subsets_without_2", true, [](call& c) { c.m_p.m_bc7f_flags = bc7f::cPackBC7FlagUse3SubsetsRGB; });
		add("bc7f_nonanalytical_rgb", true, [](call& c) { c.m_p.m_bc7f_flags = bc7f::cPackBC7FlagNonAnalyticalRGB; });
		add("bc7f_nonanalytical_rgba", true, [](call& c) { c.m_p.m_bc7f_flags = bc7f::cPackBC7FlagNonAnalyticalRGBA; });
		add("astc_unknown_bit", true, [](call& c) { c.m_p.m_astc_bc7f_flags = 0x80000000u; c.m_fmt = tf::cTFASTC_LDR_4x4_RGBA; });
		add("astc_3subsets_without_2", true, [](call& c) { c.m_p.m_astc_bc7f_flags = bc7f::cPackBC7FlagUse3SubsetsRGB; c.m_fmt = tf::cTFASTC_LDR_4x4_RGBA; });
		add("src_pitch_small", true, [](call& c) { c.m_src_pitch = c.m_w * 4 - 1; });
		add("src_pitch_small_c1", true, [](call& c) { c.m_comps = 1; c.m_src_pitch = c.m_w - 1; });
		add("dst_pitch_small", true, [&](call& c) { c.m_dst_pitch = nbx - 1; });
		add("buffer_small", true, [&](call& c) { c.m_buf_blocks = nbx * nby - 1; });
		add("buffer_small_alpha", true, [&](call& c) { c.m_buf2_blocks = nbx * nby - 1; });
		add("buffer_small_padded_pitch", true, [&](call& c) { c.m_dst_pitch = nbx + 2; c.m_buf_blocks = (nby - 1) * (nbx + 2) + nbx - 1; c.m_buf2_blocks = (nby - 1) * (nbx + 2) + nbx; });
		add("buffer_0", true, [&](call& c) { c.m_buf_blocks = 0; });
		// The source's size can't fit size_t (64-bit too: 2^32 rows of 2^34 bytes), and an output of more than 2^32 - 1 blocks.
		add("src_size_overflow", true, [](call& c) { c.m_w = 0xFFFFFFFFu; c.m_h = 0xFFFFFFFFu; });
		add("dst_blocks_overflow", true, [](call& c) { c.m_w = 0xFFFFFFFFu; c.m_h = 1u << (sizeof(size_t) == 8 ? 20 : 2); c.m_comps = 1; c.m_buf_blocks = c.m_buf2_blocks = 0xFFFFFFFFu; });
		// An output of 2^32 blocks from a tiny image: 2 block rows at the maximum pitch (the 32-bit block count rule on every platform).
		add("dst_blocks_overflow_pitch", true, [](call& c) { c.m_w = 4; c.m_h = 5; c.m_comps = 1; c.m_dst_pitch = 0xFFFFFFFFu; c.m_buf_blocks = c.m_buf2_blocks = 0xFFFFFFFFu; });
		// size_t rules a 32-bit build reaches (a source row of > 2^32 bytes; 2^34 output bytes in fewer than 2^32 blocks).
		add("src_row_size_t_32bit", true, [](call& c) { c.m_w = (1u << 30) + 4; c.m_h = 1; c.m_buf_blocks = c.m_buf2_blocks = 0xFFFFFFFFu; c.m_32bit_only = true; });
		add("dst_bytes_size_t_32bit", false, [](call& c) { c.m_w = 4; c.m_h = 5; c.m_dst_pitch = 1u << 30; c.m_buf_blocks = 0xFFFFFFFFu; c.m_32bit_only = true; });
		add("planes_overlap_same", true, [](call& c) { c.m_overlap = 0; });
		add("planes_overlap_last_byte", true, [&](call& c) { c.m_overlap = (int)(nbx * nby * 8 - 1); });
		add("planes_overlap_alpha_first", true, [&](call& c) { c.m_rgb_ofs = nbx * nby * 8; c.m_overlap = 1; });

		for (const rule& ru : rules)
			for (uint32_t two = 0; two < 2; two++)
			{
				const bool etc1x2 = (two != 0);
				if ((etc1x2) && (!ru.m_etc1x2_too))
					continue;
				if ((!etc1x2) && ((!strcmp(ru.m_pName, "null_dst_alpha")) || (!strcmp(ru.m_pName, "buffer_small_alpha")) || (!strncmp(ru.m_pName, "planes_overlap", 14))))
					continue;
				const char* pCall = etc1x2 ? "basisu_rt_encode_image_etc1_rgb_a" : "basisu_rt_encode_image";
				if (!case_begin("rtenc/misuse/%s/%s", ru.m_pName, pCall))
					continue;
				const call& c = ru.m_c;
				if ((c.m_32bit_only) && (sizeof(size_t) > 4))
				{
					// 64-bit: these sizes fit, the call would be valid (and need a huge buffer).
					case_skip("a 32-bit size_t rule");
					case_end();
					continue;
				}
				guarded g;
				g.init((size_t)3 * nbx * nby * 16, 0x42);
				bool res;
				if (etc1x2)
				{
					// The A plane: after any RGB span these rules use (at most 16 blocks), or m_overlap bytes from the buffer's start.
					uint8_t* pRGB = c.m_null_dst ? nullptr : (g.data() + c.m_rgb_ofs);
					uint8_t* pA = c.m_null_dst2 ? nullptr : (g.data() + ((c.m_overlap >= 0) ? (size_t)c.m_overlap : (size_t)nbx * nby * 16));
					res = basisu_rt_encode_image_etc1_rgb_a(c.m_pSrc, c.m_w, c.m_h, c.m_comps, c.m_src_pitch, pRGB, c.m_buf_blocks, pA, c.m_buf2_blocks, c.m_p, c.m_dst_pitch);
				}
				else
					res = basisu_rt_encode_image(c.m_pSrc, c.m_w, c.m_h, c.m_comps, c.m_src_pitch, c.m_null_dst ? nullptr : g.data(), c.m_buf_blocks, c.m_fmt, c.m_p, c.m_dst_pitch);
				expect_caller_error(s_file, pCall);
				if (res)
					case_fail("accepted");
				if (!g.untouched())
					case_fail("the output buffer was written");
				// Still usable: a valid call afterwards gives the reference output.
				{
					const tf vf = etc1x2 ? ETC1X2 : tf::cTFBC7_RGBA;
					const enc_result e = api_encode(r, vf, rt_encode_params());
					bytes d1, d2;
					ref_encode(vf, rt_encode_params(), expand(r, g_identity), false, false, d1, d2);
					if (!same_result(e, d1, d2))
						case_fail("a valid call after the misuse differs from the reference");
				}
				case_end();
			}

		// Valid edge cases that look like misuse: 0 pitches (tight), astc flags 0, an exact size buffer, a pitch == nbx.
		if (case_begin("rtenc/misuse/valid_edges"))
		{
			rt_encode_params p;
			p.m_astc_bc7f_flags = 0;
			const enc_result e = api_encode(r, tf::cTFASTC_LDR_4x4_RGBA, p);
			const enc_result e2 = api_encode(r, tf::cTFASTC_LDR_4x4_RGBA, rt_encode_params(), nbx);
			if ((!e.m_ok) || (!same_result(e, e2)))
				case_fail("m_astc_bc7f_flags 0 (fast_pack_astc()'s default set) differs from cPackBC7FlagDefault, or pitch == ceil(width/4) failed");
			raster rp = r;
			rp.m_pitch = w * 4;
			const enc_result e3 = api_encode(rp, tf::cTFASTC_LDR_4x4_RGBA, rt_encode_params());
			if (!same_result(e3, e))
				case_fail("src pitch == width * num_comps differs from 0");

			// One block row with the largest pitch: the pitch is never used, the output is the tight one.
			{
				const raster r1 = to_raster(make_noise(13, 3, 9), 4);
				const enc_result t = api_encode(r1, tf::cTFBC7_RGBA, rt_encode_params()), big = api_encode(r1, tf::cTFBC7_RGBA, rt_encode_params(), 0xFFFFFFFFu, 0xCD, nbx);
				const enc_result t2 = api_encode(r1, ETC1X2, rt_encode_params()), big2 = api_encode(r1, ETC1X2, rt_encode_params(), 0xFFFFFFFFu, 0xCD, nbx);
				if ((!same_result(t, big)) || (!same_result(t2, big2)))
					case_fail("one block row with dst_row_pitch_in_blocks 0xFFFFFFFF: failed or differs from the tight output");
			}

			// Two ETC1s planes exactly adjacent in one buffer (both orders, tight and padded pitch): accepted, == separate buffers.
			for (uint32_t pitch : { 0u, nbx + 2 })
			{
				const enc_result sep = api_encode(r, ETC1X2, rt_encode_params(), pitch, 0x42);
				const uint32_t blocks = blocks_needed(w, h, pitch);
				const size_t span = (size_t)blocks * 8;
				for (uint32_t order = 0; order < 2; order++)
				{
					guarded g;
					g.init(span * 2, 0x42);
					uint8_t* pRGB = g.data() + (order ? span : 0);
					uint8_t* pA = g.data() + (order ? 0 : span);
					const bool ok = basisu_rt_encode_image_etc1_rgb_a(r.m_pix.data(), w, h, 4, 0, pRGB, blocks, pA, blocks, rt_encode_params(), pitch);
					bytes rgb(span), a(span);
					memcpy(rgb.data(), pRGB, span);
					memcpy(a.data(), pA, span);
					if ((!ok) || (!g.guard_ok()) || (!same(rgb, sep.m_out)) || (!same(a, sep.m_out2)))
						case_fail("pitch %u, %s first: adjacent planes in one buffer were rejected or differ", pitch, order ? "A" : "RGB");
				}
			}
			case_end();
		}

		// basisu_transcoder_init() not called: simulated in the test's own transcoder build.
		if (case_begin("rtenc/misuse/no_transcoder_init"))
		{
			struct init_restore_guard
			{
				bool m_prev;
				init_restore_guard() : m_prev(hdrimage_internal_set_initialized(false)) { }
				~init_restore_guard() { hdrimage_internal_set_initialized(m_prev); }
			};
			guarded g1, g2;
			g1.init((size_t)nbx * nby * 16, 0x42);
			g2.init((size_t)nbx * nby * 16, 0x42);
			bool res1 = false, res2 = false, sup = false;
			{
				init_restore_guard guard;
				sup = basisu_rt_encode_is_format_supported(tf::cTFBC7_RGBA);
				res1 = basisu_rt_encode_image(r.m_pix.data(), w, h, 4, 0, g1.data(), nbx * nby, tf::cTFBC7_RGBA, rt_encode_params(), 0);
				expect_caller_error(s_file, "basisu_rt_encode_image");
				res2 = basisu_rt_encode_image_etc1_rgb_a(r.m_pix.data(), w, h, 4, 0, g1.data(), nbx * nby, g2.data(), nbx * nby, rt_encode_params(), 0);
				expect_caller_error(s_file, "basisu_rt_encode_image_etc1_rgb_a");
			}
			if (!sup)
				case_fail("basisu_rt_encode_is_format_supported() failed without transcoder init");
			if (res1 || res2)
				case_fail("accepted without basisu_transcoder_init() (%u, %u)", (unsigned)res1, (unsigned)res2);
			if ((!g1.untouched()) || (!g2.untouched()))
				case_fail("output buffer was written without basisu_transcoder_init()");
			// Valid call after restoring init still succeeds.
			const enc_result e = api_encode(r, tf::cTFBC7_RGBA, rt_encode_params());
			if (!e.m_ok)
				case_fail("a valid call after restoring init failed");
			case_end();
		}

		// rt_encode_resolve_swizzle() with nullptr output: asserts caller error in Debug and returns without crashing.
		if (case_begin("rtenc/misuse/null_out/rt_encode_resolve_swizzle"))
		{
			rt_encode_params p;
			rt_encode_resolve_swizzle(p, 2, tf::cTFBC5_RG, nullptr);
			expect_caller_error(s_file, "rt_encode_resolve_swizzle");
			uint8_t sw[4] = { 99, 99, 99, 99 };
			rt_encode_resolve_swizzle(p, 2, tf::cTFBC5_RG, sw);
			if ((sw[0] != 0) || (sw[1] != 3) || (sw[2] != 2) || (sw[3] != 3))
				case_fail("valid call after nullptr misuse resolved to {%u,%u,%u,%u}", sw[0], sw[1], sw[2], sw[3]);
			case_end();
		}
	}

	static void check_quiet_rt()
	{
		if (!case_begin("rtenc/quiet/is_format_supported"))
			return;
		for (uint32_t i = 0; i < (uint32_t)tf::cTFTotalTextureFormats + 8; i++)
		{
			const tf f = (tf)i;
			bool expected = false;
			for (tf t : g_targets)
				expected = expected || ((t == f) && (t != ETC1X2));
			if (basisu_rt_encode_is_format_supported(f) != expected)
				case_fail("basisu_rt_encode_is_format_supported(%u) returned %u", i, !expected);
		}
		if ((basisu_rt_encode_is_format_supported((tf)0x7FFFFFFF)) || (basisu_rt_encode_is_format_supported((tf)-1)))
			case_fail("an out of range value is supported");
		// The params defaults and set_high_quality()
		rt_encode_params p;
		bool ok = (p.m_swizzle[0] == cRTSwizzleDefault) && (p.m_swizzle[1] == cRTSwizzleDefault) && (p.m_swizzle[2] == cRTSwizzleDefault) && (p.m_swizzle[3] == cRTSwizzleDefault) && (p.m_bc1_flags == 0) &&
			(p.m_bc7f_flags == (uint32_t)bc7f::cPackBC7FlagDefault) && (p.m_astc_bc7f_flags == (uint32_t)bc7f::cPackBC7FlagDefault) && (!p.m_etc2_high_quality) &&
			(!p.m_eac_high_quality) && (p.m_full_etc2) && (!p.m_allow_job_pool) && (!p.m_bc7_exact_opaque_alpha);
		p.m_swizzle[1] = 3; p.m_full_etc2 = false; p.m_allow_job_pool = true; p.m_astc_bc7f_flags = 5; p.m_bc7_exact_opaque_alpha = true;
		p.set_high_quality(true);
		ok = ok && (p.m_bc1_flags == (uint32_t)cEncodeBC1HighQuality) && (p.m_bc7f_flags == (uint32_t)bc7f::cPackBC7FlagDefaultPartiallyAnalytical) && (p.m_etc2_high_quality) &&
			(p.m_eac_high_quality) && (p.m_swizzle[0] == cRTSwizzleDefault) && (p.m_swizzle[1] == 3) && (p.m_swizzle[2] == cRTSwizzleDefault) && (p.m_swizzle[3] == cRTSwizzleDefault) &&
			(!p.m_full_etc2) && (p.m_allow_job_pool) && (p.m_astc_bc7f_flags == 5) && (p.m_bc7_exact_opaque_alpha);
		{
			uint8_t sw[4];
			rt_encode_resolve_swizzle(p, 4, tf::cTFBC5_RG, sw);
			ok = ok && (sw[0] == 0) && (sw[1] == 3) && (sw[2] == 2) && (sw[3] == 3);
		}
		p.set_high_quality(false);
		ok = ok && (p.m_bc1_flags == 0) && (p.m_bc7f_flags == (uint32_t)bc7f::cPackBC7FlagDefault) && (!p.m_etc2_high_quality) && (!p.m_eac_high_quality) && (p.m_swizzle[1] == 3);
		p.clear();
		ok = ok && (p.m_swizzle[0] == cRTSwizzleDefault) && (p.m_swizzle[1] == cRTSwizzleDefault) && (p.m_swizzle[2] == cRTSwizzleDefault) && (p.m_swizzle[3] == cRTSwizzleDefault) &&
			(p.m_full_etc2) && (!p.m_allow_job_pool) && (p.m_astc_bc7f_flags == (uint32_t)bc7f::cPackBC7FlagDefault) &&
			(!p.m_bc7_exact_opaque_alpha);
		if (!ok)
			case_fail("rt_encode_params defaults, set_high_quality() or clear() are wrong");
		case_end();
	}

	// =====================================================================================================================================
	// rtenc/solid/<target>: solid in, solid out
	// =====================================================================================================================================
	// The bc7f flags rules of basisu_rt_encode.inl's validate(), written independently here (unknown bits, 3 subsets without 2, non-analytical
	// without partially analytical).
	static bool sweep_bc7f_flags_valid(uint32_t fl)
	{
		if (fl & ~(uint32_t)((bc7f::cPackBC7FlagExactOpaqueAlpha << 1) - 1))
			return false;
		if ((fl & bc7f::cPackBC7FlagUse3SubsetsRGB) && (!(fl & bc7f::cPackBC7FlagUse2SubsetsRGB)))
			return false;
		if ((fl & bc7f::cPackBC7FlagNonAnalyticalRGB) && (!(fl & bc7f::cPackBC7FlagPartiallyAnalyticalRGB)))
			return false;
		if ((fl & bc7f::cPackBC7FlagNonAnalyticalRGBA) && (!(fl & bc7f::cPackBC7FlagPartiallyAnalyticalRGBA)))
			return false;
		return true;
	}

	// Shared XUASTC LDR 4x4 block invariant check:
	// - coarse is_block_xuastc_ldr()
	// - non-solid blocks must satisfy grid_size == 1 (grid_width >= 3 && grid_height >= 3),
	//   !m_uses_suboptimal_cem_encoding, and an exact match in g_grouped_encoder_trial_modes[0]
	//   bucket grid_size == 1 (g_encoder_trial_modes[0]) after canonicalizing CEM 9->8 and 13->12.
	static bool check_xuastc_4x4(const astc_helpers::log_astc_block& blk_in, const char* pTag, uint32_t id0, uint32_t id1, const char* pWhich = "")
	{
		const char* pSep = (pWhich && pWhich[0]) ? " " : "";
		const char* pW = pWhich ? pWhich : "";
		if (!astc_helpers::is_block_xuastc_ldr(blk_in))
		{
			case_fail("%s (%u,%u)%s%s: logical block failed is_block_xuastc_ldr()", pTag, id0, id1, pSep, pW);
			return false;
		}
		if (blk_in.m_solid_color_flag_ldr)
			return true;
		if ((blk_in.m_grid_width < 3) || (blk_in.m_grid_height < 3))
		{
			case_fail("%s (%u,%u)%s%s: grid %ux%u violates grid_size == 1 (need >= 3x3)", pTag, id0, id1, pSep, pW, blk_in.m_grid_width, blk_in.m_grid_height);
			return false;
		}
		if (blk_in.m_uses_suboptimal_cem_encoding)
		{
			case_fail("%s (%u,%u)%s%s: logical block has m_uses_suboptimal_cem_encoding set", pTag, id0, id1, pSep, pW);
			return false;
		}
		uint32_t cem = blk_in.m_color_endpoint_modes[0];
		if (cem == astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET)
			cem = astc_helpers::CEM_LDR_RGB_DIRECT;
		else if (cem == astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET)
			cem = astc_helpers::CEM_LDR_RGBA_DIRECT;
		const basisu::uint_vec& tms = basist::astc_ldr_t::get_tm_candidates(
			basist::astc_ldr_t::g_grouped_encoder_trial_modes[0],
			cem, blk_in.m_num_partitions - 1, blk_in.m_dual_plane ? (blk_in.m_color_component_selector + 1) : 0,
			1, basist::astc_ldr_t::calc_grid_aniso_val(blk_in.m_grid_width, blk_in.m_grid_height, 4, 4));
		bool found_tm = false;
		for (uint32_t ti = 0; ti < tms.size(); ti++)
		{
			const auto& tm = basist::astc_ldr_t::g_encoder_trial_modes[0][tms[ti]];
			if ((tm.m_endpoint_ise_range == blk_in.m_endpoint_ise_range) &&
				(tm.m_weight_ise_range == blk_in.m_weight_ise_range) &&
				(tm.m_grid_width == blk_in.m_grid_width) &&
				(tm.m_grid_height == blk_in.m_grid_height))
			{
				found_tm = true;
				break;
			}
		}
		if (!found_tm)
		{
			case_fail("%s (%u,%u)%s%s: logical block config (%ux%u p=%u dp=%u ccs=%u cem=%u ep=%u w=%u) not in XUASTC 4x4 g_encoder_trial_modes[0]",
				pTag, id0, id1, pSep, pW, blk_in.m_grid_width, blk_in.m_grid_height, blk_in.m_num_partitions, (uint32_t)blk_in.m_dual_plane,
				blk_in.m_color_component_selector, blk_in.m_color_endpoint_modes[0], blk_in.m_endpoint_ise_range, blk_in.m_weight_ise_range);
			return false;
		}
		return true;
	}

	// rtenc/bc7f_sweep/<BC7|ASTC>: every accepted bc7f flags value (quick: every 7th) on a 24x24 mix of noise, solid, ramp, checker and binary
	// alpha blocks. Each must encode (no Debug assert in the hot encoders), equal the direct encoder call, and for ASTC never give an all-zero block
	// (fast_pack_astc() failing) and satisfy XUASTC 4x4 + grid_size == 1 invariants.
	static void check_bc7f_sweep()
	{
		basisu::image img = make_noise(24, 24, 5);
		for (uint32_t y = 0; y < 4; y++)
			for (uint32_t x = 0; x < 4; x++)
			{
				img(4 + x, y) = basisu::color_rgba(200, 40, 90, 255);
				img(8 + x, y) = basisu::color_rgba((uint8_t)(x * 80), (uint8_t)(y * 60), 128, 255);
				img(12 + x, y) = ((x ^ y) & 1) ? basisu::color_rgba(255, 255, 255, 255) : basisu::color_rgba(0, 0, 0, 255);
				img(16 + x, y).a = ((x + y) & 2) ? 255 : 0;
				img(x, 4 + y).a = (uint8_t)(x * 64 + y * 16);
			}
		const raster r = to_raster(img, 4);
		const uint32_t step = g_opts.full() ? 1 : 7;
		for (tf f : { tf::cTFBC7_RGBA, tf::cTFASTC_LDR_4x4_RGBA })
		{
			if (!case_begin("rtenc/bc7f_sweep/%s", tname(f)))
				continue;
			uint32_t tried = 0;
			for (uint32_t fl = 0; fl <= (uint32_t)((bc7f::cPackBC7FlagExactOpaqueAlpha << 1) - 1); fl += step)
			{
				if (!sweep_bc7f_flags_valid(fl))
					continue;
				rt_encode_params p;
				(f == tf::cTFBC7_RGBA ? p.m_bc7f_flags : p.m_astc_bc7f_flags) = fl;
				const enc_result e = api_encode(r, f, p);
				bytes d1, d2;
				ref_encode(f, p, img, false, false, d1, d2);
				tried++;
				if (!same_result(e, d1, d2))
				{
					case_fail("bc7f flags %u: failed, or differs from the direct encoder call", fl);
					continue;
				}
				if (f == tf::cTFASTC_LDR_4x4_RGBA)
					for (size_t o = 0; o + 16 <= e.m_out.size(); o += 16)
					{
						static const uint8_t s_zero[16] = { 0 };
						const uint32_t blk_idx = (uint32_t)(o / 16);
						if (!memcmp(&e.m_out[o], s_zero, 16))
						{
							case_fail("bc7f flags %u: ASTC block %u is all zero", fl, blk_idx);
							break;
						}
						astc_helpers::log_astc_block lb;
						if (!astc_helpers::unpack_block(&e.m_out[o], lb, 4, 4) || lb.m_error_flag)
						{
							case_fail("bc7f flags %u: ASTC block %u failed unpack_block()", fl, blk_idx);
							break;
						}
						if (!check_xuastc_4x4(lb, "bc7f_sweep", fl, blk_idx))
							break;
					}
			}
			if (!tried)
				case_fail("no flags value tried");
			case_end();
		}
	}

	// End-to-end test of ldr_astc_block_encode_image_fast_4x4() through basis_compressor (cXUASTC_LDR_4x4, effort 0).
	static void check_xuastc_fast_4x4()
	{
		if (!case_begin("rtenc/bc7_to_astc/xuastc_fast_4x4"))
			return;

		// Synthesize compact diverse test images: opaque (32x32 quick / 64x48 full), alpha (32x32), and odd-sized (29x19).
		auto make_opaque = [](uint32_t w, uint32_t h) -> basisu::image {
			basisu::image img(w, h);
			lcg g(0x13579BDFu ^ (w * 131u + h));
			for (uint32_t y = 0; y < h; y++)
				for (uint32_t x = 0; x < w; x++)
				{
					uint32_t r, gr, b;
					if ((x < w / 2) && (y < h / 2))
					{
						// Smooth gradient + mild noise
						r = (x * 255 / basisu::maximum<uint32_t>(w / 2 - 1, 1) + g.below(18)) & 255;
						gr = (y * 255 / basisu::maximum<uint32_t>(h / 2 - 1, 1) + g.below(18)) & 255;
						b = (((x + y) * 255) / basisu::maximum<uint32_t>(w / 2 + h / 2 - 2, 1)) & 255;
					}
					else if (y < h / 2)
					{
						// Sharp diagonal & checker edges
						const bool hi = (((x ^ y) & 4) != 0) ^ (((x + y) & 7) < 3);
						r = hi ? 240u : 20u;
						gr = hi ? 210u : 45u;
						b = hi ? 30u : 230u;
					}
					else if (x < w / 2)
					{
						// Solid 4x4 patches
						const uint32_t t = ((x / 4) * 5 + (y / 4) * 3) & 7;
						static const uint8_t s_pal[8][3] = {
							{ 0, 0, 0 }, { 255, 255, 255 }, { 200, 40, 90 }, { 40, 180, 220 },
							{ 128, 128, 128 }, { 250, 210, 30 }, { 90, 30, 170 }, { 20, 140, 60 }
						};
						r = s_pal[t][0]; gr = s_pal[t][1]; b = s_pal[t][2];
					}
					else
					{
						// Correlated noise + ramps
						r = ((x * 9) + g.below(40)) & 255;
						gr = ((y * 11) + g.below(40)) & 255;
						b = (((x ^ y) * 13) + g.below(48)) & 255;
					}
					img(x, y).set(r, gr, b, 255);
				}
			return img;
		};

		auto make_alpha = [](uint32_t w, uint32_t h) -> basisu::image {
			basisu::image img(w, h);
			lcg g(0x2468ACE1u);
			for (uint32_t y = 0; y < h; y++)
				for (uint32_t x = 0; x < w; x++)
				{
					uint32_t r, gr, b, a;
					if ((x < w / 2) && (y < h / 2))
					{
						// Semi-transparent smooth gradient
						r = (x * 255) / basisu::maximum<uint32_t>(w / 2 - 1, 1);
						gr = (y * 255) / basisu::maximum<uint32_t>(h / 2 - 1, 1);
						b = 140 + (g.below(24) - 12);
						a = ((x + y) * 255) / basisu::maximum<uint32_t>(w / 2 + h / 2 - 2, 1);
					}
					else if (y < h / 2)
					{
						// Binary alpha (0 / 255) with sharp RGB edges
						r = 40 + ((x * 13) & 191);
						gr = 200 - ((y * 9) & 127);
						b = 110 + g.below(20);
						a = (((x / 2) ^ (y / 2)) & 1) ? 255u : 0u;
					}
					else if (x < w / 2)
					{
						// Constant-channel blocks (constant R on left half, constant non-255 A on right half)
						if (x < w / 4)
						{
							r = 180;
							gr = (y * 15 + g.below(20)) & 255;
							b = (x * 29 + g.below(20)) & 255;
							a = 40 + ((x * 11 + y * 7) & 191);
						}
						else
						{
							r = (x * 17 + g.below(24)) & 255;
							gr = (y * 19 + g.below(24)) & 255;
							b = ((x + y) * 11) & 255;
							a = 128;
						}
					}
					else
					{
						// Solid alpha tiles (including transparent black and semi-transparent solids)
						const uint32_t t = ((x / 4) + (y / 4) * 3) & 3;
						static const uint8_t s_pal[4][4] = {
							{ 0, 0, 0, 0 }, { 200, 80, 40, 128 }, { 30, 220, 180, 255 }, { 120, 60, 240, 64 }
						};
						r = s_pal[t][0]; gr = s_pal[t][1]; b = s_pal[t][2]; a = s_pal[t][3];
					}
					img(x, y).set(r, gr, b, a);
				}
			return img;
		};

		auto make_odd = [](uint32_t w, uint32_t h) -> basisu::image {
			basisu::image img(w, h);
			lcg g(0xCAFEBABEu);
			for (uint32_t y = 0; y < h; y++)
				for (uint32_t x = 0; x < w; x++)
				{
					if ((x < 8) && (y < 8))
						img(x, y).set(190, 70, 110, 255); // solid opaque corner
					else if ((x >= 16) && (y >= 12))
						img(x, y).set(40, 160, 220, 100); // solid alpha corner
					else
					{
						const uint32_t r = (x * 255 / (w - 1) + g.below(24)) & 255;
						const uint32_t gr = (y * 255 / (h - 1) + g.below(24)) & 255;
						const uint32_t b = (((x + y) * 17) + g.below(24)) & 255;
						const uint32_t a = (y < h / 2) ? 255u : (((x & 2) != 0) ? 255u : ((y * 13) & 255));
						img(x, y).set(r, gr, b, a);
					}
				}
			return img;
		};

		struct fast_img { const char* m_name; basisu::image m_img; bool m_has_alpha; };
		std::vector<fast_img> imgs;
		imgs.push_back({ "opaque", make_opaque(g_opts.full() ? 64u : 32u, g_opts.full() ? 48u : 32u), false });
		imgs.push_back({ "alpha", make_alpha(32u, 32u), true });
		imgs.push_back({ "odd", make_odd(29u, 19u), true });

		struct enc_cfg
		{
			const char* m_name;
			basisu::xuastc_ldr_astc_comp_selection m_sel;
			basist::astc_ldr_t::xuastc_ldr_syntax m_syn;
			int m_quality;
			int m_lrdo;
			bool m_disable_subsets;
			bool m_disable_rgb_dp;
			bool m_full_only;
		};
		using comp_sel = basisu::xuastc_ldr_astc_comp_selection;
		using syn_t = basist::astc_ldr_t::xuastc_ldr_syntax;
		static const enc_cfg s_cfgs[] = {
			{ "basisu_zstd_q100",       comp_sel::cBasisU,            syn_t::cFullZStd,        100,  0, false, false, false },
			{ "basisu_arith_q100",      comp_sel::cBasisU,            syn_t::cFullArith,       100,  0, false, false, false },
			{ "basisu_hybrid_q100",     comp_sel::cBasisU,            syn_t::cHybridArithZStd, 100,  0, false, false, false },
			{ "basisu_zstd_q75_lrdo",   comp_sel::cBasisU,            syn_t::cFullZStd,         75, 25, false, false, false },
			{ "basisu_arith_q75_lrdo",  comp_sel::cBasisU,            syn_t::cFullArith,        75, 25, false, false, false },
			{ "basisu_hybrid_q75_lrdo", comp_sel::cBasisU,            syn_t::cHybridArithZStd,  75, 25, false, false, false },
			{ "basisu_zstd_nosub_nodp", comp_sel::cBasisU,            syn_t::cFullZStd,        100,  0,  true,  true, false },
			{ "auto_zstd_q100",         comp_sel::cAutoBasisUOrASTCF, syn_t::cFullZStd,        100,  0, false, false,  true },
			{ "auto_arith_q100",        comp_sel::cAutoBasisUOrASTCF, syn_t::cFullArith,       100,  0, false, false,  true },
			{ "auto_hybrid_q100",       comp_sel::cAutoBasisUOrASTCF, syn_t::cHybridArithZStd, 100,  0, false, false,  true },
			{ "auto_zstd_q75_lrdo",     comp_sel::cAutoBasisUOrASTCF, syn_t::cFullZStd,         75, 25, false, false,  true },
			{ "auto_arith_q75_lrdo",    comp_sel::cAutoBasisUOrASTCF, syn_t::cFullArith,        75, 25, false, false,  true },
			{ "auto_hybrid_q75_lrdo",   comp_sel::cAutoBasisUOrASTCF, syn_t::cHybridArithZStd,  75, 25, false, false,  true },
		};

		basisu::job_pool jpool(2);
		const bool have_lrdo = basisu::astc_ldr::is_xuastc_ldr_rdo_supported();

		for (uint32_t ci = 0; (ci < (uint32_t)(sizeof(s_cfgs) / sizeof(s_cfgs[0]))) && (!case_failed()); ci++)
		{
			const enc_cfg& cfg = s_cfgs[ci];
			if (cfg.m_full_only && (!g_opts.full()))
				continue;

			for (uint32_t ii = 0; (ii < (uint32_t)imgs.size()) && (!case_failed()); ii++)
			{
				// In quick tier, run odd-sized image on representative Zstd Q100, Arith Q75, and Hybrid Q75 configs to keep quick snappy.
				if ((!g_opts.full()) && (ii == 2u) && (ci != 0u) && (ci != 4u) && (ci != 5u))
					continue;

				const fast_img& fi = imgs[ii];
				const uint32_t w = fi.m_img.get_width(), h = fi.m_img.get_height();
				const uint32_t nbx = (w + 3) / 4, nby = (h + 3) / 4;

				basisu::basis_compressor_params params;
				if (!params.set_format_mode_and_quality_effort(basis_tex_format::cXUASTC_LDR_4x4, cfg.m_quality, 0))
				{
					case_fail("%s/%s: set_format_mode_and_quality_effort failed", cfg.m_name, fi.m_name);
					break;
				}
				params.set_srgb_options(false);
				params.m_status_output = false;
				params.m_create_ktx2_file = true;
				params.m_multithreading = true;
				params.m_pJob_pool = &jpool;
				params.m_xuastc_ldr_astc_comp_selection = (int)cfg.m_sel;
				params.m_xuastc_ldr_syntax = (int)cfg.m_syn;
				params.m_lrdo_level = have_lrdo ? cfg.m_lrdo : 0;
				params.m_xuastc_ldr_force_disable_subsets = cfg.m_disable_subsets;
				params.m_xuastc_ldr_force_disable_rgb_dual_plane = cfg.m_disable_rgb_dp;
				params.m_source_images.push_back(fi.m_img);

				basisu::basis_compressor comp;
				if ((!comp.init(params)) || (comp.process() != basisu::basis_compressor::cECSuccess))
				{
					case_fail("%s/%s: basis_compressor failed", cfg.m_name, fi.m_name);
					break;
				}
				const bytes& ktx2_bytes = comp.get_output_ktx2_file();
				if (ktx2_bytes.empty())
				{
					case_fail("%s/%s: empty KTX2 output", cfg.m_name, fi.m_name);
					break;
				}

				ktx2_transcoder kt;
				if ((!kt.init(ktx2_bytes.data(), ktx2_bytes.size_u32())) || (!kt.start_transcoding()))
				{
					case_fail("%s/%s: ktx2_transcoder init/start_transcoding failed", cfg.m_name, fi.m_name);
					break;
				}
				if ((kt.get_width() != w) || (kt.get_height() != h) || (kt.get_basis_tex_format() != basis_tex_format::cXUASTC_LDR_4x4))
				{
					case_fail("%s/%s: unexpected KTX2 header (%ux%u fmt=%u)", cfg.m_name, fi.m_name, kt.get_width(), kt.get_height(), (uint32_t)kt.get_basis_tex_format());
					break;
				}

				guarded g_astc, g_rgba;
				g_astc.init((size_t)nbx * nby * 16, 0xCD);
				g_rgba.init((size_t)w * h * 4, 0xCD);
				if (!kt.transcode_image_level(0, 0, 0, g_astc.data(), nbx * nby, tf::cTFASTC_LDR_4x4_RGBA))
				{
					case_fail("%s/%s: transcode to ASTC_LDR_4x4_RGBA failed", cfg.m_name, fi.m_name);
					break;
				}
				if (!g_astc.guard_ok())
				{
					case_fail("%s/%s: ASTC_LDR_4x4_RGBA wrote past guard bytes", cfg.m_name, fi.m_name);
					break;
				}
				if (!kt.transcode_image_level(0, 0, 0, g_rgba.data(), w * h, tf::cTFRGBA32))
				{
					case_fail("%s/%s: transcode to RGBA32 failed", cfg.m_name, fi.m_name);
					break;
				}
				if (!g_rgba.guard_ok())
				{
					case_fail("%s/%s: RGBA32 wrote past guard bytes", cfg.m_name, fi.m_name);
					break;
				}

				const uint32_t chans = fi.m_has_alpha ? 4u : 3u;
				double sse_astc = 0.0, sse_rgba = 0.0;
				const uint8_t* pAstc = g_astc.data();
				const uint8_t* pRgba = g_rgba.data();

				for (uint32_t by = 0; (by < nby) && (!case_failed()); by++)
				{
					for (uint32_t bx = 0; (bx < nbx) && (!case_failed()); bx++)
					{
						const uint8_t* pBlk = pAstc + ((size_t)by * nbx + bx) * 16;
						astc_helpers::log_astc_block lb;
						if (!astc_helpers::unpack_block(pBlk, lb, 4, 4) || lb.m_error_flag)
						{
							case_fail("%s/%s block (%u,%u): unpack_block failed", cfg.m_name, fi.m_name, bx, by);
							break;
						}
						if (!check_xuastc_4x4(lb, cfg.m_name, bx, by, fi.m_name))
							break;
						astc_helpers::astc_block repacked;
						if (!astc_helpers::pack_astc_block(repacked, lb) || (memcmp(&repacked, pBlk, 16) != 0))
						{
							case_fail("%s/%s block (%u,%u): pack_astc_block round-trip failed", cfg.m_name, fi.m_name, bx, by);
							break;
						}
						uint8_t dec_px[16 * 4];
						if (!astc_helpers::decode_block(lb, dec_px, 4, 4, astc_helpers::cDecodeModeLDR8))
						{
							case_fail("%s/%s block (%u,%u): decode_block failed", cfg.m_name, fi.m_name, bx, by);
							break;
						}
						for (uint32_t py = 0; py < 4; py++)
						{
							const uint32_t y = by * 4 + py;
							if (y >= h)
								continue;
							for (uint32_t px = 0; px < 4; px++)
							{
								const uint32_t x = bx * 4 + px;
								if (x >= w)
									continue;
								const basisu::color_rgba& src = fi.m_img(x, y);
								const uint8_t* pD = &dec_px[(py * 4 + px) * 4];
								const uint8_t* pR = &pRgba[((size_t)y * w + x) * 4];
								if (memcmp(pD, pR, 4) != 0)
								{
									case_fail("%s/%s pixel (%u,%u): ASTC decode (%u,%u,%u,%u) != RGBA32 transcode (%u,%u,%u,%u)",
										cfg.m_name, fi.m_name, x, y, pD[0], pD[1], pD[2], pD[3], pR[0], pR[1], pR[2], pR[3]);
									break;
								}
								if ((!fi.m_has_alpha) && ((pD[3] != 255u) || (pR[3] != 255u)))
								{
									case_fail("%s/%s pixel (%u,%u): opaque input decoded alpha %u/%u (expected 255)",
										cfg.m_name, fi.m_name, x, y, pD[3], pR[3]);
									break;
								}
								for (uint32_t c = 0; c < chans; c++)
								{
									const double da = (double)src[c] - (double)pD[c];
									const double dr = (double)src[c] - (double)pR[c];
									sse_astc += da * da;
									sse_rgba += dr * dr;
								}
							}
							if (case_failed())
								break;
						}
					}
				}
				if (case_failed())
					break;

				const double denom = (double)w * h * chans;
				const double psnr_astc = (sse_astc == 0.0) ? 99.0 : (10.0 * log10(255.0 * 255.0 * denom / sse_astc));
				const double psnr_rgba = (sse_rgba == 0.0) ? 99.0 : (10.0 * log10(255.0 * 255.0 * denom / sse_rgba));
				// At q=75 without LRDO (BASISU_SUPPORT_XUASTC_LDR_LRDO=0), the quick 32x32 opaque test image scores ~28.89 dB (vs ~29.8+ dB with LRDO's refit/candidate pass).
				const double opaque_floor = (cfg.m_quality < 100 && !have_lrdo) ? 28.0 : 29.0;
				const double psnr_floor = (cfg.m_disable_subsets || cfg.m_disable_rgb_dp)
					? ((ii == 2u) ? 23.5 : 25.5)
					: ((ii == 0u) ? opaque_floor : ((ii == 1u) ? 28.0 : 25.0));
				vlog("  xuastc_fast_4x4 %s/%s: ASTC %.2f dB, RGBA32 %.2f dB (floor %.1f dB)\n", cfg.m_name, fi.m_name, psnr_astc, psnr_rgba, psnr_floor);
				if ((psnr_astc < psnr_floor) || (psnr_rgba < psnr_floor))
				{
					case_fail("%s/%s: PSNR below %.1f dB (ASTC %.2f dB, RGBA32 %.2f dB)", cfg.m_name, fi.m_name, psnr_floor, psnr_astc, psnr_rgba);
					break;
				}
			}
		}

		case_end();
	}

	// rtenc/bc7_to_astc/reserved_mode: BC7 -> ASTC LDR 4x4 (bc7f::fast_pack_astc(), all bc7_block overloads) on invalid BC7 blocks (reserved mode,
	// first byte 0: all zero, and with the other 15 bytes varied): each returns false, the physical overload with an all-zero block and the logical
	// one with m_error_flag set, and (Debug) no assert: invalid block data is a failure return (basisu.h case 1), never an assert.
	// rtenc/bc7_to_astc/valid: valid BC7 blocks (bc7f encodes of noise, solid, ramp and binary alpha blocks, opaque and with alpha) still pack: both
	// overloads return true, no error flag, valid XUASTC 4x4 + grid_size == 1, and the physical block equals pack_astc_block() of the logical one.
	// Also valid mode 1 blocks with a partition ASTC can't express (the latent path fails), which go through the texel fallback.
	static void check_bc7_to_astc()
	{
		if (case_begin("rtenc/bc7_to_astc/reserved_mode"))
		{
			uint32_t seed = 0x9E3779B9;
			for (uint32_t t = 0; t < 8; t++)
			{
				uint8_t raw[16];
				for (uint32_t i = 0; i < 16; i++)
				{
					seed = seed * 1664525u + 1013904223u;
					raw[i] = (t == 0) ? 0 : (t == 1) ? 0xFF : (uint8_t)(seed >> 24);
				}
				raw[0] = 0;	// reserved mode
				bc7_block blk;
				memcpy(&blk, raw, sizeof(blk));

				astc_helpers::log_astc_block latent;
				latent.clear();
				if (bc7f::fast_pack_astc(blk, latent, nullptr))
					case_fail("block %u: the latent overload returned true", t);

				uint8_t phys[16];
				memset(phys, 0xCD, sizeof(phys));
				static const uint8_t s_zero[16] = { 0 };
				if (bc7f::fast_pack_astc(phys, blk, 0))
					case_fail("block %u: the physical overload returned true", t);
				else if (memcmp(phys, s_zero, 16))
					case_fail("block %u: the physical overload's output isn't zeroed", t);

				astc_helpers::log_astc_block lb;
				lb.clear();
				if (bc7f::fast_pack_astc(lb, blk, 0))
					case_fail("block %u: the logical overload returned true", t);
				else if (!lb.m_error_flag)
					case_fail("block %u: the logical overload didn't set m_error_flag", t);
			}
			case_end();
		}

		if (case_begin("rtenc/bc7_to_astc/valid"))
		{
			basisu::image img = make_noise(16, 8, 23);
			for (uint32_t y = 0; y < 4; y++)
				for (uint32_t x = 0; x < 4; x++)
				{
					img(4 + x, y) = basisu::color_rgba(200, 40, 90, 255);
					img(8 + x, y) = basisu::color_rgba((uint8_t)(x * 80), (uint8_t)(y * 60), 128, 255);
					img(12 + x, y).a = ((x + y) & 2) ? 255 : 0;
					img(x, 4 + y).a = 255;
				}
			uint32_t tested = 0;
			for (uint32_t by = 0; by < 2; by++)
				for (uint32_t bx = 0; bx < 4; bx++)
				{
					color_rgba px[16];
					for (uint32_t y = 0; y < 4; y++)
						for (uint32_t x = 0; x < 4; x++)
						{
							const basisu::color_rgba& c = img(bx * 4 + x, by * 4 + y);
							px[y * 4 + x] = color_rgba(c.r, c.g, c.b, c.a);
						}
					bc7_block blk;
					bc7f::fast_pack_bc7_auto_rgba((uint8_t*)&blk, px, bc7f::cPackBC7FlagDefault);
					if (bc7u::determine_bc7_mode(&blk) < 0)
					{
						case_fail("block %u,%u: bc7f wrote an invalid BC7 block", bx, by);
						continue;
					}
					uint8_t phys[16];
					astc_helpers::log_astc_block lb;
					lb.clear();
					astc_helpers::astc_block pb;
					if (!bc7f::fast_pack_astc(phys, blk, 0))
						case_fail("block %u,%u: the physical overload failed", bx, by);
					else if (!bc7f::fast_pack_astc(lb, blk, 0) || lb.m_error_flag)
						case_fail("block %u,%u: the logical overload failed", bx, by);
					else if (!check_xuastc_4x4(lb, "valid_bc7f", bx, by))
						;
					else if ((!astc_helpers::pack_astc_block(pb, lb)) || memcmp(&pb, phys, 16))
						case_fail("block %u,%u: the physical block isn't pack_astc_block() of the logical one", bx, by);
					tested++;
				}
			if (tested != 8)
				case_fail("tested %u blocks, expected 8", tested);

			// The texel fallback (the overload's BASIST_ASSERT site): valid mode 1 blocks whose 2-subset partition (16, 27, 28, 30, 31) isn't in
			// g_astc_bc7_common_partitions2, so the latent to latent path fails; both public overloads must still pack them (from the texels).
			uint32_t seed = 0x2545F491;
			uint32_t fallbacks = 0;
			for (uint32_t part : { 16u, 27u, 28u, 30u, 31u })
				for (uint32_t k = 0; k < 2; k++)
				{
					uint8_t raw[16];
					for (uint32_t i = 0; i < 16; i++)
					{
						seed = seed * 1664525u + 1013904223u;
						raw[i] = (uint8_t)(seed >> 24);
					}
					raw[0] = (uint8_t)(0x02 | (part << 2));	// mode 1 (bit 1), partition in bits 2-7
					bc7_block blk;
					memcpy(&blk, raw, sizeof(blk));
					astc_helpers::log_astc_block latent;
					latent.clear();
					if (bc7f::fast_pack_astc(blk, latent, nullptr))
					{
						case_fail("mode 1 partition %u: the latent path succeeded (the block doesn't exercise the texel fallback)", part);
						continue;
					}
					uint8_t phys[16];
					astc_helpers::log_astc_block lb;
					lb.clear();
					astc_helpers::astc_block pb;
					if (!bc7f::fast_pack_astc(phys, blk, 0))
						case_fail("mode 1 partition %u: the physical overload failed", part);
					else if (!bc7f::fast_pack_astc(lb, blk, 0) || lb.m_error_flag)
						case_fail("mode 1 partition %u: the logical overload failed", part);
					else if (!check_xuastc_4x4(lb, "valid_fallback", part, k))
						;
					else if ((!astc_helpers::pack_astc_block(pb, lb)) || memcmp(&pb, phys, 16))
						case_fail("mode 1 partition %u: the physical block isn't pack_astc_block() of the logical one", part);
					else
						fallbacks++;
				}
			if (fallbacks != 10)
				case_fail("%u of 10 fallback blocks packed", fallbacks);

			// Unaligned pDst (+1) and pSrc (+1) on bc7f::fast_pack_astc(void*, const color_rgba*, 0) must be bit-identical to aligned.
			for (uint32_t bx = 0; bx < 4; bx++)
			{
				color_rgba aligned_px[16];
				for (uint32_t y = 0; y < 4; y++)
					for (uint32_t x = 0; x < 4; x++)
					{
						const basisu::color_rgba& c = img(bx * 4 + x, y);
						aligned_px[y * 4 + x] = color_rgba(c.r, c.g, c.b, c.a);
					}
				uint8_t aligned_dst[16];
				memset(aligned_dst, 0xCC, sizeof(aligned_dst));
				if (!bc7f::fast_pack_astc(aligned_dst, aligned_px, 0))
				{
					case_fail("unaligned check block %u: aligned fast_pack_astc failed", bx);
					continue;
				}
				std::vector<uint8_t> src_buf(1u + 64u, 0x5A);
				uint8_t dst_buf[16 + 4];
				memset(dst_buf, 0xA5, sizeof(dst_buf));
				memcpy(src_buf.data() + 1, aligned_px, sizeof(aligned_px));
				if (!bc7f::fast_pack_astc(dst_buf + 1, reinterpret_cast<const color_rgba*>(src_buf.data() + 1), 0))
					case_fail("unaligned check block %u: unaligned fast_pack_astc failed", bx);
				else if (memcmp(dst_buf + 1, aligned_dst, 16) != 0)
					case_fail("unaligned check block %u: unaligned fast_pack_astc output differs from aligned", bx);
				else if ((dst_buf[0] != 0xA5u) || (dst_buf[17] != 0xA5u) || (dst_buf[18] != 0xA5u) || (dst_buf[19] != 0xA5u))
					case_fail("unaligned check block %u: unaligned fast_pack_astc overwrote guard bytes", bx);
			}
			case_end();
		}

		// rtenc/bc7_to_astc/random_modes: fuzz every valid BC7 mode (0-7) with deterministic random bit patterns plus targeted Mode 4/5
		// constant-CCS edge cases (index_mode 0/1, rotation 0-3, opaque and non-opaque). Invariant: whenever the latent overload returns true
		// it must produce a packable, unpackable logical ASTC block; and both public overloads (default and PartiallyAnalytical) must always
		// succeed, satisfy XUASTC 4x4 + grid_size == 1, match pack_astc_block(), and unpack + decode cleanly without error flags or Debug asserts.
		if (case_begin("rtenc/bc7_to_astc/random_modes"))
		{
			const uint32_t per_mode = g_opts.full() ? 1000u : 250u;
			uint32_t seed = 0x517CC1B7u;
			auto next_byte = [&seed]() -> uint8_t {
				seed = seed * 1664525u + 1013904223u;
				return (uint8_t)(seed >> 24);
			};

			auto verify_block = [&](const bc7_block& blk, uint32_t mode, uint32_t iter, const char* tag) -> bool {
				astc_helpers::log_astc_block latent;
				latent.clear();
				if (bc7f::fast_pack_astc(blk, latent, nullptr))
				{
					astc_helpers::astc_block pb_lat;
					astc_helpers::log_astc_block up_lat;
					if (latent.m_error_flag)
					{
						case_fail("%s mode %u iter %u: latent overload returned true with m_error_flag set", tag, mode, iter);
						return false;
					}
					if (!check_xuastc_4x4(latent, tag, mode, iter, "latent"))
						return false;
					if (!astc_helpers::pack_astc_block(pb_lat, latent))
					{
						case_fail("%s mode %u iter %u: latent overload returned an unpackable logical ASTC block", tag, mode, iter);
						return false;
					}
					if (!astc_helpers::unpack_block(&pb_lat, up_lat, 4, 4) || up_lat.m_error_flag)
					{
						case_fail("%s mode %u iter %u: latent overload packed to an invalid physical ASTC block", tag, mode, iter);
						return false;
					}
				}

				static const uint32_t s_o45_flags[2] = { 0u, (uint32_t)bc7f::cPackBC7FlagDefaultPartiallyAnalytical };
				static const char* s_o45_names[2] = { "logical", "logical_pa" };
				for (uint32_t fi = 0; fi < 2u; fi++)
				{
					uint8_t phys[16];
					memset(phys, 0xCD, sizeof(phys));
					astc_helpers::log_astc_block lb;
					lb.clear();
					astc_helpers::astc_block pb;
					if (!bc7f::fast_pack_astc(phys, blk, s_o45_flags[fi]))
					{
						case_fail("%s mode %u iter %u (%s): physical overload failed", tag, mode, iter, s_o45_names[fi]);
						return false;
					}
					if (!bc7f::fast_pack_astc(lb, blk, s_o45_flags[fi]) || lb.m_error_flag)
					{
						case_fail("%s mode %u iter %u (%s): logical overload failed", tag, mode, iter, s_o45_names[fi]);
						return false;
					}
					if (!check_xuastc_4x4(lb, tag, mode, iter, s_o45_names[fi]))
						return false;
					if (!astc_helpers::pack_astc_block(pb, lb))
					{
						case_fail("%s mode %u iter %u (%s): logical overload returned an unpackable logical ASTC block", tag, mode, iter, s_o45_names[fi]);
						return false;
					}
					if (memcmp(&pb, phys, 16) != 0)
					{
						case_fail("%s mode %u iter %u (%s): physical overload differs from pack_astc_block(logical)", tag, mode, iter, s_o45_names[fi]);
						return false;
					}
					if (fi == 0u)
					{
						astc_helpers::log_astc_block unpacked;
						uint8_t dec_px[16 * 4];
						if (!astc_helpers::unpack_block(&pb, unpacked, 4, 4) || unpacked.m_error_flag ||
							!astc_helpers::decode_block(unpacked, dec_px, 4, 4, astc_helpers::cDecodeModeLDR8))
						{
							case_fail("%s mode %u iter %u: packed ASTC block failed unpack_block/decode_block", tag, mode, iter);
							return false;
						}
					}
				}
				return true;
			};

			// 1. Uniformly random blocks across all 8 valid BC7 modes (0-7).
			for (uint32_t mode = 0; (mode < 8) && (!case_failed()); mode++)
			{
				const uint8_t low_mask = (uint8_t)((1u << (mode + 1)) - 1u);
				const uint8_t mode_bit = (uint8_t)(1u << mode);
				for (uint32_t it = 0; (it < per_mode) && (!case_failed()); it++)
				{
					uint8_t raw[16];
					for (uint32_t i = 0; i < 16; i++)
						raw[i] = next_byte();
					raw[0] = (uint8_t)((raw[0] & (uint8_t)~low_mask) | mode_bit);
					bc7_block blk;
					memcpy(&blk, raw, sizeof(blk));
					verify_block(blk, mode, it, "rand");
				}
			}

			// 2. Targeted Mode 4 (index_mode 0 & 1) and Mode 5 constant-CCS blocks across all 4 rotations and endpoint alpha values.
			for (uint32_t mode = 4; (mode <= 5) && (!case_failed()); mode++)
			{
				for (uint32_t idx_mode = 0; (idx_mode <= (mode == 4 ? 1u : 0u)) && (!case_failed()); idx_mode++)
				{
					for (uint32_t rot = 0; (rot < 4) && (!case_failed()); rot++)
					{
						for (uint32_t k = 0; (k < 32) && (!case_failed()); k++)
						{
							uint8_t raw[16];
							for (uint32_t i = 0; i < 16; i++)
								raw[i] = next_byte();
							if (mode == 4)
							{
								// Mode 4: bits 0-4=0x10, 5-6=rot, 7=idx_mode, 8-37=RGB(5b*6), 38-49=A(6b*2)
								raw[0] = (uint8_t)(0x10u | (rot << 5) | (idx_mode << 7));
								const uint8_t a6 = (k & 1) ? 0x3Fu : (uint8_t)(next_byte() & 0x3Fu);
								const uint32_t a12 = (uint32_t)a6 | ((uint32_t)a6 << 6);
								// Put a12 at bits 38..49 (byte 4 bits 6-7, byte 5 bits 0-7, byte 6 bits 0-1)
								raw[4] = (uint8_t)((raw[4] & 0x3Fu) | ((a12 & 0x3u) << 6));
								raw[5] = (uint8_t)((a12 >> 2) & 0xFFu);
								raw[6] = (uint8_t)((raw[6] & 0xFCu) | ((a12 >> 10) & 0x3u));
							}
							else
							{
								// Mode 5: bits 0-5=0x20, 6-7=rot, 8-49=RGB(7b*6), 50-65=A(8b*2)
								raw[0] = (uint8_t)(0x20u | (rot << 6));
								const uint8_t a8 = (k & 1) ? 0xFFu : next_byte();
								const uint32_t a16 = (uint32_t)a8 | ((uint32_t)a8 << 8);
								// Put a16 at bits 50..65 (byte 6 bits 2-7, byte 7 bits 0-7, byte 8 bits 0-1)
								raw[6] = (uint8_t)((raw[6] & 0x03u) | ((a16 & 0x3Fu) << 2));
								raw[7] = (uint8_t)((a16 >> 6) & 0xFFu);
								raw[8] = (uint8_t)((raw[8] & 0xFCu) | ((a16 >> 14) & 0x3u));
							}
							bc7_block blk;
							memcpy(&blk, raw, sizeof(blk));
							verify_block(blk, mode, (idx_mode << 8) | (rot << 6) | k, "const_ccs");
						}
					}
				}
			}

			// 3. Random 4x4 pixel blocks (opaque, semi-transparent, binary-alpha, constant-channel, solid) directly through the
			// pixel->ASTC overload across all bc7f presets (including NonAnalytical, ExactOpaqueAlpha, and subsets-disabled):
			// every emitted logical block must succeed, be valid XUASTC LDR 4x4 + grid_size == 1, and pack cleanly.
			static const uint32_t s_pixel_presets[] = {
				bc7f::cPackBC7FlagDefaultFastest,
				bc7f::cPackBC7FlagDefaultFaster,
				bc7f::cPackBC7FlagDefaultFast,
				bc7f::cPackBC7FlagDefault,
				bc7f::cPackBC7FlagDefaultPartiallyAnalytical,
				bc7f::cPackBC7FlagDefaultNonAnalytical,
				bc7f::cPackBC7FlagDefault | bc7f::cPackBC7FlagDisableRGBDualPlane,
				bc7f::cPackBC7FlagDefault | bc7f::cPackBC7FlagExactOpaqueAlpha,
				bc7f::cPackBC7FlagDefaultPartiallyAnalytical | bc7f::cPackBC7FlagExactOpaqueAlpha,
				bc7f::cPackBC7FlagDefault & ~(uint32_t)(bc7f::cPackBC7FlagUse2SubsetsRGB | bc7f::cPackBC7FlagUse2SubsetsRGBA | bc7f::cPackBC7FlagUse3SubsetsRGB),
				0u
			};
			for (uint32_t pi = 0; (pi < (uint32_t)(sizeof(s_pixel_presets) / sizeof(s_pixel_presets[0]))) && (!case_failed()); pi++)
			{
				const uint32_t fl = s_pixel_presets[pi];
				const uint32_t pix_iters = (fl == (uint32_t)bc7f::cPackBC7FlagDefaultNonAnalytical) ? (g_opts.full() ? 64u : 16u) : (g_opts.full() ? 256u : 64u);
				for (uint32_t it = 0; (it < pix_iters) && (!case_failed()); it++)
				{
					color_rgba px[16];
					const uint32_t kind = it & 7u;
					const uint8_t const_a = (kind == 0 || kind == 1) ? 255u : ((kind == 2) ? next_byte() : 0u);
					const uint8_t solid_r = next_byte(), solid_g = next_byte(), solid_b = next_byte();
					for (uint32_t i = 0; i < 16; i++)
					{
						if (kind == 7)
							px[i] = color_rgba(solid_r, solid_g, solid_b, (it & 8) ? 255u : const_a);
						else
						{
							const uint8_t r = next_byte(), g = next_byte(), b = next_byte();
							uint8_t a = (kind <= 2) ? const_a : ((kind == 3) ? ((next_byte() & 1) ? 255u : 0u) : next_byte());
							if (kind == 4)
								px[i] = color_rgba(solid_r, g, b, a);
							else if (kind == 5)
								px[i] = color_rgba((uint8_t)((i & 3) * 80 + (r & 15)), (uint8_t)((i >> 2) * 80 + (g & 15)), b, a);
							else
								px[i] = color_rgba(r, g, b, a);
						}
					}

					uint8_t phys[16];
					memset(phys, 0xCD, sizeof(phys));
					astc_helpers::log_astc_block lb;
					lb.clear();
					astc_helpers::astc_block pb;
					if (!bc7f::fast_pack_astc(phys, px, fl))
					{
						case_fail("pix_preset %u iter %u: physical overload returned false", pi, it);
						break;
					}
					if (!bc7f::fast_pack_astc(lb, px, fl) || lb.m_error_flag)
					{
						case_fail("pix_preset %u iter %u: logical overload returned false or set m_error_flag", pi, it);
						break;
					}
					if (!check_xuastc_4x4(lb, "pix_preset", pi, it, "pixels"))
						break;
					if (!astc_helpers::pack_astc_block(pb, lb) || (memcmp(&pb, phys, 16) != 0))
					{
						case_fail("pix_preset %u iter %u: pack_astc_block failed or differed from physical overload", pi, it);
						break;
					}
					astc_helpers::log_astc_block unpacked;
					uint8_t dec_px[16 * 4];
					if (!astc_helpers::unpack_block(&pb, unpacked, 4, 4) || unpacked.m_error_flag ||
						!astc_helpers::decode_block(unpacked, dec_px, 4, 4, astc_helpers::cDecodeModeLDR8))
					{
						case_fail("pix_preset %u iter %u: packed ASTC block failed unpack_block/decode_block", pi, it);
						break;
					}
				}
			}

			// 4. Random 4x4 pixel blocks encoded by bc7e_scalar across ALL 7 effort presets (ultrafast..slowest),
			// explicitly sweeping m_use_luts (false/true) and m_opaque_settings.m_exact_opaque_alpha (false/true),
			// plus forced single-mode 0-7 (incl. Mode 4/5 rotations and Mode 4 index_selector) -> bc7f::fast_pack_astc().
			bc7e_scalar::bc7e_compress_block_init();
			typedef void (*bc7e_init_fn)(bc7e_scalar::bc7e_compress_block_params*, bool);
			static const bc7e_init_fn s_bc7e_inits[7] = {
				bc7e_scalar::bc7e_compress_block_params_init_ultrafast,
				bc7e_scalar::bc7e_compress_block_params_init_veryfast,
				bc7e_scalar::bc7e_compress_block_params_init_fast,
				bc7e_scalar::bc7e_compress_block_params_init_basic,
				bc7e_scalar::bc7e_compress_block_params_init_slow,
				bc7e_scalar::bc7e_compress_block_params_init_veryslow,
				bc7e_scalar::bc7e_compress_block_params_init_slowest
			};
			static const uint32_t s_bc7e_quick_counts[7] = { 16u, 16u, 16u, 16u, 8u, 8u, 4u };
			static const uint32_t s_bc7e_full_counts[7]  = { 64u, 64u, 64u, 48u, 32u, 24u, 16u };

			for (uint32_t lvl = 0; (lvl < 7u) && (!case_failed()); lvl++)
			{
				bc7e_scalar::bc7e_compress_block_params variants[4];
				for (uint32_t vi = 0; vi < 4u; vi++)
				{
					s_bc7e_inits[lvl](&variants[vi], ((lvl + vi) & 1u) != 0u);
					variants[vi].m_use_luts = ((vi & 1u) != 0u);
					variants[vi].m_opaque_settings.m_exact_opaque_alpha = ((vi & 2u) != 0u);
				}

				const uint32_t iters = g_opts.full() ? s_bc7e_full_counts[lvl] : s_bc7e_quick_counts[lvl];
				for (uint32_t it = 0; (it < iters) && (!case_failed()); it++)
				{
					uint32_t px_u32[16];
					// Even iterations produce opaque blocks (noisy & solid), odd iterations produce alpha/mixed blocks,
					// so even a 4-iteration level hits opaque + alpha across all 4 (m_use_luts, m_exact_opaque_alpha) combos.
					const uint32_t kind = ((it & 1u) == 0u) ? (((it >> 1) & 1u) ? 7u : 0u) : (2u + ((it >> 1) % 5u));
					const uint8_t const_a = (kind == 0u || kind == 7u) ? 255u : ((kind == 2u) ? next_byte() : 0u);
					const uint8_t sr = next_byte(), sg = next_byte(), sb = next_byte();
					for (uint32_t i = 0; i < 16; i++)
					{
						uint8_t rgba[4];
						if (kind == 7u)
						{
							rgba[0] = sr; rgba[1] = sg; rgba[2] = sb; rgba[3] = ((it & 4u) != 0u) ? next_byte() : 255u;
						}
						else
						{
							const uint8_t r = next_byte(), g = next_byte(), b = next_byte();
							const uint8_t a = (kind <= 2u) ? const_a : ((kind == 3u) ? ((next_byte() & 1) ? 255u : 0u) : next_byte());
							rgba[0] = (kind == 4u) ? sr : ((kind == 5u) ? (uint8_t)((i & 3) * 80 + (r & 15)) : r);
							rgba[1] = (kind == 5u) ? (uint8_t)((i >> 2) * 80 + (g & 15)) : g;
							rgba[2] = b;
							rgba[3] = a;
						}
						memcpy(&px_u32[i], rgba, 4);
					}

					uint64_t enc_words[2] = { 0, 0 };
					bc7e_scalar::bc7e_compress_blocks(1, enc_words, px_u32, &variants[it & 3u]);
					bc7_block blk;
					memcpy(&blk, enc_words, sizeof(blk));
					uint32_t mode = 0;
					const uint8_t b0 = reinterpret_cast<const uint8_t*>(&blk)[0];
					while ((mode < 8) && ((b0 & (1u << mode)) == 0))
						mode++;
					verify_block(blk, mode, (lvl << 12) | it, "bc7e_auto");
				}
			}

			// Forced single-mode bc7e_scalar across all 8 modes (0-7), sweeping Mode 4/5 rotations and Mode 4 index_selector.
			bc7e_scalar::bc7e_compress_block_params bc7e_sm;
			bc7e_scalar::bc7e_compress_block_params_init_fast(&bc7e_sm, false);
			const uint32_t sm_iters = g_opts.full() ? 32u : 8u;
			for (uint32_t mode = 0; (mode < 8u) && (!case_failed()); mode++)
			{
				const uint32_t max_rot = (mode == 4u || mode == 5u) ? 4u : 1u;
				const uint32_t max_idx = (mode == 4u) ? 2u : 1u;
				for (uint32_t rot = 0; (rot < max_rot) && (!case_failed()); rot++)
				{
					for (uint32_t idx_sel = 0; (idx_sel < max_idx) && (!case_failed()); idx_sel++)
					{
						for (uint32_t it = 0; (it < sm_iters) && (!case_failed()); it++)
						{
							uint32_t px_u32[16];
							const uint32_t kind = it & 3u;
							const uint8_t const_v = next_byte();
							for (uint32_t i = 0; i < 16; i++)
							{
								uint8_t rgba[4] = { next_byte(), next_byte(), next_byte(), (uint8_t)((kind == 0) ? 255u : ((kind == 1) ? const_v : next_byte())) };
								if (kind == 2)
									rgba[(rot == 0u) ? 3u : (rot - 1u)] = const_v; // force constant CCS channel in Mode 4/5
								memcpy(&px_u32[i], rgba, 4);
							}
							uint64_t enc_words[2] = { 0, 0 };
							bc7e_scalar::bc7e_compress_block_single_mode(enc_words, px_u32, &bc7e_sm, mode, -1, rot, idx_sel);
							bc7_block blk;
							memcpy(&blk, enc_words, sizeof(blk));
							verify_block(blk, mode, (idx_sel << 10) | (rot << 8) | it, "bc7e_mode");
						}
					}
				}
			}

			case_end();
		}

		check_xuastc_fast_4x4();
	}

	// rtenc/bc7_exact_opaque/<default|hq>: BC7 with rt_encode_params::m_bc7_exact_opaque_alpha, on opaque sources (noise 61x37 with alpha 255 as
	// 4 and 3 components, and the natural opaque images): every decoded alpha is 255, the output equals the direct encoder call with
	// bc7f::cPackBC7FlagExactOpaqueAlpha ORed into the quality's preset (and the API with that bc7f bit set directly), and the C API
	// (BT_RT_ENCODE_FLAGS_BC7_EXACT_OPAQUE_ALPHA) gives the same bytes. Without the flag some alpha must decode below 255 (the case proves something).
	static bool capi_encode(const raster& r, tf f, uint32_t rt_flags, uint32_t swizzle, uint32_t bc7f, uint32_t astc, enc_result& res, uint32_t buf_blocks, uint32_t pitch);

	static void check_bc7_exact_opaque(const std::vector<named_image>& nat)
	{
		std::vector<named_image> srcs;
		named_image noise;
		noise.m_name = "noise_61x37";
		noise.m_img = make_noise(61, 37, 17);
		for (uint32_t y = 0; y < noise.m_img.get_height(); y++)
			for (uint32_t x = 0; x < noise.m_img.get_width(); x++)
				noise.m_img(x, y).a = 255;
		srcs.push_back(noise);
		for (const named_image& ni : nat)
		{
			bool opaque = true;
			for (uint32_t y = 0; (y < ni.m_img.get_height()) && opaque; y++)
				for (uint32_t x = 0; x < ni.m_img.get_width(); x++)
					if (ni.m_img(x, y).a != 255)
					{
						opaque = false;
						break;
					}
			if (opaque)
				srcs.push_back(ni);
		}

		for (bool hq : { false, true })
		{
			if (!case_begin("rtenc/bc7_exact_opaque/%s", hq ? "hq" : "default"))
				continue;
			uint64_t below_255_without = 0;
			for (const named_image& ni : srcs)
				for (uint32_t comps : { 4u, 3u })
				{
					const raster r = to_raster(ni.m_img, comps);
					const uint32_t w = r.m_w, h = r.m_h;
					rt_encode_params p = params_q(hq);
					const enc_result e0 = api_encode(r, tf::cTFBC7_RGBA, p);
					rt_encode_params pb = p;	// the bc7f bit set directly
					pb.m_bc7f_flags |= bc7f::cPackBC7FlagExactOpaqueAlpha;
					p.m_bc7_exact_opaque_alpha = true;
					const enc_result e = api_encode(r, tf::cTFBC7_RGBA, p), eb = api_encode(r, tf::cTFBC7_RGBA, pb);
					if ((!e0.m_ok) || (!e.m_ok) || (!eb.m_ok))
					{
						case_fail("%s c%u: the encode failed", ni.m_name.c_str(), comps);
						continue;
					}
					bytes d1, d2;
					ref_encode(tf::cTFBC7_RGBA, pb, expand(r, g_identity), false, false, d1, d2);
					if ((!same_result(e, d1, d2)) || (!same_result(eb, d1, d2)))
						case_fail("%s c%u: differs from the direct encoder call with cPackBC7FlagExactOpaqueAlpha", ni.m_name.c_str(), comps);

					const basisu::image dec = decode(tf::cTFBC7_RGBA, e.m_out, w, h), dec0 = decode(tf::cTFBC7_RGBA, e0.m_out, w, h);
					uint32_t below_255 = 0;
					for (uint32_t y = 0; y < h; y++)
						for (uint32_t x = 0; x < w; x++)
						{
							below_255 += (dec(x, y).a != 255);
							below_255_without += (dec0(x, y).a != 255);
						}
					if (below_255)
						case_fail("%s c%u: %u texels decode with alpha != 255 with the flag", ni.m_name.c_str(), comps, below_255);

					enc_result c;
					if ((!capi_encode(r, tf::cTFBC7_RGBA, (hq ? BT_RT_ENCODE_FLAGS_HIGH_QUALITY : 0) | BT_RT_ENCODE_FLAGS_BC7_EXACT_OPAQUE_ALPHA, BT_RT_ENCODE_SWIZZLE_IDENTITY, 0, 0, c, 0, 0)) ||
						(!same_result(c, e)))
						case_fail("%s c%u: the C API with BT_RT_ENCODE_FLAGS_BC7_EXACT_OPAQUE_ALPHA differs from the C++ API", ni.m_name.c_str(), comps);
				}
			if (!below_255_without)
				case_fail("no texel decodes with alpha != 255 without the flag (the case proves nothing)");
			case_end();
		}
	}

	// Exhaustive 256-value BC2 4-bit alpha rounding & nibble packing verification (all a in 0..255), plus BC1 4-color parity.
	static void check_bc2_alpha_exact()
	{
		if (!case_begin("rtenc/bc2_alpha_exact"))
			return;
		// 16x16 = 256 pixels, one per alpha value 0..255, with distinct RGB values.
		basisu::image img(16, 16);
		for (uint32_t a = 0; a < 256; a++)
			img(a & 15, a >> 4).set((a * 53) & 255, (a * 97 + 17) & 255, (a * 193 + 41) & 255, a);
		const raster r = to_raster(img, 4);
		for (uint32_t fl : { 0u, (uint32_t)cEncodeBC1HighQuality, (uint32_t)cEncodeBC1HigherQuality })
		{
			rt_encode_params p;
			p.m_bc1_flags = fl;
			const enc_result e2 = api_encode(r, tf::cTFBC2_RGBA, p);
			const enc_result e1 = api_encode(r, tf::cTFBC1_RGB, p);
			if ((!e2.m_ok) || (!e1.m_ok) || (e2.m_out.size() != 16 * 16) || (e1.m_out.size() != 16 * 8))
			{
				case_fail("bc1_flags %u: encode failed or wrong size", fl);
				continue;
			}
			expect_bc3_four_color("rtenc/bc2_alpha_exact", tf::cTFBC2_RGBA, e2.m_out);
			// Color half of every BC2 block must be byte-identical to BC1 with the same flags.
			for (uint32_t b = 0; b < 16; b++)
				if (memcmp(&e2.m_out[b * 16 + 8], &e1.m_out[b * 8], 8) != 0)
				{
					case_fail("bc1_flags %u block %u: BC2 color half differs from BC1", fl, b);
					break;
				}
			// Check every raw 4-bit nibble AND unpacked 8-bit alpha for all 256 values 0..255.
			const basisu::image dec = decode(tf::cTFBC2_RGBA, e2.m_out, 16, 16);
			for (uint32_t y = 0; y < 16; y++)
				for (uint32_t x = 0; x < 16; x++)
				{
					const uint32_t a = img(x, y)[3];
					const uint32_t want_q = (uint32_t)lround((double)a / 17.0);
					const uint32_t want_q_int = (a + 8u) / 17u;
					const uint32_t bx = x >> 2, by = y >> 2, lx = x & 3, ly = y & 3;
					const uint32_t tidx = ly * 4 + lx;
					const uint8_t byte_val = e2.m_out[(by * 4 + bx) * 16 + (tidx >> 1)];
					const uint32_t got_q = (tidx & 1) ? (byte_val >> 4) : (byte_val & 0xFu);
					const uint32_t got_a = dec(x, y)[3];
					if ((got_q != want_q) || (got_q != want_q_int) || (got_a != want_q * 17u) || (basisu::iabs((int)got_a - (int)a) > 8))
						case_fail("bc1_flags %u alpha %u at (%u,%u): nibble %u (want %u), decoded %u (want %u)", fl, a, x, y, got_q, want_q, got_a, want_q * 17u);
				}
		}
		case_end();
	}

	static void check_solid()
	{
		static const uint8_t s_colors[][4] = { { 0, 0, 0, 255 }, { 255, 255, 255, 255 }, { 128, 128, 128, 255 }, { 200, 40, 90, 255 }, { 13, 250, 7, 0 },
			{ 66, 99, 180, 128 }, { 255, 0, 255, 1 }, { 1, 2, 3, 254 } };
		for (tf f : g_targets)
		{
			if (!case_begin("rtenc/solid/%s", tname(f)))
				continue;
			// Exact targets: their solid encoders are exact (ASTC void extent, EAC/BC4 solid blocks).
			const bool exact = (f == tf::cTFASTC_LDR_4x4_RGBA) || (f == tf::cTFETC2_EAC_R11) || (f == tf::cTFETC2_EAC_RG11) || (f == tf::cTFBC4_R) || (f == tf::cTFBC5_RG);
			for (const uint8_t* c : s_colors)
				for (uint32_t hq = 0; hq < 2; hq++)
				{
					const basisu::image img = make_solid(18, 13, basisu::color_rgba(c[0], c[1], c[2], c[3]));
					const enc_result e = api_encode(to_raster(img, 4), f, params_q(hq != 0));
					if (!e.m_ok)
					{
						case_fail("color %u,%u,%u,%u: failed", c[0], c[1], c[2], c[3]);
						continue;
					}
					etc1_check("solid", f, e, 18, 13);
					// Every block is the same block.
					const uint32_t bpb = tbytes(f);
					bool same_blocks = true;
					for (size_t o = bpb; same_blocks && (o < e.m_out.size()); o += bpb)
						same_blocks = (!memcmp(&e.m_out[o], &e.m_out[0], bpb)) && ((f != ETC1X2) || (!memcmp(&e.m_out2[o], &e.m_out2[0], bpb)));
					if (!same_blocks)
						case_fail("color %u,%u,%u,%u hq %u: the blocks of a solid image differ", c[0], c[1], c[2], c[3], hq);
					// Decoded: one color (packed channels), exact for the exact targets, and within per-channel tolerance for non-exact targets.
					// BC2: RGB uses BC1 (tol 3), alpha is 4-bit explicit quantized to nearest q*17 (tol <= 8, checked exactly below).
					const int tol = exact ? 0 : ((f == tf::cTFBC7_RGBA) ? 2 : (((f == tf::cTFBC1_RGB) || (f == tf::cTFBC2_RGBA) || (f == tf::cTFBC3_RGBA)) ? 3 : 6));
					uint32_t pairs[4][2];
					const uint32_t n = packed_channels(f, pairs);
					const basisu::image d = decode(f, e.m_out, 18, 13);
					basisu::image d2;
					if (f == ETC1X2)
						d2 = decode(f, e.m_out2, 18, 13);
					bool uniform = true, is_exact = true, alpha_exact = true;
					int max_err = 0;
					for (uint32_t y = 0; y < 13; y++)
						for (uint32_t x = 0; x < 18; x++)
							for (uint32_t k = 0; k < n; k++)
							{
								const bool a_plane = (f == ETC1X2) && (k == 3);
								const uint8_t v = a_plane ? d2(x, y)[1] : d(x, y)[pairs[k][1]], v0 = a_plane ? d2(0, 0)[1] : d(0, 0)[pairs[k][1]];
								uniform = uniform && (v == v0);
								const int err = basisu::iabs((int)v - (int)c[pairs[k][0]]);
								if ((f == tf::cTFBC2_RGBA) && (k == 3))
								{
									const uint8_t want_a = (uint8_t)((((uint32_t)c[3] + 8u) / 17u) * 17u);
									if ((v != want_a) || (err > 8))
										alpha_exact = false;
								}
								else if (err > max_err)
									max_err = err;
								is_exact = is_exact && (err == 0);
								if ((k == 3) && ((f == tf::cTFBC3_RGBA) || (f == tf::cTFETC2_RGBA)) && (v != c[3]))
									alpha_exact = false;
							}
					if (!uniform)
						case_fail("color %u,%u,%u,%u hq %u: a solid image doesn't decode to one color", c[0], c[1], c[2], c[3], hq);
					if ((exact) && (!is_exact))
						case_fail("color %u,%u,%u,%u hq %u: not decoded exactly", c[0], c[1], c[2], c[3], hq);
					if ((!exact) && (max_err > tol))
						case_fail("color %u,%u,%u,%u hq %u: decoded color error %d exceeds tolerance %d", c[0], c[1], c[2], c[3], hq, max_err, tol);
					if (!alpha_exact)
						case_fail("color %u,%u,%u,%u hq %u: the alpha half isn't decoded exactly", c[0], c[1], c[2], c[3], hq);
				}
			case_end();
		}
	}

	// =====================================================================================================================================
	// rtenc/determinism: no hidden state between calls
	// =====================================================================================================================================
	static void check_determinism(const basisu::image& a_img, const basisu::image& b_img)
	{
		if (!case_begin("rtenc/determinism"))
			return;
		const raster a = to_raster(a_img, 4), b = to_raster(b_img, 4);
		for (tf f : g_targets)
			for (uint32_t hq = 0; hq < 2; hq++)
			{
				const enc_result a1 = api_encode(a, f, params_q(hq != 0));
				const enc_result b1 = api_encode(b, f, params_q(hq != 0));
				const enc_result a2 = api_encode(a, f, params_q(hq != 0));
				const enc_result s1 = api_encode(to_raster(make_solid(8, 8, basisu::color_rgba(9, 9, 200, 255)), 4), f, params_q(hq != 0));
				const enc_result a3 = api_encode(a, f, params_q(hq != 0));
				if ((!same_result(a1, a2)) || (!same_result(a1, a3)) || (!b1.m_ok) || (!s1.m_ok))
					case_fail("%s hq %u: a repeated encode differs (after another image)", tname(f), hq);
			}
		case_end();
	}

	// =====================================================================================================================================
	// rtenc/thread/<image>/<target>: opt-in threading == serial, exact task counts
	// =====================================================================================================================================
	// Noise with solid 4x4-aligned patches (the etc1f/etc2f solid memo state is per band, so its hits cross band boundaries differently).
	static basisu::image make_thread_image(uint32_t w, uint32_t h)
	{
		basisu::image img = make_noise(w, h, w * 31 + h);
		lcg g(w + h);
		for (uint32_t by = 0; by < (h + 3) / 4; by++)
			for (uint32_t bx = 0; bx < (w + 3) / 4; bx++)
			{
				if (g.below(3))
					continue;
				const basisu::color_rgba c((uint8_t)g.below(4) * 80, 128, (uint8_t)g.below(2) * 255, (uint8_t)(g.below(2) ? 255 : 77));
				for (uint32_t y = by * 4; y < basisu::minimum(h, by * 4 + 4); y++)
					for (uint32_t x = bx * 4; x < basisu::minimum(w, bx * 4 + 4); x++)
						img(x, y) = c;
			}
		return img;
	}

	static void check_thread_rt()
	{
		std::vector<std::unique_ptr<basisu::job_pool>> job_pools;
		std::vector<std::unique_ptr<counting_pool>> pools;
		job_pools.reserve(NUM_CHROMA_THREAD_COUNTS);
		pools.reserve(NUM_CHROMA_THREAD_COUNTS);
		bool made = false;
		auto ensure_pools = [&]()
		{
			if (!made)
			{
				for (uint32_t t = 0; t < NUM_CHROMA_THREAD_COUNTS; t++)
				{
					job_pools.emplace_back(new basisu::job_pool(g_chroma_thread_counts[t]));
					pools.emplace_back(new counting_pool(*job_pools.back()));
				}
				made = true;
			}
		};

		// quick: 256x260 (64x65 blocks: 8 bands at 2 threads, 33 at 16 with the default limits); --full: also 512x520 and an odd 509x333; --extended: 1024x1024.
		struct sz { uint32_t m_w, m_h; tier m_tier; };
		static const sz s_sizes[] = { { 256, 260, tier::cQuick }, { 512, 520, tier::cFull }, { 509, 333, tier::cFull }, { 1024, 1024, tier::cExtended } };
		for (const sz& z : s_sizes)
		{
			if (z.m_tier > g_opts.m_tier)
				continue;
			const std::string name = "noise_" + std::to_string(z.m_w) + "x" + std::to_string(z.m_h);
			basisu::image img;
			for (tf f : g_targets)
			{
				if (!case_begin("rtenc/thread/%s/%s", name.c_str(), tname(f)))
					continue;
				ensure_pools();
				if (!img.get_width())
					img = make_thread_image(z.m_w, z.m_h);
				const raster r = to_raster(img, 4);
				const uint32_t nbx = (z.m_w + 3) / 4, nby = (z.m_h + 3) / 4;
				for (uint32_t hq = 0; hq < 2; hq++)
				{
					rt_encode_params p = params_q(hq != 0);
					const enc_result serial = api_encode(r, f, p);
					p.m_allow_job_pool = true;
					// The opt-in without a pool: serial.
					const enc_result no_pool = api_encode(r, f, p);
					if ((!serial.m_ok) || (!same_result(serial, no_pool)))
						case_fail("hq %u: the serial encode failed, or m_allow_job_pool without a global pool differs from it", hq);
					for (uint32_t t = 0; t < NUM_CHROMA_THREAD_COUNTS; t++)
					{
						const uint32_t threads = g_chroma_thread_counts[t];
						if ((!g_opts.full()) && (threads != 1) && (threads != 2) && (threads != 16))
							continue;
						counting_pool& pool = *pools[t];
						const uint64_t before = pool.m_tasks;
						enc_result e;
						{
							basisu::transcoder_job_pool_scope scope(&pool);
							e = api_encode(r, f, p);
						}
						const uint64_t tasks = pool.m_tasks - before, expected = rt_encode_bands(nbx, nby, threads);
						vlog("  hq %u, %u threads: %u tasks (expected %u)\n", hq, threads, (uint32_t)tasks, (uint32_t)expected);
						if (!same_result(serial, e))
							case_fail("hq %u, %u threads: the threaded output differs from the serial output", hq, threads);
						if (tasks != expected)
							case_fail("hq %u, %u threads: queued %u tasks, expected %u", hq, threads, (uint32_t)tasks, (uint32_t)expected);
						if ((threads > 1) && (g_rt_default_banding) && (expected < 2))
							case_fail("hq %u, %u threads: the image gives fewer than 2 bands (not threaded)", hq, threads);
					}
				}
				// A padded output pitch (the bands' rows are pitch apart, the gaps untouched) and a 3 component swizzled source, threaded == serial.
				{
					rt_encode_params p = params_q(false);
					p.m_swizzle[0] = 2; p.m_swizzle[1] = 0; p.m_swizzle[2] = 3; p.m_swizzle[3] = 1;
					const raster r3 = to_raster(img, 3);
					const enc_result serial = api_encode(r3, f, p, nbx + 3, 0x5A);
					p.m_allow_job_pool = true;
					counting_pool& pool = *pools[NUM_CHROMA_THREAD_COUNTS - 2];
					const uint64_t before = pool.m_tasks;
					enc_result e;
					{
						basisu::transcoder_job_pool_scope scope(&pool);
						e = api_encode(r3, f, p, nbx + 3, 0x5A);
					}
					if ((!serial.m_ok) || (!same_result(serial, e)))
						case_fail("c3, pitch +3: the threaded output (gaps included) differs from the serial output");
					if (pool.m_tasks - before != rt_encode_bands(nbx, nby, g_chroma_thread_counts[NUM_CHROMA_THREAD_COUNTS - 2]))
						case_fail("c3, pitch +3: wrong task count");
				}
				// Without the opt-in, with a pool: no task, the serial output. With the opt-in, images around the limits queue tasks only as rt_encode_bands() says: by
				// default none for 64 blocks (32x32), 1023 (132x124) and single-row 4096x4 (1024x1 blocks: rows >= num_blocks_y), and for 1024 (128x128) 8 at 2 threads and 16 at 4 and 16.
				{
					counting_pool& pool = *pools[NUM_CHROMA_THREAD_COUNTS - 1];
					const uint64_t before = pool.m_tasks;
					enc_result def;
					{
						basisu::transcoder_job_pool_scope scope(&pool);
						def = api_encode(r, f, rt_encode_params());
					}
					const enc_result def_serial = api_encode(r, f, rt_encode_params());
					if (!same_result(def, def_serial))
						case_fail("with a pool set: the output without the opt-in differs from the serial output");
					if (pool.m_tasks != before)
						case_fail("with a pool set: queued %u tasks without the opt-in", (uint32_t)(pool.m_tasks - before));
				}
				case_end();
			}
		}

		// With the opt-in, images around the limits queue tasks only as rt_encode_bands() says: by default none for 64 blocks (32x32),
		// 1023 (132x124) and single-row 4096x4 (1024x1 blocks: rows >= num_blocks_y), and for 1024 (128x128) 8 at 2 threads and 16 at 4 and 16.
		if (case_begin("rtenc/thread/limits"))
		{
			ensure_pools();
			const bool default_limits = ((BASISU_RT_ENCODE_MIN_THREADED_BLOCKS) == 1024) && ((BASISU_RT_ENCODE_MIN_BLOCKS_PER_BAND) == 64);
			static const struct { uint32_t m_w, m_h, m_tasks2, m_tasks; } s_small[] = { { 32, 32, 0, 0 }, { 132, 124, 0, 0 }, { 128, 128, 8, 16 }, { 4096, 4, 0, 0 } };
			for (const auto& s : s_small)
			{
				const raster small = to_raster(make_thread_image(s.m_w, s.m_h), 4);
				for (tf f : g_targets)
				{
					const enc_result serial = api_encode(small, f, rt_encode_params());
					for (uint32_t t = 0; t < NUM_CHROMA_THREAD_COUNTS; t++)
					{
						const uint32_t threads = g_chroma_thread_counts[t];
						if ((threads != 2) && (threads != 4) && (threads != 16))
							continue;
						counting_pool& pool = *pools[t];
						rt_encode_params p_small;
						p_small.m_allow_job_pool = true;
						const uint64_t before = pool.m_tasks;
						enc_result e;
						{
							basisu::transcoder_job_pool_scope scope(&pool);
							e = api_encode(small, f, p_small);
						}
						const uint64_t expected = rt_encode_bands(s.m_w / 4, s.m_h / 4, threads);
						if (!same_result(e, serial))
							case_fail("%s %ux%u with the opt-in, %u threads: differs from the serial output", tname(f), s.m_w, s.m_h, threads);
						if ((pool.m_tasks - before != expected) || (default_limits && (expected != ((threads == 2) ? s.m_tasks2 : s.m_tasks))))
							case_fail("%s %ux%u with the opt-in, %u threads: queued %u tasks, expected %u", tname(f), s.m_w, s.m_h, threads, (uint32_t)(pool.m_tasks - before), (uint32_t)expected);
					}
				}
			}
			case_end();
		}
	}

	// =====================================================================================================================================
	// rtenc/capi/...: the C API
	// =====================================================================================================================================
	static bool capi_encode(const raster& r, tf f, uint32_t rt_flags, uint32_t swizzle, uint32_t bc7f, uint32_t astc, enc_result& res, uint32_t buf_blocks = 0, uint32_t pitch = 0)
	{
		const uint32_t bpb = tbytes(f);
		if (!buf_blocks)
			buf_blocks = blocks_needed(r.m_w, r.m_h, pitch);
		guarded g1, g2;
		g1.init((size_t)buf_blocks * bpb, 0xCD);
		g2.init((f == ETC1X2) ? (size_t)buf_blocks * bpb : 0, 0xCD);
		if (f == ETC1X2)
			res.m_ok = bt_rt_encode_image_etc1_rgb_a(capi_ptr(r.m_pix.data()), r.m_w, r.m_h, r.m_comps, r.m_pitch, capi_ptr(g1.data()), buf_blocks,
				capi_ptr(g2.data()), buf_blocks, rt_flags, swizzle, bc7f, astc, pitch) != 0;
		else
			res.m_ok = bt_rt_encode_image(capi_ptr(r.m_pix.data()), r.m_w, r.m_h, r.m_comps, r.m_pitch, capi_ptr(g1.data()), buf_blocks, (uint32_t)f,
				rt_flags, swizzle, bc7f, astc, pitch) != 0;
		if ((!g1.guard_ok()) || (!g2.guard_ok()))
			case_fail("%s: bt_rt_encode wrote past the end of its output buffer", tname(f));
		res.m_out = g1.payload();
		if (f == ETC1X2)
			res.m_out2 = g2.payload();
		return res.m_ok;
	}

	static void check_capi_rt()
	{
		const raster r4 = to_raster(make_noise(61, 37, 5), 4), r2 = to_raster(make_noise(61, 37, 6), 2);
		// The documented mapping of the C API's arguments, written out by hand.
		struct flag_case { const char* m_pName; uint32_t m_rt_flags, m_swizzle, m_bc7f, m_astc; };
		static const flag_case s_cases[] = {
			{ "defaults", 0, BT_RT_ENCODE_SWIZZLE_IDENTITY, 0, 0 },
			{ "swizzle_default", 0, BT_RT_ENCODE_SWIZZLE_DEFAULT, 0, 0 },
			{ "swizzle_partial_default", 0, 0xFF02FF00u, 0, 0 },
			{ "swizzle_partial_ra", 0, 0xFFFF03FFu, 0, 0 },
			{ "hq", BT_RT_ENCODE_FLAGS_HIGH_QUALITY, BT_RT_ENCODE_SWIZZLE_IDENTITY, 0, 0 },
			{ "no_full_etc2", BT_RT_ENCODE_FLAGS_NO_FULL_ETC2_ENCODER, BT_RT_ENCODE_SWIZZLE_IDENTITY, 0, 0 },
			{ "hq_no_full_etc2_bc1_higher", BT_RT_ENCODE_FLAGS_HIGH_QUALITY | BT_RT_ENCODE_FLAGS_NO_FULL_ETC2_ENCODER | BT_RT_ENCODE_FLAGS_BC1_HIGHER_QUALITY, BT_RT_ENCODE_SWIZZLE_IDENTITY, 0, 0 },
			{ "bc1_higher", BT_RT_ENCODE_FLAGS_BC1_HIGHER_QUALITY, BT_RT_ENCODE_SWIZZLE_IDENTITY, 0, 0 },
			{ "bc7_exact_opaque_alpha", BT_RT_ENCODE_FLAGS_BC7_EXACT_OPAQUE_ALPHA, BT_RT_ENCODE_SWIZZLE_IDENTITY, 0, 0 },
			{ "hq_bc7_exact_opaque_alpha", BT_RT_ENCODE_FLAGS_HIGH_QUALITY | BT_RT_ENCODE_FLAGS_BC7_EXACT_OPAQUE_ALPHA, BT_RT_ENCODE_SWIZZLE_IDENTITY, 0, 0 },
			{ "bc7f_presets", 0, BT_RT_ENCODE_SWIZZLE_IDENTITY, BT_RT_ENCODE_BC7F_DEFAULT_FASTEST, BT_RT_ENCODE_BC7F_DEFAULT_FAST },
			{ "job_pool", BT_RT_ENCODE_FLAGS_ALLOW_JOB_POOL, BT_RT_ENCODE_SWIZZLE_IDENTITY, 0, 0 },
			{ "swizzle", 0, 0x01020103u, 0, 0 },
			{ "bc7f_astc_flags", BT_RT_ENCODE_FLAGS_HIGH_QUALITY, BT_RT_ENCODE_SWIZZLE_IDENTITY, bc7f::cPackBC7FlagDefaultFast, bc7f::cPackBC7FlagDefaultPartiallyAnalytical } };
		for (tf f : g_targets)
		{
			if (!case_begin("rtenc/capi/%s", tname(f)))
				continue;
			if (!bt_rt_encode_is_format_supported((f == ETC1X2) ? (uint32_t)tf::cTFETC1_RGB : (uint32_t)f))
				case_fail("bt_rt_encode_is_format_supported() returned false");
			for (const flag_case& fc : s_cases)
				for (const raster* pR : { &r4, &r2 })
				{
					rt_encode_params p;
					p.set_high_quality((fc.m_rt_flags & BT_RT_ENCODE_FLAGS_HIGH_QUALITY) != 0);
					if (fc.m_rt_flags & BT_RT_ENCODE_FLAGS_NO_FULL_ETC2_ENCODER)
						p.m_full_etc2 = false;
					if (fc.m_rt_flags & BT_RT_ENCODE_FLAGS_ALLOW_JOB_POOL)
						p.m_allow_job_pool = true;
					if (fc.m_rt_flags & BT_RT_ENCODE_FLAGS_BC1_HIGHER_QUALITY)
						p.m_bc1_flags = cEncodeBC1HigherQuality;
					if (fc.m_rt_flags & BT_RT_ENCODE_FLAGS_BC7_EXACT_OPAQUE_ALPHA)
						p.m_bc7_exact_opaque_alpha = true;
					for (uint32_t i = 0; i < 4; i++)
						p.m_swizzle[i] = (uint8_t)(fc.m_swizzle >> (i * 8));
					if (fc.m_bc7f)
						p.m_bc7f_flags = fc.m_bc7f;
					if (fc.m_astc)
						p.m_astc_bc7f_flags = fc.m_astc;
					const enc_result cpp = api_encode(*pR, f, p);
					enc_result c;
					capi_encode(*pR, f, fc.m_rt_flags, fc.m_swizzle, fc.m_bc7f, fc.m_astc, c);
					if (!same_result(c, cpp))
						case_fail("%s c%u: the C API's output differs from the C++ API's", fc.m_pName, pR->m_comps);
				}
			// BC5 / EAC RG11: verify r2 default == 0x03020300u and != BT_RT_ENCODE_SWIZZLE_IDENTITY, and single-slot identity == identity.
			if ((f == tf::cTFBC5_RG) || (f == tf::cTFETC2_EAC_RG11))
			{
				enc_result c_def, c_ra, c_id;
				capi_encode(r2, f, 0, BT_RT_ENCODE_SWIZZLE_DEFAULT, 0, 0, c_def);
				capi_encode(r2, f, 0, 0x03020300u, 0, 0, c_ra);
				capi_encode(r2, f, 0, BT_RT_ENCODE_SWIZZLE_IDENTITY, 0, 0, c_id);
				if ((!same_result(c_def, c_ra)) || same_result(c_def, c_id))
					case_fail("r2 BT_RT_ENCODE_SWIZZLE_DEFAULT did not match 0x03020300u or unexpectedly matched BT_RT_ENCODE_SWIZZLE_IDENTITY");
				static const uint32_t s_single_id[4] = { 0xFFFFFF00u, 0xFFFF01FFu, 0xFF02FFFFu, 0x03FFFFFFu };
				for (uint32_t slot = 0; slot < 4; slot++)
				{
					enc_result c_slot;
					capi_encode(r2, f, 0, s_single_id[slot], 0, 0, c_slot);
					if (!same_result(c_slot, c_id))
						case_fail("r2 single-slot identity 0x%08X did not match BT_RT_ENCODE_SWIZZLE_IDENTITY", s_single_id[slot]);
				}
			}
			// A padded pitch, with high quality and a swizzle.
			{
				rt_encode_params p;
				p.set_high_quality(true);
				p.m_swizzle[0] = 1; p.m_swizzle[1] = 2; p.m_swizzle[2] = 0; p.m_swizzle[3] = 3;
				const enc_result cpp = api_encode(r4, f, p, 20);
				enc_result c;
				capi_encode(r4, f, BT_RT_ENCODE_FLAGS_HIGH_QUALITY, 0x03000201u, 0, 0, c, 0, 20);
				if (!same_result(c, cpp))
					case_fail("pitch 20, hq, swizzle: the C API's output differs from the C++ API's");
			}
			// BT_RT_ENCODE_FLAGS_ALLOW_JOB_POOL really opts in: with a pool set, the documented task count (and the serial output).
			{
				const raster big = to_raster(make_thread_image(256, 260), 4);
				const enc_result serial = api_encode(big, f, rt_encode_params());
				basisu::job_pool jp(4);
				counting_pool pool(jp);
				enc_result c, c0;
				{
					basisu::transcoder_job_pool_scope scope(&pool);
					capi_encode(big, f, 0, BT_RT_ENCODE_SWIZZLE_IDENTITY, 0, 0, c0);
					if (pool.m_tasks)
						case_fail("without BT_RT_ENCODE_FLAGS_ALLOW_JOB_POOL: queued %u tasks", (uint32_t)pool.m_tasks);
					capi_encode(big, f, BT_RT_ENCODE_FLAGS_ALLOW_JOB_POOL, BT_RT_ENCODE_SWIZZLE_IDENTITY, 0, 0, c);
				}
				if ((!same_result(c, serial)) || (!same_result(c0, serial)) || (pool.m_tasks != rt_encode_bands(64, 65, 4)))
					case_fail("BT_RT_ENCODE_FLAGS_ALLOW_JOB_POOL: %u tasks (expected %u), or the output differs from serial", (uint32_t)pool.m_tasks, rt_encode_bands(64, 65, 4));
			}
			case_end();
		}

		if (case_begin("rtenc/capi/quiet/bt_rt_encode_is_format_supported"))
		{
			for (uint32_t i = 0; i < (uint32_t)tf::cTFTotalTextureFormats + 8; i++)
				if ((bt_rt_encode_is_format_supported(i) != 0) != ((i < (uint32_t)tf::cTFTotalTextureFormats) && basisu_rt_encode_is_format_supported((tf)i)))
					case_fail("bt_rt_encode_is_format_supported(%u) differs from basisu_rt_encode_is_format_supported()", i);
			if (bt_rt_encode_is_format_supported(0xFFFFFFFFu))
				case_fail("0xFFFFFFFF is supported");
			case_end();
		}

		// Misuse: the C API's own rules (records from basisu_wasm_transcoder_api.cpp), and one basisu_rt_encode_image() rule it forwards (from the .inl).
		struct capi_rule { const char* m_pName; bool m_null_src, m_null_dst, m_null_dst2, m_dst_over_32bit; uint32_t m_fmt, m_rt_flags, m_swizzle, m_buf; bool m_forwarded; uint32_t m_bc7f, m_astc; };
		const uint32_t nb = blocks_needed(r4.m_w, r4.m_h, 0);
		const uint64_t src_ptr = capi_ptr(r4.m_pix.data());
		const capi_rule s_rules[] = {
			{ "null_src", true, false, false, false, (uint32_t)tf::cTFBC7_RGBA, 0, BT_RT_ENCODE_SWIZZLE_IDENTITY, nb, false, 0, 0 },
			{ "null_dst", false, true, false, false, (uint32_t)tf::cTFBC7_RGBA, 0, BT_RT_ENCODE_SWIZZLE_IDENTITY, nb, false, 0, 0 },
			{ "null_dst_alpha", false, false, true, false, (uint32_t)tf::cTFBC7_RGBA, 0, BT_RT_ENCODE_SWIZZLE_IDENTITY, nb, false, 0, 0 },
			{ "bad_fmt", false, false, false, false, 99, 0, BT_RT_ENCODE_SWIZZLE_IDENTITY, nb, false, 0, 0 },
			{ "unsupported_fmt", false, false, false, false, (uint32_t)tf::cTFRGBA32, 0, BT_RT_ENCODE_SWIZZLE_IDENTITY, nb, false, 0, 0 },
			{ "unknown_rt_flag", false, false, false, false, (uint32_t)tf::cTFBC7_RGBA, BT_RT_ENCODE_FLAGS_BC7_EXACT_OPAQUE_ALPHA << 1, BT_RT_ENCODE_SWIZZLE_IDENTITY, nb, false, 0, 0 },
			{ "swizzle_byte_4", false, false, false, false, (uint32_t)tf::cTFBC7_RGBA, 0, 0x04020100u, nb, false, 0, 0 },
			{ "swizzle_byte_5", false, false, false, false, (uint32_t)tf::cTFBC7_RGBA, 0, 0x05020100u, nb, false, 0, 0 },
			{ "swizzle_byte_fe", false, false, false, false, (uint32_t)tf::cTFBC7_RGBA, 0, 0xFE020100u, nb, false, 0, 0 },
			{ "bc7f_invalid", false, false, false, false, (uint32_t)tf::cTFBC7_RGBA, 0, BT_RT_ENCODE_SWIZZLE_IDENTITY, nb, false, (uint32_t)bc7f::cPackBC7FlagExactOpaqueAlpha << 1, 0 },
			{ "astc_bc7f_invalid", false, false, false, false, (uint32_t)tf::cTFBC7_RGBA, 0, BT_RT_ENCODE_SWIZZLE_IDENTITY, nb, false, 0, bc7f::cPackBC7FlagUse3SubsetsRGB },
			// wasm32: an offset of 2^32 or more would be truncated to a valid looking pointer (64-bit builds: skipped)
			{ "dst_ofs_over_32bit", false, false, false, true, (uint32_t)tf::cTFBC7_RGBA, 0, BT_RT_ENCODE_SWIZZLE_IDENTITY, nb, false, 0, 0 },
			{ "buffer_small", false, false, false, false, (uint32_t)tf::cTFBC7_RGBA, 0, BT_RT_ENCODE_SWIZZLE_IDENTITY, nb - 1, true, 0, 0 } };
		for (const capi_rule& ru : s_rules)
			for (uint32_t two = 0; two < 2; two++)
			{
				if ((two) && ((!strcmp(ru.m_pName, "bad_fmt")) || (!strcmp(ru.m_pName, "unsupported_fmt"))))
					continue;
				if ((!two) && (!strcmp(ru.m_pName, "null_dst_alpha")))
					continue;
				const char* pCall = two ? "bt_rt_encode_image_etc1_rgb_a" : "bt_rt_encode_image";
				if (!case_begin("rtenc/capi/misuse/%s/%s", ru.m_pName, pCall))
					continue;
				if ((ru.m_dst_over_32bit) && (sizeof(void*) > 4))
				{
					case_skip("a 32-bit pointer rule");
					case_end();
					continue;
				}
				guarded g, g2;
				g.init((size_t)nb * 16, 0x42);
				g2.init((size_t)nb * 16, 0x42);
				const uint64_t r_src = ru.m_null_src ? 0 : src_ptr;
				const uint64_t r_dst = ru.m_null_dst ? 0 : (capi_ptr(g.data()) + (ru.m_dst_over_32bit ? (1ull << 32) : 0ull));
				const uint64_t r_dst2 = ru.m_null_dst2 ? 0 : capi_ptr(g2.data());
				const bool res = two ? (bt_rt_encode_image_etc1_rgb_a(r_src, r4.m_w, r4.m_h, 4, 0, r_dst, ru.m_buf, r_dst2, ru.m_buf, ru.m_rt_flags, ru.m_swizzle, ru.m_bc7f, ru.m_astc, 0) != 0) :
					(bt_rt_encode_image(r_src, r4.m_w, r4.m_h, 4, 0, r_dst, ru.m_buf, ru.m_fmt, ru.m_rt_flags, ru.m_swizzle, ru.m_bc7f, ru.m_astc, 0) != 0);
				if (ru.m_forwarded)
					expect_caller_error("basisu_rt_encode.inl", two ? "basisu_rt_encode_image_etc1_rgb_a" : "basisu_rt_encode_image");
				else
					expect_caller_error("basisu_wasm_transcoder_api.cpp", pCall);
				if (res)
					case_fail("accepted");
				if ((!g.untouched()) || (!g2.untouched()))
					case_fail("an output buffer was written");
				case_end();
			}
	}

	// =====================================================================================================================================
	// rtenc/bc4_6value: independent BC4 spec decoder + pure 8-value oracle verifying zero-regression monotonicity,
	// lossless {0, c, 255}, {0, 255}-only, sse8==0 early-out, < 6/7 gate boundary, non-0/255 mode8 bit-exactness,
	// signed bias edges, stride 1..4 + unaligned pDst, and BC3 combined alpha+color invariants.
	// =====================================================================================================================================
	static void decode_bc4_spec(const uint8_t blk[8], uint8_t out[16])
	{
		const uint32_t a0 = blk[0], a1 = blk[1];
		uint32_t pal[8];
		pal[0] = a0;
		pal[1] = a1;
		if (a0 > a1)
		{
			for (uint32_t k = 1; k <= 6; k++)
				pal[1 + k] = ((7u - k) * a0 + k * a1) / 7u;
		}
		else
		{
			for (uint32_t k = 1; k <= 4; k++)
				pal[1 + k] = ((5u - k) * a0 + k * a1) / 5u;
			pal[6] = 0u;
			pal[7] = 255u;
		}
		uint64_t bits = 0;
		for (uint32_t i = 0; i < 6; i++)
			bits |= (uint64_t)blk[2 + i] << (i * 8u);
		for (uint32_t i = 0; i < 16; i++)
			out[i] = (uint8_t)pal[(bits >> (i * 3u)) & 7u];
	}

	static uint32_t bc4_sse_of(const uint8_t src[16], const uint8_t blk[8])
	{
		uint8_t dec[16];
		decode_bc4_spec(blk, dec);
		uint32_t sse = 0;
		for (uint32_t i = 0; i < 16; i++)
		{
			const int d = (int)src[i] - (int)dec[i];
			sse += (uint32_t)(d * d);
		}
		return sse;
	}

	static uint32_t bc4_oracle_mode8_sse(const uint8_t src[16])
	{
		uint32_t mn = src[0], mx = src[0];
		for (uint32_t i = 1; i < 16; i++)
		{
			mn = basisu::minimum<uint32_t>(mn, src[i]);
			mx = basisu::maximum<uint32_t>(mx, src[i]);
		}
		if (mn == mx)
			return 0u;
		uint32_t pal[8];
		pal[0] = mx;
		pal[1] = mn;
		for (uint32_t k = 1; k <= 6; k++)
			pal[1 + k] = ((7u - k) * mx + k * mn) / 7u;
		uint32_t sse = 0;
		for (uint32_t i = 0; i < 16; i++)
		{
			uint32_t best = UINT32_MAX;
			for (uint32_t k = 0; k < 8; k++)
			{
				const int d = (int)src[i] - (int)pal[k];
				const uint32_t e = (uint32_t)(d * d);
				if (e < best)
					best = e;
			}
			sse += best;
		}
		return sse;
	}

	static void bc4_oracle_mode8_encode(const uint8_t src[16], uint8_t blk[8])
	{
		uint32_t mn = src[0], mx = src[0];
		for (uint32_t i = 1; i < 16; i++)
		{
			mn = basisu::minimum<uint32_t>(mn, src[i]);
			mx = basisu::maximum<uint32_t>(mx, src[i]);
		}
		if (mn == mx)
		{
			blk[0] = (uint8_t)mx;
			blk[1] = (uint8_t)mn;
			memset(blk + 2, 0, 6);
			return;
		}
		const uint32_t delta = mx - mn;
		const int bias = 4 - (int)mn * 14;
		static const uint32_t s_tran[8] = { 1u, 7u, 6u, 5u, 4u, 3u, 2u, 0u };
		uint64_t bits = 0;
		for (uint32_t i = 0; i < 16; i++)
		{
			const int v = (int)src[i] * 14 + bias;
			const uint32_t rank = (uint32_t)((v >= (int)(delta * 13u)) + (v >= (int)(delta * 11u)) + (v >= (int)(delta * 9u)) +
				(v >= (int)(delta * 7u)) + (v >= (int)(delta * 5u)) + (v >= (int)(delta * 3u)) + (v >= (int)delta));
			bits |= (uint64_t)s_tran[rank] << (i * 3u);
		}
		blk[0] = (uint8_t)mx;
		blk[1] = (uint8_t)mn;
		for (uint32_t i = 0; i < 6; i++)
			blk[2 + i] = (uint8_t)(bits >> (i * 8u));
	}

	static void check_bc4_6value()
	{
		if (!case_begin("rtenc/bc4_6value"))
			return;

		// 1. Zero-regression monotonicity + non-0/255 bit-exactness against pure 8-value oracle
		const uint32_t num_blocks = g_opts.full() ? 16384u : 4096u;
		lcg rng(0xBC460001u);
		uint32_t mode6_chosen = 0;
		for (uint32_t b = 0; (b < num_blocks) && (!case_failed()); b++)
		{
			uint8_t px[16];
			const uint32_t cls = b & 7u;
			if (cls == 0)
			{
				// Pure interior [1..254]
				const uint32_t lo = 1u + rng.below(200u);
				const uint32_t span = 1u + rng.below(255u - lo);
				for (uint32_t i = 0; i < 16; i++)
					px[i] = (uint8_t)(lo + rng.below(span));
			}
			else if (cls == 1)
			{
				// Extreme 0 + tight interior cluster
				const uint32_t lo = 40u + rng.below(150u);
				const uint32_t span = 1u + rng.below(60u);
				for (uint32_t i = 0; i < 16; i++)
					px[i] = (rng.below(4u) == 0u) ? 0u : (uint8_t)(lo + rng.below(span));
				px[0] = 0u;
			}
			else if (cls == 2)
			{
				// Extreme 255 + tight interior cluster
				const uint32_t lo = 20u + rng.below(150u);
				const uint32_t span = 1u + rng.below(60u);
				for (uint32_t i = 0; i < 16; i++)
					px[i] = (rng.below(4u) == 0u) ? 255u : (uint8_t)(lo + rng.below(span));
				px[0] = 255u;
			}
			else if (cls == 3)
			{
				// Both 0 and 255 + narrow/medium interior
				const uint32_t lo = 20u + rng.below(120u);
				const uint32_t span = 1u + rng.below(110u);
				for (uint32_t i = 0; i < 16; i++)
				{
					const uint32_t r = rng.below(6u);
					px[i] = (r == 0u) ? 0u : ((r == 1u) ? 255u : (uint8_t)(lo + rng.below(span)));
				}
				px[0] = 0u; px[1] = 255u;
			}
			else if (cls == 4)
			{
				// Wide interior spanning near the 6/7 boundary with 0 and 255
				const uint32_t lo = 1u + rng.below(16u);
				const uint32_t hi = 200u + rng.below(50u);
				for (uint32_t i = 0; i < 16; i++)
				{
					const uint32_t r = rng.below(8u);
					px[i] = (r == 0u) ? 0u : ((r == 1u) ? 255u : (uint8_t)(lo + rng.below(hi - lo + 1u)));
				}
				px[0] = 0u; px[1] = 255u;
			}
			else if (cls == 5)
			{
				// Full uniform random [0..255]
				for (uint32_t i = 0; i < 16; i++)
					px[i] = (uint8_t)rng.below(256u);
			}
			else if (cls == 6)
			{
				// Sparse bimodal / trimodal with occasional 0 or 255
				const uint8_t v0 = (uint8_t)rng.below(256u), v1 = (uint8_t)rng.below(256u), v2 = (uint8_t)rng.below(256u);
				for (uint32_t i = 0; i < 16; i++)
				{
					const uint32_t r = rng.below(3u);
					px[i] = (r == 0u) ? v0 : ((r == 1u) ? v1 : v2);
				}
			}
			else
			{
				// Smooth ramp with extreme outliers
				const uint32_t base = rng.below(128u);
				for (uint32_t i = 0; i < 16; i++)
					px[i] = (uint8_t)(base + i * 7u);
				if (b & 8u) px[0] = 0u;
				if (b & 16u) px[15] = 255u;
			}

			uint8_t blk[8];
			encode_bc4(blk, px, 1);
			const uint32_t sse_got = bc4_sse_of(px, blk);
			const uint32_t sse_m8 = bc4_oracle_mode8_sse(px);
			if (sse_got > sse_m8)
				case_fail("monotonicity block %u (cls %u): encode_bc4 SSE %u > pure mode8 SSE %u", b, cls, sse_got, sse_m8);

			uint32_t mn = px[0], mx = px[0];
			for (uint32_t i = 1; i < 16; i++)
			{
				mn = basisu::minimum<uint32_t>(mn, px[i]);
				mx = basisu::maximum<uint32_t>(mx, px[i]);
			}
			if (blk[0] <= blk[1])
				mode6_chosen++;
			if ((mn >= 1u) && (mx <= 254u) && (mn < mx))
			{
				uint8_t ref8[8];
				bc4_oracle_mode8_encode(px, ref8);
				if ((blk[0] <= blk[1]) || (memcmp(blk, ref8, 8) != 0))
					case_fail("non-0/255 block %u: expected mode8 e0>e1 bit-identical to oracle (got %u,%u vs %u,%u)", b, blk[0], blk[1], ref8[0], ref8[1]);
			}
		}
		if (!mode6_chosen)
			case_fail("6-value mode was never selected across %u blocks", num_blocks);

		// 2. Lossless {0, c, 255} for all c in 1..254: {0, c}, {c, 255}, {0, c, 255} -> e0 == e1 == c, exact 0 SSE
		for (uint32_t c = 1; (c <= 254u) && (!case_failed()); c++)
		{
			for (uint32_t kind = 0; kind < 3u; kind++)
			{
				uint8_t px[16];
				for (uint32_t i = 0; i < 16; i++)
				{
					if (kind == 0u) px[i] = (i & 1u) ? (uint8_t)c : 0u;
					else if (kind == 1u) px[i] = (i & 1u) ? (uint8_t)c : 255u;
					else px[i] = (i % 3u == 0u) ? 0u : ((i % 3u == 1u) ? (uint8_t)c : 255u);
				}
				uint8_t blk[8];
				encode_bc4(blk, px, 1);
				const uint32_t sse = bc4_sse_of(px, blk);
				if ((blk[0] != c) || (blk[1] != c) || (sse != 0u))
					case_fail("lossless {0,%u,255} kind %u: got e0=%u e1=%u sse=%u, expected e0=e1=%u sse=0", c, kind, blk[0], blk[1], sse, c);
			}
		}

		// 3. {0, 255}-only blocks -> e0 == 255, e1 == 0, 0 SSE
		for (uint32_t n255 = 1; n255 <= 15u; n255++)
		{
			uint8_t px[16];
			for (uint32_t i = 0; i < 16; i++)
				px[i] = (i < n255) ? 255u : 0u;
			uint8_t blk[8];
			encode_bc4(blk, px, 1);
			const uint32_t sse = bc4_sse_of(px, blk);
			if ((blk[0] != 255u) || (blk[1] != 0u) || (sse != 0u))
				case_fail("{0,255}-only (%u of 255): got e0=%u e1=%u sse=%u, expected 255,0,0", n255, blk[0], blk[1], sse);
		}

		// 4. sse8 == 0 early-out: /7-grid blocks containing 0 and/or 255 (including blocks that pass the < 6/7 gate into sse_tiebreak) -> exact 0 SSE
		static const uint8_t s_grid7[][16] = {
			{ 0, 36, 72, 109, 145, 182, 218, 255, 255, 218, 182, 145, 109, 72, 36, 0 },
			{ 0, 31, 46, 62, 77, 93, 109, 0, 109, 93, 77, 62, 46, 31, 0, 109 },
			{ 115, 135, 155, 175, 195, 215, 255, 255, 215, 195, 175, 155, 135, 115, 255, 115 },
			{ 0, 10, 20, 30, 40, 50, 60, 70, 0, 10, 20, 30, 40, 50, 60, 70 },
			{ 185, 195, 205, 215, 225, 235, 245, 255, 255, 245, 235, 225, 215, 205, 195, 185 }
		};
		for (uint32_t gi = 0; gi < BASISU_ARRAY_SIZE(s_grid7); gi++)
		{
			uint8_t blk[8];
			encode_bc4(blk, s_grid7[gi], 1);
			const uint32_t sse = bc4_sse_of(s_grid7[gi], blk);
			if (sse != 0u)
				case_fail("sse8==0 /7-grid case %u: got sse=%u (e0=%u e1=%u), expected 0", gi, sse, blk[0], blk[1]);
			if ((gi == 0u) && ((blk[0] != 255u) || (blk[1] != 0u)))
				case_fail("sse8==0 full /7-grid: got e0=%u e1=%u, expected 255,0", blk[0], blk[1]);
		}

		// 5. Gate < 6/7 boundary:
		//    [0, 255] with interior [1, 220]: 219*7=1533 >= 255*6=1530 -> 8-value mode (e0=255, e1=0)
		//    [0, 255] with interior [1, 219] on exact /5 grid: 218*7=1526 < 1530, sse6=0 < sse8 -> 6-value mode (e0=1, e1=219, 0 SSE)
		{
			const uint8_t blk_gate_hi[16] = { 0, 1, 44, 88, 131, 175, 220, 255, 0, 1, 44, 88, 131, 175, 220, 255 };
			const uint8_t blk_gate_lo[16] = { 0, 1, 44, 88, 131, 175, 219, 255, 0, 1, 44, 88, 131, 175, 219, 255 };
			uint8_t enc_hi[8], enc_lo[8];
			encode_bc4(enc_hi, blk_gate_hi, 1);
			encode_bc4(enc_lo, blk_gate_lo, 1);
			if ((enc_hi[0] != 255u) || (enc_hi[1] != 0u))
				case_fail("gate boundary [1,220]: expected 8-val (255,0), got (%u,%u)", enc_hi[0], enc_hi[1]);
			const uint32_t sse_lo = bc4_sse_of(blk_gate_lo, enc_lo);
			if ((enc_lo[0] != 1u) || (enc_lo[1] != 219u) || (sse_lo != 0u))
				case_fail("gate boundary [1,219]: expected 6-val (1,219) sse=0, got (%u,%u) sse=%u", enc_lo[0], enc_lo[1], sse_lo);
		}

		// 6. Signed bias edge: {254, 255}, {0, 1}, {0, 1, 2}, {253, 254, 255} -> exact 0 SSE
		static const uint8_t s_edges[][16] = {
			{ 254, 255, 254, 255, 255, 254, 255, 254, 254, 254, 255, 255, 254, 255, 254, 255 },
			{ 0, 1, 0, 1, 1, 0, 1, 0, 0, 0, 1, 1, 0, 1, 0, 1 },
			{ 0, 1, 2, 0, 1, 2, 0, 1, 2, 0, 1, 2, 0, 1, 2, 1 },
			{ 253, 254, 255, 253, 254, 255, 253, 254, 255, 253, 254, 255, 253, 254, 255, 254 }
		};
		for (uint32_t ei = 0; ei < BASISU_ARRAY_SIZE(s_edges); ei++)
		{
			uint8_t blk[8];
			encode_bc4(blk, s_edges[ei], 1);
			const uint32_t sse = bc4_sse_of(s_edges[ei], blk);
			if (sse != 0u)
				case_fail("signed bias edge %u: got sse=%u (e0=%u e1=%u), expected 0", ei, sse, blk[0], blk[1]);
		}

		// 7. stride = 1, 2, 3, 4 bit-exactness & unaligned pDst (dst + 1..7)
		static const uint8_t s_stride_blks[][16] = {
			{ 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99 },
			{ 0, 128, 255, 128, 0, 255, 128, 0, 255, 128, 0, 255, 128, 0, 255, 128 },
			{ 0, 255, 0, 255, 255, 0, 255, 0, 0, 255, 255, 0, 255, 0, 0, 255 },
			{ 0, 50, 70, 90, 110, 130, 150, 255, 0, 50, 70, 90, 110, 130, 150, 255 },
			{ 10, 25, 40, 60, 85, 110, 140, 180, 200, 215, 230, 240, 15, 55, 125, 220 }
		};
		for (uint32_t si = 0; si < BASISU_ARRAY_SIZE(s_stride_blks); si++)
		{
			uint8_t ref[8];
			encode_bc4(ref, s_stride_blks[si], 1);
			for (uint32_t stride = 1; stride <= 4u; stride++)
			{
				uint8_t strided[16 * 4];
				memset(strided, 0x5A, sizeof(strided));
				for (uint32_t i = 0; i < 16; i++)
					strided[i * stride] = s_stride_blks[si][i];
				for (uint32_t ofs = 0; ofs < 8u; ofs++)
				{
					uint8_t dst_buf[16];
					memset(dst_buf, 0xA5, sizeof(dst_buf));
					encode_bc4(dst_buf + ofs, strided, stride);
					if (memcmp(dst_buf + ofs, ref, 8) != 0)
						case_fail("stride=%u dst+%u blk %u: output differs from aligned stride=1", stride, ofs, si);
					bool guards_ok = true;
					for (uint32_t gi = 0; gi < 16u; gi++)
						if ((gi < ofs) || (gi >= ofs + 8u))
							guards_ok = guards_ok && (dst_buf[gi] == 0xA5u);
					if (!guards_ok)
						case_fail("stride=%u dst+%u blk %u: overwrote guard bytes", stride, ofs, si);
				}
			}
		}

		// 8. BC3 combined invariant: {0, 128, 255} alpha + solid black/white/mid/varying RGB via basisu_rt_encode_image(cTFBC3_RGBA)
		{
			basisu::image img(16, 4);
			for (uint32_t bx = 0; bx < 4; bx++)
			{
				for (uint32_t y = 0; y < 4; y++)
				{
					for (uint32_t x = 0; x < 4; x++)
					{
						const uint32_t i = y * 4 + x;
						const uint8_t a = (i % 3u == 0u) ? 0u : ((i % 3u == 1u) ? 128u : 255u);
						if (bx == 0) img(bx * 4 + x, y).set(0, 0, 0, a);
						else if (bx == 1) img(bx * 4 + x, y).set(255, 255, 255, a);
						else if (bx == 2) img(bx * 4 + x, y).set(100, 150, 200, a);
						else img(bx * 4 + x, y).set((uint8_t)(i * 17u), (uint8_t)(255u - i * 17u), (uint8_t)(40u + i * 11u), a);
					}
				}
			}
			const raster r = to_raster(img, 4);
			const enc_result res = api_encode(r, tf::cTFBC3_RGBA, rt_encode_params());
			if ((!res.m_ok) || (res.m_out.size() != 4u * 16u))
				case_fail("BC3 combined: encode failed");
			else
			{
				for (uint32_t bx = 0; bx < 4; bx++)
				{
					const uint8_t* pBlk = &res.m_out[(size_t)bx * 16];
					uint8_t src_a[16];
					for (uint32_t y = 0; y < 4; y++)
						for (uint32_t x = 0; x < 4; x++)
							src_a[y * 4 + x] = img(bx * 4 + x, y).a;
					const uint32_t a_sse = bc4_sse_of(src_a, pBlk);
					if ((pBlk[0] != 128u) || (pBlk[1] != 128u) || (a_sse != 0u))
						case_fail("BC3 combined block %u: alpha half expected 6-val (128,128) sse=0, got (%u,%u) sse=%u", bx, pBlk[0], pBlk[1], a_sse);
					const uint32_t c0 = (uint32_t)pBlk[8] | ((uint32_t)pBlk[9] << 8);
					const uint32_t c1 = (uint32_t)pBlk[10] | ((uint32_t)pBlk[11] << 8);
					if (c0 <= c1)
						case_fail("BC3 combined block %u: color half violated strict c0 > c1 (c0=0x%04X c1=0x%04X)", bx, c0, c1);
				}
			}
		}

		case_end();
	}

	// =====================================================================================================================================
	// rtenc/bc1_invariants: strict 4-color c0 > c1 across solid/edge/singular/anti-correlated/UseSelectors blocks,
	// D_dx10cap single-color accuracy (<= 2), and unaligned pPixels (+1..+3) / pDst (+1..+7) bit-exactness.
	// =====================================================================================================================================
	static void decode_bc1_4color(const uint8_t blk[8], uint8_t out_rgb[16][3], uint16_t& c0_out, uint16_t& c1_out)
	{
		c0_out = (uint16_t)((uint32_t)blk[0] | ((uint32_t)blk[1] << 8));
		c1_out = (uint16_t)((uint32_t)blk[2] | ((uint32_t)blk[3] << 8));
		uint32_t pal[4][3];
		auto unpack565 = [](uint16_t c, uint32_t dst[3])
		{
			const uint32_t r5 = (c >> 11) & 31u, g6 = (c >> 5) & 63u, b5 = c & 31u;
			dst[0] = (r5 << 3) | (r5 >> 2);
			dst[1] = (g6 << 2) | (g6 >> 4);
			dst[2] = (b5 << 3) | (b5 >> 2);
		};
		unpack565(c0_out, pal[0]);
		unpack565(c1_out, pal[1]);
		for (uint32_t ch = 0; ch < 3; ch++)
		{
			pal[2][ch] = (2u * pal[0][ch] + pal[1][ch]) / 3u;
			pal[3][ch] = (pal[0][ch] + 2u * pal[1][ch]) / 3u;
		}
		const uint32_t sels = (uint32_t)blk[4] | ((uint32_t)blk[5] << 8) | ((uint32_t)blk[6] << 16) | ((uint32_t)blk[7] << 24);
		for (uint32_t i = 0; i < 16; i++)
		{
			const uint32_t s = (sels >> (i * 2u)) & 3u;
			out_rgb[i][0] = (uint8_t)pal[s][0];
			out_rgb[i][1] = (uint8_t)pal[s][1];
			out_rgb[i][2] = (uint8_t)pal[s][2];
		}
	}

	static void check_bc1_invariants()
	{
		if (!case_begin("rtenc/bc1_invariants"))
			return;

		// 1. All 256 solid grays, pure R, pure G, pure B (incl. (0,0,0) and (255,255,255)): strict c0 > c1 and decoded within <= 2
		for (uint32_t mode = 0; (mode < 4u) && (!case_failed()); mode++)
		{
			for (uint32_t v = 0; v < 256u; v++)
			{
				const uint8_t tr = (mode == 0u || mode == 1u) ? (uint8_t)v : 0u;
				const uint8_t tg = (mode == 0u || mode == 2u) ? (uint8_t)v : 0u;
				const uint8_t tb = (mode == 0u || mode == 3u) ? (uint8_t)v : 0u;
				uint8_t px[64];
				for (uint32_t i = 0; i < 16; i++)
				{
					px[i * 4 + 0] = tr; px[i * 4 + 1] = tg; px[i * 4 + 2] = tb; px[i * 4 + 3] = 255u;
				}
				uint8_t blk[8];
				encode_bc1(blk, px, 0u);
				uint8_t dec[16][3];
				uint16_t c0 = 0, c1 = 0;
				decode_bc1_4color(blk, dec, c0, c1);
				if (c0 <= c1)
				{
					case_fail("solid (%u,%u,%u): violated strict c0 > c1 (c0=0x%04X c1=0x%04X)", tr, tg, tb, c0, c1);
					break;
				}
				for (uint32_t i = 0; i < 16; i++)
				{
					const int dr = basisu::iabs((int)dec[i][0] - (int)tr);
					const int dg = basisu::iabs((int)dec[i][1] - (int)tg);
					const int db = basisu::iabs((int)dec[i][2] - (int)tb);
					if ((dr > 2) || (dg > 2) || (db > 2))
					{
						case_fail("solid (%u,%u,%u): decoded (%u,%u,%u) error (%d,%d,%d) > 2", tr, tg, tb, dec[i][0], dec[i][1], dec[i][2], dr, dg, db);
						break;
					}
				}
			}
		}

		// 2. Diverse edge classes across all flags {0, HQ, HigherQ, HQ|HigherQ}
		static const uint32_t s_bc1_flags[] = {
			0u,
			basist::cEncodeBC1HighQuality,
			basist::cEncodeBC1HigherQuality,
			basist::cEncodeBC1HighQuality | basist::cEncodeBC1HigherQuality
		};
		auto check_block_all_flags = [](const uint8_t px[64], const char* pTag, uint32_t idx)
		{
			for (uint32_t fl : s_bc1_flags)
			{
				uint8_t blk[8];
				encode_bc1(blk, px, fl);
				const uint32_t c0 = (uint32_t)blk[0] | ((uint32_t)blk[1] << 8);
				const uint32_t c1 = (uint32_t)blk[2] | ((uint32_t)blk[3] << 8);
				if (c0 <= c1)
				{
					case_fail("%s #%u (flags %u): violated strict c0 > c1 (c0=0x%04X c1=0x%04X)", pTag, idx, fl, c0, c1);
					return;
				}
			}
		};

		// smax in {0, 1, 2, 3, 24, 25, 255}
		static const uint32_t s_smax[] = { 0u, 1u, 2u, 3u, 24u, 25u, 255u };
		static const uint8_t s_bases[] = { 0u, 1u, 64u, 128u, 230u };
		for (uint32_t si = 0; (si < BASISU_ARRAY_SIZE(s_smax)) && (!case_failed()); si++)
		{
			const uint32_t sm = s_smax[si];
			for (uint32_t bi = 0; bi < BASISU_ARRAY_SIZE(s_bases); bi++)
			{
				const uint32_t base = (sm == 255u) ? 0u : basisu::minimum<uint32_t>(s_bases[bi], 255u - sm);
				uint8_t px[64];
				for (uint32_t i = 0; i < 16; i++)
				{
					const uint32_t v = base + ((i * sm) / 15u);
					px[i * 4 + 0] = (uint8_t)v;
					px[i * 4 + 1] = (uint8_t)v;
					px[i * 4 + 2] = (uint8_t)v;
					px[i * 4 + 3] = 255u;
				}
				check_block_all_flags(px, "smax", sm * 10u + bi);
			}
		}

		// Constant-channel singularities (sr==0, sg==0, sb==0, and 2 constant channels)
		for (uint32_t mask = 1; (mask < 7u) && (!case_failed()); mask++)
		{
			uint8_t px[64];
			for (uint32_t i = 0; i < 16; i++)
			{
				const uint8_t ramp = (uint8_t)(i * 17u);
				px[i * 4 + 0] = (mask & 1u) ? 123u : ramp;
				px[i * 4 + 1] = (mask & 2u) ? 77u : (uint8_t)(255u - ramp);
				px[i * 4 + 2] = (mask & 4u) ? 201u : ramp;
				px[i * 4 + 3] = 255u;
			}
			check_block_all_flags(px, "const_ch", mask);
		}

		// Anti-correlated blocks (R = 255 - G with sr == sg hitting C*e_k, plus G = 255 - B and R = 255 - B)
		for (uint32_t pair = 0; (pair < 3u) && (!case_failed()); pair++)
		{
			uint8_t px[64];
			for (uint32_t i = 0; i < 16; i++)
			{
				const uint8_t t = (uint8_t)(i * 17u);
				const uint8_t inv = (uint8_t)(255u - t);
				px[i * 4 + 0] = (pair == 0u || pair == 2u) ? t : 128u;
				px[i * 4 + 1] = (pair == 0u) ? inv : ((pair == 1u) ? t : 128u);
				px[i * 4 + 2] = (pair == 1u || pair == 2u) ? inv : 128u;
				px[i * 4 + 3] = 255u;
			}
			check_block_all_flags(px, "anti_corr", pair);
		}

		// Collapsed 1-pass LS blocks (15 identical pixels + 1 tiny outlier, and 2-point near-degenerate blocks)
		for (uint32_t k = 0; (k < 16u) && (!case_failed()); k++)
		{
			uint8_t px[64];
			const uint8_t b0 = (uint8_t)(k * 16u);
			for (uint32_t i = 0; i < 16; i++)
			{
				px[i * 4 + 0] = b0; px[i * 4 + 1] = b0; px[i * 4 + 2] = b0; px[i * 4 + 3] = 255u;
			}
			px[0] = (uint8_t)(b0 + ((b0 < 254u) ? 1u : 0u));
			px[1] = (uint8_t)(b0 + ((b0 < 252u) ? 3u : 0u));
			check_block_all_flags(px, "collapsed_ls", k);
		}

		// Random blocks
		lcg rng(0xBC101234u);
		const uint32_t num_rand = g_opts.full() ? 256u : 64u;
		for (uint32_t b = 0; (b < num_rand) && (!case_failed()); b++)
		{
			uint8_t px[64];
			for (uint32_t i = 0; i < 64; i++)
				px[i] = (uint8_t)rng.below(256u);
			check_block_all_flags(px, "random", b);
		}

		// 3. cEncodeBC1UseSelectors with all-0/1/2/3/2-sel/random selectors across solid, low-var, anti-correlated, random blocks
		static const uint32_t s_sel_words[] = {
			0x00000000u, 0x55555555u, 0xAAAAAAAAu, 0xFFFFFFFFu,
			0x55550000u, 0xAAAA0000u, 0xFFFF5555u, 0x1B4E9C27u, 0xE4D2B103u
		};
		for (uint32_t cls = 0; (cls < 4u) && (!case_failed()); cls++)
		{
			uint8_t px[64];
			for (uint32_t i = 0; i < 16; i++)
			{
				if (cls == 0u) { px[i * 4 + 0] = 0u; px[i * 4 + 1] = 0u; px[i * 4 + 2] = 0u; }
				else if (cls == 1u) { px[i * 4 + 0] = 128u; px[i * 4 + 1] = 128u; px[i * 4 + 2] = (uint8_t)(128u + (i & 1u)); }
				else if (cls == 2u) { px[i * 4 + 0] = (uint8_t)(i * 17u); px[i * 4 + 1] = (uint8_t)(255u - i * 17u); px[i * 4 + 2] = 64u; }
				else { px[i * 4 + 0] = (uint8_t)rng.below(256u); px[i * 4 + 1] = (uint8_t)rng.below(256u); px[i * 4 + 2] = (uint8_t)rng.below(256u); }
				px[i * 4 + 3] = 255u;
			}
			for (uint32_t sw : s_sel_words)
			{
				for (uint32_t fl : s_bc1_flags)
				{
					uint8_t blk[8] = { 1, 0, 0, 0, (uint8_t)sw, (uint8_t)(sw >> 8), (uint8_t)(sw >> 16), (uint8_t)(sw >> 24) };
					encode_bc1(blk, px, fl | basist::cEncodeBC1UseSelectors);
					const uint32_t c0 = (uint32_t)blk[0] | ((uint32_t)blk[1] << 8);
					const uint32_t c1 = (uint32_t)blk[2] | ((uint32_t)blk[3] << 8);
					if (c0 <= c1)
					{
						case_fail("UseSelectors cls=%u sw=0x%08X fl=%u: violated strict c0 > c1 (c0=0x%04X c1=0x%04X)", cls, sw, fl, c0, c1);
						break;
					}
				}
			}
		}

		// 4. Unaligned pPixels (+1, +2, +3) AND unaligned pDst (+1..+7) bit-exactness across all flags + UseSelectors
		static const uint32_t s_unaligned_flags[] = {
			0u,
			basist::cEncodeBC1HighQuality,
			basist::cEncodeBC1HigherQuality,
			basist::cEncodeBC1HighQuality | basist::cEncodeBC1HigherQuality,
			basist::cEncodeBC1UseSelectors
		};
		for (uint32_t cls = 0; (cls < 5u) && (!case_failed()); cls++)
		{
			uint8_t px[64];
			for (uint32_t i = 0; i < 16; i++)
			{
				if (cls == 0u) { px[i * 4 + 0] = 42u; px[i * 4 + 1] = 173u; px[i * 4 + 2] = 211u; }
				else if (cls == 1u) { px[i * 4 + 0] = (uint8_t)(100u + (i & 1u)); px[i * 4 + 1] = (uint8_t)(100u + ((i >> 1) & 1u)); px[i * 4 + 2] = 100u; }
				else if (cls == 2u) { px[i * 4 + 0] = (uint8_t)(80u + i); px[i * 4 + 1] = (uint8_t)(120u + i); px[i * 4 + 2] = 160u; }
				else if (cls == 3u) { px[i * 4 + 0] = (uint8_t)(i * 17u); px[i * 4 + 1] = (uint8_t)(255u - i * 17u); px[i * 4 + 2] = 90u; }
				else { px[i * 4 + 0] = (uint8_t)rng.below(256u); px[i * 4 + 1] = (uint8_t)rng.below(256u); px[i * 4 + 2] = (uint8_t)rng.below(256u); }
				px[i * 4 + 3] = 255u;
			}
			for (uint32_t fl : s_unaligned_flags)
			{
				const uint64_t seed_blk = 0x1B4E9C2700000001ull;
				uint8_t ref[8];
				memcpy(ref, &seed_blk, 8);
				encode_bc1(ref, px, fl);
				for (uint32_t src_ofs = 1; src_ofs <= 3u; src_ofs++)
				{
					std::vector<uint8_t> src_buf(src_ofs + 64u, 0xCC);
					memcpy(src_buf.data() + src_ofs, px, 64);
					for (uint32_t dst_ofs = 1; dst_ofs <= 7u; dst_ofs++)
					{
						uint8_t dst_buf[16];
						memset(dst_buf, 0xA5, sizeof(dst_buf));
						memcpy(dst_buf + dst_ofs, &seed_blk, 8);
						encode_bc1(dst_buf + dst_ofs, src_buf.data() + src_ofs, fl);
						if (memcmp(dst_buf + dst_ofs, ref, 8) != 0)
							case_fail("unaligned cls=%u fl=%u src+%u dst+%u: differs from aligned", cls, fl, src_ofs, dst_ofs);
						bool guards_ok = true;
						for (uint32_t gi = 0; gi < 16u; gi++)
							if ((gi < dst_ofs) || (gi >= dst_ofs + 8u))
								guards_ok = guards_ok && (dst_buf[gi] == 0xA5u);
						if (!guards_ok)
							case_fail("unaligned cls=%u fl=%u src+%u dst+%u: overwrote guard bytes", cls, fl, src_ofs, dst_ofs);
					}
				}
			}
		}

		case_end();
	}

	// The natural images of the psnr cases (test_files/): quick: 256x192 crops of kodim23 and bicycle_alpha; --full: also kodim01, kodim23, bicycle_alpha and
	// alpha0; --extended: also kodim03, kodim08 and kodim18 (the images PLAN 11 measured).
	static std::vector<named_image> natural_images()
	{
		std::vector<named_image> v;
		const std::string dir = test_files_dir();
		if (!dir.size())
		{
			if (!g_opts.m_list)
				setup_fail("test_files/ not found (rtenc psnr images)");
			return v;
		}
		struct src { const char* m_pFile; const char* m_pName; tier m_tier; uint32_t m_crop_w, m_crop_h; };
		static const src s_srcs[] = {
			{ "kodim23.png", "kodim23_crop", tier::cQuick, 256, 192 }, { "bicycle_alpha.qoi", "bicycle_alpha_crop", tier::cQuick, 256, 192 },
			{ "kodim01.png", "kodim01", tier::cFull, 0, 0 }, { "kodim23.png", "kodim23", tier::cFull, 0, 0 }, { "bicycle_alpha.qoi", "bicycle_alpha", tier::cFull, 0, 0 },
			{ "alpha0.png", "alpha0", tier::cFull, 0, 0 },
			{ "kodim03.png", "kodim03", tier::cExtended, 0, 0 }, { "kodim08.png", "kodim08", tier::cExtended, 0, 0 }, { "kodim18.png", "kodim18", tier::cExtended, 0, 0 } };
		for (const src& s : s_srcs)
		{
			if (s.m_tier > g_opts.m_tier)
				continue;
			named_image ni;
			ni.m_name = s.m_pName;
			if (!basisu::load_image(dir + "/" + s.m_pFile, ni.m_img))
			{
				setup_fail("can't load test_files/%s (rtenc psnr images)", s.m_pFile);
				continue;
			}
			if (s.m_crop_w)
				ni.m_img.crop(basisu::minimum(s.m_crop_w, ni.m_img.get_width()), basisu::minimum(s.m_crop_h, ni.m_img.get_height()));
			v.push_back(ni);
		}
		return v;
	}
#endif // BASISD_SUPPORT_XUASTC

	void check_rt_encode()
	{
		if (!group_enabled("rtenc"))
			return;
#if BASISD_SUPPORT_XUASTC
		// Synthetic images: the sizes of the ref cases (quick: up to 61x37, plus 128x128 with 4 components only).
		static const uint32_t s_sizes[][2] = { { 1, 1 }, { 1, 7 }, { 7, 1 }, { 4, 4 }, { 5, 5 }, { 61, 37 }, { 128, 128 } };
		std::vector<named_image> synth;
		for (const auto& sz : s_sizes)
		{
			named_image ni;
			ni.m_name = "noise_" + std::to_string(sz[0]) + "x" + std::to_string(sz[1]);
			ni.m_img = make_noise(sz[0], sz[1], sz[0] * 1000 + sz[1]);
			synth.push_back(ni);
		}
		for (const named_image& ni : synth)
			for (tf f : g_targets)
				for (uint32_t comps = 1; comps <= 4; comps++)
				{
					if ((!g_opts.full()) && (ni.m_img.get_width() == 128) && (comps != 4))
						continue;
					check_ref(ni, f, comps);
				}

		const std::vector<named_image> nat = natural_images();
		for (tf f : g_targets)
		{
			check_variants(synth[5], f);
			if (g_opts.full())
				for (const named_image& ni : nat)
					if (ni.m_name == "kodim23_crop")
						check_variants(ni, f);
		}
		for (const named_image& ni : nat)
			for (tf f : g_targets)
				check_psnr(ni, f);

		check_swizzles(make_noise(8, 8, 11));
		check_odd();
		check_random();
		check_layout_rt(synth[5].m_img);
		check_misuse_rt();
		check_quiet_rt();
		check_solid();
		check_bc2_alpha_exact();
		check_bc7f_sweep();
		check_bc7_to_astc();
		check_bc4_6value();
		check_bc1_invariants();
		check_bc7_exact_opaque(nat);
		check_determinism(synth[5].m_img, synth[6].m_img);
		check_thread_rt();
		check_capi_rt();
#else
		// Without XUASTC support every target is unsupported: a quiet query, and a caller error to encode.
		if (case_begin("rtenc/quiet/is_format_supported"))
		{
			for (uint32_t i = 0; i < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats; i++)
				if (basisu_rt_encode_is_format_supported((transcoder_texture_format)i))
					case_fail("format %u is supported without BASISD_SUPPORT_XUASTC", i);
			// Verify rt_encode_params::clear() and rt_encode_resolve_swizzle() link and work when BASISD_SUPPORT_XUASTC == 0.
			rt_encode_params p;
			if ((p.m_swizzle[0] != cRTSwizzleDefault) || (p.m_swizzle[1] != cRTSwizzleDefault) ||
				(p.m_swizzle[2] != cRTSwizzleDefault) || (p.m_swizzle[3] != cRTSwizzleDefault))
				case_fail("rt_encode_params default m_swizzle is not all cRTSwizzleDefault");
			uint8_t sw[4] = { 99, 99, 99, 99 };
			rt_encode_resolve_swizzle(p, 2, transcoder_texture_format::cTFBC5_RG, sw);
			if ((sw[0] != 0) || (sw[1] != 3) || (sw[2] != 2) || (sw[3] != 3))
				case_fail("rt_encode_resolve_swizzle(c2, BC5) returned {%u,%u,%u,%u}", sw[0], sw[1], sw[2], sw[3]);
			rt_encode_resolve_swizzle(p, 4, transcoder_texture_format::cTFBC5_RG, sw);
			if ((sw[0] != 0) || (sw[1] != 1) || (sw[2] != 2) || (sw[3] != 3))
				case_fail("rt_encode_resolve_swizzle(c4, BC5) returned {%u,%u,%u,%u}", sw[0], sw[1], sw[2], sw[3]);
			p.m_swizzle[0] = 0;
			rt_encode_resolve_swizzle(p, 2, transcoder_texture_format::cTFETC2_EAC_RG11, sw);
			if ((sw[0] != 0) || (sw[1] != 1) || (sw[2] != 2) || (sw[3] != 3))
				case_fail("rt_encode_resolve_swizzle(c2 explicit slot 0, RG11) returned {%u,%u,%u,%u}", sw[0], sw[1], sw[2], sw[3]);
			case_end();
		}
		if (case_begin("rtenc/misuse/unsupported/basisu_rt_encode_image"))
		{
			uint8_t src[64] = { 0 }, dst[64];
			memset(dst, 0x42, sizeof(dst));
			const bool res = basisu_rt_encode_image(src, 4, 4, 4, 0, dst, 4, transcoder_texture_format::cTFBC7_RGBA, rt_encode_params());
			expect_caller_error("basisu_rt_encode.inl", "basisu_rt_encode_image");
			bool untouched = true;
			for (uint8_t b : dst)
				untouched = untouched && (b == 0x42);
			if ((res) || (!untouched))
				case_fail("accepted, or wrote the output");
			case_end();
		}
#endif

		// ---- rtenc/pack_texture_mt_exact: pack_texture() MT (1/2/3/4/7/16 threads) must be byte-identical to serial (1T & m_multithreading=false)
		// across all compiled-in codecs/variants (including PVRTC1 and uncompressed) on boundary, tall/wide strip, cubemap+mips, 2D array+mips,
		// and randomized non-div-4 shapes. Quick mode runs a representative subset covering all 5 threaded pack_slice* paths + PVRTC1 + uncompressed;
		// --full runs the complete exhaustive matrix.
		if (case_begin("rtenc/pack_texture_mt_exact"))
		{
			const bool full_mode = g_opts.full();

			struct shape_case { uint32_t w, h; bool mips; bool quick; };
			const shape_case shapes[] =
			{
				{ 1, 1, false, false },
				{ 5, 5, false, false },
				{ 64, 32, false, false },     // 16x8 = 128 blocks (exact 2*64 threshold for BC7E/BC6H/ASTC_HDR_rt)
				{ 128, 64, false, false },    // 32x16 = 512 blocks (exact 2*256 threshold for BC1-5/BC7F/ETC/ASTC_rt)
				{ 128, 128, false, true },    // square PoT: 32x32 = 1024 blocks (multi-band across 16T; also exercises PVRTC1)
				{ 4, 2048, false, false },    // tall skinny: 1x512 blocks (512 single-block rows)
				{ 3, 2051, false, true },     // tall skinny non-multiple-of-4: 1x513 blocks (MT for all codecs; last band_h = 1023; bottom block row has 3 valid texel rows)
				{ 2048, 4, false, false },    // wide short: 512x1 blocks (blocks_y <= 1 serial fast path)
				{ 2049, 5, false, true },     // wide short non-multiple-of-4: 513x2 blocks (2 jobs of 1 row; bottom band_h = 1)
				{ 131, 97, true, true },      // non-multiple-of-4 + full mipmap chain down to 1x1
				{ 256, 196, false, false }    // multi-band across high thread counts
			};

			struct fmt_case
			{
				const char* name;
				basisu::dds_output_format fmt;
				bool hdr;
				bool bc7e;
				bool astc_rt;
				bool astc_hdr_rt;
				uint32_t variant;       // 0 = default, 1 = alt/fast, 2 = secondary alt
				bool quick;
			};
			const fmt_case fmts[] =
			{
				{ "BC1_q0",               basisu::cDDSFmtBC1,          false, false, false, false, 2, false },
				{ "BC1_q1",               basisu::cDDSFmtBC1,          false, false, false, false, 0, true  },
				{ "BC1_q2",               basisu::cDDSFmtBC1,          false, false, false, false, 1, false },
				{ "BC2",                  basisu::cDDSFmtBC2,          false, false, false, false, 0, false },
				{ "BC3",                  basisu::cDDSFmtBC3,          false, false, false, false, 0, true  },
				{ "BC4",                  basisu::cDDSFmtBC4,          false, false, false, false, 0, false },
				{ "BC5",                  basisu::cDDSFmtBC5,          false, false, false, false, 0, false },
#if BASISD_SUPPORT_XUASTC
				{ "BC7_bc7f_L1",          basisu::cDDSFmtBC7,          false, false, false, false, 0, true  },
				{ "BC7_bc7f_L0_opaque",   basisu::cDDSFmtBC7,          false, false, false, false, 1, false },
				{ "BC7_bc7f_L2",          basisu::cDDSFmtBC7,          false, false, false, false, 2, false },
#endif
				{ "BC7_bc7e_L0_srgb",     basisu::cDDSFmtBC7,          false, true,  false, false, 0, true  },
				{ "BC7_bc7e_L1_lin",      basisu::cDDSFmtBC7,          false, true,  false, false, 1, false },
				{ "BC7_bc7e_L0_srgb_opq", basisu::cDDSFmtBC7,          false, true,  false, false, 2, false },
#if BASISD_SUPPORT_XUASTC
				{ "ETC1",                 basisu::cDDSFmtETC1,         false, false, false, false, 0, false },
				{ "ETC2_RGB_hq",          basisu::cDDSFmtETC2_RGB,     false, false, false, false, 0, false },
				{ "ETC2_RGB_fast",        basisu::cDDSFmtETC2_RGB,     false, false, false, false, 1, false },
				{ "ETC2_RGB_nofull",      basisu::cDDSFmtETC2_RGB,     false, false, false, false, 2, false },
				{ "ETC2_RGBA_hq",         basisu::cDDSFmtETC2_RGBA,    false, false, false, false, 0, true  },
				{ "ETC2_RGBA_fast",       basisu::cDDSFmtETC2_RGBA,    false, false, false, false, 1, false },
				{ "EAC_R11_hq",           basisu::cDDSFmtEAC_R11,      false, false, false, false, 0, false },
				{ "EAC_R11_fast",         basisu::cDDSFmtEAC_R11,      false, false, false, false, 1, false },
				{ "EAC_RG11_hq",          basisu::cDDSFmtEAC_RG11,     false, false, false, false, 0, false },
				{ "EAC_RG11_fast",        basisu::cDDSFmtEAC_RG11,     false, false, false, false, 1, false },
				{ "ASTC_4x4_rt",          basisu::cDDSFmtASTC_4x4,     false, false, true,  false, 0, true  },
#endif
				{ "PVRTC1_RGBA",          basisu::cDDSFmtPVRTC1_RGBA,  false, false, false, false, 0, true  },
				{ "PVRTC1_RGB",           basisu::cDDSFmtPVRTC1_RGB,   false, false, false, false, 0, false },
				{ "A8B8G8R8",             basisu::cDDSFmtA8B8G8R8,     false, false, false, false, 0, true  },
				{ "R5G6B5",               basisu::cDDSFmtR5G6B5,       false, false, false, false, 0, false },
#if !defined(BASISD_SUPPORT_UASTC_HDR) || BASISD_SUPPORT_UASTC_HDR
				{ "BC6H_def",             basisu::cDDSFmtBC6H,         true,  false, false, false, 0, true  },
				{ "BC6H_hq",              basisu::cDDSFmtBC6H,         true,  false, false, false, 1, false },
				{ "BC6H_alt",             basisu::cDDSFmtBC6H,         true,  false, false, false, 2, false },
#if !defined(BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC) || BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC
				{ "ASTC_HDR_4x4_rt",      basisu::cDDSFmtASTC_HDR_4x4, true,  false, false, true,  0, true  },
				{ "ASTC_HDR_4x4_rt_alt",  basisu::cDDSFmtASTC_HDR_4x4, true,  false, false, true,  1, false },
				{ "ASTC_HDR_4x4_rt_full", basisu::cDDSFmtASTC_HDR_4x4, true,  false, false, true,  2, false },
#endif
				{ "RGBA16F",              basisu::cDDSFmtRGBA16F,      true,  false, false, false, 0, true  },
				{ "RGB9E5",               basisu::cDDSFmtRGB9E5,       true,  false, false, false, 0, false },
#endif
			};

			auto is_square_pow2 = [](uint32_t w, uint32_t h) -> bool
			{
				return (w > 0u) && (w == h) && ((w & (w - 1u)) == 0u);
			};

			auto verify_packed_eq = [&](const char* label, const basisu::packed_texture& t_st, const basisu::packed_texture& t_mt,
				basisu::dds_output_format fmt, uint32_t exp_w, uint32_t exp_h, uint32_t exp_layers, uint32_t exp_faces, bool exp_mips) -> bool
			{
				if ((t_st.m_width != exp_w) || (t_st.m_height != exp_h) || (t_st.m_layers != exp_layers) || (t_st.m_faces != exp_faces) ||
					(t_st.m_format != fmt) || (t_st.m_levels == 0) || (!exp_mips && (t_st.m_levels != 1)) ||
					(exp_mips && ((exp_w > 1) || (exp_h > 1)) && (t_st.m_levels <= 1)))
				{
					case_fail("%s: unexpected ST metadata (%ux%u, levels=%u, layers=%u, faces=%u, fmt=%d)",
						label, t_st.m_width, t_st.m_height, t_st.m_levels, t_st.m_layers, t_st.m_faces, (int)t_st.m_format);
					return false;
				}
				if ((t_st.m_width != t_mt.m_width) || (t_st.m_height != t_mt.m_height) || (t_st.m_levels != t_mt.m_levels) ||
					(t_st.m_layers != t_mt.m_layers) || (t_st.m_faces != t_mt.m_faces) || (t_st.m_format != t_mt.m_format) ||
					(t_st.m_srgb != t_mt.m_srgb) || (t_st.m_has_alpha != t_mt.m_has_alpha) || (t_st.m_hdr != t_mt.m_hdr) ||
					(t_st.m_hdr_image_scale != t_mt.m_hdr_image_scale))
				{
					case_fail("%s: ST vs MT metadata mismatch", label);
					return false;
				}
				const size_t exp_subres = (size_t)exp_layers * (size_t)exp_faces * (size_t)t_st.m_levels;
				if ((t_st.m_subresources.size() != exp_subres) || (t_mt.m_subresources.size() != exp_subres))
				{
					case_fail("%s: subresource count mismatch (exp=%zu, st=%zu, mt=%zu)",
						label, exp_subres, t_st.m_subresources.size(), t_mt.m_subresources.size());
					return false;
				}
				const bool is_bc = basisu::dds_output_format_is_block_compressed(fmt);
				const bool is_pvrtc1 = basisu::dds_output_format_is_pvrtc1(fmt);
				const size_t unit_bytes = basisu::dds_output_format_bytes(fmt);
				for (uint32_t layer = 0; layer < t_st.m_layers; layer++)
				{
					for (uint32_t face = 0; face < t_st.m_faces; face++)
					{
						for (uint32_t level = 0; level < t_st.m_levels; level++)
						{
							const size_t idx = t_st.get_index(layer, face, level);
							const uint32_t lw = t_st.get_level_width(level);
							const uint32_t lh = t_st.get_level_height(level);
							size_t exp_bytes = 0;
							if (is_pvrtc1)
							{
								const size_t pw = (lw > 8u) ? lw : 8u;
								const size_t ph = (lh > 8u) ? lh : 8u;
								exp_bytes = (pw / 4u) * (ph / 4u) * unit_bytes;
							}
							else if (is_bc)
							{
								const size_t bx = (lw + 3u) / 4u;
								const size_t by = (lh + 3u) / 4u;
								exp_bytes = bx * by * unit_bytes;
							}
							else
							{
								exp_bytes = (size_t)lw * (size_t)lh * unit_bytes;
							}
							if ((t_st.m_subresources[idx].size() != exp_bytes) || (t_mt.m_subresources[idx].size() != exp_bytes))
							{
								case_fail("%s subres %zu (L%u F%u M%u): unexpected byte size (exp=%zu, st=%zu, mt=%zu)",
									label, idx, layer, face, level, exp_bytes, t_st.m_subresources[idx].size(), t_mt.m_subresources[idx].size());
								return false;
							}
							if (t_st.m_subresources[idx] != t_mt.m_subresources[idx])
							{
								case_fail("%s subres %zu (L%u F%u M%u): MT output differs from ST (%zu bytes)",
									label, idx, layer, face, level, exp_bytes);
								return false;
							}
						}
					}
				}
				return true;
			};

			auto make_dp = [](const fmt_case& fc) -> basisu::dds_export_params
			{
				basisu::dds_export_params dp(fc.fmt);
				dp.m_astc_rt = fc.astc_rt;
				dp.m_astc_hdr_4x4_rt = fc.astc_hdr_rt;
				if (fc.bc7e)
				{
					dp.m_bc7_encoder = basisu::cDDSBC7Encoder_BC7E_Scalar;
					dp.m_bc7e_scalar_level = (fc.variant == 1) ? 1 : 0;
					if (fc.variant == 2)
						dp.m_bc7_exact_opaque_alpha = true;
				}
				if (fc.variant == 1)
				{
					if (fc.fmt == basisu::cDDSFmtBC1)
						dp.m_bc1_flags = 2;
					else if ((fc.fmt == basisu::cDDSFmtBC7) && !fc.bc7e)
					{
						dp.m_bc7f_level = 0;
						dp.m_bc7_exact_opaque_alpha = true;
					}
					else if ((fc.fmt == basisu::cDDSFmtETC2_RGB) || (fc.fmt == basisu::cDDSFmtETC2_RGBA))
					{
						dp.m_etc2_high_quality = false;
						dp.m_eac_high_quality = false;
					}
					else if ((fc.fmt == basisu::cDDSFmtEAC_R11) || (fc.fmt == basisu::cDDSFmtEAC_RG11))
						dp.m_eac_high_quality = false;
					else if (fc.fmt == basisu::cDDSFmtBC6H)
					{
						dp.m_bc6h_max_2subset_pats = 4;
						dp.m_bc6h_num_diff_endpoint_modes = 4;
					}
					else if (fc.fmt == basisu::cDDSFmtASTC_HDR_4x4)
					{
						dp.m_astc_hdr_rt_ls_passes = 1;
						dp.m_astc_hdr_rt_refine_weights = false;
					}
				}
				else if (fc.variant == 2)
				{
					if (fc.fmt == basisu::cDDSFmtBC1)
						dp.m_bc1_flags = 0;
					else if ((fc.fmt == basisu::cDDSFmtBC7) && !fc.bc7e)
						dp.m_bc7f_level = 2;
					else if (fc.fmt == basisu::cDDSFmtETC2_RGB)
						dp.m_full_etc2 = false;
					else if (fc.fmt == basisu::cDDSFmtBC6H)
					{
						dp.m_bc6h_hq_ls = false;
						dp.m_bc6h_brute_force_weight4 = true;
					}
					else if (fc.fmt == basisu::cDDSFmtASTC_HDR_4x4)
						dp.m_astc_hdr_rt_full_submode_search = true;
				}
				return dp;
			};

			basisu::job_pool jp1(1);
			basisu::job_pool jp2(2);
			basisu::job_pool jp4(4);
			basisu::job_pool jp16(16);

			for (const shape_case& sc : shapes)
			{
				if (!full_mode && !sc.quick)
					continue;

				// Build deterministic LDR (with rich alpha + fully opaque blocks) & HDR source images (including negative, >65504, NaN, +/-Inf).
				basisu::image src_ldr = make_noise(sc.w, sc.h, 31337u + sc.w * 17u + sc.h);
				// Make top-left quadrant fully opaque to exercise bc7_exact_opaque_alpha and opaque paths alongside varying alpha.
				for (uint32_t y = 0; y < sc.h / 2; y++)
					for (uint32_t x = 0; x < sc.w / 2; x++)
						src_ldr(x, y).a = 255;

				basisu::imagef src_hdr(sc.w, sc.h);
				for (uint32_t y = 0; y < sc.h; y++)
					for (uint32_t x = 0; x < sc.w; x++)
					{
						const basisu::color_rgba& c = src_ldr(x, y);
						float scale = ((x ^ y) & 15) == 0 ? 120.0f : 4.0f;
						src_hdr(x, y).set(c.r * (scale / 255.0f), c.g * (scale / 255.0f), c.b * (scale / 255.0f), 1.0f);
					}
				if (sc.w >= 4 && sc.h >= 4)
				{
					const float qnan = std::numeric_limits<float>::quiet_NaN();
					const float pinf = std::numeric_limits<float>::infinity();
					src_hdr(0, 0).set(0.0f, 0.0f, 0.0f, 1.0f);
					src_hdr(1, 0).set(-2.0f, 70000.0f, 0.5f, 1.0f);
					src_hdr(2, 0).set(qnan, -pinf, pinf, 1.0f);
					src_hdr(3, 0).set(pinf, qnan, -0.0f, 1.0f);
				}

				auto prep_comp = [&](basisu::basis_compressor& comp, bool hdr, bool mt, basisu::job_pool* pJP, bool perceptual) -> bool
				{
					basisu::basis_compressor_params p;
					p.set_format_mode(hdr ? basis_tex_format::cUASTC_HDR_4x4 : basis_tex_format::cUASTC_LDR_4x4);
					p.m_multithreading = mt;
					p.m_pJob_pool = pJP;
					p.m_perceptual = perceptual;
					p.m_status_output = false;
					p.m_compute_stats = false;
					p.m_print_stats = false;
					p.m_mip_gen = sc.mips;
					p.m_create_ktx2_file = true;
					if (hdr)
						p.m_source_images_hdr.push_back(src_hdr);
					else
						p.m_source_images.push_back(src_ldr);
					if (!comp.init(p))
						return false;
					return comp.process_source_images() == basisu::basis_compressor::cECSuccess;
				};

				basisu::basis_compressor comp_ldr_st, comp_ldr_mt, comp_ldr_lin_st, comp_ldr_lin_mt;
				basisu::basis_compressor comp_hdr_st, comp_hdr_mt;
				// Vary MT pool size across shapes (1T with MT=true, 2T, 4T, 16T) and verify ST with non-null jp4 (m_multithreading=false) vs jp1.
				basisu::job_pool* pMtPool = (sc.w == 256 || sc.w == 128) ? &jp16 : ((sc.w == 2049 || sc.h == 2048) ? &jp2 : ((sc.w == 5) ? &jp1 : &jp4));
				basisu::job_pool* pStPool = (sc.w == 131) ? &jp4 : &jp1; // m_multithreading=false must ignore jp4!
				bool need_ldr_lin = false;
				for (const fmt_case& fc : fmts)
				{
					if ((!full_mode && !fc.quick) || fc.hdr)
						continue;
					if (fc.bc7e && (fc.variant == 1))
					{
						need_ldr_lin = true;
						break;
					}
				}
				bool prep_ok = prep_comp(comp_ldr_st, false, false, pStPool, true) && prep_comp(comp_ldr_mt, false, true, pMtPool, true) &&
					prep_comp(comp_hdr_st, true, false, pStPool, false) && prep_comp(comp_hdr_mt, true, true, pMtPool, false);
				if (prep_ok && need_ldr_lin)
					prep_ok = prep_comp(comp_ldr_lin_st, false, false, pStPool, false) && prep_comp(comp_ldr_lin_mt, false, true, pMtPool, false);
				if (!prep_ok)
				{
					case_fail("process_source_images() failed for %ux%u", sc.w, sc.h);
					continue;
				}

				const bool sq_pot = is_square_pow2(sc.w, sc.h);
				for (const fmt_case& fc : fmts)
				{
					if (!full_mode && !fc.quick)
						continue;
					if (basisu::dds_output_format_is_pvrtc1(fc.fmt) && !sq_pot)
						continue;
					const basisu::dds_export_params dp = make_dp(fc);
					const bool use_lin = (!fc.hdr) && fc.bc7e && (fc.variant == 1);
					const basisu::basis_compressor& c_st = fc.hdr ? comp_hdr_st : (use_lin ? comp_ldr_lin_st : comp_ldr_st);
					const basisu::basis_compressor& c_mt = fc.hdr ? comp_hdr_mt : (use_lin ? comp_ldr_lin_mt : comp_ldr_mt);

					basisu::packed_texture tex_st, tex_mt;
					std::string err_st, err_mt;
					if (!basisu::pack_texture(tex_st, c_st, dp, err_st) || !basisu::pack_texture(tex_mt, c_mt, dp, err_mt))
					{
						case_fail("%s %ux%u: pack_texture failed (st=\"%s\", mt=\"%s\")", fc.name, sc.w, sc.h, err_st.c_str(), err_mt.c_str());
						continue;
					}
					char lbl[128];
					snprintf(lbl, sizeof(lbl), "%s %ux%u", fc.name, sc.w, sc.h);
					verify_packed_eq(lbl, tex_st, tex_mt, fc.fmt, sc.w, sc.h, 1u, 1u, sc.mips);
				}
			}

			// Verify multi-slice cubemap (6 faces + mipmaps) & 2D array (4 layers + mipmaps) across 1T ST, MT=true w/ 1T pool, ST w/ 16T pool, and 16T MT.
			{
				auto prep_multi = [&](basisu::basis_compressor& comp, basist::basis_texture_type tex_type, uint32_t num_imgs, bool mt, basisu::job_pool* pJP) -> bool
				{
					basisu::basis_compressor_params p;
					p.set_format_mode(basis_tex_format::cUASTC_LDR_4x4);
					p.m_tex_type = tex_type;
					p.m_multithreading = mt;
					p.m_pJob_pool = pJP;
					p.m_status_output = false;
					p.m_compute_stats = false;
					p.m_print_stats = false;
					p.m_mip_gen = true;
					p.m_create_ktx2_file = true;
					for (uint32_t f = 0; f < num_imgs; f++)
						p.m_source_images.push_back(make_noise(128, 128, 9001u + f * 37u));
					if (!comp.init(p))
						return false;
					return comp.process_source_images() == basisu::basis_compressor::cECSuccess;
				};

				struct multi_case { const char* name; basist::basis_texture_type tex_type; uint32_t num_imgs; uint32_t exp_layers; uint32_t exp_faces; };
				const multi_case mcases[] =
				{
					{ "cubemap", basist::cBASISTexTypeCubemapArray, 6u, 1u, 6u },
					{ "array4",  basist::cBASISTexType2DArray,      4u, 4u, 1u }
				};
				const basisu::dds_output_format multi_fmts[] =
				{
					basisu::cDDSFmtBC1,
					basisu::cDDSFmtBC7,
#if BASISD_SUPPORT_XUASTC
					basisu::cDDSFmtETC2_RGBA,
					basisu::cDDSFmtASTC_4x4,
#endif
					basisu::cDDSFmtPVRTC1_RGBA,
					basisu::cDDSFmtA8B8G8R8
				};

				for (const multi_case& mc : mcases)
				{
					basisu::basis_compressor c_st, c_mt1, c_st16, c_mt16;
					if (!prep_multi(c_st, mc.tex_type, mc.num_imgs, false, &jp1) ||
						!prep_multi(c_mt1, mc.tex_type, mc.num_imgs, true, &jp1) ||
						!prep_multi(c_st16, mc.tex_type, mc.num_imgs, false, &jp16) ||
						!prep_multi(c_mt16, mc.tex_type, mc.num_imgs, true, &jp16))
					{
						case_fail("%s process_source_images() failed", mc.name);
						continue;
					}
					for (basisu::dds_output_format cf : multi_fmts)
					{
						basisu::dds_export_params dp(cf);
						if (cf == basisu::cDDSFmtASTC_4x4)
							dp.m_astc_rt = true;
#if !BASISD_SUPPORT_XUASTC
						if (cf == basisu::cDDSFmtBC7)
							dp.m_bc7_encoder = basisu::cDDSBC7Encoder_BC7E_Scalar;
#endif
						basisu::packed_texture t_st, t_mt1, t_st16, t_mt16;
						std::string e0, e1, e2, e3;
						if (!basisu::pack_texture(t_st, c_st, dp, e0) ||
							!basisu::pack_texture(t_mt1, c_mt1, dp, e1) ||
							!basisu::pack_texture(t_st16, c_st16, dp, e2) ||
							!basisu::pack_texture(t_mt16, c_mt16, dp, e3))
						{
							case_fail("%s fmt %d pack_texture failed", mc.name, (int)cf);
							continue;
						}
						char lbl[96];
						snprintf(lbl, sizeof(lbl), "%s fmt %d (mt1)", mc.name, (int)cf);
						verify_packed_eq(lbl, t_st, t_mt1, cf, 128u, 128u, mc.exp_layers, mc.exp_faces, true);
						snprintf(lbl, sizeof(lbl), "%s fmt %d (st16)", mc.name, (int)cf);
						verify_packed_eq(lbl, t_st, t_st16, cf, 128u, 128u, mc.exp_layers, mc.exp_faces, true);
						snprintf(lbl, sizeof(lbl), "%s fmt %d (mt16)", mc.name, (int)cf);
						verify_packed_eq(lbl, t_st, t_mt16, cf, 128u, 128u, mc.exp_layers, mc.exp_faces, true);
					}
				}
			}

			// Randomized image sizes (biased toward non-multiples of 4 + tall/wide strips) to stress band splitting and edge clamping.
			{
				lcg rng(0x5A17C0DEu);
				basisu::job_pool jp3(3);
				basisu::job_pool jp7(7);
				basisu::job_pool* const pools[] = { &jp1, &jp2, &jp3, &jp4, &jp7, &jp16 };
				std::vector<const fmt_case*> rand_fmts;
				for (const fmt_case& fc : fmts)
				{
					if ((!full_mode && !fc.quick) || basisu::dds_output_format_is_pvrtc1(fc.fmt))
						continue;
					rand_fmts.push_back(&fc);
				}
				const uint32_t num_rand = full_mode ? 60u : (uint32_t)rand_fmts.size();
				for (uint32_t it = 0; (it < num_rand) && (!case_failed()); it++)
				{
					uint32_t w, h;
					// Pick strip kind via RNG so format index and strip kind are uncorrelated (avoids locking formats to one kind when 4 | size).
					const uint32_t kind = rng.below(4u);
					if (kind == 0)
					{
						// Tall narrow strip crossing 128..512+ block thresholds
						w = 1u + (rng.next() % 19u);
						h = 250u + (rng.next() % 2100u);
					}
					else if (kind == 1)
					{
						// Wide shallow strip (1..5 block rows)
						w = 250u + (rng.next() % 2100u);
						h = 1u + (rng.next() % 19u);
					}
					else
					{
						// General 2D random size (small, threshold-straddling, and medium)
						w = 1u + (rng.next() % 317u);
						h = 1u + (rng.next() % 317u);
					}
					const bool mips = ((it % 5u) == 0u) && (w <= 320u) && (h <= 320u);
					const fmt_case& fc = *rand_fmts[it % rand_fmts.size()];
					basisu::job_pool* const pMtPool = pools[rng.next() % std::size(pools)];

					basisu::image src_ldr = make_noise(w, h, 80001u + it * 257u + w * 13u + h);
					basisu::imagef src_hdr;
					if (fc.hdr)
					{
						src_hdr.resize(w, h);
						for (uint32_t y = 0; y < h; y++)
							for (uint32_t x = 0; x < w; x++)
							{
								const basisu::color_rgba& c = src_ldr(x, y);
								src_hdr(x, y).set(c.r * (6.0f / 255.0f), c.g * (6.0f / 255.0f), c.b * (6.0f / 255.0f), 1.0f);
							}
					}

					auto prep_rand = [&](basisu::basis_compressor& comp, bool mt, basisu::job_pool* pJP) -> bool
					{
						basisu::basis_compressor_params p;
						p.set_format_mode(fc.hdr ? basis_tex_format::cUASTC_HDR_4x4 : basis_tex_format::cUASTC_LDR_4x4);
						p.m_multithreading = mt;
						p.m_pJob_pool = pJP;
						p.m_perceptual = !(fc.hdr || (fc.bc7e && fc.variant == 1));
						p.m_status_output = false;
						p.m_compute_stats = false;
						p.m_print_stats = false;
						p.m_mip_gen = mips;
						p.m_create_ktx2_file = true;
						if (fc.hdr)
							p.m_source_images_hdr.push_back(src_hdr);
						else
							p.m_source_images.push_back(src_ldr);
						if (!comp.init(p))
							return false;
						return comp.process_source_images() == basisu::basis_compressor::cECSuccess;
					};

					basisu::basis_compressor c_st, c_mt;
					if (!prep_rand(c_st, false, &jp1) || !prep_rand(c_mt, true, pMtPool))
					{
						case_fail("rand[%u] %s %ux%u: process_source_images failed", it, fc.name, w, h);
						continue;
					}

					const basisu::dds_export_params dp = make_dp(fc);
					basisu::packed_texture t_st, t_mt;
					std::string e_st, e_mt;
					if (!basisu::pack_texture(t_st, c_st, dp, e_st) || !basisu::pack_texture(t_mt, c_mt, dp, e_mt))
					{
						case_fail("rand[%u] %s %ux%u: pack_texture failed (st=\"%s\", mt=\"%s\")", it, fc.name, w, h, e_st.c_str(), e_mt.c_str());
						continue;
					}
					char lbl[160];
					snprintf(lbl, sizeof(lbl), "rand[%u] %s %ux%u (mips=%u, T=%zu)", it, fc.name, w, h, (uint32_t)mips, pMtPool->get_total_threads());
					verify_packed_eq(lbl, t_st, t_mt, fc.fmt, w, h, 1u, 1u, mips);
				}
			}

			case_end();
		}
	}
} // namespace at
