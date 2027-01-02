// File: at_bc7opaque.cpp - basisu_api_test group "bc7": bc7f's opt-in cPackBC7FlagExactOpaqueAlpha (opaque in, opaque out; FT-BC7-OPAQUE-ALPHA254-1).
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

// BC7 mode 6 shares each endpoint's p-bit between RGB and A, so bc7f's cPackBC7FlagPBitOptMode6 (in cPackBC7FlagDefault and the HQ preset) can decode
// opaque alpha as 254. With cPackBC7FlagExactOpaqueAlpha every opaque block must decode with A = 255. Cases (every tier; --full: a bigger corpus):
// - bc7/flag_off_identity: without the flag, bc7f's output of the synthetic block corpus (opaque blocks through auto_rgba, their alpha variants through
//   auto_rgba, rgba_analytical and rgba_partial_analytical) is byte-identical to master's before the flag existed (984bbd2c): FNV-1a 64 hashes per
//   preset, g_flag_off_hashes.
// - bc7/opaque/<preset>: with the flag, every opaque block (synthetic corpus + every LDR source image's blocks, alpha set to 255) through every
//   bc7f entry point (fast_pack_bc7_auto_rgba/auto_rgb, fast_pack_bc7_rgb/rgba_analytical and _partial_analytical, transcode_4x4_block()'s BC7 output
//   with has_alpha -1/0/1; quick: the first 6) decodes with all 16 alphas 255; the RGBA functions' blocks are fast_pack_bc7_auto_rgba()'s; blocks
//   with alpha encode exactly as without the flag; the other entry points' output of presets without cPackBC7FlagPBitOptMode6 is unchanged by the
//   flag; presets with it must have some flag-off A != 255 blocks (else the case proves nothing); flag-on RGB PSNR (the entry points but the RGBA
//   functions) is at most 0.5 dB below flag-off; the partially analytical functions return the written block's RGBA SSE. Quick: the non-analytical preset
//   checks 400 blocks.
// - bc7/sources/<input>/<default|hq>: every LDR input's level 0 transcoded to RGBA32 (without / with cDecodeFlagsHighQuality, which doesn't change ETC1S), alpha set to 255,
//   through transcode_4x4_block(block_format::cBC7) with the transcoder's bc7f flags for that mode plus the flag (has_alpha -1 and 0): A = 255.
// - bc7/sources_active: without the flag, some bc7/sources blocks (default, and HQ) decode with alpha != 255 (else those cases prove nothing).
// - bc7/decode_flag/<input> (UASTC LDR 4x4, XUASTC LDR, ASTC LDR and DDS inputs, plus test_files/lake_xuastc_arith.ktx2 and lake_xuastc_zstd.ktx2):
//   the transcoder's cDecodeFlagsBC7ExactOpaqueAlpha (with and without cDecodeFlagsHighQuality): every texel of an opaque interior BC7 block decodes
//   alpha 255; for XUASTC LDR, bare cDecodeFlagsBC7ExactOpaqueAlpha automatically disables the fast direct BC7 paths (byte-identical to
//   cDecodeFlagXUASTCLDRDisableFastBC7Transcoding | cDecodeFlagsBC7ExactOpaqueAlpha); the flag changes no other supported target (BC1, BC3, ETC2 RGBA,
//   ASTC LDR 4x4, RGBA32). bc7/decode_flag_active: without the flag some of those texels decode alpha != 255.
// - bc7/uastc_exact/containers & bc7/uastc_exact/modes: explicit UASTC LDR 4x4 (.ktx2 and .basis, opaque & mixed-alpha) and direct block-level
//   Mode 6 / Mode 7->3 verification for cDecodeFlagsBC7ExactOpaqueAlpha (including non-opaque block identity and 0 diffs on non-BC7 targets).
// - bc7/noalpha_lie/<block size>_<w>x<h>: a crafted XUASTC LDR file (full Zstd, unstriped) whose stream header (and DFD) say "no alpha" while its
//   blocks code RGBA CEMs with alpha < 255 (an RGBA noise image encoded normally, then the has_alpha bit cleared). XUASTC LDR -> BC7 sends a
//   has_alpha = 0 level's decoded pixels to bc7f's RGB-only encoder, whose Debug SSE checks assume A = 255; the transcoder forces A = 255 first
//   (xuastc_bc7f_force_opaque_4x4()). Every BC7 transcode (13 flag sets, serial and with a job pool) must succeed with no assert (Debug: an
//   assert aborts the run) and threaded == serial; with cDecodeFlagsHighQuality, cDecodeFlagXUASTCLDRDisableFastBC7Transcoding,
//   cDecodeFlagsBC7ExactOpaqueAlpha or forced deblocking (every block through bc7f) every texel decodes A >= 254 (bc7f's mode 6 p-bit; = 255 with
//   cDecodeFlagsBC7ExactOpaqueAlpha). The default direct ("latent") XUASTC -> BC7 paths don't use bc7f's pixel encoders and carry the coded alpha:
//   logged only. The RGBA32 output must still have alpha < 255 (else the case proves nothing).
// - bc7/xubc7_exact/<encoder>/<image>/<setting>, bc7/xubc7_exact_active/<encoder>, bc7/xubc7_exact_api, bc7/pack_exact/<encoder>/<image>,
//   bc7/pack_exact_active/<encoder>: the encode-side option (XUBC7's m_xubc7_exact_opaque_alpha / cFlagXUBC7ExactOpaqueAlpha / BU bit 42, and the
//   BC7 DDS/KTX2 packer's dds_export_params::m_bc7_exact_opaque_alpha) with bc7f and bc7e_scalar levels 0/2/6; see xubc7_exact_cases() below.
// - bc7/mode7_solid_exact: regression guard for bc7e_scalar Mode 7 init table + pack_mode7_to_one_color() (uniform & mixed solid RGBA blocks).
#include "api_test.h"
#include "../transcoder/basisu_transcoder_internal.h"
#include "../transcoder/basisu_transcoder_uastc.h"
#include "../encoder/basisu_wasm_api.h"
#include "../encoder/basisu_tex_pack.h"
#include "../encoder/basisu_bc7e_scalar.h"
#include "../encoder/basisu_bc7e_scalar_simd.h"
#include <cmath>
#include <initializer_list>
#include <math.h>
#include <string.h>
#include <vector>

using namespace basist;

namespace at
{
#if BASISD_SUPPORT_XUASTC
	// ---- Block corpus: deterministic synthetic 4x4 blocks covering bc7f's paths (solid, trivial mode 6, mode 6, 2/3 subsets, dual plane, extremes).
	static uint32_t bc7_rand(uint32_t& s)
	{
		s ^= s << 13;
		s ^= s >> 17;
		s ^= s << 5;
		return s;
	}

	static uint8_t bc7_clamp255(int v) { return (uint8_t)((v < 0) ? 0 : ((v > 255) ? 255 : v)); }

	// Block i of the corpus (opaque: every alpha 255).
	static void bc7_corpus_block(uint32_t i, color_rgba* pPixels)
	{
		uint32_t s = 0x2545F491u ^ (i * 0x9E3779B9u);
		for (uint32_t k = 0; k < 4; k++)
			bc7_rand(s);
		const uint32_t kind = i % 9;
		int c0[3], c1[3], c2[3];
		for (uint32_t c = 0; c < 3; c++)
		{
			c0[c] = (int)(bc7_rand(s) & 255);
			c1[c] = (int)(bc7_rand(s) & 255);
			c2[c] = (int)(bc7_rand(s) & 255);
		}
		const uint32_t part = bc7_rand(s), part3 = bc7_rand(s);
		const int noise_amp = 1 + (int)(bc7_rand(s) % 12);
		for (uint32_t p = 0; p < 16; p++)
		{
			const uint32_t x = p & 3, y = p >> 2;
			int v[3];
			for (uint32_t c = 0; c < 3; c++)
			{
				const int n = (int)(bc7_rand(s) % (uint32_t)(2 * noise_amp + 1)) - noise_amp;
				switch (kind)
				{
				case 0: v[c] = (int)(bc7_rand(s) & 255); break;										// noise
				case 1: v[c] = c0[c] + ((c1[c] - c0[c]) * (int)(x + y)) / 6 + n; break;				// gradient
				case 2: v[c] = c0[c] + (n % 4); break;													// low variance (trivial mode 6)
				case 3: v[c] = (((part >> p) & 1) ? c1[c] : c0[c]) + n / 2; break;					// 2 colors
				case 4: { const uint32_t q = ((part >> p) & 1) + ((part3 >> p) & 1); v[c] = ((q == 0) ? c0[c] : ((q == 1) ? c1[c] : c2[c])) + n / 2; break; } // 3 colors
				case 5: v[c] = (c == (i / 9) % 3) ? (int)(bc7_rand(s) & 255) : (c0[c] + ((c1[c] - c0[c]) * (int)x) / 3); break; // one decorrelated channel
				case 6: v[c] = c0[c]; break;															// solid
				case 7: { static const int s_ext[4] = { 0, 1, 254, 255 }; v[c] = s_ext[bc7_rand(s) & 3]; break; }	// extremes
				default: v[c] = c0[c] + (((p == (i / 9) % 16) && (c == 0)) ? ((c0[c] < 255) ? 1 : -1) : 0); break;	// near solid
				}
			}
			pPixels[p] = color_rgba(bc7_clamp255(v[0]), bc7_clamp255(v[1]), bc7_clamp255(v[2]), 255);
		}
	}

	// Block i's variant with alpha: odd i one alpha 254 (at texel i % 16), even i an alpha ramp 128..248.
	static void bc7_alpha_variant(uint32_t i, color_rgba* pPixels)
	{
		if (i & 1)
			pPixels[i % 16].a = 254;
		else
			for (uint32_t p = 0; p < 16; p++)
				pPixels[p].a = (uint8_t)(128 + p * 8);
	}
	// ---- end of block corpus

	struct bc7_preset { const char* m_pName; uint32_t m_flags; };
	static const bc7_preset g_bc7_presets[] =
	{
		{ "fastest", bc7f::cPackBC7FlagDefaultFastest },
		{ "faster", bc7f::cPackBC7FlagDefaultFaster },
		{ "fast", bc7f::cPackBC7FlagDefaultFast },
		{ "default", bc7f::cPackBC7FlagDefault },
		{ "hq", bc7f::cPackBC7FlagDefaultPartiallyAnalytical },
		{ "non_analytical", bc7f::cPackBC7FlagDefaultNonAnalytical },
		{ "default_astc", bc7f::cPackBC7FlagDefault | bc7f::cPackBC7FlagASTCCompatible },
		{ "fast_pa", bc7f::cPackBC7FlagDefaultFast | bc7f::cPackBC7FlagPartiallyAnalyticalRGB | bc7f::cPackBC7FlagPartiallyAnalyticalRGBA },
		{ "trivial_pbit6", bc7f::cPackBC7FlagUseTrivialMode6 | bc7f::cPackBC7FlagPBitOptMode6 },
		{ "pbit6", bc7f::cPackBC7FlagPBitOptMode6 },
		{ "pbit6_pa", bc7f::cPackBC7FlagPBitOptMode6 | bc7f::cPackBC7FlagPartiallyAnalyticalRGB | bc7f::cPackBC7FlagPartiallyAnalyticalRGBA },
	};
	static const uint32_t NUM_BC7_PRESETS = sizeof(g_bc7_presets) / sizeof(g_bc7_presets[0]);

	// Synthetic corpus blocks, and the most source image blocks, per bc7/opaque case. Quick keeps the group well under the quick tier's budget.
	static uint32_t bc7_corpus_size() { return g_opts.full() ? 6000 : 1200; }
	static uint32_t bc7_max_source_blocks() { return g_opts.full() ? 12000 : 1200; }

	// Reference v3.0 bc7f (updated from 984bbd2c after the bc7f Step 2E-2Q quality/PCA/p-bit improvements; bit-exact across scalar, SSE 4.1, WASM SIMD128,
	// and ARM64 NEON) output of the first FLAG_OFF_BLOCKS corpus blocks per preset, FNV-1a 64 over: auto_rgba's blocks of the opaque
	// blocks, then auto_rgba's, rgba_analytical's and rgba_partial_analytical's blocks of their alpha variants (bc7_alpha_variant()). They're a golden of
	// bc7f's flag-off output (identical across MSVC x86/x64/ARM64, gcc, and clang with -ffp-contract=off, SIMD on or off; untested on x87 and FMA contracting
	// builds): an intended bc7f output change must update them (-v --case bc7/flag_off_identity prints them).
	static const uint32_t FLAG_OFF_BLOCKS = 2000;
	static const uint64_t g_flag_off_hashes[NUM_BC7_PRESETS] =
	{
		0x915fd6f020782bf3ull, 0x3115f05762237cf7ull, 0x0ab6fc55eef80e47ull, 0x531a0c3876e9ea5full, 0x31604a0b0a6515baull, 0x6868eb81573febcaull,
		0x606dad0da479f635ull, 0x09f08307da7ce955ull, 0x0f2be49f570f219dull, 0x43fd36f6dd62af90ull, 0x5b30f579a0d07f34ull,
	};

	// The entry points bc7/opaque/<preset> checks (quick: the first 6; transcode_4x4_block() calls the auto ones, and bc7/sources covers it in quick).
	static const uint32_t ENTRY_COUNT = 9;
	static uint32_t entry_count() { return g_opts.full() ? ENTRY_COUNT : 6; }
	static const char* const g_entry_names[ENTRY_COUNT] = { "auto_rgba", "auto_rgb", "rgb_analytical", "rgb_partial_analytical", "rgba_analytical", "rgba_partial_analytical",
		"transcode_4x4_block(has_alpha -1)", "transcode_4x4_block(has_alpha 0)", "transcode_4x4_block(has_alpha 1)" };

	// Encodes with entry point entry. Returns what it returns (the SSE functions), else 0.
	static uint32_t bc7_encode(uint32_t entry, uint8_t* pBlock, const color_rgba* pPixels, uint32_t flags)
	{
		switch (entry)
		{
		case 0: return bc7f::fast_pack_bc7_auto_rgba(pBlock, pPixels, flags);
		case 1: return bc7f::fast_pack_bc7_auto_rgb(pBlock, pPixels, flags);
		case 2: bc7f::fast_pack_bc7_rgb_analytical(pBlock, pPixels, flags); return 0;
		case 3: return bc7f::fast_pack_bc7_rgb_partial_analytical(pBlock, pPixels, flags);
		case 4: bc7f::fast_pack_bc7_rgba_analytical(pBlock, pPixels, flags); return 0;
		case 5: return bc7f::fast_pack_bc7_rgba_partial_analytical(pBlock, pPixels, flags);
		default:
		{
			pack_etc1_etc2_state st;
			transcode_4x4_block(block_format::cBC7, 0, 0, pBlock, pBlock, (const color32*)pPixels, 16, 1, 4, 0, 0, false, false, true, flags, st, (int)entry - 7);
			return 0;
		}
		}
	}

	// Does entry point entry return the block's RGBA SSE with these flags? (auto_rgba/auto_rgb: their RGB function's, for an opaque block.)
	static bool returns_sse(uint32_t entry, uint32_t flags)
	{
		return (entry == 3) || (entry == 5) || (((entry == 0) || (entry == 1)) && (flags & bc7f::cPackBC7FlagPartiallyAnalyticalRGB));
	}

	// Decodes a BC7 block: false if it doesn't decode. Counts its alphas != 255, its RGB SSE vs pPixels and its RGBA SSE.
	static bool bc7_decode(const uint8_t* pBlock, const color_rgba* pPixels, uint32_t& bad_alpha, uint64_t& rgb_sse, uint64_t* pRGBA_sse = nullptr)
	{
		color_rgba d[16];
		if (!bc7u::unpack_bc7(pBlock, d))
			return false;
		uint64_t rgb = 0, a = 0;
		for (uint32_t i = 0; i < 16; i++)
		{
			bad_alpha += (d[i].a != 255);
			for (uint32_t c = 0; c < 3; c++)
				rgb += (uint64_t)basisu::squarei((int)pPixels[i][c] - (int)d[i][c]);
			a += (uint64_t)basisu::squarei((int)pPixels[i][3] - (int)d[i][3]);
		}
		rgb_sse += rgb;
		if (pRGBA_sse)
			*pRGBA_sse = rgb + a;
		return true;
	}

	static void flag_off_identity()
	{
		if (!case_begin("bc7/flag_off_identity"))
			return;
		for (uint32_t pi = 0; pi < NUM_BC7_PRESETS; pi++)
		{
			const uint32_t flags = g_bc7_presets[pi].m_flags;
			uint64_t h = fnv1a64(nullptr, 0);
			// --golden-dump: the preset's RGBA PSNR over every block below, and its worst block's. A block that doesn't decode is a failure.
			uint64_t rgba_sse_total = 0, num_values = 0, worst_block_sse = 0, undecodable = 0;
			auto add_sse = [&](const uint8_t* pBlk, const color_rgba* pPx) {
				uint32_t bad_alpha = 0;
				uint64_t rgb_sse = 0, rgba_sse = 0;
				if (!bc7_decode(pBlk, pPx, bad_alpha, rgb_sse, &rgba_sse))
				{
					undecodable++;
					return;
				}
				rgba_sse_total += rgba_sse;
				worst_block_sse = basisu::maximum(worst_block_sse, rgba_sse);
				num_values += 64;
			};
			for (uint32_t i = 0; i < FLAG_OFF_BLOCKS; i++)
			{
				color_rgba px[16];
				bc7_corpus_block(i, px);
				uint8_t blk[16];
				bc7_encode(0, blk, px, flags);
				h = fnv1a64(blk, 16, h);
				add_sse(blk, px);
			}
			for (uint32_t entry : { 0u, 4u, 5u })
				for (uint32_t i = 0; i < FLAG_OFF_BLOCKS; i++)
				{
					color_rgba px[16];
					bc7_corpus_block(i, px);
					bc7_alpha_variant(i, px);
					uint8_t blk[16];
					bc7_encode(entry, blk, px, flags);
					h = fnv1a64(blk, 16, h);
					add_sse(blk, px);
				}
			vlog("  %s: %016llx\n", g_bc7_presets[pi].m_pName, (unsigned long long)h);
			if (undecodable)
				case_fail("preset %s without cPackBC7FlagExactOpaqueAlpha: %u blocks don't decode", g_bc7_presets[pi].m_pName, (uint32_t)undecodable);
			if (num_values)
			{
				const double mse = (double)rgba_sse_total / (double)num_values, worst_mse = (double)worst_block_sse / 64.0;
				golden_dump_add(std::string("bc7/flag_off_identity/") + g_bc7_presets[pi].m_pName, (mse > 0.0) ? basisu::minimum(99.0, 10.0 * log10(255.0 * 255.0 / mse)) : 99.0,
					(worst_mse > 0.0) ? basisu::minimum(99.0, 10.0 * log10(255.0 * 255.0 / worst_mse)) : 99.0, (uint32_t)(num_values / 4));
			}
			if (h != g_flag_off_hashes[pi])
				case_expected_diff("preset %s without cPackBC7FlagExactOpaqueAlpha: output hash %016llx, the reference's is %016llx", g_bc7_presets[pi].m_pName, (unsigned long long)h,
					(unsigned long long)g_flag_off_hashes[pi]);
		}
		case_end();
	}

	// The opaque blocks of every LDR source image (alpha set to 255), edge blocks clamped: every k-th block, so at most bc7_max_source_blocks().
	static void source_blocks(std::vector<color_rgba>& blocks)
	{
		uint64_t total = 0;
		for (const source_image& src : g_sources)
			total += (uint64_t)((src.m_ldr.get_width() + 3) / 4) * ((src.m_ldr.get_height() + 3) / 4);
		const uint64_t step = basisu::maximum<uint64_t>((total + bc7_max_source_blocks() - 1) / bc7_max_source_blocks(), 1);
		uint64_t k = 0;
		for (const source_image& src : g_sources)
		{
			const basisu::image& img = src.m_ldr;
			for (uint32_t by = 0; by < (img.get_height() + 3) / 4; by++)
				for (uint32_t bx = 0; bx < (img.get_width() + 3) / 4; bx++)
				{
					if ((k++ % step) != 0)
						continue;
					for (uint32_t i = 0; i < 16; i++)
					{
						const basisu::color_rgba& c = img.get_clamped(bx * 4 + (i & 3), by * 4 + (i >> 2));
						blocks.push_back(color_rgba(c.r, c.g, c.b, 255));
					}
				}
		}
	}

	static void opaque_presets()
	{
		std::vector<color_rgba> blocks;
		const uint32_t n_synth = bc7_corpus_size();
		blocks.resize((size_t)n_synth * 16);
		for (uint32_t i = 0; i < n_synth; i++)
			bc7_corpus_block(i, &blocks[(size_t)i * 16]);
		source_blocks(blocks);
		const size_t nb = blocks.size() / 16;

		for (uint32_t pi = 0; pi < NUM_BC7_PRESETS; pi++)
		{
			const bc7_preset& p = g_bc7_presets[pi];
			if (!case_begin("bc7/opaque/%s", p.m_pName))
				continue;
			const uint32_t off = p.m_flags, on = p.m_flags | bc7f::cPackBC7FlagExactOpaqueAlpha;
			const bool pbit6 = (p.m_flags & bc7f::cPackBC7FlagPBitOptMode6) != 0;
			// The brute force preset: fewer blocks in quick (it costs about 10x the others).
			const size_t n = ((!g_opts.full()) && (p.m_flags & bc7f::cPackBC7FlagNonAnalyticalRGB)) ? basisu::minimum<size_t>(nb, 400) : nb;
			uint64_t off_bad_blocks = 0, rgba_off_bad_blocks = 0, sse_off = 0, sse_on = 0, changed = 0;
			uint32_t fails = 0;
			for (size_t b = 0; (b < n) && (fails < 8); b++)
			{
				const color_rgba* pPx = &blocks[b * 16];
				uint8_t auto_rgba_on[16];
				for (uint32_t entry = 0; entry < entry_count(); entry++)
				{
					uint8_t blk_on[16], blk_off[16];
					const uint32_t ret_on = bc7_encode(entry, blk_on, pPx, on), ret_off = bc7_encode(entry, blk_off, pPx, off);
					if (!entry)
						memcpy(auto_rgba_on, blk_on, 16);
					uint32_t bad_on = 0, bad_off = 0;
					uint64_t s_on = 0, s_off = 0, rgba_on = 0, rgba_off = 0;
					if ((!bc7_decode(blk_on, pPx, bad_on, s_on, &rgba_on)) || (!bc7_decode(blk_off, pPx, bad_off, s_off, &rgba_off)))
					{
						case_fail("block %llu, %s: an invalid BC7 block", (unsigned long long)b, g_entry_names[entry]);
						fails++;
						continue;
					}
					if (bad_on)
					{
						case_fail("block %llu, %s with cPackBC7FlagExactOpaqueAlpha: %u opaque texels decode with alpha != 255 (BC7 mode byte 0x%02x)", (unsigned long long)b,
							g_entry_names[entry], bad_on, blk_on[0]);
						fails++;
					}
					// The SSE the partially analytical functions return (incl. the refit pass) must be the written block's.
					if (((returns_sse(entry, on)) && (ret_on != rgba_on)) || ((returns_sse(entry, off)) && (ret_off != rgba_off)))
					{
						case_fail("block %llu, %s: returned SSE %u (flag on) / %u (off), the block's is %llu / %llu", (unsigned long long)b, g_entry_names[entry], ret_on, ret_off,
							(unsigned long long)rgba_on, (unsigned long long)rgba_off);
						fails++;
					}
					const bool differ = memcmp(blk_on, blk_off, 16) != 0;
					// The RGBA functions (4, 5) hand opaque blocks to the RGB ones with the flag: their block must be fast_pack_bc7_auto_rgba()'s. They aren't in
					// the no-op, PSNR and non-vacuity checks (without the flag, they encode opaque blocks with their own modes, which auto_rgba never does).
					if ((entry == 4) || (entry == 5))
					{
						rgba_off_bad_blocks += (bad_off != 0);
						if (memcmp(blk_on, auto_rgba_on, 16))
						{
							case_fail("block %llu, %s with cPackBC7FlagExactOpaqueAlpha: not fast_pack_bc7_auto_rgba()'s block", (unsigned long long)b, g_entry_names[entry]);
							fails++;
						}
						continue;
					}
					off_bad_blocks += (bad_off != 0);
					if ((!pbit6) && (differ))
					{
						case_fail("block %llu, %s: the flag changed the output of a preset without cPackBC7FlagPBitOptMode6 (it must be a no-op)", (unsigned long long)b,
							g_entry_names[entry]);
						fails++;
					}
					changed += differ;
					sse_off += s_off;
					sse_on += s_on;
				}

				// The block with alpha: the flag must not change it.
				color_rgba ap[16];
				memcpy(ap, pPx, sizeof(ap));
				bc7_alpha_variant((uint32_t)b, ap);
				for (uint32_t entry : { 0u, 4u, 5u, 6u, 8u })
				{
					if (entry >= entry_count())
						continue;
					uint8_t blk_on[16], blk_off[16];
					bc7_encode(entry, blk_on, ap, on);
					bc7_encode(entry, blk_off, ap, off);
					if (memcmp(blk_on, blk_off, 16))
					{
						case_fail("block %llu (with alpha), %s: the flag changed a block that isn't opaque", (unsigned long long)b, g_entry_names[entry]);
						fails++;
					}
				}
			}
			const double texels = (double)n * (entry_count() - 2) * 16 * 3;
			const double db_off = sse_off ? 10.0 * log10(255.0 * 255.0 * texels / (double)sse_off) : 99.0, db_on = sse_on ? 10.0 * log10(255.0 * 255.0 * texels / (double)sse_on) : 99.0;
			vlog("  %llu blocks x %u entry points: flag off %llu (RGBA functions: %llu) blocks with A != 255, flag on changed %llu; RGB PSNR %.3f dB off, %.3f dB on\n",
				(unsigned long long)n, entry_count(), (unsigned long long)off_bad_blocks, (unsigned long long)rgba_off_bad_blocks, (unsigned long long)changed, db_off, db_on);
			if ((pbit6) && ((!off_bad_blocks) || (!changed)))
				case_fail("no block has alpha != 255 without the flag, or the flag changed none (the case proves nothing)");
			if (db_on < db_off - 0.5)
				case_fail("the flag costs %.3f dB RGB PSNR (> 0.5 dB)", db_off - db_on);
			case_end();
		}
	}

	// bc7/sources totals per mode (default, HQ), for bc7/sources_active.
	static uint64_t g_sources_blocks[2], g_sources_off_bad[2];

	static void sources(const input& in)
	{
		if (in.m_hdr)
			return;
		for (uint32_t hq = 0; hq < 2; hq++)
		{
			if (!case_begin("bc7/sources/%s/%s", in.m_name.c_str(), hq ? "hq" : "default"))
				continue;
			opened o(in);
			uint32_t w = 0, h = 0;
			if ((!o.ok()) || (!o.apis().size()) || (!o.dims(0, 0, 0, w, h)))
			{
				case_fail("can't open the input");
				case_end();
				continue;
			}
			xcode x;
			x.m_fmt = transcoder_texture_format::cTFRGBA32;
			x.m_flags = hq ? cDecodeFlagsHighQuality : 0;
			bytes rgba;
			if (!run(o, o.apis()[0], x, out_units(x.m_fmt, w, h), rgba))
			{
				case_fail("the RGBA32 transcode failed");
				case_end();
				continue;
			}
			// The transcoder's bc7f flags for this mode (transcode_4x4_block()'s callers), plus the flag.
			const uint32_t flags = (hq ? bc7f::cPackBC7FlagDefaultPartiallyAnalytical : bc7f::cPackBC7FlagDefault) | bc7f::cPackBC7FlagExactOpaqueAlpha;
			uint64_t blocks = 0, bad = 0, off_bad = 0;
			// Quick: every k-th block, at most about 512 per input.
			const uint32_t nbx = (w + 3) / 4, nby = (h + 3) / 4;
			const uint32_t step = g_opts.full() ? 1 : basisu::maximum<uint32_t>((nbx * nby + 511) / 512, 1);
			for (uint32_t by = 0; by < nby; by++)
				for (uint32_t bx = 0; bx < nbx; bx++)
				{
					if (((by * nbx + bx) % step) != 0)
						continue;
					color_rgba px[16];
					for (uint32_t i = 0; i < 16; i++)
					{
						const uint32_t sx = basisu::minimum(bx * 4 + (i & 3), w - 1), sy = basisu::minimum(by * 4 + (i >> 2), h - 1);
						const uint8_t* pS = &rgba[((size_t)sy * w + sx) * 4];
						px[i] = color_rgba(pS[0], pS[1], pS[2], 255);
					}
					for (int has_alpha = -1; has_alpha <= 0; has_alpha++)
					{
						uint8_t blk[16];
						pack_etc1_etc2_state st;
						transcode_4x4_block(block_format::cBC7, bx, by, blk, blk, (const color32*)px, 16, 1, 4, 0, 0, hq != 0, false, true, flags, st, has_alpha);
						uint32_t b = 0;
						uint64_t sse = 0;
						if (!bc7_decode(blk, px, b, sse))
							case_fail("block %u,%u: an invalid BC7 block", bx, by);
						bad += (b != 0);
						transcode_4x4_block(block_format::cBC7, bx, by, blk, blk, (const color32*)px, 16, 1, 4, 0, 0, hq != 0, false, true, flags & ~bc7f::cPackBC7FlagExactOpaqueAlpha, st, has_alpha);
						b = 0;
						if (!bc7_decode(blk, px, b, sse))
							case_fail("block %u,%u: an invalid BC7 block without the flag", bx, by);
						off_bad += (b != 0);
						blocks++;
					}
				}
			vlog("  %llu blocks: %llu with alpha != 255 without the flag, %llu with it\n", (unsigned long long)blocks, (unsigned long long)off_bad, (unsigned long long)bad);
			if (bad)
				case_fail("%llu of %llu blocks decode with alpha != 255 with cPackBC7FlagExactOpaqueAlpha", (unsigned long long)bad, (unsigned long long)blocks);
			g_sources_blocks[hq] += blocks;
			g_sources_off_bad[hq] += off_bad;
			case_end();
		}
	}

	// bc7/decode_flag/<input> (UASTC LDR 4x4, XUASTC LDR, ASTC LDR and DDS inputs, every container): cDecodeFlagsBC7ExactOpaqueAlpha through the real
	// transcode API. Both with and without cDecodeFlagsHighQuality, every texel of an interior BC7 block whose source texels (the RGBA32 transcode)
	// are all opaque decodes alpha 255; for XUASTC LDR, bare cDecodeFlagsBC7ExactOpaqueAlpha automatically disables the fast direct BC7 paths
	// (byte-identical to DisableFastBC7 | ExactOpaqueAlpha); the flag changes no other supported target's output (BC1, BC3, ETC2 RGBA, ASTC LDR 4x4,
	// RGBA32), with or without cDecodeFlagsHighQuality. g_dflag_* collect the counts for bc7/decode_flag_active.
	static uint64_t g_dflag_texels, g_dflag_off_bad;

	static void decode_flag(const input& in)
	{
		const bool is_uastc = (in.m_kind != container::cDDS) && (in.m_fmt == basis_tex_format::cUASTC_LDR_4x4);
		if ((in.m_hdr) || ((in.m_kind != container::cDDS) && (!basis_tex_format_is_xuastc_ldr(in.m_fmt)) && (!basis_tex_format_is_astc_ldr(in.m_fmt)) && (!is_uastc)))
			return;
		if (!case_begin("bc7/decode_flag/%s", in.m_name.c_str()))
			return;
		opened o(in);
		uint32_t w = 0, h = 0;
		if ((!o.ok()) || (!o.apis().size()) || (!o.dims(0, 0, 0, w, h)))
		{
			case_fail("can't open the input");
			case_end();
			return;
		}
		auto xc = [&](transcoder_texture_format fmt, uint32_t flags, bytes& out)
		{
			xcode x;
			x.m_fmt = fmt;
			x.m_flags = flags;
			if (!run(o, o.apis()[0], x, out_units(fmt, w, h), out))
			{
				case_fail("the %s transcode (flags %u) failed", fmt_name(fmt), flags);
				return false;
			}
			return true;
		};

		bytes rgba;
		if (!xc(transcoder_texture_format::cTFRGBA32, cDecodeFlagsHighQuality, rgba))
		{
			case_end();
			return;
		}

		// Texels with alpha != 255 in BC7 blocks whose source texels are all opaque. Interior blocks only: an edge block's texels past the image
		// (from the source block's padding, which the encoder sees) can have alpha, and then the block isn't opaque.
		const uint32_t nbx = (w + 3) / 4, nby = (h + 3) / 4;
		auto bad_opaque = [&](const bytes& bc7, uint64_t& texels)
		{
			uint64_t bad = 0;
			texels = 0;
			for (uint32_t by = 0; by < nby; by++)
				for (uint32_t bx = 0; bx < nbx; bx++)
				{
					if ((bx * 4 + 4 > w) || (by * 4 + 4 > h))
						continue;
					bool opaque = true;
					for (uint32_t i = 0; (i < 16) && opaque; i++)
						opaque = (rgba[((size_t)(by * 4 + (i >> 2)) * w + bx * 4 + (i & 3)) * 4 + 3] == 255);
					if (!opaque)
						continue;
					color_rgba d[16];
					if (!bc7u::unpack_bc7(&bc7[((size_t)by * nbx + bx) * 16], d))
					{
						case_fail("block %u,%u: an invalid BC7 block", bx, by);
						continue;
					}
					for (uint32_t i = 0; i < 16; i++)
						bad += (d[i].a != 255);
					texels += 16;
				}
			return bad;
		};

		bytes b_on, b_off;
		if ((xc(transcoder_texture_format::cTFBC7_RGBA, cDecodeFlagsHighQuality | cDecodeFlagsBC7ExactOpaqueAlpha, b_on)) &&
			(xc(transcoder_texture_format::cTFBC7_RGBA, cDecodeFlagsHighQuality, b_off)))
		{
			uint64_t texels = 0, texels_off = 0;
			const uint64_t bad = bad_opaque(b_on, texels), off_bad = bad_opaque(b_off, texels_off);
			vlog("  %llu opaque texels: %llu with alpha != 255 without the flag, %llu with it\n", (unsigned long long)texels, (unsigned long long)off_bad,
				(unsigned long long)bad);
			if (bad)
				case_fail("cDecodeFlagsHighQuality | cDecodeFlagsBC7ExactOpaqueAlpha: %llu of %llu opaque texels decode with alpha != 255", (unsigned long long)bad,
					(unsigned long long)texels);
			g_dflag_texels += texels;
			g_dflag_off_bad += off_bad;
		}
		// Without cDecodeFlagsHighQuality: every supported source (UASTC LDR 4x4, XUASTC LDR, ASTC LDR, DDS) must decode all opaque blocks with alpha 255;
		// for XUASTC LDR, cDecodeFlagsBC7ExactOpaqueAlpha automatically disables the fast direct BC7 paths (identical to OR'ing DisableFastBC7Transcoding).
		const bool is_xuastc = (in.m_kind != container::cDDS) && basis_tex_format_is_xuastc_ldr(in.m_fmt);
		bytes b_fast;
		const bool got_fast = xc(transcoder_texture_format::cTFBC7_RGBA, cDecodeFlagsBC7ExactOpaqueAlpha, b_fast);
		if (got_fast)
		{
			uint64_t texels = 0;
			const uint64_t bad = bad_opaque(b_fast, texels);
			vlog("  without cDecodeFlagsHighQuality: %llu of %llu opaque texels with alpha != 255 with the flag\n", (unsigned long long)bad, (unsigned long long)texels);
			if (bad)
				case_fail("cDecodeFlagsBC7ExactOpaqueAlpha (no HQ): %llu of %llu opaque texels decode with alpha != 255", (unsigned long long)bad,
					(unsigned long long)texels);
		}
		if (is_xuastc)
		{
			bytes b_nofast;
			if (xc(transcoder_texture_format::cTFBC7_RGBA, cDecodeFlagXUASTCLDRDisableFastBC7Transcoding | cDecodeFlagsBC7ExactOpaqueAlpha, b_nofast))
			{
				uint64_t texels = 0;
				const uint64_t bad = bad_opaque(b_nofast, texels);
				vlog("  DisableFastBC7 | ExactOpaqueAlpha (no HQ): %llu of %llu opaque texels with alpha != 255\n", (unsigned long long)bad, (unsigned long long)texels);
				if (bad)
					case_fail("cDecodeFlagXUASTCLDRDisableFastBC7Transcoding | cDecodeFlagsBC7ExactOpaqueAlpha (no HQ): %llu of %llu opaque texels decode with alpha != 255",
						(unsigned long long)bad, (unsigned long long)texels);
				if (got_fast && (b_fast != b_nofast))
					case_fail("cDecodeFlagsBC7ExactOpaqueAlpha (no HQ) differs from cDecodeFlagXUASTCLDRDisableFastBC7Transcoding | cDecodeFlagsBC7ExactOpaqueAlpha");
			}
		}

		// The flag only changes BC7 output.
		static const transcoder_texture_format s_others[] = { transcoder_texture_format::cTFBC1_RGB, transcoder_texture_format::cTFBC3_RGBA,
			transcoder_texture_format::cTFETC2_RGBA, transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, transcoder_texture_format::cTFRGBA32 };
		for (transcoder_texture_format fmt : s_others)
			for (uint32_t base : { 0u, (uint32_t)cDecodeFlagsHighQuality })
			{
				// (DDS: every target is a decode -> repack, ASTC LDR 4x4 included)
				if ((in.m_kind != container::cDDS) && (!basis_is_format_supported(fmt, in.m_fmt)))
					continue;
				bytes a, b;
				if ((xc(fmt, base, a)) && (xc(fmt, base | cDecodeFlagsBC7ExactOpaqueAlpha, b)) && (a != b))
					case_fail("%s (flags %u): cDecodeFlagsBC7ExactOpaqueAlpha changed the output", fmt_name(fmt), base);
			}
		case_end();
	}

	// ---- The encode side: XUBC7 (basis_compressor_params::m_xubc7_exact_opaque_alpha, cFlagXUBC7ExactOpaqueAlpha, BU_COMP_FLAGS_XUBC7_EXACT_OPAQUE_ALPHA)
	// and the BC7 DDS/KTX2 packer (dds_export_params::m_bc7_exact_opaque_alpha: build_dds() / pack_texture()), with bc7f and bc7e_scalar.
	// - bc7/xubc7_exact/<encoder>/<image>/<setting>: every texel of every mip level (down to 1x1) of an opaque source decodes alpha 255 with the
	//   option; setting the option to false gives the same bytes as the untouched default params (plumbing only: identity with the pre-change
	//   library is shown by the golden/size tests and by CLI checks against the pre-change binaries).
	//   bc7/xubc7_exact_active/<encoder>: off, some texels decode 254 (else the cases prove nothing). Quick: Q100 LRDO 0 and Q40 LRDO 100 (the RDO
	//   passes that replace endpoints must keep opaque blocks exact) with bc7f and bc7e_scalar levels 0 and 2 on the generated images (odd size with
	//   mips to 1x1) and a tough.png crop. --full adds Q75 LRDO 0 (the weight DCT), Q75 LRDO 30, Q60 effort 6 LRDO 70, bc7e_scalar level 6, the whole
	//   tough.png (bc7f and level 2 only) and bicycle_alpha.qoi (alpha: every opaque source block decodes 255).
	// - bc7/xubc7_exact_api: basis_compress2() with cFlagXUBC7ExactOpaqueAlpha == bu_compress_texture() with the BU bit == the C++ params
	//   (byte-identical, on and off), and the bit changes the output; non-XUBC7 formats ignore the bit; bu_get_known_flags() has bit 42; bit 43 is
	//   still rejected.
	// - bc7/pack_exact/<encoder>/<image>: build_dds() and pack_texture() (the basisu -dds / basisu_pack paths) with the option: every texel of every
	//   level decodes alpha 255; off gives the default dds_export_params' bytes; build_dds()'s payload == pack_texture()'s. bc7f levels 0 and 1
	//   (--full: 2), bc7e_scalar levels 0, 2 and 6. bc7/pack_exact_active/<encoder>.
	struct exact_enc
	{
		const char* m_pName;
		int m_bc7e_level;	// -1 = bc7f
		int m_bc7f_level;	// pack_exact only: dds_bc7f_level (bc7f)
		bool m_full_only;	// --full only
	};
	static const exact_enc s_xubc7_encs[] = { { "bc7f", -1, 0, false }, { "bc7e_l0", 0, 0, false }, { "bc7e_l2", 2, 0, false }, { "bc7e_l6", 6, 0, true } };
	static const exact_enc s_pack_encs[] = { { "bc7f_l0", -1, 0, false }, { "bc7f_l1", -1, 1, false }, { "bc7f_l2", -1, 2, true },
		{ "bc7e_l0", 0, 0, false }, { "bc7e_l2", 2, 0, false }, { "bc7e_l6", 6, 0, false } };

	// A deterministic opaque test image: gradients, hard edges and hashed noise (smooth areas are where bc7f/bc7e pick mode 6).
	static basisu::image exact_make_image(uint32_t w, uint32_t h, uint32_t seed)
	{
		basisu::image img(w, h);
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++)
			{
				uint32_t s = (x * 73856093u) ^ (y * 19349663u) ^ (seed * 83492791u);
				s ^= s >> 13; s *= 0x5bd1e995u; s ^= s >> 15;
				const int n = (int)(s & 15) - 8;
				int r = (int)((x * 255) / (w > 1 ? w - 1 : 1)), g = (int)((y * 255) / (h > 1 ? h - 1 : 1)), b = (int)(((x + y) * 255) / (w + h));
				if (((x / 7 + y / 5 + seed) & 3) == 0)
					r = 230, g = 40;
				if ((x > w / 2) && (y > h / 2))
					b = 20 + (int)((x * y) & 7);
				img(x, y).set(bc7_clamp255(r + n), bc7_clamp255(g + n / 2), bc7_clamp255(b - n / 2), 255);
			}
		return img;
	}

	struct exact_image
	{
		std::string m_name;
		basisu::image m_img;
		bool m_mips = false;
	};

	static std::vector<exact_image> exact_images(bool with_alpha_image)
	{
		std::vector<exact_image> v;
		v.push_back({ "gen_37x29_mips", exact_make_image(37, 29, 1), true });
		v.push_back({ "gen_64x48", exact_make_image(64, 48, 2), false });
		const std::string dir = test_files_dir();
		basisu::image t;
		if ((dir.size()) && (basisu::load_image((dir + "/tough.png").c_str(), t)) && (t.get_width() >= 300) && (t.get_height() >= 300))
		{
			// The stress image: a crop (quick), the whole image (--full)
			exact_image e;
			if (g_opts.full())
			{
				e.m_name = "tough";
				e.m_img = t;
			}
			else
			{
				e.m_name = "tough_crop_97x83";
				e.m_img.resize(97, 83);
				for (uint32_t y = 0; y < 83; y++)
					for (uint32_t x = 0; x < 97; x++)
						e.m_img(x, y) = t(x + 200, y + 150);
			}
			for (uint32_t y = 0; y < e.m_img.get_height(); y++)
				for (uint32_t x = 0; x < e.m_img.get_width(); x++)
					e.m_img(x, y).a = 255;
			v.push_back(e);
		}
		if ((with_alpha_image) && (g_opts.full()))
		{
			basisu::image a;
			if ((dir.size()) && (basisu::load_image((dir + "/bicycle_alpha.qoi").c_str(), a)) && (a.get_width()))
				v.push_back({ "bicycle_alpha", a, false });
		}
		return v;
	}

	// Counts the texels of opaque source blocks (all 16 source texels 255, edge texels clamped like the encoders' padding) that decode alpha != 255
	// (and == 254) in the BC7 blocks blks of a w x h level; src is that level's source image. When pAlphaPsnr is non-null (requires pSrc != nullptr),
	// also computes full-image alpha PSNR and counts decoded texels with alpha < 255 so forcing alpha=255 everywhere cannot pass.
	static bool exact_count_bad(const uint8_t* pBlks, uint32_t w, uint32_t h, const basisu::image* pSrc, uint64_t& bad, uint64_t& a254, uint64_t& texels,
		double* pAlphaPsnr = nullptr, uint64_t* pNonOpaqueDecoded = nullptr)
	{
		const uint32_t nbx = (w + 3) / 4, nby = (h + 3) / 4;
		double alpha_sse = 0.0;
		uint64_t non_opaque_dec = 0;
		for (uint32_t by = 0; by < nby; by++)
			for (uint32_t bx = 0; bx < nbx; bx++)
			{
				bool opaque = true;
				if (pSrc)
				{
					for (uint32_t i = 0; (i < 16) && opaque; i++)
						opaque = (pSrc->get_clamped(bx * 4 + (i & 3), by * 4 + (i >> 2)).a == 255);
				}
				if ((!opaque) && (!pAlphaPsnr) && (!pNonOpaqueDecoded))
					continue;
				color_rgba d[16];
				if (!bc7u::unpack_bc7(pBlks + ((size_t)by * nbx + bx) * 16, d))
					return false;
				if (opaque)
				{
					for (uint32_t i = 0; i < 16; i++)
					{
						bad += (d[i].a != 255);
						a254 += (d[i].a == 254);
					}
					texels += 16;
				}
				if (pSrc && (pAlphaPsnr || pNonOpaqueDecoded))
				{
					for (uint32_t i = 0; i < 16; i++)
					{
						const uint32_t px = bx * 4 + (i & 3), py = by * 4 + (i >> 2);
						if ((px < w) && (py < h))
						{
							const double diff = (double)d[i].a - (double)(*pSrc)(px, py).a;
							alpha_sse += diff * diff;
							if (d[i].a < 255)
								non_opaque_dec++;
						}
					}
				}
			}
		if (pAlphaPsnr)
			*pAlphaPsnr = (alpha_sse == 0.0) ? 99.0 : (10.0 * log10(255.0 * 255.0 * (double)w * (double)h / alpha_sse));
		if (pNonOpaqueDecoded)
			*pNonOpaqueDecoded = non_opaque_dec;
		return true;
	}

	// Transcodes every level of a XUBC7 KTX2 to BC7 and counts its opaque-block texels with alpha != 255. Level 0's source is pSrc0 (nullptr: the
	// whole image is opaque, every level is checked whole).
	static bool exact_check_ktx2(const bytes& ktx2, const basisu::image* pSrc0, uint32_t expect_levels, uint64_t& bad, uint64_t& a254, uint64_t& texels,
		double* pAlphaPsnr = nullptr, uint64_t* pNonOpaqueDecoded = nullptr)
	{
		ktx2_transcoder kt;
		if ((!kt.init(ktx2.data(), ktx2.size_u32())) || (!kt.start_transcoding()) || (kt.get_levels() != expect_levels))
			return false;
		for (uint32_t level = 0; level < kt.get_levels(); level++)
		{
			ktx2_image_level_info li;
			if (!kt.get_image_level_info(li, level, 0, 0))
				return false;
			bytes blks((size_t)li.m_total_blocks * 16);
			if (!kt.transcode_image_level(level, 0, 0, blks.data(), li.m_total_blocks, transcoder_texture_format::cTFBC7_RGBA))
				return false;
			if (!exact_count_bad(blks.data(), li.m_orig_width, li.m_orig_height, level ? nullptr : pSrc0, bad, a254, texels,
				level ? nullptr : pAlphaPsnr, level ? nullptr : pNonOpaqueDecoded))
				return false;
		}
		return true;
	}

	static uint32_t exact_num_levels(const exact_image& e)
	{
		if (!e.m_mips)
			return 1;
		uint32_t n = 1;
		for (uint32_t d = basisu::maximum(e.m_img.get_width(), e.m_img.get_height()); d > 1; d >>= 1)
			n++;
		return n;
	}

	struct exact_setting
	{
		const char* m_pName;
		int m_quality, m_effort, m_lrdo;
	};

	// The C++ params basis_compress2(cXUBC7, flags = KTX2 | SRGB [| GEN_MIPS_CLAMP] | LRDO | [bit 42], quality, effort) builds (basis_compress_internal()).
	static void exact_xubc7_params(basisu::basis_compressor_params& p, const exact_image& e, const exact_enc& enc, const exact_setting& s, basisu::job_pool* pPool)
	{
		p.set_format_mode(basis_tex_format::cXUBC7);
		p.m_source_images.push_back(e.m_img);
		p.m_perceptual = true;
		p.m_ktx2_and_basis_srgb_transfer_function = true;
		p.m_mip_srgb = true;
		p.set_ldr_srgb_channel_weights(true);
		p.m_mip_gen = e.m_mips;
		p.m_mip_wrapping = false; // cFlagGenMipsClamp (the params default also clamps now)
		p.m_create_ktx2_file = true;
		p.m_write_output_basis_or_ktx2_files = false;
		p.m_status_output = false;
		p.m_compute_stats = false;
		p.m_multithreading = true;
		p.m_pJob_pool = pPool;
		p.m_xubc7_effort_level = 0;
		if (enc.m_bc7e_level >= 0)
		{
			p.m_xubc7_encoder = (int)basisu::xbc7::bc7_encoder_type::cBC7E_Scalar;
			p.m_xubc7_bc7e_scalar_level = enc.m_bc7e_level;
		}
		else
			p.m_xubc7_encoder = (int)basisu::xbc7::bc7_encoder_type::cBC7F;
		p.m_lrdo_level = s.m_lrdo;
		p.set_format_mode_and_quality_effort(basis_tex_format::cXUBC7, s.m_quality, s.m_effort, false);
	}

	static bool exact_encode(const basisu::basis_compressor_params& p, bytes& out)
	{
		basisu::basis_compressor comp;
		if ((!comp.init(p)) || (comp.process() != basisu::basis_compressor::cECSuccess))
			return false;
		out = comp.get_output_ktx2_file();
		return out.size() != 0;
	}

	static uint64_t exact_bc7e_flags(const exact_enc& enc)
	{
		return (enc.m_bc7e_level < 0) ? 0 : ((uint64_t)(uint32_t)(enc.m_bc7e_level + 1) << basisu::cFlagXUBC7BaseEncoderShift);
	}

	static void xubc7_exact_cases()
	{
		// Q100 LRDO 0, Q75 (the weight DCT) LRDO 0 and 30, Q40 LRDO 100 (the RDO passes that replace endpoints must keep opaque blocks exact), Q60 effort 6 LRDO 70.
		static const exact_setting s_settings[] = { { "q100_e2", 100, 2, 0 }, { "q40_e2_lrdo100", 40, 2, 100 }, { "q75_e2", 75, 2, 0 }, { "q75_e2_lrdo30", 75, 2, 30 },
			{ "q60_e6_lrdo70", 60, 6, 70 } };
		const uint32_t num_settings = g_opts.full() ? (uint32_t)(sizeof(s_settings) / sizeof(s_settings[0])) : 2; // quick: the first two
		const std::vector<exact_image> imgs = exact_images(true);
		basisu::job_pool jp(4);
		for (const exact_enc& enc : s_xubc7_encs)
		{
			if ((enc.m_full_only) && (!g_opts.full()))
				continue;
			uint64_t off_bad_total = 0, texels_total = 0;
			for (const exact_image& e : imgs)
			{
				const bool alpha_img = (e.m_name == "bicycle_alpha");
				for (uint32_t si = 0; si < num_settings; si++)
				{
					const exact_setting& s = s_settings[si];
					// bc7e level 6 is slow: the small images only, and the full stress image only at --full with bc7f/bc7e_l2.
					if ((enc.m_bc7e_level == 6) && (e.m_img.get_total_pixels() > 64 * 64 * 3))
						continue;
					if ((e.m_img.get_total_pixels() > 256 * 256) && (enc.m_bc7e_level != -1) && (enc.m_bc7e_level != 2))
						continue;
					if ((alpha_img) && (s.m_lrdo == 0) && (s.m_quality != 100))
						continue;
					if (!case_begin("bc7/xubc7_exact/%s/%s/%s", enc.m_pName, e.m_name.c_str(), s.m_pName))
						continue;
					basisu::basis_compressor_params p;
					exact_xubc7_params(p, e, enc, s, &jp);
					bytes def, off, on;
					const bool ok_def = exact_encode(p, def);
					p.m_xubc7_exact_opaque_alpha = false;
					const bool ok_off = exact_encode(p, off);
					p.m_xubc7_exact_opaque_alpha = true;
					const bool ok_on = exact_encode(p, on);
					if ((!ok_def) || (!ok_off) || (!ok_on))
					{
						case_fail("an encode failed");
						case_end();
						continue;
					}
					if (off != def)
						case_fail("m_xubc7_exact_opaque_alpha = false changed the output (vs. the untouched default)");
					uint64_t bad = 0, a254 = 0, texels = 0, off_bad = 0, off_254 = 0, off_texels = 0;
					double a_psnr_on = 0.0, a_psnr_off = 0.0;
					uint64_t non_opaque_on = 0, non_opaque_off = 0;
					const uint32_t levels = exact_num_levels(e);
					if ((!exact_check_ktx2(on, alpha_img ? &e.m_img : nullptr, levels, bad, a254, texels, alpha_img ? &a_psnr_on : nullptr, alpha_img ? &non_opaque_on : nullptr)) ||
						(!exact_check_ktx2(off, alpha_img ? &e.m_img : nullptr, levels, off_bad, off_254, off_texels, alpha_img ? &a_psnr_off : nullptr, alpha_img ? &non_opaque_off : nullptr)))
						case_fail("can't transcode/unpack the output");
					vlog("  %u bytes off, %u on; %llu opaque texels: %llu with alpha != 255 off (%llu are 254), %llu on\n", off.size_u32(), on.size_u32(),
						(unsigned long long)texels, (unsigned long long)off_bad, (unsigned long long)off_254, (unsigned long long)bad);
					if (bad)
						case_fail("%llu of %llu opaque texels decode alpha != 255 with m_xubc7_exact_opaque_alpha", (unsigned long long)bad, (unsigned long long)texels);
					if (off_bad && (on == off))
						case_fail("the option didn't change the output, though some opaque texels decode alpha != 255 without it");
					if (alpha_img)
					{
						vlog("  alpha sanity: on PSNR %.2f dB (%llu non-opaque texels), off PSNR %.2f dB (%llu non-opaque texels)\n",
							a_psnr_on, (unsigned long long)non_opaque_on, a_psnr_off, (unsigned long long)non_opaque_off);
						if ((!non_opaque_on) || (!std::isfinite(a_psnr_on)) || (!(a_psnr_on >= 20.0)) || (!(a_psnr_on >= a_psnr_off - 3.0)))
							case_fail("alpha image sanity failed: on alpha PSNR %.2f dB (off %.2f dB), %llu non-opaque decoded texels",
								a_psnr_on, a_psnr_off, (unsigned long long)non_opaque_on);
					}
					else
					{
						off_bad_total += off_bad;
						texels_total += texels;
					}
					case_end();
				}
			}
			if (case_begin("bc7/xubc7_exact_active/%s", enc.m_pName))
			{
				if (texels_total < 1000)
					case_skip("too few bc7/xubc7_exact texels ran (a filter)");
				else if (!off_bad_total)
					case_fail("no bc7/xubc7_exact texel decodes alpha != 255 without the option (%llu texels): the cases prove nothing", (unsigned long long)texels_total);
				vlog("  %llu of %llu texels with alpha != 255 without the option\n", (unsigned long long)off_bad_total, (unsigned long long)texels_total);
				case_end();
			}
		}
	}

	static void xubc7_exact_api_case()
	{
		if (!case_begin("bc7/xubc7_exact_api"))
			return;
		// Q100 LRDO 0: every encoder decodes some opaque texels as 254 off here, so the bit must change the output.
		const exact_image e = { "gen_64x48_mips", exact_make_image(64, 48, 2), true };
		const exact_setting s = { "q100_e2", 100, 2, 0 };
		uint32_t num_changed = 0;
		const uint64_t known = bu_get_known_flags();
		if (!(known & basisu::cFlagXUBC7ExactOpaqueAlpha) || (known >> 43) || (BU_COMP_FLAGS_XUBC7_EXACT_OPAQUE_ALPHA != (1ULL << 42)))
			case_fail("bu_get_known_flags() = 0x%llX: bit 42 missing or a reserved bit set", (unsigned long long)known);

		basisu::vector<basisu::image> srcs;
		srcs.push_back(e.m_img);
		basisu::job_pool jp(4);
		for (const exact_enc& enc : s_xubc7_encs)
		{
			if (enc.m_full_only)
				continue;
			const uint64_t base = (uint64_t)basisu::cFlagKTX2 | basisu::cFlagSRGB | basisu::cFlagThreaded | basisu::cFlagGenMipsClamp |
				basisu::basis_lrdo_level_to_flags((uint32_t)s.m_lrdo) | exact_bc7e_flags(enc);
			bytes c[2], b[2], pp[2];
			for (uint32_t on = 0; on < 2; on++)
			{
				const uint64_t flags = base | (on ? basisu::cFlagXUBC7ExactOpaqueAlpha : 0);
				size_t size = 0;
				void* pData = basisu::basis_compress2(basis_tex_format::cXUBC7, srcs, flags, s.m_quality, s.m_effort, &size);
				if (pData)
				{
					c[on].resize(size);
					memcpy(c[on].data(), pData, size);
					basisu::basis_free_data(pData);
				}

				const uint64_t params = bu_new_comp_params();
				const uint64_t ofs = bu_alloc((uint64_t)e.m_img.get_total_pixels() * 4);
				memcpy((void*)(uintptr_t)ofs, e.m_img.get_ptr(), (size_t)e.m_img.get_total_pixels() * 4);
				const uint64_t bu_flags = (uint64_t)BU_COMP_FLAGS_KTX2_OUTPUT | BU_COMP_FLAGS_SRGB | BU_COMP_FLAGS_THREADED | BU_COMP_FLAGS_GEN_MIPS_CLAMP |
					bu_comp_flags_lrdo_level((uint32_t)s.m_lrdo) | exact_bc7e_flags(enc) | (on ? BU_COMP_FLAGS_XUBC7_EXACT_OPAQUE_ALPHA : 0);
				if ((bu_comp_params_set_image_rgba32(params, 0, ofs, e.m_img.get_width(), e.m_img.get_height(), e.m_img.get_width() * 4)) &&
					(bu_compress_texture(params, (uint32_t)basis_tex_format::cXUBC7, s.m_quality, s.m_effort, bu_flags, 0.0f)))
				{
					b[on].resize((size_t)bu_comp_params_get_comp_data_size(params));
					memcpy(b[on].data(), (const void*)(uintptr_t)bu_comp_params_get_comp_data_ofs(params), b[on].size());
				}
				bu_free(ofs);
				bu_delete_comp_params(params);

				basisu::basis_compressor_params p;
				exact_xubc7_params(p, e, enc, s, &jp);
				if (on)
					p.m_xubc7_exact_opaque_alpha = true;
				exact_encode(p, pp[on]);
			}
			if ((!c[0].size()) || (!c[1].size()) || (!b[0].size()) || (!b[1].size()) || (!pp[0].size()) || (!pp[1].size()))
			{
				case_fail("%s: an encode failed", enc.m_pName);
				continue;
			}
			if ((c[1] != b[1]) || (c[0] != b[0]))
				case_fail("%s: basis_compress2() (cFlag) and bu_compress_texture() (BU bit) differ", enc.m_pName);
			for (uint32_t on = 0; on < 2; on++)
				if (pp[on] != c[on])
				{
					uint32_t first = 0;
					while ((first < pp[on].size_u32()) && (first < c[on].size_u32()) && (pp[on][first] == c[on][first]))
						first++;
					case_fail("%s: option %s: the C++ params (m_xubc7_exact_opaque_alpha) and basis_compress2() (cFlagXUBC7ExactOpaqueAlpha) differ (%u vs %u bytes, first at %u)",
						enc.m_pName, on ? "on" : "off", pp[on].size_u32(), c[on].size_u32(), first);
				}
			uint64_t bad = 0, a254 = 0, texels = 0;
			if (!exact_check_ktx2(c[1], nullptr, exact_num_levels(e), bad, a254, texels))
				case_fail("%s: can't transcode/unpack the bit-42 output", enc.m_pName);
			else if (bad)
				case_fail("%s: bit 42: %llu of %llu texels decode alpha != 255", enc.m_pName, (unsigned long long)bad, (unsigned long long)texels);
			if (c[1] == c[0])
				vlog("  %s: bit 42 didn't change the output (no 254s to fix on this image)\n", enc.m_pName);
			else
				num_changed++;
		}
		if (!num_changed)
			case_fail("bit 42 changed no encoder's output: the case proves nothing");

		// Non-XUBC7 formats ignore bit 42; bit 43 is still reserved (both entry points fail).
		static const basis_tex_format s_others[] = { basis_tex_format::cETC1S, basis_tex_format::cUASTC_LDR_4x4, basis_tex_format::cXUASTC_LDR_6x6 };
		for (basis_tex_format fmt : s_others)
		{
			bytes o[2];
			for (uint32_t on = 0; on < 2; on++)
			{
				size_t size = 0;
				void* pData = basisu::basis_compress2(fmt, srcs, (uint64_t)basisu::cFlagKTX2 | basisu::cFlagSRGB | (on ? basisu::cFlagXUBC7ExactOpaqueAlpha : 0), 80, 1, &size);
				if (pData)
				{
					o[on].resize(size);
					memcpy(o[on].data(), pData, size);
					basisu::basis_free_data(pData);
				}
			}
			if ((!o[0].size()) || (o[0] != o[1]))
				case_fail("format %u: bit 42 changed the output (or the encode failed)", (uint32_t)fmt);
		}
		{
			size_t size = 0;
			void* pData = basisu::basis_compress2(basis_tex_format::cXUBC7, srcs, (uint64_t)basisu::cFlagKTX2 | (1ULL << 43), 75, 2, &size);
			if (pData)
			{
				case_fail("basis_compress2() accepted reserved bit 43");
				basisu::basis_free_data(pData);
			}
			const uint64_t params = bu_new_comp_params();
			const uint64_t ofs = bu_alloc((uint64_t)e.m_img.get_total_pixels() * 4);
			memcpy((void*)(uintptr_t)ofs, e.m_img.get_ptr(), (size_t)e.m_img.get_total_pixels() * 4);
			bu_comp_params_set_image_rgba32(params, 0, ofs, e.m_img.get_width(), e.m_img.get_height(), e.m_img.get_width() * 4);
			if (bu_compress_texture(params, (uint32_t)basis_tex_format::cXUBC7, 75, 2, (uint64_t)BU_COMP_FLAGS_KTX2_OUTPUT | (1ULL << 43), 0.0f))
				case_fail("bu_compress_texture() accepted reserved bit 43");
			else if (bu_comp_params_get_error(params) != BU_COMP_ERROR_FAILED_INVALID_PARAMETERS)
				case_fail("bu_compress_texture() with bit 43: error %u, expected BU_COMP_ERROR_FAILED_INVALID_PARAMETERS", bu_comp_params_get_error(params));
			bu_free(ofs);
			bu_delete_comp_params(params);
		}
		case_end();
	}

	static void pack_exact_cases()
	{
		const std::vector<exact_image> imgs = exact_images(true);
		basisu::job_pool jp(4);
		for (const exact_enc& enc : s_pack_encs)
		{
			if ((enc.m_full_only) && (!g_opts.full()))
				continue;
			uint64_t off_bad_total = 0, texels_total = 0;
			for (const exact_image& e : imgs)
			{
				const bool alpha_img = (e.m_name == "bicycle_alpha");
				if ((enc.m_bc7e_level == 6) && (e.m_img.get_total_pixels() > 64 * 64 * 3))
					continue;
				if ((e.m_img.get_total_pixels() > 256 * 256) && (enc.m_bc7e_level != -1) && (enc.m_bc7e_level != 2))
					continue;
				if (!case_begin("bc7/pack_exact/%s/%s", enc.m_pName, e.m_name.c_str()))
					continue;
				// The basisu -dds / basisu_pack prep: a XUBC7 basis_compressor that only prepares the source slices (with mips if asked).
				basisu::basis_compressor_params p;
				p.set_format_mode(basis_tex_format::cXUBC7);
				p.m_source_images.push_back(e.m_img);
				p.set_srgb_options(true);
				p.m_mip_gen = e.m_mips;
				p.m_create_ktx2_file = true;
				p.m_write_output_basis_or_ktx2_files = false;
				p.m_status_output = false;
				p.m_multithreading = true;
				p.m_pJob_pool = &jp;
				basisu::basis_compressor comp;
				if ((!comp.init(p)) || (comp.process_source_images() != basisu::basis_compressor::cECSuccess))
				{
					case_fail("process_source_images() failed");
					case_end();
					continue;
				}
				double alpha_psnr[2] = { 0.0, 0.0 };
				uint64_t non_opaque_dec[2] = { 0, 0 };
				for (uint32_t on = 0; on < 2; on++)
				{
					basisu::dds_export_params dp(basisu::cDDSFmtBC7), def(basisu::cDDSFmtBC7);
					dp.m_bc7_encoder = def.m_bc7_encoder = (enc.m_bc7e_level < 0) ? basisu::cDDSBC7Encoder_BC7F : basisu::cDDSBC7Encoder_BC7E_Scalar;
					if (enc.m_bc7e_level >= 0)
						dp.m_bc7e_scalar_level = def.m_bc7e_scalar_level = enc.m_bc7e_level;
					else
						dp.m_bc7f_level = def.m_bc7f_level = enc.m_bc7f_level; // every level's preset has cPackBC7FlagPBitOptMode6 (the 254 case)
					dp.m_bc7_exact_opaque_alpha = (on != 0);
					std::string err;
					basisu::uint8_vec dds, dds_def;
					basisu::packed_texture tex;
					if ((!basisu::build_dds(dds, comp, dp, err)) || (!basisu::pack_texture(tex, comp, dp, err)) || (!basisu::build_dds(dds_def, comp, def, err)))
					{
						case_fail("%s: build_dds()/pack_texture() failed: %s", on ? "on" : "off", err.c_str());
						break;
					}
					if ((!on) && (dds != dds_def))
						case_fail("m_bc7_exact_opaque_alpha = false changed build_dds()'s output");
					// build_dds() writes pack_texture()'s payloads after the header, in subresource order.
					size_t total = 0;
					for (const auto& sr : tex.m_subresources)
						total += sr.size();
					if (dds.size() < total)
						case_fail("build_dds()'s output is smaller than pack_texture()'s payloads");
					else
					{
						size_t pos = dds.size() - total;
						for (const auto& sr : tex.m_subresources)
						{
							if (memcmp(dds.data() + pos, sr.data(), sr.size()) != 0)
							{
								case_fail("build_dds()'s payload != pack_texture()'s");
								break;
							}
							pos += sr.size();
						}
					}
					if (tex.m_levels != exact_num_levels(e))
						case_fail("%u levels, expected %u", tex.m_levels, exact_num_levels(e));
					uint64_t bad = 0, a254 = 0, texels = 0;
					for (uint32_t level = 0; level < tex.m_levels; level++)
						if (!exact_count_bad(tex.m_subresources[tex.get_index(0, 0, level)].data(), tex.get_level_width(level), tex.get_level_height(level),
							(alpha_img && !level) ? &e.m_img : nullptr, bad, a254, texels,
							(alpha_img && !level) ? &alpha_psnr[on] : nullptr, (alpha_img && !level) ? &non_opaque_dec[on] : nullptr))
							case_fail("level %u: an invalid BC7 block", level);
					vlog("  %s: %llu texels, %llu with alpha != 255 (%llu are 254)\n", on ? "on" : "off", (unsigned long long)texels, (unsigned long long)bad, (unsigned long long)a254);
					if (on && bad)
						case_fail("%llu of %llu texels decode alpha != 255 with m_bc7_exact_opaque_alpha", (unsigned long long)bad, (unsigned long long)texels);
					if (on && alpha_img)
					{
						vlog("  alpha sanity: on PSNR %.2f dB (%llu non-opaque texels), off PSNR %.2f dB (%llu non-opaque texels)\n",
							alpha_psnr[1], (unsigned long long)non_opaque_dec[1], alpha_psnr[0], (unsigned long long)non_opaque_dec[0]);
						if ((!non_opaque_dec[1]) || (!std::isfinite(alpha_psnr[1])) || (!(alpha_psnr[1] >= 20.0)) || (!(alpha_psnr[1] >= alpha_psnr[0] - 3.0)))
							case_fail("alpha image sanity failed: on alpha PSNR %.2f dB (off %.2f dB), %llu non-opaque decoded texels",
								alpha_psnr[1], alpha_psnr[0], (unsigned long long)non_opaque_dec[1]);
					}
					if ((!on) && (!alpha_img))
					{
						off_bad_total += bad;
						texels_total += texels;
					}
				}
				case_end();
			}
			if (case_begin("bc7/pack_exact_active/%s", enc.m_pName))
			{
				if (texels_total < 1000)
					case_skip("too few bc7/pack_exact texels ran (a filter)");
				else if (!off_bad_total)
					case_fail("no bc7/pack_exact texel decodes alpha != 255 without the option (%llu texels): the cases prove nothing", (unsigned long long)texels_total);
				vlog("  %llu of %llu texels with alpha != 255 without the option\n", (unsigned long long)off_bad_total, (unsigned long long)texels_total);
				case_end();
			}
		}
	}

#endif // BASISD_SUPPORT_XUASTC

#if BASISD_SUPPORT_XUASTC
	// ---- bc7/uastc_exact: explicit UASTC LDR 4x4 (.ktx2 and .basis) container and block-level Mode 6 / Mode 7->3 verification
	// for cDecodeFlagsBC7ExactOpaqueAlpha.
	static void uastc_exact_cases()
	{
		if (case_begin("bc7/uastc_exact/containers"))
		{
			basisu::image img_opaque = exact_make_image(64, 64, 1);
			basisu::image img_mixed = exact_make_image(64, 64, 2);
			for (uint32_t y = 32; y < 64; y++)
				for (uint32_t x = 0; x < 64; x++)
					img_mixed(x, y).a = (uint8_t)(((x * 7u + y * 13u) % 250u) + 1u);

			struct uastc_src { const char* m_pName; const basisu::image* m_pImg; bool m_has_alpha; };
			const uastc_src srcs[] = { { "opaque", &img_opaque, false }, { "mixed", &img_mixed, true } };
			static const transcoder_texture_format s_others[] = { transcoder_texture_format::cTFBC1_RGB, transcoder_texture_format::cTFBC3_RGBA,
				transcoder_texture_format::cTFETC2_RGBA, transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, transcoder_texture_format::cTFRGBA32 };

			basisu::job_pool enc_jp(4);
			uint64_t total_opaque_texels = 0, total_off_bad = 0, total_non_opaque_blocks = 0;
			for (const uastc_src& s : srcs)
			{
				for (uint32_t cont = 0; cont < 2; cont++)
				{
					const bool is_ktx2 = (cont == 0);
					basisu::basis_compressor_params params;
					params.set_format_mode_and_quality_effort(basis_tex_format::cUASTC_LDR_4x4, -1, 2);
					params.set_srgb_options(false);
					params.m_status_output = false;
					params.m_create_ktx2_file = is_ktx2;
					params.m_write_output_basis_or_ktx2_files = false;
					params.m_multithreading = true;
					params.m_pJob_pool = &enc_jp;
					params.m_source_images.push_back(*s.m_pImg);
					basisu::basis_compressor comp;
					if ((!comp.init(params)) || (comp.process() != basisu::basis_compressor::cECSuccess))
					{
						case_fail("%s.%s: UASTC LDR 4x4 encode failed", s.m_pName, is_ktx2 ? "ktx2" : "basis");
						continue;
					}
					input in;
					in.m_name = std::string("uastc_") + s.m_pName + (is_ktx2 ? ".ktx2" : ".basis");
					in.m_kind = is_ktx2 ? container::cKTX2 : container::cBasis;
					in.m_fmt = basis_tex_format::cUASTC_LDR_4x4;
					in.m_data = is_ktx2 ? comp.get_output_ktx2_file() : comp.get_output_basis_file();

					opened o(in);
					uint32_t w = 0, h = 0;
					if ((!o.ok()) || (!o.apis().size()) || (!o.dims(0, 0, 0, w, h)) || (w != 64) || (h != 64))
					{
						case_fail("%s: failed to open encoded UASTC file", in.m_name.c_str());
						continue;
					}
					auto xc = [&](transcoder_texture_format fmt, uint32_t flags, bytes& out)
					{
						xcode x;
						x.m_fmt = fmt;
						x.m_flags = flags;
						if (!run(o, o.apis()[0], x, out_units(fmt, w, h), out))
						{
							case_fail("%s: %s transcode (flags %u) failed", in.m_name.c_str(), fmt_name(fmt), flags);
							return false;
						}
						return true;
					};
					bytes rgba, b_off, b_on, b_hq_on;
					if ((!xc(transcoder_texture_format::cTFRGBA32, 0, rgba)) ||
						(!xc(transcoder_texture_format::cTFBC7_RGBA, 0, b_off)) ||
						(!xc(transcoder_texture_format::cTFBC7_RGBA, cDecodeFlagsBC7ExactOpaqueAlpha, b_on)) ||
						(!xc(transcoder_texture_format::cTFBC7_RGBA, cDecodeFlagsHighQuality | cDecodeFlagsBC7ExactOpaqueAlpha, b_hq_on)))
						continue;
					if (b_on != b_hq_on)
						case_fail("%s: ExactOpaqueAlpha output differs with vs without HighQuality", in.m_name.c_str());

					const uint32_t nbx = w / 4, nby = h / 4;
					uint64_t bad = 0, off_bad = 0, opaque_texels = 0, non_opaque_blks = 0;
					for (uint32_t by = 0; by < nby; by++)
						for (uint32_t bx = 0; bx < nbx; bx++)
						{
							bool opaque = true;
							for (uint32_t i = 0; (i < 16) && opaque; i++)
								opaque = (rgba[((size_t)(by * 4 + (i >> 2)) * w + bx * 4 + (i & 3)) * 4 + 3] == 255);
							const size_t ofs = ((size_t)by * nbx + bx) * 16;
							color_rgba d_on[16], d_off[16];
							if ((!bc7u::unpack_bc7(&b_on[ofs], d_on)) || (!bc7u::unpack_bc7(&b_off[ofs], d_off)))
							{
								case_fail("%s: block %u,%u invalid BC7", in.m_name.c_str(), bx, by);
								continue;
							}
							if (opaque)
							{
								for (uint32_t i = 0; i < 16; i++)
								{
									bad += (d_on[i].a != 255);
									off_bad += (d_off[i].a != 255);
								}
								opaque_texels += 16;
							}
							else
							{
								non_opaque_blks++;
								if (memcmp(&b_on[ofs], &b_off[ofs], 16) != 0)
									case_fail("%s: non-opaque block %u,%u changed by cDecodeFlagsBC7ExactOpaqueAlpha", in.m_name.c_str(), bx, by);
							}
						}
					vlog("  %s: %llu opaque texels (%llu alpha!=255 off, %llu on), %llu non-opaque blocks unchanged\n",
						in.m_name.c_str(), (unsigned long long)opaque_texels, (unsigned long long)off_bad, (unsigned long long)bad,
						(unsigned long long)non_opaque_blks);
					if (bad)
						case_fail("%s: %llu of %llu opaque texels decode alpha != 255 with cDecodeFlagsBC7ExactOpaqueAlpha",
							in.m_name.c_str(), (unsigned long long)bad, (unsigned long long)opaque_texels);
					if ((s.m_has_alpha) && (!non_opaque_blks))
						case_fail("%s: expected non-opaque blocks", in.m_name.c_str());
					total_opaque_texels += opaque_texels;
					total_off_bad += off_bad;
					total_non_opaque_blocks += non_opaque_blks;

					for (transcoder_texture_format fmt : s_others)
						for (uint32_t base : { 0u, (uint32_t)cDecodeFlagsHighQuality })
						{
							if (!basis_is_format_supported(fmt, in.m_fmt))
								continue;
							bytes a, b;
							if ((xc(fmt, base, a)) && (xc(fmt, base | cDecodeFlagsBC7ExactOpaqueAlpha, b)) && (a != b))
								case_fail("%s: %s (flags %u) changed by cDecodeFlagsBC7ExactOpaqueAlpha", in.m_name.c_str(), fmt_name(fmt), base);
						}
				}
			}
			if ((total_opaque_texels < 4096) || (!total_off_bad) || (!total_non_opaque_blocks))
				case_fail("uastc_exact/containers coverage check failed (opaque=%llu, off_bad=%llu, non_opaque=%llu)",
					(unsigned long long)total_opaque_texels, (unsigned long long)total_off_bad, (unsigned long long)total_non_opaque_blocks);
			case_end();
		}

		if (case_begin("bc7/uastc_exact/modes"))
		{
			auto range_vals = [](uint32_t range) -> uint32_t
			{
				if (range == 8) return 16u;
				if (range == 19) return 192u;
				return 256u;
			};
			auto find_ep_255 = [](uint32_t range, uint32_t n) -> uint8_t
			{
				for (uint32_t v = 0; v < n; v++)
					if (g_astc_unquant[range][v].m_unquant == 255)
						return (uint8_t)v;
				return 0;
			};
			auto find_ep_lt255 = [](uint32_t range, uint32_t n, uint32_t start) -> uint8_t
			{
				for (uint32_t j = 0; j < n; j++)
				{
					const uint32_t v = (start + j) % n;
					if (g_astc_unquant[range][v].m_unquant < 255)
						return (uint8_t)v;
				}
				return 0;
			};
			auto run_blk = [&](const unpacked_uastc_block& blk, bool exact, uint8_t bc7[16], uint32_t& out_mode, color_rgba dec[16]) -> bool
			{
				bc7_optimization_results res;
				if (!transcode_uastc_to_bc7(blk, res, exact))
					return false;
				out_mode = res.m_mode;
				encode_bc7_block(bc7, &res);
				return bc7u::unpack_bc7(bc7, dec);
			};

			uint32_t seed = 0x55415354u;
			// BC7 Mode 6 paths: UASTC modes 0 (RGB), 5 (RGB), 12 (RGBA), 15 (LA)
			const uint32_t m6_modes[] = { 0u, 5u, 12u, 15u };
			for (uint32_t mode : m6_modes)
			{
				const uint32_t range = g_uastc_mode_endpoint_ranges[mode];
				const uint32_t nvals = range_vals(range);
				const uint8_t ep255 = find_ep_255(range, nvals);
				const uint32_t max_w = (mode == 0 || mode == 15) ? 15u : 7u;
				uint64_t off_bad = 0;
				for (uint32_t k = 0; k < 64; k++)
				{
					unpacked_uastc_block blk;
					memset(&blk, 0, sizeof(blk));
					blk.m_mode = mode;
					if (mode == 15)
					{
						blk.m_astc.m_endpoints[0] = (uint8_t)(bc7_rand(seed) % nvals);
						blk.m_astc.m_endpoints[1] = (uint8_t)(bc7_rand(seed) % nvals);
						blk.m_astc.m_endpoints[2] = ep255;
						blk.m_astc.m_endpoints[3] = ep255;
					}
					else
					{
						for (uint32_t e = 0; e < 6; e++)
							blk.m_astc.m_endpoints[e] = (uint8_t)(bc7_rand(seed) % nvals);
						if (mode == 12)
						{
							blk.m_astc.m_endpoints[6] = ep255;
							blk.m_astc.m_endpoints[7] = ep255;
						}
					}
					for (uint32_t i = 0; i < 16; i++)
						blk.m_astc.m_weights[i] = (uint8_t)(bc7_rand(seed) % (max_w + 1));

					color32 ref_px[16];
					if (!unpack_uastc(blk, ref_px, false))
					{
						case_fail("UASTC mode %u k=%u: unpack_uastc failed", mode, k);
						break;
					}
					for (uint32_t i = 0; i < 16; i++)
						if (ref_px[i].a != 255)
							case_fail("UASTC mode %u k=%u: constructed opaque block unpacked alpha=%u", mode, k, ref_px[i].a);

					uint8_t bc7_off[16], bc7_on[16];
					uint32_t mode_off = 99, mode_on = 99;
					color_rgba dec_off[16], dec_on[16];
					if ((!run_blk(blk, false, bc7_off, mode_off, dec_off)) || (!run_blk(blk, true, bc7_on, mode_on, dec_on)))
					{
						case_fail("UASTC mode %u k=%u: transcode_uastc_to_bc7 failed", mode, k);
						break;
					}
					if ((mode_off != 6) || (mode_on != 6) || ((bc7_on[0] & 0x7Fu) != 0x40u))
						case_fail("UASTC mode %u k=%u: expected BC7 mode 6 (got off=%u on=%u byte0=0x%02x)", mode, k, mode_off, mode_on, bc7_on[0]);
					for (uint32_t i = 0; i < 16; i++)
					{
						off_bad += (dec_off[i].a != 255);
						if (dec_on[i].a != 255)
							case_fail("UASTC mode %u k=%u texel %u: exact opaque alpha decoded %u != 255", mode, k, i, dec_on[i].a);
					}
				}
				vlog("  UASTC mode %u -> BC7 mode 6: %llu/1024 opaque texels had alpha != 255 without flag, 0 with flag\n", mode, (unsigned long long)off_bad);
				if (!off_bad)
					case_fail("UASTC mode %u: 0 alpha!=255 texels without flag (proves nothing)", mode);

				// Non-opaque blocks on alpha-capable modes (12, 15) must remain byte-identical.
				if ((mode == 12) || (mode == 15))
				{
					for (uint32_t k = 0; k < 8; k++)
					{
						unpacked_uastc_block blk;
						memset(&blk, 0, sizeof(blk));
						blk.m_mode = mode;
						const uint8_t ep_lo = find_ep_lt255(range, nvals, bc7_rand(seed));
						if (mode == 15)
						{
							blk.m_astc.m_endpoints[0] = (uint8_t)(bc7_rand(seed) % nvals);
							blk.m_astc.m_endpoints[1] = (uint8_t)(bc7_rand(seed) % nvals);
							blk.m_astc.m_endpoints[2] = ep_lo;
							blk.m_astc.m_endpoints[3] = ep255;
						}
						else
						{
							for (uint32_t e = 0; e < 6; e++)
								blk.m_astc.m_endpoints[e] = (uint8_t)(bc7_rand(seed) % nvals);
							blk.m_astc.m_endpoints[6] = ep_lo;
							blk.m_astc.m_endpoints[7] = ep255;
						}
						for (uint32_t i = 0; i < 16; i++)
							blk.m_astc.m_weights[i] = (i == 0) ? 0u : (uint8_t)(bc7_rand(seed) % (max_w + 1));
						color32 ref_px[16];
						if ((!unpack_uastc(blk, ref_px, false)) || (ref_px[0].a == 255))
						{
							case_fail("UASTC mode %u non-opaque k=%u: expected non-opaque texel 0", mode, k);
							break;
						}
						uint8_t bc7_off[16], bc7_on[16];
						uint32_t mode_off = 99, mode_on = 99;
						color_rgba dec_off[16], dec_on[16];
						if ((!run_blk(blk, false, bc7_off, mode_off, dec_off)) || (!run_blk(blk, true, bc7_on, mode_on, dec_on)))
						{
							case_fail("UASTC mode %u non-opaque k=%u: transcode failed", mode, k);
							break;
						}
						if (memcmp(bc7_off, bc7_on, 16) != 0)
							case_fail("UASTC mode %u non-opaque k=%u: exact_opaque_alpha modified non-opaque block", mode, k);
					}
				}
			}

			// BC7 Mode 7 -> Mode 3 paths: UASTC 2-subset modes 9 (RGBA) and 16 (LA)
			const uint32_t m7_modes[] = { 9u, 16u };
			for (uint32_t mode : m7_modes)
			{
				const uint32_t range = g_uastc_mode_endpoint_ranges[mode];
				const uint32_t nvals = range_vals(range);
				const uint8_t ep255 = find_ep_255(range, nvals);
				const uint8_t ep_mid = find_ep_lt255(range, nvals, nvals / 2);
				uint64_t off_bad = 0;
				for (uint32_t k = 0; k < 64; k++)
				{
					const bool partial_ep = (k >= 32);
					unpacked_uastc_block blk;
					memset(&blk, 0, sizeof(blk));
					blk.m_mode = mode;
					blk.m_common_pattern = k % 30u;
					blk.m_astc.m_subsets = 2;
					blk.m_astc.m_partition_seed = g_astc_bc7_common_partitions2[blk.m_common_pattern].m_astc;
					if (mode == 16)
					{
						for (uint32_t s = 0; s < 2; s++)
						{
							blk.m_astc.m_endpoints[s * 4 + 0] = (uint8_t)(bc7_rand(seed) % nvals);
							blk.m_astc.m_endpoints[s * 4 + 1] = (uint8_t)(bc7_rand(seed) % nvals);
							blk.m_astc.m_endpoints[s * 4 + 2] = (partial_ep && s == 1) ? ep_mid : ep255;
							blk.m_astc.m_endpoints[s * 4 + 3] = ep255;
						}
					}
					else
					{
						for (uint32_t s = 0; s < 2; s++)
						{
							for (uint32_t e = 0; e < 6; e++)
								blk.m_astc.m_endpoints[s * 8 + e] = (uint8_t)(bc7_rand(seed) % nvals);
							blk.m_astc.m_endpoints[s * 8 + 6] = (partial_ep && s == 1) ? ep_mid : ep255;
							blk.m_astc.m_endpoints[s * 8 + 7] = ep255;
						}
					}
					for (uint32_t i = 0; i < 16; i++)
						blk.m_astc.m_weights[i] = partial_ep ? 3u : (uint8_t)(bc7_rand(seed) & 3u);

					color32 ref_px[16];
					if (!unpack_uastc(blk, ref_px, false))
					{
						case_fail("UASTC mode %u k=%u: unpack_uastc failed", mode, k);
						break;
					}
					for (uint32_t i = 0; i < 16; i++)
						if (ref_px[i].a != 255)
							case_fail("UASTC mode %u k=%u: constructed opaque block unpacked alpha=%u", mode, k, ref_px[i].a);

					uint8_t bc7_off[16], bc7_on[16];
					uint32_t mode_off = 99, mode_on = 99;
					color_rgba dec_off[16], dec_on[16];
					if ((!run_blk(blk, false, bc7_off, mode_off, dec_off)) || (!run_blk(blk, true, bc7_on, mode_on, dec_on)))
					{
						case_fail("UASTC mode %u k=%u: transcode_uastc_to_bc7 failed", mode, k);
						break;
					}
					if ((mode_off != 7) || ((bc7_off[0] & 0xFFu) != 0x80u))
						case_fail("UASTC mode %u k=%u: expected BC7 mode 7 when exact=false (got mode=%u byte0=0x%02x)", mode, k, mode_off, bc7_off[0]);
					if ((mode_on != 3) || ((bc7_on[0] & 0x0Fu) != 0x08u))
						case_fail("UASTC mode %u k=%u: expected BC7 mode 3 when exact=true (got mode=%u byte0=0x%02x)", mode, k, mode_on, bc7_on[0]);
					for (uint32_t i = 0; i < 16; i++)
					{
						off_bad += (dec_off[i].a != 255);
						if (dec_on[i].a != 255)
							case_fail("UASTC mode %u k=%u texel %u: exact opaque alpha decoded %u != 255", mode, k, i, dec_on[i].a);
					}
				}
				vlog("  UASTC mode %u -> BC7 mode 7->3: %llu/1024 opaque texels had alpha != 255 without flag, 0 with flag\n", mode, (unsigned long long)off_bad);
				if (!off_bad)
					case_fail("UASTC mode %u: 0 alpha!=255 texels without flag (proves nothing)", mode);

				// Non-opaque Mode 9 / 16 blocks must stay BC7 Mode 7 and remain byte-identical.
				for (uint32_t k = 0; k < 16; k++)
				{
					unpacked_uastc_block blk;
					memset(&blk, 0, sizeof(blk));
					blk.m_mode = mode;
					blk.m_common_pattern = k % 30u;
					blk.m_astc.m_subsets = 2;
					blk.m_astc.m_partition_seed = g_astc_bc7_common_partitions2[blk.m_common_pattern].m_astc;
					const uint8_t ep_lo0 = find_ep_lt255(range, nvals, bc7_rand(seed));
					const uint8_t ep_lo1 = find_ep_lt255(range, nvals, bc7_rand(seed));
					if (mode == 16)
					{
						for (uint32_t s = 0; s < 2; s++)
						{
							blk.m_astc.m_endpoints[s * 4 + 0] = (uint8_t)(bc7_rand(seed) % nvals);
							blk.m_astc.m_endpoints[s * 4 + 1] = (uint8_t)(bc7_rand(seed) % nvals);
							blk.m_astc.m_endpoints[s * 4 + 2] = (s == 0) ? ep_lo0 : ep_lo1;
							blk.m_astc.m_endpoints[s * 4 + 3] = ep255;
						}
					}
					else
					{
						for (uint32_t s = 0; s < 2; s++)
						{
							for (uint32_t e = 0; e < 6; e++)
								blk.m_astc.m_endpoints[s * 8 + e] = (uint8_t)(bc7_rand(seed) % nvals);
							blk.m_astc.m_endpoints[s * 8 + 6] = (s == 0) ? ep_lo0 : ep_lo1;
							blk.m_astc.m_endpoints[s * 8 + 7] = ep255;
						}
					}
					for (uint32_t i = 0; i < 16; i++)
						blk.m_astc.m_weights[i] = 0u;
					color32 ref_px[16];
					if ((!unpack_uastc(blk, ref_px, false)) || (ref_px[0].a == 255))
					{
						case_fail("UASTC mode %u non-opaque k=%u: expected non-opaque texel 0", mode, k);
						break;
					}
					uint8_t bc7_off[16], bc7_on[16];
					uint32_t mode_off = 99, mode_on = 99;
					color_rgba dec_off[16], dec_on[16];
					if ((!run_blk(blk, false, bc7_off, mode_off, dec_off)) || (!run_blk(blk, true, bc7_on, mode_on, dec_on)))
					{
						case_fail("UASTC mode %u non-opaque k=%u: transcode failed", mode, k);
						break;
					}
					if ((mode_on != 7) || (memcmp(bc7_off, bc7_on, 16) != 0))
						case_fail("UASTC mode %u non-opaque k=%u: exact_opaque_alpha modified non-opaque block (mode=%u)", mode, k, mode_on);
				}
			}
			case_end();
		}
	}

	// ---- bc7/noalpha_lie: an XUASTC LDR file that lies about having no alpha (see the file header).
	struct noalpha_lie_recipe
	{
		const char* m_pName;
		basis_tex_format m_fmt;
		uint32_t m_w, m_h;
		bool m_full_only;
	};

	// Every level must have more than 64 blocks: smaller levels are always coded full arith (the encoder's DISABLE_FASTER_FORMAT_TOTAL_BLOCKS_THRESH).
	// An RGBA noise image (every texel random, alpha too: no solid blocks, so has_alpha only changes how solid blocks would parse), encoded to
	// XUASTC LDR full Zstd without stripes (syntax 2: the level header is the first bits of raw_bits), then the level header's has_alpha bit and the
	// DFD's alpha channel id cleared. The file stays well formed apart from the lie (KTX2 and XUASTC have no checksums). Returns false on any surprise.
	static bool noalpha_lie_make(const noalpha_lie_recipe& r, basisu::job_pool& jp, bytes& ktx2)
	{
		basisu::image img(r.m_w, r.m_h);
		uint32_t s = 0x6E6F6131u ^ (r.m_w * 0x9E3779B9u) ^ (r.m_h * 0x85EBCA6Bu);
		for (uint32_t y = 0; y < r.m_h; y++)
			for (uint32_t x = 0; x < r.m_w; x++)
			{
				const uint32_t v = bc7_rand(s);
				img(x, y).set(v & 255, (v >> 8) & 255, (v >> 16) & 255, (v >> 24) & 255);
			}

		basisu::basis_compressor_params params;
		params.set_format_mode_and_quality_effort(r.m_fmt, -1, 2);
		params.set_srgb_options(false);
		params.m_status_output = false;
		params.m_create_ktx2_file = true;
		params.m_write_output_basis_or_ktx2_files = false;
		params.m_xuastc_ldr_syntax = (int)astc_ldr_t::xuastc_ldr_syntax::cFullZStd;
		params.m_xuastc_ldr_max_stripes = 0;
		params.m_multithreading = true;
		params.m_pJob_pool = &jp;
		params.m_source_images.push_back(img);
		basisu::basis_compressor comp;
		if ((!comp.init(params)) || (comp.process() != basisu::basis_compressor::cECSuccess))
			return false;
		ktx2 = comp.get_output_ktx2_file();
		if (ktx2.size() < 80 + 24)
			return false;

		auto rd32 = [&](size_t o) { return (uint32_t)ktx2[o] | ((uint32_t)ktx2[o + 1] << 8) | ((uint32_t)ktx2[o + 2] << 16) | ((uint32_t)ktx2[o + 3] << 24); };
		// One level, one image: level 0's byteOffset (u64 at 80; the file is small, so the high half is 0).
		if ((rd32(40) != 1) || (rd32(84) != 0))
			return false;
		const size_t lvl = rd32(80), lvl_len = rd32(88);
		// Syntax 2: 1 byte + 19 + 1 u32 lengths + m_unused = 85 bytes, then raw_bits: marker (5 bits, = 1), block size index (4), sRGB (1),
		// width (16), height (16), has_alpha (1), LSB first.
		if ((lvl_len < 85 + 8) || (lvl + lvl_len > ktx2.size()) || (ktx2[lvl] != 2))
			return false;
		uint64_t bits = 0;
		for (uint32_t i = 0; i < 8; i++)
			bits |= (uint64_t)ktx2[lvl + 85 + i] << (8 * i);
		if (((bits & 31) != 1) || (((bits >> 10) & 0xFFFF) != r.m_w) || (((bits >> 26) & 0xFFFF) != r.m_h) || (!((bits >> 42) & 1)))
			return false;
		ktx2[lvl + 85 + 5] &= (uint8_t)0xFB; // clear bit 42 (bit 2 of this byte)
		// The DFD's one sample's channel id (3 = RGBA -> 0 = RGB, as an opaque encode writes it): dfdByteOffset + 4 (total size) + 24 (block header
		// and fields) + 3.
		const size_t dfd = rd32(48);
		if ((dfd + 32 > ktx2.size()) || (ktx2[dfd + 31] != 3))
			return false;
		ktx2[dfd + 31] = 0;
		return true;
	}

	static void noalpha_lie_cases()
	{
		static const noalpha_lie_recipe s_recipes[] =
		{
			{ "4x4_61x37", basis_tex_format::cXUASTC_LDR_4x4, 61, 37, false },		// 4x4 direct per-block path
			{ "6x6_61x37", basis_tex_format::cXUASTC_LDR_6x6, 61, 37, false },		// row-buffered path, 6x6 direct BC7 paths
			{ "8x6_96x64", basis_tex_format::cXUASTC_LDR_8x6, 96, 64, false },		// 8x6 direct BC7 paths
			{ "12x12_128x112", basis_tex_format::cXUASTC_LDR_12x12, 128, 112, false },	// 12x12 direct BC7 paths
			{ "6x6_200x200", basis_tex_format::cXUASTC_LDR_6x6, 200, 200, false },	// big enough for the banded (job pool) 4x4 encode
			{ "8x8_96x96", basis_tex_format::cXUASTC_LDR_8x8, 96, 96, true },
			{ "10x8_100x72", basis_tex_format::cXUASTC_LDR_10x8, 100, 72, true },
		};
		static const uint32_t s_flags[] = { 0, cDecodeFlagsHighQuality, cDecodeFlagXUASTCLDRDisableFastBC7Transcoding,
			cDecodeFlagsHighQuality | cDecodeFlagXUASTCLDRDisableFastBC7Transcoding, cDecodeFlagsForceDeblockFiltering,
			cDecodeFlagsForceDeblockFiltering | cDecodeFlagsHighQuality, cDecodeFlagsForceDeblockFiltering | cDecodeFlagXUASTCLDRDisableFastBC7Transcoding,
			cDecodeFlagsNoDeblockFiltering, cDecodeFlagsNoDeblockFiltering | cDecodeFlagsHighQuality,
			cDecodeFlagsNoDeblockFiltering | cDecodeFlagXUASTCLDRDisableFastBC7Transcoding,
			cDecodeFlagsBC7ExactOpaqueAlpha,
			cDecodeFlagsBC7ExactOpaqueAlpha | cDecodeFlagsHighQuality, cDecodeFlagsBC7ExactOpaqueAlpha | cDecodeFlagXUASTCLDRDisableFastBC7Transcoding };

		basisu::job_pool enc_jp(4), jp4(4);
		counting_pool pool4(jp4);
		for (const noalpha_lie_recipe& r : s_recipes)
		{
			if ((r.m_full_only) && (!g_opts.full()))
				continue;
			if (!case_begin("bc7/noalpha_lie/%s", r.m_pName))
				continue;
			input in;
			in.m_name = std::string("noalpha_lie_") + r.m_pName + ".ktx2";
			in.m_kind = container::cKTX2;
			in.m_fmt = r.m_fmt;
			if (!noalpha_lie_make(r, enc_jp, in.m_data))
			{
				case_fail("can't make the crafted file (encode failed, or not the expected unstriped full Zstd layout)");
				case_end();
				continue;
			}
			opened o(in);
			uint32_t w = 0, h = 0;
			if ((!o.ok()) || (!o.apis().size()) || (!o.dims(0, 0, 0, w, h)) || (w != r.m_w) || (h != r.m_h))
			{
				case_fail("the crafted file doesn't open");
				case_end();
				continue;
			}
			xcode x;
			x.m_fmt = transcoder_texture_format::cTFRGBA32;
			bytes rgba;
			uint64_t rgba_non_opaque = 0;
			if (!run(o, o.apis()[0], x, out_units(x.m_fmt, w, h), rgba))
				case_fail("the RGBA32 transcode failed");
			for (size_t i = 3; i < rgba.size(); i += 4)
				rgba_non_opaque += (rgba[i] != 255);
			if (!rgba_non_opaque)
				case_fail("the crafted file decodes opaque (proves nothing)");

			const uint32_t nbx = (w + 3) / 4, nby = (h + 3) / 4;
			for (uint32_t flags : s_flags)
			{
				x.m_fmt = transcoder_texture_format::cTFBC7_RGBA;
				x.m_flags = flags;
				bytes serial, threaded;
				if (!run(o, o.apis()[0], x, out_units(x.m_fmt, w, h), serial))
				{
					case_fail("flags %u: the BC7 transcode failed", flags);
					continue;
				}
				// Every block through bc7f's pixel encoders: HQ, flag 1024, or ExactOpaqueAlpha (no direct BC7 paths), or deblocking (the direct paths need no deblocking).
				const bool all_bc7f = (flags & (cDecodeFlagsHighQuality | cDecodeFlagXUASTCLDRDisableFastBC7Transcoding | cDecodeFlagsBC7ExactOpaqueAlpha | cDecodeFlagsForceDeblockFiltering)) != 0;
				{
					basisu::transcoder_job_pool_scope scope(&pool4);
					x.m_flags = flags | cDecodeFlagsAllowJobPool;
					const uint64_t before = pool4.m_tasks;
					if ((!run(o, o.apis()[0], x, out_units(x.m_fmt, w, h), threaded, 0x5A)) || (!same(serial, threaded)))
						case_fail("flags %u: the job pool BC7 transcode failed or differs from the serial one", flags);
					const uint64_t tasks = pool4.m_tasks - before;
					vlog("  flags %u: %llu job pool tasks\n", flags, (unsigned long long)tasks);
					const uint32_t sbx = (w + basis_tex_format_get_block_width(r.m_fmt) - 1) / basis_tex_format_get_block_width(r.m_fmt);
					const uint32_t sby = (h + basis_tex_format_get_block_height(r.m_fmt) - 1) / basis_tex_format_get_block_height(r.m_fmt);
					// Unstriped 6x6 uses the banded full-image decode/deblock/encode path (job pool) when deblocking is active.
					if ((flags & cDecodeFlagsForceDeblockFiltering) && (nbx * nby >= 2048) && (((uint64_t)sbx * sby) > (uint64_t)BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS) && (!tasks))
						case_fail("flags %u: banded 4x4 encode queued 0 job pool tasks (expected > 0)", flags);
				}
				uint64_t bad = 0, below254 = 0;
				for (uint32_t b = 0; b < nbx * nby; b++)
				{
					color_rgba d[16];
					if (!bc7u::unpack_bc7(&serial[(size_t)b * 16], d))
					{
						case_fail("flags %u block %u: an invalid BC7 block", flags, b);
						break;
					}
					for (uint32_t i = 0; i < 16; i++)
					{
						bad += (d[i].a != 255);
						below254 += (d[i].a < 254);
					}
				}
				// Opaque input: bc7f decodes A = 255, or 254 from a mode 6 p-bit unless cDecodeFlagsBC7ExactOpaqueAlpha (FT-BC7-OPAQUE-ALPHA254-1).
				const bool exact = (flags & cDecodeFlagsBC7ExactOpaqueAlpha) != 0;
				vlog("  flags %u: %llu of %u texels decode alpha != 255, %llu below 254%s\n", flags, (unsigned long long)bad, nbx * nby * 16, (unsigned long long)below254,
					all_bc7f ? "" : " (direct BC7 paths allowed)");
				if ((all_bc7f) && ((below254) || ((exact) && (bad))))
					case_fail("flags %u: %llu BC7 texels decode alpha != 255, %llu below 254 (has_alpha 0: bc7f's RGB encoder must get A = 255)", flags,
						(unsigned long long)bad, (unsigned long long)below254);
			}
			vlog("  RGBA32: %llu of %u texels with alpha != 255\n", (unsigned long long)rgba_non_opaque, w * h);
			case_end();
		}
	}
#endif

	void check_bc7_opaque()
	{
		if (!group_enabled("bc7"))
			return;
#if BASISD_SUPPORT_XUASTC
		flag_off_identity();
		opaque_presets();
		for (const input& in : g_inputs)
			sources(in);
		for (const input& in : g_inputs)
			decode_flag(in);
		// The generated inputs mostly have alpha: also the tracked opaque XUASTC LDR 5x4 files (real content, 512x512), if test_files/ is there.
		const std::string dir = test_files_dir();
		if (dir.size())
			for (const char* pFile : { "lake_xuastc_arith.ktx2", "lake_xuastc_zstd.ktx2" })
			{
				input in;
				in.m_name = pFile;
				in.m_kind = container::cKTX2;
				in.m_fmt = basis_tex_format::cXUASTC_LDR_5x4;
				if (basisu::read_file_to_vec((dir + "/" + pFile).c_str(), in.m_data) && in.m_data.size())
					decode_flag(in);
			}
		// Without the flag some of those opaque texels must decode alpha != 255, or bc7/decode_flag proves nothing.
		if (case_begin("bc7/decode_flag_active"))
		{
			if (g_dflag_texels < 1000)
				case_skip("too few bc7/decode_flag texels ran (a filter)");
			else if (!g_dflag_off_bad)
				case_fail("no bc7/decode_flag texel has alpha != 255 without the flag (%llu opaque texels)", (unsigned long long)g_dflag_texels);
			vlog("  %llu of %llu opaque texels with alpha != 255 without the flag\n", (unsigned long long)g_dflag_off_bad, (unsigned long long)g_dflag_texels);
			case_end();
		}
		// Both bc7/sources presets have cPackBC7FlagPBitOptMode6: without the flag, some source blocks must decode with alpha 254, or those cases prove nothing.
		if (case_begin("bc7/sources_active"))
		{
			if ((g_sources_blocks[0] < 1000) || (g_sources_blocks[1] < 1000))
				case_skip("too few bc7/sources blocks ran (a filter)");
			else
			{
				for (uint32_t hq = 0; hq < 2; hq++)
				{
					vlog("  %s: %llu of %llu blocks with alpha != 255 without the flag\n", hq ? "hq" : "default", (unsigned long long)g_sources_off_bad[hq], (unsigned long long)g_sources_blocks[hq]);
					if (!g_sources_off_bad[hq])
						case_fail("%s: no bc7/sources block has alpha != 255 without the flag", hq ? "hq" : "default");
				}
			}
			case_end();
		}
		// Explicit UASTC LDR 4x4 (.ktx2/.basis) + direct Mode 6 / Mode 7->3 verification for cDecodeFlagsBC7ExactOpaqueAlpha.
		uastc_exact_cases();
		// A has_alpha = 0 XUASTC LDR file whose blocks have alpha (bc7f's RGB encoder must get A = 255).
		noalpha_lie_cases();
		// The encode side: XUBC7 and the BC7 DDS/KTX2 packer (bc7f and bc7e_scalar).
		xubc7_exact_cases();
		xubc7_exact_api_case();
		pack_exact_cases();
#else
		if (case_begin("bc7/flag_off_identity"))
		{
			case_skip("no bc7f in this build (BASISD_SUPPORT_XUASTC=0)");
			case_end();
		}
#endif

		// Regression guard for bc7e_scalar Mode 7 init table + pack_mode7_to_one_color():
		// verifies Mode 7 solid-block encoding across all 256 values (same-channel and mixed RGBA)
		// decodes cleanly as Mode 7, matches returned linear RGBA SSE exactly, and stays within
		// Mode 7's optimal 1-color bound.
		if (case_begin("bc7/mode7_solid_exact"))
		{
			bc7e_scalar::bc7e_compress_block_init();
			bc7e_scalar::bc7e_compress_block_params p;
			bc7e_scalar::bc7e_compress_block_params_init_basic(&p, false);
			bool failed = false;
			for (uint32_t pass = 0; (pass < 2) && !failed; pass++)
			{
				for (uint32_t v = 0; v < 256; v++)
				{
					const uint8_t r = (uint8_t)v;
					const uint8_t g = (pass == 0) ? (uint8_t)v : (uint8_t)((v * 7u + 13u) & 255u);
					const uint8_t b = (pass == 0) ? (uint8_t)v : (uint8_t)((v * 19u + 71u) & 255u);
					const uint8_t a = (pass == 0) ? (uint8_t)v : (uint8_t)((v * 31u + 3u) & 255u);
					// Note: little-endian host assumption (matches bc7e_scalar's packed RGBA uint32_t and uint64_t[2] block layout;
					// would need byte-wise packing / reinterpret_cast<const uint8_t*>(bc7_blk)[0] on a big-endian host).
					const uint32_t px = (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | ((uint32_t)a << 24);
					uint32_t blk_px[16];
					for (uint32_t i = 0; i < 16; i++)
						blk_px[i] = px;

					uint64_t bc7_blk[2] = { 0, 0 };
					const uint64_t ret_err = bc7e_scalar::bc7e_compress_block_single_mode(bc7_blk, blk_px, &p, 7, 0);
					if ((bc7_blk[0] & 0xFFu) != 0x80u)
					{
						case_fail("pass %u v=%u: expected Mode 7 (byte0=0x80), got 0x%02x", pass, v, (unsigned)(bc7_blk[0] & 0xFFu));
						failed = true;
						break;
					}
					basisu::color_rgba dec[16];
					if (!basisu::unpack_block(basisu::texture_format::cBC7, bc7_blk, dec, false))
					{
						case_fail("pass %u v=%u: unpack_block(cBC7) failed", pass, v);
						failed = true;
						break;
					}
					uint64_t actual_sse = 0;
					for (uint32_t i = 0; i < 16; i++)
					{
						const int dr = (int)dec[i].r - (int)r;
						const int dg = (int)dec[i].g - (int)g;
						const int db = (int)dec[i].b - (int)b;
						const int da = (int)dec[i].a - (int)a;
						actual_sse += (uint64_t)(dr * dr + dg * dg + db * db + da * da);
					}
					// In Mode 7 linear with weights={1,1,1,1}, returned error must match decoded RGBA SSE.
					if (ret_err != actual_sse)
					{
						case_fail("pass %u v=%u: returned err=%llu != actual decoded SSE=%llu",
							pass, v, (unsigned long long)ret_err, (unsigned long long)actual_sse);
						failed = true;
						break;
					}
					// Mode 7's optimal 1-color table reaches both uniform (pass 0) and mixed-RGBA (pass 1) test colors
					// within SSE <= 64 (max 32 on pass 1; the pre-fix Mode 7 init carry-over bug hit up to 768 on 69/256 vectors).
					if (actual_sse > 64)
					{
						case_fail("pass %u v=%u: decoded SSE=%llu > 64 (dec=%u,%u,%u,%u)",
							pass, v, (unsigned long long)actual_sse, dec[0].r, dec[0].g, dec[0].b, dec[0].a);
						failed = true;
						break;
					}
				}
			}
			case_end();
		}

		// Bit-exact differential parity test for bc7e_scalar SIMD backends (SSE4.1 / AVX2 / NEON) vs Scalar oracle.
		// Queries backend availability dynamically via bc7e_is_simd_backend_available() and verifies dispatch counters
		// so silent scalar fallback is immediately caught.
		if (case_begin("bc7/bc7e_simd_parity"))
		{
			bc7e_scalar::bc7e_compress_block_init();

			struct simd_state_guard
			{
				bc7e_scalar::bc7e_simd_backend orig_ovr;
				bool orig_use_simd;
				bool orig_cpu_sse41;
				bool orig_cpu_avx2;
				bool orig_disp_en;
				simd_state_guard() :
					orig_ovr(bc7e_scalar::bc7e_get_simd_backend_override()),
					orig_use_simd(basisu::g_use_simd_if_available),
					orig_cpu_sse41(basisu::g_cpu_supports_sse41),
					orig_cpu_avx2(basisu::g_cpu_supports_avx2),
					orig_disp_en(bc7e_scalar::bc7e_get_simd_dispatch_counters_enabled())
				{
					bc7e_scalar::bc7e_set_simd_dispatch_counters_enabled(true);
				}
				~simd_state_guard()
				{
					bc7e_scalar::bc7e_set_simd_backend_override(orig_ovr);
					basisu::g_use_simd_if_available = orig_use_simd;
					basisu::g_cpu_supports_sse41 = orig_cpu_sse41;
					basisu::g_cpu_supports_avx2 = orig_cpu_avx2;
					bc7e_scalar::bc7e_set_simd_dispatch_counters_enabled(orig_disp_en);
				}
			} guard;

			// Deterministic block corpus covering solid, near-flat, smooth gradients, sharp edges, checkerboard,
			// 3-subset patterns, alpha ramps, punch-through alpha, and pseudo-random noise (opaque + alpha).
			const uint32_t NUM_BLOCKS = 64;
			std::vector<uint32_t> blocks_px(NUM_BLOCKS * 16);
			auto pack_px = [](uint8_t r, uint8_t g, uint8_t b, uint8_t a) -> uint32_t {
				uint8_t rgba[4] = { r, g, b, a };
				uint32_t out = 0;
				memcpy(&out, rgba, 4);
				return out;
			};
			uint32_t rng = 0x13579BDFu;
			auto next_u8 = [&rng]() -> uint8_t {
				rng = rng * 1664525u + 1013904223u;
				return (uint8_t)(rng >> 24);
			};
			for (uint32_t b = 0; b < NUM_BLOCKS; b++)
			{
				const bool has_alpha = (b >= NUM_BLOCKS / 2);
				for (uint32_t i = 0; i < 16; i++)
				{
					const uint32_t x = i & 3u, y = i >> 2u;
					uint8_t r = 0, g = 0, bl = 0, a = 255;
					switch (b % 12)
					{
						case 0: r = 137; g = 42; bl = 211; a = has_alpha ? 128 : 255; break; // solid
						case 1: r = (uint8_t)(x * 85); g = (uint8_t)(y * 85); bl = (uint8_t)((x + y) * 42); a = has_alpha ? (uint8_t)(i * 17) : 255; break; // gradient
						case 2: r = ((x ^ y) & 1) ? 250 : 5; g = ((x ^ y) & 1) ? 10 : 240; bl = ((x ^ y) & 1) ? 200 : 30; a = has_alpha ? (((x ^ y) & 1) ? 255 : 0) : 255; break; // checkerboard
						case 3: r = (x < 2) ? 20 : 230; g = (y < 2) ? 40 : 210; bl = (x == y) ? 255 : 15; a = has_alpha ? ((x < 2) ? 32 : 224) : 255; break; // 3-region
						case 4: r = (uint8_t)(100 + (i & 3)); g = (uint8_t)(100 + (i >> 2)); bl = 100; a = has_alpha ? (uint8_t)(250 + (i & 3)) : 255; break; // near-flat
						case 5: r = (i == 13 || i == 14) ? 255 : 12; g = (i == 13 || i == 14) ? 0 : 180; bl = (i < 4) ? 240 : 20; a = has_alpha ? ((i == 13) ? 17 : 240) : 255; break; // 2-pixel subset stress
						default: r = next_u8(); g = next_u8(); bl = next_u8(); a = has_alpha ? next_u8() : 255; break; // noise
					}
					blocks_px[b * 16 + i] = pack_px(r, g, bl, a);
				}
			}

			// Build test parameter matrix: all 7 presets x {perceptual, linear} + edge configs
			// (m_use_luts=false, m_exact_opaque_alpha=true, non-power-of-2 custom linear weights,
			// extreme alpha weight > 66051u for K3 overflow guard, extreme perceptual weight for 1e+10f sentinel).
			struct cfg_t { const char* name; bc7e_scalar::bc7e_compress_block_params p; };
			std::vector<cfg_t> cfgs;
			auto add_preset = [&](const char* nm, void(*init_fn)(bc7e_scalar::bc7e_compress_block_params*, bool)) {
				for (int perc = 0; perc < 2; perc++)
				{
					cfg_t c;
					c.name = nm;
					init_fn(&c.p, perc != 0);
					cfgs.push_back(c);
				}
			};
			add_preset("ultrafast", bc7e_scalar::bc7e_compress_block_params_init_ultrafast);
			add_preset("veryfast",  bc7e_scalar::bc7e_compress_block_params_init_veryfast);
			add_preset("fast",      bc7e_scalar::bc7e_compress_block_params_init_fast);
			add_preset("basic",     bc7e_scalar::bc7e_compress_block_params_init_basic);
			add_preset("slow",      bc7e_scalar::bc7e_compress_block_params_init_slow);
			add_preset("veryslow",  bc7e_scalar::bc7e_compress_block_params_init_veryslow);
			add_preset("slowest",   bc7e_scalar::bc7e_compress_block_params_init_slowest);

			{
				cfg_t c; c.name = "fast_nolut_exactopq_perc";
				bc7e_scalar::bc7e_compress_block_params_init_fast(&c.p, true);
				c.p.m_use_luts = false;
				c.p.m_opaque_settings.m_exact_opaque_alpha = true;
				cfgs.push_back(c);
			}
			{
				cfg_t c; c.name = "fast_nolut_exactopq_lin";
				bc7e_scalar::bc7e_compress_block_params_init_fast(&c.p, false);
				c.p.m_use_luts = false;
				c.p.m_opaque_settings.m_exact_opaque_alpha = true;
				cfgs.push_back(c);
			}
			{
				cfg_t c; c.name = "basic_custom_weights_5_7_3_9";
				bc7e_scalar::bc7e_compress_block_params_init_basic(&c.p, false);
				c.p.m_weights[0] = 5; c.p.m_weights[1] = 7; c.p.m_weights[2] = 3; c.p.m_weights[3] = 9;
				cfgs.push_back(c);
			}
			{
				cfg_t c; c.name = "fast_zero_weights";
				bc7e_scalar::bc7e_compress_block_params_init_fast(&c.p, false);
				c.p.m_weights[0] = 0; c.p.m_weights[1] = 0; c.p.m_weights[2] = 0; c.p.m_weights[3] = 0;
				cfgs.push_back(c);
			}
			{
				cfg_t c; c.name = "fast_mode67_weight_mul";
				bc7e_scalar::bc7e_compress_block_params_init_fast(&c.p, false);
				c.p.m_alpha_settings.m_mode67_error_weight_mul[0] = 3;
				c.p.m_alpha_settings.m_mode67_error_weight_mul[1] = 5;
				c.p.m_alpha_settings.m_mode67_error_weight_mul[2] = 2;
				c.p.m_alpha_settings.m_mode67_error_weight_mul[3] = 7;
				cfgs.push_back(c);
			}
			{
				cfg_t c; c.name = "fast_k3_boundary_66051_simd";
				bc7e_scalar::bc7e_compress_block_params_init_fast(&c.p, false);
				c.p.m_alpha_settings.m_use_mode5 = true;
				c.p.m_weights[3] = 66051u; // max SIMD-eligible weight_a (255^2 * 66051 <= UINT32_MAX)
				cfgs.push_back(c);
			}
			{
				cfg_t c; c.name = "fast_k3_boundary_66052_fallback";
				bc7e_scalar::bc7e_compress_block_params_init_fast(&c.p, false);
				c.p.m_alpha_settings.m_use_mode5 = true;
				c.p.m_uber_level = 2; // also exercises Mode 4/5 K3 uber_level > 0 scalar fallback loops
				c.p.m_weights[3] = 66052u; // first weight_a > 66051u triggering K3 scalar overflow guard
				cfgs.push_back(c);
			}
			{
				cfg_t c; c.name = "fast_extreme_alpha_weight_100000";
				bc7e_scalar::bc7e_compress_block_params_init_fast(&c.p, false);
				c.p.m_alpha_settings.m_use_mode5 = true; // also exercises Mode 5 K3 overflow guard
				c.p.m_weights[3] = 100000u; // > 66051u: exercises K3 32-bit overflow fallback guard
				cfgs.push_back(c);
			}
			{
				cfg_t c; c.name = "fast_non_mult8_part_tails";
				bc7e_scalar::bc7e_compress_block_params_init_fast(&c.p, false);
				c.p.m_opaque_settings.m_use_mode[0] = true;
				c.p.m_opaque_settings.m_use_mode[2] = true;
				c.p.m_opaque_settings.m_use_mode[3] = true;
				c.p.m_max_partitions_mode[0] = 13;
				c.p.m_max_partitions_mode[1] = 35; // hits exact part==34 checkerboard boundary inside tail
				c.p.m_max_partitions_mode[2] = 35;
				c.p.m_max_partitions_mode[3] = 35;
				c.p.m_max_partitions_mode[7] = 35;
				cfgs.push_back(c);
			}
			{
				cfg_t c; c.name = "fast_extreme_perceptual_1e10_sentinel";
				bc7e_scalar::bc7e_compress_block_params_init_fast(&c.p, true);
				c.p.m_weights[0] = 1000000u; c.p.m_weights[1] = 1000000u; c.p.m_weights[2] = 1000000u; c.p.m_weights[3] = 1000000u;
				cfgs.push_back(c);
			}

			// 1. Run Scalar oracle baseline and verify scalar counters increment with zero SIMD dispatches.
			bc7e_scalar::bc7e_set_simd_backend_override(bc7e_scalar::bc7e_simd_backend::cScalar);
			bc7e_scalar::bc7e_reset_simd_dispatch_counters();

			std::vector<std::vector<uint64_t>> ref_blocks(cfgs.size(), std::vector<uint64_t>(NUM_BLOCKS * 2));
			std::vector<std::vector<uint8_t>> ref_luts(cfgs.size(), std::vector<uint8_t>(NUM_BLOCKS));
			for (size_t ci = 0; ci < cfgs.size(); ci++)
				bc7e_scalar::bc7e_compress_blocks(NUM_BLOCKS, ref_blocks[ci].data(), blocks_px.data(), &cfgs[ci].p, ref_luts[ci].data());

			// Also capture single-mode reference (modes 0..7, auto & explicit partitions including 3-subset part 59, rotations 0..3, custom weights & uber).
			struct sm_case_t { uint32_t mode; int part; uint32_t rot; uint32_t idx; bool perc; uint32_t uber; uint32_t wa; };
			const sm_case_t sm_cases[] = {
				{ 0, -1, 0, 0, true,  0, 0 },  { 0, 15, 0, 0, false, 0, 0 },
				{ 1, -1, 0, 0, true,  0, 0 },  { 1, 34, 0, 0, false, 0, 0 },
				{ 2, -1, 0, 0, false, 0, 0 },  { 2, 59, 0, 0, true,  0, 0 },
				{ 3, -1, 0, 0, true,  0, 0 },  { 3, 63, 0, 0, false, 0, 0 },
				{ 4, -1, 0, 0, true,  0, 0 },  { 4, -1, 1, 0, false, 0, 0 },  { 4, -1, 2, 1, false, 2, 66052u },
				{ 5, -1, 0, 0, true,  0, 0 },  { 5, -1, 1, 0, false, 0, 0 },  { 5, -1, 3, 0, false, 2, 66052u },
				{ 6, -1, 0, 0, true,  0, 0 },  { 6, -1, 0, 0, false, 0, 9 },
				{ 7, -1, 0, 0, true,  0, 0 },  { 7, 42, 0, 0, false, 0, 9 },
			};
			const size_t NUM_SM = sizeof(sm_cases) / sizeof(sm_cases[0]);
			std::vector<uint64_t> ref_sm_blocks(NUM_SM * 2 * 2, 0);
			std::vector<uint64_t> ref_sm_errs(NUM_SM * 2, 0);
			for (size_t si = 0; si < NUM_SM; si++)
			{
				bc7e_scalar::bc7e_compress_block_params p;
				bc7e_scalar::bc7e_compress_block_params_init_fast(&p, sm_cases[si].perc);
				p.m_uber_level = sm_cases[si].uber;
				if (sm_cases[si].wa)
				{
					for (int c = 0; c < 4; c++) p.m_weights[c] = sm_cases[si].wa;
				}
				for (uint32_t bi = 0; bi < 2; bi++)
				{
					const uint32_t blk_idx = (bi == 0) ? 5u : 45u; // 1 opaque + 1 alpha block
					const size_t slot = si * 2 + bi;
					ref_sm_errs[slot] = bc7e_scalar::bc7e_compress_block_single_mode(
						&ref_sm_blocks[slot * 2], &blocks_px[blk_idx * 16], &p,
						sm_cases[si].mode, sm_cases[si].part, sm_cases[si].rot, sm_cases[si].idx);
				}
			}

			const auto sc_cnt = bc7e_scalar::bc7e_get_simd_dispatch_counters();
			if ((sc_cnt.m_k1_scalar == 0) || (sc_cnt.m_k2_scalar == 0) || (sc_cnt.m_k3_scalar == 0) ||
				(sc_cnt.m_k1_sse41 != 0) || (sc_cnt.m_k1_avx2 != 0) || (sc_cnt.m_k1_neon != 0) ||
				(sc_cnt.m_k2_sse41 != 0) || (sc_cnt.m_k2_avx2 != 0) || (sc_cnt.m_k2_neon != 0) ||
				(sc_cnt.m_k3_sse41 != 0) || (sc_cnt.m_k3_neon != 0))
			{
				case_fail("scalar baseline dispatch counters invalid (k1=%llu/%llu/%llu/%llu k2=%llu/%llu/%llu/%llu k3=%llu/%llu/%llu)",
					(unsigned long long)sc_cnt.m_k1_scalar, (unsigned long long)sc_cnt.m_k1_sse41, (unsigned long long)sc_cnt.m_k1_avx2, (unsigned long long)sc_cnt.m_k1_neon,
					(unsigned long long)sc_cnt.m_k2_scalar, (unsigned long long)sc_cnt.m_k2_sse41, (unsigned long long)sc_cnt.m_k2_avx2, (unsigned long long)sc_cnt.m_k2_neon,
					(unsigned long long)sc_cnt.m_k3_scalar, (unsigned long long)sc_cnt.m_k3_sse41, (unsigned long long)sc_cnt.m_k3_neon);
			}

			// 2. Test every compiled-in + CPU-available SIMD backend against the Scalar oracle.
			const bc7e_scalar::bc7e_simd_backend backends[] = {
				bc7e_scalar::bc7e_simd_backend::cSSE41,
				bc7e_scalar::bc7e_simd_backend::cAVX2,
				bc7e_scalar::bc7e_simd_backend::cNEON
			};
			bool parity_failed = false;
			uint32_t tested_simd_backends = 0;
			for (auto bk : backends)
			{
				if (!bc7e_scalar::bc7e_is_simd_backend_available(bk))
					continue;
				tested_simd_backends++;

				bc7e_scalar::bc7e_set_simd_backend_override(bk);
				if (bc7e_scalar::bc7e_get_active_simd_backend() != bk)
				{
					case_fail("override(%s) did not activate backend (got %s)",
						bc7e_scalar::bc7e_simd_backend_name(bk),
						bc7e_scalar::bc7e_simd_backend_name(bc7e_scalar::bc7e_get_active_simd_backend()));
					parity_failed = true;
					break;
				}

				bc7e_scalar::bc7e_reset_simd_dispatch_counters();
				std::vector<uint64_t> got_blocks(NUM_BLOCKS * 2);
				std::vector<uint8_t> got_luts(NUM_BLOCKS);

				for (size_t ci = 0; (ci < cfgs.size()) && !parity_failed; ci++)
				{
					bc7e_scalar::bc7e_compress_blocks(NUM_BLOCKS, got_blocks.data(), blocks_px.data(), &cfgs[ci].p, got_luts.data());
					if ((memcmp(got_blocks.data(), ref_blocks[ci].data(), NUM_BLOCKS * 16) != 0) ||
						(memcmp(got_luts.data(), ref_luts[ci].data(), NUM_BLOCKS) != 0))
					{
						case_fail("backend %s mismatch vs scalar on cfg %s (perceptual=%d)",
							bc7e_scalar::bc7e_simd_backend_name(bk), cfgs[ci].name, (int)cfgs[ci].p.m_perceptual);
						parity_failed = true;
						break;
					}
				}

				for (size_t si = 0; (si < NUM_SM) && !parity_failed; si++)
				{
					bc7e_scalar::bc7e_compress_block_params p;
					bc7e_scalar::bc7e_compress_block_params_init_fast(&p, sm_cases[si].perc);
					p.m_uber_level = sm_cases[si].uber;
					if (sm_cases[si].wa)
					{
						for (int c = 0; c < 4; c++) p.m_weights[c] = sm_cases[si].wa;
					}
					for (uint32_t bi = 0; bi < 2; bi++)
					{
						const uint32_t blk_idx = (bi == 0) ? 5u : 45u;
						const size_t slot = si * 2 + bi;
						uint64_t blk[2] = { 0, 0 };
						const uint64_t err = bc7e_scalar::bc7e_compress_block_single_mode(
							blk, &blocks_px[blk_idx * 16], &p,
							sm_cases[si].mode, sm_cases[si].part, sm_cases[si].rot, sm_cases[si].idx);
						if ((err != ref_sm_errs[slot]) || (memcmp(blk, &ref_sm_blocks[slot * 2], 16) != 0))
						{
							case_fail("backend %s single_mode mismatch (mode=%u part=%d rot=%u idx=%u perc=%d)",
								bc7e_scalar::bc7e_simd_backend_name(bk), sm_cases[si].mode, sm_cases[si].part,
								sm_cases[si].rot, sm_cases[si].idx, (int)sm_cases[si].perc);
							parity_failed = true;
							break;
						}
					}
				}

				if (!parity_failed)
				{
					const auto cnt = bc7e_scalar::bc7e_get_simd_dispatch_counters();
					bool ok_disp = false;
					if (bk == bc7e_scalar::bc7e_simd_backend::cSSE41)
						ok_disp = (cnt.m_k1_sse41 > 0) && (cnt.m_k2_sse41 > 0) && (cnt.m_k3_sse41 > 0) && (cnt.m_k3_scalar > 0) &&
							(cnt.m_k1_scalar == 0) && (cnt.m_k1_avx2 == 0) && (cnt.m_k1_neon == 0) &&
							(cnt.m_k2_scalar == 0) && (cnt.m_k2_avx2 == 0) && (cnt.m_k2_neon == 0) &&
							(cnt.m_k3_neon == 0);
					else if (bk == bc7e_scalar::bc7e_simd_backend::cAVX2)
						ok_disp = (cnt.m_k1_avx2 > 0) && (cnt.m_k2_avx2 > 0) && (cnt.m_k2_sse41 > 0) && (cnt.m_k3_sse41 > 0) && (cnt.m_k3_scalar > 0) &&
							(cnt.m_k1_scalar == 0) && (cnt.m_k1_sse41 == 0) && (cnt.m_k1_neon == 0) &&
							(cnt.m_k2_scalar == 0) && (cnt.m_k2_neon == 0) &&
							(cnt.m_k3_neon == 0);
					else if (bk == bc7e_scalar::bc7e_simd_backend::cNEON)
						ok_disp = (cnt.m_k1_neon > 0) && (cnt.m_k2_neon > 0) && (cnt.m_k3_neon > 0) && (cnt.m_k3_scalar > 0) &&
							(cnt.m_k1_scalar == 0) && (cnt.m_k1_sse41 == 0) && (cnt.m_k1_avx2 == 0) &&
							(cnt.m_k2_scalar == 0) && (cnt.m_k2_sse41 == 0) && (cnt.m_k2_avx2 == 0) &&
							(cnt.m_k3_sse41 == 0);
					if (!ok_disp)
					{
						case_fail("backend %s dispatch counters did not fire as expected (k1=%llu/%llu/%llu/%llu k2=%llu/%llu/%llu/%llu k3=%llu/%llu/%llu)",
							bc7e_scalar::bc7e_simd_backend_name(bk),
							(unsigned long long)cnt.m_k1_scalar, (unsigned long long)cnt.m_k1_sse41, (unsigned long long)cnt.m_k1_avx2, (unsigned long long)cnt.m_k1_neon,
							(unsigned long long)cnt.m_k2_scalar, (unsigned long long)cnt.m_k2_sse41, (unsigned long long)cnt.m_k2_avx2, (unsigned long long)cnt.m_k2_neon,
							(unsigned long long)cnt.m_k3_scalar, (unsigned long long)cnt.m_k3_sse41, (unsigned long long)cnt.m_k3_neon);
						parity_failed = true;
					}
				}
#if defined(BASISU_BC7E_ENABLE_SELF_TESTS) && BASISU_BC7E_ENABLE_SELF_TESTS
				if (!parity_failed)
				{
					bc7e_scalar::bc7e_direct_kernel_test_stats ds = {};
					if (!bc7e_scalar::bc7e_run_direct_kernel_parity_tests(bk, &ds) ||
						ds.m_k1_checks == 0 || ds.m_k2_checks == 0 || ds.m_k3_checks == 0 ||
						ds.m_k2_sentinel_hits[0] == 0 || ds.m_k2_sentinel_hits[1] == 0 || ds.m_k2_sentinel_hits[2] == 0 ||
						ds.m_k3_be255_hits == 0)
					{
						case_fail("backend %s direct K1/K2/K3 kernel parity self-test failed (k1=%llu k2=%llu k3=%llu sent=%llu/%llu/%llu be255=%llu)",
							bc7e_scalar::bc7e_simd_backend_name(bk),
							(unsigned long long)ds.m_k1_checks, (unsigned long long)ds.m_k2_checks, (unsigned long long)ds.m_k3_checks,
							(unsigned long long)ds.m_k2_sentinel_hits[0], (unsigned long long)ds.m_k2_sentinel_hits[1], (unsigned long long)ds.m_k2_sentinel_hits[2],
							(unsigned long long)ds.m_k3_be255_hits);
						parity_failed = true;
					}
				}
#endif
			}

#if BASISU_BC7E_HAS_NEON
			if (!parity_failed && (tested_simd_backends == 0))
			{
				case_fail("NEON was compiled in (BASISU_BC7E_HAS_NEON=1) but 0 SIMD backends were available/tested");
				parity_failed = true;
			}
#else
			(void)tested_simd_backends;
#endif

			// 3. Verify default production cAuto + g_use_simd_if_available = true selects the highest available backend and dispatches it.
			if (!parity_failed)
			{
				bc7e_scalar::bc7e_set_simd_backend_override(bc7e_scalar::bc7e_simd_backend::cAuto);
				basisu::g_use_simd_if_available = true;
				bc7e_scalar::bc7e_simd_backend expected_auto = bc7e_scalar::bc7e_simd_backend::cScalar;
				if (bc7e_scalar::bc7e_is_simd_backend_available(bc7e_scalar::bc7e_simd_backend::cAVX2))
					expected_auto = bc7e_scalar::bc7e_simd_backend::cAVX2;
				else if (bc7e_scalar::bc7e_is_simd_backend_available(bc7e_scalar::bc7e_simd_backend::cSSE41))
					expected_auto = bc7e_scalar::bc7e_simd_backend::cSSE41;
				else if (bc7e_scalar::bc7e_is_simd_backend_available(bc7e_scalar::bc7e_simd_backend::cNEON))
					expected_auto = bc7e_scalar::bc7e_simd_backend::cNEON;

				const auto got_auto = bc7e_scalar::bc7e_get_active_simd_backend();
				if (got_auto != expected_auto)
				{
					case_fail("cAuto with g_use_simd_if_available=true selected %s (expected %s)",
						bc7e_scalar::bc7e_simd_backend_name(got_auto),
						bc7e_scalar::bc7e_simd_backend_name(expected_auto));
					parity_failed = true;
				}
				else
				{
					bc7e_scalar::bc7e_reset_simd_dispatch_counters();
					std::vector<uint64_t> auto_blocks(NUM_BLOCKS * 2);
					bc7e_scalar::bc7e_compress_blocks(NUM_BLOCKS, auto_blocks.data(), blocks_px.data(), &cfgs[4].p, nullptr);
					const auto ac = bc7e_scalar::bc7e_get_simd_dispatch_counters();
					bool auto_ok = false;
					if (expected_auto == bc7e_scalar::bc7e_simd_backend::cAVX2)
						auto_ok = (ac.m_k1_avx2 > 0) && (ac.m_k2_avx2 > 0) && (ac.m_k3_sse41 > 0) && (ac.m_k1_scalar == 0) && (ac.m_k2_scalar == 0);
					else if (expected_auto == bc7e_scalar::bc7e_simd_backend::cSSE41)
						auto_ok = (ac.m_k1_sse41 > 0) && (ac.m_k2_sse41 > 0) && (ac.m_k3_sse41 > 0) && (ac.m_k1_scalar == 0) && (ac.m_k2_scalar == 0);
					else if (expected_auto == bc7e_scalar::bc7e_simd_backend::cNEON)
						auto_ok = (ac.m_k1_neon > 0) && (ac.m_k2_neon > 0) && (ac.m_k3_neon > 0) && (ac.m_k1_scalar == 0) && (ac.m_k2_scalar == 0);
					else
						auto_ok = (ac.m_k1_scalar > 0) && (ac.m_k2_scalar > 0) && (ac.m_k3_scalar > 0);
					if (!auto_ok)
					{
						case_fail("cAuto (%s) dispatch counters invalid", bc7e_scalar::bc7e_simd_backend_name(expected_auto));
						parity_failed = true;
					}
					else if (memcmp(auto_blocks.data(), ref_blocks[4].data(), NUM_BLOCKS * 16) != 0)
					{
						case_fail("cAuto (%s) output differed from scalar oracle", bc7e_scalar::bc7e_simd_backend_name(expected_auto));
						parity_failed = true;
					}
				}
			}

			// 4. Verify runtime -no_simd (g_use_simd_if_available = false) forces strictly cScalar with 0 SIMD dispatches.
			if (!parity_failed)
			{
				bc7e_scalar::bc7e_set_simd_backend_override(bc7e_scalar::bc7e_simd_backend::cAuto);
				basisu::g_use_simd_if_available = false;
				if (bc7e_scalar::bc7e_get_active_simd_backend() != bc7e_scalar::bc7e_simd_backend::cScalar)
					case_fail("g_use_simd_if_available=false did not select cScalar");

				bc7e_scalar::bc7e_reset_simd_dispatch_counters();
				std::vector<uint64_t> nosimd_blocks(NUM_BLOCKS * 2);
				bc7e_scalar::bc7e_compress_blocks(NUM_BLOCKS, nosimd_blocks.data(), blocks_px.data(), &cfgs[4].p, nullptr);
				const auto ns = bc7e_scalar::bc7e_get_simd_dispatch_counters();
				if ((ns.m_k1_sse41 != 0) || (ns.m_k1_avx2 != 0) || (ns.m_k1_neon != 0) ||
					(ns.m_k2_sse41 != 0) || (ns.m_k2_avx2 != 0) || (ns.m_k2_neon != 0) ||
					(ns.m_k3_sse41 != 0) || (ns.m_k3_neon != 0) ||
					(ns.m_k1_scalar == 0) || (ns.m_k2_scalar == 0) || (ns.m_k3_scalar == 0))
				{
					case_fail("g_use_simd_if_available=false dispatched SIMD or missed scalar K1/K2/K3!");
				}
				if (memcmp(nosimd_blocks.data(), ref_blocks[4].data(), NUM_BLOCKS * 16) != 0)
					case_fail("g_use_simd_if_available=false output differed from scalar oracle");
			}

			// 5. Verify legacy g_cpu_supports_avx2 / g_cpu_supports_sse41 gates and disabled-counter zero-increment behavior.
			if (!parity_failed)
			{
				basisu::g_use_simd_if_available = true;
				bc7e_scalar::bc7e_set_simd_backend_override(bc7e_scalar::bc7e_simd_backend::cAuto);

				if (basisu::g_library_initialized && bc7e_scalar::bc7e_is_simd_backend_available(bc7e_scalar::bc7e_simd_backend::cAVX2))
				{
					basisu::g_cpu_supports_avx2 = false;
					if (bc7e_scalar::bc7e_get_active_simd_backend() != bc7e_scalar::bc7e_simd_backend::cSSE41)
						case_fail("g_cpu_supports_avx2=false did not downgrade cAuto from cAVX2 to cSSE41");
					basisu::g_cpu_supports_sse41 = false;
					if (bc7e_scalar::bc7e_get_active_simd_backend() != bc7e_scalar::bc7e_simd_backend::cScalar)
						case_fail("g_cpu_supports_sse41=false did not downgrade cAuto to cScalar");
					basisu::g_cpu_supports_sse41 = guard.orig_cpu_sse41;
					basisu::g_cpu_supports_avx2 = guard.orig_cpu_avx2;
				}
				else if (basisu::g_library_initialized && bc7e_scalar::bc7e_is_simd_backend_available(bc7e_scalar::bc7e_simd_backend::cSSE41))
				{
					basisu::g_cpu_supports_sse41 = false;
					if (bc7e_scalar::bc7e_get_active_simd_backend() != bc7e_scalar::bc7e_simd_backend::cScalar)
						case_fail("g_cpu_supports_sse41=false did not downgrade cAuto to cScalar");
					basisu::g_cpu_supports_sse41 = guard.orig_cpu_sse41;
				}

				// Verify invalid/unknown backend override safely falls back to cScalar.
				bc7e_scalar::bc7e_set_simd_backend_override((bc7e_scalar::bc7e_simd_backend)99u);
				if (bc7e_scalar::bc7e_get_active_simd_backend() != bc7e_scalar::bc7e_simd_backend::cScalar)
					case_fail("invalid backend override (99) did not fall back to cScalar");
				bc7e_scalar::bc7e_set_simd_backend_override(bc7e_scalar::bc7e_simd_backend::cAuto);

#ifdef NDEBUG
				// Verify single_mode invalid mode (>7) returns UINT64_MAX and zeroes pBlock in Release.
				{
					uint64_t bad_blk[2] = { 0xAAAAAAAAAAAAAAAAULL, 0xBBBBBBBBBBBBBBBBULL };
					const uint64_t bad_err = bc7e_scalar::bc7e_compress_block_single_mode(bad_blk, blocks_px.data(), &cfgs[4].p, 8u, -1, 0, 0);
					if ((bad_err != UINT64_MAX) || (bad_blk[0] != 0) || (bad_blk[1] != 0))
						case_fail("single_mode(mode=8) did not return UINT64_MAX + zeroed block");
				}
#endif

				// Verify disabling counters produces zero increments (zero production atomic RMWs) and bit-exact output.
				bc7e_scalar::bc7e_set_simd_dispatch_counters_enabled(false);
				bc7e_scalar::bc7e_reset_simd_dispatch_counters();
				std::vector<uint64_t> quiet_blocks(NUM_BLOCKS * 2);
				bc7e_scalar::bc7e_compress_blocks(NUM_BLOCKS, quiet_blocks.data(), blocks_px.data(), &cfgs[4].p, nullptr);
				const auto qc = bc7e_scalar::bc7e_get_simd_dispatch_counters();
				if ((qc.m_k1_scalar | qc.m_k1_sse41 | qc.m_k1_avx2 | qc.m_k1_neon |
					 qc.m_k2_scalar | qc.m_k2_sse41 | qc.m_k2_avx2 | qc.m_k2_neon |
					 qc.m_k3_scalar | qc.m_k3_sse41 | qc.m_k3_neon) != 0)
				{
					case_fail("dispatch counters incremented while disabled");
				}
				if (memcmp(quiet_blocks.data(), ref_blocks[4].data(), NUM_BLOCKS * 16) != 0)
					case_fail("disabled-counter output differed from scalar oracle");
			}

			case_end();
		}
	}
} // namespace at
