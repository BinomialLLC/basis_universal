// File: at_etc1valid.cpp - basisu_api_test: ETC1/ETC2 block modes. cTFETC1_RGB output must be plain ETC1 (GL_ETC1_RGB8_OES), never an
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

// ETC2-only T, H or planar block, which ETC1-only hardware can't decode: etc2f (the transcoder's full ETC2 RGB encoder) must only ever reach
// cTFETC2_RGB and ETC2 RGBA's color half. The mode of a block is basisu::get_etc2_rgb_block_mode() (encoder/basisu_gpu_texture.h). Parts:
// - expect_etc1_valid(): called on every successful cTFETC1_RGB transcode the other groups make (through run(), the goldens, the low-level
//   group, quality_flags() and the corrupt group's transcodes that succeed), so whatever they cover is checked too.
// - check_etc1_valid() (group "etc1"), in every tier:
//   - etc1/selftest: the checker on hand-built blocks of every mode and on etc2f's own output (builds with etc2f).
//   - etc1/hints: the ETC1 blocks the transcoder passes to etc2f as its hint (pack_etc2()'s pETC1_hint, which must be plain ETC1 and is only
//     checked by a Debug assert) must be plain ETC1: UASTC's ETC1 block (transcode_uastc_to_etc1(), RGB: the ETC2 RGBA color half / ETC2 RGB hint;
//     and from each channel: ETC2 RGB from alpha's hint) of every block of the UASTC LDR 4x4 inputs and of random blocks (every mode), and
//     etc1f::pack_etc1_grayscale() (ETC2 RGB from alpha's hint for the other sources) on every solid gray and on generated gray blocks.
//   - etc1/<input>/<flags>: every input (incl. the low-level only and --extended ones) to cTFETC1_RGB at every level/layer/face (video: frames
//     in order) under every flag set in g_flag_sets, through its APIs and the low-level transcoders (transcode_image(), and transcode_slice()
//     with block_format::cETC1 for ETC1S and UASTC LDR 4x4); and (flag sets 0, HQF, HQ, the ETC1S chroma flag, NoFullETC2Encoder and HQF | NoFull) to ETC2 RGBA and ETC2 RGB, whose
//     color blocks' mode histograms are checked by expect_etc2_modes(). Also cTFETC2_RGB's invariants (etc2rgb_invariants(), lowlevel_etc1()):
//     I1 its blocks are ETC2 RGBA's color halves (when not from alpha; tight and padded pitch); I2 with cDecodeFlagsNoFullETC2Encoder (or without
//     etc2f) it's ETC1_RGB's output; ETC1S: it's ETC1_RGB's output from the alpha slice, without cDecodeFlagsETC1SHighQualityChromaFiltering or with NoFull, under every
//     flag set; I3 from alpha (non-ETC1S): per block RGB SSE vs. (a,a,a) <= ETC1_RGB's; UASTC: per block SSE vs. the RGBA32 output <= ETC1_RGB's;
//     the low-level transcode_image()/transcode_slice(block_format::cETC2_RGB) agree (ETC1S: transcode_slice(cETC2_RGB) == transcode_slice(cETC1)).
//   - etc1/modes/<file>/<target>/<flags>: the tracked test_files to ETC1_RGB, ETC2_RGBA and ETC2_RGB, per level mode histograms (serial and
//     threaded: identical) against test_files/api_test_etc2_mode_goldens.txt (--golden-write writes it), plus the same rules; the ETC2_RGB rows
//     must equal the ETC2_RGBA rows.
//   - etc1/nearsolid/selftest: etc2f's near-solid rule (a solid block for a near-solid block whose result is the ETC1 block, only when gated and
//     strictly better; solid blocks unchanged), see near_solid_self_test().
//   - etc1/flatramp/selftest: etc2f's super-flat planar path on one-level ramps (v v v+1 v+1, which 6/7/6 planar can't fit): never worse than
//     etc1f's block, see flat_ramp_self_test().
//   - etc1/solid/selftest and etc1/solid/<source>: solid in, solid out. A block whose 16 pixels have one RGB color must decode to one color
//     (never a sloped ETC2 plane), from etc1f and etc2f directly (exact grays, never worse than planar O=H=V or etc1f, a shared pack_etc1_etc2_state
//     never changes either encoder's block) and through the sources of solid_sources() (4x4 and ASTC 6x6) to ETC1_RGB, ETC2_RGBA and ETC2_RGB.
// Hard failures: any non-ETC1 block in ETC1_RGB output; ETC2 RGBA / ETC2 RGB T/H/planar blocks with cDecodeFlagsNoFullETC2Encoder (or in a build
// without etc2f), or from ETC1S without cDecodeFlagsETC1SHighQualityChromaFiltering (or, ETC2 RGB, from an ETC1S alpha slice); no planar block in default ETC2 RGBA and
// ETC2 RGB output of the photo inputs (g_planar_inputs). ETC1S with cDecodeFlagsETC1SHighQualityChromaFiltering may have T/H/planar blocks (the ETC1S chroma filter
// re-encodes with etc2f): nothing is asserted there.
#include "api_test.h"
#include <map>
#include <set>
#include <memory>

using namespace basist;

// etc2f exists when the transcoder is built with XUASTC and BASISD_SUPPORT_FULL_ETC2_ENCODER (default 1, basisu_transcoder.cpp).
#if BASISD_SUPPORT_XUASTC && (!defined(BASISD_SUPPORT_FULL_ETC2_ENCODER) || BASISD_SUPPORT_FULL_ETC2_ENCODER)
#define AT_HAVE_ETC2F 1
#else
#define AT_HAVE_ETC2F 0
#endif

namespace at
{
	// ETC2 is ETC2 RGBA (cTFETC2_RGBA, the old cTFETC2 alias); ETC2RGB is the opaque 8-byte cTFETC2_RGB.
	static const transcoder_texture_format ETC1 = transcoder_texture_format::cTFETC1_RGB, ETC2 = transcoder_texture_format::cTFETC2_RGBA,
		ETC2RGB = transcoder_texture_format::cTFETC2_RGB;
	static const bool g_have_etc2f = (AT_HAVE_ETC2F != 0);

	// ---- Block modes: basisu::etc2_rgb_block_mode, as an index
	enum etc_mode { cIndividual, cDifferential, cT, cH, cPlanar, cTotalModes };
	static_assert(((int)basisu::etc2_rgb_block_mode::cIndividual == cIndividual) && ((int)basisu::etc2_rgb_block_mode::cDifferential == cDifferential) &&
		((int)basisu::etc2_rgb_block_mode::cT == cT) && ((int)basisu::etc2_rgb_block_mode::cH == cH) && ((int)basisu::etc2_rgb_block_mode::cPlanar == cPlanar), "etc2_rgb_block_mode order");

	static etc_mode etc_block_mode(const uint8_t* p) { return (etc_mode)basisu::get_etc2_rgb_block_mode(p); }

	static const char* mode_name(etc_mode m)
	{
		static const char* const s_names[] = { "individual", "differential", "T", "H", "planar" };
		return s_names[m];
	}

	// basisu::unpack_block(texture_format::cETC1) (strict ETC1, encoder/basisu_gpu_texture.cpp): fails on an overflowing differential block.
	static bool strict_etc1_unpack_ok(const uint8_t* pBlock)
	{
		basisu::color_rgba pixels[16];
		return basisu::unpack_block(basisu::texture_format::cETC1, pBlock, pixels, false);
	}

	struct mode_hist
	{
		uint64_t m[cTotalModes] = {};
		uint64_t non_etc1() const { return m[cT] + m[cH] + m[cPlanar]; }
		uint64_t total() const { return m[cIndividual] + m[cDifferential] + non_etc1(); }
		void add(const mode_hist& o) { for (uint32_t i = 0; i < cTotalModes; i++) m[i] += o.m[i]; }
		bool operator==(const mode_hist& o) const { return !memcmp(m, o.m, sizeof(m)); }
		std::string str() const
		{
			char buf[160];
			snprintf(buf, sizeof(buf), "%llu %llu %llu %llu %llu", (unsigned long long)m[0], (unsigned long long)m[1], (unsigned long long)m[2], (unsigned long long)m[3], (unsigned long long)m[4]);
			return buf;
		}
	};

	// The modes of the blocks of an image in tight layout: ETC1 and ETC2 RGB (8 byte blocks), or ETC2 RGBA (16 byte blocks, the color half at byte 8).
	static mode_hist hist_of(transcoder_texture_format fmt, const bytes& out)
	{
		mode_hist hst;
		const uint32_t bb = (fmt == ETC2) ? 16 : 8, ofs = (fmt == ETC2) ? 8 : 0;
		for (size_t i = 0; i + bb <= out.size(); i += bb)
			hst.m[etc_block_mode(&out[i + ofs])]++;
		return hst;
	}

	// ---- Coverage stats (printed by report_etc1_valid())
	struct etc1_stats
	{
		uint64_t m_transcodes = 0, m_blocks = 0, m_bad = 0;
		std::map<std::string, std::pair<uint64_t, mode_hist>> m_by_source;	// "<source format> <container>" -> (transcodes, modes)
		std::set<uint32_t> m_flags;
		uint32_t m_max_level = 0, m_max_layer = 0, m_max_face = 0;
	};
	static etc1_stats g_etc1;
	static std::map<std::string, mode_hist> g_etc2_by_source;	// "<target>, <source format>, flags <n>" -> ETC2 RGBA color half / ETC2 RGB modes

	static const char* container_of(const std::string& file)
	{
		const size_t p = file.find_last_of('.');
		return ((p == std::string::npos) || (file[0] == '(')) ? "(golden/corrupt)" : file.c_str() + p + 1;
	}

	static std::string where(const etc1_ctx& c, const char* pTarget = "ETC1_RGB")
	{
		char buf[512];
		char lvl[16] = "?", lay[16] = "?", fac[16] = "?";
		if (c.m_level >= 0) snprintf(lvl, sizeof(lvl), "%d", c.m_level);
		if (c.m_layer >= 0) snprintf(lay, sizeof(lay), "%d", c.m_layer);
		if (c.m_face >= 0) snprintf(fac, sizeof(fac), "%d", c.m_face);
		snprintf(buf, sizeof(buf), "%s via %s, %s, decode flags %u (0x%X), level %s layer/slice %s face %s", c.m_file.c_str(), c.m_pAPI, pTarget, c.m_flags, c.m_flags, lvl, lay, fac);
		return buf;
	}

	// The blocks of a bx x by ETC1 block image at a row pitch of stride blocks that aren't plain ETC1 (or that unpack_block(cETC1) rejects):
	// their count, and the first one's coordinates. hst gets every block's mode.
	static uint32_t scan_blocks(const uint8_t* p, uint32_t bx, uint32_t by, uint32_t stride, uint32_t& first_x, uint32_t& first_y, mode_hist& hst)
	{
		uint32_t bad = 0;
		for (uint32_t y = 0; y < by; y++)
			for (uint32_t x = 0; x < bx; x++)
			{
				const uint8_t* b = p + ((size_t)y * stride + x) * 8;
				const etc_mode m = etc_block_mode(b);
				hst.m[m]++;
				if ((m <= cDifferential) && (strict_etc1_unpack_ok(b)))
					continue;
				if (!bad++)
				{
					first_x = x;
					first_y = y;
				}
			}
		return bad;
	}

	void expect_etc1_valid(const etc1_ctx& c, transcoder_texture_format fmt, const void* pBlocks, size_t size, uint32_t w, uint32_t h, uint32_t pitch)
	{
		if (fmt != ETC1)
			return;
		const uint32_t bx = (w + 3) / 4, by = (h + 3) / 4, stride = pitch ? pitch : bx;
		if ((!bx) || (!by) || (stride < bx) || ((uint64_t)((uint64_t)(by - 1) * stride + bx) * 8 > size))
		{
			case_fail("%s: a %ux%u output (%ux%u blocks, row pitch %u blocks) doesn't fit its %u byte buffer", where(c).c_str(), w, h, bx, by, stride, (uint32_t)size);
			return;
		}

		const uint8_t* p = static_cast<const uint8_t*>(pBlocks);
		uint32_t fx = 0, fy = 0;
		mode_hist hst;
		const uint32_t bad = scan_blocks(p, bx, by, stride, fx, fy, hst);
		if (bad)
		{
			// The first few bad blocks, with their mode and bytes.
			uint32_t shown = 0;
			for (uint32_t y = fy; (y < by) && (shown < 4); y++)
				for (uint32_t x = ((y == fy) ? fx : 0); (x < bx) && (shown < 4); x++)
				{
					const uint8_t* b = p + ((size_t)y * stride + x) * 8;
					const etc_mode m = etc_block_mode(b);
					const bool plain = (m <= cDifferential), unpack_ok = strict_etc1_unpack_ok(b);
					if ((plain) && (unpack_ok))
						continue;
					shown++;
					case_fail("%s: block (%u, %u) of %ux%u is not a plain ETC1 block: %s mode%s (%02X %02X %02X %02X %02X %02X %02X %02X)", where(c).c_str(), x, y, bx, by,
						mode_name(m), (plain != unpack_ok) ? (unpack_ok ? ", yet unpack_block(cETC1) succeeded" : ", and unpack_block(cETC1) failed on it") : "",
						b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
				}
			if (bad > shown)
				case_fail("%s: %u of the %u blocks are not plain ETC1 blocks", where(c).c_str(), bad, bx * by);
		}

		g_etc1.m_transcodes++;
		g_etc1.m_blocks += (uint64_t)bx * by;
		g_etc1.m_bad += bad;
		std::pair<uint64_t, mode_hist>& s = g_etc1.m_by_source[std::string(c.m_pSource) + " " + container_of(c.m_file)];
		s.first++;
		s.second.add(hst);
		g_etc1.m_flags.insert(c.m_flags);
		g_etc1.m_max_level = basisu::maximum<uint32_t>(g_etc1.m_max_level, (uint32_t)basisu::maximum(c.m_level, 0));
		g_etc1.m_max_layer = basisu::maximum<uint32_t>(g_etc1.m_max_layer, (uint32_t)basisu::maximum(c.m_layer, 0));
		g_etc1.m_max_face = basisu::maximum<uint32_t>(g_etc1.m_max_face, (uint32_t)basisu::maximum(c.m_face, 0));
	}

	const char* etc1_source_name(const input& in)
	{
		return (in.m_kind == container::cDDS) ? "DDS" : basis_get_tex_format_name(in.m_fmt);
	}

	void expect_etc1_valid(opened& o, api a, const xcode& x, const void* pBlocks, size_t size)
	{
		uint32_t w = 0, h = 0;
		if ((x.m_fmt == ETC1) && (o.dims(x.m_level, x.m_layer, x.m_face, w, h)))
			expect_etc1_valid({ o.m_in.m_name, api_name(a), etc1_source_name(o.m_in), x.m_flags, (int)x.m_level, (int)x.m_layer, (int)x.m_face }, x.m_fmt, pBlocks, size, w, h, x.m_pitch);
	}

	// The ETC2 rules on one level's color block histogram (summed over its layers/faces), for target ETC2 RGBA (its color halves) or ETC2 RGB.
	// etc1s: an ETC1S source. planar_required: a photo input at level 0 with default flags (see g_planar_inputs).
	static void expect_etc2_modes(const etc1_ctx& c, transcoder_texture_format target, bool etc1s, bool planar_required, const mode_hist& hst)
	{
		const char* pTarget = fmt_name(target);
		if ((hst.non_etc1()) && ((c.m_flags & cDecodeFlagsNoFullETC2Encoder) || (!g_have_etc2f)))
			case_fail("%s: %llu T/H/planar color blocks (modes %s) with %s: the ETC1 fallback (etc1f) must give plain ETC1 blocks only", where(c, pTarget).c_str(),
				(unsigned long long)hst.non_etc1(), hst.str().c_str(), g_have_etc2f ? "cDecodeFlagsNoFullETC2Encoder" : "BASISD_SUPPORT_FULL_ETC2_ENCODER=0");
		else if ((hst.non_etc1()) && (etc1s) && (!(c.m_flags & cDecodeFlagsETC1SHighQualityChromaFiltering)))
			case_fail("%s: %llu T/H/planar color blocks (modes %s) from ETC1S without cDecodeFlagsETC1SHighQualityChromaFiltering (which must pass the ETC1S blocks through)",
				where(c, pTarget).c_str(), (unsigned long long)hst.non_etc1(), hst.str().c_str());
		if ((planar_required) && (g_have_etc2f) && (!(c.m_flags & cDecodeFlagsNoFullETC2Encoder)) && (!hst.m[cPlanar]))
			case_fail("%s: no planar color block (modes %s): etc2f isn't active (a silent fallback to ETC1?)", where(c, pTarget).c_str(), hst.str().c_str());
	}

	// ---- Self-test: the checker on hand-built blocks (all builds) and on etc2f's own T/H/planar output (builds with etc2f)
	static void put_block(uint8_t* b, uint8_t r, uint8_t g, uint8_t bl, uint8_t b3)
	{
		b[0] = r; b[1] = g; b[2] = bl; b[3] = b3;
		b[4] = 0x5A; b[5] = 0xC3; b[6] = 0x96; b[7] = 0x3C;	// arbitrary selectors
	}

	// A differential channel byte: base5 in bits 7..3, delta3 (two's complement) in bits 2..0.
	static uint8_t diff_channel(int base5, int delta3) { return (uint8_t)((base5 << 3) | (delta3 & 7)); }

	static void self_test()
	{
		if (!case_begin("etc1/selftest"))
			return;

		// Byte 3 bit 1 is the diff bit, bit 0 the flip bit (Khronos Data Format spec, ETC1/ETC2 RGB layout).
		struct known { uint8_t m_r, m_g, m_b, m_b3; etc_mode m_mode; const char* m_pWhat; };
		const uint8_t diff = 2, diff_flip = 3, indiv = 0, indiv_flip = 1;
		const known s_known[] =
		{
			// Individual mode: any colors (even ones that would overflow in differential mode).
			{ 0xFF, 0x00, 0xF7, indiv, cIndividual, "individual, high colors" },
			{ 0x07, 0xFC, 0x83, (uint8_t)(indiv_flip | 0xFC), cIndividual, "individual, flip, table bits set" },
			// Differential, no overflow, incl. each edge (base + delta = 0 and 31).
			{ diff_channel(10, 3), diff_channel(31, -1), diff_channel(0, 0), diff, cDifferential, "differential" },
			{ diff_channel(28, 3), diff_channel(4, -4), diff_channel(31, 0), diff_flip, cDifferential, "differential, edges 31 / 0 / 31" },
			{ diff_channel(0, 0), diff_channel(0, 3), diff_channel(31, -4), (uint8_t)(diff | 0xFC), cDifferential, "differential, edges 0 / 3 / 27" },
			// T: red overflows (high or low), whatever green and blue do.
			{ diff_channel(30, 3), diff_channel(10, 0), diff_channel(10, 0), diff, cT, "T (red 30+3)" },
			{ diff_channel(0, -1), diff_channel(31, 3), diff_channel(0, -4), diff_flip, cT, "T (red 0-1, green and blue overflow too)" },
			{ diff_channel(31, 1), diff_channel(0, 0), diff_channel(0, 0), diff, cT, "T (red 31+1)" },
			// H: red fine, green overflows.
			{ diff_channel(5, 0), diff_channel(1, -4), diff_channel(5, 0), diff, cH, "H (green 1-4)" },
			{ diff_channel(31, 0), diff_channel(29, 3), diff_channel(0, -1), diff_flip, cH, "H (green 29+3, blue overflows too)" },
			// Planar: red and green fine, blue overflows.
			{ diff_channel(5, 0), diff_channel(5, 0), diff_channel(31, 1), diff, cPlanar, "planar (blue 31+1)" },
			{ diff_channel(0, 3), diff_channel(31, -4), diff_channel(2, -3), diff_flip, cPlanar, "planar (blue 2-3)" },
		};

		uint32_t rejected = 0, accepted = 0;
		for (const known& k : s_known)
		{
			uint8_t b[9];
			put_block(b, k.m_r, k.m_g, k.m_b, k.m_b3);
			const bool plain_expected = (k.m_mode <= cDifferential);
			uint8_t misaligned[9];
			memcpy(misaligned + 1, b, 8);
			if ((etc_block_mode(b) != k.m_mode) || (etc_block_mode(misaligned + 1) != k.m_mode))
				case_fail("selftest %s: get_etc2_rgb_block_mode() is %s, expected %s", k.m_pWhat, mode_name(etc_block_mode(b)), mode_name(k.m_mode));
			if (basisu::is_etc1_compatible_block(b) != plain_expected)
				case_fail("selftest %s: is_etc1_compatible_block() returned %d", k.m_pWhat, !plain_expected);
			if (strict_etc1_unpack_ok(b) != plain_expected)
				case_fail("selftest %s: unpack_block(cETC1) returned %d", k.m_pWhat, !plain_expected);
			(plain_expected ? accepted : rejected)++;
		}

		// The scan expect_etc1_valid() uses, end to end: a 12x8 texel image (3x2 blocks) at a row pitch of 4 blocks, plain ETC1 blocks except an
		// H block at (2, 1), with T and planar blocks in the pitch padding (not output, so ignored), must give exactly one bad block, at (2, 1).
		{
			uint8_t img[4 * 2 * 8];
			for (uint32_t i = 0; i < 8; i++)
				put_block(&img[i * 8], diff_channel(10, 1), diff_channel(20, -2), diff_channel(31, 0), diff);
			put_block(&img[(1 * 4 + 2) * 8], diff_channel(10, 1), diff_channel(0, -3), diff_channel(31, 0), diff);	// H
			put_block(&img[(0 * 4 + 3) * 8], diff_channel(30, 3), 0, 0, diff);	// T, padding
			put_block(&img[(1 * 4 + 3) * 8], 0, 0, diff_channel(31, 3), diff);	// planar, padding
			uint32_t bx = 0, by = 0;
			mode_hist hst;
			const uint32_t bad = scan_blocks(img, 3, 2, 4, bx, by, hst);
			if ((bad != 1) || (bx != 2) || (by != 1) || (hst.m[cH] != 1) || (hst.m[cDifferential] != 5))
				case_fail("selftest scan: %u bad blocks, the first at (%u, %u), modes %s; expected 1 at (2, 1), modes 0 5 0 1 0", bad, bx, by, hst.str().c_str());
		}

		uint32_t etc2f_blocks[cTotalModes] = {};
#if AT_HAVE_ETC2F
		// etc2f (high quality and default) on blocks with smooth gradients (planar), two clusters (T/H) and noise: the mode the helper sees must be
		// the one pack_etc2() reports, every T/H/planar block must be rejected, every ETC1 one accepted, and unpack_block(cETC1) must agree.
		uint32_t s = 0x2545F491u;
		basist::pack_etc1_etc2_state state;
		for (uint32_t i = 0; i < 3000; i++)
		{
			basist::color_rgba px[16];
			for (uint32_t t = 0; t < 16; t++)
			{
				s ^= s << 13; s ^= s >> 17; s ^= s << 5;
				const uint32_t x = t & 3, y = t >> 2, kind = i % 3;
				int r, g, bl;
				if (kind == 0)	// gradient
				{
					r = (int)((i * 37) % 160) + (int)x * (int)(i % 23) + (int)y * (int)(i % 11);
					g = (int)((i * 53) % 160) + (int)x * (int)(i % 7) + (int)y * (int)(i % 19);
					bl = (int)((i * 71) % 160) + (int)x * (int)(i % 13) + (int)y * (int)(i % 5);
				}
				else if (kind == 1)	// two clusters
				{
					const bool hi = ((s >> 8) & 1) != 0;
					r = hi ? (int)(i * 29 % 256) : (int)(i * 101 % 256);
					g = hi ? (int)(i * 43 % 256) : (int)(i * 7 % 256);
					bl = hi ? (int)(i * 13 % 256) : (int)(i * 59 % 256);
					r += (int)(s & 3); g += (int)((s >> 2) & 3); bl += (int)((s >> 4) & 3);
				}
				else	// noise
				{
					r = (int)(s & 255); g = (int)((s >> 8) & 255); bl = (int)((s >> 16) & 255);
				}
				px[t].set(r, g, bl, 255);	// clamps
			}
			uint8_t b[8];
			const uint32_t mode = etc2f::pack_etc2(b, px, state, (i & 1) != 0);
			const etc_mode m = etc_block_mode(b);
			const bool plain = basisu::is_etc1_compatible_block(b);
			if ((mode == etc2f::cModeETC1) != plain)
				case_fail("selftest etc2f block %u: pack_etc2() mode %u, is_etc1_compatible_block() %d (%s)", i, mode, plain, mode_name(m));
			else if (((mode == etc2f::cModeT) && (m != cT)) || ((mode == etc2f::cModeH) && (m != cH)) || ((mode == etc2f::cModePlanar) && (m != cPlanar)))
				case_fail("selftest etc2f block %u: pack_etc2() mode %u, get_etc2_rgb_block_mode() %s", i, mode, mode_name(m));
			if (strict_etc1_unpack_ok(b) != plain)
				case_fail("selftest etc2f block %u: unpack_block(cETC1) returned %d, is_etc1_compatible_block() %d", i, !plain, plain);
			etc2f_blocks[m]++;
		}
		if ((!etc2f_blocks[cT]) || (!etc2f_blocks[cH]) || (!etc2f_blocks[cPlanar]) || (!(etc2f_blocks[cIndividual] + etc2f_blocks[cDifferential])))
			case_fail("selftest: etc2f didn't make every mode (individual %u, differential %u, T %u, H %u, planar %u)", etc2f_blocks[0], etc2f_blocks[1],
				etc2f_blocks[2], etc2f_blocks[3], etc2f_blocks[4]);
#endif

		printf("ETC1VALID selftest: %u hand-built T/H/planar blocks rejected, %u individual/differential accepted, scan of a pitched image OK; etc2f blocks%s: "
			"individual %u, differential %u, T %u, H %u, planar %u\n", rejected, accepted, g_have_etc2f ? "" : " (none: no etc2f in this build)",
			etc2f_blocks[0], etc2f_blocks[1], etc2f_blocks[2], etc2f_blocks[3], etc2f_blocks[4]);
		case_end();
	}

	// ---- etc2f's hints: each hint-producing path's block must be plain ETC1 (the hint contract, see etc2f::pack_etc2())
	static void hints_check()
	{
		if (!case_begin("etc1/hints"))
			return;
		uint64_t uastc_blocks = 0, gray_blocks = 0, bad = 0;
		BASISU_NOTE_UNUSED(gray_blocks);
		auto check = [&](const uint8_t* b, const char* pWhat, uint64_t index)
		{
			if (basisu::is_etc1_compatible_block(b) && strict_etc1_unpack_ok(b))
				return;
			if (!bad++)
				case_fail("%s (block %llu): not a plain ETC1 block (%s mode: %02X %02X %02X %02X %02X %02X %02X %02X)", pWhat, (unsigned long long)index,
					mode_name(etc_block_mode(b)), b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
		};
		(void)check;	// (a build without UASTC and XUASTC checks nothing)

#if (!defined(BASISD_SUPPORT_UASTC) || BASISD_SUPPORT_UASTC)
		// UASTC LDR 4x4: the ETC1 block from its ETC1 hints (etc2f's hint for ETC2 RGBA's color half and ETC2 RGB), and from each channel (the gray
		// hint for ETC2 RGB from alpha: channel 3), for every block of every UASTC LDR 4x4 .basis input.
		for (const std::vector<input>* pList : { &g_inputs, &g_ll_inputs, &g_ext_inputs })
			for (const input& in : *pList)
			{
				if ((in.m_kind != container::cBasis) || (in.m_fmt != basis_tex_format::cUASTC_LDR_4x4) || (in.m_data.size() < sizeof(basis_file_header)))
					continue;
				const basis_file_header& h = *reinterpret_cast<const basis_file_header*>(in.m_data.data());
				const uint64_t file_size = in.m_data.size();
				if ((uint64_t)h.m_slice_desc_file_ofs + (uint64_t)h.m_total_slices * sizeof(basis_slice_desc) > file_size)
				{
					case_fail("%s: bad slice descs", in.m_name.c_str());
					continue;
				}
				const basis_slice_desc* pSlices = reinterpret_cast<const basis_slice_desc*>(in.m_data.data() + h.m_slice_desc_file_ofs);
				for (uint32_t s = 0; s < h.m_total_slices; s++)
				{
					if ((uint64_t)pSlices[s].m_file_ofs + (uint32_t)pSlices[s].m_file_size > file_size)
					{
						case_fail("%s slice %u: out of the file", in.m_name.c_str(), s);
						continue;
					}
					const uastc_block* pBlocks = reinterpret_cast<const uastc_block*>(in.m_data.data() + pSlices[s].m_file_ofs);
					const uint32_t n = pSlices[s].m_file_size / sizeof(uastc_block);
					for (uint32_t i = 0; i < n; i++)
					{
						unpacked_uastc_block u;
						color32 px[4][4];
						if ((!unpack_uastc(pBlocks[i], u, false)) || (!unpack_uastc(u, &px[0][0], false)))
						{
							case_fail("%s slice %u block %u: unpack_uastc() failed", in.m_name.c_str(), s, i);
							continue;
						}
						uint8_t hint[8];
						transcode_uastc_to_etc1(u, px, hint);
						check(hint, "transcode_uastc_to_etc1() (RGB)", uastc_blocks);
						for (uint32_t c = 0; c < 4; c++)
						{
							if (!transcode_uastc_to_etc1(pBlocks[i], hint, c))
								case_fail("%s slice %u block %u: transcode_uastc_to_etc1(channel %u) failed", in.m_name.c_str(), s, i, c);
							else
								check(hint, "transcode_uastc_to_etc1() (from a channel)", uastc_blocks);
						}
						uastc_blocks++;
					}
				}
			}
		if (!uastc_blocks)
			case_fail("no UASTC LDR 4x4 block was checked");

		// Corrupt data: random 16 byte UASTC blocks (each mode byte), so the hint fields come from arbitrary bits. Every block unpack_uastc() accepts
		// must give a plain ETC1 block too (the hint then can't be made non-ETC1 by file data).
		uint64_t random_blocks = 0;
		uint32_t mode_seen[TOTAL_UASTC_MODES + 1] = {};
		uint32_t rs = 0x2545F491u;
		for (uint32_t i = 0; i < 400000; i++)
		{
			uastc_block blk;
			for (uint32_t j = 0; j < 16; j++)
			{
				rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5;
				blk.m_bytes[j] = (uint8_t)(rs >> 7);
			}
			blk.m_bytes[0] = (uint8_t)((blk.m_bytes[0] & 0x80) | (i % 128));
			unpacked_uastc_block u;
			color32 px[4][4];
			if ((!unpack_uastc(blk, u, false)) || (!unpack_uastc(u, &px[0][0], false)))
				continue;
			mode_seen[basisu::minimum<uint32_t>(u.m_mode, TOTAL_UASTC_MODES)]++;
			uint8_t hint[8];
			transcode_uastc_to_etc1(u, px, hint);
			check(hint, "transcode_uastc_to_etc1() of a random block (RGB)", random_blocks);
			for (uint32_t c = 0; c < 4; c++)
				if (transcode_uastc_to_etc1(blk, hint, c))
					check(hint, "transcode_uastc_to_etc1() of a random block (from a channel)", random_blocks);
			random_blocks++;
		}
		// Every UASTC LDR mode must have been hit (else a tightened unpack_uastc() would make this vacuous).
		for (uint32_t m = 0; m < TOTAL_UASTC_MODES; m++)
			if (!mode_seen[m])
				case_fail("no random UASTC block of mode %u unpacked", m);
		uastc_blocks += random_blocks;
#endif

#if BASISD_SUPPORT_XUASTC
		// etc1f::pack_etc1_grayscale() (the gray hint for ETC2 RGB from alpha, XUASTC/ASTC/XUBC7/DDS sources): every solid gray, then generated gray
		// blocks (two levels, gradients, noise, at every spread).
		basist::pack_etc1_etc2_state st;
		uint8_t g[16], b[8];
		for (uint32_t v = 0; v < 256; v++)
		{
			memset(g, (int)v, 16);
			etc1f::pack_etc1_grayscale(b, g, st);
			check(b, "pack_etc1_grayscale() (solid)", gray_blocks++);
		}
		uint32_t s = 0x9E3779B9u;
		for (uint32_t i = 0; i < 200000; i++)
		{
			const uint32_t kind = i % 4, spread = 1 + (i / 4) % 256, base = ((i / 4) * 131) % 256;
			for (uint32_t t = 0; t < 16; t++)
			{
				s ^= s << 13; s ^= s >> 17; s ^= s << 5;
				int y;
				if (kind == 0)	// two levels
					y = (int)base + (((s >> 3) & 1) ? (int)spread : 0);
				else if (kind == 1)	// gradient
					y = (int)base + (int)((((t & 3) + (t >> 2)) * spread) / 6);
				else if (kind == 2)	// per subblock levels (left/right or top/bottom)
					y = (int)base + ((((i & 8) ? (t >> 3) : ((t & 3) >> 1)) != 0) ? (int)spread : -(int)spread);
				else	// noise around base
					y = (int)base + (int)(s % (2 * spread + 1)) - (int)spread;
				g[t] = (uint8_t)basisu::clamp<int>(y, 0, 255);
			}
			etc1f::pack_etc1_grayscale(b, g, st);
			check(b, "pack_etc1_grayscale()", gray_blocks++);
		}
#endif
		printf("ETC1VALID hints: %llu UASTC blocks (RGB + 4 channels; incl. random ones), %llu gray etc1f blocks, %llu not plain ETC1\n", (unsigned long long)uastc_blocks,
			(unsigned long long)gray_blocks, (unsigned long long)bad);
		case_end();
	}

	// ---- The transcodes of the generated inputs
	// The decode flag sets: every one api_test uses anywhere, plus the combinations that matter for etc2f (HQ with cDecodeFlagsNoFullETC2Encoder),
	// alpha (cDecodeFlagsTranscodeAlphaDataToOpaqueFormats), threading (cDecodeFlagsAllowJobPool, with a global job pool) and deblocking.
	// HQF: cDecodeFlagsHighQuality (the other sources' HQ paths) with cDecodeFlagsETC1SHighQualityChromaFiltering (ETC1S's chroma filter, which
	// re-encodes with etc2f); HQ and the chroma filter flag also on their own (ETC1S: HQ alone is the default output, the flag alone HQF's).
	static const uint32_t HQF = cDecodeFlagsHighQuality | cDecodeFlagsETC1SHighQualityChromaFiltering;
	static const uint32_t g_flag_sets[] =
	{
		0,
		HQF,
		cDecodeFlagsHighQuality,
		cDecodeFlagsETC1SHighQualityChromaFiltering,
		cDecodeFlagsNoFullETC2Encoder,
		HQF | cDecodeFlagsNoFullETC2Encoder,
		cDecodeFlagsTranscodeAlphaDataToOpaqueFormats,
		cDecodeFlagsTranscodeAlphaDataToOpaqueFormats | HQF,
		cDecodeFlagsTranscodeAlphaDataToOpaqueFormats | HQF | cDecodeFlagsNoFullETC2Encoder,
		cDecodeFlagsTranscodeAlphaDataToOpaqueFormats | HQF | cDecodeFlagsAllowJobPool,	// ETC1S: the alpha slice, threaded
		cDecodeFlagsAllowJobPool,
		cDecodeFlagsAllowJobPool | HQF,
		cDecodeFlagsAllowJobPool | HQF | cDecodeFlagsNoFullETC2Encoder,
		cDecodeFlagsNoDeblockFiltering,
		cDecodeFlagsForceDeblockFiltering,
		cDecodeFlagsForceDeblockFiltering | HQF,
		cDecodeFlagsDeprecatedNoETC1SChromaFiltering | HQF,
		cDecodeFlagsBC1ForbidThreeColorBlocks | HQF,
	};

	static bool etc2_flag_set(uint32_t flags)
	{
		return (flags == 0) || (flags == HQF) || (flags == cDecodeFlagsHighQuality) || (flags == cDecodeFlagsETC1SHighQualityChromaFiltering) ||
			(flags == cDecodeFlagsNoFullETC2Encoder) || (flags == (HQF | cDecodeFlagsNoFullETC2Encoder));
	}

	// Generated inputs whose default ETC2 RGBA and ETC2 RGB level 0 must have planar blocks: the ones where etc2f picks many (gcc x64: uastc_256x256 625 of
	// 4096, xuastc6x6_64x64 53 of 256, astc6x6_50x30 70 of 104; see the ETC1VALID lines with -v). Plain ASTC has no tracked file; the tracked
	// photos (tracked_file_modes()) cover XUASTC, XUBC7, UASTC and DDS with thousands. Tiny, flat, solid and ETC1S inputs aren't asserted.
	static const char* const g_planar_inputs[] = { "uastc_256x256.basis", "uastc_256x256.ktx2", "xuastc6x6_64x64.basis", "xuastc6x6_64x64.ktx2",
		"astc6x6_50x30.basis", "astc6x6_50x30.ktx2" };

	static bool planar_input(const std::string& name)
	{
		for (const char* p : g_planar_inputs)
			if (name == p)
				return true;
		return false;
	}

	// Does this ETC2 RGB transcode have to equal ETC1 RGB's output, byte for byte? (I2: cDecodeFlagsNoFullETC2Encoder, or a build without etc2f.
	// ETC1S: also the alpha slice, and without cDecodeFlagsETC1SHighQualityChromaFiltering; cDecodeFlagsHighQuality has no effect on ETC1S.)
	static bool etc2rgb_must_equal_etc1(bool etc1s, uint32_t flags, bool from_alpha)
	{
		if ((flags & cDecodeFlagsNoFullETC2Encoder) || (!g_have_etc2f))
			return true;
		return etc1s && ((from_alpha) || (!(flags & cDecodeFlagsETC1SHighQualityChromaFiltering)));
	}

	// One .basis file's slices through the low-level transcoders (like basisu_transcoder::transcode_image_level() calls them), in file
	// order (so ETC1S video P-frames see their previous frame). ETC1S and UASTC LDR 4x4: transcode_slice() with block_format::cETC1 too.
	// ETC2 RGB: transcode_image(cTFETC2_RGB) (equal to ETC1's when etc2rgb_must_equal_etc1()), and transcode_slice(block_format::cETC2_RGB), which
	// must equal transcode_image() (UASTC, XUASTC/ASTC, XUBC7) or ETC1S's transcode_slice(block_format::cETC1) (its alias).
	static void lowlevel_etc1(const input& in, uint32_t flags)
	{
		const uint8_t* p = in.m_data.data();
		const uint32_t size = in.m_data.size_u32();
		if (size < sizeof(basis_file_header))
			return;
		const basis_file_header& h = *reinterpret_cast<const basis_file_header*>(p);
		const bool etc1s = (in.m_fmt == basis_tex_format::cETC1S), has_alpha = (h.m_flags & cBASISHeaderFlagHasAlphaSlices) != 0;
		const bool video = (h.m_tex_type == cBASISTexTypeVideoFrames);
		const basis_slice_desc* pSlices = reinterpret_cast<const basis_slice_desc*>(p + h.m_slice_desc_file_ofs);

		// (Separate ETC1S objects per pass: each keeps its own video state.)
		basisu_lowlevel_etc1s_transcoder etc1s_t, etc1s_slice_t, etc1s_rgb_t, etc1s_rgb_slice_t, etc1s_rgba_t;
		basisu_lowlevel_uastc_ldr_4x4_transcoder uastc_t;
		basisu_lowlevel_xuastc_ldr_transcoder xuastc_t;
		basisu_lowlevel_xubc7_transcoder xubc7_t;
		if (etc1s)
		{
			for (basisu_lowlevel_etc1s_transcoder* pT : { &etc1s_t, &etc1s_slice_t, &etc1s_rgb_t, &etc1s_rgb_slice_t, &etc1s_rgba_t })
				if ((!pT->decode_palettes(h.m_total_endpoints, p + h.m_endpoint_cb_file_ofs, h.m_endpoint_cb_file_size, h.m_total_selectors,
					p + h.m_selector_cb_file_ofs, h.m_selector_cb_file_size)) || (!pT->decode_tables(p + h.m_tables_file_ofs, h.m_tables_file_size)))
				{
					case_fail("%s: the low-level ETC1S decode_palettes()/decode_tables() failed", in.m_name.c_str());
					return;
				}
		}

		for (uint32_t i = 0; i < h.m_total_slices; i++)
		{
			const basis_slice_desc& s = pSlices[i];
			if ((etc1s) && (has_alpha) && (s.m_flags & cSliceDescFlagsHasAlpha))
				continue;	// an ETC1S alpha slice: transcoded with its color slice (i - 1)
			if ((etc1s) && (has_alpha) && (i + 1 >= h.m_total_slices))
				break;
			const uint32_t nbx = s.m_num_blocks_x, nby = s.m_num_blocks_y, w = s.m_orig_width, hh = s.m_orig_height, level = s.m_level_index;
			const uint32_t units = out_units(ETC1, w, hh);
			guarded g;
			g.init((size_t)units * 8, 0xCD);
			bool ok = false;
			const char* pAPI = "ll_transcode_image";
			if (etc1s)
				ok = etc1s_t.transcode_image(ETC1, g.data(), units, p, size, nbx, nby, w, hh, level, s.m_file_ofs, s.m_file_size,
					has_alpha ? (uint32_t)pSlices[i + 1].m_file_ofs : 0, has_alpha ? (uint32_t)pSlices[i + 1].m_file_size : 0, flags, has_alpha, video);
			else if (in.m_fmt == basis_tex_format::cUASTC_LDR_4x4)
				ok = uastc_t.transcode_image(ETC1, g.data(), units, p, size, nbx, nby, w, hh, level, s.m_file_ofs, s.m_file_size, flags, has_alpha, video);
			else if (in.m_fmt == basis_tex_format::cXUBC7)
				ok = xubc7_t.transcode_image(in.m_fmt, ETC1, g.data(), units, p, size, nbx, nby, w, hh, level, s.m_file_ofs, s.m_file_size, flags, has_alpha, video);
			else
				ok = xuastc_t.transcode_image(in.m_fmt, (h.m_flags & cBASISHeaderFlagSRGB) != 0, ETC1, g.data(), units, p, size, nbx, nby, w, hh, level,
					s.m_file_ofs, s.m_file_size, flags, has_alpha, video);
			const etc1_ctx c = { in.m_name, pAPI, etc1_source_name(in), flags, (int)level, (int)(uint32_t)s.m_image_index, 0 };
			if (!g.guard_ok())
				case_fail("%s: wrote past the end of its output buffer", where(c).c_str());
			if (!ok)
				case_fail("%s: slice %u failed", where(c).c_str(), i);
			else
				expect_etc1_valid(c, ETC1, g.data(), g.m_size, w, hh);

			// transcode_slice() to block_format::cETC1. Alpha to opaque is transcode_image()'s job (it picks the slice), so transcode_slice() gets
			// the other flags.
			if ((etc1s) || (in.m_fmt == basis_tex_format::cUASTC_LDR_4x4))
			{
				guarded g2;
				g2.init((size_t)units * 8, 0xCD);
				const uint32_t sflags = flags & ~(uint32_t)cDecodeFlagsTranscodeAlphaDataToOpaqueFormats;
				const bool ok2 = etc1s ? etc1s_slice_t.transcode_slice(g2.data(), nbx, nby, p + s.m_file_ofs, s.m_file_size, block_format::cETC1, 8, false, h, s, 0, nullptr, false, nullptr, 0, sflags) :
					uastc_t.transcode_slice(g2.data(), nbx, nby, p + s.m_file_ofs, s.m_file_size, block_format::cETC1, 8, false, h, s, 0, nullptr, 0, -1, -1, sflags);
				const etc1_ctx c2 = { in.m_name, "ll_transcode_slice", etc1_source_name(in), sflags, (int)level, (int)(uint32_t)s.m_image_index, 0 };
				if (!g2.guard_ok())
					case_fail("%s: wrote past the end of its output buffer", where(c2).c_str());
				if (!ok2)
					case_fail("%s: transcode_slice(block_format::cETC1) of slice %u failed", where(c2).c_str(), i);
				else
					expect_etc1_valid(c2, ETC1, g2.data(), g2.m_size, w, hh);

				// ETC1S: transcode_slice(block_format::cETC2_RGB) is an alias of cETC1, byte for byte.
				if ((etc1s) && (ok2))
				{
					guarded g3;
					g3.init((size_t)units * 8, 0xCD);
					const bool ok3 = etc1s_rgb_slice_t.transcode_slice(g3.data(), nbx, nby, p + s.m_file_ofs, s.m_file_size, block_format::cETC2_RGB, 8, false, h, s, 0, nullptr, false, nullptr, 0, sflags);
					if ((!ok3) || (!g3.guard_ok()) || (!same(g3.payload(), g2.payload())))
						case_fail("%s: transcode_slice(block_format::cETC2_RGB) of slice %u failed, or isn't transcode_slice(block_format::cETC1)'s output", where(c2, "ETC2_RGB").c_str(), i);
				}
			}

			// transcode_image(cTFETC2_RGB), and the other classes' transcode_slice(block_format::cETC2_RGB).
			if (ok)
			{
				const bool from_alpha = has_alpha && ((flags & cDecodeFlagsTranscodeAlphaDataToOpaqueFormats) != 0);
				const etc1_ctx c3 = { in.m_name, pAPI, etc1_source_name(in), flags, (int)level, (int)(uint32_t)s.m_image_index, 0 };
				guarded gr;
				gr.init((size_t)units * 8, 0xCD);
				bool okr = false;
				const bool srgb = (h.m_flags & cBASISHeaderFlagSRGB) != 0;
				if (etc1s)
					okr = etc1s_rgb_t.transcode_image(ETC2RGB, gr.data(), units, p, size, nbx, nby, w, hh, level, s.m_file_ofs, s.m_file_size,
						has_alpha ? (uint32_t)pSlices[i + 1].m_file_ofs : 0, has_alpha ? (uint32_t)pSlices[i + 1].m_file_size : 0, flags, has_alpha, video);
				else if (in.m_fmt == basis_tex_format::cUASTC_LDR_4x4)
					okr = uastc_t.transcode_image(ETC2RGB, gr.data(), units, p, size, nbx, nby, w, hh, level, s.m_file_ofs, s.m_file_size, flags, has_alpha, video);
				else if (in.m_fmt == basis_tex_format::cXUBC7)
					okr = xubc7_t.transcode_image(in.m_fmt, ETC2RGB, gr.data(), units, p, size, nbx, nby, w, hh, level, s.m_file_ofs, s.m_file_size, flags, has_alpha, video);
				else
					okr = xuastc_t.transcode_image(in.m_fmt, srgb, ETC2RGB, gr.data(), units, p, size, nbx, nby, w, hh, level, s.m_file_ofs, s.m_file_size, flags, has_alpha, video);
				if ((!okr) || (!gr.guard_ok()))
					case_fail("%s: transcode_image(cTFETC2_RGB) of slice %u failed, or wrote past the end of its output buffer", where(c3, "ETC2_RGB").c_str(), i);
				else
				{
					if ((etc2rgb_must_equal_etc1(etc1s, flags, from_alpha && etc1s)) && (!same(gr.payload(), g.payload())))
						case_fail("%s: transcode_image(cTFETC2_RGB) of slice %u isn't ETC1_RGB's output", where(c3, "ETC2_RGB").c_str(), i);

					// I1: not from alpha, transcode_image(cTFETC2_RGBA)'s color halves (ETC1S: incl. the HQ chroma filter).
					if ((!from_alpha) && (basis_is_format_supported(ETC2, in.m_fmt)))
					{
						guarded ga;
						ga.init((size_t)units * 16, 0xCD);
						bool oka;
						if (etc1s)
							oka = etc1s_rgba_t.transcode_image(ETC2, ga.data(), units, p, size, nbx, nby, w, hh, level, s.m_file_ofs, s.m_file_size,
								has_alpha ? (uint32_t)pSlices[i + 1].m_file_ofs : 0, has_alpha ? (uint32_t)pSlices[i + 1].m_file_size : 0, flags, has_alpha, video);
						else if (in.m_fmt == basis_tex_format::cUASTC_LDR_4x4)
							oka = uastc_t.transcode_image(ETC2, ga.data(), units, p, size, nbx, nby, w, hh, level, s.m_file_ofs, s.m_file_size, flags, has_alpha, video);
						else if (in.m_fmt == basis_tex_format::cXUBC7)
							oka = xubc7_t.transcode_image(in.m_fmt, ETC2, ga.data(), units, p, size, nbx, nby, w, hh, level, s.m_file_ofs, s.m_file_size, flags, has_alpha, video);
						else
							oka = xuastc_t.transcode_image(in.m_fmt, srgb, ETC2, ga.data(), units, p, size, nbx, nby, w, hh, level, s.m_file_ofs, s.m_file_size, flags, has_alpha, video);
						bool same_half = oka && ga.guard_ok();
						for (uint32_t b = 0; same_half && (b < units); b++)
							same_half = !memcmp(gr.data() + (size_t)b * 8, ga.data() + (size_t)b * 16 + 8, 8);
						if (!same_half)
							case_fail("%s: transcode_image(cTFETC2_RGB) of slice %u isn't transcode_image(cTFETC2_RGBA)'s color halves (or that failed)", where(c3, "ETC2_RGB").c_str(), i);
					}
					if (!etc1s)
					{
						guarded gs;
						gs.init((size_t)units * 8, 0xCD);
						bool oks;
						if (in.m_fmt == basis_tex_format::cUASTC_LDR_4x4)
							oks = uastc_t.transcode_slice(gs.data(), nbx, nby, p + s.m_file_ofs, s.m_file_size, block_format::cETC2_RGB, 8, false, h, s, 0, nullptr, 0, -1, -1, flags);
						else if (in.m_fmt == basis_tex_format::cXUBC7)
							oks = xubc7_t.transcode_slice(in.m_fmt, gs.data(), nbx, nby, p + s.m_file_ofs, s.m_file_size, block_format::cETC2_RGB, 8, false, h, s, 0, nullptr, 0, -1, -1, flags);
						else
							oks = xuastc_t.transcode_slice(in.m_fmt, srgb, gs.data(), nbx, nby, p + s.m_file_ofs, s.m_file_size, block_format::cETC2_RGB, 8, false, h, s, 0, nullptr, 0, -1, -1, flags);
						if ((!oks) || (!gs.guard_ok()) || (!same(gs.payload(), gr.payload())))
							case_fail("%s: transcode_slice(block_format::cETC2_RGB) of slice %u failed, or isn't transcode_image(cTFETC2_RGB)'s output", where(c3, "ETC2_RGB").c_str(), i);
					}
				}
			}
		}
	}

	// Every level of o to target (ETC2 RGBA or ETC2 RGB; layers/faces in order) through its first API: the color block histograms per level, and
	// their rules.
	static void etc2_modes(const input& in, uint32_t flags, transcoder_texture_format target)
	{
		opened o(in);
		if ((!o.ok()) || (!o.supported(target)))
			return;
		const api a = o.apis()[0];
		const bool etc1s = (in.m_kind != container::cDDS) && (in.m_fmt == basis_tex_format::cETC1S);
		for (uint32_t level = 0; level < o.levels(); level++)
		{
			mode_hist hst;
			for (uint32_t layer = 0; layer < o.layers(); layer++)
				for (uint32_t face = 0; face < o.faces(); face++)
				{
					uint32_t w = 0, h = 0;
					xcode x;
					x.m_fmt = target;
					x.m_flags = flags;
					x.m_level = level; x.m_layer = layer; x.m_face = face;
					bytes out;
					if ((!o.dims(level, layer, face, w, h)) || (!run(o, a, x, out_units(target, w, h), out)))
					{
						case_fail("%s via %s, %s, decode flags %u: level %u layer %u face %u failed", in.m_name.c_str(), api_name(a), fmt_name(target), flags, level, layer, face);
						continue;
					}
					hst.add(hist_of(target, out));
				}
			const etc1_ctx c = { in.m_name, api_name(a), etc1_source_name(in), flags, (int)level, -1, -1 };
			expect_etc2_modes(c, target, etc1s, (!level) && (!flags) && (planar_input(in.m_name)), hst);
			vlog("  ETC1VALID modes %s %s flags %u level %u: I D T H P = %s\n", in.m_name.c_str(), fmt_name(target), flags, level, hst.str().c_str());
			g_etc2_by_source[std::string(fmt_name(target)) + ", " + etc1_source_name(in) + ", flags " + std::to_string(flags)].add(hst);
		}
	}

	// ---- cTFETC2_RGB's invariants (I1-I3), per input and flag set
	struct etc_img { uint32_t m_w = 0, m_h = 0, m_pitch = 0; bytes m_data; };

	// Every level/layer/face of in to fmt with flags through API a, in inputs_etc1()'s order, through a fresh opened object (so video frames are
	// decoded in order). pad: block formats' row pitch is the blocks per row + pad (0: tight).
	static bool all_images(const input& in, api a, transcoder_texture_format fmt, uint32_t flags, uint32_t pad, std::vector<etc_img>& out)
	{
		out.clear();
		opened o(in);
		if ((!o.ok()) || (!o.supported(fmt)))
			return false;
		for (uint32_t level = 0; level < o.levels(); level++)
			for (uint32_t layer = 0; layer < o.layers(); layer++)
				for (uint32_t face = 0; face < o.faces(); face++)
				{
					etc_img im;
					if (!o.dims(level, layer, face, im.m_w, im.m_h))
						return false;
					const uint32_t nbx = (im.m_w + 3) / 4, nby = (im.m_h + 3) / 4;
					const bool uncompressed = basis_transcoder_format_is_uncompressed(fmt);
					xcode x;
					x.m_fmt = fmt;
					x.m_flags = flags;
					x.m_level = level; x.m_layer = layer; x.m_face = face;
					x.m_pitch = (pad && !uncompressed) ? (nbx + pad) : 0;
					im.m_pitch = uncompressed ? im.m_w : (x.m_pitch ? x.m_pitch : nbx);
					const uint32_t units = x.m_pitch ? (x.m_pitch * nby) : out_units(fmt, im.m_w, im.m_h);
					if (!run(o, a, x, units, im.m_data))
						return false;
					out.push_back(std::move(im));
				}
		return true;
	}

	static bool src_has_alpha(const input& in)
	{
		if (in.m_kind == container::cDDS)
		{
			dds_transcoder d;
			return d.init(in.m_data.data(), in.m_data.size_u32()) && d.get_has_alpha();
		}
		if (in.m_kind == container::cKTX2)
		{
			ktx2_transcoder t;
			return t.init(in.m_data.data(), in.m_data.size_u32()) && (t.get_has_alpha() != 0);
		}
		basisu_transcoder t;
		basisu_file_info fi;
		return t.get_file_info(in.m_data.data(), in.m_data.size_u32(), fi) && fi.m_has_alpha_slices;
	}

	// The RGB SSE of an 8-byte ETC block vs. ref (16 RGBA pixels of a 4x4 block, clipped texels skipped: mask).
	static uint64_t etc_block_sse(const uint8_t* pBlock, const basisu::color_rgba* pRef, uint32_t mask)
	{
		basisu::color_rgba px[16];
		basisu::unpack_block(basisu::texture_format::cETC2_RGB, pBlock, px, false);
		uint64_t sse = 0;
		for (uint32_t i = 0; i < 16; i++)
			if (mask & (1u << i))
				for (uint32_t c = 0; c < 3; c++)
					sse += (uint64_t)basisu::squarei((int)px[i][c] - (int)pRef[i][c]);
		return sse;
	}

	// Per source: the blocks I3 (from alpha) / the UASTC hint guarantee checked, and how many were strictly better than ETC1_RGB's (etc2f active).
	static std::map<std::string, std::pair<uint64_t, uint64_t>> g_i3_by_source, g_hint_by_source;

	// I1-I3 for one input and flag set, per API (--quick: the first): see the file header. Also counts ETC2 RGB's modes (I4: unpack_block(cETC2_RGB)
	// of every block, in etc_block_sse()).
	static void etc2rgb_invariants(const input& in, uint32_t flags)
	{
		opened o(in);
		if (!o.ok())
			return;
		if (!o.supported(ETC2RGB))
		{
			if (o.supported(ETC1))
				case_fail("%s: ETC2_RGB is unsupported, ETC1_RGB is supported", in.m_name.c_str());
			return;
		}
		const bool etc1s = (in.m_kind != container::cDDS) && (in.m_fmt == basis_tex_format::cETC1S);
		const bool uastc = (in.m_kind != container::cDDS) && (in.m_fmt == basis_tex_format::cUASTC_LDR_4x4);
		const bool from_alpha = ((flags & cDecodeFlagsTranscodeAlphaDataToOpaqueFormats) != 0) && src_has_alpha(in);
		const bool must_equal = etc2rgb_must_equal_etc1(etc1s, flags, from_alpha && etc1s);
		const bool rgba_ok = o.supported(ETC2);
		std::vector<api> apis = o.apis();
		if (!g_opts.full())
			apis.resize(1);

		uint64_t i3_blocks = 0, i3_better = 0, hint_blocks = 0, hint_better = 0;
		for (api a : apis)
		{
			const bool first_api = (a == apis[0]);
			std::vector<etc_img> rgb, etc1, nofull;
			// (With cDecodeFlagsNoFullETC2Encoder in flags already, the NoFull output is rgb itself.)
			const bool have_nofull = (flags & cDecodeFlagsNoFullETC2Encoder) != 0;
			if ((!all_images(in, a, ETC2RGB, flags, 0, rgb)) || (!all_images(in, a, ETC1, flags, 0, etc1)) ||
				((!have_nofull) && (!all_images(in, a, ETC2RGB, flags | cDecodeFlagsNoFullETC2Encoder, 0, nofull))))
			{
				case_fail("%s via %s, flags %u: an ETC2_RGB/ETC1_RGB transcode failed", in.m_name.c_str(), api_name(a), flags);
				continue;
			}
			if (have_nofull)
				nofull = rgb;
			if ((rgb.size() != etc1.size()) || (rgb.size() != nofull.size()))
			{
				case_fail("%s via %s, flags %u: an ETC2_RGB/ETC1_RGB transcode failed", in.m_name.c_str(), api_name(a), flags);
				continue;
			}
			for (size_t i = 0; i < rgb.size(); i++)
			{
				const etc1_ctx c = { in.m_name, api_name(a), etc1_source_name(in), flags, -1, (int)i, -1 };
				// I2: with cDecodeFlagsNoFullETC2Encoder, ETC1_RGB's output (for every flag set, alpha included).
				if (!same(nofull[i].m_data, etc1[i].m_data))
					case_fail("%s (image %u): ETC2_RGB with cDecodeFlagsNoFullETC2Encoder isn't ETC1_RGB's output", where(c, "ETC2_RGB").c_str(), (uint32_t)i);
				// I2 (no etc2f), and ETC1S's two cases that pass the ETC1 blocks through: the alpha slice; the color slice without HQ or with NoFull.
				if ((must_equal) && (!same(rgb[i].m_data, etc1[i].m_data)))
					case_fail("%s (image %u): ETC2_RGB isn't ETC1_RGB's output (%s)", where(c, "ETC2_RGB").c_str(), (uint32_t)i,
						(etc1s && from_alpha) ? "an ETC1S alpha slice" : "the ETC1 fallback");
				// The ETC1S alpha slice: no T/H/planar block at all.
				if ((etc1s) && (from_alpha))
				{
					const mode_hist hst = hist_of(ETC2RGB, rgb[i].m_data);
					if (hst.non_etc1())
						case_fail("%s (image %u): %llu T/H/planar blocks from an ETC1S alpha slice", where(c, "ETC2_RGB").c_str(), (uint32_t)i, (unsigned long long)hst.non_etc1());
				}
			}

			// I1: not from alpha, the ETC2 RGBA color halves, block for block (tight); and the padded pitch gives the same blocks.
			if ((!from_alpha) && (rgba_ok))
			{
				std::vector<etc_img> rgba;
				if ((!all_images(in, a, ETC2, flags, 0, rgba)) || (rgba.size() != rgb.size()))
					case_fail("%s via %s, flags %u: an ETC2_RGBA transcode failed", in.m_name.c_str(), api_name(a), flags);
				else
					for (size_t i = 0; i < rgb.size(); i++)
					{
						const size_t n = rgb[i].m_data.size() / 8;
						bool ok = (rgba[i].m_data.size() == n * 16);
						for (size_t b = 0; ok && (b < n); b++)
							ok = !memcmp(&rgb[i].m_data[b * 8], &rgba[i].m_data[b * 16 + 8], 8);
						if (!ok)
							case_fail("%s via %s, ETC2_RGB, decode flags %u (image %u): the blocks aren't ETC2_RGBA's color halves", in.m_name.c_str(), api_name(a), flags, (uint32_t)i);
					}
			}
			if (first_api)
			{
				std::vector<etc_img> pad;
				if ((!all_images(in, a, ETC2RGB, flags, 3, pad)) || (pad.size() != rgb.size()))
					case_fail("%s via %s, flags %u: a padded ETC2_RGB transcode failed", in.m_name.c_str(), api_name(a), flags);
				else
					for (size_t i = 0; i < rgb.size(); i++)
					{
						const uint32_t nbx = (rgb[i].m_w + 3) / 4, nby = (rgb[i].m_h + 3) / 4;
						bool ok = true, pad_ok = true;
						for (uint32_t y = 0; (ok && pad_ok) && (y < nby); y++)
						{
							const uint8_t* pRow = &pad[i].m_data[(size_t)y * pad[i].m_pitch * 8];
							ok = !memcmp(pRow, &rgb[i].m_data[(size_t)y * nbx * 8], (size_t)nbx * 8);
							for (size_t k = (size_t)nbx * 8; pad_ok && (k < (size_t)pad[i].m_pitch * 8); k++)
								pad_ok = (pRow[k] == 0xCD);
						}
						if (!ok)
							case_fail("%s via %s, ETC2_RGB, decode flags %u (image %u): the padded pitch (%u blocks) gives other blocks", in.m_name.c_str(), api_name(a), flags, (uint32_t)i, pad[i].m_pitch);
						else if (!pad_ok)
							case_fail("%s via %s, ETC2_RGB, decode flags %u (image %u): the padded pitch (%u blocks) clobbered 0xCD trailing blocks", in.m_name.c_str(), api_name(a), flags, (uint32_t)i, pad[i].m_pitch);
					}
			}

			// I3 (from alpha, not ETC1S) and UASTC's hint guarantee (not from alpha): per block, ETC2_RGB's RGB SSE <= ETC1_RGB's vs. the RGBA32 output
			// (its alpha as gray from alpha). Only where etc2f runs (else I2 above makes them equal).
			const bool i3 = (!etc1s) && (from_alpha);
			if ((first_api) && (g_have_etc2f) && (!(flags & cDecodeFlagsNoFullETC2Encoder)) && ((i3) || (uastc)))
			{
				std::vector<etc_img> ref;
				if ((!all_images(in, a, transcoder_texture_format::cTFRGBA32, flags & ~(uint32_t)cDecodeFlagsTranscodeAlphaDataToOpaqueFormats, 0, ref)) || (ref.size() != rgb.size()))
				{
					case_fail("%s via %s, flags %u: the RGBA32 reference transcode failed", in.m_name.c_str(), api_name(a), flags);
					continue;
				}
				for (size_t i = 0; i < rgb.size(); i++)
				{
					const uint32_t w = rgb[i].m_w, h = rgb[i].m_h, nbx = (w + 3) / 4, nby = (h + 3) / 4;
					for (uint32_t by = 0; by < nby; by++)
						for (uint32_t bx = 0; bx < nbx; bx++)
						{
							basisu::color_rgba px[16];
							uint32_t mask = 0;
							for (uint32_t y = 0; y < 4; y++)
								for (uint32_t x = 0; x < 4; x++)
								{
									const uint32_t xx = bx * 4 + x, yy = by * 4 + y;
									if ((xx >= w) || (yy >= h))
										continue;
									mask |= 1u << (x + y * 4);
									const uint8_t* s = &ref[i].m_data[((size_t)yy * w + xx) * 4];
									px[x + y * 4].set(i3 ? s[3] : s[0], i3 ? s[3] : s[1], i3 ? s[3] : s[2], 255);
								}
							const size_t b = (size_t)by * nbx + bx;
							const uint64_t e2 = etc_block_sse(&rgb[i].m_data[b * 8], px, mask), e1 = etc_block_sse(&etc1[i].m_data[b * 8], px, mask);
							// (Clipped texels of an edge block aren't in the SSE, so only whole blocks are held to it.)
							if ((e2 > e1) && (mask == 0xFFFF))
							{
								case_fail("%s via %s, ETC2_RGB, decode flags %u (image %u) block %u,%u: RGB SSE %llu > ETC1_RGB's %llu vs. %s", in.m_name.c_str(), api_name(a), flags,
									(uint32_t)i, bx, by, (unsigned long long)e2, (unsigned long long)e1, i3 ? "(a,a,a)" : "the RGBA32 output");
								bx = nbx; by = nby;
							}
							(i3 ? i3_blocks : hint_blocks)++;
							(i3 ? i3_better : hint_better) += (e2 < e1);
						}
				}
			}
		}
		// Keyed by source, container and HQ (not per file: a few files legitimately have no better block).
		const std::string key = std::string(etc1_source_name(in)) + " " + container_of(in.m_name) + ((flags & cDecodeFlagsHighQuality) ? ", HQ" : "");
		if (i3_blocks)
		{
			std::pair<uint64_t, uint64_t>& s = g_i3_by_source[key];
			s.first += i3_blocks;
			s.second += i3_better;
		}
		if (hint_blocks)
		{
			std::pair<uint64_t, uint64_t>& s = g_hint_by_source[key];
			s.first += hint_blocks;
			s.second += hint_better;
		}
		if (i3_blocks || hint_blocks)
			vlog("  ETC1VALID etc2rgb %s flags %u: from alpha %llu blocks (%llu better than ETC1_RGB), UASTC hint %llu blocks (%llu better)\n", in.m_name.c_str(), flags,
				(unsigned long long)i3_blocks, (unsigned long long)i3_better, (unsigned long long)hint_blocks, (unsigned long long)hint_better);
	}

	static void inputs_etc1(const input& in)
	{
		opened o(in);
		if ((!o.ok()) || (!o.supported(ETC1)))
			return;

		for (uint32_t flags : g_flag_sets)
		{
			// --quick: the threading inputs only with the job pool, whose split into tasks they exist for, and default flags.
			if ((!g_opts.full()) && (in.m_thread_input) && (!(flags & cDecodeFlagsAllowJobPool)) && (flags))
				continue;
			if (!case_begin("etc1/%s/%u", in.m_name.c_str(), flags))
				continue;
			// --quick: the container's first API (the others share its transcode; the other groups' hooks check them at flags 0); --full: every API.
			std::vector<api> apis = o.apis();
			if (!g_opts.full())
				apis.resize(1);
			for (api a : apis)
			{
				std::unique_ptr<opened> pFresh(in.m_video ? new opened(in) : nullptr);	// video: frames in order from frame 0, whatever ran before
				opened& oo = pFresh ? *pFresh : o;
				for (uint32_t level = 0; level < oo.levels(); level++)
					for (uint32_t layer = 0; layer < oo.layers(); layer++)
						for (uint32_t face = 0; face < oo.faces(); face++)
						{
							uint32_t w = 0, h = 0;
							if (!oo.dims(level, layer, face, w, h))
							{
								case_fail("%s: no level %u layer %u face %u", in.m_name.c_str(), level, layer, face);
								continue;
							}
							xcode x;
							x.m_fmt = ETC1;
							x.m_flags = flags;
							x.m_level = level; x.m_layer = layer; x.m_face = face;
							bytes out;
							// run() checks the output (expect_etc1_valid()).
							if (!run(oo, a, x, out_units(ETC1, w, h), out))
								case_fail("%s via %s, ETC1_RGB, decode flags %u: level %u layer %u face %u failed", in.m_name.c_str(), api_name(a), flags, level, layer, face);
						}
			}
			if (in.m_kind == container::cBasis)
				lowlevel_etc1(in, flags);
			etc2rgb_invariants(in, flags);
			if (etc2_flag_set(flags))
			{
				etc2_modes(in, flags, ETC2);
				etc2_modes(in, flags, ETC2RGB);
			}
			case_end();
		}
	}

	// ---- The tracked test_files: per level mode histograms against test_files/api_test_etc2_mode_goldens.txt
	static const char* const g_mode_files[] = { "kodim01.ktx2", "kodim23.ktx2", "lake_xuastc_arith.ktx2", "lake_xuastc_zstd.ktx2", "kodim01.dds", "texarray_alpha_0.dds", "uastc_kodim23_256.ktx2" };
	static const char* const g_mode_goldens_name = "api_test_etc2_mode_goldens.txt";
	static std::string g_mode_out;	// --golden-write: the rows of this run
	static bool g_mode_write_ok = false;

	static std::string mode_goldens_path()
	{
		if (g_opts.m_golden.size())
		{
			const size_t p = g_opts.m_golden.find_last_of("/\\");
			return ((p == std::string::npos) ? std::string(".") : g_opts.m_golden.substr(0, p)) + "/" + g_mode_goldens_name;
		}
		const std::string dir = test_files_dir();
		return dir.size() ? (dir + "/" + g_mode_goldens_name) : std::string();
	}

	// One tracked file to fmt with flags: per level histograms (summed over layers/faces), serial and (--full) with the job pool (must be byte identical).
	static bool file_modes(const char* pFile, bool dds, ktx2_transcoder& k, dds_transcoder& d, transcoder_texture_format fmt, uint32_t flags, std::vector<mode_hist>& levels)
	{
		const uint32_t num_levels = dds ? d.get_levels() : k.get_levels(), layers = basisu::maximum<uint32_t>(dds ? d.get_layers() : k.get_layers(), 1);
		const uint32_t faces = dds ? d.get_faces() : k.get_faces();
		levels.assign(num_levels, mode_hist());
		for (uint32_t level = 0; level < num_levels; level++)
			for (uint32_t layer = 0; layer < layers; layer++)
				for (uint32_t face = 0; face < faces; face++)
				{
					ktx2_image_level_info info;
					if (!(dds ? d.get_image_level_info(info, level, layer, face) : k.get_image_level_info(info, level, layer, face)))
						return false;
					const uint32_t units = out_units(fmt, info.m_orig_width, info.m_orig_height);
					bytes out[2];
					for (uint32_t t = 0; t < (g_opts.full() ? 2u : 1u); t++)
					{
						const uint32_t f = t ? (flags | cDecodeFlagsAllowJobPool) : flags;
						out[t].resize((size_t)units * unit_bytes(fmt));
						if (!(dds ? d.transcode_image_level(level, layer, face, out[t].data(), units, fmt, f) : k.transcode_image_level(level, layer, face, out[t].data(), units, fmt, f)))
							return false;
					}
					if ((g_opts.full()) && (!same(out[0], out[1])))
						case_fail("level %u layer %u face %u: the output with cDecodeFlagsAllowJobPool differs from the serial output", level, layer, face);
					levels[level].add(hist_of(fmt, out[0]));
					expect_etc1_valid({ pFile, dds ? "dds" : "ktx2", dds ? "DDS" : basis_get_tex_format_name(k.get_basis_tex_format()), flags,
						(int)level, (int)layer, (int)face }, fmt, out[0].data(), out[0].size(), info.m_orig_width, info.m_orig_height);
				}
		return true;
	}

	static void tracked_file_modes()
	{
		const std::string data_dir = test_files_dir(), path = mode_goldens_path();
		if ((!data_dir.size()) || (!path.size()))
		{
			if (!g_opts.m_list)
				setup_fail("test_files/%s not found in ., .. or <exe dir>/.. (the etc1 group's mode goldens need the tracked files)", g_mode_files[0]);
			return;
		}

		// "<file> <target> <flags> <level>" -> "<individual> <differential> <T> <H> <planar>"
		std::map<std::string, std::string> expected;
		bytes text;
		const bool have_file = basisu::read_file_to_vec(path.c_str(), text) && text.size();
		if ((!have_file) && (!g_opts.m_golden_write) && (!g_opts.m_list))
		{
			setup_fail("the mode goldens file %s can't be read (--golden-write writes it)", path.c_str());
			return;
		}
		const std::string all = std::string((const char*)text.data(), text.size()) + "\n";
		for (size_t a = 0, b; (have_file) && ((b = all.find('\n', a)) != std::string::npos); a = b + 1)
		{
			std::string line = all.substr(a, b - a);
			if ((line.size()) && (line.back() == '\r'))
				line.pop_back();
			if ((!line.size()) || (line[0] == '#'))
				continue;
			size_t p = 0;
			for (uint32_t i = 0; (i < 4) && (p != std::string::npos); i++)
				p = line.find(' ', p + (i ? 1 : 0));
			if (p == std::string::npos)
			{
				setup_fail("bad line in %s: %s", path.c_str(), line.c_str());
				return;
			}
			// (A second row for a key would silently replace the first.)
			if (!expected.emplace(line.substr(0, p), line.substr(p + 1)).second)
			{
				setup_fail("duplicate line in %s: %s", path.c_str(), line.c_str());
				return;
			}
		}

		g_mode_out = "# basisu_api_test ETC1/ETC2 RGB block mode goldens (basisu_api_test --golden-write <api_test_goldens.txt> writes this file next to it):\n"
			"# <file> <target> <decode flags> <level> <individual> <differential> <T> <H> <planar> - the color blocks of every layer/face of the level.\n"
			"# ETC2_RGBA and ETC2_RGB rows without cDecodeFlagsNoFullETC2Encoder: a build without etc2f (BASISD_SUPPORT_FULL_ETC2_ENCODER=0) must match the row with it.\n";
		uint32_t used = 0, exempt = 0;
		bool all_cases = true;
		for (const char* pFile : g_mode_files)
		{
			bytes data;
			if (!basisu::read_file_to_vec((data_dir + "/" + pFile).c_str(), data) || (!data.size()))
			{
				setup_fail("tracked file %s/%s can't be read", data_dir.c_str(), pFile);
				continue;
			}
			const bool dds = strstr(pFile, ".dds") != nullptr;
			ktx2_transcoder k;
			dds_transcoder d;
			if (!(dds ? (d.init(data.data(), data.size_u32()) && d.start_transcoding()) : (k.init(data.data(), data.size_u32()) && k.start_transcoding())))
			{
				setup_fail("%s: init()/start_transcoding() failed", pFile);
				continue;
			}
			const bool etc1s = (!dds) && (k.get_basis_tex_format() == basis_tex_format::cETC1S);
			// texarray_alpha_0.dds' color blocks are nearly all solid, which etc2f encodes as planar only when no other solid block is strictly better
			// (here every one is a gray or has a strictly better ETC1 block), so it has no planar rule.
			const bool solid_file = !strcmp(pFile, "texarray_alpha_0.dds");
			// (ETC1S with cDecodeFlagsETC1SHighQualityChromaFiltering: the ETC1S chroma filter, whose ETC2_RGBA color halves and ETC2_RGB blocks are
			// etc2f's, so T/H/planar are fine there. ETC1S's cDecodeFlagsHighQuality rows equal its flag 0 rows: HQ has no effect on ETC1S.)
			std::vector<uint32_t> flag_sets = { 0, cDecodeFlagsHighQuality, cDecodeFlagsNoFullETC2Encoder, cDecodeFlagsHighQuality | cDecodeFlagsNoFullETC2Encoder };
			if (etc1s)
			{
				flag_sets.push_back(cDecodeFlagsETC1SHighQualityChromaFiltering);
				flag_sets.push_back(cDecodeFlagsETC1SHighQualityChromaFiltering | cDecodeFlagsNoFullETC2Encoder);
			}
			// --quick: ETC2_RGBA and ETC2_RGB with default flags only (the planar rule and its golden rows), serial, of one file per source format (the
			// generated inputs check every rule on every source in --quick too).
			const bool full_only_file = (!strcmp(pFile, "lake_xuastc_zstd.ktx2")) || (!strcmp(pFile, "texarray_alpha_0.dds"));
			if ((!g_opts.full()) && (full_only_file))
				continue;
			if (!g_opts.full())
				flag_sets.assign(1, 0U);

			std::map<uint32_t, std::vector<mode_hist>> rgba_levels;	// flags -> ETC2_RGBA's per level histograms (A37: ETC2_RGB's must equal them)
			for (transcoder_texture_format fmt : { ETC1, ETC2, ETC2RGB })
			{
				if ((!g_opts.full()) && (fmt == ETC1))
					continue;
				if (!(dds ? d.is_transcode_format_supported(fmt) : basis_is_format_supported(fmt, k.get_basis_tex_format())))
				{
					// A target compiled out on purpose (ETC2 RGBA from ETC1S without EAC A8): its rows are exempt from etc1/modes/all_rows_used.
					if ((g_opts.full()) && (golden_target_compiled_out(fmt, etc1s)))
					{
						const std::string prefix = std::string(pFile) + " " + fmt_name(fmt) + " ";
						for (const auto& e : expected)
							exempt += (e.first.compare(0, prefix.size(), prefix) == 0);
					}
					continue;
				}
				for (uint32_t flags : flag_sets)
				{
					if (!case_begin("etc1/modes/%s/%s/%u", pFile, fmt_name(fmt), flags))
					{
						all_cases = false;
						continue;
					}
					std::vector<mode_hist> levels;
					if (!file_modes(pFile, dds, k, d, fmt, flags, levels))
						case_fail("a transcode failed");
					// ETC2 RGB is ETC2 RGBA's color half (these flag sets have no alpha flag): the same histograms.
					if (fmt == ETC2)
						rgba_levels[flags] = levels;
					else if ((fmt == ETC2RGB) && (rgba_levels.count(flags)) && (!(rgba_levels[flags] == levels)))
						case_fail("the ETC2_RGB mode histograms differ from the ETC2_RGBA color half's");
					// A build without etc2f: ETC2 RGBA and ETC2 RGB rows without cDecodeFlagsNoFullETC2Encoder are compared with the rows with it.
					const uint32_t key_flags = ((!g_have_etc2f) && ((fmt == ETC2) || (fmt == ETC2RGB))) ? (flags | cDecodeFlagsNoFullETC2Encoder) : flags;
					for (uint32_t level = 0; level < levels.size(); level++)
					{
						char key[256];
						snprintf(key, sizeof(key), "%s %s %u %u", pFile, fmt_name(fmt), flags, level);
						char lookup[256];
						snprintf(lookup, sizeof(lookup), "%s %s %u %u", pFile, fmt_name(fmt), key_flags, level);
						const std::string got = levels[level].str();
						g_mode_out += std::string(key) + " " + got + "\n";
						vlog("  ETC1VALID modes %s: I D T H P = %s\n", key, got.c_str());
						if ((fmt == ETC2) || (fmt == ETC2RGB))
						{
							expect_etc2_modes({ pFile, dds ? "dds" : "ktx2", dds ? "DDS" : basis_get_tex_format_name(k.get_basis_tex_format()), flags, (int)level, -1, -1 },
								fmt, etc1s, (!level) && (!flags) && (!etc1s) && (!solid_file), levels[level]);
							g_etc2_by_source[std::string(fmt_name(fmt)) + ", " + (dds ? "DDS" : basis_get_tex_format_name(k.get_basis_tex_format())) + " (tracked), flags " +
								std::to_string(flags)].add(levels[level]);
						}
						if (g_opts.m_golden_write)
							continue;
						auto it = expected.find(lookup);
						if (it == expected.end())
							case_fail("no mode golden row for \"%s\" (got %s)", lookup, got.c_str());
						else
						{
							if (key_flags == flags)
								used++;
							// The mode choice follows the encoders' float math: an x87/FMA build is checked by the golden rows' PSNR instead (--golden-dump).
							if (it->second != got)
								case_expected_diff("modes of \"%s\": got %s, golden %s (individual differential T H planar)", lookup, got.c_str(), it->second.c_str());
						}
					}
					case_end();
				}
			}
		}

		// Every row must still be produced (unless a filter left cases out). A build without etc2f uses the cDecodeFlagsNoFullETC2Encoder ETC2 RGBA and
		// ETC2 RGB rows twice and the others not at all, so it only checks its own count.
		// (--list lists it; --case/--filter can't run it alone, since it needs every other mode case.)
		if ((g_opts.full()) && (!g_opts.m_golden_write) && ((g_opts.m_list) || ((all_cases) && (!g_opts.m_filter.size()) && (!g_opts.m_case.size()))) && (g_have_etc2f) &&
			(case_begin("etc1/modes/all_rows_used")))
		{
			if (used + exempt != expected.size())
				case_fail("%u of the %u rows in %s were used (%u exempt: compiled out)", used, (uint32_t)expected.size(), path.c_str(), exempt);
			case_end();
		}
		g_mode_write_ok = all_cases;
	}

	// ---- Solid blocks (etc1/solid/...): a 4x4 block whose 16 pixels have one RGB color must be encoded as a block that decodes to one color.
	// For ETC2 that rules out a sloped plane: only planar with O=H=V, single selector ETC1 and single paint T (or H) blocks qualify.

	// The color an 8-byte ETC1/ETC2 RGB block decodes to, if all 16 of its pixels are equal.
	static bool decodes_solid(const uint8_t* pBlock, basisu::color_rgba& c)
	{
		basisu::color_rgba px[16];
		if (!basisu::unpack_etc2_rgb(pBlock, px))
			return false;
		for (uint32_t i = 1; i < 16; i++)
			if ((px[i].r != px[0].r) || (px[i].g != px[0].g) || (px[i].b != px[0].b))
				return false;
		c = px[0];
		return true;
	}

#if AT_HAVE_ETC2F
	static uint32_t rgb_err(const basisu::color_rgba& a, int r, int g, int b)
	{
		return (uint32_t)(basisu::squarei(a.r - r) + basisu::squarei(a.g - g) + basisu::squarei(a.b - b));
	}

	// The per pixel error of planar O=H=V for a solid color (6/7/6 bits, rounded like etc2f).
	static uint32_t const_planar_err(int r, int g, int b)
	{
		const int r6 = (r * 63 + 127) / 255, g7 = (g * 127 + 127) / 255, b6 = (b * 63 + 127) / 255;
		return (uint32_t)(basisu::squarei(((r6 << 2) | (r6 >> 4)) - r) + basisu::squarei(((g7 << 1) | (g7 >> 6)) - g) + basisu::squarei(((b6 << 2) | (b6 >> 4)) - b));
	}
#endif

	// etc1/solid/selftest: the real-time encoders directly, on solid colors.
	// - Every gray: etc1f's block is an exact plain ETC1 solid block, and etc2f's (no hint, both presets) is the same block.
	// - etc2f (no hint, default and high quality) on a walk over the 2^24 colors ((i * 0x9E3779B1) mod 2^24 for i < N, a permutation; N = 4096
	//   --quick, 65536 --full, all 2^24 --extended): a solid block whose error is never above planar O=H=V's, or above etc1f's solid block's; the
	//   mode it returns is the block's.
	// - On every 61st of those colors (--quick and --full: every one), the memo and pack_etc1_etc2_state sharing: a long-lived state and a
	//   repeated call (a memo hit) give the same block and mode; on one state shared by both encoders, pack_etc2() then pack_etc1() gives the same
	//   plain ETC1 block as a fresh state, and pack_etc1() then pack_etc2() the same block as a fresh state.
	static void solid_self_test()
	{
		if (!case_begin("etc1/solid/selftest"))
			return;
#if AT_HAVE_ETC2F
		uint32_t fails = 0;
		auto fail = [&](const char* pWhat, uint32_t hq, uint32_t c)
		{
			if (fails++ < 8)
				case_fail("color %06X (r %u g %u b %u)%s: %s", c, c & 255, (c >> 8) & 255, c >> 16, hq ? ", high quality" : "", pWhat);
		};

		for (uint32_t v = 0; v < 256; v++)
		{
			basist::color_rgba px[16];
			for (uint32_t i = 0; i < 16; i++)
				px[i].set(v, v, v, 255);
			uint8_t e1[8];
			basist::pack_etc1_etc2_state st1;
			basist::etc1f::pack_etc1(e1, px, st1);
			basisu::color_rgba c;
			if ((!decodes_solid(e1, c)) || (rgb_err(c, v, v, v)) || (!basisu::is_etc1_compatible_block(e1)))
				fail("etc1f's gray block isn't an exact plain ETC1 solid block", 0, v | (v << 8) | (v << 16));
			for (uint32_t hq = 0; hq < 2; hq++)
			{
				uint8_t e2[8];
				basist::pack_etc1_etc2_state st2;
				if ((basist::etc2f::pack_etc2(e2, px, st2, hq != 0) != basist::etc2f::cModeETC1) || (memcmp(e1, e2, 8)))
					fail("etc2f's gray block isn't etc1f's", hq, v | (v << 8) | (v << 16));

				// ETC2 RGB from alpha's path: etc1f::pack_etc1_grayscale()'s block of 16 v's, then etc2f on (v,v,v) with that block as its hint, aliased
				// to the output and on the same state (like the transcoder): the exact solid hint must be kept, byte for byte.
				uint8_t g8[16], e3[8], hint[8];
				memset(g8, (int)v, sizeof(g8));
				basist::pack_etc1_etc2_state st3;
				basist::etc1f::pack_etc1_grayscale(e3, g8, st3);
				memcpy(hint, e3, 8);
				const uint32_t mode3 = basist::etc2f::pack_etc2(e3, px, st3, hq != 0, e3);
				basisu::color_rgba c3;
				if ((mode3 != basist::etc2f::cModeETC1) || (memcmp(e3, hint, 8)) || (!decodes_solid(e3, c3)) || (rgb_err(c3, v, v, v)))
					fail("etc2f with pack_etc1_grayscale()'s gray hint (from alpha) isn't that exact solid hint", hq, v | (v << 8) | (v << 16));
			}
		}

		const uint32_t n = g_opts.extended() ? (1U << 24) : (g_opts.full() ? 65536U : 4096U), memo_every = g_opts.extended() ? 61 : 1;
		uint64_t sse[2] = {}, modes[2][4] = {};
		basist::pack_etc1_etc2_state shared[2];
		for (uint32_t i = 0; i < n; i++)
		{
			const uint32_t c = (i * 0x9E3779B1U) & 0xFFFFFF;
			const int r = c & 255, g = (c >> 8) & 255, b = c >> 16;
			basist::color_rgba px[16];
			for (uint32_t k = 0; k < 16; k++)
				px[k].set(r, g, b, 255);

			uint8_t e1[8];
			basist::pack_etc1_etc2_state st1;
			basist::etc1f::pack_etc1(e1, px, st1);
			basisu::color_rgba c1(0, 0, 0, 0);
			const bool e1_solid = decodes_solid(e1, c1);
			if ((!e1_solid) || (!basisu::is_etc1_compatible_block(e1)))
				fail("etc1f's block isn't a plain ETC1 solid block", 0, c);
			const uint32_t planar = const_planar_err(r, g, b);

			for (uint32_t hq = 0; hq < 2; hq++)
			{
				uint8_t e2[8];
				basist::pack_etc1_etc2_state st2;
				const uint32_t mode = basist::etc2f::pack_etc2(e2, px, st2, hq != 0);
				basisu::color_rgba c2;
				if (!decodes_solid(e2, c2))
				{
					fail("pack_etc2(): not a solid block", hq, c);
					continue;
				}
				const uint32_t e = rgb_err(c2, r, g, b);
				if (e > planar)
					fail("pack_etc2(): error above planar O=H=V's", hq, c);
				if ((e1_solid) && (e > rgb_err(c1, r, g, b)))
					fail("pack_etc2(): error above etc1f's solid block's", hq, c);
				const etc_mode m = etc_block_mode(e2);
				static const etc_mode s_expected[4] = { cIndividual, cPlanar, cT, cH };
				if ((mode > 3) || ((m != s_expected[mode]) && ((mode != basist::etc2f::cModeETC1) || (m != cDifferential))))
					fail("pack_etc2(): the returned mode isn't the block's", hq, c);
				sse[hq] += 16 * e;
				modes[hq][mode & 3]++;

				if (i % memo_every)
					continue;

				// The memo: a long-lived state (the same block), and a repeat on it (a memo hit for a non-gray color)
				uint8_t e2s[8], e2r[8];
				const uint32_t mode_s = basist::etc2f::pack_etc2(e2s, px, shared[hq], hq != 0);
				const uint32_t mode_r = basist::etc2f::pack_etc2(e2r, px, shared[hq], hq != 0);
				if ((memcmp(e2, e2s, 8)) || (memcmp(e2, e2r, 8)) || (mode_s != mode) || (mode_r != mode))
					fail("pack_etc2(): a shared state (or a memo hit) changed the block or mode", hq, c);

				// One state, both encoders, both orders
				uint8_t a[8], bb[8];
				basist::pack_etc1_etc2_state sa;
				basist::etc2f::pack_etc2(a, px, sa, hq != 0);
				basist::etc1f::pack_etc1(bb, px, sa);
				if ((memcmp(bb, e1, 8)) || (!basisu::is_etc1_compatible_block(bb)))
					fail("pack_etc1() after pack_etc2() on one state differs from a fresh state's block", hq, c);
				basist::pack_etc1_etc2_state sb;
				basist::etc1f::pack_etc1(bb, px, sb);
				basist::etc2f::pack_etc2(a, px, sb, hq != 0);
				if (memcmp(a, e2, 8))
					fail("pack_etc2() after pack_etc1() on one state differs from a fresh state's block", hq, c);
			}
		}
		if (fails > 8)
			case_fail("%u failures in all", fails);
		printf("ETC1VALID solid selftest: 256 grays exact (etc1f = etc2f); etc2f on %u solid colors: mean SSE %.3f / high quality %.3f, modes "
			"ETC1/planar/T/H %llu/%llu/%llu/%llu / %llu/%llu/%llu/%llu\n", n, (double)sse[0] / n, (double)sse[1] / n,
			(unsigned long long)modes[0][0], (unsigned long long)modes[0][1], (unsigned long long)modes[0][2], (unsigned long long)modes[0][3],
			(unsigned long long)modes[1][0], (unsigned long long)modes[1][1], (unsigned long long)modes[1][2], (unsigned long long)modes[1][3]);
#elif BASISD_SUPPORT_XUASTC
		// No etc2f: etc1f's grays only
		uint32_t gray_bad = 0;
		for (uint32_t v = 0; v < 256; v++)
		{
			basist::color_rgba px[16];
			for (uint32_t i = 0; i < 16; i++)
				px[i].set(v, v, v, 255);
			uint8_t e1[8];
			basist::pack_etc1_etc2_state st1;
			basist::etc1f::pack_etc1(e1, px, st1);
			basisu::color_rgba c;
			if ((!decodes_solid(e1, c)) || (c.r != v) || (c.g != v) || (c.b != v) || (!basisu::is_etc1_compatible_block(e1)))
				gray_bad++;
		}
		if (gray_bad)
			case_fail("%u of the 256 etc1f solid grays aren't exact plain ETC1 solid blocks", gray_bad);
		printf("ETC1VALID solid selftest: 256 etc1f grays checked (no etc2f in this build)\n");
#else
		case_skip("no etc1f/etc2f in this build (BASISD_SUPPORT_XUASTC=0)");
#endif
		case_end();
	}

#if AT_HAVE_ETC2F
	// RGB SSE of a block's decoded pixels against 16 pixels
	static uint32_t block_sse(const uint8_t* pBlock, const basist::color_rgba* pPixels)
	{
		basisu::color_rgba d[16];
		if (!basisu::unpack_etc2_rgb(pBlock, d))
			return UINT32_MAX;
		uint32_t e = 0;
		for (uint32_t i = 0; i < 16; i++)
			e += basisu::squarei(d[i].r - pPixels[i].r) + basisu::squarei(d[i].g - pPixels[i].g) + basisu::squarei(d[i].b - pPixels[i].b);
		return e;
	}

	// The lowest sum over the channels of (16 v - S)^2 of one solid ETC2 color v (S = the channel sums of 16 pixels), searched from first principles
	// over the families etc2f's near-solid rule uses: planar O=H=V (6/7/6), single selector ETC1 (555 or 444 base, intensity tables 0-3) and single
	// paint T (444 base, paint 0 or c1 +- d). 16 * a solid block's SSE is sum16 (16 * the SSE about the mean) plus this.
	static uint32_t best_solid_score16(const int S[3])
	{
		static const int s_inten[4][4] = { { -8, -2, 2, 8 }, { -17, -5, 5, 17 }, { -29, -9, 9, 29 }, { -42, -13, 13, 42 } };
		static const int s_dist[8] = { 3, 6, 11, 16, 23, 32, 41, 64 };
		auto ch_best = [&](int c, int bits, int ofs) // best value over the bases of a bits-bit channel (expanded to 8) + ofs, clamped
		{
			uint32_t best = UINT32_MAX;
			for (int q = 0; q < (1 << bits); q++)
			{
				const int e8 = (q << (8 - bits)) | (q >> (2 * bits - 8));
				const int v = basisu::clamp(e8 + ofs, 0, 255);
				best = basisu::minimum<uint32_t>(best, (uint32_t)basisu::squarei(16 * v - S[c]));
			}
			return best;
		};
		uint32_t best = ch_best(0, 6, 0) + ch_best(1, 7, 0) + ch_best(2, 6, 0);
		for (int m = 0; m < 4; m++)
			for (int s = 0; s < 4; s++)
				for (int bits = 4; bits <= 5; bits++)
					best = basisu::minimum(best, ch_best(0, bits, s_inten[m][s]) + ch_best(1, bits, s_inten[m][s]) + ch_best(2, bits, s_inten[m][s]));
		for (int k = 0; k < 17; k++)
		{
			const int ofs = !k ? 0 : ((k & 1) ? s_dist[(k - 1) >> 1] : -s_dist[(k - 1) >> 1]);
			best = basisu::minimum(best, ch_best(0, 4, ofs) + ch_best(1, 4, ofs) + ch_best(2, 4, ofs));
		}
		return best;
	}
#endif

	// etc1/nearsolid/selftest: etc2f's near-solid rule (basisu_etc2f.inl try_near_solid(), pack_params::m_near_solid_max_sse), high quality only.
	// When etc2f's result is the ETC1 block and SSE_total (the RGB SSE about the block mean) is <= 512, it tries the solid color nearest the exact
	// mean and keeps it only if its exact SSE is strictly lower. The default preset doesn't have the rule (gate 0).
	// On generated near-solid blocks (a color plus small noise, sometimes a step between the halves; N = 4096 --quick, 32768 --full, 262144
	// --extended), per preset, against etc1f's block e1 (etc2f's ETC1 candidate without a hint) and the candidate c (high quality: a solid block
	// scoring best_solid_score16(), an independent first-principles search; default: etc2f's block for the solid round(mean), on a fresh state,
	// the candidate the rule would take there, which must never appear):
	//   - if etc2f's output is e1 and the block is gated, c must not be strictly better than e1 (else the rule didn't fire);
	//   - if the output is c (not e1; c isn't planar, which etc2f's planar path could also produce): the block is gated and c is strictly better
	//     than e1; and (high quality) some blocks (>= 0.5%) must switch; an ETC1 output other than e1 (only the rule makes one) must be c;
	//   - with e1 as the hint (a kept hint is also the ETC1 result): if the hint is kept and the block is gated, c isn't strictly better; a
	//     switch to c is gated and strictly better; and (high quality) >= 0.5% of the blocks switch to c;
	//   - default preset: nothing switches (no block is gated), while some blocks (>= 0.5%) have SSE_total <= 384 and a strictly better c (the
	//     blocks the rule would change there);
	//   - strictly better only: with c's block, its flip bit toggled (decodes the same), as the hint, the output is never c's own bytes (a tie
	//     keeps the hint), including some whose candidate scores above the lower bound (past the lower bound test, at the final comparison);
	//   - solid blocks are unchanged: master's (before the rule) blocks for a few solid colors, both presets.
	static void near_solid_self_test()
	{
		if (!case_begin("etc1/nearsolid/selftest"))
			return;
#if AT_HAVE_ETC2F
		// Solid blocks: etc2f's no-hint blocks before the near-solid rule (both presets give the same block): gray table, ETC1, planar, T
		struct solid_ref { uint8_t r, g, b, mode; uint8_t blk[8]; };
		static const solid_ref s_solids[] =
		{
			{ 128, 128, 128, 0, { 0x88, 0x88, 0x88, 0x00, 0xFF, 0xFF, 0xFF, 0xFF } }, { 0, 0, 0, 0, { 0x00, 0x00, 0x00, 0x02, 0xFF, 0xFF, 0xFF, 0xFF } },
			{ 255, 255, 255, 0, { 0xF8, 0xF8, 0xF8, 0x02, 0x00, 0x00, 0x00, 0x00 } }, { 10, 20, 30, 0, { 0x18, 0x20, 0x28, 0x6E, 0xFF, 0xFF, 0x00, 0x00 } },
			{ 200, 100, 50, 0, { 0xC0, 0x60, 0x30, 0x02, 0x00, 0x00, 0x00, 0x00 } }, { 255, 0, 128, 1, { 0x7E, 0x81, 0x04, 0x7F, 0x01, 0x07, 0xE0, 0x20 } },
			{ 1, 2, 3, 1, { 0x80, 0x82, 0x04, 0x82, 0x02, 0x08, 0x00, 0x41 } }, { 37, 141, 250, 1, { 0x93, 0x8D, 0xFB, 0x13, 0x8D, 0xF1, 0x31, 0xBE } },
			{ 64, 129, 64, 0, { 0x40, 0x80, 0x40, 0x02, 0xFF, 0xFF, 0x00, 0x00 } }, { 99, 98, 97, 0, { 0x58, 0x58, 0x58, 0x02, 0x00, 0x00, 0xFF, 0xFF } },
			{ 17, 240, 3, 1, { 0x89, 0x70, 0x04, 0x8A, 0xF0, 0x08, 0x9E, 0x01 } }, { 180, 181, 179, 0, { 0xB8, 0xB8, 0xB8, 0x4A, 0xFF, 0xFF, 0x00, 0x00 } },
			{ 250, 5, 5, 1, { 0x7C, 0x84, 0x04, 0xFE, 0x04, 0x0F, 0xC0, 0x81 } }, { 77, 33, 201, 1, { 0xA6, 0xA1, 0x15, 0x27, 0x21, 0x92, 0x64, 0x32 } },
			{ 140, 70, 35, 1, { 0x46, 0x46, 0x0C, 0xC7, 0x46, 0x4C, 0x68, 0xC9 } }, { 66, 66, 67, 0, { 0x48, 0x48, 0x48, 0x02, 0xFF, 0xFF, 0xFF, 0xFF } },
			{ 205, 187, 241, 2, { 0x04, 0x00, 0xDC, 0xF7, 0xFF, 0xFF, 0xFF, 0xFF } }, { 137, 171, 205, 2, { 0x04, 0x00, 0x9B, 0xD7, 0xFF, 0xFF, 0xFF, 0xFF } },
			{ 77, 129, 180, 2, { 0x04, 0x00, 0x7A, 0xDE, 0xFF, 0xFF, 0xFF, 0xFF } },
		};
		for (const solid_ref& s : s_solids)
			for (uint32_t hq = 0; hq < 2; hq++)
			{
				basist::color_rgba px[16];
				for (uint32_t i = 0; i < 16; i++)
					px[i].set(s.r, s.g, s.b, 255);
				uint8_t b[8];
				basist::pack_etc1_etc2_state st;
				const uint32_t mode = basist::etc2f::pack_etc2(b, px, st, hq != 0);
				if ((mode != s.mode) || (memcmp(b, s.blk, 8)))
					case_fail("solid color %u,%u,%u%s: block or mode changed (mode %u, expected %u)", s.r, s.g, s.b, hq ? ", high quality" : "", mode, s.mode);
			}

		static const int s_max_sse[2] = { 0, 512 }; // the presets' gates (pack_params::m_near_solid_max_sse; the default preset doesn't have the rule)
		const uint32_t n = g_opts.extended() ? 262144U : (g_opts.full() ? 32768U : 4096U);
		uint32_t s = 0x9E3779B9u;
		auto rnd = [&]() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; };
		uint32_t fails = 0;
		uint64_t gated[2] = {}, switched[2] = {}, switched_hint[2] = {}, ties[2] = {}, tie_kept[2] = {}, ties_inexact[2] = {}, tie_kept_inexact[2] = {};
		uint64_t would_switch_default = 0;	// default preset: SSE_total <= 384 and c strictly better than e1
		auto fail = [&](const char* pWhat, uint32_t i, uint32_t hq)
		{
			if (fails++ < 8)
				case_fail("near-solid block %u%s: %s", i, hq ? ", high quality" : "", pWhat);
		};

		for (uint32_t i = 0; i < n; i++)
		{
			basist::color_rgba px[16];
			const int base[3] = { (int)(rnd() & 255), (int)(rnd() & 255), (int)(rnd() & 255) };
			const int amp = 1 + (int)(rnd() % 6), step = (rnd() & 1) ? ((int)(rnd() % 7) - 3) : 0, flip = rnd() & 1;
			for (uint32_t k = 0; k < 16; k++)
			{
				const int half = flip ? ((k >> 2) >= 2) : ((k & 3) >= 2);
				int c[3];
				for (uint32_t ch = 0; ch < 3; ch++)
					c[ch] = basisu::clamp(base[ch] + (int)(rnd() % (2 * amp + 1)) - amp + (half ? step : 0), 0, 255);
				px[k].set(c[0], c[1], c[2], 255);
			}

			int S[3] = { 0, 0, 0 }, q = 0;
			bool solid = true;
			for (uint32_t k = 0; k < 16; k++)
			{
				for (uint32_t ch = 0; ch < 3; ch++)
				{
					S[ch] += px[k][ch];
					q += px[k][ch] * px[k][ch];
				}
				solid = solid && (px[k].r == px[0].r) && (px[k].g == px[0].g) && (px[k].b == px[0].b);
			}
			if (solid)
				continue;
			const int sum16 = 16 * q - (S[0] * S[0] + S[1] * S[1] + S[2] * S[2]), sse_total = sum16 >> 4;
			// 16 * the SSE of the solid round(mean): the lower bound of every solid color
			int lb16 = sum16;
			for (uint32_t ch = 0; ch < 3; ch++)
				lb16 += basisu::squarei(16 * ((S[ch] + 8) >> 4) - S[ch]);

			uint8_t e1[8];
			basist::pack_etc1_etc2_state st1;
			basist::etc1f::pack_etc1(e1, px, st1);
			const uint32_t e1_sse = block_sse(e1, px);

			// The default preset's candidate: etc2f's block for the solid round(mean) (fresh state); high quality's: any solid block that scores
			// best_solid_score16() (its bytes aren't unique)
			basist::color_rgba sp[16];
			for (uint32_t k = 0; k < 16; k++)
				sp[k].set((S[0] + 8) >> 4, (S[1] + 8) >> 4, (S[2] + 8) >> 4, 255);
			uint8_t cb[8];
			basist::pack_etc1_etc2_state stc;
			basist::etc2f::pack_etc2(cb, sp, stc, false);
			const uint32_t c16_hq = (uint32_t)sum16 + best_solid_score16(S);

			for (uint32_t hq = 0; hq < 2; hq++)
			{
				const bool gate = (s_max_sse[hq] > 0) && (sse_total <= s_max_sse[hq]);
				gated[hq] += gate;

				const uint32_t c16 = hq ? c16_hq : 16 * block_sse(cb, px);
				const bool c_better = c16 < 16 * e1_sse;
				if ((!hq) && (sse_total <= 384) && (c_better))
					would_switch_default++;
				// Is this output the candidate (not e1, and not planar: etc2f's planar path can give a solid O=H=V plane too)?
				auto is_candidate = [&](const uint8_t* pOut)
				{
					if ((!memcmp(pOut, e1, 8)) || (etc_block_mode(pOut) == cPlanar))
						return false;
					if (!hq)
						return memcmp(pOut, cb, 8) == 0;
					basisu::color_rgba c;
					return decodes_solid(pOut, c) && (16 * block_sse(pOut, px) == c16);
				};

				// With etc1f's block as the hint (as from UASTC): a kept hint is the ETC1 result too
				uint8_t outh[8];
				basist::pack_etc1_etc2_state sth;
				basist::etc2f::pack_etc2(outh, px, sth, hq != 0, e1);
				if ((!memcmp(outh, e1, 8)) && (gate) && (c_better))
					fail("with etc1f's block as the hint: the hint was kept, but the gated solid candidate is strictly better", i, hq);
				// With a hint every candidate (planar, T/H, the rule's) is verified against it: an output other than the hint is strictly better
				if ((memcmp(outh, e1, 8)) && (block_sse(outh, px) >= e1_sse))
					fail("with etc1f's block as the hint: the output isn't the hint but isn't strictly better", i, hq);
				if ((is_candidate(outh)) || ((etc_block_mode(outh) <= cDifferential) && (memcmp(outh, e1, 8))))
				{
					// (with the hint e1, an ETC1 output other than e1 can only come from the rule)
					if (!is_candidate(outh))
						fail("with etc1f's block as the hint: an ETC1 output other than the hint that isn't the solid candidate", i, hq);
					else
					{
						switched_hint[hq]++;
						if (!gate)
							fail("with etc1f's block as the hint: switched to the solid candidate outside the gate", i, hq);
						if (!c_better)
							fail("with etc1f's block as the hint: switched to a solid candidate that isn't strictly better than the hint", i, hq);
					}
				}

				uint8_t out[8];
				basist::pack_etc1_etc2_state st2;
				basist::etc2f::pack_etc2(out, px, st2, hq != 0);

				if (!memcmp(out, e1, 8))
				{
					if (gate && c_better)
						fail("the output is etc1f's block, but the gated solid candidate is strictly better (the rule didn't fire)", i, hq);
					continue;
				}
				if (!is_candidate(out))
				{
					// Without a hint, an ETC1 output other than e1 can only come from the rule
					if (etc_block_mode(out) <= cDifferential)
						fail("an ETC1 output other than etc1f's block that isn't the solid candidate", i, hq);
					continue;
				}

				switched[hq]++;
				if (!gate)
					fail("switched to the solid candidate outside the gate", i, hq);
				if (!c_better)
					fail("switched to a solid candidate that isn't strictly better than etc1f's block", i, hq);

				// A tie: the candidate's block with its flip bit toggled (the same decoded pixels; ETC1 blocks only) as the hint must be kept
				if (etc_block_mode(out) > cDifferential)
					continue;
				uint8_t hint[8];
				memcpy(hint, out, 8);
				hint[3] ^= 1;
				if (block_sse(hint, px) * 16 != c16)
					continue;
				// (a candidate that scores above the lower bound reaches the final comparison, not the lower bound's)
				const uint32_t inexact = (c16 != (uint32_t)lb16);
				ties[hq]++;
				ties_inexact[hq] += inexact;
				uint8_t out2[8];
				basist::pack_etc1_etc2_state st3;
				basist::etc2f::pack_etc2(out2, px, st3, hq != 0, hint);
				if (!memcmp(out2, out, 8))
					fail("a hint that ties the solid candidate was replaced by it (not strictly better)", i, hq);
				tie_kept[hq] += !memcmp(out2, hint, 8);
				tie_kept_inexact[hq] += inexact && !memcmp(out2, hint, 8);
			}
		}
		if (fails > 8)
			case_fail("%u failures in all", fails);
		if ((switched[0]) || (switched_hint[0]))
			case_fail("default preset: %llu (with etc1f's block as the hint %llu) near-solid blocks switched to a solid block, but the preset doesn't have the rule",
				(unsigned long long)switched[0], (unsigned long long)switched_hint[0]);
		if (would_switch_default * 200 < n)
			case_fail("default preset: only %llu of %u blocks would switch with the rule (the check proves nothing)", (unsigned long long)would_switch_default, n);
		printf("ETC1VALID near-solid selftest, default preset: %u near-solid blocks, none switched (%llu would with a gate of 384)\n", n,
			(unsigned long long)would_switch_default);
		for (uint32_t hq = 1; hq < 2; hq++)
		{
			const char* pPreset = "high quality";
			if (switched[hq] * 200 < n)
				case_fail("%s: only %llu of %u near-solid blocks switched to the solid candidate (the rule isn't active?)", pPreset, (unsigned long long)switched[hq], n);
			if (switched_hint[hq] * 200 < n)
				case_fail("%s, etc1f's block as the hint: only %llu of %u near-solid blocks switched to the solid candidate", pPreset, (unsigned long long)switched_hint[hq], n);
			if ((!tie_kept[hq]) || (!tie_kept_inexact[hq]))
				case_fail("%s: a tie case never kept its hint (%llu kept of %llu tie cases; candidate above the lower bound: %llu of %llu)", pPreset,
					(unsigned long long)tie_kept[hq], (unsigned long long)ties[hq], (unsigned long long)tie_kept_inexact[hq], (unsigned long long)ties_inexact[hq]);
			printf("ETC1VALID near-solid selftest, %s: %u near-solid blocks: gated %llu, switched %llu (with etc1f's block as the hint %llu), tie hints "
				"kept %llu/%llu (candidate above the lower bound %llu/%llu)\n", pPreset, n, (unsigned long long)gated[hq], (unsigned long long)switched[hq],
				(unsigned long long)switched_hint[hq], (unsigned long long)tie_kept[hq], (unsigned long long)ties[hq], (unsigned long long)tie_kept_inexact[hq],
				(unsigned long long)ties_inexact[hq]);
		}
		printf("ETC1VALID near-solid selftest: %zu solid blocks unchanged\n", sizeof(s_solids) / sizeof(s_solids[0]) * 2);
#else
		case_skip("no etc2f in this build");
#endif
		case_end();
	}

	// etc1/flatramp/selftest: etc2f's super-flat path (SSE_total <= pack_params::m_flat_max_sse_total, 192) on one-level ramps: blocks of v and
	// v+1 per channel (left/right or top/bottom halves, alternating columns, a diagonal step; gray, a fixed color offset and random offsets; every v),
	// SSE_total 12 or less. 6/7/6 planar can't represent most of these (gradient.png, a 512x512 gray ramp of such blocks, was 48.7 dB with planar vs.
	// 53.1 dB with etc1f), so a plane well above the block's own SSE about the mean is verified against etc1f (default preset: above 1.5x, high
	// quality: any nonzero SSE). Per preset, without a hint: etc2f's exact SSE is never above etc1f's block's (fresh states), and both planar and
	// ETC1 outputs occur (>= 5% each: the plane still wins where it fits, and the verification really runs).
	static void flat_ramp_self_test()
	{
		if (!case_begin("etc1/flatramp/selftest"))
			return;
#if AT_HAVE_ETC2F
		uint32_t n = 0, fails = 0, planar[2] = {}, etc1[2] = {};
		uint64_t sse_etc1f = 0, sse_etc2f[2] = {};
		uint32_t s = 0x2545F491u;
		auto rnd = [&]() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; };
		for (uint32_t pattern = 0; pattern < 4; pattern++)
			for (uint32_t col = 0; col < 3; col++)
				for (int v = 0; v < 255; v++)
				{
					int ofs[3] = { 0, 0, 0 };
					if (col == 1)
					{
						ofs[0] = 37;
						ofs[2] = -50;
					}
					else if (col == 2)
					{
						for (uint32_t ch = 0; ch < 3; ch++)
							ofs[ch] = (int)(rnd() % 61) - 30;
					}
					basist::color_rgba px[16];
					for (uint32_t y = 0; y < 4; y++)
						for (uint32_t x = 0; x < 4; x++)
						{
							const int t = (pattern == 0) ? (x >= 2) : ((pattern == 1) ? (y >= 2) : ((pattern == 2) ? (x & 1) : ((x + y) >= 4)));
							px[y * 4 + x].set(basisu::clamp(v + ofs[0] + t, 0, 255), basisu::clamp(v + ofs[1] + t, 0, 255), basisu::clamp(v + ofs[2] + t, 0, 255), 255);
						}
					n++;

					uint8_t e1[8];
					basist::pack_etc1_etc2_state st1;
					basist::etc1f::pack_etc1(e1, px, st1);
					const uint32_t e1_sse = block_sse(e1, px);
					sse_etc1f += e1_sse;

					for (uint32_t hq = 0; hq < 2; hq++)
					{
						uint8_t out[8];
						basist::pack_etc1_etc2_state st2;
						const uint32_t mode = basist::etc2f::pack_etc2(out, px, st2, hq != 0);
						const uint32_t e2_sse = block_sse(out, px);
						sse_etc2f[hq] += e2_sse;
						planar[hq] += (mode == basist::etc2f::cModePlanar);
						etc1[hq] += (mode == basist::etc2f::cModeETC1);
						if ((e2_sse > e1_sse) && (fails++ < 8))
							case_fail("ramp pattern %u, color %u, v %d%s: etc2f's SSE %u (mode %u) is above etc1f's %u", pattern, col, v, hq ? ", high quality" : "", e2_sse, mode, e1_sse);
					}
				}
		if (fails > 8)
			case_fail("%u failures in all", fails);
		for (uint32_t hq = 0; hq < 2; hq++)
		{
			if ((planar[hq] * 20 < n) || (etc1[hq] * 20 < n))
				case_fail("%s: %u planar and %u ETC1 blocks of %u (expected >= 5%% each)", hq ? "high quality" : "default preset", planar[hq], etc1[hq], n);
			printf("ETC1VALID flat ramp selftest, %s: %u blocks, %u planar, %u ETC1, SSE %llu (etc1f %llu)\n", hq ? "high quality" : "default preset", n, planar[hq],
				etc1[hq], (unsigned long long)sse_etc2f[hq], (unsigned long long)sse_etc1f);
		}
#else
		case_skip("no etc2f in this build");
#endif
		case_end();
	}

	// The etc1/solid/<source> test image: 64 blocks wide. Solid blocks of every gray, colors of every planar rounding error class (the 6/7/6
	// errors of r, g, b: 3 x 2 x 3 classes, 4 colors each), random colors, runs of one color and two alternating colors (for etc2f's solid
	// block memo), with a noise block after every third solid one. num_solids: the solid blocks; num_class_colors: should be 72.
	static basisu::image make_solid_test_image(uint32_t num_random, uint32_t& num_solids, uint32_t& num_class_colors)
	{
		std::vector<basisu::color_rgba> solids;
		for (int v = 0; v < 256; v++)
			solids.push_back(basisu::color_rgba(v, v, v, 255));
		auto ch_err = [](int v, int bits) { const int l = (1 << bits) - 1, q = (v * l + 127) / 255, e = (bits == 6) ? ((q << 2) | (q >> 4)) : ((q << 1) | (q >> 6)); return basisu::iabs(e - v); };
		uint32_t class_count[18] = {};
		for (uint32_t i = 1; (i < (1U << 20)) && (solids.size() < 256 + 18 * 4); i++)
		{
			const uint32_t c = (i * 2654435761U) >> 8; // a scrambled walk over the 2^24 colors
			const int r = c & 255, g = (c >> 8) & 255, b = (c >> 16) & 255;
			const uint32_t k = (ch_err(r, 6) * 2 + ch_err(g, 7)) * 3 + ch_err(b, 6);
			if ((k < 18) && (class_count[k] < 4))
			{
				class_count[k]++;
				solids.push_back(basisu::color_rgba(r, g, b, 255));
			}
		}
		num_class_colors = (uint32_t)solids.size() - 256;
		uint32_t s = 0x1234567u;
		auto rnd = [&]() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; };
		for (uint32_t i = 0; i < num_random; i++)
		{
			const uint32_t v = rnd();
			solids.push_back(basisu::color_rgba(v & 255, (v >> 8) & 255, (v >> 16) & 255, 255));
		}
		for (uint32_t i = 0; i < 16; i++)
		{
			const uint32_t v = rnd(), w = rnd();
			for (uint32_t j = 0; j < 6; j++)
				solids.push_back(basisu::color_rgba(v & 255, (v >> 8) & 255, (v >> 16) & 255, 255));
			for (uint32_t j = 0; j < 6; j++)
				solids.push_back((j & 1) ? basisu::color_rgba(w & 255, (w >> 8) & 255, (w >> 16) & 255, 255) : basisu::color_rgba(v & 255, (v >> 8) & 255, (v >> 16) & 255, 255));
		}
		num_solids = (uint32_t)solids.size();

		const uint32_t bw = 64, cells = (uint32_t)(solids.size() + solids.size() / 3), bh = (cells + bw - 1) / bw;
		basisu::image img(bw * 4, bh * 4);
		for (uint32_t i = 0, k = 0; i < bw * bh; i++)
		{
			const uint32_t bx = i % bw, by = i / bw;
			const bool noise = ((i % 4) == 3) || (k >= solids.size());
			const basisu::color_rgba c = noise ? basisu::color_rgba(0, 0, 0, 255) : solids[k++];
			for (uint32_t y = 0; y < 4; y++)
				for (uint32_t x = 0; x < 4; x++)
				{
					if (noise)
					{
						const uint32_t v = rnd();
						img(bx * 4 + x, by * 4 + y).set(v & 255, (v >> 8) & 255, (v >> 16) & 255, 255);
					}
					else
						img(bx * 4 + x, by * 4 + y) = c;
				}
		}
		return img;
	}

	// etc1/solid/<source>: the test image encoded to <source>, then to ETC1_RGB, ETC2_RGBA and ETC2_RGB (default, HQF = cDecodeFlagsHighQuality |
	// cDecodeFlagsETC1SHighQualityChromaFiltering, cDecodeFlagsNoFullETC2Encoder), serial and with cDecodeFlagsAllowJobPool (DDS, and ETC1S without the
	// chroma filter, are always serial).
	// Every block whose RGBA32 texels (same flags; ETC1S to ETC1_RGB: without the chroma filter flag, which only filters the other targets) are
	// one RGB color must decode to one color; the threaded output must equal the serial one (each into a buffer prefilled differently, so an
	// unwritten block fails too), and ETC1_RGB output must be plain ETC1 (expect_etc1_valid()). Sources whose ETC blocks come from the real-time
	// encoders without a hint (XUASTC, ASTC, XUBC7, DDS): each such block must also equal a fresh etc1f (ETC1_RGB, or ETC2_RGBA / ETC2_RGB with
	// cDecodeFlagsNoFullETC2Encoder or without etc2f) or etc2f (ETC2_RGBA, ETC2_RGB) encode of its color, so the memo, the per band/stripe states
	// and the pixel path can't change it. Every ETC2_RGB block (solid or not) must be the ETC2_RGBA block's color half. (No from-alpha variant:
	// the image is opaque, so from alpha every block would be the same gray 255.)
	static void solid_sources()
	{
		struct src_def { const char* m_pName; basis_tex_format m_fmt; const char* m_pDDS; bool m_full_only; bool m_realtime; };
		static const src_def s_srcs[] =
		{
			{ "etc1s", basis_tex_format::cETC1S, nullptr, false, false },
			// UASTC LDR 4x4 goes through the ETC1 hint path, so it's intentionally not m_realtime (no fresh encode comparison): a block that
			// decodes to one color but isn't UASTC's solid mode can get a non-solid hint (rare; etc2f keeps such a hint only at >= 43.3 dB vs. the solid input, see pack_etc2_internal()).
			// Its contract: ETC1_RGB may keep such a block (counted, -v logs it); ETC2_RGBA / ETC2_RGB only if the block is byte-identical to the ETC1_RGB
			// block of the same HQ bit and (etc2f, without cDecodeFlagsNoFullETC2Encoder) its RGB SSE vs. the solid color is <= 16 * const_planar_err().
			// Every other solid block must decode solid. This synthetic image doesn't hit that case.
			{ "uastc4x4", basis_tex_format::cUASTC_LDR_4x4, nullptr, true, false },
			{ "xuastc4x4", basis_tex_format::cXUASTC_LDR_4x4, nullptr, false, true },
			{ "astc4x4", basis_tex_format::cASTC_LDR_4x4, nullptr, true, true },
			{ "astc6x6", basis_tex_format::cASTC_LDR_6x6, nullptr, true, true },
			{ "xubc7", basis_tex_format::cXUBC7, nullptr, true, true },
			{ "dds_rgba32", basis_tex_format::cXUASTC_LDR_4x4, "rgba32", false, true },
			{ "dds_bc7", basis_tex_format::cXUASTC_LDR_4x4, "bc7", true, true },
		};
		// Made on the first case that runs. The XUASTC 4x4 file is encoded once (the DDS sources are made from it).
		basisu::image img;
		uint32_t num_solids = 0, num_class_colors = 0;
		std::unique_ptr<basisu::job_pool> jp;
		bytes xuastc_file;

		for (const src_def& sd : s_srcs)
		{
			if ((sd.m_full_only) && (!g_opts.full()))
				continue;
			if (!case_begin("etc1/solid/%s", sd.m_pName))
				continue;
			if (!basis_is_format_supported(transcoder_texture_format::cTFRGBA32, sd.m_fmt))
			{
				case_skip("this transcoder build doesn't support the source format");
				case_end();
				continue;
			}
			if (!jp)
			{
				img = make_solid_test_image(g_opts.full() ? 3000 : 500, num_solids, num_class_colors);
				jp.reset(new basisu::job_pool(2));
				vlog("  ETC1VALID solid test image: %u solid blocks (256 grays, %u error class colors)\n", num_solids, num_class_colors);
			}
			if (num_class_colors != 18 * 4)
				case_fail("the test image has %u error class colors, not 72", num_class_colors);

			bytes file;
			if ((sd.m_fmt == basis_tex_format::cXUASTC_LDR_4x4) && (xuastc_file.size()))
				file = xuastc_file;
			else
			{
				basisu::basis_compressor_params params;
				params.set_format_mode_and_quality_effort(sd.m_fmt, (sd.m_fmt == basis_tex_format::cETC1S) ? 255 : -1, 2);
				params.set_srgb_options(false);
				params.m_status_output = false;
				params.m_create_ktx2_file = true;
				params.m_multithreading = true;
				params.m_pJob_pool = jp.get();
				if (basist::basis_tex_format_is_xuastc_ldr(sd.m_fmt))
					params.m_xuastc_ldr_force_stripes = 4;
				params.m_source_images.push_back(img);
				basisu::basis_compressor comp;
				if ((!comp.init(params)) || (comp.process() != basisu::basis_compressor::cECSuccess))
				{
					setup_fail("etc1/solid/%s: encoding the solid test image failed", sd.m_pName);
					case_end();
					continue;
				}
				file = comp.get_output_ktx2_file();
				if (sd.m_fmt == basis_tex_format::cXUASTC_LDR_4x4)
					xuastc_file = file;
			}

			basist::ktx2_transcoder k;
			basist::dds_transcoder d;
			bool ok;
			if (sd.m_pDDS)
			{
				basist::ktx2_transcoder src;
				bytes dds;
				ok = src.init(file.data(), file.size_u32()) && basisu::transcode_ktx2_to_dds(src, strcmp(sd.m_pDDS, "bc7") ? transcoder_texture_format::cTFRGBA32 : transcoder_texture_format::cTFBC7_RGBA, dds);
				file = dds;
				ok = ok && d.init(file.data(), file.size_u32()) && d.start_transcoding();
			}
			else
				ok = k.init(file.data(), file.size_u32()) && k.start_transcoding();
			if (!ok)
			{
				case_fail("opening the solid test image's file failed");
				case_end();
				continue;
			}

			const uint32_t w = img.get_width(), h = img.get_height(), bw = w / 4, bh = h / 4;
			auto xc = [&](transcoder_texture_format fmt, uint32_t flags, bytes& out, uint8_t fill)
			{
				const uint32_t units = out_units(fmt, w, h);
				out.resize((size_t)units * unit_bytes(fmt));
				memset(out.data(), fill, out.size());
				return sd.m_pDDS ? d.transcode_image_level(0, 0, 0, out.data(), units, fmt, flags) : k.transcode_image_level(0, 0, 0, out.data(), units, fmt, flags);
			};

			// The blocks whose RGBA32 texels (flags 0 or HQF) are one RGB color, and that color
			std::vector<std::pair<uint32_t, basisu::color_rgba>> solid[2];
			for (uint32_t q = 0; q < 2; q++)
			{
				bytes ref;
				if (!xc(transcoder_texture_format::cTFRGBA32, q ? HQF : 0U, ref, 0))
				{
					case_fail("RGBA32 transcode failed (flags %u)", q ? HQF : 0U);
					continue;
				}
				for (uint32_t by = 0; by < bh; by++)
					for (uint32_t bx = 0; bx < bw; bx++)
					{
						const uint8_t* p0 = &ref[((size_t)(by * 4) * w + bx * 4) * 4];
						bool same_color = true;
						for (uint32_t i = 1; (i < 16) && (same_color); i++)
						{
							const uint8_t* p = &ref[((size_t)(by * 4 + (i >> 2)) * w + bx * 4 + (i & 3)) * 4];
							same_color = (p[0] == p0[0]) && (p[1] == p0[1]) && (p[2] == p0[2]);
						}
						if (same_color)
							solid[q].push_back(std::make_pair(by * bw + bx, basisu::color_rgba(p0[0], p0[1], p0[2], 255)));
					}
			}

			static const uint32_t s_flags[] = { 0, HQF, basist::cDecodeFlagsNoFullETC2Encoder };
			uint64_t checked = 0;
			// UASTC LDR 4x4 (the ETC1 hint path): the serial ETC1_RGB output per HQ bit (the NoFull set has no ETC1_RGB pass: it uses flag 0's), and
			// the solid blocks the contract lets through non-solid.
			const bool uastc = (sd.m_fmt == basis_tex_format::cUASTC_LDR_4x4);
			bytes uastc_etc1[2];
			uint64_t uastc_nonsolid_etc1 = 0, uastc_nonsolid_etc2 = 0;
			for (uint32_t flags : s_flags)
			{
				const bool hq = (flags & basist::cDecodeFlagsHighQuality) != 0;
				const bool nofull = (flags & basist::cDecodeFlagsNoFullETC2Encoder) != 0;
				BASISU_NOTE_UNUSED(nofull);	// (without etc2f)
				bytes rgba_out;	// this flag set's serial ETC2_RGBA output (ETC2_RGB's blocks must be its color halves)
				for (transcoder_texture_format fmt : { ETC1, ETC2, ETC2RGB })
				{
					if (((fmt == ETC1) && (flags & basist::cDecodeFlagsNoFullETC2Encoder)) ||
						(!(sd.m_pDDS ? d.is_transcode_format_supported(fmt) : basis_is_format_supported(fmt, sd.m_fmt))))
						continue;
					bytes out[2];
					bool xc_ok = true;
					for (uint32_t t = 0; t < 2; t++)
					{
						if (!xc(fmt, flags | (t ? (uint32_t)basist::cDecodeFlagsAllowJobPool : 0U), out[t], t ? 0x32 : 0))
						{
							case_fail("%s transcode failed (flags %u%s)", fmt_name(fmt), flags, t ? ", threaded" : "");
							xc_ok = false;
						}
					}
					if (!xc_ok)
						continue;
					if (!same(out[0], out[1]))
						case_fail("%s flags %u: the threaded output differs from the serial one (or a block wasn't written)", fmt_name(fmt), flags);
					expect_etc1_valid({ std::string("solid/") + sd.m_pName + (sd.m_pDDS ? ".dds" : ".ktx2"), sd.m_pDDS ? "dds" : "ktx2", sd.m_pDDS ? "DDS" : basis_get_tex_format_name(sd.m_fmt), flags, 0, 0, 0 },
						fmt, out[0].data(), out[0].size(), w, h);
					if ((uastc) && (fmt == ETC1))
						uastc_etc1[hq ? 1 : 0] = out[0];
					if (fmt == ETC2)
						rgba_out = out[0];
					else if ((fmt == ETC2RGB) && (rgba_out.size()))
					{
						// Every block (solid or not) is byte-identical to ETC2_RGBA's color half (the image is opaque, nothing comes from alpha).
						uint32_t diffs = 0;
						for (uint32_t i = 0; i < bw * bh; i++)
							if ((memcmp(&out[0][(size_t)i * 8], &rgba_out[(size_t)i * 16 + 8], 8)) && (diffs++ < 4))
								case_fail("ETC2_RGB flags %u: block (%u, %u) isn't ETC2_RGBA's color half", flags, i % bw, i / bw);
						if (diffs > 4)
							case_fail("ETC2_RGB flags %u: %u blocks aren't ETC2_RGBA's color halves", flags, diffs);
					}

					const uint32_t bpb = (fmt == ETC2) ? 16 : 8, ofs = (fmt == ETC2) ? 8 : 0;
					const bool unfiltered_ref = (sd.m_fmt == basis_tex_format::cETC1S) && (fmt == ETC1);
					uint32_t bad = 0, mismatches = 0;
					for (const auto& sb : solid[(hq && (!unfiltered_ref)) ? 1 : 0])
					{
						const uint32_t i = sb.first;
						const uint8_t* b = &out[0][(size_t)i * bpb + ofs];
						basisu::color_rgba c;
						checked++;
						if (!decodes_solid(b, c))
						{
							// UASTC LDR 4x4's contract (see s_srcs): a UASTC block that decodes solid but isn't solid mode can get a non-solid ETC1 hint,
							// which ETC1_RGB keeps as is. ETC2_RGBA / ETC2_RGB may keep it too, but only that very block, and (etc2f) only within
							// constant planar's error bound: RGB SSE <= 16 * const_planar_err() vs. the solid color.
							if ((uastc) && (fmt == ETC1))
							{
								uastc_nonsolid_etc1++;
								vlog("  ETC1VALID solid uastc4x4 flags %u: block (%u, %u)'s ETC1_RGB block (the kept hint) isn't solid\n", flags, i % bw, i / bw);
								continue;
							}
							if (uastc)
							{
								const bytes& e1 = uastc_etc1[hq ? 1 : 0];
								bool kept_hint = (e1.size() >= (size_t)(i + 1) * 8) && (!memcmp(b, &e1[(size_t)i * 8], 8));
#if AT_HAVE_ETC2F
								if ((kept_hint) && (!nofull))
								{
									basisu::color_rgba ref[16];
									for (uint32_t t = 0; t < 16; t++)
										ref[t] = sb.second;
									kept_hint = etc_block_sse(b, ref, 0xFFFF) <= 16ull * const_planar_err(sb.second.r, sb.second.g, sb.second.b);
								}
#endif
								if (kept_hint)
								{
									uastc_nonsolid_etc2++;
									vlog("  ETC1VALID solid uastc4x4 flags %u: block (%u, %u)'s %s block (the kept ETC1 hint) isn't solid\n", flags, i % bw, i / bw, fmt_name(fmt));
									continue;
								}
							}
							if (bad++ < 4)
								case_fail("%s flags %u: block (%u, %u) has one RGB color in RGBA32 but its %s block isn't solid (%s mode: %02X %02X %02X %02X %02X %02X %02X %02X)",
									sd.m_pName, flags, i % bw, i / bw, fmt_name(fmt), mode_name(etc_block_mode(b)), b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
							continue;
						}
#if BASISD_SUPPORT_XUASTC
						if (sd.m_realtime)
						{
							basist::color_rgba px[16];
							for (uint32_t t = 0; t < 16; t++)
								px[t].set(sb.second.r, sb.second.g, sb.second.b, 255);
							uint8_t fresh[8];
							basist::pack_etc1_etc2_state st;
#if AT_HAVE_ETC2F
							if (((fmt == ETC2) || (fmt == ETC2RGB)) && (!(flags & basist::cDecodeFlagsNoFullETC2Encoder)))
								basist::etc2f::pack_etc2(fresh, px, st, hq);
							else
#endif
								basist::etc1f::pack_etc1(fresh, px, st);
							if ((memcmp(b, fresh, 8)) && (mismatches++ < 4))
								case_fail("%s flags %u: block (%u, %u)'s %s block isn't a fresh real-time encode of its color %u %u %u", sd.m_pName, flags, i % bw, i / bw,
									fmt_name(fmt), sb.second.r, sb.second.g, sb.second.b);
						}
#endif
					}
					if (bad > 4)
						case_fail("%s flags %u: %u of the solid blocks aren't solid", fmt_name(fmt), flags, bad);
					if (mismatches > 4)
						case_fail("%s flags %u: %u of the solid blocks aren't fresh real-time encodes of their color", fmt_name(fmt), flags, mismatches);
				}
			}
			// Nearly every solid block of a 4x4 source decodes solid; fewer do from 6x6 blocks, which straddle the noise. Too few wouldn't test much.
			const uint64_t min_solid = (sd.m_fmt == basis_tex_format::cASTC_LDR_6x6) ? ((uint64_t)bw * bh / 4) : ((uint64_t)num_solids * 9 / 10);
			if (solid[0].size() < min_solid)
				case_fail("only %u of the %u blocks decode solid (%u solid blocks in the image)", (uint32_t)solid[0].size(), bw * bh, num_solids);
			vlog("  ETC1VALID solid %s: %u of the %u blocks decode solid, %llu block checks\n", sd.m_pName, (uint32_t)solid[0].size(), bw * bh, (unsigned long long)checked);
			if (uastc)
			{
				vlog("  ETC1VALID solid uastc4x4: %llu ETC1_RGB and %llu ETC2_RGBA/ETC2_RGB non-solid blocks (kept ETC1 hints) of solid ones\n",
					(unsigned long long)uastc_nonsolid_etc1, (unsigned long long)uastc_nonsolid_etc2);
				// The exception is rare (a non solid-mode UASTC block that decodes solid; none in this image): more than 1% of the solid block checks
				// means a broken solid path, not the exception.
				if ((uastc_nonsolid_etc1 + uastc_nonsolid_etc2) * 100 > checked)
					case_fail("%llu ETC1_RGB and %llu ETC2_RGBA/ETC2_RGB non-solid blocks of %llu solid block checks: far more than the rare kept-hint exception",
						(unsigned long long)uastc_nonsolid_etc1, (unsigned long long)uastc_nonsolid_etc2, (unsigned long long)checked);
			}
			case_end();
		}
	}

	void check_etc1_valid()
	{
		if (!group_enabled("etc1"))
			return;
		// cDecodeFlagsAllowJobPool needs a global job pool (else it's serial).
		basisu::job_pool jp(4);
		basisu::transcoder_job_pool_adapter pool(jp);
		basisu::transcoder_job_pool_scope scope(&pool);
		self_test();
		hints_check();
		solid_self_test();
		near_solid_self_test();
		flat_ramp_self_test();
		solid_sources();
		for (const std::vector<input>* pList : { &g_inputs, &g_ll_inputs, &g_ext_inputs })
			for (const input& in : *pList)
				inputs_etc1(in);
		tracked_file_modes();

		// etc2f must really run for ETC2 RGB from alpha (I3) and on UASTC (the hint guarantee): otherwise those per block <= checks pass vacuously
		// (a silent fallback to the ETC1 block). Per source, container and HQ (so a fallback in one preset or container can't hide behind the
		// others), some blocks must be strictly better than ETC1_RGB's.
		if ((g_have_etc2f) && (case_begin("etc1/etc2rgb_etc2f_active")))
		{
			for (const auto* pMap : { &g_i3_by_source, &g_hint_by_source })
				for (const auto& s : *pMap)
				{
					printf("ETC1VALID ETC2_RGB %s, %s: %llu blocks checked, %llu better than ETC1_RGB\n", (pMap == &g_i3_by_source) ? "from alpha" : "UASTC hint",
						s.first.c_str(), (unsigned long long)s.second.first, (unsigned long long)s.second.second);
					if ((s.second.first >= 64) && (!s.second.second))
						case_fail("ETC2_RGB %s from %s: no block of %llu is better than ETC1_RGB's (etc2f isn't active?)", (pMap == &g_i3_by_source) ? "from alpha" : "(UASTC hint)",
							s.first.c_str(), (unsigned long long)s.second.first);
				}
			if (((g_i3_by_source.empty()) || (g_hint_by_source.empty())) && (!g_opts.m_filter.size()) && (!g_opts.m_case.size()))
				case_fail("the ETC2_RGB from alpha / UASTC hint checks checked no block");
			case_end();
		}
	}

	void report_etc1_valid()
	{
		if ((g_opts.m_list) || (!group_enabled("etc1")))
			return;
		std::string flags;
		for (uint32_t f : g_etc1.m_flags)
			flags += " " + std::to_string(f);
		printf("ETC1VALID checked %llu ETC1_RGB transcodes, %llu blocks, %llu not plain ETC1; max level %u, layer %u, face %u; decode flag sets:%s\n",
			(unsigned long long)g_etc1.m_transcodes, (unsigned long long)g_etc1.m_blocks, (unsigned long long)g_etc1.m_bad, g_etc1.m_max_level,
			g_etc1.m_max_layer, g_etc1.m_max_face, flags.c_str());
		printf("ETC1VALID ETC1_RGB modes per source (individual differential T H planar):\n");
		for (const auto& s : g_etc1.m_by_source)
			printf("ETC1VALID   %-26s %7llu transcodes: %s\n", s.first.c_str(), (unsigned long long)s.second.first, s.second.second.str().c_str());
		for (transcoder_texture_format target : { ETC2, ETC2RGB })
		{
			printf("ETC1VALID %s modes per source and flags (individual differential T H planar):\n", (target == ETC2) ? "ETC2_RGBA color half" : "ETC2_RGB");
			const std::string prefix = std::string(fmt_name(target)) + ", ";
			for (const auto& s : g_etc2_by_source)
				if (!s.first.compare(0, prefix.size(), prefix))
					printf("ETC1VALID   %-44s %s\n", s.first.c_str() + prefix.size(), s.second.str().c_str());
		}

		// --golden-write: the mode goldens, only when every check passed (like the goldens file) and every case ran.
		if (g_opts.m_golden_write)
		{
			const std::string path = mode_goldens_path();
			if (!g_have_etc2f)
				setup_fail("not writing the mode goldens: this build has no etc2f (BASISD_SUPPORT_FULL_ETC2_ENCODER=0), its ETC2_RGBA and ETC2_RGB rows would be wrong");
			else if ((total_failed()) || (!g_mode_write_ok) || (!path.size()))
				printf("Not writing the mode goldens: a check failed\n");
			else if (!basisu::write_data_to_file(path.c_str(), g_mode_out.data(), g_mode_out.size()))
				setup_fail("can't write %s", path.c_str());
			else
				printf("Wrote %s\n", path.c_str());
		}
	}
} // namespace at
