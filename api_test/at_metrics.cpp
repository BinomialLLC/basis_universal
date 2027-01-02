// File: at_metrics.cpp - group metrics: Dual-Oracle (untouched basisu_enc.cpp Oracle 1 + independent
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

// clean-room pure-scalar Oracle 2), exhaustive RGB sweeps, adversarial edge cases (5000x2 overflow,
// poisoned pitch, mixed flat/textured pop==0 UBSan stress), 7-regime randomized differential fuzzer
// (incl. example.cpp-style procedural collages), real-world test_files/ codec distortions, opt-in MT
// (Tier 1 <=6 threads & Tier 2 >6 threads), SIMD dispatch counters, and old/new switch verification.

#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#endif

#include "api_test.h"
#include "at_stdout_capture.h"
#include "../encoder/basisu_metrics_fast.h"
#include "../encoder/basisu_metrics_fast_simd.h"
#include "../encoder/basisu_comp.h"

#include <cfloat>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>
#if !defined(__wasi__) && (!defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__))
#include <thread>
#define AT_METRICS_HAS_STD_THREAD 1
#else
#define AT_METRICS_HAS_STD_THREAD 0
#endif

#if defined(_MSC_VER)
#define AT_METRICS_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define AT_METRICS_NOINLINE __attribute__((noinline))
#else
#define AT_METRICS_NOINLINE
#endif

namespace at
{
namespace
{
	using namespace basisu;

	struct xorshift32
	{
		uint32_t s;
		explicit xorshift32(uint32_t seed) : s(seed ? seed : 0x9E3779B9u) {}
		uint32_t next()
		{
			uint32_t x = s;
			x ^= x << 13;
			x ^= x >> 17;
			x ^= x << 5;
			s = x;
			return x;
		}
		uint32_t range(uint32_t lo, uint32_t hi)
		{
			if (hi <= lo) return lo;
			const uint64_t span = (uint64_t)hi - (uint64_t)lo + 1ULL;
			return lo + (uint32_t)((uint64_t)next() % span);
		}
		bool bit() { return (next() & 1u) != 0; }
	};

	static inline uint64_t dbl_bits(double v)
	{
		uint64_t b = 0;
		memcpy(&b, &v, sizeof(b));
		return b;
	}

	static bool chan_close_fp_variant(const psnr_hvs_chan_metrics& a, const psnr_hvs_chan_metrics& b)
	{
		// Only used on x87 / intentional FMA builds (metrics_fp_variant() returns true).
		auto close = [](double x, double y) -> bool
		{
			const double diff = fabs(x - y);
			const double tol = 1e-4 + 1e-4 * basisu::maximum(fabs(x), fabs(y));
			return diff <= tol;
		};
		return close(a.m_mseh_hvs, b.m_mseh_hvs) &&
			close(a.m_mseh_hvsm, b.m_mseh_hvsm) &&
			close(a.m_psnr_hvs, b.m_psnr_hvs) &&
			close(a.m_psnr_hvsm, b.m_psnr_hvsm);
	}

	static bool ldr_all_equal_bitwise(const ldr_image_metrics_all& a, const ldr_image_metrics_all& b)
	{
		return image_metrics_equal_bitwise(a.m_rgb, b.m_rgb) &&
			image_metrics_equal_bitwise(a.m_rgba, b.m_rgba) &&
			image_metrics_equal_bitwise(a.m_rg, b.m_rg) &&
			image_metrics_equal_bitwise(a.m_r, b.m_r) &&
			image_metrics_equal_bitwise(a.m_g, b.m_g) &&
			image_metrics_equal_bitwise(a.m_b, b.m_b) &&
			image_metrics_equal_bitwise(a.m_a, b.m_a) &&
			image_metrics_equal_bitwise(a.m_y709, b.m_y709) &&
			image_metrics_equal_bitwise(a.m_y601, b.m_y601);
	}

	// Metrics-specific FP-variant check: relaxes from 0-ULP only on builds whose oracle
	// (including basist::astc_ldr_t::dct2f inside basisu_transcoder.cpp) runs with x87 excess
	// precision or FMA contraction (e.g. intentional FMA --golden-dump or x87 -m32 builds).
	static bool metrics_fp_variant()
	{
		return fp_variant() != nullptr;
	}

	static bool hvs_chan_match_o1(const psnr_hvs_chan_metrics& o1, const psnr_hvs_chan_metrics& got)
	{
		if (metrics_fp_variant())
			return chan_close_fp_variant(o1, got);
#if defined(_MSC_VER) && defined(_M_IX86)
		// On 32-bit x86 MSVC, untouched basisu_enc.cpp::vari_4x4_ddof1_times_n returns float in x87 st(0)
		// causing MSVC to evaluate qsum / pop via x87 faddp/fdiv (53-bit intermediates) ONLY in m_mseh_hvsm.
		// Assert 0-ULP bitwise identity on m_mseh_hvs/m_psnr_hvs and <= 1e-7 rel / 1e-8 abs on m_mseh_hvsm/m_psnr_hvsm;
		// full 0-ULP bitwise identity across all fields is still asserted against Oracle 2 (pure IEEE-754 float32) and across all fast backends!
		if ((dbl_bits(o1.m_mseh_hvs) != dbl_bits(got.m_mseh_hvs)) ||
			(dbl_bits(o1.m_psnr_hvs) != dbl_bits(got.m_psnr_hvs)))
			return false;
		auto close_m = [](double x, double y) -> bool
		{
			const double d = fabs(x - y);
			const double tol = 1e-8 + 1e-7 * basisu::maximum(fabs(x), fabs(y));
			return d <= tol;
		};
		return close_m(o1.m_mseh_hvsm, got.m_mseh_hvsm) && close_m(o1.m_psnr_hvsm, got.m_psnr_hvsm);
#else
		return psnr_hvs_chan_metrics_equal_bitwise(o1, got);
#endif
	}

	static bool hvs_match(const psnr_hvs_metrics& a, const psnr_hvs_metrics& b)
	{
		if (!metrics_fp_variant())
		{
#if defined(_MSC_VER) && defined(_M_IX86)
			if (a.m_valid != b.m_valid)
				return false;
			if (!hvs_chan_match_o1(a.m_y_601_8bit, b.m_y_601_8bit) ||
				!hvs_chan_match_o1(a.m_y_601_float, b.m_y_601_float) ||
				!hvs_chan_match_o1(a.m_rgb, b.m_rgb) ||
				!hvs_chan_match_o1(a.m_rgba, b.m_rgba))
				return false;
			for (uint32_t c = 0; c < 4u; ++c)
				if (!hvs_chan_match_o1(a.m_chan[c], b.m_chan[c]))
					return false;
			return true;
#else
			return psnr_hvs_metrics_equal_bitwise(a, b);
#endif
		}
		if (a.m_valid != b.m_valid)
			return false;
		if (!chan_close_fp_variant(a.m_y_601_8bit, b.m_y_601_8bit) ||
			!chan_close_fp_variant(a.m_y_601_float, b.m_y_601_float) ||
			!chan_close_fp_variant(a.m_rgb, b.m_rgb) ||
			!chan_close_fp_variant(a.m_rgba, b.m_rgba))
			return false;
		for (uint32_t c = 0; c < 4u; ++c)
			if (!chan_close_fp_variant(a.m_chan[c], b.m_chan[c]))
				return false;
		return true;
	}

	// Strictly 0-ULP bitwise HVS match on all standard IEEE-754 float32 platforms (including default
	// Win32 MSVC /arch:SSE2, where metrics_fp_variant() == false); relaxes only on x87/FMA oracle builds.
	static bool hvs_match_strict_ieee(const psnr_hvs_metrics& a, const psnr_hvs_metrics& b)
	{
		if (!metrics_fp_variant())
			return psnr_hvs_metrics_equal_bitwise(a, b);
		return hvs_match(a, b);
	}

	// =========================================================================
	// ORACLE 2: Independent Clean-Room Pure-Scalar Reference Implementations
	// (Zero shared code with basisu_enc.cpp OR basisu_metrics_fast.cpp!)
	// =========================================================================

	static void oracle2_ldr_calc(
		const image& a, const image& b,
		uint32_t first_chan, uint32_t total_chans,
		bool avg_comp_error, bool use_601_luma,
		image_metrics& out)
	{
		out.clear();
		const uint32_t w = basisu::minimum(a.get_width(), b.get_width());
		const uint32_t h = basisu::minimum(a.get_height(), b.get_height());
		out.m_width = w;
		out.m_height = h;

		uint64_t sum_abs = 0, sum_sq = 0, sum_a = 0, sum_b = 0;
		uint32_t max_d = 0;

		for (uint32_t y = 0; y < h; ++y)
		{
			for (uint32_t x = 0; x < w; ++x)
			{
				const color_rgba& ca = a(x, y);
				const color_rgba& cb = b(x, y);
				if (total_chans)
				{
					for (uint32_t c = 0; c < total_chans; ++c)
					{
						const int av = ca[first_chan + c];
						const int bv = cb[first_chan + c];
						const uint32_t d = (uint32_t)(av >= bv ? (av - bv) : (bv - av));
						sum_a += (uint64_t)av;
						sum_b += (uint64_t)bv;
						sum_abs += (uint64_t)d;
						sum_sq += (uint64_t)d * (uint64_t)d;
						if (d > max_d) max_d = d;
					}
				}
				else
				{
					const uint32_t la = use_601_luma
						? ((19595u * ca.r + 38470u * ca.g + 7471u * ca.b + 32768u) >> 16u)
						: ((13938u * ca.r + 46869u * ca.g + 4729u * ca.b + 32768u) >> 16u);
					const uint32_t lb = use_601_luma
						? ((19595u * cb.r + 38470u * cb.g + 7471u * cb.b + 32768u) >> 16u)
						: ((13938u * cb.r + 46869u * cb.g + 4729u * cb.b + 32768u) >> 16u);
					const uint32_t d = (la >= lb) ? (la - lb) : (lb - la);
					sum_abs += (uint64_t)d;
					sum_sq += (uint64_t)d * (uint64_t)d;
					if (d > max_d) max_d = d;
					sum_a += (uint64_t)ca.r + (uint64_t)ca.g + (uint64_t)ca.b;
					sum_b += (uint64_t)cb.r + (uint64_t)cb.g + (uint64_t)cb.b;
				}
			}
		}

		out.m_sum_a = sum_a;
		out.m_sum_b = sum_b;
		out.m_max = (double)max_d;

		double denom = (double)w * (double)h;
		if (avg_comp_error)
			denom *= (double)(total_chans ? total_chans : 1u);

		out.m_mean = (float)basisu::clamp<double>((double)sum_abs / denom, 0.0f, 255.0);
		out.m_mean_squared = (float)basisu::clamp<double>((double)sum_sq / denom, 0.0f, 255.0f * 255.0f);
		out.m_rms = (float)sqrt(out.m_mean_squared);
		out.m_psnr = out.m_rms ? (float)basisu::clamp<double>(log10(255.0 / out.m_rms) * 20.0f, 0.0f, 100.0f) : 100.0f;
	}

	// Clean-room PSNR-HVS Oracle 2 (textbook nested loops, runtime NOINLINE N=8 cosf/sqrtf)
	static const float kO2Csf[64] =
	{
		1.608443f, 2.339554f, 2.573509f, 1.608443f, 1.072295f, 0.643377f, 0.504610f, 0.421887f,
		2.144591f, 2.144591f, 1.838221f, 1.354478f, 0.989811f, 0.443708f, 0.428918f, 0.467911f,
		1.838221f, 1.979622f, 1.608443f, 1.072295f, 0.643377f, 0.451493f, 0.372972f, 0.459555f,
		1.838221f, 1.513829f, 1.169777f, 0.887417f, 0.504610f, 0.295806f, 0.321689f, 0.415082f,
		1.429727f, 1.169777f, 0.695543f, 0.459555f, 0.378457f, 0.236102f, 0.249855f, 0.334222f,
		1.072295f, 0.735288f, 0.467911f, 0.402111f, 0.317717f, 0.247453f, 0.227744f, 0.279729f,
		0.525206f, 0.402111f, 0.329937f, 0.295806f, 0.249855f, 0.212687f, 0.214459f, 0.254803f,
		0.357432f, 0.279729f, 0.270896f, 0.262603f, 0.229778f, 0.257351f, 0.249855f, 0.259950f
	};

	static const float kO2Mask[64] =
	{
		0.390625f, 0.826446f, 1.000000f, 0.390625f, 0.173611f, 0.062500f, 0.038447f, 0.026874f,
		0.694444f, 0.694444f, 0.510204f, 0.277008f, 0.147929f, 0.029727f, 0.027778f, 0.033058f,
		0.510204f, 0.591716f, 0.390625f, 0.173611f, 0.062500f, 0.030779f, 0.021004f, 0.031888f,
		0.510204f, 0.346021f, 0.206612f, 0.118906f, 0.038447f, 0.013212f, 0.015625f, 0.026015f,
		0.308642f, 0.206612f, 0.073046f, 0.031888f, 0.021626f, 0.008417f, 0.009426f, 0.016866f,
		0.173611f, 0.081633f, 0.033058f, 0.024414f, 0.015242f, 0.009246f, 0.007831f, 0.011815f,
		0.041649f, 0.024414f, 0.016437f, 0.013212f, 0.009426f, 0.006830f, 0.006944f, 0.009803f,
		0.019290f, 0.011815f, 0.011080f, 0.010412f, 0.007972f, 0.010000f, 0.009426f, 0.010203f
	};

	struct o2_dct_tbl
	{
		float c[8][8];
		float a[8];
	};

	AT_METRICS_NOINLINE static void o2_init_dct(uint32_t N, o2_dct_tbl& t)
	{
		const float pi = 3.14159265358979323846f;
		const float inv = 1.0f / (float)N;
		// Evaluate in double then narrow to float: every 8x8 float32 angle is >= 1.89e-2 f32-ULP
		// from a halfway tie (> 1e7 double-ULP), so this is clean-room independent yet 0-ULP identical across libms.
		t.a[0] = static_cast<float>(std::sqrt(static_cast<double>(inv)));
		for (uint32_t k = 1; k < N; ++k)
			t.a[k] = static_cast<float>(std::sqrt(static_cast<double>(2.0f * inv)));
		for (uint32_t u = 0; u < N; ++u)
			for (uint32_t x = 0; x < N; ++x)
			{
				const float angle = (pi * (float)((2u * x + 1u) * u)) / (2.0f * (float)N);
				t.c[u][x] = static_cast<float>(std::cos(static_cast<double>(angle)));
			}
	}

	static const o2_dct_tbl& o2_get_dct()
	{
		static const o2_dct_tbl s_t = []() { o2_dct_tbl t; o2_init_dct(8u, t); return t; }();
		return s_t;
	}

	static void o2_dct2d(const float in[64], float out[64])
	{
		const o2_dct_tbl& t = o2_get_dct();
		float tmp[64];
		for (uint32_t x = 0; x < 8u; ++x)
			for (uint32_t v = 0; v < 8u; ++v)
			{
				float s = 0.0f;
				for (uint32_t y = 0; y < 8u; ++y)
					s += in[x * 8u + y] * t.c[v][y];
				tmp[x * 8u + v] = s * t.a[v];
			}
		for (uint32_t v = 0; v < 8u; ++v)
			for (uint32_t u = 0; u < 8u; ++u)
			{
				float s = 0.0f;
				for (uint32_t x = 0; x < 8u; ++x)
					s += tmp[x * 8u + v] * t.c[u][x];
				out[u * 8u + v] = s * t.a[u];
			}
	}

	static void o2_vari(const float* p, uint32_t n, float& out_var)
	{
		float m = 0.0f;
		for (uint32_t i = 0; i < n; ++i) m += p[i];
		m /= (float)n;
		float sq = 0.0f;
		for (uint32_t i = 0; i < n; ++i) { const float d = p[i] - m; sq += d * d; }
		out_var = sq * ((float)n / (float)(n - 1u));
	}

	static void o2_mask_strength(const float blk[64], const float dct[64], float& out_mask)
	{
		float mask = 0.0f;
		for (uint32_t i = 1u; i < 64u; ++i)
			mask += (dct[i] * dct[i]) * kO2Mask[i];

		float pop = 0.0f;
		o2_vari(blk, 64u, pop);
		if (pop != 0.0f)
		{
			auto qv = [&](uint32_t x0, uint32_t y0, float& q_out)
			{
				float sub[16];
				uint32_t k = 0;
				for (uint32_t y = 0; y < 4u; ++y)
					for (uint32_t x = 0; x < 4u; ++x)
						sub[k++] = blk[(y0 + y) * 8u + (x0 + x)];
				o2_vari(sub, 16u, q_out);
			};
			float q00 = 0.0f, q40 = 0.0f, q04 = 0.0f, q44 = 0.0f;
			qv(0, 0, q00);
			qv(4, 0, q40);
			qv(0, 4, q04);
			qv(4, 4, q44);
			const float qsum = ((q00 + q40) + q04) + q44;
			pop = qsum / pop;
		}
		out_mask = sqrtf(mask * pop / 16.0f / 64.0f);
	}

	static void oracle2_psnr_hvs_chan(const image& a, const image& b, int chan, psnr_hvs_chan_metrics& res)
	{
		clear_obj(res);
		const uint32_t w = basisu::minimum(a.get_width(), b.get_width());
		const uint32_t h = basisu::minimum(a.get_height(), b.get_height());
		const uint32_t nbx = (w + 7u) / 8u, nby = (h + 7u) / 8u;

		double sum_hvs = 0.0, sum_hvsm = 0.0;
		for (uint32_t by = 0; by < nby; ++by)
		{
			for (uint32_t bx = 0; bx < nbx; ++bx)
			{
				float ab[64], bb[64];
				for (uint32_t y = 0; y < 8u; ++y)
				{
					const uint32_t ay = basisu::minimum(by * 8u + y, a.get_height() - 1u);
					const uint32_t byc = basisu::minimum(by * 8u + y, b.get_height() - 1u);
					for (uint32_t x = 0; x < 8u; ++x)
					{
						const uint32_t ax = basisu::minimum(bx * 8u + x, a.get_width() - 1u);
						const uint32_t bxc = basisu::minimum(bx * 8u + x, b.get_width() - 1u);
						const color_rgba ca = a(ax, ay);
						const color_rgba cb = b(bxc, byc);
						if (chan == -1)
						{
							const uint8_t ya = (uint8_t)std::round(16.0f + 65.481f * (float)ca.r * (1.0f / 255.0f) + 128.553f * (float)ca.g * (1.0f / 255.0f) + 24.966f * (float)ca.b * (1.0f / 255.0f));
							const uint8_t yb = (uint8_t)std::round(16.0f + 65.481f * (float)cb.r * (1.0f / 255.0f) + 128.553f * (float)cb.g * (1.0f / 255.0f) + 24.966f * (float)cb.b * (1.0f / 255.0f));
							ab[y * 8u + x] = (float)ya * (1.0f / 255.0f);
							bb[y * 8u + x] = (float)yb * (1.0f / 255.0f);
						}
						else if (chan == -2)
						{
							ab[y * 8u + x] = (16.0f + (65.481f / 255.0f) * (float)ca.r + (128.553f / 255.0f) * (float)ca.g + (24.966f / 255.0f) * (float)ca.b) * (1.0f / 255.0f);
							bb[y * 8u + x] = (16.0f + (65.481f / 255.0f) * (float)cb.r + (128.553f / 255.0f) * (float)cb.g + (24.966f / 255.0f) * (float)cb.b) * (1.0f / 255.0f);
						}
						else
						{
							const uint32_t uch = (uint32_t)chan;
							ab[y * 8u + x] = (float)ca[uch] * (1.0f / 255.0f);
							bb[y * 8u + x] = (float)cb[uch] * (1.0f / 255.0f);
						}
					}
				}

				float ad[64], bd[64];
				o2_dct2d(ab, ad);
				o2_dct2d(bb, bd);
				float ma = 0.0f, mb = 0.0f;
				o2_mask_strength(ab, ad, ma);
				o2_mask_strength(bb, bd, mb);
				if (mb > ma) ma = mb;

				for (uint32_t i = 0; i < 64u; ++i)
				{
					float u = fabsf(ad[i] - bd[i]);
					const float w1 = u * kO2Csf[i];
					sum_hvs += (double)(w1 * w1);
					if (i != 0u)
					{
						const float thr = ma / kO2Mask[i];
						u = (u < thr) ? 0.0f : (u - thr);
					}
					const float w2 = u * kO2Csf[i];
					sum_hvsm += (double)(w2 * w2);
				}
			}
		}

		const double samples = (double)((uint64_t)nbx * (uint64_t)nby * 64ULL);
		res.m_mseh_hvs = sum_hvs / samples;
		res.m_mseh_hvsm = sum_hvsm / samples;
		res.m_psnr_hvs = psnr_hvs_calc_psnr(res.m_mseh_hvs, 1.0f);
		res.m_psnr_hvsm = psnr_hvs_calc_psnr(res.m_mseh_hvsm, 1.0f);
	}

	static void oracle2_psnr_hvs_metrics(const image& a, const image& b, psnr_hvs_metrics& m)
	{
		m.clear();
		oracle2_psnr_hvs_chan(a, b, -1, m.m_y_601_8bit);
		oracle2_psnr_hvs_chan(a, b, -2, m.m_y_601_float);
		double sh_rgb = 0.0, sm_rgb = 0.0, sh_rgba = 0.0, sm_rgba = 0.0;
		for (uint32_t c = 0; c < 4u; ++c)
		{
			oracle2_psnr_hvs_chan(a, b, (int)c, m.m_chan[c]);
			if (c < 3u) { sh_rgb += m.m_chan[c].m_mseh_hvs; sm_rgb += m.m_chan[c].m_mseh_hvsm; }
			sh_rgba += m.m_chan[c].m_mseh_hvs;
			sm_rgba += m.m_chan[c].m_mseh_hvsm;
		}
		sh_rgb /= 3.0f; sm_rgb /= 3.0f;
		sh_rgba /= 4.0f; sm_rgba /= 4.0f;
		m.m_rgb.m_mseh_hvs = sh_rgb; m.m_rgb.m_mseh_hvsm = sm_rgb;
		m.m_rgb.m_psnr_hvs = psnr_hvs_calc_psnr(sh_rgb, 1.0f);
		m.m_rgb.m_psnr_hvsm = psnr_hvs_calc_psnr(sm_rgb, 1.0f);
		m.m_rgba.m_mseh_hvs = sh_rgba; m.m_rgba.m_mseh_hvsm = sm_rgba;
		m.m_rgba.m_psnr_hvs = psnr_hvs_calc_psnr(sh_rgba, 1.0f);
		m.m_rgba.m_psnr_hvsm = psnr_hvs_calc_psnr(sm_rgba, 1.0f);
		m.m_valid = true;
	}

	// =========================================================================
	// Helpers: Backends, Poisoned Pitch Images, Procedural Collage Generator
	// =========================================================================

	static std::vector<metrics_simd_backend> available_backends()
	{
		std::vector<metrics_simd_backend> out;
		const metrics_simd_backend all[4] =
		{
			metrics_simd_backend::cScalar,
			metrics_simd_backend::cSSE41,
			metrics_simd_backend::cAVX2,
			metrics_simd_backend::cNEON
		};
		for (metrics_simd_backend b : all)
			if (metrics_is_backend_available(b))
				out.push_back(b);
		return out;
	}

	// Creates an image with non-tight pitch and poisons every padding pixel with random/0xA5 bytes.
	static void init_with_poisoned_pitch(image& img, uint32_t w, uint32_t h, uint32_t extra_pitch, xorshift32& rng)
	{
		const uint32_t pitch = w + extra_pitch;
		img.resize(w, h, pitch, color_rgba(0xA5, 0x5A, 0xC3, 0x3C));
		if (extra_pitch)
		{
			color_rgba* p = img.get_ptr();
			for (uint32_t y = 0; y < h; ++y)
			{
				for (uint32_t x = w; x < pitch; ++x)
				{
					const uint32_t v = rng.next();
					p[(size_t)y * pitch + x].set(v & 255u, (v >> 8) & 255u, (v >> 16) & 255u, (v >> 24) & 255u);
				}
			}
		}
	}

	// example/example.cpp-style create_artificial_ldr_image procedural collage generator:
	// solid boxes, lines, circles, RGBA & alpha-only bitmap debug_text, 4-corner bilinear gradients,
	// noise patches, and cropped patches from real test_files/ photos!
	static void generate_artificial_collage(
		xorshift32& rng, uint32_t w, uint32_t h, uint32_t extra_pitch, bool use_alpha,
		const std::vector<image>& real_photos, image& img)
	{
		auto rand_col = [&]() -> color_rgba
		{
			return color_rgba((int)rng.range(0, 255), (int)rng.range(0, 255), (int)rng.range(0, 255), use_alpha ? (int)rng.range(0, 255) : 255);
		};

		init_with_poisoned_pitch(img, w, h, extra_pitch, rng);
		img.fill_box(0, 0, w, h, rand_col());

		const uint32_t num_ops = rng.range(4, 32);
		for (uint32_t k = 0; k < num_ops; ++k)
		{
			const color_rgba c = rand_col();
			const uint32_t op = rng.range(0, 14);
			if (op <= 2)
			{
				uint32_t xs = rng.range(0, w - 1u), xe = rng.range(0, w - 1u);
				uint32_t ys = rng.range(0, h - 1u), ye = rng.range(0, h - 1u);
				if (xs > xe) std::swap(xs, xe);
				if (ys > ye) std::swap(ys, ye);
				img.fill_box(xs, ys, xe - xs + 1u, ye - ys + 1u, c);
			}
			else if (op <= 5)
			{
				draw_line(img, (int)rng.range(0, w - 1u), (int)rng.range(0, h - 1u), (int)rng.range(0, w - 1u), (int)rng.range(0, h - 1u), c);
			}
			else if (op == 6)
			{
				draw_circle(img, (int)rng.range(0, w - 1u), (int)rng.range(0, h - 1u), (int)rng.range(1, 32), c);
			}
			else if (op <= 8)
			{
				char buf[12] = {};
				const uint32_t len = rng.range(1, 8);
				for (uint32_t j = 0; j < len; ++j)
					buf[j] = (char)rng.range(33, 126);
				const bool alpha_only = use_alpha && rng.bit();
				img.debug_text(rng.range(0, w - 1u), rng.range(0, h - 1u), rng.range(1, 2), rng.range(1, 2), c, nullptr, alpha_only, "%s", buf);
			}
			else if (op <= 11)
			{
				const uint32_t xs = rng.range(0, w - 1u), ys = rng.range(0, h - 1u);
				const uint32_t xe = basisu::minimum(w - 1u, xs + rng.range(1, 48));
				const uint32_t ye = basisu::minimum(h - 1u, ys + rng.range(1, 48));
				const color_rgba c0 = c, c1 = rand_col(), c2 = rand_col(), c3 = rand_col();
				const bool noise_flag = (rng.range(0, 4) == 0);
				for (uint32_t y = ys; y <= ye; ++y)
				{
					const float fy = (ye > ys) ? ((float)(y - ys) / (float)(ye - ys)) : 0.0f;
					for (uint32_t x = xs; x <= xe; ++x)
					{
						if (noise_flag)
							img(x, y) = rand_col();
						else
						{
							const float fx = (xe > xs) ? ((float)(x - xs) / (float)(xe - xs)) : 0.0f;
							color_rgba q;
							for (uint32_t ch = 0; ch < 4u; ++ch)
							{
								const float top = (float)c0[ch] * (1.0f - fx) + (float)c1[ch] * fx;
								const float bot = (float)c2[ch] * (1.0f - fx) + (float)c3[ch] * fx;
								q[ch] = (uint8_t)basisu::clamp<int>((int)(top * (1.0f - fy) + bot * fy + 0.5f), 0, 255);
							}
							if (!use_alpha) q.a = 255;
							img(x, y) = q;
						}
					}
				}
			}
			else if (!real_photos.empty())
			{
				const image& src = real_photos[rng.next() % real_photos.size()];
				const uint32_t xs = rng.range(0, w - 1u), ys = rng.range(0, h - 1u);
				const uint32_t pw = basisu::minimum(w - xs, basisu::minimum(src.get_width(), rng.range(4, 48)));
				const uint32_t ph = basisu::minimum(h - ys, basisu::minimum(src.get_height(), rng.range(4, 48)));
				const uint32_t sx0 = (src.get_width() > pw) ? rng.range(0, src.get_width() - pw) : 0u;
				const uint32_t sy0 = (src.get_height() > ph) ? rng.range(0, src.get_height() - ph) : 0u;
				for (uint32_t y = 0; y < ph; ++y)
				{
					for (uint32_t x = 0; x < pw; ++x)
					{
						color_rgba q = src(sx0 + x, sy0 + y);
						if (!use_alpha) q.a = 255;
						img(xs + x, ys + y) = q;
					}
				}
			}
		}
	}

	// Cross-checks LDR all + single + PSNR-HVS against BOTH Oracle 1 and Oracle 2 across every backend (ST & optional MT).
	static void verify_pair_dual_oracle(
		const char* label,
		const image& a, const image& b,
		const std::vector<metrics_simd_backend>& backends,
		bool check_hvs,
		bool check_all_single_combos,
		job_pool* pPoolA, // e.g. 4 threads (Tier 1 <= 6)
		job_pool* pPoolB) // e.g. 8 threads (Tier 2 > 6)
	{
		// ---- Oracle 1 (untouched basisu_enc.cpp) & Oracle 2 (clean-room scalar) for LDR fused-all
		ldr_image_metrics_all o1, o2;
		o1.m_rgb.calc(a, b, 0, 3);  oracle2_ldr_calc(a, b, 0, 3, true, false, o2.m_rgb);
		o1.m_rgba.calc(a, b, 0, 4); oracle2_ldr_calc(a, b, 0, 4, true, false, o2.m_rgba);
		o1.m_rg.calc(a, b, 0, 2);   oracle2_ldr_calc(a, b, 0, 2, true, false, o2.m_rg);
		o1.m_r.calc(a, b, 0, 1);    oracle2_ldr_calc(a, b, 0, 1, true, false, o2.m_r);
		o1.m_g.calc(a, b, 1, 1);    oracle2_ldr_calc(a, b, 1, 1, true, false, o2.m_g);
		o1.m_b.calc(a, b, 2, 1);    oracle2_ldr_calc(a, b, 2, 1, true, false, o2.m_b);
		o1.m_a.calc(a, b, 3, 1);    oracle2_ldr_calc(a, b, 3, 1, true, false, o2.m_a);
		o1.m_y709.calc(a, b, 0, 0); oracle2_ldr_calc(a, b, 0, 0, true, false, o2.m_y709);
		o1.m_y601.calc(a, b, 0, 0, true, true); oracle2_ldr_calc(a, b, 0, 0, true, true, o2.m_y601);

		auto cmp_all = [&](const char* who, const ldr_image_metrics_all& got)
		{
			const std::pair<const char*, std::pair<const image_metrics*, const image_metrics*>> fields[9] =
			{
				{ "RGB",  { &o1.m_rgb,  &got.m_rgb } },
				{ "RGBA", { &o1.m_rgba, &got.m_rgba } },
				{ "RG",   { &o1.m_rg,   &got.m_rg } },
				{ "R",    { &o1.m_r,    &got.m_r } },
				{ "G",    { &o1.m_g,    &got.m_g } },
				{ "B",    { &o1.m_b,    &got.m_b } },
				{ "A",    { &o1.m_a,    &got.m_a } },
				{ "Y709", { &o1.m_y709, &got.m_y709 } },
				{ "Y601", { &o1.m_y601, &got.m_y601 } },
			};
			for (const auto& f : fields)
			{
				if (!image_metrics_equal_bitwise(*f.second.first, *f.second.second))
				{
					case_fail("%s [%s] LDR %s bitwise mismatch: oracle1(max=%.0f mean=%.9g rms=%.9g psnr=%.9g sa=%llu sb=%llu) vs got(max=%.0f mean=%.9g rms=%.9g psnr=%.9g sa=%llu sb=%llu)",
						label, who, f.first,
						f.second.first->m_max, f.second.first->m_mean, f.second.first->m_rms, f.second.first->m_psnr,
						(unsigned long long)f.second.first->m_sum_a, (unsigned long long)f.second.first->m_sum_b,
						f.second.second->m_max, f.second.second->m_mean, f.second.second->m_rms, f.second.second->m_psnr,
						(unsigned long long)f.second.second->m_sum_a, (unsigned long long)f.second.second->m_sum_b);
				}
			}
		};

		cmp_all("Oracle2", o2);

		for (metrics_simd_backend bk : backends)
		{
			ldr_image_metrics_all got;
			if (!calc_ldr_image_metrics_all_fast_ex(a, b, got, bk, nullptr))
				case_fail("%s [%s ST] calc_ldr_image_metrics_all_fast_ex returned false", label, metrics_backend_name(bk));
			else
				cmp_all(metrics_backend_name(bk), got);

			if (pPoolA)
			{
				ldr_image_metrics_all got_mt;
				if (!calc_ldr_image_metrics_all_fast_ex(a, b, got_mt, bk, pPoolA))
					case_fail("%s [%s MT4] calc_ldr_image_metrics_all_fast_ex returned false", label, metrics_backend_name(bk));
				else
					cmp_all("MT4", got_mt);
			}
		}

		if (check_all_single_combos)
		{
			struct combo { uint32_t fc, tc; bool avg, l601; };
			const combo combos[] =
			{
				{ 0, 1, true, false }, { 1, 1, true, false }, { 2, 1, true, false }, { 3, 1, true, false },
				{ 0, 1, false, false }, { 0, 2, false, false }, { 1, 3, false, false }, { 2, 2, false, false },
				{ 0, 2, true, false }, { 1, 2, true, false }, { 2, 2, true, false },
				{ 0, 3, true, false }, { 1, 3, true, false }, { 0, 4, true, false },
				{ 0, 3, false, false }, { 0, 4, false, false }, { 1, 2, false, false },
				{ 0, 0, true, false }, { 0, 0, true, true }, { 0, 0, false, false }, { 0, 0, false, true },
				{ 1, 0, true, false }, { 3, 0, true, true }
			};
			for (const combo& cb : combos)
			{
				image_metrics ref1, ref2;
				ref1.calc(a, b, cb.fc, cb.tc, cb.avg, cb.l601);
				oracle2_ldr_calc(a, b, cb.fc, cb.tc, cb.avg, cb.l601, ref2);
				if (!image_metrics_equal_bitwise(ref1, ref2))
					case_fail("%s [Oracle2 single fc=%u tc=%u avg=%d 601=%d] mismatch", label, cb.fc, cb.tc, (int)cb.avg, (int)cb.l601);

				for (metrics_simd_backend bk : backends)
				{
					image_metrics got;
					got.m_psnr = std::nan(""); got.m_ssim = 99.0; got.m_has_neg = true;
					if (!calc_ldr_image_metrics_fast_ex(a, b, cb.fc, cb.tc, cb.avg, cb.l601, got, bk, nullptr))
						case_fail("%s [%s single] returned false", label, metrics_backend_name(bk));
					else if (!image_metrics_equal_bitwise(ref1, got))
						case_fail("%s [%s single fc=%u tc=%u avg=%d 601=%d] bitwise mismatch", label, metrics_backend_name(bk), cb.fc, cb.tc, (int)cb.avg, (int)cb.l601);

					if (pPoolA)
					{
						image_metrics got_mt;
						got_mt.m_psnr = std::nan("");
						if (!calc_ldr_image_metrics_fast_ex(a, b, cb.fc, cb.tc, cb.avg, cb.l601, got_mt, bk, pPoolA) ||
							!image_metrics_equal_bitwise(ref1, got_mt))
							case_fail("%s [%s single MT4 fc=%u tc=%u avg=%d 601=%d] bitwise mismatch", label, metrics_backend_name(bk), cb.fc, cb.tc, (int)cb.avg, (int)cb.l601);
					}
				}
			}
		}

		if (check_hvs)
		{
			psnr_hvs_metrics h1, h2;
			if (!psnr_hvs_compute_metrics(a, b, h1))
			{
				case_fail("%s Oracle1 psnr_hvs_compute_metrics failed", label);
				return;
			}
			oracle2_psnr_hvs_metrics(a, b, h2);
			if (!hvs_match(h1, h2))
			{
				case_fail("%s [Oracle2 HVS] mismatch: o1(RGB %.12g/%.12g Y8 %.12g/%.12g) vs o2(RGB %.12g/%.12g Y8 %.12g/%.12g)",
					label, h1.m_rgb.m_psnr_hvs, h1.m_rgb.m_psnr_hvsm, h1.m_y_601_8bit.m_psnr_hvs, h1.m_y_601_8bit.m_psnr_hvsm,
					h2.m_rgb.m_psnr_hvs, h2.m_rgb.m_psnr_hvsm, h2.m_y_601_8bit.m_psnr_hvs, h2.m_y_601_8bit.m_psnr_hvsm);
			}

			for (metrics_simd_backend bk : backends)
			{
				psnr_hvs_metrics got;
				if (!psnr_hvs_compute_metrics_fast_ex(a, b, got, bk, nullptr))
					case_fail("%s [%s HVS ST] returned false", label, metrics_backend_name(bk));
				else if (!hvs_match(h1, got) || !hvs_match_strict_ieee(h2, got))
				{
					case_fail("%s [%s HVS ST] bitwise mismatch: o1(RGB %.12g/%.12g bits=%016llx/%016llx) o2(bits=%016llx/%016llx) vs got(RGB %.12g/%.12g bits=%016llx/%016llx)",
						label, metrics_backend_name(bk),
						h1.m_rgb.m_mseh_hvs, h1.m_rgb.m_mseh_hvsm, (unsigned long long)dbl_bits(h1.m_rgb.m_mseh_hvs), (unsigned long long)dbl_bits(h1.m_rgb.m_mseh_hvsm),
						(unsigned long long)dbl_bits(h2.m_rgb.m_mseh_hvs), (unsigned long long)dbl_bits(h2.m_rgb.m_mseh_hvsm),
						got.m_rgb.m_mseh_hvs, got.m_rgb.m_mseh_hvsm, (unsigned long long)dbl_bits(got.m_rgb.m_mseh_hvs), (unsigned long long)dbl_bits(got.m_rgb.m_mseh_hvsm));
				}

				if (pPoolA)
				{
					psnr_hvs_metrics got_t1;
					if (!psnr_hvs_compute_metrics_fast_ex(a, b, got_t1, bk, pPoolA) || !hvs_match(h1, got_t1) || !hvs_match_strict_ieee(h2, got_t1))
						case_fail("%s [%s HVS MT-Tier1(4T)] bitwise mismatch", label, metrics_backend_name(bk));
				}
				if (pPoolB)
				{
					psnr_hvs_metrics got_t2;
					if (!psnr_hvs_compute_metrics_fast_ex(a, b, got_t2, bk, pPoolB) || !hvs_match(h1, got_t2) || !hvs_match_strict_ieee(h2, got_t2))
						case_fail("%s [%s HVS MT-Tier2(8T)] bitwise mismatch", label, metrics_backend_name(bk));
				}
			}
		}
	}

	AT_METRICS_NOINLINE static void run_negative_bitwise_checks(
		const image& b, const image_metrics& vm_single, const psnr_hvs_metrics& vm_hvs)
	{
		auto bump_1ulp = [](double v) -> double
		{
			uint64_t u = dbl_bits(v);
			u ^= 1ULL;
			double r = 0.0;
			memcpy(&r, &u, sizeof(r));
			return r;
		};

		image_metrics im_bad = vm_single;
		if (!image_metrics_equal_bitwise(vm_single, im_bad))
			case_fail("image_metrics_equal_bitwise self-compare failed");
		im_bad = vm_single; im_bad.m_width += 1u;
		if (image_metrics_equal_bitwise(vm_single, im_bad)) case_fail("image_metrics_equal_bitwise missed m_width diff");
		im_bad = vm_single; im_bad.m_max = bump_1ulp(im_bad.m_max);
		if (image_metrics_equal_bitwise(vm_single, im_bad)) case_fail("image_metrics_equal_bitwise missed 1-ULP m_max diff");
		im_bad = vm_single; im_bad.m_mean = bump_1ulp(im_bad.m_mean);
		if (image_metrics_equal_bitwise(vm_single, im_bad)) case_fail("image_metrics_equal_bitwise missed 1-ULP m_mean diff");
		im_bad = vm_single; im_bad.m_mean_squared = bump_1ulp(im_bad.m_mean_squared);
		if (image_metrics_equal_bitwise(vm_single, im_bad)) case_fail("image_metrics_equal_bitwise missed 1-ULP m_mean_squared diff");
		im_bad = vm_single; im_bad.m_rms = bump_1ulp(im_bad.m_rms);
		if (image_metrics_equal_bitwise(vm_single, im_bad)) case_fail("image_metrics_equal_bitwise missed 1-ULP m_rms diff");
		im_bad = vm_single; im_bad.m_psnr = bump_1ulp(im_bad.m_psnr);
		if (image_metrics_equal_bitwise(vm_single, im_bad)) case_fail("image_metrics_equal_bitwise missed 1-ULP m_psnr diff");
		im_bad = vm_single; im_bad.m_sum_a += 1ULL;
		if (image_metrics_equal_bitwise(vm_single, im_bad)) case_fail("image_metrics_equal_bitwise missed m_sum_a diff");
		im_bad = vm_single; im_bad.m_sum_b += 1ULL;
		if (image_metrics_equal_bitwise(vm_single, im_bad)) case_fail("image_metrics_equal_bitwise missed m_sum_b diff");

		psnr_hvs_chan_metrics hc_bad = vm_hvs.m_rgb;
		if (!psnr_hvs_chan_metrics_equal_bitwise(vm_hvs.m_rgb, hc_bad))
			case_fail("psnr_hvs_chan_metrics_equal_bitwise self-compare failed");
		hc_bad = vm_hvs.m_rgb; hc_bad.m_mseh_hvs = bump_1ulp(hc_bad.m_mseh_hvs);
		if (psnr_hvs_chan_metrics_equal_bitwise(vm_hvs.m_rgb, hc_bad)) case_fail("psnr_hvs_chan_metrics_equal_bitwise missed 1-ULP m_mseh_hvs diff");
		hc_bad = vm_hvs.m_rgb; hc_bad.m_mseh_hvsm = bump_1ulp(hc_bad.m_mseh_hvsm);
		if (psnr_hvs_chan_metrics_equal_bitwise(vm_hvs.m_rgb, hc_bad)) case_fail("psnr_hvs_chan_metrics_equal_bitwise missed 1-ULP m_mseh_hvsm diff");
		hc_bad = vm_hvs.m_rgb; hc_bad.m_psnr_hvs = bump_1ulp(hc_bad.m_psnr_hvs);
		if (psnr_hvs_chan_metrics_equal_bitwise(vm_hvs.m_rgb, hc_bad)) case_fail("psnr_hvs_chan_metrics_equal_bitwise missed 1-ULP m_psnr_hvs diff");
		hc_bad = vm_hvs.m_rgb; hc_bad.m_psnr_hvsm = bump_1ulp(hc_bad.m_psnr_hvsm);
		if (psnr_hvs_chan_metrics_equal_bitwise(vm_hvs.m_rgb, hc_bad)) case_fail("psnr_hvs_chan_metrics_equal_bitwise missed 1-ULP m_psnr_hvsm diff");

		psnr_hvs_metrics hm_bad = vm_hvs;
		hm_bad.m_valid = !hm_bad.m_valid;
		if (psnr_hvs_metrics_equal_bitwise(vm_hvs, hm_bad)) case_fail("psnr_hvs_metrics_equal_bitwise missed m_valid diff");
		hm_bad = vm_hvs; hm_bad.m_y_601_float.m_psnr_hvsm = bump_1ulp(hm_bad.m_y_601_float.m_psnr_hvsm);
		if (psnr_hvs_metrics_equal_bitwise(vm_hvs, hm_bad)) case_fail("psnr_hvs_metrics_equal_bitwise missed 1-ULP Y601F diff");
		hm_bad = vm_hvs; hm_bad.m_chan[2].m_mseh_hvs = bump_1ulp(hm_bad.m_chan[2].m_mseh_hvs);
		if (psnr_hvs_metrics_equal_bitwise(vm_hvs, hm_bad)) case_fail("psnr_hvs_metrics_equal_bitwise missed 1-ULP chan[2] diff");

		image empty_neg;
		image_metrics neg_s;
		ldr_image_metrics_all neg_all;
		psnr_hvs_metrics neg_hvs;
		if (calc_ldr_image_metrics_maybe_fast(empty_neg, b, 0, 3, true, false, neg_s, 1, true) ||
			calc_ldr_image_metrics_all_maybe_fast(empty_neg, b, neg_all, 1, true) ||
			psnr_hvs_compute_metrics_maybe_fast(empty_neg, b, neg_hvs, 1, true))
			case_fail("*_maybe_fast(verify=true) unexpectedly succeeded on empty image");
	}

	AT_METRICS_NOINLINE static void run_simd_disable_explicit_checks(const image& a, const image& b)
	{
		// Explicit SIMD backends MUST report unavailable and fail closed returning false with 0 dispatches (even scalar) when SIMD is disabled (P2-8).
		metrics_reset_simd_dispatch_counters();
		const metrics_simd_backend simd_backends[3] = {
			metrics_simd_backend::cSSE41,
			metrics_simd_backend::cAVX2,
			metrics_simd_backend::cNEON
		};
		for (metrics_simd_backend bk : simd_backends)
		{
			if (metrics_is_backend_available(bk))
				case_fail("metrics_is_backend_available(%s) unexpectedly true while g_use_simd_if_available=false", metrics_backend_name(bk));
			image_metrics tmp_im;
			ldr_image_metrics_all tmp_all;
			psnr_hvs_chan_metrics tmp_ch;
			psnr_hvs_metrics tmp_hvs;
			if (calc_ldr_image_metrics_fast_ex(a, b, 0, 3, true, false, tmp_im, bk) ||
				calc_ldr_image_metrics_all_fast_ex(a, b, tmp_all, bk) ||
				psnr_hvs_compute_chan_fast_ex(a, b, 0, tmp_ch, bk) ||
				psnr_hvs_compute_metrics_fast_ex(a, b, tmp_hvs, bk))
				case_fail("explicit *_fast_ex(%s) did not fail closed while g_use_simd_if_available=false", metrics_backend_name(bk));
		}
		const metrics_simd_dispatch_counters after_closed = metrics_get_simd_dispatch_counters();
		if (after_closed.m_ldr_scalar || after_closed.m_ldr_sse41 || after_closed.m_ldr_avx2 || after_closed.m_ldr_neon ||
			after_closed.m_hvs_scalar || after_closed.m_hvs_sse41 || after_closed.m_hvs_avx2 || after_closed.m_hvs_neon)
			case_fail("dispatch counters non-zero after fail-closed explicit backend calls under g_use_simd_if_available=false");
	}

	AT_METRICS_NOINLINE static void run_uninit_release_checks(const image& a, const image& b)
	{
#ifdef NDEBUG
		// Calling fast metrics without basisu_encoder_init() is unsupported: Debug asserts via
		// BASISU_ASSERT_CALLER_ERROR(), Release logs to stderr, zeroes outputs (0 PSNR / 0 MSE),
		// returns false (or cScalar for metrics_get_active_backend()), and executes 0 dispatches.
		// Runs with g_use_simd_if_available and g_cpu_supports_* at their live values so
		// !g_library_initialized is tested in isolation (not masked by SIMD-disabled state).
		struct init_restore_guard
		{
			bool orig;
			init_restore_guard() : orig(g_library_initialized) { g_library_initialized = false; }
			~init_restore_guard() { g_library_initialized = orig; }
		} init_guard;

		metrics_reset_simd_dispatch_counters();

		std::string captured_out, captured_err;
		std::vector<std::string> cap_fails;
		{
			at::stdout_capture cap_out(stdout);
			at::stdout_capture cap_err(stderr);

			if (metrics_is_backend_available(metrics_simd_backend::cAuto) ||
				metrics_is_backend_available(metrics_simd_backend::cScalar) ||
				metrics_is_backend_available(metrics_simd_backend::cSSE41) ||
				metrics_is_backend_available(metrics_simd_backend::cAVX2) ||
				metrics_is_backend_available(metrics_simd_backend::cNEON))
				cap_fails.push_back("metrics_is_backend_available returned true while !g_library_initialized");

			if (metrics_get_active_backend() != metrics_simd_backend::cScalar)
				cap_fails.push_back("metrics_get_active_backend did not return cScalar while !g_library_initialized");

			image_metrics im;
			im.m_psnr = 99.0;
			im.m_mean_squared = 12.5;
			im.m_width = 7u;
			im.m_height = 9u;
			if (calc_ldr_image_metrics_fast(a, b, 0, 3, true, false, im) ||
				(im.m_psnr != 0.0) || (im.m_mean_squared != 0.0) || (im.m_width != 0u) || (im.m_height != 0u))
				cap_fails.push_back("calc_ldr_image_metrics_fast did not fail closed with 0 PSNR/MSE while !g_library_initialized");

			ldr_image_metrics_all all_m;
			all_m.m_rgb.m_psnr = 99.0;
			all_m.m_rgb.m_mean_squared = 11.0;
			all_m.m_y601.m_psnr = 88.0;
			if (calc_ldr_image_metrics_all_fast(a, b, all_m) ||
				(all_m.m_rgb.m_psnr != 0.0) || (all_m.m_rgb.m_mean_squared != 0.0) || (all_m.m_y601.m_psnr != 0.0))
				cap_fails.push_back("calc_ldr_image_metrics_all_fast did not fail closed with 0 PSNR/MSE while !g_library_initialized");

			psnr_hvs_chan_metrics hch;
			hch.m_mseh_hvs = 1.5;
			hch.m_mseh_hvsm = 2.5;
			hch.m_psnr_hvs = 99.0;
			hch.m_psnr_hvsm = 88.0;
			if (psnr_hvs_compute_chan_fast(a, b, 0, hch) ||
				(hch.m_mseh_hvs != 0.0) || (hch.m_mseh_hvsm != 0.0) || (hch.m_psnr_hvs != 0.0) || (hch.m_psnr_hvsm != 0.0))
				cap_fails.push_back("psnr_hvs_compute_chan_fast did not fail closed with 0 PSNR/MSE while !g_library_initialized");

			psnr_hvs_metrics hm;
			hm.m_valid = true;
			hm.m_rgb.m_mseh_hvs = 3.5;
			hm.m_rgb.m_mseh_hvsm = 4.5;
			hm.m_rgb.m_psnr_hvs = 99.0;
			hm.m_rgb.m_psnr_hvsm = 88.0;
			if (psnr_hvs_compute_metrics_fast(a, b, hm) || hm.m_valid ||
				(hm.m_rgb.m_mseh_hvs != 0.0) || (hm.m_rgb.m_mseh_hvsm != 0.0) ||
				(hm.m_rgb.m_psnr_hvs != 0.0) || (hm.m_rgb.m_psnr_hvsm != 0.0))
				cap_fails.push_back("psnr_hvs_compute_metrics_fast did not fail closed with 0 PSNR/MSE while !g_library_initialized");

			// Explicit backend calls must also fail closed while !g_library_initialized.
			const metrics_simd_backend explicit_bks[4] = {
				metrics_simd_backend::cScalar,
				metrics_simd_backend::cSSE41,
				metrics_simd_backend::cAVX2,
				metrics_simd_backend::cNEON
			};
			for (metrics_simd_backend bk : explicit_bks)
			{
				im.m_psnr = 77.0;
				all_m.m_rgb.m_psnr = 77.0;
				hch.m_psnr_hvs = 77.0;
				hm.m_valid = true;
				hm.m_rgb.m_psnr_hvs = 77.0;
				if (calc_ldr_image_metrics_fast_ex(a, b, 0, 3, true, false, im, bk) || (im.m_psnr != 0.0) ||
					calc_ldr_image_metrics_all_fast_ex(a, b, all_m, bk) || (all_m.m_rgb.m_psnr != 0.0) ||
					psnr_hvs_compute_chan_fast_ex(a, b, 0, hch, bk) || (hch.m_psnr_hvs != 0.0) ||
					psnr_hvs_compute_metrics_fast_ex(a, b, hm, bk) || hm.m_valid || (hm.m_rgb.m_psnr_hvs != 0.0))
					cap_fails.push_back(std::string("explicit *_fast_ex(") + metrics_backend_name(bk) + ") did not fail closed while !g_library_initialized");
			}

			im.m_psnr = 99.0;
			if (calc_ldr_image_metrics_maybe_fast(a, b, 0, 3, true, false, im, 0, false) || (im.m_psnr != 0.0))
				cap_fails.push_back("calc_ldr_image_metrics_maybe_fast(oracle) did not fail closed while !g_library_initialized");

			all_m.m_rgb.m_psnr = 99.0;
			if (calc_ldr_image_metrics_all_maybe_fast(a, b, all_m, 0, false) || (all_m.m_rgb.m_psnr != 0.0))
				cap_fails.push_back("calc_ldr_image_metrics_all_maybe_fast(oracle) did not fail closed while !g_library_initialized");

			hm.m_valid = true;
			hm.m_rgb.m_psnr_hvs = 99.0;
			if (psnr_hvs_compute_metrics_maybe_fast(a, b, hm, 0, false) || hm.m_valid || (hm.m_rgb.m_psnr_hvs != 0.0))
				cap_fails.push_back("psnr_hvs_compute_metrics_maybe_fast(oracle) did not fail closed while !g_library_initialized");

			print_ldr_image_metrics_fast(a, b);
			if (print_psnr_hvs_image_metrics_fast(a, b))
				cap_fails.push_back("print_psnr_hvs_image_metrics_fast did not fail closed while !g_library_initialized");

			if (print_ldr_image_metrics_maybe_fast(a, b, 0, false) || print_psnr_hvs_image_metrics_maybe_fast(a, b, 0, false))
				cap_fails.push_back("print_*_maybe_fast did not fail closed while !g_library_initialized");

			if (strcmp(basisu_metrics_engine_tag(0), "uninitialized") != 0 ||
				strcmp(basisu_metrics_engine_tag(1), "uninitialized") != 0 ||
				strcmp(basisu_metrics_engine_tag(), "uninitialized") != 0)
				cap_fails.push_back("basisu_metrics_engine_tag did not fail closed with \"uninitialized\" while !g_library_initialized");

			captured_out = cap_out.finish();
			captured_err = cap_err.finish();
		}

		for (const std::string& msg : cap_fails)
			case_fail("%s", msg.c_str());

		if (!captured_out.empty())
			case_fail("uninitialized fast metrics emitted unexpected stdout: %s", captured_out.c_str());
		if (captured_err.find("basisu_encoder_init()") == std::string::npos)
			case_fail("uninitialized fast metrics did not log basisu_encoder_init() error to stderr");

		const metrics_simd_dispatch_counters after_uninit = metrics_get_simd_dispatch_counters();
		if (after_uninit.m_ldr_scalar || after_uninit.m_ldr_sse41 || after_uninit.m_ldr_avx2 || after_uninit.m_ldr_neon ||
			after_uninit.m_hvs_scalar || after_uninit.m_hvs_sse41 || after_uninit.m_hvs_avx2 || after_uninit.m_hvs_neon)
			case_fail("dispatch counters non-zero while !g_library_initialized");
#else
		BASISU_NOTE_UNUSED(a);
		BASISU_NOTE_UNUSED(b);
#endif
	}

	AT_METRICS_NOINLINE static void run_p2_5_debug_metrics_checks(const image& a, job_pool& pool4)
	{
		// P2-5: Verify per-compressor m_use_fast_metrics & m_verify_fast_metrics propagate to
		// internal ASTC LDR / XUBC7 debug metric prints (runs with normal SIMD active!).
		image src16(16, 16);
		for (uint32_t y = 0; y < 16u; ++y)
			for (uint32_t x = 0; x < 16u; ++x)
				src16(x, y) = a(x, y);

		const basist::basis_tex_format dbg_fmts[2] = {
			basist::basis_tex_format::cXUASTC_LDR_4x4,
			basist::basis_tex_format::cXUBC7
		};
		auto sum_ldr_disp = []() -> uint64_t
		{
			const metrics_simd_dispatch_counters c = metrics_get_simd_dispatch_counters();
			return c.m_ldr_scalar + c.m_ldr_sse41 + c.m_ldr_avx2 + c.m_ldr_neon;
		};
		auto run_one = [&](basist::basis_tex_format df, bool dbg_flag, int use_fast_ovr, bool verify_ovr) -> uint64_t
		{
			metrics_reset_simd_dispatch_counters();
			auto pP = std::make_unique<basis_compressor_params>();
			pP->m_pJob_pool = &pool4;
			pP->set_format_mode(df);
			pP->m_source_images.push_back(src16);
			pP->m_create_ktx2_file = true;
			pP->m_status_output = false;
			pP->m_debug = dbg_flag;
			pP->m_compute_stats = true;
			pP->m_print_stats = true;
			pP->m_xuastc_ldr_effort_level = 0;
			pP->m_xubc7_effort_level = 0;
			pP->m_use_fast_metrics = use_fast_ovr;
			pP->m_verify_fast_metrics = verify_ovr;
			auto pC = std::make_unique<basis_compressor>();
			if (!pC->init(*pP) || pC->process() != basis_compressor::cECSuccess)
				case_fail("P2-5 debug-print encode failed fmt=%d dbg=%d fast=%d", (int)df, (int)dbg_flag, use_fast_ovr);
			return sum_ldr_disp();
		};
		for (basist::basis_tex_format df : dbg_fmts)
		{
			// Global=true, param=0 (force oracle): 0 fast dispatches (neither internal debug print nor final stats).
			basisu_set_use_fast_metrics(true);
			basisu_set_verify_fast_metrics(false);
			const uint64_t disp_oracle = run_one(df, true, 0, false);
			if (disp_oracle != 0)
				case_fail("P2-5: m_use_fast_metrics=0 (global=true) still dispatched fast metrics (%llu) fmt=%d",
					(unsigned long long)disp_oracle, (int)df);

			// Global=false, param=1 (force fast) + verify=true: compare m_debug=false baseline vs m_debug=true
			// to prove the internal codec debug metric print itself dispatched fast (+>=1 over final stats).
			basisu_set_use_fast_metrics(false);
			basisu_set_verify_fast_metrics(false);
			const uint64_t disp_nodebug = run_one(df, false, 1, false);
			const uint64_t disp_debug = run_one(df, true, 1, true);
			if (disp_debug < disp_nodebug + 1u)
				case_fail("P2-5: m_use_fast_metrics=1 (global=false) debug=%llu did not exceed nodebug=%llu by >=1 (fmt=%d)",
					(unsigned long long)disp_debug, (unsigned long long)disp_nodebug, (int)df);
		}
	}

} // anonymous namespace

	void check_metrics()
	{
		if (!group_enabled("metrics"))
			return;

		const std::vector<metrics_simd_backend> backends = available_backends();
		auto pPool1 = std::make_unique<job_pool>(1);
		auto pPool4 = std::make_unique<job_pool>(4);
		auto pPool8 = std::make_unique<job_pool>(8);
		job_pool& pool1 = *pPool1;
		job_pool& pool4 = *pPool4;
		job_pool& pool8 = *pPool8;

		// 0. Always-on verification of precomputed 8x8 DCT-II basis tables (288 bytes: 32 B s_dct8_a + 256 B s_dct8_c)
		//    against double-precision sqrt/cos narrowed to float (bit-exact on IEEE builds, 1e-6f on FP-variant builds).
		if (case_begin("metrics/dct8_table_verify"))
		{
			static_assert(sizeof(basist::astc_ldr_t::dct2f::s_dct8_a) == 32u, "s_dct8_a must be 32 bytes");
			static_assert(sizeof(basist::astc_ldr_t::dct2f::s_dct8_c) == 256u, "s_dct8_c must be 256 bytes");

			const float pi = 3.14159265358979323846f;
			const float inv_n = 1.0f / 8.0f;
			for (uint32_t v = 0; v < 8u; ++v)
			{
				const float expected_a = (v == 0u)
					? static_cast<float>(std::sqrt(static_cast<double>(inv_n)))
					: static_cast<float>(std::sqrt(static_cast<double>(2.0f * inv_n)));
				const float got_a = basist::astc_ldr_t::dct2f::s_dct8_a[v];
				if (metrics_fp_variant())
				{
					if (fabsf(got_a - expected_a) > 1e-6f)
						case_fail("s_dct8_a[%u] mismatch: got=%.9g expected=%.9g diff=%.3e", v, (double)got_a, (double)expected_a, (double)fabsf(got_a - expected_a));
				}
				else
				{
					uint32_t b_got = 0, b_exp = 0;
					memcpy(&b_got, &got_a, sizeof(b_got));
					memcpy(&b_exp, &expected_a, sizeof(b_exp));
					if (b_got != b_exp)
						case_fail("s_dct8_a[%u] bit mismatch: 0x%08x vs 0x%08x (got=%.9g expected=%.9g)", v, b_got, b_exp, (double)got_a, (double)expected_a);
				}
			}

			for (uint32_t u = 0; u < 8u; ++u)
			{
				for (uint32_t x = 0; x < 8u; ++x)
				{
					const float angle = (pi * static_cast<float>((2u * x + 1u) * u)) / 16.0f;
					const float expected_c = static_cast<float>(std::cos(static_cast<double>(angle)));
					const float got_c = basist::astc_ldr_t::dct2f::s_dct8_c[u][x];
					if (metrics_fp_variant())
					{
						if (fabsf(got_c - expected_c) > 1e-6f)
							case_fail("s_dct8_c[%u][%u] mismatch: got=%.9g expected=%.9g diff=%.3e", u, x, (double)got_c, (double)expected_c, (double)fabsf(got_c - expected_c));
					}
					else
					{
						uint32_t b_got = 0, b_exp = 0;
						memcpy(&b_got, &got_c, sizeof(b_got));
						memcpy(&b_exp, &expected_c, sizeof(b_exp));
						if (b_got != b_exp)
							case_fail("s_dct8_c[%u][%u] bit mismatch: 0x%08x vs 0x%08x (got=%.9g expected=%.9g)", u, x, b_got, b_exp, (double)got_c, (double)expected_c);
					}
				}
			}

			// Verify dct2f::init(8, 8) forward transform matches independent Oracle 2 DCT
			basist::astc_ldr_t::dct2f dct8;
			if (!dct8.init(8u, 8u))
			{
				case_fail("dct2f::init(8, 8) failed");
			}
			else
			{
				float in_blk[64], out_dct2f[64], out_o2[64];
				xorshift32 rng(0xDC780001u);
				for (uint32_t i = 0; i < 64u; ++i)
					in_blk[i] = static_cast<float>(rng.next() & 255u) * (1.0f / 255.0f);
				basist::astc_ldr_t::fvec work;
				dct8.forward(in_blk, out_dct2f, work);
				o2_dct2d(in_blk, out_o2);
				for (uint32_t i = 0; i < 64u; ++i)
				{
					if (metrics_fp_variant())
					{
						if (fabsf(out_dct2f[i] - out_o2[i]) > 1e-4f)
							case_fail("dct2f(8,8) vs o2_dct2d[%u] mismatch: got=%.9g o2=%.9g", i, (double)out_dct2f[i], (double)out_o2[i]);
					}
					else
					{
						uint32_t b1 = 0, b2 = 0;
						memcpy(&b1, &out_dct2f[i], sizeof(b1));
						memcpy(&b2, &out_o2[i], sizeof(b2));
						if (b1 != b2)
							case_fail("dct2f(8,8) vs o2_dct2d[%u] bit mismatch: 0x%08x vs 0x%08x (%.9g vs %.9g)", i, b1, b2, (double)out_dct2f[i], (double)out_o2[i]);
					}
				}
			}

			case_end();
		}

		// 1. Exhaustive (in --full) / boundary + halfway-rounding (in quick) RGB luma & Y601_8Bit/Y601_Float sweep
		if (case_begin("metrics/luma_and_y601_rgb_sweep"))
		{
			// 1a. Verify ACTUAL implementation psnr_hvs_compute_chan_fast_ex(-1/-2) on ALL 512 boundary RGB triples
			//     {0,1,2,127,128,253,254,255}^3 + IEEE-754 near-halfway rounding triples (where fract(y) is near 0.5)!
			{
				std::vector<color_rgba> triples;
				const uint8_t bvals[8] = { 0u, 1u, 2u, 127u, 128u, 253u, 254u, 255u };
				for (uint8_t r : bvals)
					for (uint8_t g : bvals)
						for (uint8_t b : bvals)
							triples.push_back(color_rgba(r, g, b, 255u));

				const float inv255 = 1.0f / 255.0f;
				for (uint32_t r = 0; r < 256u; r += 3u)
				{
					for (uint32_t g = 0; g < 256u; g += 3u)
					{
						for (uint32_t b = 0; b < 256u; b += 3u)
						{
							const float yf = (((16.0f + (65.481f * (float)r) * inv255) + (128.553f * (float)g) * inv255) + (24.966f * (float)b) * inv255);
							const float fr = yf - floorf(yf);
							if (fr >= 0.498f && fr <= 0.502f && triples.size() < 4096u)
								triples.push_back(color_rgba((int)r, (int)g, (int)b, 255));
						}
					}
				}

				const uint32_t side = 64u;
				image a(side, side), b(side, side);
				for (uint32_t i = 0; i < side * side; ++i)
				{
					const color_rgba c = triples[i % triples.size()];
					a(i % side, i / side) = c;
					b(i % side, i / side).set(255u - c.r, (c.g + 13u) & 255u, (c.b ^ 0x5Au) & 255u, 255u);
				}

				for (int ch : { (int)psnr_hvs_channel_use::cUse601Y8Bit, (int)psnr_hvs_channel_use::cUse601YFloat })
				{
					psnr_hvs_chan_metrics ref_c, ref_o2;
					psnr_hvs_compute_chan(a, b, ch, ref_c);
					oracle2_psnr_hvs_chan(a, b, ch, ref_o2);
					for (metrics_simd_backend bk : backends)
					{
						psnr_hvs_chan_metrics got_c;
						if (!psnr_hvs_compute_chan_fast_ex(a, b, ch, got_c, bk, nullptr) ||
							!hvs_chan_match_o1(ref_c, got_c) ||
							(!metrics_fp_variant() && !psnr_hvs_chan_metrics_equal_bitwise(ref_o2, got_c)))
							case_fail("Y601 boundary/halfway real-impl mismatch ch=%d backend=%s", ch, metrics_backend_name(bk));
					}
				}
			}

			// 1b. In --full mode, also verify ALL 256^3 = 16,777,216 RGB triples against get_psnr_hvs_601_y!
			if (g_opts.full())
			{
				uint32_t mismatches_y8 = 0;
				const float inv255 = 1.0f / 255.0f;
				for (uint32_t r = 0; r < 256u; ++r)
					for (uint32_t g = 0; g < 256u; ++g)
						for (uint32_t b = 0; b < 256u; ++b)
						{
							const uint8_t ref_y8 = get_psnr_hvs_601_y(color_rgba((int)r, (int)g, (int)b, 255));
							const float yf = (((16.0f + (65.481f * (float)r) * inv255) + (128.553f * (float)g) * inv255) + (24.966f * (float)b) * inv255);
							const uint8_t fast_y8 = (uint8_t)(int)(yf + 0.5f);
							if (ref_y8 != fast_y8 && mismatches_y8++ == 0u)
								case_fail("get_psnr_hvs_601_y mismatch at (%u,%u,%u): ref=%u fast=%u", r, g, b, ref_y8, fast_y8);
						}
			}

			// 1c. Direct SIMD Y601/Y709 verification on 65,536 distinct RGB pairs + explicit (0,0,0)/(255,255,255) & boundary triples
			image a(256, 256), b(256, 256);
			for (uint32_t y = 0; y < 256u; ++y)
			{
				for (uint32_t x = 0; x < 256u; ++x)
				{
					a(x, y).set((int)x, (int)y, (int)((x * 17u + y * 31u) & 255u), 255);
					b(x, y).set((int)(255u - x), (int)((y + 73u) & 255u), (int)((x ^ y) & 255u), 255);
				}
			}
			a(0, 0).set(0, 0, 0, 255);       b(0, 0).set(255, 255, 255, 255);
			a(1, 0).set(255, 255, 255, 255); b(1, 0).set(0, 0, 0, 255);
			const uint8_t bv6[6] = { 0u, 1u, 127u, 128u, 254u, 255u };
			uint32_t idx = 2u;
			for (uint8_t r : bv6)
				for (uint8_t g : bv6)
					for (uint8_t bl : bv6)
					{
						a(idx & 255u, idx >> 8u).set(r, g, bl, 255u);
						b(idx & 255u, idx >> 8u).set(255u - r, 255u - g, 255u - bl, 255u);
						++idx;
					}

			image_metrics ref709, ref601;
			ref709.calc(a, b, 0, 0, true, false);
			ref601.calc(a, b, 0, 0, true, true);
			for (metrics_simd_backend bk : backends)
			{
				ldr_image_metrics_all got;
				if (!calc_ldr_image_metrics_all_fast_ex(a, b, got, bk, nullptr) ||
					!image_metrics_equal_bitwise(ref709, got.m_y709) ||
					!image_metrics_equal_bitwise(ref601, got.m_y601))
					case_fail("SIMD luma mismatch on backend %s", metrics_backend_name(bk));
			}
			case_end();
		}

		// 2. Empty & Invalid Argument Contract (NEVER invokes crashing/asserting oracles on 0x0!)
		if (case_begin("metrics/empty_and_invalid_contract"))
		{
			image empty0(0, 0), empty_w(0, 16), empty_h(16, 0), valid(8, 8);
			valid.fill_box(0, 0, 8, 8, color_rgba(10, 20, 30, 255));

			const std::pair<const image*, const image*> empty_pairs[4] =
			{
				{ &empty0, &empty0 }, { &empty_w, &valid }, { &valid, &empty_h }, { &empty0, &valid }
			};

			for (const auto& ep : empty_pairs)
			{
				for (metrics_simd_backend bk : backends)
				{
					image_metrics im; im.m_psnr = 42.0;
					if (calc_ldr_image_metrics_fast_ex(*ep.first, *ep.second, 0, 3, true, false, im, bk, nullptr) || im.m_psnr != 0.0)
						case_fail("empty single LDR did not return false + clear on %s", metrics_backend_name(bk));

					ldr_image_metrics_all all; all.m_rgb.m_psnr = 42.0;
					if (calc_ldr_image_metrics_all_fast_ex(*ep.first, *ep.second, all, bk, nullptr) || all.m_rgb.m_psnr != 0.0)
						case_fail("empty all LDR did not return false + clear on %s", metrics_backend_name(bk));

					psnr_hvs_chan_metrics cm; cm.m_psnr_hvs = 42.0;
					if (psnr_hvs_compute_chan_fast_ex(*ep.first, *ep.second, 0, cm, bk, nullptr) || cm.m_psnr_hvs != 0.0)
						case_fail("empty HVS chan did not return false + clear on %s", metrics_backend_name(bk));

					psnr_hvs_metrics hm; hm.m_valid = true;
					if (psnr_hvs_compute_metrics_fast_ex(*ep.first, *ep.second, hm, bk, nullptr) || hm.m_valid)
						case_fail("empty HVS metrics did not return false + clear on %s", metrics_backend_name(bk));
				}
			}

			// Invalid channel arguments & uint32_t wrap
			image_metrics im;
			if (calc_ldr_image_metrics_fast(valid, valid, 4, 1, true, false, im) ||
				calc_ldr_image_metrics_fast(valid, valid, 3, 2, true, false, im) ||
				calc_ldr_image_metrics_fast(valid, valid, 1, 0xFFFFFFFFu, true, false, im))
				case_fail("invalid (first_chan, total_chans) unexpectedly succeeded");

			psnr_hvs_chan_metrics cm;
			if (psnr_hvs_compute_chan_fast(valid, valid, -3, cm) ||
				psnr_hvs_compute_chan_fast(valid, valid, 4, cm))
				case_fail("invalid HVS chan unexpectedly succeeded");

			// Fail-closed explicit unavailable backends (zero silent scalar fallback, zero SIGILL!)
			const metrics_simd_backend all4[4] =
			{
				metrics_simd_backend::cScalar, metrics_simd_backend::cSSE41,
				metrics_simd_backend::cAVX2, metrics_simd_backend::cNEON
			};
			for (metrics_simd_backend bk : all4)
			{
				if (!metrics_is_backend_available(bk))
				{
					ldr_image_metrics_all all;
					psnr_hvs_metrics hm;
					if (calc_ldr_image_metrics_all_fast_ex(valid, valid, all, bk, nullptr))
						case_fail("unavailable backend %s unexpectedly succeeded for LDR", metrics_backend_name(bk));
					if (psnr_hvs_compute_metrics_fast_ex(valid, valid, hm, bk, nullptr))
						case_fail("unavailable backend %s unexpectedly succeeded for HVS", metrics_backend_name(bk));
				}
			}

			// Invalid enum value (metrics_simd_backend)99 must fail closed cleanly
			{
				const metrics_simd_backend bad_bk = static_cast<metrics_simd_backend>(99u);
				ldr_image_metrics_all all; all.m_rgb.m_psnr = std::nan("");
				psnr_hvs_metrics hm; hm.m_valid = true;
				if (metrics_is_backend_available(bad_bk) || strcmp(metrics_backend_name(bad_bk), "Unknown") != 0 ||
					calc_ldr_image_metrics_all_fast_ex(valid, valid, all, bad_bk, nullptr) || all.m_rgb.m_psnr != 0.0 ||
					psnr_hvs_compute_metrics_fast_ex(valid, valid, hm, bad_bk, nullptr) || hm.m_valid)
					case_fail("invalid enum backend 99 did not fail closed");
			}

			// basisu_metrics_engine_tag() must reflect oracle vs active fast backend cleanly
			{
				const bool prev_fast = basisu_get_use_fast_metrics();
				const metrics_simd_backend act = metrics_get_active_backend();
				const char* expected_fast_tag = "fastscalar";
				if (act == metrics_simd_backend::cAVX2) expected_fast_tag = "AVX2";
				else if (act == metrics_simd_backend::cNEON) expected_fast_tag = "NEON";
				else if (act == metrics_simd_backend::cSSE41)
#if defined(__EMSCRIPTEN__) && defined(__wasm_simd128__)
					expected_fast_tag = "WASM SIMD";
#else
					expected_fast_tag = "SSE4.1";
#endif
				if (strcmp(basisu_metrics_engine_tag(0), "oracle") != 0)
					case_fail("basisu_metrics_engine_tag(0) = \"%s\", expected \"oracle\"", basisu_metrics_engine_tag(0));
				if (strcmp(basisu_metrics_engine_tag(1), expected_fast_tag) != 0)
					case_fail("basisu_metrics_engine_tag(1) = \"%s\", expected \"%s\"", basisu_metrics_engine_tag(1), expected_fast_tag);
				basisu_set_use_fast_metrics(false);
				if (strcmp(basisu_metrics_engine_tag(-1), "oracle") != 0)
					case_fail("basisu_metrics_engine_tag(-1) with fast=false was \"%s\"", basisu_metrics_engine_tag(-1));
				basisu_set_use_fast_metrics(true);
				if (strcmp(basisu_metrics_engine_tag(-1), expected_fast_tag) != 0)
					case_fail("basisu_metrics_engine_tag(-1) with fast=true was \"%s\"", basisu_metrics_engine_tag(-1));
				basisu_set_use_fast_metrics(prev_fast);
			}

			// print_ldr_image_metrics_maybe_fast must return false on empty images without printing
			if (print_ldr_image_metrics_maybe_fast(empty0, valid, 0, false) ||
				print_ldr_image_metrics_maybe_fast(empty0, valid, 1, false) ||
				print_ldr_image_metrics_maybe_fast(valid, empty_h, 1, true))
				case_fail("print_ldr_image_metrics_maybe_fast succeeded on empty image");

			// Pre-dirtied output structs (NaN/99/true) must match fresh oracle structs bit-for-bit on valid input!
			{
				image valid2(8, 8);
				valid2.fill_box(0, 0, 8, 8, color_rgba(14, 24, 34, 250));
				image_metrics ref_im; ref_im.calc(valid, valid2, 0, 3);
				psnr_hvs_metrics ref_hm; psnr_hvs_compute_metrics(valid, valid2, ref_hm);
				for (metrics_simd_backend bk : backends)
				{
					ldr_image_metrics_all dirty_all;
					dirty_all.m_rgb.m_psnr = std::nan(""); dirty_all.m_rgb.m_ssim = 99.0; dirty_all.m_rgb.m_has_neg = true;
					if (!calc_ldr_image_metrics_all_fast_ex(valid, valid2, dirty_all, bk, nullptr) ||
						!image_metrics_equal_bitwise(ref_im, dirty_all.m_rgb))
						case_fail("pre-dirtied ldr_image_metrics_all not cleanly overwritten on %s", metrics_backend_name(bk));

					psnr_hvs_metrics dirty_hm;
					dirty_hm.m_valid = false; dirty_hm.m_rgb.m_psnr_hvs = std::nan("");
					if (!psnr_hvs_compute_metrics_fast_ex(valid, valid2, dirty_hm, bk, nullptr) || !hvs_match(ref_hm, dirty_hm))
						case_fail("pre-dirtied psnr_hvs_metrics not cleanly overwritten on %s", metrics_backend_name(bk));
				}
			}

			case_end();
		}

		// 3. Adversarial Edge-Case Matrix (5000x2 max-contrast overflow, two-different-flat-blocks UBSan,
		//    poisoned pitch, mismatched padded dimensions, 1x1 / prime / 1D strips, ST & MT)
		if (case_begin("metrics/edge_cases_dual_oracle"))
		{
			xorshift32 rng(0x13579BDFu);

			// 3a. Ultra-wide max-contrast strip (5000x2, 0 vs 255) -> catches NEON uint16_t (>2048px) & vpmaddwd row-flush bugs!
			{
				image a, b;
				init_with_poisoned_pitch(a, 5000, 2, 13, rng);
				init_with_poisoned_pitch(b, 5000, 2, 7, rng);
				a.fill_box(0, 0, 5000, 2, color_rgba(0, 0, 0, 0));
				b.fill_box(0, 0, 5000, 2, color_rgba(255, 255, 255, 255));
				verify_pair_dual_oracle("wide_5000x2_max_contrast", a, b, backends, false, true, &pool4, nullptr);
			}

			// 3b. Two DIFFERENT flat 8x8 blocks (all-100 vs all-120) + mixed flat/identical/textured batch -> UBSan pop==0 stress!
			{
				image a, b;
				init_with_poisoned_pitch(a, 64, 16, 5, rng);
				init_with_poisoned_pitch(b, 64, 16, 9, rng);
				for (uint32_t by = 0; by < 2u; ++by)
				{
					for (uint32_t bx = 0; bx < 8u; ++bx)
					{
						const uint32_t mode = (by * 8u + bx) % 4u;
						for (uint32_t y = 0; y < 8u; ++y)
						{
							for (uint32_t x = 0; x < 8u; ++x)
							{
								const uint32_t px = bx * 8u + x, py = by * 8u + y;
								if (mode == 0u) // different flat blocks -> pop == 0.0f on BOTH a and b!
								{
									a(px, py).set(100, 100, 100, 255);
									b(px, py).set(120, 80, 140, 255);
								}
								else if (mode == 1u) // identical block -> skipped!
								{
									const uint32_t v = (px * 7u + py * 13u) & 255u;
									a(px, py).set((int)v, (int)((v + 30u) & 255u), (int)((v + 90u) & 255u), 255);
									b(px, py) = a(px, py);
								}
								else if (mode == 2u) // flat a (pop==0) vs textured b (pop>0)
								{
									a(px, py).set(50, 50, 50, 255);
									b(px, py).set((int)((x ^ y) * 30u), (int)((x * 33u) & 255u), (int)((y * 31u) & 255u), 255);
								}
								else // textured a vs textured b with varying alpha
								{
									const uint32_t va = rng.next(), vb = rng.next();
									a(px, py).set(va & 255u, (va >> 8) & 255u, (va >> 16) & 255u, (va >> 24) & 255u);
									b(px, py).set(vb & 255u, (vb >> 8) & 255u, (vb >> 16) & 255u, (vb >> 24) & 255u);
								}
							}
						}
					}
				}
				verify_pair_dual_oracle("mixed_flat_pop0_batch", a, b, backends, true, true, &pool4, &pool8);
			}

			// 3c. Mismatched dimensions (a=61x53 vs b=64x56 block-padded like basisu_comp, AND a > b) + poisoned pitch
			{
				image a, b;
				init_with_poisoned_pitch(a, 61, 53, 11, rng);
				init_with_poisoned_pitch(b, 64, 56, 3, rng);
				for (uint32_t y = 0; y < 53u; ++y)
					for (uint32_t x = 0; x < 61u; ++x)
					{
						const uint32_t v = rng.next();
						a(x, y).set(v & 255u, (v >> 8) & 255u, (v >> 16) & 255u, 255u);
					}
				for (uint32_t y = 0; y < 56u; ++y)
					for (uint32_t x = 0; x < 64u; ++x)
					{
						const color_rgba src = a(basisu::minimum(x, 60u), basisu::minimum(y, 52u));
						// Deliberately make padded border in b differ from edge-clamped a to verify independent a/b clamping!
						const int delta = (x >= 61u || y >= 53u) ? 40 : (int)rng.range(0, 6) - 3;
						b(x, y).set(
							basisu::clamp<int>((int)src.r + delta, 0, 255),
							basisu::clamp<int>((int)src.g - delta, 0, 255),
							basisu::clamp<int>((int)src.b + delta, 0, 255),
							255);
					}
				verify_pair_dual_oracle("mismatched_padded_61x53_vs_64x56", a, b, backends, true, true, &pool4, &pool8);
				verify_pair_dual_oracle("mismatched_swapped_64x56_vs_61x53", b, a, backends, true, false, &pool4, nullptr);
			}

			// 3d. Key small / odd / prime / 1D strip sizes + identical images
			const uint32_t dims[][2] =
			{
				{ 1, 1 }, { 3, 5 }, { 7, 7 }, { 8, 8 }, { 9, 13 }, { 15, 17 }, { 31, 33 }, { 1, 137 }, { 137, 1 }
			};
			for (const auto& d : dims)
			{
				image a, b;
				init_with_poisoned_pitch(a, d[0], d[1], rng.range(0, 15), rng);
				init_with_poisoned_pitch(b, d[0], d[1], rng.range(0, 15), rng);
				for (uint32_t y = 0; y < d[1]; ++y)
					for (uint32_t x = 0; x < d[0]; ++x)
					{
						const uint32_t va = rng.next(), vb = rng.next();
						a(x, y).set(va & 255u, (va >> 8) & 255u, (va >> 16) & 255u, (va >> 24) & 255u);
						b(x, y).set(vb & 255u, (vb >> 8) & 255u, (vb >> 16) & 255u, (vb >> 24) & 255u);
					}
				char lbl[64];
				snprintf(lbl, sizeof(lbl), "dim_%ux%u", d[0], d[1]);
				verify_pair_dual_oracle(lbl, a, b, backends, true, false, nullptr, nullptr);
				verify_pair_dual_oracle("identical_pair", a, a, backends, true, false, nullptr, nullptr);
			}

			// 3e. Large >= 65536 px image exercising LDR opt-in MT row bands
			{
				image a, b;
				init_with_poisoned_pitch(a, 257, 257, 7, rng);
				init_with_poisoned_pitch(b, 257, 257, 11, rng);
				for (uint32_t y = 0; y < 257u; ++y)
					for (uint32_t x = 0; x < 257u; ++x)
					{
						const uint32_t va = rng.next(), vb = rng.next();
						a(x, y).set(va & 255u, (va >> 8) & 255u, (va >> 16) & 255u, (va >> 24) & 255u);
						b(x, y).set(vb & 255u, (vb >> 8) & 255u, (vb >> 16) & 255u, (vb >> 24) & 255u);
					}
				verify_pair_dual_oracle("mt_ldr_257x257", a, b, backends, false, true, &pool4, &pool8);
			}

			// 3f. Tight-buffer (extra_pitch == 0) over-read sweep for ASan/Valgrind (1..65 widths x 1..9 heights!)
			{
				const uint32_t widths[] = { 1, 2, 3, 4, 7, 8, 9, 15, 16, 17, 23, 24, 25, 31, 32, 33, 47, 48, 49, 63, 64, 65 };
				const uint32_t heights[] = { 1, 2, 3, 7, 8, 9 };
				for (uint32_t wi = 0; wi < sizeof(widths) / sizeof(widths[0]); ++wi)
				{
					const uint32_t tw = widths[wi];
					const uint32_t th = heights[wi % (sizeof(heights) / sizeof(heights[0]))];
					image a(tw, th), b(tw, th); // strictly tight pitch == width!
					for (uint32_t y = 0; y < th; ++y)
						for (uint32_t x = 0; x < tw; ++x)
						{
							const uint32_t va = rng.next(), vb = rng.next();
							a(x, y).set(va & 255u, (va >> 8) & 255u, (va >> 16) & 255u, (va >> 24) & 255u);
							b(x, y).set(vb & 255u, (vb >> 8) & 255u, (vb >> 16) & 255u, (vb >> 24) & 255u);
						}
					char lbl[48];
					snprintf(lbl, sizeof(lbl), "tight_pitch_%ux%u", tw, th);
					verify_pair_dual_oracle(lbl, a, b, backends, true, (wi < 6u), nullptr, nullptr);
				}
			}

			// 3g. All-flat differing HVS batch (!any_mask_nonzero & !any_true(nonzero_mask) else branches!),
			//     0..9 non-identical block count sweep, secondary Y601-equal skip, and alpha-only diff!
			{
				image a(64, 8), b(64, 8);
				a.fill_box(0, 0, 64, 8, color_rgba(100, 100, 100, 255));
				b.fill_box(0, 0, 64, 8, color_rgba(120, 80, 140, 255));
				verify_pair_dual_oracle("all_flat_differing_64x8", a, b, backends, true, false, &pool4, &pool8);

				image ya(64, 8), yb(64, 8);
				ya.fill_box(0, 0, 64, 8, color_rgba(100, 100, 100, 255));
				yb.fill_box(0, 0, 64, 8, color_rgba(101, 100, 99, 255)); // RGB differs, 8-bit Y601 identical!
				verify_pair_dual_oracle("y601_equal_rgb_diff_64x8", ya, yb, backends, true, false, nullptr, nullptr);

				image aa(64, 8), ab(64, 8);
				aa.fill_box(0, 0, 64, 8, color_rgba(77, 133, 201, 255));
				ab.fill_box(0, 0, 64, 8, color_rgba(77, 133, 201, 128)); // ONLY alpha differs!
				verify_pair_dual_oracle("alpha_only_diff_64x8", aa, ab, backends, true, false, nullptr, nullptr);

				for (uint32_t k = 0u; k <= 9u; ++k)
				{
					image ba(72, 8), bb(72, 8);
					for (uint32_t bx = 0; bx < 9u; ++bx)
					{
						for (uint32_t y = 0; y < 8u; ++y)
							for (uint32_t x = 0; x < 8u; ++x)
							{
								const uint32_t px = bx * 8u + x;
								const color_rgba base((x * 29u + bx * 13u) & 255u, (y * 31u) & 255u, ((x ^ y) * 19u) & 255u, 255u);
								ba(px, y) = base;
								if (bx < k)
									bb(px, y).set((base.r + 17u) & 255u, (base.g + 9u) & 255u, (base.b + 5u) & 255u, 255u);
								else
									bb(px, y) = base;
							}
					}
					char lbl[48];
					snprintf(lbl, sizeof(lbl), "soa_batch_count_%u", k);
					verify_pair_dual_oracle(lbl, ba, bb, backends, true, false, nullptr, nullptr);
				}
			}

			// 3h. Direct psnr_hvs_compute_chan_fast & _ex (all 6 channels x all backends x ST/MT1/MT4/MT8)
			{
				image a, b;
				init_with_poisoned_pitch(a, 73, 59, 9, rng);
				init_with_poisoned_pitch(b, 73, 59, 5, rng);
				for (uint32_t y = 0; y < 59u; ++y)
					for (uint32_t x = 0; x < 73u; ++x)
					{
						const uint32_t va = rng.next(), vb = rng.next();
						a(x, y).set(va & 255u, (va >> 8) & 255u, (va >> 16) & 255u, (va >> 24) & 255u);
						b(x, y).set(vb & 255u, (vb >> 8) & 255u, (vb >> 16) & 255u, (vb >> 24) & 255u);
					}
				const int chans[6] = { -2, -1, 0, 1, 2, 3 };
				for (int ch : chans)
				{
					psnr_hvs_chan_metrics ref_c, ref_o2;
					psnr_hvs_compute_chan(a, b, ch, ref_c);
					oracle2_psnr_hvs_chan(a, b, ch, ref_o2);
					psnr_hvs_chan_metrics auto_c;
					if (!psnr_hvs_compute_chan_fast(a, b, ch, auto_c, nullptr) ||
						!hvs_chan_match_o1(ref_c, auto_c) ||
						(!metrics_fp_variant() && !psnr_hvs_chan_metrics_equal_bitwise(ref_o2, auto_c)))
						case_fail("psnr_hvs_compute_chan_fast auto ch=%d mismatch", ch);

					for (metrics_simd_backend bk : backends)
					{
						job_pool* pools[4] = { nullptr, &pool1, &pool4, &pool8 };
						for (int pi = 0; pi < 4; ++pi)
						{
							psnr_hvs_chan_metrics got_c;
							if (!psnr_hvs_compute_chan_fast_ex(a, b, ch, got_c, bk, pools[pi]) ||
								!hvs_chan_match_o1(ref_c, got_c) ||
								(!metrics_fp_variant() && !psnr_hvs_chan_metrics_equal_bitwise(ref_o2, got_c)))
								case_fail("psnr_hvs_compute_chan_fast_ex ch=%d bk=%s pool=%d mismatch", ch, metrics_backend_name(bk), pi);
						}
					}
				}
			}

			// 3i. Cross-mismatched dimensions (a.w > b.w && a.h < b.h) + border-only-diff test!
			{
				image a(64, 53), b(61, 64);
				for (uint32_t y = 0; y < 53u; ++y)
					for (uint32_t x = 0; x < 61u; ++x)
					{
						const uint32_t v = rng.next();
						color_rgba c(v & 255u, (v >> 8) & 255u, (v >> 16) & 255u, 255u);
						a(x, y) = c;
						b(x, y) = c;
					}
				for (uint32_t y = 0; y < 53u; ++y)
					for (uint32_t x = 61u; x < 64u; ++x)
						a(x, y).set(250, 10, 240, 255);
				for (uint32_t y = 53u; y < 64u; ++y)
					for (uint32_t x = 0; x < 61u; ++x)
						b(x, y).set(10, 250, 20, 255);

				verify_pair_dual_oracle("cross_mismatch_border_only_diff", a, b, backends, true, false, &pool4, &pool8);
				verify_pair_dual_oracle("cross_mismatch_swapped", b, a, backends, true, false, &pool4, nullptr);
			}

			// 3j. Isolated single-pixel max-diff lane localization (W=63) + PSNR==100 clamp + 0 dB + flush-0 widths + large stride
			{
				const uint32_t pos[] = { 0, 1, 15, 16, 31, 32, 47, 48, 62 };
				for (uint32_t px : pos)
				{
					image a(63, 2), b(63, 2);
					a.set_all(color_rgba(0, 0, 0, 0));
					b.set_all(color_rgba(0, 0, 0, 0));
					b(px, 1).set(17, 83, 199, 251);
					char lbl[48];
					snprintf(lbl, sizeof(lbl), "single_lane_x%u", px);
					verify_pair_dual_oracle(lbl, a, b, backends, false, false, nullptr, nullptr);
				}

				for (uint32_t sz : { 256u, 512u })
				{
					image a(sz, sz), b(sz, sz);
					a.set_all(color_rgba(128, 128, 128, 255));
					b.set_all(color_rgba(128, 128, 128, 255));
					b(sz - 1u, sz - 1u).r = 129u;
					verify_pair_dual_oracle(sz == 512u ? "psnr_100_clamp_512" : "psnr_sub100_256", a, b, backends, false, false, &pool4, nullptr);
				}

				for (uint32_t w : { 1u, 256u, 1024u, 4096u })
				{
					image a(w, 1), b(w, 1);
					a.set_all(color_rgba(0, 0, 0, 0));
					b.set_all(color_rgba(255, 255, 255, 255));
					verify_pair_dual_oracle("flush_exact_width", a, b, backends, false, false, nullptr, nullptr);
				}
				{
					image a, b;
					init_with_poisoned_pitch(a, 33, 17, 4096, rng);
					init_with_poisoned_pitch(b, 33, 17, 4096, rng);
					for (uint32_t y = 0; y < 17u; ++y)
						for (uint32_t x = 0; x < 33u; ++x)
						{
							const uint32_t va = rng.next(), vb = rng.next();
							a(x, y).set(va & 255u, (va >> 8) & 255u, (va >> 16) & 255u, (va >> 24) & 255u);
							b(x, y).set(vb & 255u, (vb >> 8) & 255u, (vb >> 16) & 255u, (vb >> 24) & 255u);
						}
					verify_pair_dual_oracle("huge_stride_4096", a, b, backends, true, false, nullptr, nullptr);
				}
			}

			// 3k. Tier-2 8 MB partial-chunk boundary (1032x1032 -> nbx=129, nby=129 -> chunk0=127 rows, partial chunk1=2 rows!)
			//     AND num_blocks_x > kMaxChunkBlocks (131080x2 -> nbx=16385 > 16384 fallback!)
			{
				image a(1032, 1032), b(1032, 1032);
				uint32_t st = 0x1032BEEFu;
				for (uint32_t y = 0; y < 1032u; ++y)
				{
					color_rgba* pA = &a(0, y);
					color_rgba* pB = &b(0, y);
					for (uint32_t x = 0; x < 1032u; ++x)
					{
						st = st * 1664525u + 1013904223u;
						pA[x].set(st & 255u, (st >> 8) & 255u, (st >> 16) & 255u, 255u);
						pB[x].set((st + 11u) & 255u, ((st >> 8) + 7u) & 255u, ((st >> 16) + 5u) & 255u, 255u);
					}
				}
				psnr_hvs_chan_metrics ref_r, ref_r_st, ref_r_o2;
				psnr_hvs_compute_chan(a, b, 0, ref_r);
				psnr_hvs_compute_chan_fast_ex(a, b, 0, ref_r_st, metrics_simd_backend::cScalar, nullptr);
				oracle2_psnr_hvs_chan(a, b, 0, ref_r_o2);
				for (metrics_simd_backend bk : backends)
				{
					psnr_hvs_chan_metrics got_t2;
					if (!psnr_hvs_compute_chan_fast_ex(a, b, 0, got_t2, bk, &pool8) ||
						!hvs_chan_match_o1(ref_r, got_t2) ||
						(!metrics_fp_variant() && (!psnr_hvs_chan_metrics_equal_bitwise(ref_r_st, got_t2) || !psnr_hvs_chan_metrics_equal_bitwise(ref_r_o2, got_t2))))
						case_fail("tier2_partial_chunk_1032x1032 [%s] mismatch", metrics_backend_name(bk));
				}

				image wa(131080, 2), wb(131080, 2);
				wa.set_all(color_rgba(40, 80, 120, 255));
				wb.set_all(color_rgba(40, 80, 120, 255));
				wb(0, 0).set(90, 30, 200, 255);
				wb(131079, 1).set(200, 10, 50, 255);
				psnr_hvs_chan_metrics ref_w, ref_w_st, ref_w_o2;
				psnr_hvs_compute_chan(wa, wb, 0, ref_w);
				psnr_hvs_compute_chan_fast_ex(wa, wb, 0, ref_w_st, metrics_simd_backend::cScalar, nullptr);
				oracle2_psnr_hvs_chan(wa, wb, 0, ref_w_o2);
				for (metrics_simd_backend bk : backends)
				{
					psnr_hvs_chan_metrics got_w;
					if (!psnr_hvs_compute_chan_fast_ex(wa, wb, 0, got_w, bk, &pool8) ||
						!hvs_chan_match_o1(ref_w, got_w) ||
						(!metrics_fp_variant() && (!psnr_hvs_chan_metrics_equal_bitwise(ref_w_st, got_w) || !psnr_hvs_chan_metrics_equal_bitwise(ref_w_o2, got_w))))
						case_fail("tier2_cap_fallback_131080x2 [%s] mismatch", metrics_backend_name(bk));
				}
			}

			// 3l. --full uint32_t overflow check (4096x1029 all-0 vs all-255 -> RGBA m_sum_b = 4,298,817,536 > UINT32_MAX!)
			if (g_opts.full())
			{
				image a(4096, 1029), b(4096, 1029);
				a.set_all(color_rgba(0, 0, 0, 0));
				b.set_all(color_rgba(255, 255, 255, 255));
				verify_pair_dual_oracle("uint32_overflow_4096x1029", a, b, backends, false, false, &pool4, &pool8);
			}

			case_end();
		}

		// Load a few small real-world photos from test_files/ (reused by Regime 7 collages AND real-world codec test!)
		std::vector<image> real_photos;
		std::vector<std::string> real_photo_names;
		const std::string tf_dir = test_files_dir();
		if (!tf_dir.empty())
		{
			const char* names[] = { "poster.png", "alpha0.png", "kodim18.png", "kodim01.png" };
			for (const char* pName : names)
			{
				image img;
				const std::string p = tf_dir + "/" + pName;
				if (load_png(p.c_str(), img) && img.get_width() && img.get_height())
				{
					real_photos.push_back(img);
					real_photo_names.push_back(pName);
				}
			}
		}

		// 4. Seeded 7-Regime Randomized Differential Fuzzer (incl. example.cpp-style procedural collages!)
		if (case_begin("metrics/randomized_fuzz_7regimes"))
		{
			xorshift32 rng(0xC0FFEE01u ^ (g_opts.m_seed * 2654435761u));
			const uint32_t num_cases = g_opts.full() ? 98u : 21u; // multiple of 7 regimes
			const uint32_t max_dim = g_opts.full() ? 160u : 73u;

			for (uint32_t ci = 0; ci < num_cases; ++ci)
			{
				const uint32_t regime = ci % 7u;
				const uint32_t w = rng.range(1u, max_dim);
				const uint32_t h = rng.range(1u, max_dim);
				uint32_t w2 = w, h2 = h;
				if (rng.range(0, 2) == 0)
					w2 = rng.bit() ? (w + rng.range(1u, 7u)) : (w > 1u ? basisu::maximum<uint32_t>(1u, w - rng.range(1u, basisu::minimum(w - 1u, 7u))) : w);
				if (rng.range(0, 2) == 0)
					h2 = rng.bit() ? (h + rng.range(1u, 7u)) : (h > 1u ? basisu::maximum<uint32_t>(1u, h - rng.range(1u, basisu::minimum(h - 1u, 7u))) : h);
				const uint32_t ep1 = rng.range(0, 19), ep2 = rng.range(0, 19);

				image a, b;
				if (regime == 6u)
				{
					// Regime 7: example/example.cpp create_artificial_ldr_image-style procedural collage
					const bool use_a = rng.bit();
					generate_artificial_collage(rng, w, h, ep1, use_a, real_photos, a);
					init_with_poisoned_pitch(b, w2, h2, ep2, rng);
					for (uint32_t y = 0; y < h2; ++y)
						for (uint32_t x = 0; x < w2; ++x)
						{
							const color_rgba s = a(basisu::minimum(x, w - 1u), basisu::minimum(y, h - 1u));
							if (rng.range(0, 3) == 0)
								b(x, y) = s;
							else
								b(x, y).set(
									basisu::clamp<int>((int)s.r + (int)rng.range(0, 16) - 8, 0, 255),
									basisu::clamp<int>((int)s.g + (int)rng.range(0, 16) - 8, 0, 255),
									basisu::clamp<int>((int)s.b + (int)rng.range(0, 16) - 8, 0, 255),
									use_a ? basisu::clamp<int>((int)s.a + (int)rng.range(0, 16) - 8, 0, 255) : 255);
						}
				}
				else
				{
					init_with_poisoned_pitch(a, w, h, ep1, rng);
					init_with_poisoned_pitch(b, w2, h2, ep2, rng);

					for (uint32_t y = 0; y < h; ++y)
						for (uint32_t x = 0; x < w; ++x)
						{
							if (regime == 0u) // uniform full-range noise
							{
								const uint32_t v = rng.next();
								a(x, y).set(v & 255u, (v >> 8) & 255u, (v >> 16) & 255u, (v >> 24) & 255u);
							}
							else if (regime == 1u) // low-amplitude quantization
							{
								const uint32_t v = rng.next();
								a(x, y).set(v & 255u, (v >> 8) & 255u, (v >> 16) & 255u, 255u);
							}
							else if (regime == 2u) // mixed 8x8 block-tile patchwork
							{
								const uint32_t tid = ((y / 8u) * 31u + (x / 8u) * 17u + ci) % 5u;
								if (tid <= 1u)
									a(x, y).set((tid * 90u + 40u) & 255u, 110u, 180u, 255u);
								else
								{
									const uint32_t v = rng.next();
									a(x, y).set(v & 255u, (v >> 8) & 255u, (v >> 16) & 255u, (v >> 24) & 255u);
								}
							}
							else if (regime == 3u) // smooth gradients + sharp step edges
							{
								const uint32_t step_edge = ((x > w / 2u) ^ (y > h / 2u)) ? 120u : 0u;
								a(x, y).set((x * 255u / w + step_edge) & 255u, (y * 255u / h) & 255u, ((x + y) * 127u / (w + h)) & 255u, 255u);
							}
							else if (regime == 4u) // extreme bimodal 0 / 255
							{
								a(x, y).set(rng.bit() ? 255u : 0u, rng.bit() ? 255u : 0u, rng.bit() ? 255u : 0u, rng.bit() ? 255u : 0u);
							}
							else // regime 5: opaque alpha (255) with full-range RGB
							{
								const uint32_t v = rng.next();
								a(x, y).set(v & 255u, (v >> 8) & 255u, (v >> 16) & 255u, 255u);
							}
						}

					for (uint32_t y = 0; y < h2; ++y)
						for (uint32_t x = 0; x < w2; ++x)
						{
							const color_rgba s = a(basisu::minimum(x, w - 1u), basisu::minimum(y, h - 1u));
							if (regime == 0u || regime == 4u)
							{
								if (regime == 4u)
									b(x, y).set(rng.bit() ? 255u : 0u, rng.bit() ? 255u : 0u, rng.bit() ? 255u : 0u, rng.bit() ? 255u : 0u);
								else
								{
									const uint32_t v = rng.next();
									b(x, y).set(v & 255u, (v >> 8) & 255u, (v >> 16) & 255u, (v >> 24) & 255u);
								}
							}
							else if (regime == 1u)
							{
								b(x, y).set(
									basisu::clamp<int>((int)s.r + (int)rng.range(0, 8) - 4, 0, 255),
									basisu::clamp<int>((int)s.g + (int)rng.range(0, 8) - 4, 0, 255),
									basisu::clamp<int>((int)s.b + (int)rng.range(0, 8) - 4, 0, 255),
									255);
							}
							else if (regime == 2u)
							{
								const uint32_t tid = ((y / 8u) * 31u + (x / 8u) * 17u + ci) % 5u;
								if (tid == 0u) b(x, y) = s; // identical block
								else if (tid == 1u) b(x, y).set(200, 60, 15, 255); // different flat block!
								else
								{
									const uint32_t v = rng.next();
									b(x, y).set(v & 255u, (v >> 8) & 255u, (v >> 16) & 255u, (v >> 24) & 255u);
								}
							}
							else if (regime == 3u)
							{
								b(x, y).set(
									basisu::clamp<int>((int)s.r + (int)rng.range(0, 24) - 12, 0, 255),
									basisu::clamp<int>((int)s.g + (int)rng.range(0, 24) - 12, 0, 255),
									basisu::clamp<int>((int)s.b + (int)rng.range(0, 24) - 12, 0, 255),
									255);
							}
							else // regime 5: opaque alpha preserved, lossy RGB
							{
								const uint32_t v = rng.next();
								b(x, y).set(v & 255u, (v >> 8) & 255u, (v >> 16) & 255u, 255u);
							}
						}
				}

				char lbl[96];
				snprintf(lbl, sizeof(lbl), "fuzz_r%u_c%u_%ux%u_vs_%ux%u", regime, ci, w, h, w2, h2);
				const bool do_mt = (ci % 7u == 0u);
				verify_pair_dual_oracle(lbl, a, b, backends, true, (ci < 7u), do_mt ? &pool4 : nullptr, do_mt ? &pool8 : nullptr);
			}

			case_end();
		}

		// 5. Real-World Corpus + Real Basis Universal Codec Distortions (ETC1S, UASTC LDR, XUASTC LDR 6x6, XUBC7)
		if (case_begin("metrics/real_world_corpus_codecs"))
		{
			if (real_photos.empty())
			{
				case_skip("test_files/ images not found");
			}
			else
			{
				const basist::basis_tex_format fmts[] =
				{
					basist::basis_tex_format::cETC1S,
					basist::basis_tex_format::cUASTC_LDR_4x4,
					basist::basis_tex_format::cXUASTC_LDR_6x6,
					basist::basis_tex_format::cXUBC7
				};
				const uint32_t num_photos = g_opts.full() ? (uint32_t)real_photos.size() : basisu::minimum<uint32_t>((uint32_t)real_photos.size(), 2u);

				for (uint32_t pi = 0; pi < num_photos; ++pi)
				{
					// Crop to a realistic non-multiple-of-8 size (e.g. 123x91) so real photo spectra + block padding are exercised cleanly and quickly!
					image src = real_photos[pi];
					const uint32_t cw = basisu::minimum(src.get_width(), g_opts.full() ? 197u : 109u);
					const uint32_t ch = basisu::minimum(src.get_height(), g_opts.full() ? 149u : 83u);
					src.crop(cw, ch);

					for (basist::basis_tex_format fmt : fmts)
					{
						auto pParams = std::make_unique<basis_compressor_params>();
						basis_compressor_params& params = *pParams;
						params.m_pJob_pool = &pool4;
						params.set_format_mode(fmt);
						params.m_source_images.push_back(src);
						params.m_create_ktx2_file = true;
						params.m_status_output = false;
						params.m_compute_stats = false;
						params.m_xuastc_ldr_effort_level = 0;
						params.m_xubc7_effort_level = 0;
						params.m_etc1s_compression_level = 0;

						auto pComp = std::make_unique<basis_compressor>();
						basis_compressor& comp = *pComp;
						if (!comp.init(params) || (comp.process() != basis_compressor::cECSuccess))
						{
							case_fail("real_world encode failed for %s fmt=%d", real_photo_names[pi].c_str(), (int)fmt);
							continue;
						}

						const uint8_vec& ktx2 = comp.get_output_ktx2_file();
						auto pDec = std::make_unique<basist::ktx2_transcoder>();
						basist::ktx2_transcoder& dec = *pDec;
						if (!dec.init(ktx2.data(), (uint32_t)ktx2.size()) || !dec.start_transcoding())
						{
							case_fail("real_world ktx2_transcoder init failed for %s fmt=%d", real_photo_names[pi].c_str(), (int)fmt);
							continue;
						}

						image decoded(dec.get_width(), dec.get_height());
						if (!dec.transcode_image_level(0, 0, 0, decoded.get_ptr(), dec.get_width() * dec.get_height(), basist::transcoder_texture_format::cTFRGBA32))
						{
							case_fail("real_world transcode failed for %s fmt=%d", real_photo_names[pi].c_str(), (int)fmt);
							continue;
						}

						char lbl[128];
						snprintf(lbl, sizeof(lbl), "real_%s_fmt%d_%ux%u", real_photo_names[pi].c_str(), (int)fmt, cw, ch);
						verify_pair_dual_oracle(lbl, src, decoded, backends, true, false, &pool4, &pool8);
					}
				}
			}
			case_end();
		}

		// 6. Runtime SIMD Control, Anti-Silent-Fallback Dispatch Counters, Early AVX2 Global, & Old/New Switches
		if (case_begin("metrics/simd_control_and_switches"))
		{
			image a(64, 64), b(64, 64);
			xorshift32 rng(0x55AA1234u);
			for (uint32_t y = 0; y < 64u; ++y)
				for (uint32_t x = 0; x < 64u; ++x)
				{
					const uint32_t va = rng.next(), vb = rng.next();
					a(x, y).set(va & 255u, (va >> 8) & 255u, (va >> 16) & 255u, (va >> 24) & 255u);
					b(x, y).set(vb & 255u, (vb >> 8) & 255u, (vb >> 16) & 255u, (vb >> 24) & 255u);
				}

			// 6a. Verify active backend actually increments its exact dispatch counter!
			const metrics_simd_backend active = metrics_get_active_backend();
			metrics_reset_simd_dispatch_counters();
			ldr_image_metrics_all all_m;
			psnr_hvs_metrics hvs_m;
			if (!calc_ldr_image_metrics_all_fast(a, b, all_m) || !psnr_hvs_compute_metrics_fast(a, b, hvs_m))
				case_fail("auto fast metrics failed");

			const metrics_simd_dispatch_counters cnt = metrics_get_simd_dispatch_counters();
			auto check_counter = [&](metrics_simd_backend bk, uint64_t ldr_c, uint64_t hvs_c)
			{
				const bool expected = (bk == active);
				if (expected && (ldr_c == 0 || hvs_c == 0))
					case_fail("expected active backend %s counters > 0, got ldr=%llu hvs=%llu", metrics_backend_name(bk), (unsigned long long)ldr_c, (unsigned long long)hvs_c);
				if (!expected && (ldr_c != 0 || hvs_c != 0))
					case_fail("inactive backend %s counters non-zero: ldr=%llu hvs=%llu", metrics_backend_name(bk), (unsigned long long)ldr_c, (unsigned long long)hvs_c);
			};
			check_counter(metrics_simd_backend::cScalar, cnt.m_ldr_scalar, cnt.m_hvs_scalar);
			check_counter(metrics_simd_backend::cSSE41, cnt.m_ldr_sse41, cnt.m_hvs_sse41);
			check_counter(metrics_simd_backend::cAVX2, cnt.m_ldr_avx2, cnt.m_hvs_avx2);
			check_counter(metrics_simd_backend::cNEON, cnt.m_ldr_neon, cnt.m_hvs_neon);

			// 6b. Verify early basisu_encoder_init() g_cpu_supports_avx2 matches metrics_is_backend_available(cAVX2) when SIMD enabled
			if (g_use_simd_if_available && g_library_initialized)
			{
				const bool avx2_avail = metrics_is_backend_available(metrics_simd_backend::cAVX2);
				if (g_cpu_supports_avx2 != avx2_avail)
					case_fail("g_cpu_supports_avx2 (%d) != metrics_is_backend_available(cAVX2) (%d)", (int)g_cpu_supports_avx2, (int)avx2_avail);
			}

			// 6c. Verify runtime SIMD disable (g_use_simd_if_available = false) forces strictly cScalar with 0 SIMD dispatches,
			// AND that metrics_is_backend_available() + explicit *_fast_ex() fail closed when SIMD is disabled (P2-8)!
			struct simd_restore_guard
			{
				bool orig_use_simd, orig_sse41, orig_avx2, orig_fast_def, orig_verify_def;
				simd_restore_guard() :
					orig_use_simd(g_use_simd_if_available),
					orig_sse41(g_cpu_supports_sse41),
					orig_avx2(g_cpu_supports_avx2),
					orig_fast_def(basisu_get_use_fast_metrics()),
					orig_verify_def(basisu_get_verify_fast_metrics()) {}
				~simd_restore_guard()
				{
					g_use_simd_if_available = orig_use_simd;
					g_cpu_supports_sse41 = orig_sse41;
					g_cpu_supports_avx2 = orig_avx2;
					basisu_set_use_fast_metrics(orig_fast_def);
					basisu_set_verify_fast_metrics(orig_verify_def);
				}
			} guard;

			// Verify compile-time default macro matches initial global runtime default.
			if (guard.orig_fast_def != (BASISU_DEFAULT_USE_FAST_METRICS != 0))
				case_fail("initial basisu_get_use_fast_metrics() (%d) != BASISU_DEFAULT_USE_FAST_METRICS (%d)",
					(int)guard.orig_fast_def, (int)(BASISU_DEFAULT_USE_FAST_METRICS != 0));

			g_use_simd_if_available = false;
			if (metrics_get_active_backend() != metrics_simd_backend::cScalar)
				case_fail("g_use_simd_if_available=false did not select cScalar");
			if (strcmp(basisu_metrics_engine_tag(1), "fastscalar") != 0)
				case_fail("basisu_metrics_engine_tag(1) while g_use_simd_if_available=false was \"%s\"", basisu_metrics_engine_tag(1));
			metrics_reset_simd_dispatch_counters();
			calc_ldr_image_metrics_all_fast(a, b, all_m);
			psnr_hvs_compute_metrics_fast(a, b, hvs_m);
			const metrics_simd_dispatch_counters sc_cnt = metrics_get_simd_dispatch_counters();
			if (sc_cnt.m_ldr_scalar == 0 || sc_cnt.m_hvs_scalar == 0 ||
				sc_cnt.m_ldr_sse41 || sc_cnt.m_ldr_avx2 || sc_cnt.m_ldr_neon ||
				sc_cnt.m_hvs_sse41 || sc_cnt.m_hvs_avx2 || sc_cnt.m_hvs_neon)
				case_fail("SIMD counters non-zero while g_use_simd_if_available=false");

			run_simd_disable_explicit_checks(a, b);

			// Restore SIMD so !g_library_initialized is verified in isolation with live SIMD enabled,
			// then test g_cpu_supports_sse41 = false and g_cpu_supports_avx2 = false overrides on x86.
			g_use_simd_if_available = guard.orig_use_simd;
			run_uninit_release_checks(a, b);
			g_cpu_supports_sse41 = false;
#if BASISU_METRICS_HAS_SSE41
			if (metrics_get_active_backend() != metrics_simd_backend::cScalar ||
				metrics_is_backend_available(metrics_simd_backend::cSSE41) ||
				metrics_is_backend_available(metrics_simd_backend::cAVX2))
				case_fail("g_cpu_supports_sse41=false did not disable x86 SIMD (got %s)", metrics_backend_name(metrics_get_active_backend()));
			if (strcmp(basisu_metrics_engine_tag(1), "fastscalar") != 0)
				case_fail("basisu_metrics_engine_tag(1) while g_cpu_supports_sse41=false was \"%s\"", basisu_metrics_engine_tag(1));
			if (calc_ldr_image_metrics_all_fast_ex(a, b, all_m, metrics_simd_backend::cSSE41))
				case_fail("explicit cSSE41 did not fail closed when g_cpu_supports_sse41=false");
#endif
			g_cpu_supports_sse41 = guard.orig_sse41;
			g_cpu_supports_avx2 = false;
#if BASISU_METRICS_HAS_AVX2
			if (metrics_is_backend_available(metrics_simd_backend::cAVX2) ||
				calc_ldr_image_metrics_all_fast_ex(a, b, all_m, metrics_simd_backend::cAVX2))
				case_fail("g_cpu_supports_avx2=false did not fail closed explicit cAVX2");
			if (metrics_is_backend_available(metrics_simd_backend::cSSE41) && strcmp(basisu_metrics_engine_tag(1), "SSE4.1") != 0)
				case_fail("basisu_metrics_engine_tag(1) while g_cpu_supports_avx2=false was \"%s\"", basisu_metrics_engine_tag(1));
#endif
			g_cpu_supports_avx2 = guard.orig_avx2;

			// Run P2-5 debug metric propagation checks with normal SIMD restored!
			run_p2_5_debug_metrics_checks(a, pool4);
			basisu_set_use_fast_metrics(guard.orig_fast_def);
			basisu_set_verify_fast_metrics(guard.orig_verify_def);

			// 6d. Old vs. New switch resolution & live verification wrapper
			basisu_set_use_fast_metrics(false);
			if (basisu_resolve_use_fast_metrics(-1) != false ||
				basisu_resolve_use_fast_metrics(0) != false ||
				basisu_resolve_use_fast_metrics(1) != true)
				case_fail("basisu_resolve_use_fast_metrics failed when global=false");

			basisu_set_use_fast_metrics(true);
			if (basisu_resolve_use_fast_metrics(-1) != true ||
				basisu_resolve_use_fast_metrics(0) != false ||
				basisu_resolve_use_fast_metrics(1) != true)
				case_fail("basisu_resolve_use_fast_metrics failed when global=true");

			// Live verification wrappers, negative equality checks, and end-to-end compressor verify run on ALL builds
			// (including x87/FMA variants, where psnr_hvs_compute_metrics_maybe_fast and hvs_match enforce the documented tolerance).
			{
				image_metrics vm_single;
				if (!calc_ldr_image_metrics_maybe_fast(a, b, 0, 3, true, false, vm_single, 0, true) ||
					!calc_ldr_image_metrics_maybe_fast(a, b, 0, 0, true, true, vm_single, 1, true))
					case_fail("calc_ldr_image_metrics_maybe_fast(verify=true) failed");

				ldr_image_metrics_all vm_ldr;
				psnr_hvs_metrics vm_hvs;
				if (!calc_ldr_image_metrics_all_maybe_fast(a, b, vm_ldr, 0, true))
					case_fail("calc_ldr_image_metrics_all_maybe_fast(verify=true) failed");
				if (!psnr_hvs_compute_metrics_maybe_fast(a, b, vm_hvs, 0, true))
					case_fail("psnr_hvs_compute_metrics_maybe_fast(verify=true) failed");

				// Negative unit tests for bitwise equality helpers & verify-mode invalid input failure paths
				run_negative_bitwise_checks(b, vm_single, vm_hvs);

				// End-to-end basis_compressor across BOTH UASTC & ETC1S on non-multiple-of-8 61x53 with mipmaps!
				image src61(61, 53);
				for (uint32_t y = 0; y < 53u; ++y)
					for (uint32_t x = 0; x < 61u; ++x)
						src61(x, y) = a(x, y);

				const basist::basis_tex_format comp_fmts[2] = { basist::basis_tex_format::cUASTC_LDR_4x4, basist::basis_tex_format::cETC1S };
				for (basist::basis_tex_format cf : comp_fmts)
				{
					auto pP0 = std::make_unique<basis_compressor_params>();
					auto pP1 = std::make_unique<basis_compressor_params>();
					basis_compressor_params& p0 = *pP0;
					basis_compressor_params& p1 = *pP1;
					p0.m_pJob_pool = &pool4;
					p0.set_format_mode(cf);
					p0.m_source_images.push_back(src61);
					p0.m_create_ktx2_file = true;
					p0.m_mip_gen = true;
					p0.m_status_output = false;
					p0.m_compute_stats = true;
					p0.m_psnr_hvs_m_stats = true;
					p0.m_print_stats = false;
					p0.m_etc1s_compression_level = 0;
					p0.m_use_fast_metrics = 0;
					p0.m_verify_fast_metrics = true;

					p1 = p0;
					p1.m_use_fast_metrics = 1;

					auto pC0 = std::make_unique<basis_compressor>();
					auto pC1 = std::make_unique<basis_compressor>();
					basis_compressor& c0 = *pC0;
					basis_compressor& c1 = *pC1;
					if (!c0.init(p0) || c0.process() != basis_compressor::cECSuccess ||
						!c1.init(p1) || c1.process() != basis_compressor::cECSuccess ||
						c0.get_stats().size() != c1.get_stats().size())
						case_fail("basis_compressor stats old-vs-new verify failed fmt=%d", (int)cf);
					else
					{
						for (size_t si = 0; si < c0.get_stats().size(); ++si)
						{
							const auto& s0 = c0.get_stats()[si];
							const auto& s1 = c1.get_stats()[si];
							if (s0.m_basis_rgb_avg_psnr != s1.m_basis_rgb_avg_psnr ||
								s0.m_basis_rgba_avg_psnr != s1.m_basis_rgba_avg_psnr ||
								s0.m_basis_a_avg_psnr != s1.m_basis_a_avg_psnr ||
								s0.m_basis_luma_709_psnr != s1.m_basis_luma_709_psnr ||
								s0.m_basis_luma_601_psnr != s1.m_basis_luma_601_psnr ||
								s0.m_bc7_rgb_avg_psnr != s1.m_bc7_rgb_avg_psnr ||
								s0.m_best_etc1s_rgb_avg_psnr != s1.m_best_etc1s_rgb_avg_psnr ||
								!hvs_match(s0.m_hvs_metrics, s1.m_hvs_metrics) ||
								!hvs_match(s0.m_hvs_metrics_bc7, s1.m_hvs_metrics_bc7))
								case_fail("basis_compressor stats differed between m_use_fast_metrics=0 and =1 (fmt=%d slice=%zu)", (int)cf, si);
						}
					}
				}
			}

			case_end();
		}

		// 7. Randomized Sizes Spanning 1x1 up to 2048x2048 (extreme strips, odd/prime, mismatched dims, poisoned pitch, ST + MT4/MT8)
		if (case_begin("metrics/random_sizes_1_to_2048"))
		{
			xorshift32 rng(0x2048BEEFu ^ (g_opts.m_seed * 2246822519u));

			auto rand_log_dim = [&]() -> uint32_t
			{
				// Spread uniformly across log-buckets [1..16], [17..64], [65..256], [257..1024], [1025..2048]
				const uint32_t bucket = rng.range(0u, 4u);
				if (bucket == 0u) return rng.range(1u, 16u);
				if (bucket == 1u) return rng.range(17u, 64u);
				if (bucket == 2u) return rng.range(65u, 256u);
				if (bucket == 3u) return rng.range(257u, 1024u);
				return rng.range(1025u, 2048u);
			};

			struct dim_case { uint32_t w, h; bool check_hvs; };
			std::vector<dim_case> cases;
			// Mandatory extreme / boundary / strip / max-2048 dimensions
			cases.push_back({ 1u,    2048u, true });
			cases.push_back({ 2048u, 1u,    true });
			cases.push_back({ 3u,    2045u, true });
			cases.push_back({ 2045u, 3u,    true });
			cases.push_back({ 255u,  257u,  true });
			cases.push_back({ 513u,  389u,  true });
			cases.push_back({ 1023u, 769u,  true });
			cases.push_back({ 2047u, 2047u, g_opts.full() });
			cases.push_back({ 2048u, 2048u, g_opts.full() });

			const uint32_t num_rand = g_opts.full() ? 24u : 8u;
			for (uint32_t i = 0; i < num_rand; ++i)
			{
				const uint32_t rw = rand_log_dim();
				const uint32_t rh = rand_log_dim();
				const bool do_hvs = ((uint64_t)rw * (uint64_t)rh <= (g_opts.full() ? 4194304ULL : 400000ULL));
				cases.push_back({ rw, rh, do_hvs });
			}

			for (size_t ci = 0; ci < cases.size(); ++ci)
			{
				const uint32_t w = cases[ci].w, h = cases[ci].h;
				uint32_t w2 = w, h2 = h;
				if (rng.range(0u, 2u) == 0u)
					w2 = rng.bit() ? basisu::minimum<uint32_t>(2048u, w + rng.range(1u, 7u)) : (w > 1u ? basisu::maximum<uint32_t>(1u, w - rng.range(1u, basisu::minimum(w - 1u, 7u))) : w);
				if (rng.range(0u, 2u) == 0u)
					h2 = rng.bit() ? basisu::minimum<uint32_t>(2048u, h + rng.range(1u, 7u)) : (h > 1u ? basisu::maximum<uint32_t>(1u, h - rng.range(1u, basisu::minimum(h - 1u, 7u))) : h);
				const uint32_t ep1 = rng.range(0u, 23u);
				const uint32_t ep2 = rng.range(0u, 23u);

				image a, b;
				init_with_poisoned_pitch(a, w, h, ep1, rng);
				init_with_poisoned_pitch(b, w2, h2, ep2, rng);

				// Fast deterministic per-row LCG fill mixing flat, identical, gradient, and noisy blocks (keeps 2048x2048 fill < 5 ms)
				const bool opaque = rng.bit();
				const uint32_t alpha_mask = opaque ? 0xFF000000u : 0x00000000u;
				uint32_t st = rng.next() | 1u;
				for (uint32_t y = 0; y < h; ++y)
				{
					color_rgba* pA = &a(0, y);
					for (uint32_t x = 0; x < w; ++x)
					{
						st = st * 1664525u + 1013904223u;
						const uint32_t v = st | alpha_mask;
						pA[x].set(v & 255u, (v >> 8) & 255u, (v >> 16) & 255u, (v >> 24) & 255u);
					}
				}
				for (uint32_t y = 0; y < h2; ++y)
				{
					const color_rgba* pSrc = &a(0, basisu::minimum(y, h - 1u));
					color_rgba* pB = &b(0, y);
					const uint32_t row_mode = (y / 8u + (uint32_t)ci) & 3u;
					for (uint32_t x = 0; x < w2; ++x)
					{
						const color_rgba s = pSrc[basisu::minimum(x, w - 1u)];
						if (row_mode == 0u && ((x / 8u) & 1u) == 0u)
						{
							pB[x] = s; // identical 8x8 tile -> exercises skip path!
						}
						else
						{
							st = st * 1664525u + 1013904223u;
							const int dr = (int)(st & 15u) - 7;
							const int dg = (int)((st >> 4) & 15u) - 7;
							const int db = (int)((st >> 8) & 15u) - 7;
							const int da = opaque ? 0 : ((int)((st >> 12) & 15u) - 7);
							pB[x].set(
								basisu::clamp<int>((int)s.r + dr, 0, 255),
								basisu::clamp<int>((int)s.g + dg, 0, 255),
								basisu::clamp<int>((int)s.b + db, 0, 255),
								basisu::clamp<int>((int)s.a + da, 0, 255));
						}
					}
				}

				// Compare against untouched Oracle 1 across ALL available backends (ST + MT4 + MT8)
				ldr_image_metrics_all o1;
				o1.m_rgb.calc(a, b, 0, 3);
				o1.m_rgba.calc(a, b, 0, 4);
				o1.m_rg.calc(a, b, 0, 2);
				o1.m_r.calc(a, b, 0, 1);
				o1.m_g.calc(a, b, 1, 1);
				o1.m_b.calc(a, b, 2, 1);
				o1.m_a.calc(a, b, 3, 1);
				o1.m_y709.calc(a, b, 0, 0);
				o1.m_y601.calc(a, b, 0, 0, true, true);

				for (metrics_simd_backend bk : backends)
				{
					ldr_image_metrics_all got_st, got_mt4, got_mt8;
					if (!calc_ldr_image_metrics_all_fast_ex(a, b, got_st, bk, nullptr) ||
						!ldr_all_equal_bitwise(o1, got_st))
						case_fail("rand2048[%zu] %ux%u vs %ux%u [%s ST] LDR mismatch", ci, w, h, w2, h2, metrics_backend_name(bk));
					if (!calc_ldr_image_metrics_all_fast_ex(a, b, got_mt4, bk, &pool4) ||
						!ldr_all_equal_bitwise(o1, got_mt4))
						case_fail("rand2048[%zu] %ux%u vs %ux%u [%s MT4] LDR mismatch", ci, w, h, w2, h2, metrics_backend_name(bk));
					if (!calc_ldr_image_metrics_all_fast_ex(a, b, got_mt8, bk, &pool8) ||
						!ldr_all_equal_bitwise(o1, got_mt8))
						case_fail("rand2048[%zu] %ux%u vs %ux%u [%s MT8] LDR mismatch", ci, w, h, w2, h2, metrics_backend_name(bk));
				}

				if (cases[ci].check_hvs)
				{
					psnr_hvs_metrics h1;
					if (!psnr_hvs_compute_metrics(a, b, h1))
					{
						case_fail("rand2048[%zu] Oracle1 HVS failed on %ux%u", ci, w, h);
					}
					else
					{
						for (metrics_simd_backend bk : backends)
						{
							psnr_hvs_metrics got_st, got_mt4, got_mt8;
							if (!psnr_hvs_compute_metrics_fast_ex(a, b, got_st, bk, nullptr) || !hvs_match(h1, got_st))
								case_fail("rand2048[%zu] %ux%u vs %ux%u [%s ST] HVS mismatch", ci, w, h, w2, h2, metrics_backend_name(bk));
							if (!psnr_hvs_compute_metrics_fast_ex(a, b, got_mt4, bk, &pool4) || !hvs_match(h1, got_mt4))
								case_fail("rand2048[%zu] %ux%u vs %ux%u [%s MT4] HVS mismatch", ci, w, h, w2, h2, metrics_backend_name(bk));
							if (!psnr_hvs_compute_metrics_fast_ex(a, b, got_mt8, bk, &pool8) || !hvs_match(h1, got_mt8))
								case_fail("rand2048[%zu] %ux%u vs %ux%u [%s MT8] HVS mismatch", ci, w, h, w2, h2, metrics_backend_name(bk));
						}
					}
				}
			}

			case_end();
		}

		// 8. Concurrent Multi-Thread Stress (TSan race detector target: 4 concurrent callers x ST & private-pool MT x all backends)
		if (case_begin("metrics/concurrent_mt_stress"))
		{
#if AT_METRICS_HAS_STD_THREAD
			const uint32_t kNumThreads = 4u;
			std::vector<std::string> errors(kNumThreads);
			std::vector<std::thread> threads;
			threads.reserve(kNumThreads);

			for (uint32_t tid = 0; tid < kNumThreads; ++tid)
			{
				threads.emplace_back([&, tid]()
				{
					xorshift32 rng(0x75A40001u ^ (tid * 0x9E3779B9u) ^ (g_opts.m_seed * 1315423911u));
					job_pool local_pool((tid & 1u) ? 4u : 8u); // Exercises BOTH Tier 1 (4T) and Tier 2 (8T) concurrently!

					const uint32_t iters = g_opts.full() ? 8u : 4u;
					for (uint32_t it = 0; it < iters; ++it)
					{
						const uint32_t w = rng.range(1u, (it == 0u) ? 513u : 129u);
						const uint32_t h = rng.range(1u, (it == 0u) ? 513u : 129u);
						image a, b;
						init_with_poisoned_pitch(a, w, h, rng.range(0u, 15u), rng);
						init_with_poisoned_pitch(b, w, h, rng.range(0u, 15u), rng);
						uint32_t st = rng.next() | 1u;
						for (uint32_t y = 0; y < h; ++y)
						{
							color_rgba* pA = &a(0, y);
							color_rgba* pB = &b(0, y);
							for (uint32_t x = 0; x < w; ++x)
							{
								st = st * 1664525u + 1013904223u;
								pA[x].set(st & 255u, (st >> 8) & 255u, (st >> 16) & 255u, (st >> 24) & 255u);
								st = st * 1664525u + 1013904223u;
								pB[x].set(st & 255u, (st >> 8) & 255u, (st >> 16) & 255u, (st >> 24) & 255u);
							}
						}

						ldr_image_metrics_all ref_ldr;
						ref_ldr.m_rgb.calc(a, b, 0, 3);
						ref_ldr.m_rgba.calc(a, b, 0, 4);
						ref_ldr.m_rg.calc(a, b, 0, 2);
						ref_ldr.m_r.calc(a, b, 0, 1);
						ref_ldr.m_g.calc(a, b, 1, 1);
						ref_ldr.m_b.calc(a, b, 2, 1);
						ref_ldr.m_a.calc(a, b, 3, 1);
						ref_ldr.m_y709.calc(a, b, 0, 0);
						ref_ldr.m_y601.calc(a, b, 0, 0, true, true);

						psnr_hvs_metrics ref_hvs;
						const bool do_hvs = (w * h <= 25000u);
						if (do_hvs)
							psnr_hvs_compute_metrics(a, b, ref_hvs);

						// Also concurrently exercise atomic getters/counters
						(void)metrics_get_active_backend();
						(void)metrics_get_simd_dispatch_counters();
						(void)basisu_get_use_fast_metrics();

						for (metrics_simd_backend bk : backends)
						{
							ldr_image_metrics_all g_st, g_mt;
							if (!calc_ldr_image_metrics_all_fast_ex(a, b, g_st, bk, nullptr) ||
								!ldr_all_equal_bitwise(ref_ldr, g_st) ||
								!calc_ldr_image_metrics_all_fast_ex(a, b, g_mt, bk, &local_pool) ||
								!ldr_all_equal_bitwise(ref_ldr, g_mt))
							{
								errors[tid] = "concurrent LDR mismatch on backend " + std::string(metrics_backend_name(bk));
								return;
							}
							if (do_hvs)
							{
								psnr_hvs_metrics h_st, h_mt;
								if (!psnr_hvs_compute_metrics_fast_ex(a, b, h_st, bk, nullptr) || !hvs_match(ref_hvs, h_st) ||
									!psnr_hvs_compute_metrics_fast_ex(a, b, h_mt, bk, &local_pool) || !hvs_match(ref_hvs, h_mt))
								{
									errors[tid] = "concurrent HVS mismatch on backend " + std::string(metrics_backend_name(bk));
									return;
								}
							}
						}
					}
				});
			}

			for (std::thread& th : threads)
				th.join();
			for (uint32_t tid = 0; tid < kNumThreads; ++tid)
				if (!errors[tid].empty())
					case_fail("thread %u: %s", tid, errors[tid].c_str());
#else
			case_skip("std::thread not available on this target");
#endif
			case_end();
		}
	}

} // namespace at
