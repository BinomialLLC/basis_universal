// basisu_etc1s_neon.h
// Copyright (C) 2019-2027 Binomial LLC. All Rights Reserved.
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
//
// AI-assisted (Claude), human review required.
//
// NEON for the ETC1S searches with color_distance(true, ...), all in integers, with the same results.
//
// The four colors of a block are its base color moved along the gray axis by a modifier m. The weights of l add up to 64 (14 + 45 + 5), so as long as no channel
// clamps, m adds 64 * m to l and leaves cr = 64 * r - l and cb = 64 * b - l as they are. What cr and cb add to the distance is then the same for all colors of all
// intensity tables, and the nearest color is found with one difference and one square per pixel instead of four whole distances.
#pragma once
#include "basisu_enc.h"
#include "basisu_etc.h"

#if defined(BASISU_SUPPORT_NEON) && (BASISU_SUPPORT_NEON) && defined(__aarch64__) && defined(__ARM_NEON) && !defined(__AARCH64EB__)
	#include <arm_neon.h>
	#define BASISU_ETC1S_NEON 1
#else
	#define BASISU_ETC1S_NEON 0
#endif

#if BASISU_ETC1S_NEON
namespace basisu
{
	namespace etc1s_neon
	{
		struct lcc
		{
			int m_l, m_cr, m_cb;
			explicit lcc(const color_rgba& c) : m_l(c.r * 14 + c.g * 45 + c.b * 5), m_cr(c.r * 64 - m_l), m_cb(c.b * 64 - m_l) { }
		};

		// 8 pixels. All values and all differences of two of them fit in 16 bits: |l| <= 64 * 255, |cr| <= 50 * 255 and |cb| <= 59 * 255.
		struct pixels8
		{
			int16x8_t m_l, m_cr, m_cb;

			void load(const color_rgba* pPixels)
			{
				const uint8x8x4_t v = vld4_u8(reinterpret_cast<const uint8_t*>(pPixels));
				const int16x8_t r = vreinterpretq_s16_u16(vmovl_u8(v.val[0])), g = vreinterpretq_s16_u16(vmovl_u8(v.val[1])), b = vreinterpretq_s16_u16(vmovl_u8(v.val[2]));
				m_l = vmlaq_n_s16(vmlaq_n_s16(vmulq_n_s16(r, 14), g, 45), b, 5);
				m_cr = vsubq_s16(vshlq_n_s16(r, 6), m_l);
				m_cb = vsubq_s16(vshlq_n_s16(b, 6), m_l);
			}

			// What cr and cb add to the distances to c, for the lower and the upper 4 pixels
			inline uint32x4x2_t chroma(const lcc& c) const
			{
				const int16x8_t cr = vsubq_s16(m_cr, vdupq_n_s16((int16_t)c.m_cr)), cb = vsubq_s16(m_cb, vdupq_n_s16((int16_t)c.m_cb));
				uint32x4x2_t res;
				res.val[0] = vsraq_n_u32(
					vshrq_n_u32(vmulq_n_u32(vshrq_n_u32(vreinterpretq_u32_s32(vmull_s16(vget_low_s16(cr), vget_low_s16(cr))), 5), 26), 7),
					vmulq_n_u32(vshrq_n_u32(vreinterpretq_u32_s32(vmull_s16(vget_low_s16(cb), vget_low_s16(cb))), 5), 3), 7);
				res.val[1] = vsraq_n_u32(
					vshrq_n_u32(vmulq_n_u32(vshrq_n_u32(vreinterpretq_u32_s32(vmull_high_s16(cr, cr)), 5), 26), 7),
					vmulq_n_u32(vshrq_n_u32(vreinterpretq_u32_s32(vmull_high_s16(cb, cb)), 5), 3), 7);
				return res;
			}

			static inline uint32x4x2_t luma(uint16x8_t d)
			{
				uint32x4x2_t res;
				res.val[0] = vshrq_n_u32(vmull_u16(vget_low_u16(d), vget_low_u16(d)), 5);
				res.val[1] = vshrq_n_u32(vmull_high_u16(d, d), 5);
				return res;
			}

			// color_distance(true, pixel, c, false)
			inline uint32x4x2_t distance(const lcc& c) const
			{
				uint32x4x2_t res = luma(vreinterpretq_u16_s16(vabdq_s16(m_l, vdupq_n_s16((int16_t)c.m_l)))), ch = chroma(c);
				res.val[0] = vaddq_u32(res.val[0], ch.val[0]);
				res.val[1] = vaddq_u32(res.val[1], ch.val[1]);
				return res;
			}

			// The modifiers of a table are -b, -a, a, b. Returns what l adds to the distance to the nearest color, without clamping.
			inline uint32x4x2_t nearest_luma(int base_l, const int* pModifiers) const
			{
				const uint16x8_t d = vreinterpretq_u16_s16(vabdq_s16(m_l, vdupq_n_s16((int16_t)base_l)));
				return luma(vminq_u16(vabdq_u16(d, vdupq_n_u16((uint16_t)(pModifiers[2] * 64))), vabdq_u16(d, vdupq_n_u16((uint16_t)(pModifiers[3] * 64)))));
			}

			// Distances to the nearest of four colors
			inline uint32x4x2_t nearest(const lcc* pColors) const
			{
				uint32x4x2_t res = distance(pColors[0]);
				for (uint32_t i = 1; i < 4; i++)
				{
					const uint32x4x2_t d = distance(pColors[i]);
					res.val[0] = vminq_u32(res.val[0], d.val[0]);
					res.val[1] = vminq_u32(res.val[1], d.val[1]);
				}
				return res;
			}

			// The selectors of the nearest colors, the first one if several are as near
			inline uint8x8_t selectors(const lcc* pColors) const
			{
				uint32x4x2_t best = distance(pColors[0]);
				uint32x4_t s0 = vdupq_n_u32(0), s1 = s0;
				for (uint32_t i = 1; i < 4; i++)
				{
					const uint32x4x2_t d = distance(pColors[i]);
					const uint32x4_t v = vdupq_n_u32(i);
					s0 = vbslq_u32(vcltq_u32(d.val[0], best.val[0]), v, s0);
					s1 = vbslq_u32(vcltq_u32(d.val[1], best.val[1]), v, s1);
					best.val[0] = vminq_u32(best.val[0], d.val[0]);
					best.val[1] = vminq_u32(best.val[1], d.val[1]);
				}
				return vmovn_u16(vcombine_u16(vmovn_u32(s0), vmovn_u32(s1)));
			}
		};

		static inline uint64x2_t accumulate(uint64x2_t total, const uint32x4x2_t& e)
		{
			return vpadalq_u32(vpadalq_u32(total, e.val[0]), e.val[1]);
		}

		// The largest modifier that doesn't clamp
		static inline int largest_modifier(const color_rgba& base)
		{
			const int lo = minimum<int>(base.r, base.g, base.b), hi = maximum<int>(base.r, base.g, base.b);
			return minimum(lo, 255 - hi);
		}

		static inline void get_colors(color_rgba* pColors, const color_rgba& base, const int* pModifiers)
		{
			for (uint32_t s = 0; s < 4; s++)
				pColors[s].set(base.r + pModifiers[s], base.g + pModifiers[s], base.b + pModifiers[s], 255);
		}

		// The sums of the distances of the pixels to the nearest color, for the intensity tables in table_mask. The other errors are not set.
		static inline void table_errors(const color_rgba* pPixels, uint32_t n, const color_rgba& base, uint32_t table_mask, uint64_t errors[cETC1IntenModifierValues])
		{
			const lcc b(base);
			const int largest = largest_modifier(base);

			color_rgba colors[cETC1IntenModifierValues][4];
			lcc clamped[4] = { b, b, b, b };
			uint64x2_t totals[cETC1IntenModifierValues];
			uint32_t unclamped_mask = 0;
			for (uint32_t t = 0; t < cETC1IntenModifierValues; t++)
			{
				totals[t] = vdupq_n_u64(0);
				get_colors(colors[t], base, g_etc1_inten_tables[t]);
				if (g_etc1_inten_tables[t][3] <= largest)
					unclamped_mask |= (1U << t);
			}

			const uint32_t n8 = n & ~7U;
			uint64x2_t chroma_total = vdupq_n_u64(0);
			if (table_mask & unclamped_mask)
			{
				for (uint32_t i = 0; i < n8; i += 8)
				{
					pixels8 p;
					p.load(pPixels + i);
					chroma_total = accumulate(chroma_total, p.chroma(b));
					for (uint32_t t = 0; t < cETC1IntenModifierValues; t++)
						if ((table_mask & unclamped_mask) & (1U << t))
							totals[t] = accumulate(totals[t], p.nearest_luma(b.m_l, g_etc1_inten_tables[t]));
				}
			}

			for (uint32_t t = 0; t < cETC1IntenModifierValues; t++)
			{
				if (!(table_mask & (1U << t)))
					continue;
				if (unclamped_mask & (1U << t))
					totals[t] = vaddq_u64(totals[t], chroma_total);
				else
				{
					for (uint32_t s = 0; s < 4; s++)
						clamped[s] = lcc(colors[t][s]);
					for (uint32_t i = 0; i < n8; i += 8)
					{
						pixels8 p;
						p.load(pPixels + i);
						totals[t] = accumulate(totals[t], p.nearest(clamped));
					}
				}

				uint64_t total = vaddvq_u64(totals[t]);
				for (uint32_t i = n8; i < n; i++)
				{
					uint32_t e = color_distance(true, pPixels[i], colors[t][0], false);
					for (uint32_t s = 1; s < 4; s++)
						e = minimum(e, color_distance(true, pPixels[i], colors[t][s], false));
					total += e;
				}
				errors[t] = total;
			}
		}

		static inline void find_selectors(const color_rgba* pPixels, uint32_t n, const color_rgba& base, uint32_t inten_table, uint8_t* pSelectors)
		{
			color_rgba colors[4];
			get_colors(colors, base, g_etc1_inten_tables[inten_table]);
			const lcc c[4] = { lcc(colors[0]), lcc(colors[1]), lcc(colors[2]), lcc(colors[3]) };

			const uint32_t n8 = n & ~7U;
			for (uint32_t i = 0; i < n8; i += 8)
			{
				pixels8 p;
				p.load(pPixels + i);
				vst1_u8(pSelectors + i, p.selectors(c));
			}
			for (uint32_t i = n8; i < n; i++)
			{
				uint32_t best = UINT32_MAX;
				for (uint32_t s = 0; s < 4; s++)
				{
					const uint32_t e = color_distance(true, pPixels[i], colors[s], false);
					if (e < best)
					{
						best = e;
						pSelectors[i] = (uint8_t)s;
					}
				}
			}
		}

		// The 16 pixels of a block against many colors
		struct block16
		{
			pixels8 m_p[2];

			explicit block16(const color_rgba* pPixels)
			{
				m_p[0].load(pPixels);
				m_p[1].load(pPixels + 8);
			}

			// The sum of the distances to the nearest color, or a value above max_err if it is above it
			uint64_t error(const color_rgba& base, uint32_t inten_table, uint64_t max_err) const
			{
				const int* pModifiers = g_etc1_inten_tables[inten_table];
				if (pModifiers[3] <= largest_modifier(base))
				{
					const lcc b(base);
					const uint32x4x2_t c0 = m_p[0].chroma(b), c1 = m_p[1].chroma(b);
					const uint64_t chroma = vaddlvq_u32(vaddq_u32(vaddq_u32(c0.val[0], c0.val[1]), vaddq_u32(c1.val[0], c1.val[1])));
					if (chroma > max_err)
						return chroma;
					const uint32x4x2_t l0 = m_p[0].nearest_luma(b.m_l, pModifiers), l1 = m_p[1].nearest_luma(b.m_l, pModifiers);
					return chroma + vaddlvq_u32(vaddq_u32(vaddq_u32(l0.val[0], l0.val[1]), vaddq_u32(l1.val[0], l1.val[1])));
				}

				color_rgba colors[4];
				get_colors(colors, base, pModifiers);
				const lcc c[4] = { lcc(colors[0]), lcc(colors[1]), lcc(colors[2]), lcc(colors[3]) };
				return vaddvq_u64(accumulate(accumulate(vdupq_n_u64(0), m_p[0].nearest(c)), m_p[1].nearest(c)));
			}
		};

	} // namespace etc1s_neon
} // namespace basisu
#endif // BASISU_ETC1S_NEON
