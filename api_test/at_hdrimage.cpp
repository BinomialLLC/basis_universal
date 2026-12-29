// File: at_hdrimage.cpp - basisu_api_test group "hdrimage": the HDR image API (basist::hdr_image_transcoder, hdr_image_get_max_value();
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

// transcoder/basisu_hdr_image_transcoder.inl, declared in basisu_transcoder.h under BASISD_SUPPORT_HDR_IMAGE_INPUT). Every input is made here.
// The oracle (ref_chain(), ref_encode()) is written from the documented pipeline with plain loops on a whole float image: sanitize -> Y flip -> div4
// fix-up -> box mips -> each block or texel through the library's own block encoders and packers. check_xc() compares every level with it, byte for byte,
// tight and pitched (the padding untouched), with two fills (every byte written), and transcode_image_level() and the size query with the chain's level 0.
// - basics, constants, info_sweep: the defaults and queries; the named maxima, hdr_image_get_max_value() and the decoded encoded maximum agree; the
//   chain's sizes. reinit: a re-initialized object encodes the new pixels.
// - sanitize/<float|half>: the special values against literal halfs, as solid blocks and mixed. max/<fmt>: over-range solid images give exactly the
//   maximum's bytes.
// - random_bits/<float|half>: random bit patterns (NaN payloads, denormals, Inf). input_types: RGB == RGBA with NaN alpha, float == half.
// - xc/<w>x<h>/<fmt>: sizes x flips x div4 modes x level limits x flags x input layouts. extreme/<w>x<h>: up to 16384 x 1 and 1 x 16384. layout/input_pitch.
// - y_flip/<fmt>: == the API on a pre-flipped source; the row order; the replicated padding. solid/<w>x<h>: solid images stay solid at every level.
// - quality/<image>: BC6H and ASTC HDR decoded and compared with the source (log2 RMSE limits).
// - thread/<fmt>: job pools of 1-7 threads and hostile pools == serial, the exact task counts. thread_min/<fmt>: levels just under the serial limit are serial,
//   just at it threaded. concurrent: two threads, one const object.
// - misuse/<rule>: every caller error returns false (or 0), writes nothing, and makes one Debug record.
// With BASISD_SUPPORT_HDR_IMAGE_INPUT=0 the group is one skipped case, hdrimage/not_compiled.
#include "api_test.h"
#if BASISD_SUPPORT_HDR_IMAGE_INPUT
#include "../transcoder/basisu_astc_hdr_core.h"
#include "../transcoder/basisu_astc_hdr_4x4_rt_enc.h"
#include <chrono>
#include <float.h>
#include <functional>
#include <limits>
#include <math.h>
#include <thread>
#endif

using namespace basist;

namespace at
{
#if BASISD_SUPPORT_HDR_IMAGE_INPUT
	typedef transcoder_texture_format tf;
	typedef image_mip0_div4_mode div4;

	bool hdrimage_internal_set_initialized(bool on);	// at_transcoder.cpp

	static const tf g_hdr_formats[] = { tf::cTFRGB_HALF, tf::cTFRGBA_HALF, tf::cTFRGB_9E5, tf::cTFBC6H, tf::cTFASTC_HDR_4x4_RGBA };
	static const char* const g_hdr_file = "basisu_hdr_image_transcoder.inl";

	static bool is_block_fmt(tf f) { return (f == tf::cTFBC6H) || (f == tf::cTFASTC_HDR_4x4_RGBA); }

	// ---- Inputs: raw samples. The padding between rows and the alpha are NaN: reading them would show.
	struct hdr_src
	{
		uint32_t m_w = 0, m_h = 0, m_comps = 3, m_pitch = 0;
		bool m_half = false;
		std::vector<uint32_t> m_f;		// float bits
		std::vector<half_float> m_hf;

		void alloc(uint32_t w, uint32_t h, bool half, uint32_t comps = 3, uint32_t extra_pitch = 0)
		{
			m_w = w; m_h = h; m_half = half; m_comps = comps; m_pitch = w + extra_pitch;
			const size_t n = ((size_t)(h - 1) * m_pitch + w) * comps;
			if (half)
				m_hf.assign(n, 0x7FFF);
			else
				m_f.assign(n, 0x7FFFFFFFU);
		}
		size_t ofs(uint32_t x, uint32_t y, uint32_t c) const { return ((size_t)y * m_pitch + x) * m_comps + c; }
		void set_bits(uint32_t x, uint32_t y, uint32_t c, uint32_t bits)
		{
			if (m_half)
				m_hf[ofs(x, y, c)] = (half_float)bits;
			else
				m_f[ofs(x, y, c)] = bits;
		}
		void set(uint32_t x, uint32_t y, uint32_t c, float v)
		{
			uint32_t u;
			memcpy(&u, &v, sizeof(u));
			set_bits(x, y, c, m_half ? float_to_half(v) : u);
		}
		// The documented sanitize rule, as plain comparisons.
		float ref(uint32_t x, uint32_t y, uint32_t c) const
		{
			float v;
			if (m_half)
			{
				const half_float h = m_hf[ofs(x, y, c)];
				v = (((h & 0x7C00) == 0x7C00) && (h & 0x3FF)) ? -1.0f : ((h == 0x7C00) ? FLT_MAX : half_to_float(h));
			}
			else
				memcpy(&v, &m_f[ofs(x, y, c)], sizeof(v));
			if (!(v > 0.0f))
				return 0.0f;
			return (v > 65504.0f) ? 65504.0f : v;
		}
		bool init(hdr_image_transcoder& t) const
		{
			const uint32_t pitch = (m_pitch == m_w) ? 0 : m_pitch;
			return m_half ? t.init_half(m_hf.data(), m_w, m_h, m_comps, pitch) : t.init_float32(reinterpret_cast<const float*>(m_f.data()), m_w, m_h, m_comps, pitch);
		}
	};

	static uint32_t rnd(uint32_t& seed)
	{
		seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
		return seed;
	}

	// A smooth image with some noise and one very bright texel (65504).
	static void fill_mixed(hdr_src& s, uint32_t seed)
	{
		for (uint32_t y = 0; y < s.m_h; y++)
			for (uint32_t x = 0; x < s.m_w; x++)
				for (uint32_t c = 0; c < 3; c++)
				{
					const float noise = (float)(rnd(seed) & 255) / 1024.0f;
					s.set(x, y, c, powf(2.0f, (float)((x * (c + 1) + y * 3) % 97) / 12.0f - 3.0f) * (1.0f + noise));
				}
		s.set(s.m_w / 2, s.m_h / 2, 1, 65504.0f);
	}

	// ---- The oracle
	struct ref_img
	{
		uint32_t m_w = 0, m_h = 0;
		std::vector<float> m_rgb;
		void alloc(uint32_t w, uint32_t h) { m_w = w; m_h = h; m_rgb.resize((size_t)w * h * 3); }
		float& at(uint32_t x, uint32_t y, uint32_t c) { return m_rgb[((size_t)y * m_w + x) * 3 + c]; }
		float at(uint32_t x, uint32_t y, uint32_t c) const { return m_rgb[((size_t)y * m_w + x) * 3 + c]; }
	};

	static std::vector<ref_img> ref_chain(const hdr_src& s, const hdr_image_mip_params& p)
	{
		ref_img a;
		a.alloc(s.m_w, s.m_h);
		for (uint32_t y = 0; y < s.m_h; y++)
			for (uint32_t x = 0; x < s.m_w; x++)
				for (uint32_t c = 0; c < 3; c++)
					a.at(x, p.m_y_flip ? (s.m_h - 1 - y) : y, c) = s.ref(x, y, c);

		if (p.m_div4_mode != div4::cNone)
		{
			ref_img b;
			b.alloc((s.m_w + 3) / 4 * 4, (s.m_h + 3) / 4 * 4);
			for (uint32_t y = 0; y < b.m_h; y++)
				for (uint32_t x = 0; x < b.m_w; x++)
				{
					uint32_t sx = basisu::minimum(x, s.m_w - 1), sy = basisu::minimum(y, s.m_h - 1);
					if (p.m_div4_mode == div4::cPointResample)
					{
						sx = (uint32_t)floor((x + 0.5) * s.m_w / b.m_w);
						sy = (uint32_t)floor((y + 0.5) * s.m_h / b.m_h);
					}
					for (uint32_t c = 0; c < 3; c++)
						b.at(x, y, c) = a.at(sx, sy, c);
				}
			a = b;
		}

		std::vector<ref_img> levels(1, a);
		while ((basisu::maximum(levels.back().m_w, levels.back().m_h) > p.m_smallest_dimension) && ((!p.m_max_levels) || (levels.size() < p.m_max_levels)))
		{
			const ref_img& src = levels.back();
			ref_img d;
			d.alloc(basisu::maximum(src.m_w / 2, 1U), basisu::maximum(src.m_h / 2, 1U));
			for (uint32_t y = 0; y < d.m_h; y++)
			{
				const uint32_t y0 = y * 2, y1 = (y == d.m_h - 1) ? src.m_h : (y0 + 2);
				for (uint32_t x = 0; x < d.m_w; x++)
				{
					const uint32_t x0 = x * 2, x1 = (x == d.m_w - 1) ? src.m_w : (x0 + 2);
					for (uint32_t c = 0; c < 3; c++)
					{
						double sum = 0;
						for (uint32_t sy = y0; sy < y1; sy++)
							for (uint32_t sx = x0; sx < x1; sx++)
								sum += src.at(sx, sy, c);
						d.at(x, y, c) = (float)(sum / (double)((x1 - x0) * (y1 - y0)));
					}
				}
			}
			levels.push_back(d);
		}
		return levels;
	}

	static bytes ref_encode(const ref_img& a, tf fmt, uint32_t flags)
	{
		bytes out;
		const float max_v = (fmt == tf::cTFRGB_9E5) ? 65408.0f : ((fmt == tf::cTFASTC_HDR_4x4_RGBA) ? 65216.0f : 65504.0f);
		auto half_of = [&](uint32_t x, uint32_t y, uint32_t c) {
			return float_to_half(basisu::minimum(a.at(basisu::minimum(x, a.m_w - 1), basisu::minimum(y, a.m_h - 1), c), max_v));
		};

		if (!is_block_fmt(fmt))
		{
			out.resize((size_t)a.m_w * a.m_h * unit_bytes(fmt));
			uint8_t* pD = out.data();
			for (uint32_t y = 0; y < a.m_h; y++)
				for (uint32_t x = 0; x < a.m_w; x++, pD += unit_bytes(fmt))
				{
					if (fmt == tf::cTFRGB_9E5)
					{
						const uint32_t v = astc_helpers::pack_rgb9e5(basisu::minimum(a.at(x, y, 0), max_v), basisu::minimum(a.at(x, y, 1), max_v), basisu::minimum(a.at(x, y, 2), max_v));
						memcpy(pD, &v, 4);
						continue;
					}
					half_float h[4] = { 0, 0, 0, 0x3C00 };
					for (uint32_t c = 0; c < 3; c++)
						h[c] = half_of(x, y, c);
					memcpy(pD, h, unit_bytes(fmt));
				}
			return out;
		}

		const uint32_t nbx = (a.m_w + 3) / 4, nby = (a.m_h + 3) / 4;
		out.resize((size_t)nbx * nby * 16);
		for (uint32_t by = 0; by < nby; by++)
			for (uint32_t bx = 0; bx < nbx; bx++)
			{
				half_float h[4 * 4 * 3];
				for (uint32_t i = 0; i < 4 * 4 * 3; i++)
					h[i] = half_of(bx * 4 + (i / 3) % 4, by * 4 + i / 12, i % 3);
				uint8_t* pD = out.data() + ((size_t)by * nbx + bx) * 16;
				if (fmt == tf::cTFBC6H)
				{
					basist::astc_6x6_hdr::fast_bc6h_params bp;
					bp.m_max_2subset_pats_to_try = (flags & cDecodeFlagsHighQuality) ? 1 : 0;
					bc6h_block blk;
					basist::astc_6x6_hdr::fast_encode_bc6h(h, &blk, bp);
					memcpy(pD, &blk, 16);
				}
				else
				{
					astc_hdr_4x4_rt::encoder_params ep;
					ep.set_high_quality((flags & cDecodeFlagsHighQuality) != 0);
					astc_helpers::astc_block blk;
					if (!astc_hdr_4x4_rt::encode_block(h, blk, ep))
						case_fail("encode_block() failed");
					memcpy(pD, &blk, 16);
				}
			}
		return out;
	}

	// ---- Running the API
	static uint32_t row_units(const image_mip_level_info& l, tf fmt) { return is_block_fmt(fmt) ? l.m_num_blocks_x : l.m_width; }
	static uint32_t num_rows(const image_mip_level_info& l, tf fmt) { return is_block_fmt(fmt) ? l.m_num_blocks_y : l.m_height; }

	// Copies a level out of its guarded buffer (pitch units per row) and fails the case if the guard bytes or the padding were written.
	static bytes take_level(const guarded& g, uint32_t row, uint32_t rows, uint32_t pitch, tf fmt, const char* pWhat)
	{
		const size_t ub = unit_bytes(fmt);
		if (!g.guard_ok())
			case_fail("%s: %s: wrote past the end of the buffer", fmt_name(fmt), pWhat);
		bytes b((size_t)row * rows * ub);
		for (size_t y = 0; y < rows; y++)
		{
			memcpy(b.data() + y * row * ub, g.m_buf.data() + y * pitch * ub, row * ub);
			if ((y + 1 < rows) && (!g.range_is_fill((y * pitch + row) * ub, (y + 1) * pitch * ub)))
				case_fail("%s: %s: wrote into the padding of row %u", fmt_name(fmt), pWhat, (uint32_t)y);
		}
		return b;
	}

	// One transcode_mip_chain() into exactly sized buffers with a row pitch of row + extra. levels: tight copies.
	static bool run_chain(const hdr_image_transcoder& t, const hdr_image_mip_params& p, uint32_t extra, uint8_t fill, std::vector<bytes>& levels)
	{
		levels.clear();
		image_mip_chain_info info;
		if (!t.get_mip_chain_info(p, info))
		{
			case_fail("%s: get_mip_chain_info() failed", fmt_name(p.m_fmt));
			return false;
		}
		std::vector<guarded> bufs(info.m_total_levels);
		std::vector<image_mip_level_dst> dsts(info.m_total_levels);
		for (uint32_t k = 0; k < info.m_total_levels; k++)
		{
			const uint32_t row = row_units(info.m_levels[k], p.m_fmt), pitch = row + extra;
			dsts[k].m_size_in_blocks_or_pixels = (num_rows(info.m_levels[k], p.m_fmt) - 1) * pitch + row;
			dsts[k].m_row_pitch_in_blocks_or_pixels = extra ? pitch : 0;
			bufs[k].init((size_t)dsts[k].m_size_in_blocks_or_pixels * unit_bytes(p.m_fmt), fill);
			dsts[k].m_pData = bufs[k].data();
		}
		if (!t.transcode_mip_chain(p, dsts.data(), info.m_total_levels))
		{
			case_fail("%s: transcode_mip_chain() failed", fmt_name(p.m_fmt));
			return false;
		}
		for (uint32_t k = 0; k < info.m_total_levels; k++)
		{
			const uint32_t row = row_units(info.m_levels[k], p.m_fmt);
			levels.push_back(take_level(bufs[k], row, num_rows(info.m_levels[k], p.m_fmt), row + extra, p.m_fmt, "transcode_mip_chain()"));
		}
		return true;
	}

	// The single level, with a pitch of row + extra and rows of height + extra_rows (0, 0: the defaults).
	static bool run_single(const hdr_image_transcoder& t, const hdr_image_mip_params& p, uint32_t extra, uint32_t extra_rows, uint8_t fill, bytes& out)
	{
		image_mip_chain_info info;
		if (!t.get_mip_chain_info(p, info))
		{
			case_fail("%s: get_mip_chain_info() failed", fmt_name(p.m_fmt));
			return false;
		}
		const image_mip_level_info& l = info.m_levels[0];
		const uint32_t row = row_units(l, p.m_fmt), rows = num_rows(l, p.m_fmt), pitch = row + extra, n = (rows - 1) * pitch + row;
		guarded g;
		g.init((size_t)n * unit_bytes(p.m_fmt), fill);
		if (!t.transcode_image_level(g.data(), n, p.m_fmt, p.m_decode_flags, extra ? pitch : 0, extra_rows ? (l.m_height + extra_rows) : 0, p.m_div4_mode, p.m_y_flip))
		{
			case_fail("%s: transcode_image_level() failed", fmt_name(p.m_fmt));
			return false;
		}
		out = take_level(g, row, rows, pitch, p.m_fmt, "transcode_image_level()");
		return true;
	}

	static bool same_levels(const char* pWhat, tf fmt, const std::vector<bytes>& a, const std::vector<bytes>& b)
	{
		if (a.size() != b.size())
		{
			case_fail("%s: %s: %u levels vs %u", fmt_name(fmt), pWhat, (uint32_t)a.size(), (uint32_t)b.size());
			return false;
		}
		for (size_t k = 0; k < a.size(); k++)
			if (!same(a[k], b[k]))
			{
				size_t i = 0;
				while ((i < a[k].size()) && (i < b[k].size()) && (a[k][i] == b[k][i]))
					i++;
				case_fail("%s: %s: level %u differs (first at byte %u of %u/%u)", fmt_name(fmt), pWhat, (uint32_t)k, (uint32_t)i, a[k].size_u32(), b[k].size_u32());
				return false;
			}
		return true;
	}

	// Everything the API writes for s and p == the oracle's. pOut: the levels.
	static bool check_xc(const hdr_src& s, const hdr_image_mip_params& p, std::vector<bytes>* pOut = nullptr)
	{
		hdr_image_transcoder t;
		if (!s.init(t))
		{
			case_fail("init failed");
			return false;
		}
		const std::vector<ref_img> ref = ref_chain(s, p);
		std::vector<bytes> expected;
		for (const ref_img& r : ref)
			expected.push_back(ref_encode(r, p.m_fmt, p.m_decode_flags));

		std::vector<bytes> a, b;
		if ((!run_chain(t, p, 0, 0xCD, a)) || (!run_chain(t, p, 3, 0x32, b)))
			return false;
		bool ok = same_levels("the chain vs the oracle", p.m_fmt, a, expected);
		ok = same_levels("pitched vs the oracle", p.m_fmt, b, expected) && ok;

		bytes s0, s1;
		if ((!run_single(t, p, 0, 0, 0x32, s0)) || (!run_single(t, p, 5, 2, 0xCD, s1)))
			return false;
		if ((!same(s0, expected[0])) || (!same(s1, expected[0])))
		{
			case_fail("%s: transcode_image_level() differs from the chain's level 0", fmt_name(p.m_fmt));
			ok = false;
		}
		const uint32_t size = t.get_image_level_size_in_bytes(p.m_fmt, p.m_div4_mode);
		if ((size != expected[0].size()) || (size != basis_compute_transcoded_image_size_in_bytes(p.m_fmt, ref[0].m_w, ref[0].m_h)))
		{
			case_fail("%s: get_image_level_size_in_bytes(): %u, expected %u", fmt_name(p.m_fmt), size, expected[0].size_u32());
			ok = false;
		}
		if (pOut)
			*pOut = a;
		return ok;
	}

	// Decodes one level of any of the formats to float RGB. False: a block doesn't decode, or A isn't 1.0.
	static bool decode_level(tf fmt, const bytes& data, uint32_t w, uint32_t h, std::vector<float>& rgb)
	{
		rgb.assign((size_t)w * h * 3, 0.0f);
		if (!is_block_fmt(fmt))
		{
			for (size_t i = 0; i < (size_t)w * h; i++)
			{
				const uint8_t* pS = data.data() + i * unit_bytes(fmt);
				float* pD = &rgb[i * 3];
				if (fmt == tf::cTFRGB_9E5)
				{
					uint32_t v;
					memcpy(&v, pS, 4);
					astc_helpers::unpack_rgb9e5(v, pD[0], pD[1], pD[2]);
					continue;
				}
				half_float hf[4] = { 0, 0, 0, 0x3C00 };
				memcpy(hf, pS, unit_bytes(fmt));
				if (hf[3] != 0x3C00)
					return false;
				for (uint32_t c = 0; c < 3; c++)
					pD[c] = half_to_float(hf[c]);
			}
			return true;
		}

		const uint32_t nbx = (w + 3) / 4, nby = (h + 3) / 4;
		for (uint32_t i = 0; i < nbx * nby; i++)
		{
			const uint8_t* pS = data.data() + (size_t)i * 16;
			const uint32_t x = (i % nbx) * 4, y = (i / nbx) * 4;
			half_float t3[16 * 3], t4[16 * 4];
			if (fmt == tf::cTFBC6H)
			{
				if (!bcu::unpack_bc6h(pS, t3, false))
					return false;
			}
			else
			{
				astc_helpers::log_astc_block lb;
				if ((!astc_helpers::unpack_block(pS, lb, 4, 4)) || (!astc_helpers::decode_block(lb, t4, 4, 4, astc_helpers::cDecodeModeHDR16)))
					return false;
				for (uint32_t j = 0; j < 16; j++)
				{
					if (t4[j * 4 + 3] != 0x3C00)
						return false;
					for (uint32_t c = 0; c < 3; c++)
						t3[j * 3 + c] = t4[j * 4 + c];
				}
			}
			for (uint32_t j = 0; j < 16; j++)
				if ((x + (j & 3) < w) && (y + (j >> 2) < h))
					for (uint32_t c = 0; c < 3; c++)
						rgb[((size_t)(y + (j >> 2)) * w + x + (j & 3)) * 3 + c] = half_to_float(t3[j * 3 + c]);
		}
		return true;
	}

	// Every decoded texel is finite and in [0, the format's maximum].
	static void check_decoded_range(tf fmt, const bytes& data, uint32_t w, uint32_t h)
	{
		std::vector<float> rgb;
		if (!decode_level(fmt, data, w, h, rgb))
		{
			case_fail("%s: the output doesn't decode", fmt_name(fmt));
			return;
		}
		for (float v : rgb)
			if ((!(v >= 0.0f)) || (v > hdr_image_get_max_value(fmt)))
			{
				case_fail("%s: decoded %g is outside [0, %g]", fmt_name(fmt), v, hdr_image_get_max_value(fmt));
				return;
			}
	}

	static void make_solid(hdr_src& s, uint32_t w, uint32_t h, bool half, const uint32_t bits[3])
	{
		s.alloc(w, h, half);
		for (uint32_t i = 0; i < w * h * 3; i++)
			s.set_bits((i / 3) % w, (i / 3) / w, i % 3, bits[i % 3]);
	}

	static uint32_t float_bits(float f)
	{
		uint32_t u;
		memcpy(&u, &f, sizeof(u));
		return u;
	}

	// ---- basics, constants
	static void check_basics()
	{
		if (case_begin("hdrimage/basics"))
		{
			hdr_image_transcoder t;
			const hdr_image_mip_params p;
			if ((p.m_fmt != tf::cTFRGBA_HALF) || (p.m_decode_flags) || (p.m_y_flip) || (p.m_div4_mode != div4::cNone) || (p.m_smallest_dimension != 1) || (p.m_max_levels))
				case_fail("hdr_image_mip_params' defaults");
			if ((t.is_valid()) || (t.get_width()) || (t.get_height()) || (t.get_num_comps()))
				case_fail("a new object isn't empty");
			if (t.is_transcode_format_supported(tf::cTFBC6H))
				case_fail("a new object reports BC6H supported");
			expect_caller_error(g_hdr_file, "is_transcode_format_supported");
			hdr_src s;
			s.alloc(5, 3, true, 4, 2);
			if ((!s.init(t)) || (!t.is_valid()) || (t.get_width() != 5) || (t.get_height() != 3) || (t.get_num_comps() != 4) || (t.get_pixel_type() != hdr_image_pixel_type::cHalf))
				case_fail("init_half() or the getters");
			s.alloc(6, 2, false);
			if ((!s.init(t)) || (t.get_width() != 6) || (t.get_height() != 2) || (t.get_num_comps() != 3) || (t.get_pixel_type() != hdr_image_pixel_type::cFloat32))
				case_fail("init_float32() or the getters");
			for (uint32_t f = 0; f < (uint32_t)tf::cTFTotalTextureFormats + 4; f++)
			{
				bool expected = false;
				for (tf g : g_hdr_formats)
					expected = expected || ((uint32_t)g == f);
				if (t.is_transcode_format_supported((tf)f) != expected)
					case_fail("is_transcode_format_supported(%u)", f);
			}
			t.clear();
			if ((t.is_valid()) || (t.get_width()))
				case_fail("clear()");
			if (t.is_transcode_format_supported(tf::cTFBC6H))
				case_fail("clear() left is_transcode_format_supported() true");
			expect_caller_error(g_hdr_file, "is_transcode_format_supported");
			case_end();
		}

		if (case_begin("hdrimage/constants"))
		{
			if ((cHDRImageMaxHalfBits != MAX_HALF_FLOAT_AS_INT_BITS) || ((double)cHDRImageMaxHalf != MAX_HALF_FLOAT) || (half_to_float(0x7BFF) != cHDRImageMaxHalf))
				case_fail("the half maximum");
			if ((cHDRImageMaxASTCHDR4x4 != astc_hdr_4x4_rt::MAX_ENCODABLE_VALUE) || (cHDRImageMaxASTCHDR4x4 != ASTC_HDR_MAX_VAL) ||
				(cHDRImageMaxASTCHDR4x4Bits != astc_hdr_4x4_rt::MAX_ENCODABLE_HALF) || (half_to_float(0x7BF6) != cHDRImageMaxASTCHDR4x4))
				case_fail("the ASTC HDR 4x4 maximum");
			float r, g, b;
			astc_helpers::unpack_rgb9e5(0xFFFFFFFFU, r, g, b);
			if ((r != cHDRImageMaxRGB9E5) || (g != r) || (b != r))
				case_fail("the RGB9E5 maximum");
			const float expected[] = { 65504.0f, 65504.0f, 65408.0f, 65504.0f, 65216.0f };
			for (uint32_t i = 0; i < 5; i++)
				if (hdr_image_get_max_value(g_hdr_formats[i]) != expected[i])
					case_fail("hdr_image_get_max_value(%s)", fmt_name(g_hdr_formats[i]));
			// Any other value: 0, quietly (case_end() fails on an unexpected Debug record).
			for (uint32_t f = 0; f <= 1000; f++)
			{
				bool supported = false;
				for (tf s : g_hdr_formats)
					supported = supported || ((uint32_t)s == f);
				if ((hdr_image_get_max_value((tf)f) != 0.0f) != supported)
					case_fail("hdr_image_get_max_value(%u)", f);
			}
			if (hdr_image_get_max_value((tf)-1) != 0.0f)
				case_fail("hdr_image_get_max_value(-1)");
			case_end();
		}

		if (case_begin("hdrimage/reinit"))
		{
			// One object: A, B (the same layout), C (another size, type, component count and pitch), then A again. Each must match a new object's output.
			hdr_src srcs[3];
			srcs[0].alloc(37, 22, false);
			srcs[1].alloc(37, 22, false);
			srcs[2].alloc(21, 45, true, 4, 3);
			for (uint32_t i = 0; i < 3; i++)
				fill_mixed(srcs[i], 31 + i);
			hdr_image_transcoder t;
			for (tf fmt : g_hdr_formats)
			{
				hdr_image_mip_params p;
				p.m_fmt = fmt;
				std::vector<bytes> prev, expected, got;
				for (uint32_t i = 0; i < 4; i++)
				{
					hdr_image_transcoder fresh;
					if ((!srcs[i % 3].init(fresh)) || (!srcs[i % 3].init(t)))
						case_fail("init");
					if ((!run_chain(fresh, p, 0, 0, expected)) || (!run_chain(t, p, 0, 0, got)))
						break;
					same_levels("re-initialized", fmt, got, expected);
					if (i && same(expected[0], prev[0]))
						case_fail("%s: the test's images %u and %u give the same output", fmt_name(fmt), (i - 1) % 3, i % 3);
					prev = expected;
				}
			}
			case_end();
		}
	}

	// ---- sanitize, max
	struct special { uint32_t m_bits; half_float m_half; };	// the sample's bits, and the half the half formats store

	static void check_sanitize()
	{
		const float inf = std::numeric_limits<float>::infinity();
		const std::vector<special> s_floats = { { 0x7FC00000U, 0 }, { 0xFFC00000U, 0 }, { 0x7F800001U, 0 }, { 0xFF800001U, 0 }, { 0x7FFFFFFFU, 0 }, { 0xFFFFFFFFU, 0 },
			{ 0x80000000U, 0 }, { 0, 0 }, { float_bits(-1.0f), 0 }, { float_bits(-inf), 0 }, { float_bits(-FLT_MAX), 0 }, { 0x80000001U, 0 }, { 0x00000001U, 0 },
			{ float_bits(ldexpf(1.0f, -25)), 0 }, { float_bits(ldexpf(1.0f, -24)), 1 }, { float_bits(ldexpf(1.0f, -14)), 0x0400 }, { float_bits(0.5f), 0x3800 }, { float_bits(1.0f), 0x3C00 },
			{ float_bits(65215.0f), 0x7BF6 }, { float_bits(65216.0f), 0x7BF6 }, { float_bits(65217.0f), 0x7BF6 }, { float_bits(65248.0f), 0x7BF7 },
			{ float_bits(65407.0f), 0x7BFC }, { float_bits(65408.0f), 0x7BFC }, { float_bits(65409.0f), 0x7BFC },
			{ float_bits(65503.0f), 0x7BFF }, { float_bits(65504.0f), 0x7BFF }, { float_bits(65505.0f), 0x7BFF }, { float_bits(65519.0f), 0x7BFF }, { float_bits(65520.0f), 0x7BFF },
			{ float_bits(65536.0f), 0x7BFF }, { float_bits(FLT_MAX), 0x7BFF }, { float_bits(inf), 0x7BFF } };
		const std::vector<special> s_halfs = { { 0, 0 }, { 0x8000, 0 }, { 0x0001, 0x0001 }, { 0x03FF, 0x03FF }, { 0x0400, 0x0400 }, { 0x8001, 0 }, { 0x3C00, 0x3C00 }, { 0xBC00, 0 },
			{ 0x7BF5, 0x7BF5 }, { 0x7BF6, 0x7BF6 }, { 0x7BF7, 0x7BF7 }, { 0x7BFF, 0x7BFF }, { 0x7C00, 0x7BFF }, { 0x7C01, 0 }, { 0x7E00, 0 }, { 0x7FFF, 0 }, { 0xFC00, 0 },
			{ 0xFBFF, 0 }, { 0xFFFF, 0 } };

		for (uint32_t half = 0; half < 2; half++)
		{
			if (!case_begin("hdrimage/sanitize/%s", half ? "half" : "float"))
				continue;
			const std::vector<special>& vals = half ? s_halfs : s_floats;
			const uint32_t n = (uint32_t)vals.size();

			// One solid 4x4 block per value; and every value next to other ones, in every channel.
			hdr_src blocks, mixed;
			blocks.alloc(n * 4, 4, half != 0);
			for (uint32_t i = 0; i < n * 16 * 3; i++)
				blocks.set_bits((i / 3) % (n * 4), (i / 3) / (n * 4), i % 3, vals[((i / 3) % (n * 4)) / 4].m_bits);
			mixed.alloc(n, 7, half != 0, 4, 1);
			for (uint32_t i = 0; i < n * 7 * 3; i++)
				mixed.set_bits((i / 3) % n, (i / 3) / n, i % 3, vals[(i * 5 + i / n) % n].m_bits);

			for (tf fmt : g_hdr_formats)
			{
				hdr_image_mip_params p;
				p.m_fmt = fmt;
				std::vector<bytes> out;
				if (check_xc(mixed, p, &out))
					check_decoded_range(fmt, out[0], n, 7);
				p.m_max_levels = 1;
				if (!check_xc(blocks, p, &out))
					continue;
				check_decoded_range(fmt, out[0], n * 4, 4);

				// The literals, independent of the oracle.
				std::vector<float> rgb;
				decode_level(fmt, out[0], n * 4, 4, rgb);
				for (uint32_t i = 0; i < n; i++)
				{
					const float v = rgb[(size_t)i * 4 * 3], e = basisu::minimum(half_to_float(vals[i].m_half), hdr_image_get_max_value(fmt));
					// Solid blocks: exact, but BC6H and RGB9E5 are lossy.
					const float eps = ((fmt == tf::cTFBC6H) || (fmt == tf::cTFRGB_9E5)) ? (e * (1.0f / 256.0f) + (1.0f / 16384.0f)) : 0.0f;
					if (fabsf(v - e) > eps)
						case_fail("%s: 0x%X gives %g, expected %g", fmt_name(fmt), vals[i].m_bits, v, e);
				}
			}
			case_end();
		}

		// Over-range solid images: exactly the maximum's bytes.
		struct over { bool m_half; uint32_t m_bits; float m_value; };
		const over s_over[] = { { false, float_bits(65248.0f), 65248.0f }, { false, float_bits(65409.0f), 65409.0f }, { false, float_bits(65505.0f), 65505.0f },
			{ false, float_bits(FLT_MAX), 65505.0f }, { false, float_bits(inf), 65505.0f }, { true, 0x7BF7, 65248.0f }, { true, 0x7BFF, 65504.0f }, { true, 0x7C00, 65505.0f } };
		for (tf fmt : g_hdr_formats)
		{
			if (!case_begin("hdrimage/max/%s", fmt_name(fmt)))
				continue;
			hdr_image_mip_params p;
			p.m_fmt = fmt;
			const float max_v = hdr_image_get_max_value(fmt);
			hdr_src s;
			const uint32_t max_bits[3] = { float_bits(max_v), float_bits(max_v), float_bits(max_v) };
			make_solid(s, 4, 4, false, max_bits);
			std::vector<bytes> at_max, out;
			if (check_xc(s, p, &at_max))
			{
				std::vector<float> rgb;
				if (!decode_level(fmt, at_max[0], 4, 4, rgb))
					case_fail("the maximum doesn't decode");
				else
				{
					for (uint32_t j = 0; j < (uint32_t)rgb.size(); j++)
						if (rgb[j] != max_v)
						{
							case_fail("the maximum decodes at sample %u to %g, expected %g", j, rgb[j], max_v);
							break;
						}
				}
				uint32_t first;
				memcpy(&first, at_max[0].data(), 4);
				if (((fmt == tf::cTFRGB_9E5) && (first != 0xFFFFFFFFU)) || ((!is_block_fmt(fmt)) && (fmt != tf::cTFRGB_9E5) && (first != 0x7BFF7BFFU)))
					case_fail("the maximum's bits: 0x%X", first);

				for (const over& o : s_over)
				{
					const uint32_t bits[3] = { o.m_bits, o.m_bits, o.m_bits };
					make_solid(s, 4, 4, o.m_half, bits);
					if ((check_xc(s, p, &out)) && (o.m_value >= max_v) && (!same(out[0], at_max[0])))
						case_fail("0x%X (at or over the maximum) doesn't give the maximum's bytes", o.m_bits);
				}
			}
			case_end();
		}
	}

	// ---- random_bits, input_types
	static void check_random_bits()
	{
		for (uint32_t half = 0; half < 2; half++)
		{
			if (!case_begin("hdrimage/random_bits/%s", half ? "half" : "float"))
				continue;
			uint32_t seed = 0x1234567 + half;
			for (uint32_t i = 0; i < (g_opts.full() ? 16U : 4U); i++)
			{
				const uint32_t w = 30 + i * 7, h = 41 - i;
				hdr_src s;
				s.alloc(w, h, half != 0, 3 + (i & 1), i & 3);
				for (uint32_t j = 0; j < w * h * 3; j++)
				{
					uint32_t bits = rnd(seed);
					// Floats: about half of them around half-float's range (2^-16 to 2^17), the rest anything.
					if ((!half) && (rnd(seed) & 1))
					{
						const uint32_t e = 111 + (rnd(seed) % 34);
						bits = (bits & 0x007FFFFFU) | (e << 23);
					}
					s.set_bits((j / 3) % w, (j / 3) / w, j % 3, bits);
				}
				for (tf fmt : g_hdr_formats)
				{
					hdr_image_mip_params p;
					p.m_fmt = fmt;
					p.m_decode_flags = (i & 1) ? (uint32_t)cDecodeFlagsHighQuality : 0;
					std::vector<bytes> out;
					if (!check_xc(s, p, &out))
						continue;
					for (uint32_t k = 0, lw = w, lh = h; k < out.size(); k++, lw = basisu::maximum(lw / 2, 1U), lh = basisu::maximum(lh / 2, 1U))
						check_decoded_range(fmt, out[k], lw, lh);
				}
			}
			case_end();
		}

		if (case_begin("hdrimage/input_types"))
		{
			// The same halfs as half RGB, half RGBA (NaN alpha) and float RGB/RGBA.
			uint32_t seed = 99;
			hdr_src in[4];
			for (uint32_t i = 0; i < 4; i++)
				in[i].alloc(37, 22, i < 2, 3 + (i & 1), i);
			for (uint32_t j = 0; j < 37 * 22 * 3; j++)
			{
				const half_float h = (half_float)(rnd(seed) % 0x7C00);
				for (uint32_t i = 0; i < 4; i++)
					in[i].set_bits((j / 3) % 37, (j / 3) / 37, j % 3, (i < 2) ? (uint32_t)h : float_bits(half_to_float(h)));
			}
			for (tf fmt : g_hdr_formats)
			{
				hdr_image_mip_params p;
				p.m_fmt = fmt;
				std::vector<bytes> out[4];
				for (uint32_t i = 0; i < 4; i++)
					if ((check_xc(in[i], p, &out[i])) && (i))
						same_levels("input type/components", fmt, out[i], out[0]);
			}
			case_end();
		}
	}

	// ---- xc, extreme, layout, info_sweep
	static void check_sizes()
	{
		static const uint32_t s_sizes[][2] = { { 1, 1 }, { 2, 2 }, { 3, 1 }, { 1, 3 }, { 4, 4 }, { 5, 3 }, { 8, 2 }, { 7, 9 }, { 16, 16 }, { 1, 37 }, { 61, 37 }, { 66, 35 }, { 1025, 3 }, { 4097, 3 } };
		for (const auto& sz : s_sizes)
		{
			const uint32_t w = sz[0], h = sz[1];
			if ((w > 4096) && (!g_opts.full()))
				continue;
			for (tf fmt : g_hdr_formats)
			{
				if (!case_begin("hdrimage/xc/%ux%u/%s", w, h, fmt_name(fmt)))
					continue;
				uint32_t v = 0;
				for (div4 d : { div4::cNone, div4::cReplicate, div4::cPointResample })
					for (uint32_t flip = 0; flip < 2; flip++)
						for (uint32_t lim = 0; lim < 4; lim++, v++)
						{
							// Limits: none, at most 2 levels, smallest dimension 4, both (which one stops the chain depends on the size).
							hdr_image_mip_params p;
							p.m_fmt = fmt;
							p.m_div4_mode = d;
							p.m_y_flip = (flip != 0);
							p.m_max_levels = (lim == 1) ? 2 : ((lim == 3) ? 3 : 0);
							p.m_smallest_dimension = (lim == 2) ? 4 : ((lim == 3) ? 9 : 1);
							p.m_decode_flags = (v & 1) ? (uint32_t)cDecodeFlagsHighQuality : 0;
							hdr_src s;
							s.alloc(w, h, ((v >> 1) & 1) != 0, (v % 3) ? 4 : 3, (v % 5) ? 5 : 0);
							fill_mixed(s, v + 1);
							check_xc(s, p);
						}

				// Every other flag is ignored.
				hdr_src s;
				s.alloc(w, h, false);
				fill_mixed(s, 77);
				hdr_image_transcoder t;
				s.init(t);
				hdr_image_mip_params p;
				p.m_fmt = fmt;
				std::vector<bytes> a, b;
				run_chain(t, p, 0, 0, a);
				p.m_decode_flags = ~(uint32_t)(cDecodeFlagsHighQuality | cDecodeFlagsAllowJobPool);
				run_chain(t, p, 0, 0, b);
				same_levels("ignored flags", fmt, a, b);
				case_end();
			}
		}

		static const uint32_t s_extreme[][2] = { { 16384, 1 }, { 1, 16384 }, { 16383, 2 }, { 3, 16383 } };
		for (const auto& sz : s_extreme)
		{
			if (!case_begin("hdrimage/extreme/%ux%u", sz[0], sz[1]))
				continue;
			hdr_src s;
			s.alloc(sz[0], sz[1], false, 4);
			fill_mixed(s, 5);
			for (tf fmt : g_hdr_formats)
			{
				hdr_image_mip_params p;
				p.m_fmt = fmt;
				p.m_y_flip = true;
				check_xc(s, p);
				p.m_div4_mode = div4::cPointResample;
				check_xc(s, p);
			}
			case_end();
		}

		if (case_begin("hdrimage/layout/input_pitch"))
		{
			// 1,000,000 texels of NaN between the rows.
			hdr_src s;
			s.alloc(3, 5, true, 4, 1000000);
			fill_mixed(s, 3);
			for (tf fmt : g_hdr_formats)
			{
				hdr_image_mip_params p;
				p.m_fmt = fmt;
				check_xc(s, p);
			}
			// One row: any pitch works (with 16384 texels of 16 bytes the extent always fits).
			const float px[6] = { 1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f };
			half_float out[6] = {};
			hdr_image_transcoder t;
			if ((!t.init_float32(px, 2, 1, 3, 0xFFFFFFFFU)) || (!t.transcode_image_level(out, 2, tf::cTFRGB_HALF)) || (half_to_float(out[5]) != 6.0f))
				case_fail("a 1-high image with pitch 0xFFFFFFFF");
			// Two rows 2^32 - 1 texels apart: over 2^32 bytes. Rejected by 32-bit builds (64-bit: only initialized here).
			const bool ok = t.init_float32(px, 1, 2, 3, 0xFFFFFFFFU);
			if (ok != (sizeof(size_t) > 4))
				case_fail("an extent over 2^32 bytes: init_float32() returned %u in a %u-bit build", (uint32_t)ok, (uint32_t)sizeof(size_t) * 8);
			if (sizeof(size_t) <= 4)
				expect_caller_error(g_hdr_file, "init");
			case_end();
		}

		if (case_begin("hdrimage/info_sweep"))
		{
			static const uint32_t s_big[][2] = { { 16384, 16384 }, { 16384, 1 }, { 1, 16384 }, { 16383, 16381 }, { 8192, 4096 } };
			const half_float px[4] = {};
			for (uint32_t i = 0; (i < 40 * 40 + 5) && (!case_failed()); i++)
			{
				const uint32_t w = (i < 1600) ? (i % 40 + 1) : s_big[i - 1600][0], h = (i < 1600) ? (i / 40 + 1) : s_big[i - 1600][1];
				hdr_image_transcoder t;
				if (!t.init_half(px, w, h, 3))	// never read: only the queries below. (16384x16384 RGBA float doesn't fit a 32-bit size_t.)
				{
					case_fail("init_half(%ux%u) failed", w, h);
					break;
				}
				for (tf fmt : g_hdr_formats)
					for (uint32_t v = 0; v < 6; v++)
					{
						hdr_image_mip_params p;
						p.m_fmt = fmt;
						p.m_div4_mode = (v & 1) ? div4::cReplicate : div4::cNone;
						p.m_smallest_dimension = (v < 4) ? 1 : 5;
						p.m_max_levels = ((v == 2) || (v == 3)) ? 3 : 0;
						image_mip_chain_info info;
						bool ok = t.get_mip_chain_info(p, info);
						uint32_t lw = (v & 1) ? ((w + 3) & ~3U) : w, lh = (v & 1) ? ((h + 3) & ~3U) : h, k = 0;
						uint64_t total = 0;
						for (; k < (uint32_t)cImageMaxMipLevels; k++)
						{
							const image_mip_level_info& l = info.m_levels[k];
							const uint32_t size = basis_compute_transcoded_image_size_in_bytes(fmt, lw, lh);
							ok = ok && (l.m_width == lw) && (l.m_height == lh) && (l.m_size_in_bytes == size) && (l.m_size_in_blocks_or_pixels == out_units(fmt, lw, lh));
							total += size;
							if ((basisu::maximum(lw, lh) <= p.m_smallest_dimension) || (k + 1 == p.m_max_levels))
								break;
							lw = basisu::maximum(lw / 2, 1U);
							lh = basisu::maximum(lh / 2, 1U);
						}
						ok = ok && (info.m_total_levels == k + 1) && (info.m_total_size_in_bytes == total) && (t.get_image_level_size_in_bytes(fmt, p.m_div4_mode) == info.m_levels[0].m_size_in_bytes);
						if (!ok)
							case_fail("%ux%u %s variant %u: wrong chain info", w, h, fmt_name(fmt), v);
					}
			}
			case_end();
		}
	}

	// ---- y_flip
	static void check_y_flip()
	{
		for (tf fmt : g_hdr_formats)
		{
			if (!case_begin("hdrimage/y_flip/%s", fmt_name(fmt)))
				continue;
			static const uint32_t s_sizes[][2] = { { 8, 8 }, { 13, 7 }, { 30, 21 }, { 5, 1 } };
			for (const auto& sz : s_sizes)
			{
				hdr_src s, f;
				s.alloc(sz[0], sz[1], false);
				fill_mixed(s, 11);
				f = s;
				for (uint32_t y = 0; y < s.m_h; y++)
					memcpy(&f.m_f[f.ofs(0, y, 0)], &s.m_f[s.ofs(0, s.m_h - 1 - y, 0)], sizeof(uint32_t) * 3 * s.m_w);
				hdr_image_transcoder ts, tp;
				s.init(ts);
				f.init(tp);
				for (div4 d : { div4::cNone, div4::cReplicate, div4::cPointResample })
				{
					hdr_image_mip_params p;
					p.m_fmt = fmt;
					p.m_div4_mode = d;
					std::vector<bytes> plain, flipped, pre;
					bool ok = run_chain(ts, p, 0, 1, plain) && run_chain(tp, p, 0, 1, pre);
					p.m_y_flip = true;
					ok = run_chain(ts, p, 0, 1, flipped) && ok;
					if ((!ok) || (!same_levels("y_flip vs a pre-flipped source", fmt, flipped, pre)) || (is_block_fmt(fmt)) || (d == div4::cPointResample))
						continue;

					// Uncompressed level 0: the unflipped rows in reverse order; the replicated rows repeat the original's row 0.
					const uint32_t rows = (d == div4::cNone) ? s.m_h : ((s.m_h + 3) & ~3U);
					const size_t row = (size_t)((d == div4::cNone) ? s.m_w : ((s.m_w + 3) & ~3U)) * unit_bytes(fmt);
					for (uint32_t y = 0; y < rows; y++)
					{
						const uint32_t sy = s.m_h - 1 - basisu::minimum(y, s.m_h - 1);
						if (memcmp(flipped[0].data() + y * row, plain[0].data() + sy * row, row) != 0)
							case_fail("%ux%u: row %u isn't the unflipped row %u", s.m_w, s.m_h, y, sy);
					}
				}
			}
			case_end();
		}
	}

	// ---- solid
	static void check_solid()
	{
		static const uint32_t s_sizes[][2] = { { 5, 3 }, { 61, 37 }, { 3, 1 }, { 1, 3 }, { 64, 64 }, { 511, 2 } };
		static const float s_vals[] = { 1234.56787f, 0.1f, 3.0e-5f, 1.0f / 3.0f, 65503.996f, 65504.0f, 60000.1f };
		for (const auto& sz : s_sizes)
		{
			if (!case_begin("hdrimage/solid/%ux%u", sz[0], sz[1]))
				continue;
			for (uint32_t i = 0; i < 14; i++)
			{
				// A gray, or three different channels.
				const uint32_t step = i & 1;
				const float v[3] = { s_vals[i / 2], s_vals[(i / 2 + step) % 7], s_vals[(i / 2 + step * 2) % 7] };
				const uint32_t bits[3] = { float_bits(v[0]), float_bits(v[1]), float_bits(v[2]) };
				hdr_src s;
				make_solid(s, sz[0], sz[1], false, bits);
				for (tf fmt : g_hdr_formats)
				{
					hdr_image_mip_params p;
					p.m_fmt = fmt;
					p.m_div4_mode = (i & 2) ? div4::cPointResample : div4::cNone;
					std::vector<bytes> out;
					if (!check_xc(s, p, &out))
						continue;
					const uint32_t ub = unit_bytes(fmt);
					for (size_t k = 0; k < out.size(); k++)
						for (size_t j = 0; j < out[k].size(); j += ub)
							if (memcmp(out[k].data() + j, out[0].data(), ub) != 0)
							{
								case_fail("%s: color %u: level %u isn't level 0's solid color", fmt_name(fmt), i, (uint32_t)k);
								break;
							}

					// The decoded color: solid in the block too, exact for half and ASTC (a void extent), close for BC6H and RGB9E5 (9 bits of the largest channel).
					const uint32_t dw = is_block_fmt(fmt) ? 4U : 1U, dh = is_block_fmt(fmt) ? 4U : 1U;
					std::vector<float> rgb;
					if (!decode_level(fmt, out[0], dw, dh, rgb))
					{
						case_fail("%s: the output doesn't decode", fmt_name(fmt));
						continue;
					}
					for (uint32_t ti = 0; ti < dw * dh; ti++)
					{
						bool bad_texel = false;
						for (uint32_t c = 0; c < 3; c++)
						{
							const float e = basisu::minimum(half_to_float(float_to_half(v[c])), hdr_image_get_max_value(fmt));
							const float eps = (fmt == tf::cTFBC6H) ? (e / 256.0f + 1.0e-4f) : ((fmt == tf::cTFRGB_9E5) ? (basisu::maximum(v[0], v[1], v[2]) / 256.0f) : 0.0f);
							if (fabsf(rgb[(size_t)ti * 3 + c] - e) > eps)
							{
								case_fail("%s: color %u, texel %u, channel %u: %g, expected %g", fmt_name(fmt), i, ti, c, rgb[(size_t)ti * 3 + c], e);
								bad_texel = true;
								break;
							}
						}
						if (bad_texel)
							break;
					}
				}
			}
			case_end();
		}
	}

	// ---- quality
	static void check_quality_hdr()
	{
		// m_max: the most log2 RMSE (of log2(x + 1), over R,G,B) for { BC6H, BC6H HQ, ASTC HDR 4x4, ASTC HDR 4x4 HQ }: the measured values + ~15%.
		struct qimg { const char* m_pName; double m_max[4]; };
		static const qimg s_imgs[] = { { "gradient", { .021, .021, .021, .021 } }, { "hdr_ramp", { .108, .108, .086, .086 } }, { "bright_spot", { .027, .027, .036, .035 } },
			{ "photo", { .017, .017, .013, .0125 } } };
		for (uint32_t im = 0; im < 4; im++)
		{
			if (!case_begin("hdrimage/quality/%s", s_imgs[im].m_pName))
				continue;
			hdr_src s;
			if (im < 3)
			{
				s.alloc(128, 96, false);
				for (uint32_t y = 0; y < s.m_h; y++)
					for (uint32_t x = 0; x < s.m_w; x++)
					{
						const float fx = (float)x / (s.m_w - 1), fy = (float)y / (s.m_h - 1);
						const float dx = (float)x - 40.0f, dy = (float)y - 50.0f;
						const float spot = 65504.0f * expf(-(dx * dx + dy * dy) / 60.0f);
						const float v[3][3] = { { fx * 4.0f, fy * 4.0f, (1.0f - fx) * 2.0f },
							{ powf(2.0f, fx * 20.0f - 4.0f), powf(2.0f, fy * 14.0f - 4.0f), powf(2.0f, (fx + fy) * 5.0f) },
							{ 0.2f + fx * 0.1f + spot, 0.25f + spot * 0.9f, 0.3f + fy * 0.1f + spot * 0.7f } };
						for (uint32_t c = 0; c < 3; c++)
							s.set(x, y, c, v[im][c]);
					}
			}
			else
			{
				// The largest HDR source image of api_test's encoder inputs.
				const basisu::imagef* pImg = nullptr;
				for (const source_image& si : g_sources)
					if ((si.m_hdr.get_width()) && ((!pImg) || (si.m_hdr.get_total_pixels() > pImg->get_total_pixels())))
						pImg = &si.m_hdr;
				if (!pImg)
				{
					case_skip("no HDR source image");
					case_end();
					continue;
				}
				s.alloc(pImg->get_width(), pImg->get_height(), false);
				for (uint32_t y = 0; y < s.m_h; y++)
					for (uint32_t x = 0; x < s.m_w; x++)
						for (uint32_t c = 0; c < 3; c++)
							s.set(x, y, c, (*pImg)(x, y)[c]);
			}

			std::vector<bytes> bc6h, astc;
			for (uint32_t i = 0; i < 4; i++)
			{
				const bool hq = (i & 1) != 0;
				hdr_image_mip_params p;
				p.m_fmt = (i < 2) ? tf::cTFBC6H : tf::cTFASTC_HDR_4x4_RGBA;
				p.m_decode_flags = hq ? (uint32_t)cDecodeFlagsHighQuality : 0;
				p.m_max_levels = 1;
				std::vector<bytes> out;
				std::vector<float> rgb;
				if (!check_xc(s, p, &out))
					continue;
				if (!decode_level(p.m_fmt, out[0], s.m_w, s.m_h, rgb))
				{
					case_fail("%s%s: the output doesn't decode", fmt_name(p.m_fmt), hq ? " HQ" : "");
					continue;
				}
				if (i == 0)
					bc6h = out;
				else if ((i == 1) && (im == 3) && (bc6h.size()) && (same(out[0], bc6h[0])))
					case_fail("BC6H: cDecodeFlagsHighQuality changes nothing");
				else if (i == 2)
					astc = out;
				else if ((i == 3) && (im == 3) && (astc.size()) && (same(out[0], astc[0])))
					case_fail("ASTC HDR 4x4: cDecodeFlagsHighQuality changes nothing");
				double sum = 0;
				for (uint32_t j = 0; j < (uint32_t)rgb.size(); j++)
				{
					const double e = log2((double)rgb[j] + 1.0) - log2((double)s.ref((j / 3) % s.m_w, (j / 3) / s.m_w, j % 3) + 1.0);
					sum += e * e;
				}
				const double rmse = sqrt(sum / (double)rgb.size());
				vlog("  %ux%u %s%s: log2 RMSE %.5f, log2 PSNR %.2f dB (peak 16)\n", s.m_w, s.m_h, fmt_name(p.m_fmt), hq ? " HQ" : "", rmse,
					20.0 * log10(16.0 / basisu::maximum(rmse, 1e-10)));
				if (rmse > s_imgs[im].m_max[i])
					case_fail("%s%s: log2 RMSE %.5f, at most %.5f expected", fmt_name(p.m_fmt), hq ? " HQ" : "", rmse, s_imgs[im].m_max[i]);
			}
			case_end();
		}
	}

	// ---- thread, concurrent
	// Real worker threads and the contract's full form, concurrent groups: each task runs on its own std::thread, and wait_group() joins only its group's.
	// The first group waits (up to 60 s) for a second one to begin, so the two callers' transcodes really overlap.
	class worker_pool : public transcoder_job_pool
	{
	public:
		virtual uint32_t get_total_threads() const override { return 4; }
		virtual job_group_handle begin_group() override
		{
			m_groups++;
			const auto start = std::chrono::steady_clock::now();
			while ((m_groups < 2) && (std::chrono::steady_clock::now() - start < std::chrono::seconds(60)))
				std::this_thread::yield();
			if (m_groups >= 2)
				m_overlapped = true;
			return new std::vector<std::thread>();
		}
		virtual void queue_task(job_group_handle h, job_task_func_ptr pTask, void* pData, uint32_t task_index) override
		{
			m_tasks++;
			static_cast<std::vector<std::thread>*>(h)->emplace_back([=] { (*pTask)(pData, task_index); });
		}
		virtual void wait_group(job_group_handle h) override
		{
			std::vector<std::thread>* pWorkers = static_cast<std::vector<std::thread>*>(h);
			for (std::thread& w : *pWorkers)
				w.join();
			delete pWorkers;
		}
		std::atomic<uint64_t> m_tasks{ 0 };	// each one on a worker thread
		std::atomic<uint32_t> m_groups{ 0 };
		std::atomic<bool> m_overlapped{ false };
	};

	// A contract-conforming pool that runs its tasks inside queue_task(), or (LIFO) in wait_group(), last first. Concurrent groups are fine.
	class test_pool : public transcoder_job_pool
	{
	public:
		test_pool(uint32_t threads, bool lifo) : m_threads(threads), m_lifo(lifo) { }
		virtual uint32_t get_total_threads() const override { return m_threads; }
		virtual job_group_handle begin_group() override { m_open++; return new std::vector<task>(); }
		virtual void queue_task(job_group_handle h, job_task_func_ptr pTask, void* pData, uint32_t task_index) override
		{
			m_tasks++;
			if (m_lifo)
				static_cast<std::vector<task>*>(h)->push_back({ pTask, pData, task_index });
			else
				(*pTask)(pData, task_index);
		}
		virtual void wait_group(job_group_handle h) override
		{
			std::vector<task>* pTasks = static_cast<std::vector<task>*>(h);
			for (size_t i = pTasks->size(); i > 0; i--)
				(*(*pTasks)[i - 1].m_pTask)((*pTasks)[i - 1].m_pData, (*pTasks)[i - 1].m_index);
			delete pTasks;
			m_open--;
		}
		std::atomic<uint64_t> m_tasks{ 0 };
		std::atomic<int> m_open{ 0 };
	private:
		struct task { job_task_func_ptr m_pTask; void* m_pData; uint32_t m_index; };
		const uint32_t m_threads;
		const bool m_lifo;
	};

	// The tasks a chain queues: each level of at least BASISU_HDR_IMAGE_MIN_THREADED_BLOCKS blocks is banded (hdr_bands()), the others are serial.
	static uint64_t expected_tasks(const image_mip_chain_info& info, uint32_t num_levels, uint32_t threads)
	{
		const uint64_t min_threaded_blocks = (uint64_t)(BASISU_HDR_IMAGE_MIN_THREADED_BLOCKS);
		uint64_t n = 0;
		for (uint32_t k = 0; k < num_levels; k++)
		{
			const uint32_t nbx = info.m_levels[k].m_num_blocks_x, nby = info.m_levels[k].m_num_blocks_y;
			if ((uint64_t)nbx * nby >= min_threaded_blocks)
				n += hdr_bands(cHDRBandImage, 4, 4, nbx, nby, threads, false);
		}
		return n;
	}

	static void check_threads()
	{
		const bool default_limits = ((BASISU_HDR_IMAGE_MIN_THREADED_BLOCKS) == 1024) && ((BASISU_HDR_IMAGE_MIN_BLOCKS_PER_BAND) == 64);
		hdr_src s;
		s.alloc(259, 198, false, 4, 1);
		fill_mixed(s, 21);
		hdr_image_transcoder t;
		s.init(t);

		for (tf fmt : g_hdr_formats)
		{
			if (!case_begin("hdrimage/thread/%s", fmt_name(fmt)))
				continue;
			for (uint32_t v = 0; v < 2; v++)
			{
				hdr_image_mip_params p;
				p.m_fmt = fmt;
				p.m_y_flip = (v == 1);
				p.m_div4_mode = v ? div4::cPointResample : div4::cNone;
				image_mip_chain_info info;
				t.get_mip_chain_info(p, info);
				std::vector<bytes> serial, out;
				if (!run_chain(t, p, 0, 0, serial))
					continue;

				auto check = [&](const char* pWhat, uint32_t threads, transcoder_job_pool& pool, const std::atomic<uint64_t>& tasks) {
					basisu::transcoder_job_pool_scope scope(&pool);
					run_chain(t, p, 0, 1, out);	// not opted in
					if (tasks)
						case_fail("%s: tasks queued without cDecodeFlagsAllowJobPool", pWhat);
					p.m_decode_flags = cDecodeFlagsAllowJobPool;
					run_chain(t, p, v * 3, 1, out);
					same_levels(pWhat, fmt, out, serial);
					const uint64_t n = tasks, e = expected_tasks(info, info.m_total_levels, threads);
					if ((n != e) || ((threads > 1) && (default_limits) && (n < 2)))
						case_fail("%s, %u threads: %u tasks queued, expected %u", pWhat, threads, (uint32_t)n, (uint32_t)e);
					bytes one;
					if ((run_single(t, p, 0, 0, 2, one)) && (!same(one, serial[0])))
						case_fail("%s: transcode_image_level() differs", pWhat);
					if ((uint64_t)tasks - n != expected_tasks(info, 1, threads))
						case_fail("%s, %u threads: transcode_image_level() queued %u tasks", pWhat, threads, (uint32_t)((uint64_t)tasks - n));
					p.m_decode_flags = 0;
				};
				for (uint32_t threads : { 1U, 2U, 4U, 7U })
				{
					basisu::job_pool jp(threads);
					counting_pool pool(jp);
					check("threaded", threads, pool, pool.m_tasks);
				}
				test_pool inl(3, false), lifo(16, true), one_thread(1, true);
				check("inline pool", 3, inl, inl.m_tasks);
				check("LIFO pool", 16, lifo, lifo.m_tasks);
				check("1-thread pool", 1, one_thread, one_thread.m_tasks);
				if (inl.m_open || lifo.m_open || one_thread.m_open)
					case_fail("a group was never waited on");

				// The flag without a pool: serial.
				p.m_decode_flags = cDecodeFlagsAllowJobPool;
				run_chain(t, p, 0, 1, out);
				same_levels("no pool", fmt, out, serial);
			}
			case_end();
		}

		// Around the default serial limit: 33x31 blocks (1023) is serial; 32x32 (1024) is threaded, in bands of 4 (2 threads) or 2 (4 and 16) block rows;
		// 1024x1 blocks (4096x4, single block row) stays serial even at 1024 blocks.
		for (tf fmt : g_hdr_formats)
		{
			if (!case_begin("hdrimage/thread_min/%s", fmt_name(fmt)))
				continue;
			static const struct { uint32_t m_w, m_h, m_tasks2, m_tasks; } s_sizes[] = { { 132, 124, 0, 0 }, { 128, 128, 8, 16 }, { 4096, 4, 0, 0 } };
			for (const auto& size : s_sizes)
			{
				hdr_src ms;
				ms.alloc(size.m_w, size.m_h, false);
				fill_mixed(ms, 22);
				hdr_image_transcoder mt;
				ms.init(mt);
				hdr_image_mip_params p;
				p.m_fmt = fmt;
				image_mip_chain_info info;
				mt.get_mip_chain_info(p, info);
				std::vector<bytes> serial, out;
				run_chain(mt, p, 0, 0, serial);
				p.m_decode_flags = cDecodeFlagsAllowJobPool;
				for (uint32_t threads : { 2U, 4U, 16U })
				{
					basisu::job_pool jp(threads);
					counting_pool pool(jp);
					{
						basisu::transcoder_job_pool_scope scope(&pool);
						run_chain(mt, p, 0, 1, out);
					}
					same_levels("threaded", fmt, out, serial);
					const uint64_t n = pool.m_tasks, e = expected_tasks(info, info.m_total_levels, threads);
					if ((n != e) || (default_limits && (n != ((threads == 2) ? size.m_tasks2 : size.m_tasks))))
						case_fail("%ux%u, %u threads: %u tasks queued, expected %u", size.m_w, size.m_h, threads, (uint32_t)n, (uint32_t)e);
				}
			}
			case_end();
		}

		if (case_begin("hdrimage/concurrent"))
		{
			// Two threads transcode one const object at the same time, through one pool: one that runs its tasks in the callers, then one with real worker
			// threads. case_fail() isn't thread safe: the results are checked afterwards.
			const hdr_image_transcoder& ct = t;
			std::vector<bytes> got[2][5], expected[5];
			uint64_t num_tasks = 0;
			for (uint32_t i = 0; i < 5; i++)
			{
				hdr_image_mip_params p;
				p.m_fmt = g_hdr_formats[i];
				run_chain(ct, p, 0, 0, expected[i]);
				image_mip_chain_info info;
				ct.get_mip_chain_info(p, info);
				num_tasks += 2 * expected_tasks(info, info.m_total_levels, 4);
			}
			std::atomic<uint32_t> failed{ 0 };
			auto work = [&](uint32_t ti) {
				for (uint32_t j = 0; j < 5; j++)
				{
					const uint32_t i = ti ? (4 - j) : j;
					hdr_image_mip_params p;
					p.m_fmt = g_hdr_formats[i];
					p.m_decode_flags = cDecodeFlagsAllowJobPool;
					image_mip_chain_info info;
					if (!ct.get_mip_chain_info(p, info))
					{
						failed++;
						continue;
					}
					std::vector<image_mip_level_dst> dsts(info.m_total_levels);
					got[ti][i].resize(info.m_total_levels);
					for (uint32_t k = 0; k < info.m_total_levels; k++)
					{
						got[ti][i][k].resize(info.m_levels[k].m_size_in_bytes);
						dsts[k].m_pData = got[ti][i][k].data();
						dsts[k].m_size_in_blocks_or_pixels = info.m_levels[k].m_size_in_blocks_or_pixels;
					}
					if (!ct.transcode_mip_chain(p, dsts.data(), info.m_total_levels))
						failed++;
				}
			};
			auto run = [&](const char* pWhat, transcoder_job_pool& pool, const std::atomic<uint64_t>& tasks) {
				for (auto& g : got)
					for (auto& levels : g)
						levels.clear();
				{
					basisu::transcoder_job_pool_scope scope(&pool);
					std::thread a(work, 0U), b(work, 1U);
					a.join();
					b.join();
				}
				if (tasks != num_tasks)
					case_fail("%s: %u tasks queued, expected %u", pWhat, (uint32_t)tasks, (uint32_t)num_tasks);
				for (uint32_t i = 0; i < 10; i++)
					same_levels(pWhat, g_hdr_formats[i % 5], got[i / 5][i % 5], expected[i % 5]);
			};
			test_pool pool(4, true);
			run("concurrent", pool, pool.m_tasks);
			worker_pool workers;
			run("concurrent, worker threads", workers, workers.m_tasks);
			vlog("  %u tasks on worker threads, %u groups\n", (uint32_t)workers.m_tasks, (uint32_t)workers.m_groups);
			if (!workers.m_overlapped)
				case_fail("the two callers' groups didn't overlap");
			if (failed)
				case_fail("%u calls failed", (uint32_t)failed);
			case_end();
		}
	}

	// ---- misuse
	static void check_hdr_misuse()
	{
		const float px[16 * 4] = {};
		const half_float hpx[16 * 4] = {};
		hdr_image_transcoder t;
		t.init_float32(px, 4, 4, 4);

		// One misuse call (true if it did what it must not do): one record from pFunc, nothing written to g.
		guarded g;
		const size_t g_size = 64 * 8;
		auto bad = [&](const std::string& rule, const char* pFunc, const std::function<bool()>& call) {
			if (!case_begin("hdrimage/misuse/%s", rule.c_str()))
				return;
			g.init(g_size, 0xA7);
			if (call())
				case_fail("the call succeeded");
			expect_caller_error(g_hdr_file, pFunc);
			if (!g.untouched())
				case_fail("the output was written");
			case_end();
		};

		hdr_image_transcoder u;
		auto init_bad = [&](const char* pRule, const std::function<bool()>& call) {
			bad(std::string("init/") + pRule, "init", [&] { u.init_float32(px, 4, 4, 4); const bool ok = call(); return ok || u.is_valid(); });
		};
		init_bad("null_float32", [&] { return u.init_float32(nullptr, 4, 4, 4); });
		init_bad("null_half", [&] { return u.init_half(nullptr, 4, 4, 4); });
		init_bad("zero_width", [&] { return u.init_float32(px, 0, 4, 4); });
		init_bad("zero_height", [&] { return u.init_half(hpx, 4, 0, 4); });
		init_bad("width_16385", [&] { return u.init_float32(px, 16385, 1, 3); });
		init_bad("height_16385", [&] { return u.init_half(hpx, 1, 16385, 3); });
		init_bad("comps_0", [&] { return u.init_float32(px, 4, 4, 0); });
		init_bad("comps_1", [&] { return u.init_float32(px, 4, 4, 1); });
		init_bad("comps_2", [&] { return u.init_half(hpx, 4, 4, 2); });
		init_bad("comps_5", [&] { return u.init_half(hpx, 2, 2, 5); });
		init_bad("pitch_below_width", [&] { return u.init_float32(px, 4, 4, 4, 3); });

		for (tf f : { tf::cTFBC7_RGBA, tf::cTFRGBA32, tf::cTFASTC_HDR_6x6_RGBA, tf::cTFTotalTextureFormats, (tf)1000 })
		{
			const std::string n = "/fmt_" + std::to_string((uint32_t)f);
			bad("level_size" + n, "get_image_level_size_in_bytes", [&] { return t.get_image_level_size_in_bytes(f) != 0; });
			bad("single" + n, "transcode", [&] { return t.transcode_image_level(g.data(), 64, f); });
		}

		const hdr_image_transcoder empty;
		bad("level_size/not_initialized", "get_image_level_size_in_bytes", [&] { return empty.get_image_level_size_in_bytes(tf::cTFBC6H) != 0; });
		bad("level_size/div4_enum", "get_image_level_size_in_bytes", [&] { return t.get_image_level_size_in_bytes(tf::cTFBC6H, (div4)3) != 0; });
		bad("single/not_initialized", "transcode", [&] { return empty.transcode_image_level(g.data(), 64, tf::cTFBC6H); });
		bad("single/null_dst", "transcode", [&] { return t.transcode_image_level(nullptr, 64, tf::cTFBC6H); });
		bad("single/zero_size", "transcode", [&] { return t.transcode_image_level(g.data(), 0, tf::cTFBC6H); });
		bad("single/small_pixels", "transcode", [&] { return t.transcode_image_level(g.data(), 15, tf::cTFRGBA_HALF); });
		bad("single/small_pitched", "transcode", [&] { return t.transcode_image_level(g.data(), 18, tf::cTFRGBA_HALF, 0, 5); });
		bad("single/pitch_below_row", "transcode", [&] { return t.transcode_image_level(g.data(), 64, tf::cTFRGBA_HALF, 0, 3); });
		bad("single/pitch_too_large", "transcode", [&] { return t.transcode_image_level(g.data(), 64, tf::cTFBC6H, 0, 8193); });
		bad("single/rows_below_height", "transcode", [&] { return t.transcode_image_level(g.data(), 64, tf::cTFRGBA_HALF, 0, 0, 3); });
		bad("single/rows_below_height_blocks", "transcode", [&] { return t.transcode_image_level(g.data(), 64, tf::cTFBC6H, 0, 0, 1); });
		bad("single/div4_enum", "transcode", [&] { return t.transcode_image_level(g.data(), 64, tf::cTFBC6H, 0, 0, 0, (div4)99); });

		// The 4x4 RGBA_HALF chain: levels of 16, 4 and 1 texels of 8 bytes at 0, 128 and 160.
		const hdr_image_mip_params p;
		hdr_image_mip_params p_bad[4];	// [0]: valid, with an uninitialized object
		p_bad[1].m_fmt = tf::cTFBC1_RGB;
		p_bad[2].m_div4_mode = (div4)3;
		p_bad[3].m_smallest_dimension = 0;
		static const char* const s_names[4] = { "not_initialized", "fmt", "div4_enum", "smallest_dimension_0" };
		image_mip_chain_info info;
		for (uint32_t i = 0; i < 4; i++)
		{
			const hdr_image_transcoder& o = i ? t : empty;
			bad(std::string("info/") + s_names[i], "get_mip_chain_info", [&] {
				info.m_total_levels = 7;
				return o.get_mip_chain_info(p_bad[i], info) || (info.m_total_levels != 0);
			});
			bad(std::string("chain/") + s_names[i], "transcode", [&] {
				const image_mip_level_dst d[3] = { { g.data(), 16, 0 }, { g.data() + 128, 4, 0 }, { g.data() + 160, 1, 0 } };
				return o.transcode_mip_chain(p_bad[i], d, 3);
			});
		}

		// The valid call with one change.
		auto chain = [&](const std::function<void(image_mip_level_dst*, uint32_t&)>& change) {
			image_mip_level_dst d[4] = { { g.data(), 16, 0 }, { g.data() + 128, 4, 0 }, { g.data() + 160, 1, 0 }, { g.data() + 168, 1, 0 } };
			uint32_t n = 3;
			change(d, n);
			return t.transcode_mip_chain(p, d, n);
		};
		if (case_begin("hdrimage/misuse/chain/valid"))
		{
			g.init(g_size, 0xA7);
			if (!chain([](image_mip_level_dst*, uint32_t&) { }))
				case_fail("the valid call failed");
			if (!g.range_is_fill(168, g.m_buf.size()))
				case_fail("wrote past the levels");
			case_end();
		}
		bad("chain/null_levels", "transcode", [&] { return t.transcode_mip_chain(p, nullptr, 3); });
		bad("chain/num_levels_2", "transcode", [&] { return chain([](image_mip_level_dst*, uint32_t& n) { n = 2; }); });
		bad("chain/num_levels_4", "transcode", [&] { return chain([](image_mip_level_dst*, uint32_t& n) { n = 4; }); });
		bad("chain/null_level_2", "transcode", [&] { return chain([](image_mip_level_dst* d, uint32_t&) { d[2].m_pData = nullptr; }); });
		bad("chain/small_level_1", "transcode", [&] { return chain([](image_mip_level_dst* d, uint32_t&) { d[1].m_size_in_blocks_or_pixels = 3; }); });
		bad("chain/pitch_level_1", "transcode", [&] { return chain([](image_mip_level_dst* d, uint32_t&) { d[1].m_row_pitch_in_blocks_or_pixels = 1; }); });
		bad("chain/pitch_max_level_2", "transcode", [&] { return chain([](image_mip_level_dst* d, uint32_t&) { d[2].m_row_pitch_in_blocks_or_pixels = 32769; }); });
		bad("chain/overlap", "transcode", [&] { return chain([&](image_mip_level_dst* d, uint32_t&) { d[1].m_pData = g.data() + 127; }); });

		// basisu_transcoder_init() not called: simulated in the test's own transcoder build.
		for (uint32_t i = 0; i < 2; i++)
			bad(i ? "chain/no_transcoder_init" : "single/no_transcoder_init", "transcode", [&] {
				const bool prev = hdrimage_internal_set_initialized(false);
				const bool ok = i ? chain([](image_mip_level_dst*, uint32_t&) { }) : t.transcode_image_level(g.data(), 64, tf::cTFBC6H);
				hdrimage_internal_set_initialized(prev);
				return ok;
			});
		if (case_begin("hdrimage/misuse/no_transcoder_init_queries"))
		{
			// init_*(), the queries and the maximum don't need it.
			const bool prev = hdrimage_internal_set_initialized(false);
			if ((!u.init_half(hpx, 4, 4, 4)) || (!u.get_mip_chain_info(p, info)) || (u.get_image_level_size_in_bytes(tf::cTFBC6H) != 16) || (hdr_image_get_max_value(tf::cTFBC6H) != 65504.0f))
				case_fail("a query failed");
			hdrimage_internal_set_initialized(prev);
			case_end();
		}
	}
#endif // BASISD_SUPPORT_HDR_IMAGE_INPUT

	void check_hdr_image()
	{
		if (!group_enabled("hdrimage"))
			return;
#if BASISD_SUPPORT_HDR_IMAGE_INPUT
		check_basics();
		check_sanitize();
		check_random_bits();
		check_sizes();
		check_y_flip();
		check_solid();
		check_quality_hdr();
		check_threads();
		check_hdr_misuse();
#else
		if (case_begin("hdrimage/not_compiled"))
		{
			case_skip("BASISD_SUPPORT_HDR_IMAGE_INPUT is 0");
			case_end();
		}
#endif
	}
} // namespace at
