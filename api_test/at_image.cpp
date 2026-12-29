// File: at_image.cpp - basisu_api_test group "image": the optional JPEG/PNG/WebP image input (basist::image_transcoder, get_image_info(),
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

// is_image_input_supported(); transcoder/basisu_image_transcoder.inl, declared in basisu_transcoder.h under BASISD_SUPPORT_IMAGE_DECODER_WUFFS and
// BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG). The inputs are the small files in test_files/image_input/ (made from test_files/ images by gen_image_input.py there; jli_*: jpegli-encoded, committed).
// Every input is run once per JPEG decoder compiled in (ids "<file>@wuffs", "<file>@libjpeg"; PNG and WebP: Wuffs only).
// - image/info/<input>: get_image_info() and image_transcoder::init() report the expected size, components and alpha; the RGBA32 output (the
//   reference raster of the other cases) equals the decoder's own pixels (Wuffs: the encoder's Wuffs loader, basisu::load_png/jpg/webp(); libjpeg:
//   gray is R=G=B, opaque inputs have alpha 255).
// - image/reject/<rule>: get_image_info()/init() return false (info cleared) for the wrong format, an invalid format, no data, truncated headers,
//   garbage, an image over BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION and a decoder that isn't compiled in; CMYK JPEG (libjpeg: rejected; Wuffs: the
//   outcome is logged); a truncated file whose header is intact: init() succeeds, the transcode fails without a caller error; jpeg_scans
//   (libjpeg): 257 and 316 scans fail in the decode (the 256-scan cap) with every method, y_flip and the mip chain, 253 and 256 scans decode
//   (Wuffs, whose cap is 32 scans, fails all four cleanly).
// - image/supported: is_image_input_supported() and is_transcode_format_supported() (the XUASTC LDR target set, and nothing before init()).
// - image/xcode/<input>/<format>: every target with the decode flag sets below equals a test-side reference made from the RGBA32 raster: block
//   formats basisu_rt_encode_image() with the documented flag/swizzle mapping, RGBA32/RGB565/BGR565/RGBA4444 per pixel math, PVRTC1 (power of 2
//   only, else a quiet false) encode_pvrtc1() on the edge-replicated image plus the 2x2 block minimum tiling and a zeroed rest. Every output byte is
//   written (two prefills); ignored flags change nothing; cDecodeFlagsTranscodeAlphaDataToOpaqueFormats changes only ETC1, ETC2 RGB and PVRTC1 RGB
//   of an image with alpha.
//   Every transcode that's compared with the reference (here and in swizzle, layout, pvrtc1_small, thread) runs with all three
//   libjpeg_decode_method values (auto, streaming, groups): each must equal the reference ("@wuffs" ignores the method: identical too).
//   With libjpeg, api_test is built with small libjpeg constants, target-wide (CMakeLists.txt, basisu_api_test.vcxproj), so the "@libjpeg" inputs
//   stream in many pieces; their outputs must still equal one whole-image reference:
//     BASISU_IMAGE_TRANSCODER_MAX_GROUP_BYTES 4096 (the minimum): groups of 4 to 40 rows.
//     BASISU_IMAGE_TRANSCODER_STREAM_MIN_BLOCKS_PER_STEP 80, _STREAM_STEPS_PER_THREAD 2, _MAX_STREAM_BYTES 65536 (32 KiB per buffer). With these:
//       multi-row steps with a partial last step: k23_64x48* (3 steps of 20 rows, the last 8), k23_100x150* (10 steps of 16 rows, the last 6),
//       k23_101x147_gray/_prog (10 steps of 16, the last 3); multithreaded (image/thread, image/stream/pool_layout): k23_256x128.jpg (16 steps of
//       8 rows; 4 buffers at 2-16 threads), k23_100x150.jpg at 3 threads (2 buffers); one step is over half the budget, so streaming stays single
//       threaded: k23_2048x8.jpg; one multithreaded buffer of 3 one-row steps that auto encodes with groups: k23_2048x12_gray.jpg; <= 64 blocks (always single threaded): k23_1x1/7x1/1x9/1x67/67x1/5x7 and the tiny JPEGs below.
//   Tiny JPEGs for the edge cases (widths 2 mod 4, heights 2 and 3; image/info and image/xcode, both decoders): k23_2x2, k23_2x3, k23_3x2, k23_6x6
//   (2x2 is a power of 2: PVRTC1 too), k23_10x14 (gray), k23_2x67 (progressive), k23_66x2. JPEG widths now cover every residue mod 4 (0: 4x512,
//   256x128, 64x48, 100x150, 2048x8; 1: 1x1, 1x9, 5x7, 101x147; 2: 2x*, 6x6, 10x14, 66x2; 3: 7x1, 3x2, 67x1), heights 1, 2, 3 and up.
// - image/swizzle/<input>/<format>: the channel swizzle (swizzle_r/g/b/a) against an independent oracle (the raster swizzled with a plain loop, then
//   the pre-swizzle reference code with the default packing): the identity spellings (all default, 0,1,2,3, mixes) equal the default byte for byte;
//   non-involutive cycles, duplicates, G into A, R,A for BC5, the constants 0 and 255 (4, 5) on every format, gray/gray+alpha/RGB/RGBA JPEG, PNG and
//   WebP inputs (an APNG's unwritten pixels too), PVRTC1 1x1..32x32; with alpha-to-opaque (applies iff the swizzled image has alpha, else ignored) and
//   BC7's exact opaque alpha; uncompressed with a non-identity swizzle and a wider pitch / clipped rows / a narrower dest.
//   (The byte identity of the identity swizzle and of the former channel0/channel1 calls with the pre-swizzle build was checked once, by hashes,
//   outside api_test.) image/swizzle/has_alpha/<input>: get_swizzled_has_alpha()'s truth table, == get_has_alpha() for the identity.
// - image/thread/<input>/<format>: cDecodeFlagsAllowJobPool with job pools of 2 and 16 threads, with each libjpeg_decode_method, equals the serial
//   output byte for byte (input: k23_256x128.jpg on each decoder). Task counts: Wuffs rt_encode targets queue exactly rt_encode_bands() tasks,
//   libjpeg streaming image_stream_tasks() (api_test.h), auto as many as the method it picks (image_auto_streams(); with the test constants libjpeg
//   groups queue none here, so auto's pick is observable); the uncompressed targets none; no tasks without the opt-in.
// - image/thread_auto/<input>: auto with the job pool takes groups for an image that fits one multithreaded streaming buffer with fewer than twice as
//   many steps as groups' rt_encode bands (k23_2048x12_gray.jpg: 3 steps of one 512-block row vs 3 bands), streams one that fits one buffer with at
//   least twice as many (k23_64x48.jpg: 3 steps, groups encode serially) and one that needs several buffers (k23_256x128.jpg): output == serial, task
//   count == the picked method's (image_auto_streams()), both picks literal with the test constants. P1's 4+ thread buffer cap (max(2T, ceil(steps/4))
//   steps) never binds with the test constants (STEPS_PER_THREAD 2: buffers are already 2T steps); the private image_torture's default-macro mirror
//   covers it.
// - image/thread_swizzle/<input>/<format>: non-identity swizzles (1,2,0,3 and 2,0,1,5) with cDecodeFlagsAllowJobPool (2 and 16 threads) on PVRTC1
//   (power of 2 inputs 1x1..256x128; PVRTC1 RGB with alpha-to-opaque too) and the uncompressed targets: threaded == serial == the oracle.
// - image/stream/pool_layout/<input>: libjpeg multithreaded streaming with test-side job pools that follow the transcoder_job_pool contract in
//   different ways (every task inline inside queue_task(); every task deferred to wait_group(), run in reverse order; real threads with seeded
//   per-task delays). A wrapper checks the group pairing (never two open, every begin_group() waited once, queue_task() only into the open group)
//   and that every queued task finished before the transcode returned. A padded pitch (gaps untouched), swizzled BC5/EAC RG11 and 3-cycles equal
//   the reference, with the mirrored and the literal task/group counts for the test constants (not only the mirror).
// The exhaustive job pool, task count and truncation matrices (every pool variant x input x method, JPEGs cut at many points) are tested outside
// api_test; here a truncated file is image/reject/truncated_data (each decoder).
// - image/layout/<input>/<format>: padded block pitch (the gaps untouched), exact and oversized buffers, uncompressed dests narrower/wider/shorter/
//   taller than the image (clipped or not written past the image, like the DDS transcoder), PVRTC1 with an explicit tight pitch and a zeroed rest.
// - image/pvrtc1_small/<input>/<format>: PVRTC1 below 8x8 texels with buffers of the level's own blocks, the 2x2 block minimum, and more.
// - image/misuse/<rule>: every caller error returns false, writes nothing and makes exactly one Debug caller-error record (PVRTC1 at a non power
//   of 2 size: a quiet false, no record); an invalid libjpeg_decode_method (every decoder); a swizzle value outside [-1, 5] in each slot (slots the
//   format doesn't store too); get_swizzled_has_alpha() before init() and out of range. basisu_transcoder_init() not being called isn't testable here (basisu_encoder_init() calls it at startup).
// - image/y_flip/...: the optional vertical flip (y_flip). The oracle (ref_xc()) flips the swizzled raster with a plain loop into a new image first,
//   so block padding repeats ITS last row (= the original row 0) and a clipped dest gets its first rows.
//   image/y_flip/<input>/<format>: every input x format vs the oracle with every libjpeg_decode_method (ignored with y_flip: all equal), small inputs
//   with the flags and swizzles too; flipped != unflipped for H >= 2 (rows differ, >= 64 pixels), == for H == 1; RGBA32 flipped back == the raster.
//   image/y_flip/thread/<input>/<format>: job pools of 2 and 16 threads, every method, == serial == the oracle (rt formats, PVRTC1, uncompressed);
//   rt formats queue exactly rt_encode_bands() tasks with every method (the flip ignores it: one banded whole-image encode), uncompressed none;
//   the wide k23_4096x5/6/7.jpg and jli_k23_4096x7_420_base.jpg (1024 blocks per row, 2 block rows: 2 bands, the last one padded for H % 4 != 0) must band (>= 2 tasks).
//   image/y_flip/png/<kind>/<WxH> (the owner's pre-flipped test): test-made lossless PNGs (gray, gray + alpha, RGB, RGBA; miniz's writer) and their
//   pre-flipped copies: original with y_flip == pre-flipped without (and the reverse) == the oracle, every format and uncompressed layout; W, H 1-9
//   and 13, H 10..33, 257, 510, tall-thin W 1-3 up to H 2047, one image over the group budget; flags/swizzles on small sizes; threaded == serial.
//   image/y_flip/jpeg_png/<input> ((PJ) libjpeg / (PW) Wuffs): the JPEG's unflipped RGBA32, flipped and written as a PNG without alpha (same
//   component count) == the JPEG with y_flip, every format/method, flags and swizzles; formats whose unflipped control already differs across the
//   decoders (BC7's packer choice: 1/3 vs 4 source components) are INFO, the oracle is their proof.
//   image/y_flip/fail/<input>: with y_flip a failed decode (truncated files; libjpeg: extraneous bytes before EOI, found only by jpeg_finish())
//   leaves the guard-filled dest untouched, every method, serial and threaded. image/layout and image/pvrtc1_small also run with y_flip, and every
//   image/misuse rule is checked with y_flip off and on.
// - image/mip/...: the mipmap chain (get_mip_chain_info(), transcode_mip_chain()) against an independent oracle written from the documented pipeline
//   with plain loops and its own long double tables (RGBA32 raster -> swizzle -> flip -> div4 fix-up -> 8-bit fold-in box chain -> renormalize,
//   output only, no equal-texel shortcut): every level of every format == ref_xc() of the oracle's level, byte for byte (so the shortcut is
//   byte-identical too); the info (sizes == basis_compute_transcoded_image_size_in_bytes(), out_units()); level 0 == transcode_image_level();
//   two fills (every byte written); guard bytes. tables: the oracle's tables (round trips, the 8-compare search == count == long double for all
//   65536 inputs, (sum + n / 2) / n), the integer renormalization within 1 code value of double. info_sweep: every size 1..70 x 1..70 and big
//   ones, every format, div4 mode, smallest dimension (1, 2, 4, 5, 16384) and level cap (0, 1, 3). xcode/<input>/<params>: 16 inputs (both
//   JPEG decoders, gray, progressive, 1-high/1-wide, odd, PVRTC1 sizes, APNG, jpegli 4:4:4 progressive and XYB) x 6 parameter sets (swizzle incl. constants, flip, div4 modes,
//   masks, limits, HQ, renormalize incl. sRGB bits, alpha-to-opaque). synthetic/<w>x<h>: random RGBA PNGs of edge sizes. solid, doubled,
//   flip_png (a pre-flipped PNG == m_y_flip, every div4 mode: point resampling commutes with the flip), srgb_pairs (every 2-code sRGB average),
//   normalize. simd: the library's box downsample internals (plain 2x2 rows, bucket inverse, SSE 4.1/WASM SIMD on and off, NEON) == a frozen copy
//   of main 98f0a8d2's scalar code on random images (every mask), the inverse for all 65536 inputs, the forward table, mip_normalize() == the oracle.
//   cr4: the cr4 filter's own downsample (vertical pass first, optional SSE 4.1/WASM SIMD on and off, NEON) == a frozen copy of main 0d3e0175's
//   generic separable code on random chains (every mask, odd/1-wide/1-high sizes, the extreme-sum patterns), every size 1..24 x 1..24, and the
//   16383/16384 x 1 and 1 x 16383/16384 strips (masks 0, 7, 15).
//   pitch/...: m_row_pitch_in_blocks_or_pixels: row + 0/1/5 per level == the tight chain's rows, padding untouched (box, cr4, block and
//   uncompressed formats); misuse (narrow by 1, too wide, a buffer 1 unit short, PVRTC1 wider; also on the last level: caller errors, nothing
//   written); PVRTC1 pitch = row; pvrtc1_smallest: the 1x1 level (2x2 blocks stored, row 1) takes pitch 1 only; pool/<set>: pitched levels through
//   the job pool (2/16 threads, banded on the 512x256 WebP; y_flip; y_flip + div4 on 61x37) == the serial tight chain, padding untouched.
//   thread/<input>: 2 and 16 threads == serial, tasks queued. misuse/<rule>: every caller error (Debug: one record; Release: false),
//   PVRTC1 non-power-of-2 (quiet), 3x3 + div4 -> 4x4 PVRTC1; corrupt/<input>: truncated files and garbage before EOI: false, nothing written.
//   filter/...: the separable filter (m_filter cCR4) against the oracle's 2D int64 sum: hand (fixed values worked out by hand on 8x1 and
//   1x8: spike, overshoot clamp, sRGB, alpha), hand_odd (3x1, 5x1, 1x3 by hand: the leftover odd column's small weight), worst_sum (0/255
//   patterns aligned to the tap signs in both axes, masks 15 and 0: the extreme sums, vs the oracle and the clamps), default (m_filter defaults to cBox; explicit cBox == default; cBox 0, cCR4 1, value 1 == cCR4; cr4 differs from the box),
//   sizes/<w>x<h> (1x1, 1xN, Nx1, odd, powers of 2, 517x301: every parameter set incl. masks, alpha, renormalize), solid (every size and mask:
//   solid in, solid out), xcode (two real inputs, every format).
// - image/rgba32/...: raw RGBA input (init_rgba32()): see check_rgba32_img().
// - image/jxl/...: JPEG XL (BASISD_SUPPORT_IMAGE_DECODER_LIBJXL; without Wuffs the reference comparisons SKIP): see check_jxl(). The LDR .jxl files are also inputs of every case above.
// - image/api/...: every image-API build (decoders or not): see check_image_api_any_build(). Without the Wuffs and libjpeg decoders (the default build)
// only these and the version cases run; with BASISD_SUPPORT_IMAGE_INPUT=0 the group makes one skipped case, image/not_compiled.
#include "api_test.h"
#define MINIZ_HEADER_FILE_ONLY
#include "../encoder/basisu_miniz.h"
#include <memory>
#include <chrono>
#include <thread>
#include <functional>
#include <cmath>

using namespace basist;

namespace at
{
#if BASISD_SUPPORT_IMAGE_INPUT
	// ---- Decoder-free mipmap tables, oracle helpers, and internal SIMD/CR4 unit tests (run in every BASISD_SUPPORT_IMAGE_INPUT build,
	// even when all file decoders are compiled out).
	struct mip_tabs
	{
		uint16_t to16[256];
		uint16_t th[255];
		uint16_t rs[96];
		mip_tabs()
		{
			auto s2l = [](long double v) { return (v <= 0.04045L) ? (v / 12.92L) : powl((v + 0.055L) / 1.055L, 2.4L); };
			for (int v = 0; v < 256; v++)
				to16[v] = (uint16_t)floorl(65535.0L * s2l(v / 255.0L) + 0.5L);
			for (int i = 0; i < 255; i++)
				th[i] = (uint16_t)ceill(65535.0L * s2l((i + 0.5L) / 255.0L));
			for (int i = 0; i < 96; i++)
				rs[i] = (uint16_t)floorl(32768.0L / sqrtl((i + 32 + 0.5L) / 128.0L) + 0.5L);
		}
		// 16-bit linear -> sRGB code: a plain count of the thresholds (no search).
		uint32_t to8(uint32_t x) const { uint32_t n = 0; for (int i = 0; i < 255; i++) n += (x >= th[i]) ? 1 : 0; return n; }
	};
	static const mip_tabs& mtabs() { static const mip_tabs s_t; return s_t; }

	struct mimg
	{
		uint32_t w = 0, h = 0;
		bytes px;
		void init(uint32_t ww, uint32_t hh) { w = ww; h = hh; px.resize((size_t)w * h * 4); }
		uint8_t* at(uint32_t x, uint32_t y) { return &px[((size_t)y * w + x) * 4]; }
		const uint8_t* at(uint32_t x, uint32_t y) const { return &px[((size_t)y * w + x) * 4]; }
	};

	// The box: columns 2x, 2x + 1 (+ 2x + 2 for the last column of an odd width >= 3; only column 0 for width 1), the same for rows; (sum + n / 2) / n.
	static void orc_box(const mimg& a, mimg& b, uint32_t mask)
	{
		const mip_tabs& T = mtabs();
		b.init(basisu::maximum<uint32_t>(1, a.w / 2), basisu::maximum<uint32_t>(1, a.h / 2));
		for (uint32_t y = 0; y < b.h; y++)
			for (uint32_t x = 0; x < b.w; x++)
			{
				uint32_t xs[3], ys[3], nx = 0, ny = 0;
				if (a.w == 1)
					xs[nx++] = 0;
				else
				{
					xs[nx++] = 2 * x; xs[nx++] = 2 * x + 1;
					if ((x == b.w - 1) && (a.w & 1))
						xs[nx++] = 2 * x + 2;
				}
				if (a.h == 1)
					ys[ny++] = 0;
				else
				{
					ys[ny++] = 2 * y; ys[ny++] = 2 * y + 1;
					if ((y == b.h - 1) && (a.h & 1))
						ys[ny++] = 2 * y + 2;
				}
				const uint32_t n = nx * ny;
				for (uint32_t c = 0; c < 4; c++)
				{
					const bool srgb = ((mask >> c) & 1) != 0;
					uint32_t sum = 0;
					for (uint32_t j = 0; j < ny; j++)
						for (uint32_t i = 0; i < nx; i++)
						{
							const uint32_t v = a.at(xs[i], ys[j])[c];
							sum += srgb ? T.to16[v] : v;
						}
					const uint32_t avg = (sum + n / 2) / n;
					b.at(x, y)[c] = (uint8_t)(srgb ? T.to8(avg) : avg);
				}
			}
	}

	// cNormalizeXYZ, an independent copy of the documented integer algorithm.
	static void orc_normalize(const uint8_t* in, uint8_t* out, uint32_t mask)
	{
		const mip_tabs& T = mtabs();
		memcpy(out, in, 4);
		int64_t s[3];
		uint64_t n = 0;
		for (uint32_t c = 0; c < 3; c++)
		{
			const int64_t x = ((mask >> c) & 1) ? (int64_t)T.to16[in[c]] : (int64_t)in[c] * 257;
			s[c] = 2 * x - 65535;
			n += (uint64_t)(s[c] * s[c]);
		}
		if (n < (1ULL << 24))
			return;
		int lz = 0;
		while (!((n << lz) >> 63))
			lz++;
		lz &= ~1;
		const uint64_t m = n << lz;
		const uint64_t r0 = T.rs[(m >> 57) - 32];
		const uint64_t f = (3ULL << 30) - (((m >> 32) * (r0 * r0)) >> 32);
		const int64_t r1 = (int64_t)((r0 * f) >> 31);
		const int sh = 47 - lz / 2;
		for (uint32_t c = 0; c < 3; c++)
		{
			int64_t v = 65535 * (((int64_t)1 << sh) + s[c] * r1) + ((int64_t)1 << sh);
			if (v < 0)
				v = 0;
			v >>= (sh + 1);
			if (v > 65535)
				v = 65535;
			out[c] = (uint8_t)(((mask >> c) & 1) ? T.to8((uint32_t)v) : (((uint32_t)v + 128) / 257));
		}
	}

	// The same in double (the float sanity check: within 1 code value of the integer algorithm).
	static void dbl_normalize(const uint8_t* in, uint8_t* out, uint32_t mask)
	{
		const mip_tabs& T = mtabs();
		memcpy(out, in, 4);
		double s[3], n = 0;
		for (uint32_t c = 0; c < 3; c++)
		{
			const double x = ((mask >> c) & 1) ? (double)T.to16[in[c]] : in[c] * 257.0;
			s[c] = 2 * x - 65535;
			n += s[c] * s[c];
		}
		if (n < 16777216.0)
			return;
		const double len = sqrt(n);
		for (uint32_t c = 0; c < 3; c++)
		{
			double v = floor(65535.0 * (1.0 + s[c] / len) / 2.0 + 0.5);
			v = basisu::clamp(v, 0.0, 65535.0);
			out[c] = (uint8_t)(((mask >> c) & 1) ? T.to8((uint32_t)v) : (uint32_t)floor(v / 257.0 + 0.5));
		}
	}

	static void check_mip_tables()
	{
		if (!case_begin("image/mip/tables"))
			return;
		const mip_tabs& T = mtabs();
		for (uint32_t v = 0; v < 256; v++)
		{
			if (T.to8(T.to16[v]) != v)
				case_fail("sRGB round trip of %u gives %u", v, T.to8(T.to16[v]));
			if ((v * 257 + 128) / 257 != v)
				case_fail("linear round trip of %u", v);
		}
		for (uint32_t i = 0; i + 1 < 255; i++)
			if (T.th[i] >= T.th[i + 1])
				case_fail("thresholds %u, %u not increasing", i, i + 1);
		// The documented search (8 compares) equals the count for all 65536 inputs; exact rounding vs long double.
		for (uint32_t x = 0; x < 65536; x++)
		{
			const uint16_t* t = T.th;
			uint32_t s = (uint32_t)(x >= t[127]) << 7;
			s += (uint32_t)(x >= t[s + 63]) << 6; s += (uint32_t)(x >= t[s + 31]) << 5; s += (uint32_t)(x >= t[s + 15]) << 4;
			s += (uint32_t)(x >= t[s + 7]) << 3; s += (uint32_t)(x >= t[s + 3]) << 2; s += (uint32_t)(x >= t[s + 1]) << 1; s += (uint32_t)(x >= t[s]);
			const long double l = x / 65535.0L;
			const long double sr = (l <= 0.0031308L) ? (l * 12.92L) : (1.055L * powl(l, 1.0L / 2.4L) - 0.055L);
			const uint32_t exact = (uint32_t)floorl(sr * 255.0L + 0.5L);
			if ((s != T.to8(x)) || (s != exact))
			{
				case_fail("linear %u: search %u, count %u, long double %u", x, s, T.to8(x), exact);
				break;
			}
		}
		// (sum + n / 2) / n is the exactly rounded mean (no ties for n = 3, 9; ties round up for 2, 4, 6).
		static const uint32_t s_n[] = { 1, 2, 3, 4, 6, 9 };
		for (uint32_t n : s_n)
			for (uint32_t sum = 0; sum <= 255 * n; sum++)
				if ((sum + n / 2) / n != (uint32_t)floor((double)sum / n + 0.5))
					case_fail("n %u sum %u", n, sum);
		// The documented normalize vs double: within 1 code value (a sample of the whole 8-bit cube, both kinds).
		uint32_t comps = 0, off1 = 0;
		for (uint32_t mask = 0; mask <= 7; mask += 7)
			for (uint32_t r = 0; r < 256; r += 3)
				for (uint32_t g = 0; g < 256; g += 5)
					for (uint32_t b = 0; b < 256; b += 7)
					{
						const uint8_t in[4] = { (uint8_t)r, (uint8_t)g, (uint8_t)b, 77 };
						uint8_t a[4], d[4];
						orc_normalize(in, a, mask);
						dbl_normalize(in, d, mask);
						for (uint32_t c = 0; c < 4; c++)
						{
							const int diff = abs((int)a[c] - (int)d[c]);
							comps++;
							off1 += (diff == 1) ? 1 : 0;
							if (diff > 1)
								case_fail("normalize %u,%u,%u mask %u: channel %u integer %u double %u", r, g, b, mask, c, a[c], d[c]);
						}
					}
		if (g_opts.m_verbose)
			printf("  normalize vs double: %u of %u components differ by 1\n", off1, comps);
		case_end();
	}

	// ---- image/mip/simd and image/mip/cr4: the library's box and cr4 downsample internals (reached through at_transcoder.cpp, this test's own transcoder build).
	void mip_internal_downsample(const color32* pSrc, uint32_t src_w, uint32_t src_h, color32* pDst, uint32_t srgb_mask);
	void mip_internal_downsample_cr4(const color32* pSrc, uint32_t src_w, uint32_t src_h, color32* pDst, uint32_t srgb_mask);
	void mip_internal_normalize(const color32* pSrc, color32* pDst, size_t num_texels, uint32_t srgb_mask);
	uint32_t mip_internal_linear16_to_srgb8(uint32_t x);
	const uint16_t* mip_internal_srgb8_to_linear16();
	const uint16_t* mip_internal_thresholds();
	uint32_t mip_internal_simd_kind();
	bool transcoder_internal_set_simd(bool on);

	// Frozen scalar reference copies of main 98f0a8d2's box downsample and main 0d3e0175's separable cr4 downsample.
	namespace mip_frozen
	{
		static inline uint32_t to8(const uint16_t* t, uint32_t x)
		{
			uint32_t s = (uint32_t)(x >= t[127]) << 7;
			s += (uint32_t)(x >= t[s + 63]) << 6;
			s += (uint32_t)(x >= t[s + 31]) << 5;
			s += (uint32_t)(x >= t[s + 15]) << 4;
			s += (uint32_t)(x >= t[s + 7]) << 3;
			s += (uint32_t)(x >= t[s + 3]) << 2;
			s += (uint32_t)(x >= t[s + 1]) << 1;
			s += (uint32_t)(x >= t[s]);
			return s;
		}
		static inline uint32_t avg(uint32_t sum, uint32_t n) { return (n == 4) ? ((sum + 2) >> 2) : ((sum + (n >> 1)) / n); }
		static inline color32 box_texel(const mip_tabs& T, const color32* p, uint32_t pitch, uint32_t tx, uint32_t ty, uint32_t srgb_mask)
		{
			color32 t[9];
			uint32_t n = 0;
			for (uint32_t y = 0; y < ty; y++)
				for (uint32_t x = 0; x < tx; x++)
					t[n++] = p[x + (size_t)y * pitch];
			uint32_t i = 1;
			while ((i < n) && (t[i].m == t[0].m))
				i++;
			if (i == n)
				return t[0];
			color32 r;
			for (uint32_t c = 0; c < 4; c++)
			{
				const uint32_t v0 = t[0].c[c];
				bool all_equal = true;
				for (i = 1; i < n; i++)
					all_equal = all_equal && (t[i].c[c] == v0);
				if (all_equal)
				{
					r.c[c] = (uint8_t)v0;
					continue;
				}
				uint32_t sum = 0;
				if (srgb_mask & (1U << c))
				{
					for (i = 0; i < n; i++)
						sum += T.to16[t[i].c[c]];
					r.c[c] = (uint8_t)to8(T.th, avg(sum, n));
				}
				else
				{
					for (i = 0; i < n; i++)
						sum += t[i].c[c];
					r.c[c] = (uint8_t)avg(sum, n);
				}
			}
			return r;
		}
		static void downsample(const color32* pSrc, uint32_t src_w, uint32_t src_h, color32* pDst, uint32_t srgb_mask)
		{
			const mip_tabs& T = mtabs();
			const uint32_t dst_w = basisu::maximum<uint32_t>(1, src_w >> 1), dst_h = basisu::maximum<uint32_t>(1, src_h >> 1);
			for (uint32_t y = 0; y < dst_h; y++)
			{
				const uint32_t ty = (y == (dst_h - 1)) ? (src_h - 2 * (dst_h - 1)) : 2;
				const color32* pSrc_row = pSrc + (size_t)(2 * y) * src_w;
				color32* pDst_row = pDst + (size_t)y * dst_w;
				for (uint32_t x = 0; x < dst_w; x++)
				{
					const uint32_t tx = (x == (dst_w - 1)) ? (src_w - 2 * (dst_w - 1)) : 2;
					pDst_row[x] = box_texel(T, pSrc_row + 2 * x, src_w, tx, ty, srgb_mask);
				}
			}
		}
		// A frozen copy of main 0d3e0175's mip_downsample_sep() (the generic separable downsample, which cr4 used then; since removed from the
		// library with the k6b filter), on the oracle's tables: the horizontal pass first into a ring of int32 rows, then the vertical pass and one
		// rounding. Called with the cr4 kernel only.
		static void downsample_sep(const int32_t* w, int n, uint32_t m_shift, const color32* pSrc, uint32_t src_w, uint32_t src_h, color32* pDst, uint32_t srgb_mask)
		{
			const mip_tabs& T = mtabs();
			const uint32_t dst_w = basisu::maximum<uint32_t>(1, src_w >> 1), dst_h = basisu::maximum<uint32_t>(1, src_h >> 1);
			const int first = 1 - n / 2;
			const uint32_t shift = 2 * m_shift;
			const size_t ring_pitch = (size_t)dst_w * 4;
			std::vector<int32_t> ring((size_t)n * ring_pitch);
			std::vector<uint16_t> lin((size_t)src_w * 4);
			auto clampi = [](int i, uint32_t size) { return (i <= 0) ? 0 : basisu::minimum<uint32_t>((uint32_t)i, size - 1); };
			uint32_t next_row = 0;
			for (uint32_t y = 0; y < dst_h; y++)
			{
				const uint32_t last_row = basisu::minimum<uint32_t>(2 * y + n / 2, src_h - 1);
				for (; next_row <= last_row; next_row++)
				{
					const color32* pRow = pSrc + (size_t)next_row * src_w;
					for (uint32_t x = 0; x < src_w; x++)
						for (uint32_t c = 0; c < 4; c++)
							lin[x * 4 + c] = (srgb_mask & (1U << c)) ? T.to16[pRow[x].c[c]] : pRow[x].c[c];
					int32_t* pH = ring.data() + (next_row % (uint32_t)n) * ring_pitch;
					for (uint32_t x = 0; x < dst_w; x++)
					{
						int32_t sum[4] = { 0, 0, 0, 0 };
						for (int t = 0; t < n; t++)
						{
							const uint16_t* pL = lin.data() + (size_t)clampi((int)(2 * x) + first + t, src_w) * 4;
							for (uint32_t c = 0; c < 4; c++)
								sum[c] += w[t] * (int32_t)pL[c];
						}
						memcpy(pH + (size_t)x * 4, sum, sizeof(sum));
					}
				}
				const int32_t* pRows[6];
				for (int t = 0; t < n; t++)
					pRows[t] = ring.data() + (clampi((int)(2 * y) + first + t, src_h) % (uint32_t)n) * ring_pitch;
				color32* pDst_row = pDst + (size_t)y * dst_w;
				for (uint32_t x = 0; x < dst_w; x++)
				{
					color32 r;
					for (uint32_t c = 0; c < 4; c++)
					{
						int32_t sum = (int32_t)1 << (shift - 1);
						for (int t = 0; t < n; t++)
							sum += w[t] * pRows[t][x * 4 + c];
						const bool srgb = (srgb_mask & (1U << c)) != 0;
						const uint32_t v = (sum <= 0) ? 0 : basisu::minimum<uint32_t>((uint32_t)sum >> shift, srgb ? 65535 : 255);
						r.c[c] = (uint8_t)(srgb ? to8(T.th, v) : v);
					}
					pDst_row[x] = r;
				}
			}
		}
	}

	// The whole chain as transcode_mip_chain() makes it: level 1 from the image into one buffer, then in place. All levels concatenated into out.
	static void mip_simd_chain(bool library, const std::vector<color32>& img, uint32_t w, uint32_t h, uint32_t mask, std::vector<color32>& out)
	{
		std::vector<color32> buf((size_t)basisu::maximum<uint32_t>(1, w >> 1) * basisu::maximum<uint32_t>(1, h >> 1));
		out.clear();
		const color32* pSrc = img.data();
		while ((w > 1) || (h > 1))
		{
			if (library)
				mip_internal_downsample(pSrc, w, h, buf.data(), mask);
			else
				mip_frozen::downsample(pSrc, w, h, buf.data(), mask);
			w = basisu::maximum<uint32_t>(1, w >> 1);
			h = basisu::maximum<uint32_t>(1, h >> 1);
			out.insert(out.end(), buf.begin(), buf.begin() + (size_t)w * h);
			pSrc = buf.data();
		}
	}

	static void check_mip_simd()
	{
		if (!case_begin("image/mip/simd"))
			return;
		const mip_tabs& T = mtabs();
		const uint16_t* pF = mip_internal_srgb8_to_linear16();
		const uint16_t* pTh = mip_internal_thresholds();
		for (uint32_t v = 0; v < 256; v++)
		{
			if (pF[v] != T.to16[v])
				case_fail("forward table %u: library %u, oracle %u", v, pF[v], T.to16[v]);
			if (mip_internal_linear16_to_srgb8(pF[v]) != v)
				case_fail("forward %u round trip gives %u", v, mip_internal_linear16_to_srgb8(pF[v]));
		}
		for (uint32_t i = 0; i < 255; i++)
			if (pTh[i] != T.th[i])
				case_fail("threshold %u: library %u, oracle %u", i, pTh[i], T.th[i]);
		uint32_t inv_bad = 0;
		for (uint32_t x = 0; x < 65536; x++)
			if (mip_internal_linear16_to_srgb8(x) != T.to8(x))
			{
				if (!inv_bad)
					case_fail("inverse %u: library %u, count %u", x, mip_internal_linear16_to_srgb8(x), T.to8(x));
				inv_bad++;
			}
		if (inv_bad)
			case_fail("inverse: %u of 65536 inputs differ", inv_bad);

		const uint32_t simd_kind = mip_internal_simd_kind();
		const bool simd_was = transcoder_internal_set_simd(false);
		transcoder_internal_set_simd(simd_was);
		uint64_t rng = 0x9E3779B97F4A7C15ULL;
		auto rnd = [&rng]() { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 16); };
		const uint32_t num_images = g_opts.full() ? 4000 : 1000;
		uint32_t num_chains = 0, fails = 0;
		std::vector<color32> img, ref, out;
		// The SIMD "on" pass only where it can run (no SIGILL on a CPU without SSE 4.1); the "off" pass always.
		const bool simd_ok = (simd_kind != 0) && basist::basisu_transcoder_is_simd_available();
		// basisu_transcoder_is_simd_enabled() follows the switch for both SSE 4.1/WASM SIMD and NEON: off -> false, on -> true.
		for (uint32_t pass = simd_ok ? 0U : 1U; pass < 2U; pass++)
		{
			transcoder_internal_set_simd(pass == 0);
			const bool want = simd_ok && (pass == 0);
			if (basist::basisu_transcoder_is_simd_enabled() != want)
				case_fail("SIMD switch %s: basisu_transcoder_is_simd_enabled() = %d (kind \"%s\"), expected %d", (pass == 0) ? "on" : "off",
					basist::basisu_transcoder_is_simd_enabled(), basist::basisu_transcoder_get_simd_kind(), want);
		}
		transcoder_internal_set_simd(simd_was);
		for (uint32_t k = 0; (k < num_images) && (fails < 4); k++)
		{
			const uint32_t mask = k & 15, kind = (k >> 4) % 5;
			uint32_t w = 1 + rnd() % ((k % 7) ? 300 : 9), h = 1 + rnd() % ((k % 5) ? 300 : 9);
			if ((k % 23) == 0)
				w = 1;
			if ((k % 29) == 0)
				h = 1;
			img.resize((size_t)w * h);
			const uint32_t base = rnd(), lo = rnd() & 0xFFFFFF;
			for (uint32_t y = 0; y < h; y++)
				for (uint32_t x = 0; x < w; x++)
				{
					color32& c = img[(size_t)y * w + x];
					const uint32_t r = rnd();
					switch (kind)
					{
					case 0: c.m = r ^ (rnd() << 16); break;																		// noise
					case 1: for (uint32_t i = 0; i < 4; i++) c.c[i] = (uint8_t)((x * (i + 1) * 255) / w + (y * 255) / h + (r >> (8 * i) & 7)); break;	// gradient
					case 2: { const uint32_t cell = ((x >> 3) * 2654435761U) ^ ((y >> 3) * 40503U); c.m = base * (cell | 1); if ((r & 63) == 0) c.c[r >> 30] ^= 1; break; }	// flat cells
					case 3: c.m = (r & 1) ? 0xFFFFFFFFU : base; break;																// two levels
					default: c.m = lo + ((r & 0x01010101U) * ((r >> 8) & 1)); break;											// near constant
					}
				}
			mip_simd_chain(false, img, w, h, mask, ref);
			for (uint32_t pass = simd_ok ? 0U : 1U; pass < 2U; pass++)
			{
				transcoder_internal_set_simd(pass == 0);
				mip_simd_chain(true, img, w, h, mask, out);
				num_chains++;
				if ((out.size() != ref.size()) || (out.size() && (memcmp(out.data(), ref.data(), out.size() * sizeof(color32)) != 0)))
				{
					size_t i = 0;
					while ((i < out.size()) && (out[i].m == ref[i].m))
						i++;
					case_fail("chain %u (%ux%u, mask %u, kind %u, SIMD %s): texel %zu of the levels: library %08X, frozen %08X", k, w, h, mask, kind,
						(simd_kind == 0) ? "not compiled" : ((simd_kind == 2) ? ((pass == 0) ? "NEON on" : "NEON off") : ((pass == 0) ? "SSE 4.1 on" : "SSE 4.1 off")), i, (i < out.size()) ? out[i].m : 0U, (i < ref.size()) ? ref[i].m : 0U);
					fails++;
				}
			}
		}
		transcoder_internal_set_simd(simd_was);

		// Normalize: every mask (only bits 0-2 matter), the RGB cube sampled (step 5; --full: every value), alpha varied.
		const uint32_t step = g_opts.full() ? 1 : 5;
		std::vector<color32> nin, nout;
		uint32_t norm_bad = 0;
		for (uint32_t mask = 0; mask < 16; mask++)
		{
			if (!g_opts.full() && (mask & 8) && (mask != 8) && (mask != 15))
				continue;
			for (uint32_t r = 0; r < 256; r += step)
			{
				nin.clear();
				for (uint32_t g = 0; g < 256; g += step)
					for (uint32_t b = 0; b < 256; b += step)
					{
						color32 c;
						c.c[0] = (uint8_t)r; c.c[1] = (uint8_t)g; c.c[2] = (uint8_t)b; c.c[3] = (uint8_t)(r ^ g ^ b);
						nin.push_back(c);
					}
				nout.resize(nin.size());
				mip_internal_normalize(nin.data(), nout.data(), nin.size(), mask);
				for (size_t i = 0; i < nin.size(); i++)
				{
					uint8_t o[4];
					orc_normalize(nin[i].c, o, mask);
					if (memcmp(o, nout[i].c, 4) != 0)
					{
						if (norm_bad++ < 4)
							case_fail("normalize %u,%u,%u mask %u: library %u,%u,%u, oracle %u,%u,%u", nin[i].c[0], nin[i].c[1], nin[i].c[2], mask,
								nout[i].c[0], nout[i].c[1], nout[i].c[2], o[0], o[1], o[2]);
					}
				}
			}
		}
		if (g_opts.m_verbose)
			printf("  %u chains (SIMD: %s), inverse 65536/65536, normalize mismatches %u\n", num_chains,
				(simd_kind == 0) ? "none compiled" : ((simd_kind == 2) ? (simd_ok ? "NEON on + off" : "NEON compiled, unavailable") : (simd_ok ? "SSE 4.1/WASM SIMD on + off" : "SSE 4.1/WASM SIMD compiled, CPU lacks it: off only")), norm_bad);
		case_end();
	}

	static void mip_cr4_chain(bool library, const std::vector<color32>& img, uint32_t w, uint32_t h, uint32_t mask, std::vector<color32>& out)
	{
		static const int32_t s_cr4[4] = { -1, 9, 9, -1 };
		std::vector<color32> buf((size_t)basisu::maximum<uint32_t>(1, w >> 1) * basisu::maximum<uint32_t>(1, h >> 1));
		out.clear();
		const color32* pSrc = img.data();
		while ((w > 1) || (h > 1))
		{
			if (library)
				mip_internal_downsample_cr4(pSrc, w, h, buf.data(), mask);
			else
				mip_frozen::downsample_sep(s_cr4, 4, 4, pSrc, w, h, buf.data(), mask);
			w = basisu::maximum<uint32_t>(1, w >> 1);
			h = basisu::maximum<uint32_t>(1, h >> 1);
			out.insert(out.end(), buf.begin(), buf.begin() + (size_t)w * h);
			pSrc = buf.data();
		}
	}

	static void check_mip_cr4()
	{
		if (!case_begin("image/mip/cr4"))
			return;
		const uint32_t simd_kind = mip_internal_simd_kind();
		const bool simd_was = transcoder_internal_set_simd(false);
		transcoder_internal_set_simd(simd_was);
		const bool simd_ok = (simd_kind != 0) && basist::basisu_transcoder_is_simd_available();
		uint64_t rng = 0xC2B2AE3D27D4EB4FULL;
		auto rnd = [&rng]() { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return (uint32_t)(rng >> 16); };
		auto fill = [&rnd](std::vector<color32>& img, uint32_t w, uint32_t h, uint32_t kind)
		{
			img.resize((size_t)w * h);
			const uint32_t base = rnd();
			for (uint32_t y = 0; y < h; y++)
				for (uint32_t x = 0; x < w; x++)
				{
					color32& c = img[(size_t)y * w + x];
					const uint32_t r = rnd();
					const bool ax = (x & 3) < 2, ay = (y & 3) < 2;
					switch (kind)
					{
					case 0: c.m = r ^ (rnd() << 16); break;
					case 1: for (uint32_t i = 0; i < 4; i++) c.c[i] = (uint8_t)((x * (i + 1) * 255) / w + (y * 255) / h + ((r >> (8 * i)) & 7)); break;
					case 2: c.m = ((x ^ y) & 1) ? 0xFFFFFFFFU : 0; break;
					case 3: c.m = (((x >> 1) ^ (y >> 1)) & 1) ? 0xFFFFFFFFU : 0; break;
					case 4: c.m = (r & 1) ? 0xFFFFFFFFU : base; break;
					default: c.m = ((ax == ay) != (kind == 6)) ? 0xFFFFFFFFU : 0; break;
					}
				}
		};
		const uint32_t num_images = g_opts.full() ? 3000 : 700;
		uint32_t num_chains = 0, fails = 0;
		std::vector<color32> img, ref, out;
		auto run = [&](uint32_t w, uint32_t h, uint32_t mask, uint32_t kind, const char* pWhat)
		{
			mip_cr4_chain(false, img, w, h, mask, ref);
			for (uint32_t pass = simd_ok ? 0U : 1U; pass < 2U; pass++)
			{
				transcoder_internal_set_simd(pass == 0);
				mip_cr4_chain(true, img, w, h, mask, out);
				num_chains++;
				if (out != ref)
				{
					size_t i = 0;
					while ((i < out.size()) && (i < ref.size()) && (out[i].m == ref[i].m))
						i++;
					if (fails++ < 4)
						case_fail("%s %ux%u, mask %u, kind %u, SIMD %s: texel %zu of the levels: library %08X, frozen %08X", pWhat, w, h, mask, kind,
							(simd_kind == 0) ? "not compiled" : ((simd_kind == 2) ? ((pass == 0) ? "NEON on" : "NEON off") : ((pass == 0) ? "SSE 4.1 on" : "SSE 4.1 off")), i, (i < out.size()) ? out[i].m : 0U, (i < ref.size()) ? ref[i].m : 0U);
				}
			}
		};
		for (uint32_t k = 0; (k < num_images) && (fails < 4); k++)
		{
			const uint32_t mask = k & 15, kind = (k >> 4) % 7;
			uint32_t w = 1 + rnd() % ((k % 7) ? 300 : 12), h = 1 + rnd() % ((k % 5) ? 300 : 12);
			if ((k % 23) == 0)
				w = 1;
			if ((k % 29) == 0)
				h = 1;
			fill(img, w, h, kind);
			run(w, h, mask, kind, "random chain");
		}
		for (uint32_t w = 1; (w <= 24) && (fails < 4); w++)
			for (uint32_t h = 1; h <= 24; h++)
				for (uint32_t mask = 0; mask < 16; mask++)
				{
					const uint32_t kind = (w + h + mask) % 7;
					fill(img, w, h, kind);
					run(w, h, mask, kind, "small");
				}
		// The longest strips (16384 = BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION, and one less: odd), both orientations: all-linear, RGB and RGBA masks.
		static const uint32_t s_strips[][2] = { { 16383, 1 }, { 16384, 1 }, { 1, 16383 }, { 1, 16384 } };
		for (const auto& sz : s_strips)
			for (const uint32_t mask : { 0U, 7U, 15U })
			{
				if (fails >= 4)
					break;
				const uint32_t kind = (sz[0] + mask) % 7;
				fill(img, sz[0], sz[1], kind);
				run(sz[0], sz[1], mask, kind, "strip");
			}
		transcoder_internal_set_simd(simd_was);
		if (g_opts.m_verbose)
			printf("  %u chains (SIMD: %s)\n", num_chains,
				(simd_kind == 0) ? "none compiled" : ((simd_kind == 2) ? (simd_ok ? "NEON on + off" : "NEON compiled, unavailable") : (simd_ok ? "SSE 4.1/WASM SIMD on + off" : "SSE 4.1/WASM SIMD compiled, CPU lacks it: off only")));
		case_end();
	}
#endif // BASISD_SUPPORT_IMAGE_INPUT

#if BASISD_SUPPORT_IMAGE_DECODER_WUFFS || BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG || BASISD_SUPPORT_IMAGE_DECODER_LIBJXL
	typedef transcoder_texture_format tf;

	static const char* const s_file = "basisu_image_transcoder.inl";
	static const char* const s_func = "transcode_image_level";

	// The documented target set (the XUASTC LDR targets plus BC2).
	static const tf g_formats[] = { tf::cTFBC1_RGB, tf::cTFBC2_RGBA, tf::cTFBC3_RGBA, tf::cTFBC4_R, tf::cTFBC5_RG, tf::cTFBC7_RGBA, tf::cTFBC7_ALT, tf::cTFASTC_LDR_4x4_RGBA,
		tf::cTFETC1_RGB, tf::cTFETC2_RGB, tf::cTFETC2_RGBA, tf::cTFETC2_EAC_R11, tf::cTFETC2_EAC_RG11, tf::cTFPVRTC1_4_RGB, tf::cTFPVRTC1_4_RGBA,
		tf::cTFRGBA32, tf::cTFRGB565, tf::cTFBGR565, tf::cTFRGBA4444 };

	static bool in_format_set(tf f)
	{
		for (tf g : g_formats)
			if (g == f)
				return true;
		return false;
	}
	static bool is_unc(tf f) { return (f == tf::cTFRGBA32) || (f == tf::cTFRGB565) || (f == tf::cTFBGR565) || (f == tf::cTFRGBA4444); }
	static bool is_one_chan(tf f) { return (f == tf::cTFBC4_R) || (f == tf::cTFETC2_EAC_R11); }
	static bool is_two_chan(tf f) { return (f == tf::cTFBC5_RG) || (f == tf::cTFETC2_EAC_RG11); }
	// The targets cDecodeFlagsTranscodeAlphaDataToOpaqueFormats changes (for an image with alpha): the opaque ones. PVRTC1 RGBA gets from_alpha too,
	// but encode_pvrtc1() only uses it for PVRTC1 RGB (as the other transcoders' PVRTC1 RGBA ignores the flag).
	static bool is_alpha_to_opaque_target(tf f) { return (f == tf::cTFETC1_RGB) || (f == tf::cTFETC2_RGB) || (f == tf::cTFPVRTC1_4_RGB); }

	static const char* dec_name(jpeg_decoder d) { return (d == jpeg_decoder::cLibJPEG) ? "libjpeg" : ((d == jpeg_decoder::cWuffs) ? "wuffs" : ((d == jpeg_decoder::cLibJXL) ? "libjxl" : "auto")); }

	// ---- The inputs (test_files/image_input/). m_comps: what both decoders must report (-1: decoder-dependent, logged with -v).
	// JPEG XL only: m_pRef, a PNG/WebP here whose Wuffs decode the RGBA32 output must equal exactly (lossless files); m_linear: m_is_srgb is false.
	struct src_file { const char* m_pName; image_format m_fmt; uint32_t m_w, m_h; int m_comps; const char* m_pRef = nullptr; bool m_linear = false; };
	static const src_file g_files[] = {
		{ "k23_64x48.jpg", image_format::cJPEG, 64, 48, 3 }, { "k23_64x48_gray.jpg", image_format::cJPEG, 64, 48, 1 },
		{ "k23_64x48_prog.jpg", image_format::cJPEG, 64, 48, 3 }, { "k23_256x128.jpg", image_format::cJPEG, 256, 128, 3 },
		{ "k23_1x1.jpg", image_format::cJPEG, 1, 1, 3 }, { "k23_7x1.jpg", image_format::cJPEG, 7, 1, 3 }, { "k23_1x9.jpg", image_format::cJPEG, 1, 9, 3 },
		{ "k23_100x150.jpg", image_format::cJPEG, 100, 150, 3 }, { "k23_100x150_444.jpg", image_format::cJPEG, 100, 150, 3 },
		{ "k23_100x150_422.jpg", image_format::cJPEG, 100, 150, 3 }, { "k23_101x147_gray.jpg", image_format::cJPEG, 101, 147, 1 },
		{ "k23_101x147_prog.jpg", image_format::cJPEG, 101, 147, 3 }, { "k23_4x512.jpg", image_format::cJPEG, 4, 512, 3 },
		{ "k23_2048x8.jpg", image_format::cJPEG, 2048, 8, 3 }, { "k23_2048x12_gray.jpg", image_format::cJPEG, 2048, 12, 1 },
		{ "k23_4096x7.jpg", image_format::cJPEG, 4096, 7, 3 },
		{ "k23_4096x6.jpg", image_format::cJPEG, 4096, 6, 3 }, { "k23_4096x5.jpg", image_format::cJPEG, 4096, 5, 3 }, { "k23_1x67.jpg", image_format::cJPEG, 1, 67, 3 }, { "k23_67x1.jpg", image_format::cJPEG, 67, 1, 3 },
		{ "k23_5x7.jpg", image_format::cJPEG, 5, 7, 3 },
		{ "k23_2x2.jpg", image_format::cJPEG, 2, 2, 3 }, { "k23_2x3.jpg", image_format::cJPEG, 2, 3, 3 }, { "k23_3x2.jpg", image_format::cJPEG, 3, 2, 3 },
		{ "k23_6x6.jpg", image_format::cJPEG, 6, 6, 3 }, { "k23_10x14.jpg", image_format::cJPEG, 10, 14, 1 }, { "k23_2x67.jpg", image_format::cJPEG, 2, 67, 3 },
		{ "k23_66x2.jpg", image_format::cJPEG, 66, 2, 3 },
		// jpegli-encoded (cjpegli; gen_image_input.py --jpegli): progressive 4:4:4 by default without a JFIF APP0, baseline 4:2:0, gray, XYB (components
		// 'R','G','B' sampled 2x2/2x2/1x1 + an ICC profile the decoders ignore), a wide strip, a photo. The larger jli_* files (768x512, 2048x2048)
		// are covered by external CLI image tests (too slow here, Debug and sanitizers included); image_torture --fixed has the two 101x147 ones.
		{ "jli_k23_101x147.jpg", image_format::cJPEG, 101, 147, 3 }, { "jli_k23_101x147_420_base.jpg", image_format::cJPEG, 101, 147, 3 },
		{ "jli_k23_101x147_gray.jpg", image_format::cJPEG, 101, 147, 1 }, { "jli_k23_101x147_xyb.jpg", image_format::cJPEG, 101, 147, 3 },
		{ "jli_k23_4096x7_420_base.jpg", image_format::cJPEG, 4096, 7, 3 }, { "jli_bicycle_328x340.jpg", image_format::cJPEG, 328, 340, 3 },
		{ "k23_61x37.png", image_format::cPNG, 61, 37, 3 }, { "k23_61x37_rgba.png", image_format::cPNG, 61, 37, 4 },
		{ "k23_61x37_gray.png", image_format::cPNG, 61, 37, 1 }, { "k23_61x37_la.png", image_format::cPNG, 61, 37, 2 },
		{ "k23_61x37_pal_trns.png", image_format::cPNG, 61, 37, -1 }, { "k23_61x37_16.png", image_format::cPNG, 61, 37, 1 },
		{ "k23_32x32_rgba.png", image_format::cPNG, 32, 32, 4 },
		{ "k23_1x1_rgba.png", image_format::cPNG, 1, 1, 4 }, { "k23_1x8_rgba.png", image_format::cPNG, 1, 8, 4 }, { "k23_8x1_rgba.png", image_format::cPNG, 8, 1, 4 },
		{ "k23_2x2_rgba.png", image_format::cPNG, 2, 2, 4 }, { "k23_4x4_rgba.png", image_format::cPNG, 4, 4, 4 }, { "k23_8x4_rgba.png", image_format::cPNG, 8, 4, 4 },
		{ "k23_4x8_rgba.png", image_format::cPNG, 4, 8, 4 }, { "k23_16x2_rgba.png", image_format::cPNG, 16, 2, 4 }, { "k23_5x3_rgba.png", image_format::cPNG, 5, 3, 4 },
		{ "k23_64x48_lossy.webp", image_format::cWebP, 64, 48, 3 }, { "k23_64x48_lossy_alpha.webp", image_format::cWebP, 64, 48, 4 },
		{ "k23_64x48_lossless.webp", image_format::cWebP, 64, 48, -1 }, { "k23_64x48_lossless_alpha.webp", image_format::cWebP, 64, 48, 4 },
		{ "k23_512x256_alpha.webp", image_format::cWebP, 512, 256, 4 },
		{ "apng_8x8_subframe.png", image_format::cPNG, 8, 8, 3 },	// first frame 4x4 at (2,2): the rest is the background Wuffs reports (8-bit RGB: opaque black)
		// JPEG XL (BASISD_SUPPORT_IMAGE_DECODER_LIBJXL; gen_image_input.py --jxl): lossless files equal their PNG/WebP source's Wuffs decode exactly,
		// lossy ones (XYB) are decoded to sRGB by libjxl. Orientation 2-8: k23_61x37_rgba.png with an EXIF orientation (5-8: 37x61), see image/jxl.
		{ "k23_61x37_ll.jxl", image_format::cJXL, 61, 37, 3, "k23_61x37.png" }, { "k23_61x37_rgba_ll.jxl", image_format::cJXL, 61, 37, 4, "k23_61x37_rgba.png" },
		{ "k23_61x37_gray_ll.jxl", image_format::cJXL, 61, 37, 1, "k23_61x37_gray.png" }, { "k23_61x37_la_ll.jxl", image_format::cJXL, 61, 37, 2, "k23_61x37_la.png" },
		{ "k23_61x37_16_ll.jxl", image_format::cJXL, 61, 37, 1, "k23_61x37_16.png" }, { "k23_61x37_lin_ll.jxl", image_format::cJXL, 61, 37, 3, "k23_61x37.png", true },
		{ "k23_61x37_container_ll.jxl", image_format::cJXL, 61, 37, 3, "k23_61x37.png" }, { "k23_64x48_p3_ll.jxl", image_format::cJXL, 64, 48, 3, "k23_64x48_lossless.webp" },
		{ "k23_1x1_ll.jxl", image_format::cJXL, 1, 1, 4, "k23_1x1_rgba.png" }, { "k23_13x7_ll.jxl", image_format::cJXL, 13, 7, 3, "k23_13x7.png" },
		{ "k23_255x3_ll.jxl", image_format::cJXL, 255, 3, 3, "k23_255x3.png" }, { "k23_64x48_la_ll.jxl", image_format::cJXL, 64, 48, 2, "k23_64x48_la.png" },
		{ "k23_64x48_la_d1.jxl", image_format::cJXL, 64, 48, 2 },
		{ "k23_64x48_d1.jxl", image_format::cJXL, 64, 48, 3 }, { "k23_64x48_gray_d1.jxl", image_format::cJXL, 64, 48, 1 },
		{ "k23_64x48_alpha_d1.jxl", image_format::cJXL, 64, 48, 4 }, { "k23_64x48_premul.jxl", image_format::cJXL, 64, 48, 4 },
		{ "k23_64x48_prog.jxl", image_format::cJXL, 64, 48, 3 }, { "k23_64x48_p3_d1.jxl", image_format::cJXL, 64, 48, 3 },
		{ "k23_64x48_jpeg.jxl", image_format::cJXL, 64, 48, 3 }, { "k23_256x256_d1.jxl", image_format::cJXL, 256, 256, 3 },
		{ "k23_32x32_anim.jxl", image_format::cJXL, 32, 32, 3 },
		{ "k23_61x37_o2.jxl", image_format::cJXL, 61, 37, 4 }, { "k23_61x37_o3.jxl", image_format::cJXL, 61, 37, 4 }, { "k23_61x37_o4.jxl", image_format::cJXL, 61, 37, 4 },
		{ "k23_61x37_o5.jxl", image_format::cJXL, 37, 61, 4 }, { "k23_61x37_o6.jxl", image_format::cJXL, 37, 61, 4 }, { "k23_61x37_o7.jxl", image_format::cJXL, 37, 61, 4 },
		{ "k23_61x37_o8.jxl", image_format::cJXL, 37, 61, 4 } };

	struct loaded
	{
		const src_file* m_pFile = nullptr;
		jpeg_decoder m_dec = jpeg_decoder::cAuto;	// the decoder requested (never cAuto)
		std::string m_id;							// "<file>@<decoder>"
		bytes m_data;
		image_info m_info;
		bytes m_rgba;								// the RGBA32 output, default layout: the reference raster
		bool m_ok = false;							// get_image_info(), init() and the RGBA32 transcode succeeded
		uint32_t w() const { return m_info.m_width; }
		uint32_t h() const { return m_info.m_height; }
		uint32_t nbx() const { return (w() + 3) / 4; }
		uint32_t nby() const { return (h() + 3) / 4; }
		bool alpha() const { return m_info.m_has_alpha; }
		const uint8_t* px(uint32_t x, uint32_t y) const { return &m_rgba[((size_t)y * w() + x) * 4]; }
	};

	static std::string g_dir;
	static std::vector<std::unique_ptr<loaded>> g_loaded;

	static bool read_input(const char* pName, bytes& data)
	{
		return basisu::read_file_to_vec((g_dir + "/" + pName).c_str(), data);
	}

	static const loaded* find_loaded(const char* pName, jpeg_decoder dec)
	{
		for (const auto& l : g_loaded)
			if ((!strcmp(l->m_pFile->m_pName, pName)) && (l->m_dec == dec))
				return l.get();
		return nullptr;
	}

	// ---- One transcode into a guarded buffer (fails the case if the guard bytes were written).
	struct out_spec
	{
		tf m_fmt = tf::cTFRGBA32;
		uint32_t m_flags = 0, m_pitch = 0, m_rows = 0, m_units = 0;	// m_units 0: out_units() (the default size, incl. PVRTC1's 2x2 block minimum)
		int m_sw[4] = { cImageSwizzleDefault, cImageSwizzleDefault, cImageSwizzleDefault, cImageSwizzleDefault };	// swizzle_r, _g, _b, _a
		libjpeg_decode_method m_method = libjpeg_decode_method::cAuto;
		bool m_y_flip = false;
		void set_sw(int r, int g, int b, int a) { m_sw[0] = r; m_sw[1] = g; m_sw[2] = b; m_sw[3] = a; }
	};

	// The swizzle, resolved by the test itself (independent of the library): -1 -> the slot's own channel; 0-3 channels, 4/5 the constants 0/255.
	static void resolve_sw(const out_spec& s, int e[4])
	{
		for (uint32_t i = 0; i < 4; i++)
			e[i] = (s.m_sw[i] >= 0) ? s.m_sw[i] : (int)i;
	}

	// Does the swizzled image have alpha (the documented rule, spelled out here independently): A from A -> the file's alpha; the constant 255 ->
	// no; anything else (a color channel, the constant 0) -> yes.
	static bool ref_swizzled_has_alpha(const int e[4], bool file_alpha)
	{
		return (e[3] == 3) ? file_alpha : (e[3] != 5);
	}

	static uint32_t units_of(const loaded& in, const out_spec& s) { return s.m_units ? s.m_units : out_units(s.m_fmt, in.w(), in.h()); }

	static bool do_xc(const image_transcoder& t, const loaded& in, const out_spec& s, uint8_t fill, bytes& out, bool* pUntouched = nullptr)
	{
		const uint32_t units = units_of(in, s);
		guarded g;
		g.init((size_t)units * unit_bytes(s.m_fmt), fill);
		const bool ok = t.transcode_image_level(g.data(), units, s.m_fmt, s.m_flags, s.m_pitch, s.m_rows, s.m_sw[0], s.m_sw[1], s.m_sw[2], s.m_sw[3], s.m_method, s.m_y_flip);
		if (!g.guard_ok())
			case_fail("%s: wrote past the end of its %u unit output buffer", fmt_name(s.m_fmt), units);
		if (pUntouched)
			*pUntouched = g.untouched();
		out = g.payload();
		return ok;
	}

	static bool do_xc(const loaded& in, const out_spec& s, uint8_t fill, bytes& out, bool* pUntouched = nullptr)
	{
		image_transcoder t;
		if (!t.init(in.m_data.data(), in.m_data.size_u32(), in.m_pFile->m_fmt, in.m_dec))
		{
			case_fail("init() failed");
			return false;
		}
		return do_xc(t, in, s, fill, out, pUntouched);
	}

	// ---- The test-side reference, from the RGBA32 raster.
	static uint32_t q8(uint32_t v, uint32_t m) { return (v * m * 2 + 255) / 510; }	// round(v * m / 255)

	// PVRTC1's block order (Morton, Y in the low bit, the rest of the larger dimension's bits on top). width/height in blocks, powers of 2.
	static uint32_t pvrtc1_index(uint32_t width, uint32_t height, uint32_t x, uint32_t y)
	{
		const uint32_t min_d = basisu::minimum(width, height);
		uint32_t idx = 0, bits = 0;
		for (uint32_t b = 1; b < min_d; b <<= 1, bits++)
		{
			if (y & b) idx |= 1u << (2 * bits);
			if (x & b) idx |= 2u << (2 * bits);
		}
		const uint32_t rest = (height < width) ? (x >> bits) : (y >> bits);
		return idx | (rest << (2 * bits));
	}

	// An independent oracle: the RGBA32 raster is swizzled first with a plain loop into V (V[i] = rgba[e[i]], 4/5 the constants 0/255), then the
	// pre-swizzle reference code runs on V with the default packing only (alpha-to-opaque 3,3,3,3 / encode_pvrtc1(from_alpha)).
	// y_flip: V is flipped with a plain loop into a new image first (row y = row h - 1 - y), so the padding then repeats ITS last row (= the original
	// row 0) and a clipped dest gets the flipped image's first rows.
	static bool ref_xc(const loaded& in, const out_spec& s, uint8_t fill, bytes& out)
	{
		const uint32_t w = in.w(), h = in.h(), nbx = in.nbx(), nby = in.nby();
		const uint32_t units = units_of(in, s);
		const uint32_t bpu = unit_bytes(s.m_fmt);
		guarded g;
		g.init((size_t)units * bpu, fill);
		int e[4];
		resolve_sw(s, e);
		bytes v((size_t)w * h * 4);
		for (size_t i = 0; i < (size_t)w * h; i++)
		{
			const uint8_t src[6] = { in.m_rgba[i * 4 + 0], in.m_rgba[i * 4 + 1], in.m_rgba[i * 4 + 2], in.m_rgba[i * 4 + 3], 0, 255 };
			for (uint32_t c = 0; c < 4; c++)
				v[i * 4 + c] = src[e[c]];
		}
		if (s.m_y_flip)
		{
			bytes f((size_t)w * h * 4);
			for (uint32_t y = 0; y < h; y++)
				for (uint32_t i = 0; i < w * 4; i++)
					f[(size_t)y * w * 4 + i] = v[(size_t)(h - 1 - y) * w * 4 + i];
			v = f;
		}
		auto vpx = [&](uint32_t x, uint32_t y) { return &v[((size_t)y * w + x) * 4]; };
		const bool from_alpha = ref_swizzled_has_alpha(e, in.alpha()) && ((s.m_flags & cDecodeFlagsTranscodeAlphaDataToOpaqueFormats) != 0);
		bool ok = true;

		if (is_unc(s.m_fmt))
		{
			// Rows: min(image, dest). Columns: the 4x4 blocks that start inside the dest's pitch, clipped to it (edge-replicated past the image's width).
			const uint32_t pitch = s.m_pitch ? s.m_pitch : w;
			const uint32_t rows = basisu::minimum(h, s.m_rows ? s.m_rows : h);
			const uint32_t cols = basisu::minimum(pitch, nbx * 4);
			for (uint32_t y = 0; y < rows; y++)
				for (uint32_t x = 0; x < cols; x++)
				{
					const uint8_t* c = vpx(basisu::minimum(x, w - 1), y);
					uint8_t* d = g.data() + ((size_t)y * pitch + x) * bpu;
					uint32_t packed = 0;
					switch (s.m_fmt)
					{
					case tf::cTFRGBA32: memcpy(d, c, 4); continue;
					case tf::cTFRGB565: packed = (q8(c[0], 31) << 11) | (q8(c[1], 63) << 5) | q8(c[2], 31); break;
					case tf::cTFBGR565: packed = (q8(c[2], 31) << 11) | (q8(c[1], 63) << 5) | q8(c[0], 31); break;
					default: packed = (q8(c[0], 15) << 12) | (q8(c[1], 15) << 8) | (q8(c[2], 15) << 4) | q8(c[3], 15); break;
					}
					d[0] = (uint8_t)packed;
					d[1] = (uint8_t)(packed >> 8);
				}
		}
		else if (is_pvrtc1(s.m_fmt))
		{
			basisu::vector2D<color32> img(nbx * 4, nby * 4);
			for (uint32_t y = 0; y < nby * 4; y++)
				for (uint32_t x = 0; x < nbx * 4; x++)
				{
					const uint8_t* c = vpx(basisu::minimum(x, w - 1), basisu::minimum(y, h - 1));
					img(x, y).set(c[0], c[1], c[2], c[3]);
				}
			encode_pvrtc1((s.m_fmt == tf::cTFPVRTC1_4_RGB) ? block_format::cPVRTC1_4_RGB : block_format::cPVRTC1_4_RGBA, g.data(), img, nbx, nby, from_alpha);

			// Below 2x2 blocks, with a buffer that holds the 2x2 minimum: block (x, y) of the larger grid is block (x % nbx, y % nby).
			uint32_t written = nbx * nby;
			const uint32_t px_ = basisu::maximum<uint32_t>(nbx, 2), py_ = basisu::maximum<uint32_t>(nby, 2);
			if (((nbx < 2) || (nby < 2)) && (units >= px_ * py_))
			{
				bytes src((size_t)nbx * nby * 8);
				memcpy(src.data(), g.data(), src.size());
				for (uint32_t y = 0; y < py_; y++)
					for (uint32_t x = 0; x < px_; x++)
						memcpy(g.data() + (size_t)pvrtc1_index(px_, py_, x, y) * 8, &src[(size_t)pvrtc1_index(nbx, nby, x % nbx, y % nby) * 8], 8);
				written = px_ * py_;
			}
			if (units > written)
				memset(g.data() + (size_t)written * 8, 0, (size_t)(units - written) * 8);
		}
		else
		{
			rt_encode_params p;
			p.set_high_quality((s.m_flags & cDecodeFlagsHighQuality) != 0);
			p.m_full_etc2 = (s.m_flags & cDecodeFlagsNoFullETC2Encoder) == 0;
			p.m_bc7_exact_opaque_alpha = (s.m_flags & cDecodeFlagsBC7ExactOpaqueAlpha) != 0;
			// BC4/R11 store out[0] = V.r and BC5/RG11 store out[0], out[1] = V.r, V.g with the identity swizzle.
			if (from_alpha && ((s.m_fmt == tf::cTFETC1_RGB) || (s.m_fmt == tf::cTFETC2_RGB)))
				p.m_swizzle[0] = p.m_swizzle[1] = p.m_swizzle[2] = p.m_swizzle[3] = 3;
			const tf rf = (s.m_fmt == tf::cTFBC7_ALT) ? tf::cTFBC7_RGBA : s.m_fmt;
			ok = basisu_rt_encode_image(v.data(), w, h, 4, 0, g.data(), units, rf, p, s.m_pitch);
		}
		out = g.payload();
		return ok;
	}

	// The build has api_test's libjpeg test constants (CMakeLists.txt, basisu_api_test.vcxproj): the literal expectations apply.
	static const bool g_stream_test_constants = ((BASISU_IMAGE_TRANSCODER_STREAM_MIN_BLOCKS_PER_STEP) == 80) && ((BASISU_IMAGE_TRANSCODER_STREAM_STEPS_PER_THREAD) == 2) &&
		((BASISU_IMAGE_TRANSCODER_MAX_STREAM_BYTES) == 65536) && ((BASISU_IMAGE_TRANSCODER_MAX_GROUP_BYTES) == 4096);

	static const libjpeg_decode_method g_methods[] = { libjpeg_decode_method::cAuto, libjpeg_decode_method::cStreaming, libjpeg_decode_method::cGroups };

	static const char* method_name(libjpeg_decode_method m)
	{
		switch (m)
		{
		case libjpeg_decode_method::cAuto: return "auto";
		case libjpeg_decode_method::cStreaming: return "streaming";
		case libjpeg_decode_method::cGroups: return "groups";
		default: break;
		}
		return "invalid";
	}

	static size_t first_diff(const bytes& a, const bytes& b)
	{
		const size_t n = basisu::minimum(a.size(), b.size());
		for (size_t i = 0; i < n; i++)
			if (a[i] != b[i])
				return i;
		return n;
	}

	// The transcode of s with every libjpeg_decode_method (s.m_method is ignored) equals the reference (all prefilled with fill). Returns false (and fails
	// the case) if not. *pOut: the cAuto output.
	static bool expect_ref(const loaded& in, const out_spec& s0, const char* pWhat, uint8_t fill = 0xCD, bytes* pOut = nullptr)
	{
		bytes ref;
		if (!ref_xc(in, s0, fill, ref))
		{
			case_fail("%s %s: the reference encode failed", pWhat, fmt_name(s0.m_fmt));
			return false;
		}
		bool all_ok = true;
		for (libjpeg_decode_method m : g_methods)
		{
			out_spec s = s0;
			s.m_method = m;
			bytes out;
			if (!do_xc(in, s, fill, out))
			{
				case_fail("%s %s (flags 0x%X, pitch %u, rows %u, units %u, swizzle %i,%i,%i,%i, method %s, y_flip %u): transcode_image_level() failed", pWhat, fmt_name(s.m_fmt), s.m_flags, s.m_pitch, s.m_rows,
					units_of(in, s), s.m_sw[0], s.m_sw[1], s.m_sw[2], s.m_sw[3], method_name(m), (unsigned)s.m_y_flip);
				all_ok = false;
				continue;
			}
			if (!same(out, ref))
			{
				case_fail("%s %s (flags 0x%X, pitch %u, rows %u, units %u, swizzle %i,%i,%i,%i, method %s, y_flip %u): differs from the reference at byte %u of %u", pWhat, fmt_name(s.m_fmt), s.m_flags,
					s.m_pitch, s.m_rows, units_of(in, s), s.m_sw[0], s.m_sw[1], s.m_sw[2], s.m_sw[3], method_name(m), (unsigned)s.m_y_flip, (uint32_t)first_diff(out, ref), (uint32_t)out.size());
				all_ok = false;
				continue;
			}
			if ((pOut) && (m == libjpeg_decode_method::cAuto))
				*pOut = out;
		}
		return all_ok;
	}

	// ---- Loading
	static void load_inputs()
	{
		g_loaded.clear();
		g_dir = test_files_dir();
		if (!g_dir.size())
		{
			if (!g_opts.m_list)
				setup_fail("test_files/ not found (image group inputs)");
			return;
		}
		g_dir += "/image_input";

		for (const src_file& f : g_files)
		{
			std::vector<jpeg_decoder> decs;
			if (f.m_fmt == image_format::cJPEG)
			{
				if (is_image_input_supported(f.m_fmt, jpeg_decoder::cWuffs))
					decs.push_back(jpeg_decoder::cWuffs);
				if (is_image_input_supported(f.m_fmt, jpeg_decoder::cLibJPEG))
					decs.push_back(jpeg_decoder::cLibJPEG);
			}
			else if (is_image_input_supported(f.m_fmt))
				decs.push_back((f.m_fmt == image_format::cJXL) ? jpeg_decoder::cLibJXL : jpeg_decoder::cWuffs);

			for (jpeg_decoder dec : decs)
			{
				std::unique_ptr<loaded> l(new loaded);
				l->m_pFile = &f;
				l->m_dec = dec;
				l->m_id = std::string(f.m_pName) + "@" + dec_name(dec);
				if (!read_input(f.m_pName, l->m_data))
				{
					if (!g_opts.m_list)
						setup_fail("can't read test_files/image_input/%s", f.m_pName);
					continue;
				}
				if (get_image_info(l->m_data.data(), l->m_data.size_u32(), f.m_fmt, l->m_info, dec))
				{
					image_transcoder t;
					if (t.init(l->m_data.data(), l->m_data.size_u32(), f.m_fmt, dec))
					{
						const uint32_t n = l->m_info.m_width * l->m_info.m_height;
						l->m_rgba.resize((size_t)n * 4);
						l->m_ok = t.transcode_image_level(l->m_rgba.data(), n, tf::cTFRGBA32);
					}
				}
				g_loaded.push_back(std::move(l));
			}
		}
	}

	// ---- image/info/<input>
	static void check_info()
	{
		for (const auto& lp : g_loaded)
		{
			const loaded& in = *lp;
			const src_file& f = *in.m_pFile;
			if (!case_begin("image/info/%s", in.m_id.c_str()))
				continue;

			image_info info;
			info.m_width = 12345;
			const bool ok = get_image_info(in.m_data.data(), in.m_data.size_u32(), f.m_fmt, info, in.m_dec);
			vlog("  %s: %ux%u comps %u alpha %u decoder %s\n", in.m_id.c_str(), info.m_width, info.m_height, info.m_num_comps, info.m_has_alpha, dec_name(info.m_decoder));
			if (!ok)
				case_fail("get_image_info() failed");
			else
			{
				if ((info.m_format != f.m_fmt) || (info.m_decoder != in.m_dec) || (info.m_width != f.m_w) || (info.m_height != f.m_h) || (info.m_is_srgb == f.m_linear) || (info.m_is_hdr))
					case_fail("get_image_info(): format %u decoder %s %ux%u srgb %u hdr %u, expected format %u decoder %s %ux%u srgb %u hdr 0", (uint32_t)info.m_format, dec_name(info.m_decoder),
						info.m_width, info.m_height, info.m_is_srgb, info.m_is_hdr, (uint32_t)f.m_fmt, dec_name(in.m_dec), f.m_w, f.m_h, (uint32_t)!f.m_linear);
				if ((f.m_comps >= 0) && (info.m_num_comps != (uint32_t)f.m_comps))
					case_fail("get_image_info(): %u components, expected %i", info.m_num_comps, f.m_comps);
				// Only a premultiplied JPEG XL file reports premultiplied alpha (Wuffs formats are straight by definition).
				if (info.m_alpha_premultiplied != (strstr(f.m_pName, "_premul") != nullptr))
					case_fail("get_image_info(): m_alpha_premultiplied %u", info.m_alpha_premultiplied);
				if ((info.m_num_comps < 1) || (info.m_num_comps > 4) || (info.m_has_alpha != ((info.m_num_comps == 2) || (info.m_num_comps == 4))))
					case_fail("get_image_info(): %u components with has_alpha %u", info.m_num_comps, info.m_has_alpha);
			}

			// cAuto: libjpeg if compiled in (JPEG), else Wuffs; the same image.
			image_info ai;
			if (!get_image_info(in.m_data.data(), in.m_data.size_u32(), f.m_fmt, ai))
				case_fail("get_image_info(cAuto) failed");
			else
			{
				const jpeg_decoder expect = (f.m_fmt == image_format::cJXL) ? jpeg_decoder::cLibJXL :
					(((f.m_fmt == image_format::cJPEG) && is_image_input_supported(f.m_fmt, jpeg_decoder::cLibJPEG)) ? jpeg_decoder::cLibJPEG : jpeg_decoder::cWuffs);
				if ((ai.m_decoder != expect) || (ai.m_width != info.m_width) || (ai.m_height != info.m_height) || (ai.m_num_comps != info.m_num_comps))
					case_fail("get_image_info(cAuto): decoder %s %ux%u comps %u", dec_name(ai.m_decoder), ai.m_width, ai.m_height, ai.m_num_comps);
			}

			image_transcoder t;
			if ((t.is_valid()) || (t.get_width()) || (t.start_transcoding()))
				case_fail("a new image_transcoder is valid");
			if (!t.init(in.m_data.data(), in.m_data.size_u32(), f.m_fmt, in.m_dec))
				case_fail("init() failed");
			else
			{
				const image_info& ti = t.get_info();
				if ((!t.is_valid()) || (!t.start_transcoding()) || (t.get_width() != info.m_width) || (t.get_height() != info.m_height) || (t.get_levels() != 1) ||
					(t.get_has_alpha() != (uint32_t)info.m_has_alpha) || (t.is_srgb() != info.m_is_srgb) || (ti.m_num_comps != info.m_num_comps) || (ti.m_decoder != info.m_decoder) || (ti.m_format != info.m_format) ||
					(ti.m_is_hdr != info.m_is_hdr))
					case_fail("init(): the transcoder's info differs from get_image_info()'s");
			}

			if (!in.m_ok)
				case_fail("the RGBA32 transcode failed");
			else
			{
				// The decoder's pixels.
				bool gray_ok = true, opaque_ok = true;
				for (uint32_t i = 0; i < in.w() * in.h(); i++)
				{
					const uint8_t* c = &in.m_rgba[(size_t)i * 4];
					if ((info.m_num_comps <= 2) && ((c[0] != c[1]) || (c[0] != c[2])))
						gray_ok = false;
					if ((!info.m_has_alpha) && (c[3] != 255))
						opaque_ok = false;
				}
				if (!gray_ok)
					case_fail("a gray image's RGBA32 output has R != G or R != B");
				if (!opaque_ok)
					case_fail("an image without alpha has RGBA32 alpha != 255");

				basisu::image dimg;
				bool dok = false;
				// JPEG XL: the lossless files' source (m_pRef, decoded by the encoder's Wuffs loader); the others are checked in image/jxl.
				bytes ref_data;
				if ((f.m_fmt == image_format::cJXL) && ((!f.m_pRef) || (!read_input(f.m_pRef, ref_data))))
				{
					if (f.m_pRef)
						case_fail("can't read %s", f.m_pRef);
					case_end();
					continue;
				}
				const char* pExt = (f.m_fmt == image_format::cJXL) ? strrchr(f.m_pRef, '.') : "";
				switch (f.m_fmt)
				{
				case image_format::cJPEG: dok = basisu::load_jpg(in.m_data.data(), in.m_data.size(), dimg); break;
				case image_format::cPNG: dok = basisu::load_png(in.m_data.data(), in.m_data.size(), dimg); break;
				case image_format::cJXL: dok = (pExt && !strcmp(pExt, ".webp")) ? basisu::load_webp(ref_data.data(), ref_data.size(), dimg) : basisu::load_png(ref_data.data(), ref_data.size(), dimg); break;
				default: dok = basisu::load_webp(in.m_data.data(), in.m_data.size(), dimg); break;
				}
				if ((!dok) || (dimg.get_width() != in.w()) || (dimg.get_height() != in.h()))
					case_fail("the encoder's Wuffs loader failed on this file");
				else
				{
					uint32_t diffs = 0, max_diff = 0;
					uint64_t sum = 0;
					for (uint32_t y = 0; y < in.h(); y++)
						for (uint32_t x = 0; x < in.w(); x++)
							for (uint32_t c = 0; c < 4; c++)
							{
								const uint32_t d = (uint32_t)basisu::iabs((int)dimg(x, y)[c] - (int)in.px(x, y)[c]);
								diffs += d ? 1 : 0;
								sum += d;
								max_diff = basisu::maximum(max_diff, d);
							}
					if ((in.m_dec == jpeg_decoder::cWuffs) || (in.m_dec == jpeg_decoder::cLibJXL))
					{
						if (diffs)
							case_fail("the RGBA32 output differs from the Wuffs decode%s in %u channel values (max %u)", (in.m_dec == jpeg_decoder::cLibJXL) ? " of its lossless source" : "", diffs, max_diff);
					}
					else
					{
						// The decoders may differ slightly (both are correct); a large mean difference means an adapter bug (rows, pitch, channel order).
						const double mean = (double)sum / ((double)in.w() * in.h() * 4);
						vlog("  libjpeg vs Wuffs: %u channel values differ, max %u, mean %.3f\n", diffs, max_diff, mean);
						if (mean >= 3.0)
							case_fail("libjpeg's RGBA32 output differs from the Wuffs decode by a mean of %.3f per channel (>= 3: an adapter bug?)", mean);
					}
				}
			}
			case_end();
		}
	}

	// ---- image/reject/<rule>
	static bool info_is_clear(const image_info& i)
	{
		return (i.m_format == image_format::cInvalid) && (i.m_decoder == jpeg_decoder::cAuto) && (!i.m_width) && (!i.m_height) && (!i.m_num_comps) && (!i.m_has_alpha) && (!i.m_is_srgb) && (!i.m_is_hdr);
	}

	static const jpeg_decoder g_all_decs[] = { jpeg_decoder::cAuto, jpeg_decoder::cWuffs, jpeg_decoder::cLibJPEG, jpeg_decoder::cLibJXL };
	static const image_format g_all_fmts[] = { image_format::cJPEG, image_format::cPNG, image_format::cWebP, image_format::cJXL, image_format::cQOI, image_format::cTGA,
		image_format::cBMP, image_format::cGIF };

	static bool run_chain(const image_transcoder& t, const image_mip_params& p, uint8_t fill, std::vector<bytes>& outs);

	// get_image_info() and init() must both reject the data (info cleared, the transcoder invalid).
	static void expect_reject(const void* pData, uint32_t size, image_format fmt, jpeg_decoder dec, const char* pWhat)
	{
		image_info info;
		info.m_width = 77;
		info.m_format = image_format::cPNG;
		info.m_num_comps = 3;
		if (get_image_info(pData, size, fmt, info, dec))
			case_fail("%s (format %u, decoder %s): get_image_info() accepted it", pWhat, (uint32_t)fmt, dec_name(dec));
		else if (!info_is_clear(info))
			case_fail("%s (format %u, decoder %s): get_image_info() failed without clearing the info", pWhat, (uint32_t)fmt, dec_name(dec));
		image_transcoder t;
		if ((t.init(pData, size, fmt, dec)) || (t.is_valid()) || (t.get_width()) || (t.start_transcoding()))
			case_fail("%s (format %u, decoder %s): init() accepted it", pWhat, (uint32_t)fmt, dec_name(dec));
	}

	static void check_reject()
	{
		const bool wuffs = is_image_input_supported(image_format::cJPEG, jpeg_decoder::cWuffs);
		const bool libjpeg = is_image_input_supported(image_format::cJPEG, jpeg_decoder::cLibJPEG);

		// m_hdr: QOI and TGA only, the header's size (image/reject/truncated_header cuts only prefixes shorter than it; 0 = every prefix).
		struct one { const char* m_pName; image_format m_fmt; uint32_t m_hdr; };
		static const one s_samples[] = { { "k23_64x48.jpg", image_format::cJPEG, 0 }, { "k23_61x37_rgba.png", image_format::cPNG, 0 }, { "k23_64x48_lossy_alpha.webp", image_format::cWebP, 0 },
			{ "k23_64x48_lossless.webp", image_format::cWebP, 0 }, { "k23_64x48_alpha_d1.jxl", image_format::cJXL, 0 }, { "k23_61x37_container_ll.jxl", image_format::cJXL, 0 },
			{ "k23_61x37_rgba.qoi", image_format::cQOI, 14 }, { "k23_61x37_rgba.tga", image_format::cTGA, 18 }, { "k23_61x37_rgba.bmp", image_format::cBMP, 0 },
			{ "k23_61x37_pal_trns.gif", image_format::cGIF, 0 } };

		if (case_begin("image/reject/wrong_format"))
		{
			for (const one& s : s_samples)
			{
				bytes d;
				if (!read_input(s.m_pName, d))
				{
					case_fail("can't read %s", s.m_pName);
					continue;
				}
				for (image_format fmt : g_all_fmts)
					if (fmt != s.m_fmt)
						for (jpeg_decoder dec : g_all_decs)
							expect_reject(d.data(), d.size_u32(), fmt, dec, s.m_pName);
			}
			case_end();
		}

		if (case_begin("image/reject/invalid_format"))
		{
			bytes d;
			if (!read_input("k23_61x37.png", d))
				case_fail("can't read k23_61x37.png");
			else
				for (image_format fmt : { image_format::cInvalid, (image_format)77 })
					for (jpeg_decoder dec : g_all_decs)
						expect_reject(d.data(), d.size_u32(), fmt, dec, "k23_61x37.png");
			for (jpeg_decoder dec : g_all_decs)
				if ((is_image_input_supported(image_format::cInvalid, dec)) || (is_image_input_supported((image_format)77, dec)))
					case_fail("is_image_input_supported() accepts an invalid format");
			case_end();
		}

		if (case_begin("image/reject/no_data"))
		{
			bytes d;
			if (!read_input("k23_64x48.jpg", d))
				case_fail("can't read k23_64x48.jpg");
			else
				for (image_format fmt : g_all_fmts)
					for (jpeg_decoder dec : g_all_decs)
					{
						expect_reject(nullptr, 100, fmt, dec, "null data");
						expect_reject(d.data(), 0, fmt, dec, "0 bytes");
					}
			case_end();
		}

		if (case_begin("image/reject/truncated_header"))
		{
			for (const one& s : s_samples)
			{
				bytes d;
				if (!read_input(s.m_pName, d))
				{
					case_fail("can't read %s", s.m_pName);
					continue;
				}
				for (uint32_t n : { 1u, 2u, 8u, 12u, 16u, 20u })
				{
					// A bare JPEG XL codestream's whole header (basic info + color encoding) can fit in 8 bytes: only its 2-byte signature is cut here
					// (image/jxl/reject/prefixes tries every prefix). The container file's first 20 bytes hold no codestream.
					if ((s.m_fmt == image_format::cJXL) && (!strcmp(s.m_pName, "k23_64x48_alpha_d1.jxl")) && (n > 2))
						continue;
					if ((s.m_hdr) && (n >= s.m_hdr))
						continue;
					for (jpeg_decoder dec : g_all_decs)
						expect_reject(d.data(), n, s.m_fmt, dec, (std::string(s.m_pName) + " first " + std::to_string(n) + " bytes").c_str());
				}
			}
			case_end();
		}

		if (case_begin("image/reject/garbage"))
		{
			bytes d(4096);
			uint32_t s = 12345;
			for (uint8_t& b : d)
			{
				s = s * 1664525u + 1013904223u;
				b = (uint8_t)(s >> 24);
			}
			for (image_format fmt : g_all_fmts)
				for (jpeg_decoder dec : g_all_decs)
					expect_reject(d.data(), d.size_u32(), fmt, dec, "random bytes");
			case_end();
		}

		if (case_begin("image/reject/dimension_cap"))
		{
			struct cap { const char* m_pExt; image_format m_fmt; };
			static const cap s_caps[] = { { "png", image_format::cPNG }, { "qoi", image_format::cQOI }, { "tga", image_format::cTGA }, { "bmp", image_format::cBMP }, { "gif", image_format::cGIF } };
			for (const cap& c : s_caps)
			{
				bytes big, ok;
				const std::string nb = std::string("cap_16385x1.") + c.m_pExt, no = std::string("cap_16384x1.") + c.m_pExt;
				if ((!read_input(nb.c_str(), big)) || (!read_input(no.c_str(), ok)))
					case_fail("can't read cap_*.%s", c.m_pExt);
				else if (wuffs)
				{
					expect_reject(big.data(), big.size_u32(), c.m_fmt, jpeg_decoder::cAuto, nb.c_str());
					image_info info;
					if ((!get_image_info(ok.data(), ok.size_u32(), c.m_fmt, info)) || (info.m_width != BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION) || (info.m_height != 1))
						case_fail("%s (the cap): rejected or misreported", no.c_str());
					// The whole image decodes (gray 128, opaque).
					image_transcoder t;
					std::vector<uint8_t> px((size_t)BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION * 4);
					bool good = t.init(ok.data(), ok.size_u32(), c.m_fmt) && t.transcode_image_level(px.data(), BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION, tf::cTFRGBA32);
					for (size_t i = 0; good && (i < px.size()); i++)
						good = (px[i] == (((i & 3) == 3) ? 255 : 128));
					if (!good)
						case_fail("%s (the cap): the RGBA32 transcode failed or isn't gray 128", no.c_str());
				}
			}
			case_end();
		}

		// A file whose header is intact but whose data is cut short: init() accepts it, the transcode fails (no caller error).
		if (case_begin("image/reject/truncated_data"))
		{
			for (const auto& lp : g_loaded)
			{
				const loaded& in = *lp;
				const char* pName = in.m_pFile->m_pName;
				if ((strcmp(pName, "k23_256x128.jpg")) && (strcmp(pName, "k23_61x37_rgba.png")) && (strcmp(pName, "k23_64x48_lossless_alpha.webp")) &&
					(strcmp(pName, "k23_64x48_lossy.webp")) && (strcmp(pName, "k23_64x48_prog.jpg")) && (strcmp(pName, "k23_256x256_d1.jxl")) && (strcmp(pName, "k23_61x37_rgba_ll.jxl")))
					continue;
				bytes d(in.m_data);
				d.resize(d.size() * 6 / 10);
				image_transcoder t;
				if (!t.init(d.data(), d.size_u32(), in.m_pFile->m_fmt, in.m_dec))
				{
					case_fail("%s cut to 60%%: init() failed (the header is intact)", in.m_id.c_str());
					continue;
				}
				for (tf fmt : { tf::cTFRGBA32, tf::cTFBC7_RGBA })
				{
					bytes out;
					out_spec s;
					s.m_fmt = fmt;
					bool untouched = false;
					if (do_xc(t, in, s, 0xCD, out, &untouched))
						case_fail("%s cut to 60%%: %s succeeded", in.m_id.c_str(), fmt_name(fmt));
					// Wuffs and libjxl decode the whole image before writing: nothing is written. (libjpeg streams: the output is undefined.)
					if ((in.m_dec != jpeg_decoder::cLibJPEG) && (!untouched))
						case_fail("%s cut to 60%%: %s wrote the output before failing", in.m_id.c_str(), fmt_name(fmt));
				}
			}
			case_end();
		}

		if (case_begin("image/reject/cmyk_jpeg"))
		{
			bytes d;
			if (!read_input("k23_64x48_cmyk.jpg", d))
				case_fail("can't read k23_64x48_cmyk.jpg");
			if ((d.size()) && (libjpeg))
				expect_reject(d.data(), d.size_u32(), image_format::cJPEG, jpeg_decoder::cLibJPEG, "CMYK on libjpeg");
			if ((d.size()) && (wuffs))
			{
				// Wuffs' call (not ours): logged only. If it's accepted it must still transcode.
				image_info info;
				const bool ok = get_image_info(d.data(), d.size_u32(), image_format::cJPEG, info, jpeg_decoder::cWuffs);
				vlog("  CMYK JPEG on Wuffs: %s, %ux%u comps %u\n", ok ? "accepted" : "rejected", info.m_width, info.m_height, info.m_num_comps);
				if (ok)
				{
					image_transcoder t;
					std::vector<uint8_t> px((size_t)info.m_width * info.m_height * 4);
					if ((!t.init(d.data(), d.size_u32(), image_format::cJPEG, jpeg_decoder::cWuffs)) ||
						(!t.transcode_image_level(px.data(), info.m_width * info.m_height, tf::cTFRGBA32)))
						case_fail("CMYK JPEG on Wuffs: the header was accepted, the RGBA32 transcode failed");
				}
			}
			case_end();
		}

		// libjpeg's scan cap (256 scans; a many-scan progressive file is a CPU DoS): 257 and 316 scans fail in the decode (the header is fine), with
		// every method, y_flip and the mip chain, output untouched, no caller error; 253 and exactly 256 scans decode.
		// Wuffs has its own, lower cap (32 progressive scans): all four fail cleanly in the decode (ungated from libjpeg).
		if ((libjpeg || wuffs) && (case_begin("image/reject/jpeg_scans")))
		{
			static const struct { const char* m_pName; bool m_ok; } s_scans[] = { { "k23_61x37_scans253.jpg", true }, { "k23_61x37_scans256.jpg", true },
				{ "k23_61x37_scans257.jpg", false }, { "k23_61x37_scans316.jpg", false } };
			for (const auto& sc : s_scans)
			{
				bytes d;
				if (!read_input(sc.m_pName, d))
				{
					case_fail("can't read %s", sc.m_pName);
					continue;
				}
				if (libjpeg)
				{
					image_transcoder t;
					if (!t.init(d.data(), d.size_u32(), image_format::cJPEG, jpeg_decoder::cLibJPEG) || (t.get_width() != 61) || (t.get_height() != 37))
					{
						case_fail("%s: libjpeg init() failed", sc.m_pName);
					}
					else
					{
						for (uint32_t m = 0; m < 4; m++)
						{
							guarded g;
							g.init(61 * 37 * 4, 0x5A);
							const bool flip = (m == 3);
							const bool res = t.transcode_image_level(g.data(), 61 * 37, tf::cTFRGBA32, 0, 0, 0, -1, -1, -1, -1,
								(m == 2) ? libjpeg_decode_method::cGroups : ((m == 1) ? libjpeg_decode_method::cStreaming : libjpeg_decode_method::cAuto), flip);
							if (!g.guard_ok())
								case_fail("%s, method %u: wrote past the output", sc.m_pName, m);
							if (res != sc.m_ok)
								case_fail("%s, method %u: transcode returned %u", sc.m_pName, m, (unsigned)res);
							if ((!sc.m_ok) && (!g.untouched()))
								case_fail("%s, method %u: failed but wrote the output", sc.m_pName, m);
						}
						image_mip_params p;
						std::vector<bytes> outs;
						const bool chain_ok = run_chain(t, p, 0x5A, outs);
						if (chain_ok != sc.m_ok)
							case_fail("%s: the mip chain returned the wrong result", sc.m_pName);
						if (!sc.m_ok)
						{
							bool untouched = true;
							for (const bytes& o : outs)
								for (uint8_t b : o)
									untouched = untouched && (b == 0x5A);
							if (!untouched)
								case_fail("%s: failed mip chain wrote the output", sc.m_pName);
						}
					}
				}
				if (wuffs)
				{
					// Wuffs has its own, lower cap (32 progressive scans, "#jpeg: unsupported scan count"): every file here fails there
					// in the decode, cleanly (no caller error, nothing written).
					image_transcoder w;
					guarded gw;
					gw.init(61 * 37 * 4, 0xA5);
					if (!w.init(d.data(), d.size_u32(), image_format::cJPEG, jpeg_decoder::cWuffs) || (w.get_width() != 61) || (w.get_height() != 37))
						case_fail("%s: Wuffs init() failed (the header is fine)", sc.m_pName);
					else
					{
						const bool wres = w.transcode_image_level(gw.data(), 61 * 37, tf::cTFRGBA32);
						if (!gw.guard_ok())
							case_fail("%s: Wuffs wrote past the output", sc.m_pName);
						if (wres || (!gw.untouched()))
							case_fail("%s: Wuffs decoded it (its cap is 32 scans), or wrote the output", sc.m_pName);
						image_mip_params wp;
						std::vector<bytes> wouts;
						if (run_chain(w, wp, 0xA5, wouts))
							case_fail("%s: Wuffs mip chain decoded it (its cap is 32 scans)", sc.m_pName);
						else
						{
							bool w_untouched = true;
							for (const bytes& o : wouts)
								for (uint8_t b : o)
									w_untouched = w_untouched && (b == 0xA5);
							if (!w_untouched)
								case_fail("%s: Wuffs failed mip chain wrote the output", sc.m_pName);
						}
					}
				}
			}
			case_end();
		}

		// A decoder that isn't compiled in: a quiet false.
		if (case_begin("image/reject/decoder_not_compiled_in"))
		{
			const bool exp_wuffs = BASISD_SUPPORT_IMAGE_DECODER_WUFFS != 0;
			const bool exp_libjpeg = BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG != 0;
			const bool exp_webp = exp_wuffs && (BASISU_SUPPORT_WEBP != 0);
			const bool exp_jxl = BASISD_SUPPORT_IMAGE_DECODER_LIBJXL != 0;
			for (image_format fmt : { image_format::cQOI, image_format::cTGA, image_format::cBMP, image_format::cGIF })
				for (jpeg_decoder dec : g_all_decs)
					if (is_image_input_supported(fmt, dec) != exp_wuffs)
						case_fail("is_image_input_supported(format %u, %s) doesn't match the build (wuffs %u)", (uint32_t)fmt, dec_name(dec), exp_wuffs);
			if ((wuffs != exp_wuffs) || (libjpeg != exp_libjpeg) || (is_image_input_supported(image_format::cPNG) != exp_wuffs) ||
				(is_image_input_supported(image_format::cWebP) != exp_webp) || (is_image_input_supported(image_format::cJPEG) != (exp_wuffs || exp_libjpeg)) ||
				(is_image_input_supported(image_format::cJXL) != exp_jxl) || (is_image_input_supported(image_format::cJPEG, jpeg_decoder::cLibJXL)))
				case_fail("is_image_input_supported() doesn't match the build (wuffs %u libjpeg %u webp %u jxl %u)", exp_wuffs, exp_libjpeg, exp_webp, exp_jxl);
			for (const one& s : s_samples)
			{
				bytes d;
				if (!read_input(s.m_pName, d))
					continue;
				for (jpeg_decoder dec : g_all_decs)
				{
					if (is_image_input_supported(s.m_fmt, dec))
						continue;
					expect_reject(d.data(), d.size_u32(), s.m_fmt, dec, (std::string(s.m_pName) + " (decoder not compiled in)").c_str());
				}
			}
			case_end();
		}
	}

	// ---- image/supported
	static void check_supported_img()
	{
		if (!case_begin("image/supported"))
			return;
		const loaded* pIn = g_loaded.size() ? g_loaded[0].get() : nullptr;
		image_transcoder empty;
		for (uint32_t i = 0; i < (uint32_t)tf::cTFTotalTextureFormats; i++)
		{
			if (empty.is_transcode_format_supported((tf)i))
				case_fail("format %u is supported before init()", i);
			expect_caller_error("basisu_image_transcoder.inl", "is_transcode_format_supported");
		}
		if (pIn)
		{
			image_transcoder t;
			if (!t.init(pIn->m_data.data(), pIn->m_data.size_u32(), pIn->m_pFile->m_fmt, pIn->m_dec))
				case_fail("init() failed");
			for (uint32_t i = 0; i < (uint32_t)tf::cTFTotalTextureFormats; i++)
				if (t.is_transcode_format_supported((tf)i) != in_format_set((tf)i))
					case_fail("is_transcode_format_supported(%s) = %u", fmt_name((tf)i), t.is_transcode_format_supported((tf)i));
			if (t.is_transcode_format_supported((tf)1000))
				case_fail("an out of range format is supported");
			t.clear();
			if (t.is_valid())
				case_fail("clear() left the transcoder valid");
			if (t.is_transcode_format_supported(tf::cTFBC7_RGBA))
				case_fail("clear() left is_transcode_format_supported() true");
			expect_caller_error("basisu_image_transcoder.inl", "is_transcode_format_supported");
		}
		case_end();
	}

	// ---- image/xcode/<input>/<format>
	static const uint32_t g_ignored_flags = cDecodeFlagsPVRTCDecodeToNextPow2 | cDecodeFlagsBC1ForbidThreeColorBlocks | cDecodeFlagsOutputHasAlphaIndices |
		cDecodeFlagsNoDeblockFiltering | cDecodeFlagsForceDeblockFiltering | cDecodeFlagsETC1SHighQualityChromaFiltering | cDecodeFlagsDeprecatedNoETC1SChromaFiltering;

	static void check_xcode()
	{
		static const uint32_t s_flag_sets[] = { 0, cDecodeFlagsHighQuality, cDecodeFlagsNoFullETC2Encoder, cDecodeFlagsBC7ExactOpaqueAlpha,
			cDecodeFlagsHighQuality | cDecodeFlagsNoFullETC2Encoder | cDecodeFlagsBC7ExactOpaqueAlpha, cDecodeFlagsTranscodeAlphaDataToOpaqueFormats,
			cDecodeFlagsTranscodeAlphaDataToOpaqueFormats | cDecodeFlagsHighQuality };

		for (const auto& lp : g_loaded)
		{
			const loaded& in = *lp;
			const bool pow2 = basisu::is_pow2(in.w()) && basisu::is_pow2(in.h());
			for (tf fmt : g_formats)
			{
				if (!case_begin("image/xcode/%s/%s", in.m_id.c_str(), fmt_name(fmt)))
					continue;
				if (!in.m_ok)
				{
					case_fail("the input couldn't be prepared (see image/info/%s)", in.m_id.c_str());
					case_end();
					continue;
				}

				if (is_pvrtc1(fmt) && (!pow2))
				{
					// A quiet false (no caller-error record), nothing written.
					out_spec s;
					s.m_fmt = fmt;
					bytes out;
					bool untouched = false;
					if ((do_xc(in, s, 0xCD, out, &untouched)) || (!untouched))
						case_fail("PVRTC1 at %ux%u (not a power of 2): accepted, or wrote the output", in.w(), in.h());
					case_end();
					continue;
				}

				bytes base;
				for (uint32_t flags : s_flag_sets)
				{
					out_spec s;
					s.m_fmt = fmt;
					s.m_flags = flags;
					bytes out;
					if (!expect_ref(in, s, "flags", 0xCD, &out))
						continue;
					if (!flags)
						base = out;

					// Every byte written: the same transcode into a buffer prefilled differently (each method; all equal out with the first prefill).
					if ((flags == 0) || (flags == cDecodeFlagsHighQuality))
					{
						for (libjpeg_decode_method m : g_methods)
						{
							out_spec s2 = s;
							s2.m_method = m;
							bytes out2;
							do_xc(in, s2, 0x32, out2);
							expect_all_written((std::string(fmt_name(fmt)) + " " + method_name(m)).c_str(), out, out2, out.size());
						}
					}

					if ((flags == cDecodeFlagsTranscodeAlphaDataToOpaqueFormats) && (base.size()))
					{
						const bool applies = in.alpha() && is_alpha_to_opaque_target(fmt);
						if (applies == same(out, base))
							case_fail("cDecodeFlagsTranscodeAlphaDataToOpaqueFormats %s the output (image alpha %u)", applies ? "didn't change" : "changed", in.alpha());
					}

					if (fmt == tf::cTFETC1_RGB)
					{
						const etc1_ctx c = { in.m_id, "image_transcoder", "image", flags, 0, 0, 0 };
						expect_etc1_valid(c, fmt, out.data(), out.size(), in.w(), in.h());
					}
					if ((fmt == tf::cTFBC2_RGBA) || (fmt == tf::cTFBC3_RGBA))
						expect_bc3_four_color(in.m_id.c_str(), fmt, out);
				}

				// Ignored flags, and the job pool opt-in without a global pool (serial): the flags 0 output.
				for (uint32_t flags : { g_ignored_flags, (uint32_t)cDecodeFlagsAllowJobPool })
				{
					out_spec s;
					s.m_fmt = fmt;
					s.m_flags = flags;
					bytes out;
					if ((!do_xc(in, s, 0xCD, out)) || (!same(out, base)))
						case_fail("flags 0x%X (ignored or no global pool): the output differs from flags 0", flags);
				}

				// Reuse: the same transcoder object twice gives the same output.
				{
					image_transcoder t;
					bytes a, b;
					out_spec s;
					s.m_fmt = fmt;
					if ((!t.init(in.m_data.data(), in.m_data.size_u32(), in.m_pFile->m_fmt, in.m_dec)) || (!do_xc(t, in, s, 0xCD, a)) || (!do_xc(t, in, s, 0xCD, b)) ||
						(!same(a, b)) || (!same(a, base)))
						case_fail("two transcodes with one image_transcoder differ");
				}
				case_end();
			}
		}
	}

	// ---- image/swizzle/<input>/<format>, image/swizzle/has_alpha/<input>
	struct sw4 { int v[4]; };
	// Non-involutive cycles first (a swap is its own inverse: applying it twice, or scattering instead of gathering, would go unnoticed), then
	// duplicates, G into A, R,A for BC5, alpha into BC4, and the constants 0 (4) and 255 (5): forced opaque, all transparent, 0 in BC4/BC5 slots.
	static const sw4 g_swizzles[] = { { { 1, 2, 0, 3 } }, { { 2, 0, 1, 3 } }, { { 1, 2, 3, 0 } }, { { 3, 2, 1, 0 } }, { { 1, 1, 1, 1 } }, { { 0, 0, 0, 3 } },
		{ { -1, -1, -1, 1 } }, { { 0, 3, -1, -1 } }, { { 3, -1, -1, -1 } }, { { -1, -1, -1, 5 } }, { { -1, -1, -1, 4 } }, { { 4, -1, -1, -1 } },
		{ { 0, 4, -1, -1 } }, { { 5, 4, 5, 4 } }, { { 2, 0, -1, -1 } } };
	// Identity spellings: all default (the out_spec default), explicit, and mixes.
	static const sw4 g_identities[] = { { { 0, 1, 2, 3 } }, { { -1, 1, -1, 3 } }, { { 0, -1, 2, -1 } } };

	static bool is_swizzle_input(const char* pName)
	{
		static const char* const s_names[] = { "k23_64x48.jpg", "k23_64x48_gray.jpg", "k23_61x37.png", "k23_61x37_rgba.png", "k23_61x37_la.png",
			"k23_61x37_gray.png", "k23_64x48_lossy.webp", "k23_64x48_lossy_alpha.webp", "k23_32x32_rgba.png", "k23_256x128.jpg", "k23_1x1_rgba.png",
			"k23_2x2_rgba.png", "k23_4x4_rgba.png", "apng_8x8_subframe.png" };
		for (const char* p : s_names)
			if (!strcmp(p, pName))
				return true;
		return false;
	}

	static void check_swizzle_img()
	{
		for (const auto& lp : g_loaded)
		{
			const loaded& in = *lp;
			if (!is_swizzle_input(in.m_pFile->m_pName))
				continue;
			const bool pow2 = basisu::is_pow2(in.w()) && basisu::is_pow2(in.h());
			for (tf fmt : g_formats)
			{
				if (is_pvrtc1(fmt) && (!pow2))
					continue;
				if (!case_begin("image/swizzle/%s/%s", in.m_id.c_str(), fmt_name(fmt)))
					continue;
				if (!in.m_ok)
				{
					case_fail("the input couldn't be prepared");
					case_end();
					continue;
				}

				// The identity spellings are byte-identical to the default (which image/xcode compares with the pre-swizzle reference code).
				out_spec d;
				d.m_fmt = fmt;
				bytes def;
				expect_ref(in, d, "default swizzle", 0xCD, &def);
				for (const sw4& id : g_identities)
				{
					out_spec s = d;
					s.set_sw(id.v[0], id.v[1], id.v[2], id.v[3]);
					bytes out;
					if ((!do_xc(in, s, 0xCD, out)) || (!same(out, def)))
						case_fail("identity swizzle %i,%i,%i,%i differs from the default", id.v[0], id.v[1], id.v[2], id.v[3]);
				}

				// The flags the swizzle interacts with: alpha-to-opaque (V.a; ignored by the other formats) and BC7's exact opaque alpha.
				std::vector<uint32_t> flag_sets = { 0 };
				if (is_alpha_to_opaque_target(fmt) || is_one_chan(fmt) || is_two_chan(fmt) || (fmt == tf::cTFBC1_RGB))
					flag_sets.push_back(cDecodeFlagsTranscodeAlphaDataToOpaqueFormats);
				if ((fmt == tf::cTFBC7_RGBA) || (fmt == tf::cTFBC7_ALT))
					flag_sets.push_back(cDecodeFlagsBC7ExactOpaqueAlpha);
				for (const sw4& sw : g_swizzles)
				{
					for (uint32_t flags : flag_sets)
					{
						out_spec s = d;
						s.m_flags = flags;
						s.set_sw(sw.v[0], sw.v[1], sw.v[2], sw.v[3]);
						bytes out;
						expect_ref(in, s, "swizzle", 0xCD, &out);
						// Alpha-to-opaque changes only ETC1, ETC2 RGB and PVRTC1 RGB, and only when the swizzled image has alpha.
						if (flags == cDecodeFlagsTranscodeAlphaDataToOpaqueFormats)
						{
							int e[4];
							resolve_sw(s, e);
							out_spec n = s;
							n.m_flags = 0;
							bytes no_flag;
							do_xc(in, n, 0xCD, no_flag);
							const bool applies = is_alpha_to_opaque_target(fmt) && ref_swizzled_has_alpha(e, in.alpha());
							// The constant 255 in A: the swizzled image has no alpha, so alpha-to-opaque doesn't apply (the output must equal the no-flag output).
							// Where it applies the output changes (checked against the oracle above); only "ignored" is checked here.
							if ((!applies) && (!same(out, no_flag)))
								case_fail("swizzle %i,%i,%i,%i: alpha-to-opaque changed the %s output although it doesn't apply", e[0], e[1], e[2], e[3], fmt_name(fmt));
						}
					}
				}

				// Uncompressed with a non-identity swizzle: a wider pitch (the edge-replicated pixels) and clipped rows; gaps untouched (both prefills).
				if (is_unc(fmt))
				{
					out_spec s = d;
					s.set_sw(1, 2, 3, 0);
					s.m_pitch = in.w() + 3;
					s.m_rows = (in.h() > 1) ? (in.h() - 1) : 1;
					s.m_units = s.m_pitch * s.m_rows;
					expect_ref(in, s, "swizzle wide pitch", 0xCD);
					expect_ref(in, s, "swizzle wide pitch", 0x33);
					s.m_pitch = (in.w() > 2) ? (in.w() - 2) : 1;
					s.m_rows = 0;
					s.m_units = s.m_pitch * in.h();
					expect_ref(in, s, "swizzle narrow dest", 0xCD);
				}
				case_end();
			}

			// get_swizzled_has_alpha(): the truth table over the A slot (with the other slots varied), the identity == get_has_alpha().
			if (case_begin("image/swizzle/has_alpha/%s", in.m_id.c_str()))
			{
				image_transcoder t;
				if (!t.init(in.m_data.data(), in.m_data.size_u32(), in.m_pFile->m_fmt, in.m_dec))
					case_fail("init() failed");
				else
				{
					if (t.get_swizzled_has_alpha() != (t.get_has_alpha() != 0))
						case_fail("the identity differs from get_has_alpha()");
					for (int a = -1; a <= 5; a++)
						for (int r = -1; r <= 5; r += 3)
						{
							out_spec s;
							s.set_sw(r, 2, -1, a);
							int e[4];
							resolve_sw(s, e);
							if (t.get_swizzled_has_alpha(r, 2, -1, a) != ref_swizzled_has_alpha(e, in.alpha()))
								case_fail("get_swizzled_has_alpha(%i, 2, -1, %i) is wrong", r, a);
						}
				}
				case_end();
			}
		}
	}

	// ---- image/thread/<input>/<format>
	static void check_thread_img()
	{
		static const uint32_t s_threads[] = { 2, 16 };
		static const tf s_fmts[] = { tf::cTFBC7_RGBA, tf::cTFETC1_RGB, tf::cTFASTC_LDR_4x4_RGBA, tf::cTFPVRTC1_4_RGBA, tf::cTFRGBA32 };
		std::vector<std::unique_ptr<basisu::job_pool>> job_pools;
		std::vector<std::unique_ptr<counting_pool>> pools;

		for (const auto& lp : g_loaded)
		{
			const loaded& in = *lp;
			if (strcmp(in.m_pFile->m_pName, "k23_256x128.jpg"))
				continue;
			const bool libjpeg = (in.m_dec == jpeg_decoder::cLibJPEG);
			for (tf fmt : s_fmts)
			{
				if (!case_begin("image/thread/%s/%s", in.m_id.c_str(), fmt_name(fmt)))
					continue;
				if (!in.m_ok)
				{
					case_fail("the input couldn't be prepared");
					case_end();
					continue;
				}
				if (!pools.size())
					for (uint32_t t : s_threads)
					{
						job_pools.emplace_back(new basisu::job_pool(t));
						pools.emplace_back(new counting_pool(*job_pools.back()));
					}

				out_spec s;
				s.m_fmt = fmt;
				bytes serial;
				if (!expect_ref(in, s, "serial", 0xCD, &serial))
				{
					case_end();
					continue;
				}
				s.m_flags = cDecodeFlagsAllowJobPool;
				for (uint32_t i = 0; i < pools.size(); i++)
				{
					const uint32_t threads = s_threads[i];
					counting_pool& pool = *pools[i];
					uint64_t method_tasks[3] = { 0, 0, 0 };
					for (uint32_t mi = 0; mi < 3; mi++)
					{
						const libjpeg_decode_method m = g_methods[mi];
						s.m_method = m;
						const uint64_t before = pool.m_tasks;
						bytes out;
						bool ok;
						{
							basisu::transcoder_job_pool_scope scope(&pool);
							ok = do_xc(in, s, 0xCD, out);
						}
						const uint64_t tasks = pool.m_tasks - before;
						method_tasks[mi] = tasks;
						vlog("  %u threads, %s: %u tasks\n", threads, method_name(m), (uint32_t)tasks);
						if ((!ok) || (!same(out, serial)))
							case_fail("%u threads, %s: the threaded output differs from the serial output", threads, method_name(m));
						if (is_unc(fmt))
						{
							if (tasks)
								case_fail("%u threads, %s: %u tasks for an uncompressed target", threads, method_name(m), (uint32_t)tasks);
						}
						else if (!is_pvrtc1(fmt))
						{
							// Wuffs: one banded rt_encode call; libjpeg streaming: the mirrored steps (the groups method: checked against auto below).
							uint32_t expected = 0;
							const bool known = (!libjpeg) || (m == libjpeg_decode_method::cStreaming);
							if (!libjpeg)
								expected = rt_encode_bands(in.nbx(), in.nby(), threads);
#if BASISD_SUPPORT_IMAGE_DECODER_WUFFS || BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG
							else if (m == libjpeg_decode_method::cStreaming)
								expected = image_stream_tasks(in.w(), in.h(), in.m_info.m_num_comps, threads);
#endif
							if ((known) && (tasks != expected))
								case_fail("%u threads, %s: queued %u tasks, expected %u", threads, method_name(m), (uint32_t)tasks, expected);
							if ((known) && (expected < 2) && ((libjpeg) || (g_rt_default_banding)))
								case_fail("%u threads, %s: the image gives fewer than 2 tasks", threads, method_name(m));
						}
					}
					// auto == the method it picks: libjpeg rt_encode targets the image_auto_streams() mirror (streaming here: the 256x128 JPEG streams
					// in several buffers with the test constants), every other target and Wuffs streaming (equal counts anyway). Streaming's count is the
					// mirrored one (checked above). The counts must tell the two methods apart: with the test constants (4096-byte groups: one 64-block row
					// each, never banded) groups queue no tasks here. image/thread_auto checks auto's one-buffer pick.
#if BASISD_SUPPORT_IMAGE_DECODER_WUFFS || BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG
					const uint32_t auto_m = ((libjpeg) && (!is_unc(fmt)) && (!is_pvrtc1(fmt)) && (!image_auto_streams(in.w(), in.h(), in.m_info.m_num_comps, threads))) ? 2 : 1;
#else
					const uint32_t auto_m = 1;
#endif
					if (method_tasks[0] != method_tasks[auto_m])
						case_fail("%u threads: auto queued %u tasks, %s %u", threads, (uint32_t)method_tasks[0], method_name(g_methods[auto_m]), (uint32_t)method_tasks[auto_m]);
					if ((g_stream_test_constants) && (libjpeg) && (!is_unc(fmt)) && (!is_pvrtc1(fmt)) && (method_tasks[1] == method_tasks[2]))
						case_fail("%u threads: streaming and groups queued the same number of tasks (%u): auto's pick isn't observable", threads, (uint32_t)method_tasks[1]);
				}
				// A pool without the opt-in: no tasks, with every method.
				{
					counting_pool& pool = *pools.back();
					for (libjpeg_decode_method m : g_methods)
					{
						const uint64_t before = pool.m_tasks;
						out_spec s0 = s;
						s0.m_flags = 0;
						s0.m_method = m;
						bytes out;
						{
							basisu::transcoder_job_pool_scope scope(&pool);
							do_xc(in, s0, 0xCD, out);
						}
						if ((pool.m_tasks != before) || (!same(out, serial)))
							case_fail("a pool and no opt-in, %s: queued tasks, or differs from the serial output", method_name(m));
					}
				}
				case_end();
			}
		}
	}

	// ---- image/thread_auto/<input>: libjpeg_decode_method::cAuto with the job pool takes groups for k23_2048x12_gray.jpg (one multithreaded streaming
	// buffer of 3 one-row steps, fewer than twice groups' 3 rt_encode bands; groups queue 0 tasks here, streaming 3) and streams k23_64x48.jpg (one
	// buffer of 3 steps of 20 rows, at least twice groups' bands: 1, serial) and k23_256x128.jpg (4 buffers): BC7 and BC1, pools of 2 and 16 threads,
	// auto's output == the serial output and its task count == the picked method's (the image_auto_streams() mirror); with the test constants both
	// picks must occur (literal expectations), and the picked methods' counts must differ.
	static void check_thread_auto_img()
	{
#if BASISD_SUPPORT_IMAGE_DECODER_WUFFS || BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG
		if (!is_image_input_supported(image_format::cJPEG, jpeg_decoder::cLibJPEG))
			return;
		// auto's pick depends on the rt_encode limits too.
		const bool test_constants = (g_stream_test_constants) && ((BASISU_RT_ENCODE_MIN_THREADED_BLOCKS) == 1024) && ((BASISU_RT_ENCODE_MIN_BLOCKS_PER_BAND) == 64);
		struct lit { const char* m_pName; bool m_streams; };
		static const lit s_lits[] = { { "k23_2048x12_gray.jpg", false }, { "k23_64x48.jpg", true }, { "k23_256x128.jpg", true } };
		static const uint32_t s_threads[] = { 2, 16 };
		basisu::job_pool jp2(2), jp16(16);
		counting_pool pool2(jp2), pool16(jp16);
		counting_pool* s_pools[] = { &pool2, &pool16 };
		for (const lit& l : s_lits)
		{
			const loaded* pIn = find_loaded(l.m_pName, jpeg_decoder::cLibJPEG);
			if (!pIn)
				continue;
			const loaded& in = *pIn;
			if (!case_begin("image/thread_auto/%s", in.m_id.c_str()))
				continue;
			if (!in.m_ok)
			{
				case_fail("the input couldn't be prepared");
				case_end();
				continue;
			}
			for (tf fmt : { tf::cTFBC7_RGBA, tf::cTFBC1_RGB })
			{
				out_spec s;
				s.m_fmt = fmt;
				bytes serial;
				if (!expect_ref(in, s, "serial", 0xCD, &serial))
					continue;
				s.m_flags = cDecodeFlagsAllowJobPool;
				for (uint32_t i = 0; i < 2; i++)
				{
					const uint32_t threads = s_threads[i];
					counting_pool& pool = *s_pools[i];
					const bool streams = image_auto_streams(in.w(), in.h(), in.m_info.m_num_comps, threads);
					if ((test_constants) && (streams != l.m_streams))
						case_fail("%u threads: image_auto_streams() says %s, expected %s", threads, streams ? "streaming" : "groups", l.m_streams ? "streaming" : "groups");
					uint64_t method_tasks[3] = { 0, 0, 0 };
					for (uint32_t mi = 0; mi < 3; mi++)
					{
						s.m_method = g_methods[mi];
						const uint64_t before = pool.m_tasks;
						bytes out;
						bool ok;
						{
							basisu::transcoder_job_pool_scope scope(&pool);
							ok = do_xc(in, s, 0xCD, out);
						}
						method_tasks[mi] = pool.m_tasks - before;
						if ((!ok) || (!same(out, serial)))
							case_fail("%s, %u threads, %s: differs from the serial output", fmt_name(fmt), threads, method_name(g_methods[mi]));
					}
					const uint32_t pick = streams ? 1 : 2;
					if (method_tasks[0] != method_tasks[pick])
						case_fail("%s, %u threads: auto queued %u tasks, %s %u (auto should pick %s)", fmt_name(fmt), threads, (uint32_t)method_tasks[0],
							method_name(g_methods[pick]), (uint32_t)method_tasks[pick], method_name(g_methods[pick]));
					if ((test_constants) && (method_tasks[1] == method_tasks[2]))
						case_fail("%s, %u threads: streaming and groups queued the same number of tasks (%u): auto's pick isn't observable", fmt_name(fmt), threads,
							(uint32_t)method_tasks[1]);
				}
			}
			case_end();
		}
#endif
	}

	// ---- image/thread_swizzle/<input>/<format>
	// A non-identity swizzle (a 3-cycle with A from A, and a 3-cycle with the constant 255 in A) with cDecodeFlagsAllowJobPool on PVRTC1 (power of 2
	// sizes, 1x1 to 256x128: the parallel encode and the serial small levels) and the uncompressed targets: threaded == serial == the oracle.
	static void check_thread_swizzle_img()
	{
		static const uint32_t s_threads[] = { 2, 16 };
		static const tf s_fmts[] = { tf::cTFPVRTC1_4_RGB, tf::cTFPVRTC1_4_RGBA, tf::cTFRGBA32, tf::cTFRGB565, tf::cTFBGR565, tf::cTFRGBA4444 };
		static const sw4 s_sw[] = { { { 1, 2, 0, 3 } }, { { 2, 0, 1, 5 } } };
		static const char* const s_names[] = { "k23_256x128.jpg", "k23_32x32_rgba.png", "k23_4x4_rgba.png", "k23_2x2_rgba.png", "k23_1x1_rgba.png" };
		std::vector<std::unique_ptr<basisu::job_pool>> job_pools;
		std::vector<std::unique_ptr<counting_pool>> pools;

		for (const auto& lp : g_loaded)
		{
			const loaded& in = *lp;
			bool wanted = false;
			for (const char* p : s_names)
				wanted = wanted || (!strcmp(p, in.m_pFile->m_pName));
			if (!wanted)
				continue;
			for (tf fmt : s_fmts)
			{
				if (!case_begin("image/thread_swizzle/%s/%s", in.m_id.c_str(), fmt_name(fmt)))
					continue;
				if (!in.m_ok)
				{
					case_fail("the input couldn't be prepared");
					case_end();
					continue;
				}
				if (!pools.size())
					for (uint32_t t : s_threads)
					{
						job_pools.emplace_back(new basisu::job_pool(t));
						pools.emplace_back(new counting_pool(*job_pools.back()));
					}

				std::vector<uint32_t> flag_sets = { 0 };
				if (fmt == tf::cTFPVRTC1_4_RGB)
					flag_sets.push_back(cDecodeFlagsTranscodeAlphaDataToOpaqueFormats);
				for (const sw4& sw : s_sw)
				{
					for (uint32_t flags : flag_sets)
					{
						out_spec s;
						s.m_fmt = fmt;
						s.m_flags = flags;
						s.set_sw(sw.v[0], sw.v[1], sw.v[2], sw.v[3]);
						bytes serial;
						if (!expect_ref(in, s, "thread swizzle serial", 0xCD, &serial))
							continue;
						s.m_flags = flags | cDecodeFlagsAllowJobPool;
						for (uint32_t i = 0; i < pools.size(); i++)
						{
							bytes threaded;
							bool ok;
							{
								basisu::transcoder_job_pool_scope scope(pools[i].get());
								ok = expect_ref(in, s, "thread swizzle threaded", 0xCD, &threaded);
							}
							if (ok && (!same(threaded, serial)))
								case_fail("swizzle %i,%i,%i,%i, flags 0x%X, %u threads: the threaded output differs from the serial output", sw.v[0], sw.v[1], sw.v[2],
									sw.v[3], s.m_flags, s_threads[i]);
						}
					}
				}
				case_end();
			}
		}
	}

	// ---- image/stream/pool_layout/<input>
	// A transcoder_job_pool that runs its tasks one of three contract-conforming ways, and checks the transcoder's side of the contract: one group open at a
	// time, queue_task() only into the open group (with its handle), every begin_group() paired with one wait_group(); counts what happened.
	class variant_pool : public transcoder_job_pool
	{
	public:
		enum mode { cInline, cDeferredReverse, cThreaded };

		variant_pool(mode m, uint32_t threads, basisu::job_pool* pJP) : m_mode(m), m_threads(threads), m_pJP(pJP) { }

		static const char* mode_name(mode m) { return (m == cInline) ? "inline" : ((m == cDeferredReverse) ? "deferred_reverse" : "threaded_delays"); }

		virtual uint32_t get_total_threads() const override { return m_threads; }

		virtual job_group_handle begin_group() override
		{
			if (m_open)
				m_errors++;
			m_open = true;
			m_begun++;
			return &m_tag;
		}

		virtual void queue_task(job_group_handle h, job_task_func_ptr pTask, void* pData, uint32_t task_index) override
		{
			if ((h != &m_tag) || (!m_open))
				m_errors++;
			m_queued++;
			// A seeded delay of 0-255 microseconds per task (threaded mode).
			m_seed = m_seed * 1664525u + 1013904223u;
			const rec r = { this, pTask, pData, task_index, (m_mode == cThreaded) ? (m_seed >> 24) : 0u };
			switch (m_mode)
			{
			case cInline: run(r); break;
			case cDeferredReverse: m_deferred.push_back(r); break;
			default: m_pJP->add_job([r] { run(r); }); break;
			}
		}

		virtual void wait_group(job_group_handle h) override
		{
			if ((h != &m_tag) || (!m_open))
				m_errors++;
			if (m_mode == cDeferredReverse)
			{
				for (size_t i = m_deferred.size(); i > 0; i--)
					run(m_deferred[i - 1]);
				m_deferred.clear();
			}
			else if (m_mode == cThreaded)
				m_pJP->wait_for_all();
			m_waited++;
			m_open = false;
		}

		// Everything waited: no open group, every group waited, every queued task finished, no contract error.
		bool balanced() const { return (!m_open) && (m_begun == m_waited) && (m_queued == m_finished.load()) && (!m_errors); }

		mode m_mode;
		uint32_t m_threads;
		basisu::job_pool* m_pJP;
		uint8_t m_tag = 0;
		bool m_open = false;
		uint32_t m_seed = 12345;
		uint64_t m_begun = 0, m_waited = 0, m_queued = 0, m_errors = 0;
		std::atomic<uint64_t> m_finished{ 0 };

	private:
		struct rec { variant_pool* m_pPool; job_task_func_ptr m_pTask; void* m_pData; uint32_t m_index, m_delay_us; };
		std::vector<rec> m_deferred;

		static void run(const rec& r)
		{
			if (r.m_delay_us)
				std::this_thread::sleep_for(std::chrono::microseconds(r.m_delay_us));
			(*r.m_pTask)(r.m_pData, r.m_index);
			r.m_pPool->m_finished++;
		}
	};

	// The pool variants' thread count (incl. the calling thread): 3, so the 256x128 JPEG streams in 4 buffers of 5, 5, 5 and 1 steps (a partial last buffer).
	static const uint32_t STREAM_POOL_THREADS = 3;

	static void check_stream_img()
	{
#if BASISD_SUPPORT_IMAGE_DECODER_WUFFS || BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG
		if (!is_image_input_supported(image_format::cJPEG, jpeg_decoder::cLibJPEG))
			return;
		basisu::job_pool jp(STREAM_POOL_THREADS);
		const variant_pool::mode s_modes[] = { variant_pool::cInline, variant_pool::cDeferredReverse, variant_pool::cThreaded };

		// image/stream/pool_layout/<input>: multithreaded streaming (each pool variant) with a padded block pitch (the gaps untouched: the reference leaves
		// them at the fill byte), swizzles on BC5 and EAC RG11 and 3-cycles on BC7 and BC5; and literal task/group counts for the test constants, so an eligibility rule
		// shared (wrongly) by the transcoder and the image_stream_tasks() mirror can't pass.
		struct lit { const char* m_pName; uint32_t m_tasks, m_groups; };
		static const lit s_lits[] = { { "k23_256x128.jpg", 16, 4 }, { "k23_100x150.jpg", 10, 2 }, { "k23_2048x8.jpg", 0, 0 } };
		const bool test_constants = (g_stream_test_constants) && (STREAM_POOL_THREADS == 3);
		for (const lit& l : s_lits)
		{
			const loaded* pIn = find_loaded(l.m_pName, jpeg_decoder::cLibJPEG);
			if (!pIn)
				continue;
			const loaded& in = *pIn;
			if (!case_begin("image/stream/pool_layout/%s", in.m_id.c_str()))
				continue;
			if (!in.m_ok)
			{
				case_fail("the input couldn't be prepared");
				case_end();
				continue;
			}
			uint32_t mirror_groups = 0;
			const uint32_t mirror_tasks = image_stream_tasks(in.w(), in.h(), in.m_info.m_num_comps, STREAM_POOL_THREADS, &mirror_groups);
			if (!test_constants)
				vlog("  not the test constants: the literal counts are skipped\n");
			else if ((mirror_tasks != l.m_tasks) || (mirror_groups != l.m_groups))
				case_fail("image_stream_tasks(): %u tasks, %u groups, expected %u and %u", mirror_tasks, mirror_groups, l.m_tasks, l.m_groups);

			std::vector<out_spec> specs(4);
			specs[0].m_fmt = tf::cTFBC7_RGBA;
			specs[0].m_pitch = in.nbx() + 3;
			specs[0].m_units = (in.nby() - 1) * specs[0].m_pitch + in.nbx();
			for (uint32_t i = 1; i < 3; i++)
			{
				specs[i].m_fmt = (i == 1) ? tf::cTFBC5_RG : tf::cTFETC2_EAC_RG11;
				specs[i].set_sw(2, 1, -1, -1);
			}
			// A 3-cycle (non-involutive) on an RGBA format and on BC5, threaded == serial == the oracle.
			specs[3].m_fmt = tf::cTFBC7_RGBA;
			specs[3].set_sw(1, 2, 0, 3);
			specs.push_back(specs[3]);
			specs[4].m_fmt = tf::cTFBC5_RG;
			specs[4].set_sw(2, 0, 1, 3);
			for (out_spec s : specs)
			{
				bytes ref;
				if (!ref_xc(in, s, 0x5A, ref))
				{
					case_fail("%s: the reference encode failed", fmt_name(s.m_fmt));
					continue;
				}
				s.m_flags = cDecodeFlagsAllowJobPool;
				s.m_method = libjpeg_decode_method::cStreaming;
				for (variant_pool::mode mode : s_modes)
				{
					variant_pool pool(mode, STREAM_POOL_THREADS, &jp);
					bytes out;
					bool ok;
					{
						basisu::transcoder_job_pool_scope scope(&pool);
						ok = do_xc(in, s, 0x5A, out);
					}
					const char* pMode = variant_pool::mode_name(mode);
					if ((!ok) || (!same(out, ref)))
						case_fail("%s (pitch %u, swizzle %i,%i,%i,%i), %s pool: failed or differs from the reference (gaps included)", fmt_name(s.m_fmt), s.m_pitch,
							s.m_sw[0], s.m_sw[1], s.m_sw[2], s.m_sw[3], pMode);
					if (!pool.balanced())
						case_fail("%s, %s pool: unbalanced", fmt_name(s.m_fmt), pMode);
					if ((pool.m_queued != mirror_tasks) || (pool.m_begun != mirror_groups) ||
						((test_constants) && ((pool.m_queued != l.m_tasks) || (pool.m_begun != l.m_groups))))
						case_fail("%s, %s pool: %u tasks, %u groups (mirror %u, %u; literal %u, %u)", fmt_name(s.m_fmt), pMode, (uint32_t)pool.m_queued, (uint32_t)pool.m_begun,
							mirror_tasks, mirror_groups, l.m_tasks, l.m_groups);
				}
			}
			case_end();
		}
#endif
	}

	// ---- image/layout/<input>/<format>, image/pvrtc1_small/<input>/<format>
	static void check_layout_img()
	{
		for (const auto& lp : g_loaded)
		{
			const loaded& in = *lp;
			const char* pName = in.m_pFile->m_pName;
			if ((strcmp(pName, "k23_61x37_rgba.png")) && (strcmp(pName, "k23_256x128.jpg")) && (strcmp(pName, "k23_32x32_rgba.png")) && (strcmp(pName, "k23_5x3_rgba.png")))
				continue;
			const uint32_t w = in.w(), h = in.h(), nbx = in.nbx(), nby = in.nby();
			const bool pow2 = basisu::is_pow2(w) && basisu::is_pow2(h);
			for (tf fmt : g_formats)
			{
				if (is_pvrtc1(fmt) && (!pow2))
					continue;
				if (!case_begin("image/layout/%s/%s", in.m_id.c_str(), fmt_name(fmt)))
					continue;
				if (!in.m_ok)
				{
					case_fail("the input couldn't be prepared");
					case_end();
					continue;
				}
				for (bool y_flip : { false, true })
				{
					out_spec s;
					s.m_fmt = fmt;
					s.m_y_flip = y_flip;
					if (is_unc(fmt))
					{
						// Narrower/wider and shorter/taller dests (y_flip: flip before clip; a taller dest gets the flipped image's rows, the rest untouched); buffers of exactly the extent written, and of the dest's declared size.
						const uint32_t pitches[] = { 0, basisu::maximum<uint32_t>(w - 5, 1), w + 7, 1, (w > 4) ? 4 : w };
						const uint32_t rows[] = { 0, basisu::maximum<uint32_t>(h - 3, 1), h + 4, 1 };
						for (uint32_t p : pitches)
							for (uint32_t r : rows)
							{
								s.m_pitch = p;
								s.m_rows = r;
								const uint32_t pitch = p ? p : w, out_rows = basisu::minimum(h, r ? r : h);
								s.m_units = out_rows * pitch;
								expect_ref(in, s, "exact extent", 0x5A);
								s.m_units = pitch * (r ? r : h) + 3;
								expect_ref(in, s, "declared size + 3", 0xA5);
							}
					}
					else if (is_pvrtc1(fmt))
					{
						s.m_pitch = nbx;
						expect_ref(in, s, "explicit tight pitch");
						s.m_units = nbx * nby + 7;
						expect_ref(in, s, "larger buffer (rest zeroed)", 0x77);
					}
					else
					{
						for (uint32_t p : { nbx, nbx + 3 })
						{
							s.m_pitch = p;
							s.m_units = (nby - 1) * p + nbx;
							expect_ref(in, s, "exact buffer", 0x5A);
							s.m_units += 11;
							expect_ref(in, s, "larger buffer", 0xA5);
						}
					}
				}
				case_end();
			}
		}

		// PVRTC1 below 8x8 texels (and the 8x8+ power of 2 sizes): the level's own blocks, the 2x2 block minimum, and a larger buffer.
		for (const auto& lp : g_loaded)
		{
			const loaded& in = *lp;
			if ((strncmp(in.m_pFile->m_pName, "k23_", 4)) || (!strstr(in.m_pFile->m_pName, "_rgba.png")) || (!basisu::is_pow2(in.m_pFile->m_w)) || (!basisu::is_pow2(in.m_pFile->m_h)) ||
				(in.m_pFile->m_w > 16))
				continue;
			for (tf fmt : { tf::cTFPVRTC1_4_RGB, tf::cTFPVRTC1_4_RGBA })
			{
				if (!case_begin("image/pvrtc1_small/%s/%s", in.m_id.c_str(), fmt_name(fmt)))
					continue;
				if (!in.m_ok)
				{
					case_fail("the input couldn't be prepared");
					case_end();
					continue;
				}
				const uint32_t own = in.nbx() * in.nby(), def = out_units(fmt, in.w(), in.h());
				for (uint32_t units : { own, def, def + 3 })
					for (uint32_t flags : { 0u, (uint32_t)cDecodeFlagsTranscodeAlphaDataToOpaqueFormats })
						for (bool y_flip : { false, true })
						{
							out_spec s;
							s.m_fmt = fmt;
							s.m_units = units;
							s.m_flags = flags;
							s.m_y_flip = y_flip;
							expect_ref(in, s, (std::to_string(units) + " block buffer").c_str(), 0xEE);
						}
				case_end();
			}
		}
	}

	// ---- image/y_flip/...: the optional vertical flip (transcode_image_level()'s y_flip).
	static const sw4 g_flip_sw[] = { { { 1, 2, 0, 3 } }, { { 2, 0, 1, 3 } }, { { 1, 2, 3, 0 } }, { { 0, 1, 2, 1 } }, { { 0, 3, -1, -1 } }, { { 4, 5, 2, 4 } } };
	static const uint32_t g_flip_flags[] = { cDecodeFlagsHighQuality, cDecodeFlagsTranscodeAlphaDataToOpaqueFormats, cDecodeFlagsNoFullETC2Encoder, cDecodeFlagsBC7ExactOpaqueAlpha };

	// Rows in reverse order (a plain loop; test side).
	static bytes flip_rows(const bytes& src, uint32_t w, uint32_t h, uint32_t comps)
	{
		bytes d((size_t)w * h * comps);
		const size_t pitch = (size_t)w * comps;
		for (uint32_t y = 0; y < h; y++)
			if (pitch)
				memcpy(&d[(size_t)y * pitch], &src[(size_t)(h - 1 - y) * pitch], pitch);
		return d;
	}

	// Cases on test-made PNGs (make_png(), make_png_input()) need the Wuffs decoder: libjpeg-only builds skip them (true = skipped, case ended).
	static bool skip_no_png()
	{
#if BASISD_SUPPORT_IMAGE_DECODER_WUFFS
		return false;
#else
		case_skip("built without BASISD_SUPPORT_IMAGE_DECODER_WUFFS: the case decodes test-made PNGs");
		case_end();
		return true;
#endif
	}

	// A lossless PNG (test tooling: miniz's writer, never the transcoder) of num_chans channels taken from an RGBA raster: 1 = R, 2 = R,A, 3 = RGB, 4 = RGBA.
	static bool make_png(const bytes& rgba, uint32_t w, uint32_t h, uint32_t num_chans, bytes& png)
	{
		static const uint8_t s_map[5][4] = { { 0 }, { 0 }, { 0, 3 }, { 0, 1, 2 }, { 0, 1, 2, 3 } };
		bytes px((size_t)w * h * num_chans);
		for (size_t i = 0; i < (size_t)w * h; i++)
			for (uint32_t c = 0; c < num_chans; c++)
				px[i * num_chans + c] = rgba[i * 4 + s_map[num_chans][c]];
		size_t len = 0;
		void* p = buminiz::tdefl_write_image_to_png_file_in_memory_ex(px.data(), (int)w, (int)h, (int)num_chans, &len, 6, MZ_FALSE);
		if (!p)
			return false;
		png.resize(len);
		memcpy(png.data(), p, len);
		free(p);
		return true;
	}

	// A loaded input made from memory (test-made PNGs): the same preparation as load_inputs().
	static const src_file g_mem_png = { "(memory).png", image_format::cPNG, 0, 0, -1 };
	static bool prepare_mem(const bytes& data, const char* pId, loaded& l)
	{
		l.m_pFile = &g_mem_png;
		l.m_dec = jpeg_decoder::cWuffs;
		l.m_id = pId;
		l.m_data = data;
		l.m_ok = false;
		if (!get_image_info(l.m_data.data(), l.m_data.size_u32(), image_format::cPNG, l.m_info, jpeg_decoder::cWuffs))
			return false;
		image_transcoder t;
		if (!t.init(l.m_data.data(), l.m_data.size_u32(), image_format::cPNG, jpeg_decoder::cWuffs))
			return false;
		const uint32_t n = l.m_info.m_width * l.m_info.m_height;
		l.m_rgba.resize((size_t)n * 4);
		l.m_ok = t.transcode_image_level(l.m_rgba.data(), n, tf::cTFRGBA32);
		return l.m_ok;
	}

	// Pseudo-random RGBA raster (alpha 255 unless with_alpha); gray: R = G = B.
	static bytes synth_raster(uint32_t w, uint32_t h, bool gray, bool with_alpha, uint32_t seed)
	{
		bytes r((size_t)w * h * 4);
		uint32_t s = seed * 2654435761u + 12345u;
		for (size_t i = 0; i < (size_t)w * h; i++)
		{
			uint8_t c[4];
			for (uint32_t k = 0; k < 4; k++)
			{
				s = s * 1664525u + 1013904223u;
				c[k] = (uint8_t)(s >> 24);
			}
			if (gray)
				c[1] = c[2] = c[0];
			if (!with_alpha)
				c[3] = 255;
			memcpy(&r[i * 4], c, 4);
		}
		return r;
	}

	// The default layout for out_spec s on input in, with y_flip.
	static bool xc_flip(const loaded& in, out_spec s, bool y_flip, bytes& out, uint8_t fill = 0xCD)
	{
		s.m_y_flip = y_flip;
		return do_xc(in, s, fill, out);
	}

	// (P): transcode(orig, y_flip on) == transcode(pre-flipped, y_flip off), and the reverse, and == the oracle (O), for every format (PVRTC1 at power of 2
	// sizes), with the given flags and swizzle; uncompressed also with a wider pitch and clipped rows.
	static void expect_pair(const loaded& orig, const loaded& flipped, uint32_t flags, const int* pSw, const char* pWhat)
	{
		const bool pow2 = basisu::is_pow2(orig.w()) && basisu::is_pow2(orig.h());
		for (tf fmt : g_formats)
		{
			if (is_pvrtc1(fmt) && (!pow2))
				continue;
			const uint32_t num_lays = is_unc(fmt) ? 3 : 1;
			for (uint32_t lay = 0; lay < num_lays; lay++)
			{
				out_spec s;
				s.m_fmt = fmt;
				s.m_flags = flags;
				if (pSw)
					s.set_sw(pSw[0], pSw[1], pSw[2], pSw[3]);
				if (lay == 1)
				{
					s.m_pitch = orig.w() + 3;
					s.m_units = s.m_pitch * orig.h();
				}
				else if (lay == 2)
				{
					s.m_rows = orig.h() / 2 + 1;
					s.m_units = orig.w() * basisu::minimum(orig.h(), s.m_rows);
				}
				bytes a, b, c, d, ref;
				const bool ok = xc_flip(orig, s, true, a) && xc_flip(flipped, s, false, b) && xc_flip(orig, s, false, c) && xc_flip(flipped, s, true, d);
				if (!ok)
				{
					case_fail("%s %s (flags 0x%X, layout %u): a transcode failed", pWhat, fmt_name(fmt), flags, lay);
					continue;
				}
				if (!same(a, b))
					case_fail("%s %s (flags 0x%X, layout %u, swizzle %i,%i,%i,%i): original with y_flip != the pre-flipped file without, at byte %u of %u", pWhat, fmt_name(fmt), flags, lay,
						s.m_sw[0], s.m_sw[1], s.m_sw[2], s.m_sw[3], (uint32_t)first_diff(a, b), (uint32_t)a.size());
				if (!same(c, d))
					case_fail("%s %s (flags 0x%X, layout %u): original without y_flip != the pre-flipped file with", pWhat, fmt_name(fmt), flags, lay);
				s.m_y_flip = true;
				if ((!ref_xc(orig, s, 0xCD, ref)) || (!same(a, ref)))
					case_fail("%s %s (flags 0x%X, layout %u): original with y_flip != the oracle", pWhat, fmt_name(fmt), flags, lay);
			}
		}
	}

	static void check_flip_img()
	{
		static const uint32_t s_threads[] = { 2, 16 };
		std::vector<std::unique_ptr<basisu::job_pool>> job_pools;
		std::vector<std::unique_ptr<counting_pool>> pools;
		auto need_pools = [&]()
		{
			if (!pools.size())
				for (uint32_t t : s_threads)
				{
					job_pools.emplace_back(new basisu::job_pool(t));
					pools.emplace_back(new counting_pool(*job_pools.back()));
				}
		};

		// image/y_flip/<input>/<format>: every input (both decoders) x every format, vs the oracle with every libjpeg_decode_method (which are all
		// ignored with y_flip, so they must be equal too); small inputs also with the flags and swizzles above. The flip really happened (H >= 2, the
		// raster's rows differ: flipped != unflipped output; H == 1: identical); RGBA32 flipped back == the unflipped raster (double flip).
		for (const auto& lp : g_loaded)
		{
			const loaded& in = *lp;
			const bool pow2 = basisu::is_pow2(in.w()) && basisu::is_pow2(in.h());
			const bool small = ((uint64_t)in.w() * in.h()) <= 10000;
			for (tf fmt : g_formats)
			{
				if (is_pvrtc1(fmt) && (!pow2))
					continue;
				if (!case_begin("image/y_flip/%s/%s", in.m_id.c_str(), fmt_name(fmt)))
					continue;
				if (!in.m_ok)
				{
					case_fail("the input couldn't be prepared");
					case_end();
					continue;
				}
				out_spec s;
				s.m_fmt = fmt;
				s.m_y_flip = true;
				bytes flipped;
				if (expect_ref(in, s, "y_flip", 0xCD, &flipped))
				{
					bytes plain;
					out_spec u = s;
					u.m_y_flip = false;
					const bool rows_differ = !same(flip_rows(in.m_rgba, in.w(), in.h(), 4), in.m_rgba);
					if (!do_xc(in, u, 0xCD, plain))
						case_fail("the unflipped transcode failed");
					else if ((in.h() == 1) && (!same(plain, flipped)))
						case_fail("H == 1: the flipped output differs from the unflipped one");
					else if ((in.h() >= 2) && (rows_differ) && (same(plain, flipped)))
					{
						// Lossy formats of tiny images can legitimately encode both ways alike: only a fail where the image is big enough to tell.
						if ((in.w() * in.h()) >= 64)
							case_fail("the flipped output equals the unflipped one (the image's rows differ)");
						else
							vlog("  %s %s: flipped == unflipped (tiny image)\n", in.m_id.c_str(), fmt_name(fmt));
					}
					if ((fmt == tf::cTFRGBA32) && (!same(flip_rows(flipped, in.w(), in.h(), 4), in.m_rgba)))
						case_fail("RGBA32: the flipped output flipped back differs from the unflipped raster");
				}
				if (small)
				{
					for (uint32_t f : g_flip_flags)
					{
						out_spec t = s;
						t.m_flags = f;
						expect_ref(in, t, "y_flip flags");
					}
					for (const sw4& sw : g_flip_sw)
					{
						out_spec t = s;
						t.set_sw(sw.v[0], sw.v[1], sw.v[2], sw.v[3]);
						expect_ref(in, t, "y_flip swizzle");
						t.m_flags = cDecodeFlagsTranscodeAlphaDataToOpaqueFormats;
						expect_ref(in, t, "y_flip swizzle alpha-to-opaque");
					}
				}
				case_end();
			}
		}

		// image/y_flip/thread/<input>/<format>: cDecodeFlagsAllowJobPool (2 and 16 threads, every method) == serial == the oracle, rt formats and PVRTC1,
		// both decoders. Task counts: rt formats exactly rt_encode_bands() with every method, uncompressed none. k23_4096x5/6/7.jpg, jli_k23_4096x7_420_base.jpg: 2 block rows of 1024 blocks =
		// 2 bands (the last one padded for H % 4 != 0), required to band; k23_2048x8.jpg: 2 rows of 512 blocks, 2 bands.
		{
			static const char* const s_names[] = { "k23_256x128.jpg", "k23_2048x8.jpg", "k23_4096x7.jpg", "k23_4096x6.jpg", "k23_4096x5.jpg", "k23_512x256_alpha.webp", "k23_100x150_422.jpg", "k23_101x147_gray.jpg", "k23_4x512.jpg",
				"jli_k23_4096x7_420_base.jpg" };
			static const tf s_fmts[] = { tf::cTFBC7_RGBA, tf::cTFBC1_RGB, tf::cTFETC1_RGB, tf::cTFETC2_RGBA, tf::cTFASTC_LDR_4x4_RGBA, tf::cTFBC5_RG, tf::cTFPVRTC1_4_RGB,
				tf::cTFPVRTC1_4_RGBA, tf::cTFRGBA32, tf::cTFRGB565 };
			for (const auto& lp : g_loaded)
			{
				const loaded& in = *lp;
				bool wanted = false;
				for (const char* p : s_names)
					wanted = wanted || (!strcmp(p, in.m_pFile->m_pName));
				if (!wanted)
					continue;
				const bool pow2 = basisu::is_pow2(in.w()) && basisu::is_pow2(in.h());
				for (tf fmt : s_fmts)
				{
					if (is_pvrtc1(fmt) && (!pow2))
						continue;
					if (!case_begin("image/y_flip/thread/%s/%s", in.m_id.c_str(), fmt_name(fmt)))
						continue;
					if (!in.m_ok)
					{
						case_fail("the input couldn't be prepared");
						case_end();
						continue;
					}
					need_pools();
					out_spec s;
					s.m_fmt = fmt;
					s.m_y_flip = true;
					bytes serial;
					if (expect_ref(in, s, "y_flip serial", 0xCD, &serial))
					{
						s.m_flags = cDecodeFlagsAllowJobPool;
						for (uint32_t i = 0; i < pools.size(); i++)
							for (libjpeg_decode_method m : g_methods)
							{
								s.m_method = m;
								bytes out;
								bool ok;
								const uint64_t before = pools[i]->m_tasks;
								{
									basisu::transcoder_job_pool_scope scope(pools[i].get());
									ok = do_xc(in, s, 0xCD, out);
								}
								const uint32_t tasks = (uint32_t)(pools[i]->m_tasks - before);
								if ((!ok) || (!same(out, serial)))
									case_fail("%u threads, %s: the threaded flipped output differs from the serial one", s_threads[i], method_name(m));
								if (is_unc(fmt) && tasks)
									case_fail("%u threads, %s: %u tasks for an uncompressed target", s_threads[i], method_name(m), tasks);
								else if ((!is_unc(fmt)) && (!is_pvrtc1(fmt)))
								{
									const uint32_t expected = rt_encode_bands(in.nbx(), in.nby(), s_threads[i]);
									if (tasks != expected)
										case_fail("%u threads, %s: queued %u tasks, expected rt_encode_bands() = %u", s_threads[i], method_name(m), tasks, expected);
									if ((g_rt_default_banding) && ((!strncmp(in.m_pFile->m_pName, "k23_4096x", 9)) || (!strncmp(in.m_pFile->m_pName, "jli_k23_4096x", 13))) && (expected < 2))
										case_fail("%u threads: the wide input gives fewer than 2 bands (%u)", s_threads[i], expected);
								}
							}
					}
					case_end();
				}
			}
		}

		// image/y_flip/png/<kind>/<WxH> (P): test-made lossless PNGs (gray, gray + alpha, RGB, RGBA) and their pre-flipped copies: original with y_flip ==
		// pre-flipped without (and the reverse), == the oracle, every format and layout. Heights 1-9, 13 and widths 1-9, 13 (H % 4, W % 4 = 0..3), then
		// heights 1..33, 257, 510 at two widths, tall-thin (W = 1, 2, 3 up to H = 2047), and an image larger than BASISU_IMAGE_TRANSCODER_MAX_GROUP_BYTES.
		{
			struct kind { const char* m_pName; uint32_t m_chans; bool m_gray, m_alpha; };
			static const kind s_kinds[] = { { "gray", 1, true, false }, { "la", 2, true, true }, { "rgb", 3, false, false }, { "rgba", 4, false, true } };
			std::vector<std::pair<uint32_t, uint32_t>> sizes;
			static const uint32_t s_dims[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 13 };
			for (uint32_t w : s_dims)
				for (uint32_t h : s_dims)
					sizes.push_back(std::make_pair(w, h));
			for (uint32_t h = 10; h <= 33; h++)
				if (h != 13)
				{
					sizes.push_back(std::make_pair(5u, h));
					sizes.push_back(std::make_pair(30u, h));
				}
			for (uint32_t h : { 257u, 510u })
			{
				sizes.push_back(std::make_pair(7u, h));
				sizes.push_back(std::make_pair(30u, h));
			}
			for (uint32_t w : { 1u, 2u, 3u })
				for (uint32_t h : { 1023u, 2045u, 2046u, 2047u })
					sizes.push_back(std::make_pair(w, h));
			sizes.push_back(std::make_pair(97u, 61u));		// 97 * 4 bytes per row x 61 rows > 4096 (api_test's group budget)
			sizes.push_back(std::make_pair(64u, 64u));		// PVRTC1 power of 2 sizes (plus 1, 2, 4, 8 above)

			uint32_t seed = 1;
			for (const kind& k : s_kinds)
				for (const auto& wh : sizes)
				{
					const uint32_t w = wh.first, h = wh.second;
					if ((!case_begin("image/y_flip/png/%s/%ux%u", k.m_pName, w, h)) || (skip_no_png()))
						continue;
					const bytes raster = synth_raster(w, h, k.m_gray, k.m_alpha, seed++);
					bytes png_a, png_b;
					loaded a, b;
					if ((!make_png(raster, w, h, k.m_chans, png_a)) || (!make_png(flip_rows(raster, w, h, 4), w, h, k.m_chans, png_b)) ||
						(!prepare_mem(png_a, "original", a)) || (!prepare_mem(png_b, "pre-flipped", b)))
					{
						case_fail("couldn't make or load the PNG pair");
						case_end();
						continue;
					}
					if ((a.m_info.m_num_comps != k.m_chans) || (b.m_info.m_num_comps != k.m_chans) || (!same(a.m_rgba, raster)) || (!same(b.m_rgba, flip_rows(raster, w, h, 4))))
						case_fail("the PNG pair doesn't decode to the test raster (%u, %u components)", a.m_info.m_num_comps, b.m_info.m_num_comps);
					expect_pair(a, b, 0, nullptr, "identity");
					// The flags and swizzles on the small sizes and one tall-thin size.
					if (((w * h) <= 64) || ((w == 3) && (h == 2047)))
					{
						for (uint32_t f : { (uint32_t)cDecodeFlagsHighQuality, (uint32_t)cDecodeFlagsTranscodeAlphaDataToOpaqueFormats })
							expect_pair(a, b, f, nullptr, "flags");
						for (const sw4& sw : g_flip_sw)
							expect_pair(a, b, cDecodeFlagsTranscodeAlphaDataToOpaqueFormats, sw.v, "swizzle");
					}
					// Threaded == serial (the PNG pair equality already holds serially).
					if ((w * h) >= 4096)
					{
						need_pools();
						for (tf fmt : { tf::cTFBC7_RGBA, tf::cTFETC2_RGBA, tf::cTFASTC_LDR_4x4_RGBA, tf::cTFPVRTC1_4_RGBA })
						{
							if (is_pvrtc1(fmt) && !(basisu::is_pow2(w) && basisu::is_pow2(h)))
								continue;
							out_spec s;
							s.m_fmt = fmt;
							bytes serial, threaded;
							xc_flip(a, s, true, serial);
							s.m_flags = cDecodeFlagsAllowJobPool;
							bool ok;
							const uint64_t before = pools.back()->m_tasks;
							{
								basisu::transcoder_job_pool_scope scope(pools.back().get());
								ok = xc_flip(a, s, true, threaded);
							}
							const uint64_t delta = pools.back()->m_tasks - before;
							if ((!ok) || (!same(serial, threaded)))
								case_fail("%s: threaded y_flip != serial", fmt_name(fmt));
							if (!is_pvrtc1(fmt))
							{
								const uint32_t expected = rt_encode_bands(a.nbx(), a.nby(), s_threads[pools.size() - 1]);
								if (delta != expected)
									case_fail("%s: threaded y_flip queued %u tasks, expected %u", fmt_name(fmt), (uint32_t)delta, expected);
								if (g_rt_default_banding && ((uint64_t)a.nbx() * a.nby() >= 1024u) && (a.nby() >= 2u) && (delta == 0))
									case_fail("%s: threaded y_flip queued 0 tasks on %ux%u", fmt_name(fmt), w, h);
							}
						}
					}
					case_end();
				}
		}

		// image/y_flip/jpeg_png/<input> ((PJ) libjpeg, (PW) Wuffs): the JPEG's own unflipped RGBA32, flipped by the test and written as a lossless PNG without
		// alpha (gray for gray, RGB for color: same component count, same RGBA expansion) == transcode(JPEG, y_flip) for every format, every method, serial and
		// threaded. A control compares the unflipped PNG with the JPEG without the flip first: libjpeg feeds rt-encode 1 or 3 components and the PNG 4, and BC7
		// picks its packer from that, so a format whose control differs is logged (INFO, "not comparable across decoders"); the oracle above is its proof.
		for (const auto& lp : g_loaded)
		{
			const loaded& in = *lp;
			if (in.m_pFile->m_fmt != image_format::cJPEG)
				continue;
			if ((!case_begin("image/y_flip/jpeg_png/%s", in.m_id.c_str())) || (skip_no_png()))
				continue;
			const uint32_t w = in.w(), h = in.h(), comps = in.m_info.m_num_comps;
			bytes png_f, png_u;
			loaded pf, pu;
			if ((!in.m_ok) || ((comps != 1) && (comps != 3)) || (!make_png(flip_rows(in.m_rgba, w, h, 4), w, h, comps, png_f)) || (!make_png(in.m_rgba, w, h, comps, png_u)) ||
				(!prepare_mem(png_f, "flipped", pf)) || (!prepare_mem(png_u, "unflipped", pu)))
			{
				case_fail("couldn't prepare the input or its PNG copies");
				case_end();
				continue;
			}
			if ((pf.m_info.m_has_alpha) || (in.m_info.m_has_alpha) || (pf.m_info.m_num_comps != comps) || (!same(pf.m_rgba, flip_rows(in.m_rgba, w, h, 4))) || (!same(pu.m_rgba, in.m_rgba)))
				case_fail("the PNG copies don't match the JPEG's raster (alpha %u/%u, components %u/%u)", (unsigned)pf.m_info.m_has_alpha, (unsigned)in.m_info.m_has_alpha, pf.m_info.m_num_comps, comps);
			const bool pow2 = basisu::is_pow2(w) && basisu::is_pow2(h);
			const bool small = ((uint64_t)w * h) <= 10000;
			std::vector<uint32_t> flag_sets = { 0 };
			std::vector<sw4> sws = { { { -1, -1, -1, -1 } } };
			if (small)
			{
				flag_sets.insert(flag_sets.end(), { (uint32_t)cDecodeFlagsHighQuality, (uint32_t)cDecodeFlagsNoFullETC2Encoder, (uint32_t)cDecodeFlagsBC7ExactOpaqueAlpha,
					(uint32_t)cDecodeFlagsTranscodeAlphaDataToOpaqueFormats });
				sws.insert(sws.end(), { { { 1, 2, 0, 3 } }, { { 1, 2, 3, 0 } }, { { 0, 1, 2, 1 } }, { { 0, 3, -1, -1 } } });
			}
			uint32_t compared = 0, not_comparable = 0;
			for (tf fmt : g_formats)
			{
				if (is_pvrtc1(fmt) && (!pow2))
					continue;
				for (uint32_t flags : flag_sets)
					for (const sw4& sw : sws)
					{
						out_spec s;
						s.m_fmt = fmt;
						s.m_flags = flags;
						s.set_sw(sw.v[0], sw.v[1], sw.v[2], sw.v[3]);
						bytes ctl_j, ctl_p, want;
						if ((!xc_flip(in, s, false, ctl_j)) || (!xc_flip(pu, s, false, ctl_p)) || (!xc_flip(pf, s, false, want)))
						{
							case_fail("%s: a transcode failed", fmt_name(fmt));
							continue;
						}
						if (!same(ctl_j, ctl_p))
						{
							not_comparable++;
							vlog("  INFO %s %s flags 0x%X swizzle %i,%i,%i,%i: not comparable across decoders (the unflipped control differs)\n", in.m_id.c_str(), fmt_name(fmt), flags,
								sw.v[0], sw.v[1], sw.v[2], sw.v[3]);
							continue;
						}
						compared++;
						for (libjpeg_decode_method m : g_methods)
						{
							s.m_method = m;
							bytes got;
							if ((!xc_flip(in, s, true, got)) || (!same(got, want)))
								case_fail("%s flags 0x%X swizzle %i,%i,%i,%i method %s: JPEG with y_flip != its pre-flipped PNG", fmt_name(fmt), flags, sw.v[0], sw.v[1], sw.v[2], sw.v[3], method_name(m));
						}
						if ((flags == 0) && (sw.v[0] == -1) && (w * h >= 4096))
						{
							need_pools();
							s.m_flags = cDecodeFlagsAllowJobPool;
							bytes got;
							bool ok;
							const uint64_t before = pools.back()->m_tasks;
							{
								basisu::transcoder_job_pool_scope scope(pools.back().get());
								ok = xc_flip(in, s, true, got);
							}
							const uint64_t delta = pools.back()->m_tasks - before;
							if ((!ok) || (!same(got, want)))
								case_fail("%s threaded: JPEG with y_flip != its pre-flipped PNG", fmt_name(fmt));
							if ((!is_unc(fmt)) && (!is_pvrtc1(fmt)))
							{
								const uint32_t expected = rt_encode_bands(in.nbx(), in.nby(), s_threads[pools.size() - 1]);
								if (delta != expected)
									case_fail("%s threaded: queued %u tasks, expected %u", fmt_name(fmt), (uint32_t)delta, expected);
								if (g_rt_default_banding && ((uint64_t)in.nbx() * in.nby() >= 1024u) && (in.nby() >= 2u) && (delta == 0))
									case_fail("%s threaded: queued 0 tasks on %ux%u", fmt_name(fmt), w, h);
							}
						}
					}
			}
			vlog("  %s: %u comparisons, %u not comparable (INFO)\n", in.m_id.c_str(), compared, not_comparable);
			if (!compared)
				case_fail("nothing was comparable");
			case_end();
		}

		// image/y_flip/fail/<input>: with y_flip a failed decode leaves the whole guard-filled dest untouched, for both decoders and every kind of format: a
		// truncated file, and for libjpeg a JPEG with extraneous bytes before EOI (reported only by jpeg_finish(): the finish runs before the encode).
		// Without the flip the same files still just return false.
		for (const auto& lp : g_loaded)
		{
			const loaded& in = *lp;
			const char* pName = in.m_pFile->m_pName;
			if ((strcmp(pName, "k23_256x128.jpg")) && (strcmp(pName, "k23_61x37_rgba.png")) && (strcmp(pName, "k23_64x48_lossless_alpha.webp")) &&
				(strcmp(pName, "k23_64x48_lossy.webp")) && (strcmp(pName, "k23_64x48_prog.jpg")) && (strcmp(pName, "k23_32x32_rgba.png")) && (strcmp(pName, "k23_101x147_gray.jpg")) &&
				(strcmp(pName, "k23_256x256_d1.jxl")) && (strcmp(pName, "k23_61x37_la_ll.jxl")))
				continue;
			if (!case_begin("image/y_flip/fail/%s", in.m_id.c_str()))
				continue;
			std::vector<std::pair<std::string, bytes>> bad;
			for (uint32_t pct : { 60u, 90u, 99u })
			{
				bytes d(in.m_data);
				d.resize(d.size() * pct / 100);
				bad.push_back(std::make_pair("cut to " + std::to_string(pct) + "%", d));
			}
			const bool is_jpeg = in.m_pFile->m_fmt == image_format::cJPEG;
			if (is_jpeg && (in.m_data.size() > 4) && (in.m_data[in.m_data.size() - 2] == 0xFF) && (in.m_data[in.m_data.size() - 1] == 0xD9))
			{
				bytes d(in.m_data);
				d.resize(d.size() - 2);
				for (uint32_t i = 0; i < 7; i++)
					d.push_back((uint8_t)(0x11 * (i + 1)));
				d.push_back(0xFF);
				d.push_back(0xD9);
				bad.push_back(std::make_pair(std::string("extraneous bytes before EOI"), d));
			}
			const bool pow2 = basisu::is_pow2(in.w()) && basisu::is_pow2(in.h());
			for (const auto& b : bad)
			{
				image_transcoder t;
				if (!t.init(b.second.data(), b.second.size_u32(), in.m_pFile->m_fmt, in.m_dec))
				{
					case_fail("%s: init() failed (the header is intact)", b.first.c_str());
					continue;
				}
				// Must fail: libjpeg always (a cut file ends early, extraneous bytes are a warning, which fails), Wuffs at 60% (as image/reject/truncated_data).
				const bool must_fail = (b.first == "cut to 60%") || (in.m_dec == jpeg_decoder::cLibJPEG);
				for (tf fmt : { tf::cTFRGBA32, tf::cTFRGB565, tf::cTFBC7_RGBA, tf::cTFETC1_RGB, tf::cTFBC4_R, tf::cTFPVRTC1_4_RGBA })
				{
					if (is_pvrtc1(fmt) && (!pow2))
						continue;
					for (libjpeg_decode_method m : g_methods)
						for (uint32_t flags : { 0u, (uint32_t)cDecodeFlagsAllowJobPool })
						{
							out_spec s;
							s.m_fmt = fmt;
							s.m_method = m;
							s.m_flags = flags;
							s.m_y_flip = true;
							bytes out;
							bool untouched = false, ok, ok_off;
							if (flags)
								need_pools();
							{
								// Both calls (flip on, then the flip-off control) inside the scope (a null pool when flags is 0).
								basisu::transcoder_job_pool_scope scope(flags ? pools.back().get() : nullptr);
								ok = do_xc(t, in, s, 0xCD, out, &untouched);
								s.m_y_flip = false;
								ok_off = do_xc(t, in, s, 0xCD, out);
							}
							if (ok)
							{
								if (must_fail)
									case_fail("%s %s %s: y_flip succeeded", b.first.c_str(), fmt_name(fmt), method_name(m));
								else
									vlog("  %s %s: accepted by Wuffs\n", in.m_id.c_str(), b.first.c_str());
							}
							else if (!untouched)
								case_fail("%s %s %s flags 0x%X: y_flip failed but wrote the output", b.first.c_str(), fmt_name(fmt), method_name(m), flags);
							if (ok_off != ok)
								case_fail("%s %s %s flags 0x%X: y_flip %u, without %u", b.first.c_str(), fmt_name(fmt), method_name(m), flags, (unsigned)ok, (unsigned)ok_off);
						}
				}
			}
			case_end();
		}
	}

	// ---- image/misuse/<rule>
	static void check_misuse_img()
	{
		const loaded* pJ = find_loaded("k23_64x48.jpg", jpeg_decoder::cWuffs);
		if (!pJ)
			pJ = find_loaded("k23_64x48.jpg", jpeg_decoder::cLibJPEG);
		if (!pJ)
			pJ = find_loaded("k23_64x48_d1.jxl", jpeg_decoder::cLibJXL);
		const loaded* pA = find_loaded("k23_61x37_rgba.png", jpeg_decoder::cWuffs);
		if (!pA)
			pA = find_loaded("k23_61x37_rgba_ll.jxl", jpeg_decoder::cLibJXL);
		const loaded* pP = find_loaded("k23_32x32_rgba.png", jpeg_decoder::cWuffs);
		if (!pP)
			pP = find_loaded("k23_32x32_anim.jxl", jpeg_decoder::cLibJXL);
		if (!pJ)
			return;

		// One misuse call: false, nothing written, exactly one caller-error record (records: 0 for a quiet false). Then a valid call on the same object works.
		auto misuse = [&](const char* pRule, const loaded& in, const out_spec& s, uint32_t records, bool init = true, bool null_buf = false)
		{
			if (!case_begin("image/misuse/%s", pRule))
				return;
			if (!in.m_ok)
			{
				case_fail("the input couldn't be prepared");
				case_end();
				return;
			}
			image_transcoder t;
			if ((init) && (!t.init(in.m_data.data(), in.m_data.size_u32(), in.m_pFile->m_fmt, in.m_dec)))
				case_fail("init() failed");
			const uint32_t units = units_of(in, s);
			// Every rule with y_flip off and on: the flip changes no check.
			for (bool y_flip : { false, true })
			{
				guarded g;
				g.init((size_t)units * unit_bytes(s.m_fmt) + 64, 0x42);
				const bool res = t.transcode_image_level(null_buf ? nullptr : g.data(), units, s.m_fmt, s.m_flags, s.m_pitch, s.m_rows, s.m_sw[0], s.m_sw[1], s.m_sw[2], s.m_sw[3], s.m_method, y_flip);
				expect_caller_error(s_file, s_func, records, records);
				if ((res) || (!g.untouched()))
					case_fail("y_flip %u: accepted (%u), or wrote the output", (unsigned)y_flip, (unsigned)res);
			}
			if (init)
			{
				out_spec v;
				v.m_fmt = tf::cTFBC7_RGBA;
				bytes out, ref;
				if ((!do_xc(t, in, v, 0xCD, out)) || (!ref_xc(in, v, 0xCD, ref)) || (!same(out, ref)))
					case_fail("a valid call after the misuse differs from the reference");
			}
			case_end();
		};

		const loaded& j = *pJ;
		const uint32_t nbx = j.nbx(), nby = j.nby();
		out_spec s;
		s.m_fmt = tf::cTFBC7_RGBA;
		misuse("no_init", j, s, 1, false);
		misuse("null_buffer", j, s, 1, true, true);
		{
			// units_of() maps 0 to the default size: pass a 0 size explicitly.
			if (case_begin("image/misuse/zero_size"))
			{
				image_transcoder t;
				uint8_t buf[64];
				memset(buf, 0x42, sizeof(buf));
				if (!t.init(j.m_data.data(), j.m_data.size_u32(), j.m_pFile->m_fmt, j.m_dec))
					case_fail("init() failed");
				const bool res = t.transcode_image_level(buf, 0, tf::cTFBC7_RGBA);
				expect_caller_error(s_file, s_func);
				bool untouched = true;
				for (uint8_t b : buf)
					untouched = untouched && (b == 0x42);
				if ((res) || (!untouched))
					case_fail("accepted, or wrote the output");
				case_end();
			}
		}
		if (case_begin("image/misuse/init_failed"))
		{
			image_transcoder t;
			uint8_t junk[64] = { 1, 2, 3 };
			uint8_t buf[256];
			memset(buf, 0x42, sizeof(buf));
			if (t.init(junk, sizeof(junk), image_format::cJPEG))
				case_fail("init() accepted junk");
			const bool res = t.transcode_image_level(buf, 16, tf::cTFBC1_RGB);
			expect_caller_error(s_file, s_func);
			bool untouched = true;
			for (uint8_t b : buf)
				untouched = untouched && (b == 0x42);
			if ((res) || (!untouched))
				case_fail("accepted, or wrote the output");
			// clear() after a good init(): uninitialized again.
			if (!t.init(j.m_data.data(), j.m_data.size_u32(), j.m_pFile->m_fmt, j.m_dec))
				case_fail("init() failed");
			t.clear();
			const bool res2 = t.transcode_image_level(buf, 16, tf::cTFBC1_RGB);
			expect_caller_error(s_file, s_func);
			if (res2)
				case_fail("accepted after clear()");
			case_end();
		}
		if (case_begin("image/misuse/unsupported_format"))
		{
			image_transcoder t;
			if (!t.init(j.m_data.data(), j.m_data.size_u32(), j.m_pFile->m_fmt, j.m_dec))
				case_fail("init() failed");
			std::vector<uint8_t> buf(64 * 1024, 0x42);
			for (uint32_t i = 0; i <= (uint32_t)tf::cTFTotalTextureFormats; i++)
			{
				if (in_format_set((tf)i))
					continue;
				const bool res = t.transcode_image_level(buf.data(), 1024, (tf)i);
				expect_caller_error(s_file, s_func);
				if (res)
					case_fail("format %u accepted", i);
			}
			for (uint8_t b : buf)
				if (b != 0x42)
				{
					case_fail("an unsupported format wrote the output");
					break;
				}
			case_end();
		}

		// Block formats: pitch below the blocks per row, a buffer one block too small (tight and padded pitch).
		for (tf fmt : { tf::cTFBC7_RGBA, tf::cTFBC1_RGB, tf::cTFETC2_RGBA, tf::cTFASTC_LDR_4x4_RGBA, tf::cTFETC2_EAC_R11 })
		{
			out_spec b;
			b.m_fmt = fmt;
			b.m_pitch = nbx - 1;
			misuse((std::string("pitch_below_blocks/") + fmt_name(fmt)).c_str(), j, b, 1);
			b.m_pitch = 0;
			b.m_units = nbx * nby - 1;
			misuse((std::string("small_buffer/") + fmt_name(fmt)).c_str(), j, b, 1);
			b.m_pitch = nbx + 2;
			b.m_units = (nby - 1) * (nbx + 2) + nbx - 1;
			misuse((std::string("small_buffer_pitch/") + fmt_name(fmt)).c_str(), j, b, 1);
		}
		// Uncompressed: the buffer one pixel short of the extent written (default, clipped and wider pitches; fewer rows).
		for (tf fmt : { tf::cTFRGBA32, tf::cTFRGB565, tf::cTFBGR565, tf::cTFRGBA4444 })
		{
			const uint32_t w = j.w(), h = j.h();
			struct lay { const char* m_pName; uint32_t m_pitch, m_rows; };
			const lay lays[] = { { "default", 0, 0 }, { "narrow", w - 9, 0 }, { "wide", w + 5, 0 }, { "short", 0, h - 7 }, { "tall", w + 1, h + 9 } };
			for (const lay& l : lays)
			{
				out_spec u;
				u.m_fmt = fmt;
				u.m_pitch = l.m_pitch;
				u.m_rows = l.m_rows;
				const uint32_t pitch = l.m_pitch ? l.m_pitch : w, out_rows = basisu::minimum(h, l.m_rows ? l.m_rows : h);
				u.m_units = out_rows * pitch - 1;
				misuse((std::string("small_buffer/") + fmt_name(fmt) + "/" + l.m_pName).c_str(), j, u, 1);
			}
		}
		// PVRTC1: a non-tight pitch, a too small buffer (caller errors); a non power of 2 size (a quiet false).
		if (pP)
		{
			for (tf fmt : { tf::cTFPVRTC1_4_RGB, tf::cTFPVRTC1_4_RGBA })
			{
				out_spec p;
				p.m_fmt = fmt;
				p.m_pitch = pP->nbx() + 1;
				p.m_units = (pP->nbx() + 1) * pP->nby();
				misuse((std::string("pvrtc1_pitch_wide/") + fmt_name(fmt)).c_str(), *pP, p, 1);
				p.m_pitch = pP->nbx() - 1;
				p.m_units = 0;
				misuse((std::string("pvrtc1_pitch_narrow/") + fmt_name(fmt)).c_str(), *pP, p, 1);
				p.m_pitch = 0;
				p.m_units = pP->nbx() * pP->nby() - 1;
				misuse((std::string("pvrtc1_small_buffer/") + fmt_name(fmt)).c_str(), *pP, p, 1);
				p.m_units = 0;
				misuse((std::string("pvrtc1_npot/") + fmt_name(fmt)).c_str(), j, p, 0);
			}
		}
		// An invalid libjpeg_decode_method: a caller error for every decoder (Wuffs ignores a valid one), checked before any decode or write.
		for (jpeg_decoder dec : { jpeg_decoder::cWuffs, jpeg_decoder::cLibJPEG })
		{
			const loaded* pM = find_loaded("k23_64x48.jpg", dec);
			if (!pM)
				continue;
			for (int v : { 3, 77, -1 })
			{
				out_spec m;
				m.m_fmt = tf::cTFBC7_RGBA;
				m.m_method = (libjpeg_decode_method)v;
				misuse((std::string("libjpeg_method/") + std::to_string(v) + "/" + dec_name(dec)).c_str(), *pM, m, 1);
				m.m_fmt = tf::cTFRGBA32;
				misuse((std::string("libjpeg_method/") + std::to_string(v) + "/" + dec_name(dec) + "/RGBA32").c_str(), *pM, m, 1);
			}
		}
		// Swizzle: each slot at -2 and 6 (outside [-1, 5]) is a caller error for every kind of format, including slots the format doesn't store
		// (e.g. swizzle_a on BC4, swizzle_b on BC5), and on images with and without alpha.
		for (tf fmt : { tf::cTFBC4_R, tf::cTFBC5_RG, tf::cTFBC1_RGB, tf::cTFBC7_RGBA, tf::cTFRGBA32, tf::cTFPVRTC1_4_RGB })
		{
			const loaded* pIn = is_pvrtc1(fmt) ? pP : &j;
			if (!pIn)
				continue;
			for (uint32_t slot = 0; slot < 4; slot++)
				for (int v : { -2, 6 })
				{
					out_spec cs;
					cs.m_fmt = fmt;
					cs.m_sw[slot] = v;
					misuse((std::string("swizzle/") + fmt_name(fmt) + "/" + "rgba"[slot] + "_" + std::to_string(v)).c_str(), *pIn, cs, 1);
				}
		}
		if (pA)
		{
			out_spec cs;
			cs.m_fmt = tf::cTFBC5_RG;
			cs.m_sw[0] = 99;
			misuse("swizzle/BC5_RG/r_99_alpha_image", *pA, cs, 1);
		}

		// get_swizzled_has_alpha(): not initialized, and each slot out of range: false and exactly one caller-error record.
		if (case_begin("image/misuse/get_swizzled_has_alpha"))
		{
			image_transcoder un;
			if (un.get_swizzled_has_alpha())
				case_fail("true before init()");
			expect_caller_error(s_file, "get_swizzled_has_alpha", 1, 1);
			const loaded& in = pA ? *pA : j;
			image_transcoder t;
			if (!t.init(in.m_data.data(), in.m_data.size_u32(), in.m_pFile->m_fmt, in.m_dec))
				case_fail("init() failed");
			for (uint32_t slot = 0; slot < 4; slot++)
				for (int v : { -2, 6, 1000 })
				{
					int sw[4] = { -1, -1, -1, -1 };
					sw[slot] = v;
					if (t.get_swizzled_has_alpha(sw[0], sw[1], sw[2], sw[3]))
						case_fail("slot %u = %i: true", slot, v);
					expect_caller_error(s_file, "get_swizzled_has_alpha", 1, 1);
				}
			case_end();
		}
	}
	// =============================================================================================
	// image/mip/...: the mipmap chain ("3D API": image_transcoder::get_mip_chain_info() + transcode_mip_chain()).
	// The oracle below is written from the documented pipeline with plain loops and its own tables (long double), independently of the inl:
	// RGBA32 raster (transcode_image_level()) -> swizzle -> Y flip -> div4 fix-up -> box chain (8-bit, fold-in) -> normalize (output only). Every level of
	// every format must equal ref_xc() (the single-level reference encoder) of the oracle's level, byte for byte.
	// =============================================================================================
	static const char* const s_mip_funcs = "get_mip_chain_info|transcode_mip_chain";

	// The separable filter (image_mip_filter cCR4) as documented: output (x, y) = the 2D sum of wx * wy * value over source texels
	// (2x - 1 + i, 2y - 1 + j), each clamped to the edge, in int64 (sRGB channels in 16-bit linear), plus half, then floor-divided by 2^8 and
	// clamped to [0, max]. One rounding, no separable passes (the library's are exact, so the sums agree).
	static void orc_cr4(const mimg& a, mimg& b, uint32_t mask)
	{
		static const int64_t w[4] = { -1, 9, 9, -1 };
		const int n = 4, shift = 8;
		const mip_tabs& T = mtabs();
		b.init(basisu::maximum<uint32_t>(1, a.w / 2), basisu::maximum<uint32_t>(1, a.h / 2));
		for (uint32_t y = 0; y < b.h; y++)
			for (uint32_t x = 0; x < b.w; x++)
				for (uint32_t c = 0; c < 4; c++)
				{
					const bool srgb = ((mask >> c) & 1) != 0;
					int64_t sum = (int64_t)1 << (shift - 1);
					for (int j = 0; j < n; j++)
						for (int i = 0; i < n; i++)
						{
							const int sx = basisu::clamp<int>((int)(2 * x) + 1 - n / 2 + i, 0, (int)a.w - 1);
							const int sy = basisu::clamp<int>((int)(2 * y) + 1 - n / 2 + j, 0, (int)a.h - 1);
							const uint32_t v = a.at(sx, sy)[c];
							sum += w[i] * w[j] * (int64_t)(srgb ? T.to16[v] : v);
						}
					const int64_t q = (sum < 0) ? 0 : basisu::minimum<int64_t>(sum >> shift, srgb ? 65535 : 255);
					b.at(x, y)[c] = (uint8_t)(srgb ? T.to8((uint32_t)q) : (uint32_t)q);
				}
	}

	// The oracle chain of p on the raster rgba (w x h, file alpha). out: the ENCODED levels (normalized below level 0 with cNormalizeXYZ). *pAlpha: the
	// swizzled image's alpha (the alpha-to-opaque gate).
	static void orc_chain(const bytes& rgba, uint32_t w, uint32_t h, bool file_alpha, const image_mip_params& p, std::vector<mimg>& out, bool* pAlpha)
	{
		int e[4];
		for (uint32_t i = 0; i < 4; i++)
			e[i] = (p.m_swizzle[i] >= 0) ? p.m_swizzle[i] : (int)i;
		if (pAlpha)
			*pAlpha = ref_swizzled_has_alpha(e, file_alpha);

		mimg v;
		v.init(w, h);
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++)
			{
				const uint8_t* s = &rgba[((size_t)(p.m_y_flip ? (h - 1 - y) : y) * w + x) * 4];
				const uint8_t src[6] = { s[0], s[1], s[2], s[3], 0, 255 };
				for (uint32_t c = 0; c < 4; c++)
					v.at(x, y)[c] = src[e[c]];
			}

		mimg m0 = v;
		if ((p.m_div4_mode != image_mip0_div4_mode::cNone) && ((w & 3) || (h & 3)))
		{
			const uint32_t W4 = (w + 3) / 4 * 4, H4 = (h + 3) / 4 * 4;
			m0.init(W4, H4);
			for (uint32_t y = 0; y < H4; y++)
				for (uint32_t x = 0; x < W4; x++)
				{
					uint32_t sx, sy;
					if (p.m_div4_mode == image_mip0_div4_mode::cReplicate)
					{
						sx = basisu::minimum(x, w - 1);
						sy = basisu::minimum(y, h - 1);
					}
					else
					{
						sx = (uint32_t)floor((x + 0.5) * w / W4);
						sy = (uint32_t)floor((y + 0.5) * h / H4);
					}
					memcpy(m0.at(x, y), v.at(sx, sy), 4);
				}
		}

		uint32_t lw = m0.w, lh = m0.h, levels = 1;
		while ((basisu::maximum(lw, lh) > p.m_smallest_dimension) && ((!p.m_max_levels) || (levels < p.m_max_levels)))
		{
			lw = basisu::maximum<uint32_t>(1, lw / 2);
			lh = basisu::maximum<uint32_t>(1, lh / 2);
			levels++;
		}

		std::vector<mimg> raw(levels);
		raw[0] = m0;
		for (uint32_t k = 1; k < levels; k++)
		{
			if (p.m_filter == image_mip_filter::cBox)
				orc_box(raw[k - 1], raw[k], p.m_srgb_mask);
			else
				orc_cr4(raw[k - 1], raw[k], p.m_srgb_mask);
		}

		out = raw;
		if (p.m_fixup == image_mip_fixup::cNormalizeXYZ)
			for (uint32_t k = 1; k < levels; k++)
				for (size_t i = 0; i < (size_t)raw[k].w * raw[k].h; i++)
					orc_normalize(&raw[k].px[i * 4], &out[k].px[i * 4], p.m_srgb_mask);
	}

	// Runs the chain of p into guarded buffers prefilled with fill (the exact sizes get_mip_chain_info() reports). Fails the case if a guard was written.
	static bool run_chain(const image_transcoder& t, const image_mip_params& p, uint8_t fill, std::vector<bytes>& outs)
	{
		outs.clear();
		image_mip_chain_info info;
		if (!t.get_mip_chain_info(p, info))
			return false;
		std::vector<guarded> g(info.m_total_levels);
		std::vector<image_mip_level_dst> d(info.m_total_levels);
		for (uint32_t k = 0; k < info.m_total_levels; k++)
		{
			g[k].init(info.m_levels[k].m_size_in_bytes, fill);
			d[k].m_pData = g[k].data();
			d[k].m_size_in_blocks_or_pixels = info.m_levels[k].m_size_in_blocks_or_pixels;
		}
		const bool ok = t.transcode_mip_chain(p, d.data(), info.m_total_levels);
		outs.resize(info.m_total_levels);
		for (uint32_t k = 0; k < info.m_total_levels; k++)
		{
			if (!g[k].guard_ok())
				case_fail("%s: level %u: wrote past its %u bytes", fmt_name(p.m_fmt), k, info.m_levels[k].m_size_in_bytes);
			outs[k] = g[k].payload();
		}
		return ok;
	}

	static std::string mip_params_str(const image_mip_params& p)
	{
		return basisu::string_format("fmt %s flags 0x%X swizzle %i,%i,%i,%i flip %u div4 %u smallest %u max %u mask %u fixup %u filter %u", fmt_name(p.m_fmt), p.m_decode_flags,
			p.m_swizzle[0], p.m_swizzle[1], p.m_swizzle[2], p.m_swizzle[3], p.m_y_flip, (uint32_t)p.m_div4_mode, p.m_smallest_dimension, p.m_max_levels, p.m_srgb_mask, (uint32_t)p.m_fixup,
			(uint32_t)p.m_filter);
	}

	// The chain of p (every format in fmts) on in equals the oracle level by level; the info matches the oracle's sizes, basis_compute_transcoded_image_size_in_bytes()
	// and out_units(); every byte is written (two fills); with no div4 fix-up and no flip, level 0 equals transcode_image_level(). PVRTC1 at a non-power-of-2
	// level 0: a quiet false from both calls. Returns false if anything failed.
	static bool expect_chain(const loaded& in, image_mip_params p, const tf* pFmts, uint32_t num_fmts, bool two_fills = true)
	{
		std::vector<mimg> lv;
		bool alpha = false;
		orc_chain(in.m_rgba, in.w(), in.h(), in.alpha(), p, lv, &alpha);

		image_transcoder t;
		if (!t.init(in.m_data.data(), in.m_data.size_u32(), in.m_pFile->m_fmt, in.m_dec))
		{
			case_fail("init() failed");
			return false;
		}

		bool all_ok = true;
		for (uint32_t fi = 0; fi < num_fmts; fi++)
		{
			const tf fmt = pFmts[fi];
			p.m_fmt = fmt;
			const std::string ps = mip_params_str(p);
			image_mip_chain_info info;
			const bool info_ok = t.get_mip_chain_info(p, info);

			if (is_pvrtc1(fmt) && ((!basisu::is_pow2(lv[0].w)) || (!basisu::is_pow2(lv[0].h))))
			{
				image_mip_level_dst d = { nullptr, 0 };
				if ((info_ok) || (info.m_total_levels) || (t.transcode_mip_chain(p, &d, 1)))
				{
					case_fail("%s: PVRTC1 at %ux%u (not a power of 2) accepted", ps.c_str(), lv[0].w, lv[0].h);
					all_ok = false;
				}
				continue;
			}
			if ((!info_ok) || (info.m_total_levels != lv.size()))
			{
				case_fail("%s: get_mip_chain_info() %u, %u levels, the oracle %u", ps.c_str(), info_ok, info.m_total_levels, (uint32_t)lv.size());
				all_ok = false;
				continue;
			}
			uint64_t total = 0;
			for (uint32_t k = 0; k < info.m_total_levels; k++)
			{
				const image_mip_level_info& l = info.m_levels[k];
				const uint32_t units = out_units(fmt, lv[k].w, lv[k].h);
				if ((l.m_width != lv[k].w) || (l.m_height != lv[k].h) || (l.m_num_blocks_x != (lv[k].w + 3) / 4) || (l.m_num_blocks_y != (lv[k].h + 3) / 4) ||
					(l.m_size_in_blocks_or_pixels != units) || (l.m_size_in_bytes != units * unit_bytes(fmt)) ||
					(l.m_size_in_bytes != basis_compute_transcoded_image_size_in_bytes(fmt, l.m_width, l.m_height)))
				{
					case_fail("%s: level %u info %ux%u blocks %ux%u units %u bytes %u, expected %ux%u units %u", ps.c_str(), k, l.m_width, l.m_height, l.m_num_blocks_x,
						l.m_num_blocks_y, l.m_size_in_blocks_or_pixels, l.m_size_in_bytes, lv[k].w, lv[k].h, units);
					all_ok = false;
				}
				total += l.m_size_in_bytes;
			}
			if (total != info.m_total_size_in_bytes)
			{
				case_fail("%s: m_total_size_in_bytes %llu, the levels add up to %llu", ps.c_str(), (unsigned long long)info.m_total_size_in_bytes, (unsigned long long)total);
				all_ok = false;
			}

			std::vector<bytes> outs, outs2;
			if (!run_chain(t, p, 0xCD, outs))
			{
				case_fail("%s: transcode_mip_chain() failed", ps.c_str());
				all_ok = false;
				continue;
			}
			if (two_fills)
			{
				if (!run_chain(t, p, 0x31, outs2))
				{
					case_fail("%s: the second transcode_mip_chain() failed", ps.c_str());
					all_ok = false;
				}
				else
					for (uint32_t k = 0; k < outs.size(); k++)
						expect_all_written(basisu::string_format("%s level %u", ps.c_str(), k).c_str(), outs[k], outs2[k], outs[k].size());
			}

			for (uint32_t k = 0; k < outs.size(); k++)
			{
				loaded L;
				L.m_info.m_width = lv[k].w;
				L.m_info.m_height = lv[k].h;
				L.m_info.m_has_alpha = alpha;
				L.m_rgba = lv[k].px;
				out_spec s;
				s.m_fmt = fmt;
				s.m_flags = p.m_decode_flags;
				bytes ref;
				if (!ref_xc(L, s, 0xCD, ref))
				{
					case_fail("%s: level %u: the reference encode failed", ps.c_str(), k);
					all_ok = false;
					continue;
				}
				if (!same(outs[k], ref))
				{
					case_fail("%s: level %u (%ux%u) differs from the oracle at byte %u of %u", ps.c_str(), k, lv[k].w, lv[k].h, (uint32_t)first_diff(outs[k], ref), (uint32_t)ref.size());
					all_ok = false;
				}
			}

			// Level 0 == the 2D API (no fix-up, no flip: the 2D API has no flip).
			if ((!p.m_y_flip) && (info.m_levels[0].m_width == in.w()) && (info.m_levels[0].m_height == in.h()))
			{
				out_spec s;
				s.m_fmt = fmt;
				s.m_flags = p.m_decode_flags;
				memcpy(s.m_sw, p.m_swizzle, sizeof(s.m_sw));
				bytes out2d;
				if ((!do_xc(t, in, s, 0xCD, out2d)) || (!same(out2d, outs[0])))
				{
					case_fail("%s: level 0 differs from transcode_image_level()", ps.c_str());
					all_ok = false;
				}
			}
		}
		return all_ok;
	}

	// An input made in memory (a PNG, through the same miniz the encoder uses): owns its src_file and name.
	struct synth_input
	{
		std::string m_name;
		src_file m_file;
		loaded m_l;
	};

	static std::unique_ptr<synth_input> make_png_input(const char* pName, uint32_t w, uint32_t h, const bytes& rgba, uint32_t chans = 4)
	{
		std::unique_ptr<synth_input> si(new synth_input);
		si->m_name = pName;
		si->m_file.m_pName = si->m_name.c_str();
		si->m_file.m_fmt = image_format::cPNG;
		si->m_file.m_w = w;
		si->m_file.m_h = h;
		si->m_file.m_comps = (int)chans;
		loaded& l = si->m_l;
		l.m_pFile = &si->m_file;
		l.m_dec = jpeg_decoder::cWuffs;
		l.m_id = si->m_name + "@wuffs";

		bytes px((size_t)w * h * chans);
		for (size_t i = 0; i < (size_t)w * h; i++)
			for (uint32_t c = 0; c < chans; c++)
				px[i * chans + c] = rgba[i * 4 + c];
		size_t len = 0;
		void* pPNG = buminiz::tdefl_write_image_to_png_file_in_memory_ex(px.data(), (int)w, (int)h, (int)chans, &len, 1, false);
		if (!pPNG)
			return si;
		l.m_data.resize(len);
		memcpy(l.m_data.data(), pPNG, len);
		free(pPNG);

		if (get_image_info(l.m_data.data(), l.m_data.size_u32(), image_format::cPNG, l.m_info, jpeg_decoder::cWuffs))
		{
			image_transcoder t;
			if (t.init(l.m_data.data(), l.m_data.size_u32(), image_format::cPNG, jpeg_decoder::cWuffs))
			{
				l.m_rgba.resize((size_t)w * h * 4);
				l.m_ok = t.transcode_image_level(l.m_rgba.data(), w * h, tf::cTFRGBA32) && (l.m_rgba == rgba || chans != 4);
			}
		}
		return si;
	}

	struct mip_rng
	{
		uint64_t m_s;
		explicit mip_rng(uint64_t s) : m_s(s * 0x9E3779B97F4A7C15ULL + 1) { }
		uint32_t next() { m_s ^= m_s << 13; m_s ^= m_s >> 7; m_s ^= m_s << 17; return (uint32_t)(m_s >> 32); }
	};

	static bytes random_rgba(uint32_t w, uint32_t h, uint64_t seed)
	{
		mip_rng r(seed);
		bytes b((size_t)w * h * 4);
		for (auto& v : b)
			v = (uint8_t)r.next();
		return b;
	}

	// The named parameter sets of image/mip/xcode.
	static image_mip_params mip_pset(uint32_t i, const char** ppName)
	{
		image_mip_params p;
		switch (i)
		{
		case 0: *ppName = "default"; break;
		case 1: *ppName = "swz_flip_rep"; p.m_swizzle[0] = 2; p.m_swizzle[1] = 0; p.m_swizzle[2] = cImageSwizzleOne; p.m_swizzle[3] = 1; p.m_y_flip = true;
			p.m_div4_mode = image_mip0_div4_mode::cReplicate; p.m_srgb_mask = 10; break;
		case 2: *ppName = "point_lim_hq"; p.m_div4_mode = image_mip0_div4_mode::cPointResample; p.m_srgb_mask = cImageMipSRGBMaskRGBA; p.m_smallest_dimension = 4; p.m_max_levels = 3;
			p.m_swizzle[2] = cImageSwizzleZero; p.m_decode_flags = cDecodeFlagsHighQuality; break;
		case 3: *ppName = "renorm"; p.m_fixup = image_mip_fixup::cNormalizeXYZ; p.m_srgb_mask = cImageMipSRGBMaskNone; p.m_swizzle[3] = cImageSwizzleOne; p.m_y_flip = true; break;
		case 4: *ppName = "renorm_srgb_a2o"; p.m_fixup = image_mip_fixup::cNormalizeXYZ; p.m_srgb_mask = cImageMipSRGBMaskRGBA;
			p.m_decode_flags = cDecodeFlagsTranscodeAlphaDataToOpaqueFormats; p.m_div4_mode = image_mip0_div4_mode::cPointResample; break;
		default: *ppName = "a2o_g_into_a"; p.m_swizzle[3] = 1; p.m_decode_flags = cDecodeFlagsTranscodeAlphaDataToOpaqueFormats | cDecodeFlagsBC7ExactOpaqueAlpha;
			p.m_div4_mode = image_mip0_div4_mode::cReplicate; p.m_max_levels = 2; break;
		}
		return p;
	}
	const uint32_t NUM_MIP_PSETS = 6;

	// image/mip/info_sweep: get_mip_chain_info() on every size 1..70 x 1..70 (and some large ones), every format, div4 mode, smallest dimension and level cap,
	// against an independent level rule and basis_compute_transcoded_image_size_in_bytes().
	static void check_mip_info_sweep()
	{
		if ((!case_begin("image/mip/info_sweep")) || (skip_no_png()))
			return;
		std::vector<std::pair<uint32_t, uint32_t>> sizes;
		for (uint32_t h = 1; h <= 70; h++)
			for (uint32_t w = 1; w <= 70; w++)
				sizes.push_back(std::make_pair(w, h));
		static const uint32_t s_big[][2] = { { 16384, 1 }, { 1, 16384 }, { 16384, 3 }, { 4097, 3 }, { 1023, 5 }, { 2, 8191 } };
		for (const auto& b : s_big)
			sizes.push_back(std::make_pair(b[0], b[1]));
		static const uint32_t s_smallest[] = { 1, 2, 4, 5, 16384 };
		static const uint32_t s_maxl[] = { 0, 1, 3 };
		static const image_mip0_div4_mode s_modes[] = { image_mip0_div4_mode::cNone, image_mip0_div4_mode::cReplicate, image_mip0_div4_mode::cPointResample };
		uint64_t calls = 0;
		for (const auto& sz : sizes)
		{
			const uint32_t W = sz.first, H = sz.second;
			bytes px((size_t)W * H * 4, 0);
			std::unique_ptr<synth_input> si = make_png_input("sweep", W, H, px, 3);
			image_transcoder t;
			if (!t.init(si->m_l.m_data.data(), si->m_l.m_data.size_u32(), image_format::cPNG, jpeg_decoder::cWuffs))
			{
				case_fail("%ux%u: init() failed", W, H);
				continue;
			}
			for (tf fmt : g_formats)
				for (image_mip0_div4_mode m : s_modes)
					for (uint32_t sm : s_smallest)
						for (uint32_t ml : s_maxl)
						{
							image_mip_params p;
							p.m_fmt = fmt;
							p.m_div4_mode = m;
							p.m_smallest_dimension = sm;
							p.m_max_levels = ml;
							image_mip_chain_info info;
							const bool ok = t.get_mip_chain_info(p, info);
							calls++;
							uint32_t w = W, h = H;
							if ((m != image_mip0_div4_mode::cNone) && ((w & 3) || (h & 3)))
							{
								w = (w + 3) / 4 * 4;
								h = (h + 3) / 4 * 4;
							}
							if (is_pvrtc1(fmt) && ((!basisu::is_pow2(w)) || (!basisu::is_pow2(h))))
							{
								if ((ok) || (info.m_total_levels))
									case_fail("%ux%u %s: PVRTC1 non-power-of-2 accepted", W, H, fmt_name(fmt));
								continue;
							}
							uint32_t n = 1;
							std::vector<std::pair<uint32_t, uint32_t>> lv;
							lv.push_back(std::make_pair(w, h));
							while ((basisu::maximum(w, h) > sm) && ((!ml) || (n < ml)))
							{
								w = basisu::maximum<uint32_t>(1, w / 2);
								h = basisu::maximum<uint32_t>(1, h / 2);
								lv.push_back(std::make_pair(w, h));
								n++;
							}
							if ((!ok) || (info.m_total_levels != n))
							{
								case_fail("%ux%u %s div4 %u smallest %u max %u: ok %u, %u levels, expected %u", W, H, fmt_name(fmt), (uint32_t)m, sm, ml, ok, info.m_total_levels, n);
								continue;
							}
							uint64_t total = 0;
							for (uint32_t k = 0; k < n; k++)
							{
								const image_mip_level_info& l = info.m_levels[k];
								const uint32_t bytes_exp = basis_compute_transcoded_image_size_in_bytes(fmt, lv[k].first, lv[k].second);
								if ((l.m_width != lv[k].first) || (l.m_height != lv[k].second) || (l.m_size_in_bytes != bytes_exp) ||
									(l.m_size_in_blocks_or_pixels != out_units(fmt, l.m_width, l.m_height)))
								{
									case_fail("%ux%u %s div4 %u: level %u is %ux%u %u bytes, expected %ux%u %u bytes", W, H, fmt_name(fmt), (uint32_t)m, k, l.m_width, l.m_height,
										l.m_size_in_bytes, lv[k].first, lv[k].second, bytes_exp);
									break;
								}
								total += bytes_exp;
							}
							bool zero = true;
							for (uint32_t k = n; k < (uint32_t)cImageMaxMipLevels; k++)
								zero = zero && (!info.m_levels[k].m_width) && (!info.m_levels[k].m_size_in_bytes);
							if ((total != info.m_total_size_in_bytes) || (!zero))
								case_fail("%ux%u %s: total %llu (expected %llu) or unused levels not zeroed", W, H, fmt_name(fmt), (unsigned long long)info.m_total_size_in_bytes,
									(unsigned long long)total);
						}
			if (case_failed())
				break;
		}
		if (g_opts.m_verbose)
			printf("  %llu get_mip_chain_info() calls\n", (unsigned long long)calls);
		case_end();
	}

	static const char* const s_mip_xcode_inputs[] = { "k23_64x48.jpg", "k23_64x48_gray.jpg", "k23_101x147_prog.jpg", "k23_2x3.jpg", "k23_7x1.jpg", "k23_61x37_rgba.png",
		"k23_61x37_la.png", "k23_32x32_rgba.png", "k23_5x3_rgba.png", "k23_1x1_rgba.png", "k23_1x8_rgba.png", "k23_16x2_rgba.png", "k23_64x48_lossy_alpha.webp",
		"apng_8x8_subframe.png", "jli_k23_101x147.jpg", "jli_k23_101x147_xyb.jpg" };

	static void check_mip_xcode()
	{
		const uint32_t num_fmts = (uint32_t)(sizeof(g_formats) / sizeof(g_formats[0]));
		for (const auto& lp : g_loaded)
		{
			const loaded& in = *lp;
			bool listed = false;
			for (const char* pN : s_mip_xcode_inputs)
				listed = listed || (!strcmp(pN, in.m_pFile->m_pName));
			if (!listed)
				continue;
			for (uint32_t pi = 0; pi < NUM_MIP_PSETS; pi++)
			{
				const char* pName = "";
				const image_mip_params p = mip_pset(pi, &pName);
				if (!case_begin("image/mip/xcode/%s/%s", in.m_id.c_str(), pName))
					continue;
				if (!in.m_ok)
					case_fail("the input couldn't be prepared");
				else
					expect_chain(in, p, g_formats, num_fmts);
				case_end();
			}
		}
	}

	// image/mip/synthetic/<w>x<h>: random RGBA PNGs of edge sizes, every format, two parameter sets.
	static void check_mip_synthetic()
	{
		static const uint32_t s_sizes[][2] = { { 1, 1 }, { 2, 1 }, { 1, 2 }, { 3, 3 }, { 5, 7 }, { 7, 5 }, { 1, 13 }, { 13, 1 }, { 6, 10 }, { 10, 6 }, { 17, 31 },
			{ 33, 9 }, { 9, 33 }, { 2, 67 }, { 64, 64 }, { 63, 65 }, { 4, 4 }, { 8, 2 } };
		const uint32_t num_fmts = (uint32_t)(sizeof(g_formats) / sizeof(g_formats[0]));
		uint32_t seed = 100;
		for (const auto& sz : s_sizes)
		{
			seed++;
			if ((!case_begin("image/mip/synthetic/%ux%u", sz[0], sz[1])) || (skip_no_png()))
				continue;
			std::unique_ptr<synth_input> si = make_png_input("synth", sz[0], sz[1], random_rgba(sz[0], sz[1], seed));
			if (!si->m_l.m_ok)
				case_fail("the input couldn't be prepared");
			else
			{
				static const uint32_t s_psets[] = { 0, 1, 2, 4 };
				for (uint32_t pi : s_psets)
				{
					const char* pName = "";
					expect_chain(si->m_l, mip_pset(pi, &pName), g_formats, num_fmts, false);
				}
			}
			case_end();
		}
	}

	// Named equivalences of the contract.
	static void check_mip_equiv()
	{
		const tf s_rgba[] = { tf::cTFRGBA32 };

		// Solid in, solid out (cNone), every mask.
		if ((case_begin("image/mip/solid")) && (!skip_no_png()))
		{
			static const uint32_t s_sz[][2] = { { 7, 5 }, { 1, 9 }, { 33, 17 }, { 64, 1 } };
			uint32_t seed = 7;
			for (const auto& sz : s_sz)
			{
				mip_rng r(seed++);
				const uint32_t col = r.next();
				bytes px((size_t)sz[0] * sz[1] * 4);
				for (size_t i = 0; i < px.size(); i++)
					px[i] = (uint8_t)(col >> ((i & 3) * 8));
				std::unique_ptr<synth_input> si = make_png_input("solid", sz[0], sz[1], px);
				image_transcoder t;
				if ((!si->m_l.m_ok) || (!t.init(si->m_l.m_data.data(), si->m_l.m_data.size_u32(), image_format::cPNG)))
				{
					case_fail("the input couldn't be prepared");
					continue;
				}
				for (uint32_t mask = 0; mask < 16; mask++)
				{
					image_mip_params p;
					p.m_srgb_mask = mask;
					std::vector<bytes> outs;
					if (!run_chain(t, p, 0xCD, outs))
						case_fail("%ux%u mask %u: failed", sz[0], sz[1], mask);
					for (const bytes& o : outs)
						for (size_t i = 0; i < o.size(); i++)
							if (o[i] != px[i & 3])
							{
								case_fail("%ux%u mask %u: a level isn't the solid color", sz[0], sz[1], mask);
								i = o.size();
							}
				}
			}
			case_end();
		}

		// A pixel-doubled image: level 1 == the original (RGBA32), and its BC7 level 1 == the 2D transcode of the original.
		if ((case_begin("image/mip/doubled")) && (!skip_no_png()))
		{
			const uint32_t w = 13, h = 9;
			const bytes o = random_rgba(w, h, 99);
			bytes d((size_t)w * h * 16);
			for (uint32_t y = 0; y < h * 2; y++)
				for (uint32_t x = 0; x < w * 2; x++)
					memcpy(&d[((size_t)y * w * 2 + x) * 4], &o[((size_t)(y / 2) * w + x / 2) * 4], 4);
			std::unique_ptr<synth_input> so = make_png_input("orig", w, h, o), sd = make_png_input("doubled", w * 2, h * 2, d);
			image_transcoder tdbl, torig;
			if ((!sd->m_l.m_ok) || (!so->m_l.m_ok) || (!tdbl.init(sd->m_l.m_data.data(), sd->m_l.m_data.size_u32(), image_format::cPNG)) ||
				(!torig.init(so->m_l.m_data.data(), so->m_l.m_data.size_u32(), image_format::cPNG)))
				case_fail("the inputs couldn't be prepared");
			else
			{
				image_mip_params p;
				std::vector<bytes> outs;
				if ((!run_chain(tdbl, p, 0xCD, outs)) || (outs.size() < 2) || (!(outs[1] == o)))
					case_fail("RGBA32 level 1 of the doubled image isn't the original");
				p.m_fmt = tf::cTFBC7_RGBA;
				out_spec s;
				s.m_fmt = tf::cTFBC7_RGBA;
				bytes ref;
				if ((!run_chain(tdbl, p, 0xCD, outs)) || (outs.size() < 2) || (!do_xc(torig, so->m_l, s, 0xCD, ref)) || (!(outs[1] == ref)))
					case_fail("BC7 level 1 of the doubled image isn't the original's BC7");
			}
			case_end();
		}

		// A pre-flipped PNG == m_y_flip, for heights 1..9 that aren't multiples of 4 too, every div4 mode (point resampling commutes with the flip).
		if ((case_begin("image/mip/flip_png")) && (!skip_no_png()))
		{
			static const uint32_t s_w[] = { 1, 5, 8 };
			static const tf s_f[] = { tf::cTFRGBA32, tf::cTFBC1_RGB, tf::cTFETC2_RGBA };
			for (uint32_t w : s_w)
				for (uint32_t h = 1; h <= 9; h++)
				{
					const bytes o = random_rgba(w, h, w * 100 + h);
					bytes f(o.size());
					for (uint32_t y = 0; y < h; y++)
						memcpy(&f[(size_t)y * w * 4], &o[(size_t)(h - 1 - y) * w * 4], (size_t)w * 4);
					std::unique_ptr<synth_input> so = make_png_input("o", w, h, o), sf = make_png_input("f", w, h, f);
					image_transcoder to, tf_;
					if ((!so->m_l.m_ok) || (!sf->m_l.m_ok) || (!to.init(so->m_l.m_data.data(), so->m_l.m_data.size_u32(), image_format::cPNG)) ||
						(!tf_.init(sf->m_l.m_data.data(), sf->m_l.m_data.size_u32(), image_format::cPNG)))
					{
						case_fail("the inputs couldn't be prepared");
						continue;
					}
					for (uint32_t m = 0; m < 3; m++)
						for (tf fmt : s_f)
						{
							image_mip_params p;
							p.m_fmt = fmt;
							p.m_div4_mode = (image_mip0_div4_mode)m;
							std::vector<bytes> a, b;
							const bool ok_b = run_chain(tf_, p, 0xCD, b);
							p.m_y_flip = true;
							const bool ok_a = run_chain(to, p, 0xCD, a);
							if ((!ok_a) || (!ok_b) || (a != b))
								case_fail("%ux%u div4 %u %s: the flipped chain differs from the pre-flipped PNG's", w, h, m, fmt_name(fmt));
						}
				}
			case_end();
		}

		// Every sRGB average of two codes (a 2x2 box of a,a,b,b; 512x512: all 65536 pairs, per channel), mask 15 and 0, vs the oracle.
		if ((case_begin("image/mip/srgb_pairs")) && (!skip_no_png()))
		{
			const uint32_t w = 512, h = 512;
			bytes px((size_t)w * h * 4);
			for (uint32_t by = 0; by < 256; by++)
				for (uint32_t bx = 0; bx < 256; bx++)
					for (uint32_t yy = 0; yy < 2; yy++)
						for (uint32_t xx = 0; xx < 2; xx++)
						{
							uint8_t* p = &px[((size_t)(by * 2 + yy) * w + bx * 2 + xx) * 4];
							const uint8_t a = (uint8_t)bx, b = (uint8_t)by;
							p[0] = yy ? b : a;		// a,a / b,b
							p[1] = xx ? b : a;		// a,b / a,b
							p[2] = (xx ^ yy) ? b : a;	// a,b / b,a
							p[3] = (xx & yy) ? b : a;	// 3 a, 1 b
						}
			std::unique_ptr<synth_input> si = make_png_input("pairs", w, h, px);
			if (!si->m_l.m_ok)
				case_fail("the input couldn't be prepared");
			else
				for (uint32_t mask = 0; mask <= 15; mask += 15)
				{
					image_mip_params p;
					p.m_srgb_mask = mask;
					p.m_max_levels = 3;
					expect_chain(si->m_l, p, s_rgba, 1, false);
				}
			case_end();
		}

		// cNormalizeXYZ on random texels (and the near-zero vectors), linear and sRGB masks, vs the oracle.
		if ((case_begin("image/mip/normalize")) && (!skip_no_png()))
		{
			const uint32_t w = 256, h = 256;
			bytes px = random_rgba(w, h, 4242);
			for (uint32_t i = 0; i < 64; i++)	// gray texels around 127/128: |s| below 1/16 -> copied
				for (uint32_t c = 0; c < 3; c++)
					px[(size_t)i * 4 + c] = (uint8_t)(126 + (i + c) % 4);
			std::unique_ptr<synth_input> si = make_png_input("normals", w, h, px);
			if (!si->m_l.m_ok)
				case_fail("the input couldn't be prepared");
			else
			{
				static const tf s_f[] = { tf::cTFRGBA32, tf::cTFBC5_RG, tf::cTFBC7_RGBA };
				for (uint32_t mask = 0; mask < 16; mask += 5)
				{
					image_mip_params p;
					p.m_fixup = image_mip_fixup::cNormalizeXYZ;
					p.m_srgb_mask = mask;
					expect_chain(si->m_l, p, s_f, 3, false);
				}
			}
			case_end();
		}
	}

	// image/mip/thread/<input>: cDecodeFlagsAllowJobPool with pools of 2 and 16 threads == serial, and the pool was used (PVRTC1: only from 2 bands of
	// 4096 blocks, encode_pvrtc1_parallel()'s rule: the 512x256 WebP).
	static void check_mip_thread()
	{
		static const uint32_t s_threads[] = { 2, 16 };
		static const tf s_fmts[] = { tf::cTFBC7_RGBA, tf::cTFETC1_RGB, tf::cTFASTC_LDR_4x4_RGBA, tf::cTFBC1_RGB, tf::cTFPVRTC1_4_RGBA, tf::cTFRGBA32 };
		std::vector<std::unique_ptr<basisu::job_pool>> job_pools;
		std::vector<std::unique_ptr<counting_pool>> pools;
		for (const auto& lp : g_loaded)
		{
			const loaded& in = *lp;
			if (strcmp(in.m_pFile->m_pName, "k23_256x128.jpg") && strcmp(in.m_pFile->m_pName, "k23_512x256_alpha.webp"))
				continue;
			if (!case_begin("image/mip/thread/%s", in.m_id.c_str()))
				continue;
			image_transcoder t;
			if ((!in.m_ok) || (!t.init(in.m_data.data(), in.m_data.size_u32(), in.m_pFile->m_fmt, in.m_dec)))
			{
				case_fail("the input couldn't be prepared");
				case_end();
				continue;
			}
			if (!pools.size())
				for (uint32_t th : s_threads)
				{
					job_pools.emplace_back(new basisu::job_pool(th));
					pools.emplace_back(new counting_pool(*job_pools.back()));
				}
			for (tf fmt : s_fmts)
				for (uint32_t pi = 0; pi < 2; pi++)
				{
					image_mip_params p;
					p.m_fmt = fmt;
					if (pi)
					{
						p.m_swizzle[0] = 1; p.m_swizzle[1] = 2; p.m_swizzle[2] = 0; p.m_y_flip = true; p.m_fixup = image_mip_fixup::cNormalizeXYZ; p.m_srgb_mask = 0;
					}
					std::vector<bytes> serial;
					if (!run_chain(t, p, 0xCD, serial))
					{
						case_fail("%s: the serial chain failed", fmt_name(fmt));
						continue;
					}
					p.m_decode_flags = cDecodeFlagsAllowJobPool;
					for (uint32_t i = 0; i < pools.size(); i++)
					{
						const uint64_t before = pools[i]->m_tasks;
						std::vector<bytes> thr;
						bool ok;
						{
							basisu::transcoder_job_pool_scope scope(pools[i].get());
							ok = run_chain(t, p, 0xCD, thr);
						}
						const uint64_t tasks = pools[i]->m_tasks - before;
						if ((!ok) || (thr != serial))
							case_fail("%s set %u, %u threads: the threaded chain differs from the serial one", fmt_name(fmt), pi, s_threads[i]);
						if ((fmt != tf::cTFRGBA32) && (!tasks) && ((!is_pvrtc1(fmt)) || (in.nbx() * in.nby() >= 2 * 4096)))
							case_fail("%s, %u threads: no tasks were queued", fmt_name(fmt), s_threads[i]);
						if ((fmt == tf::cTFRGBA32) && (tasks))
							case_fail("RGBA32, %u threads: %u tasks queued", s_threads[i], (uint32_t)tasks);
					}
				}
			case_end();
		}
	}

	// image/mip/misuse/<rule> and image/mip/corrupt/<input>: false, nothing written (every level's buffer keeps its fill), the expected caller-error records.
	static void check_mip_misuse()
	{
		const loaded* pJ = find_loaded("k23_64x48.jpg", jpeg_decoder::cWuffs);
		if (!pJ)
			pJ = find_loaded("k23_64x48.jpg", jpeg_decoder::cLibJPEG);
		if (!pJ)
			pJ = find_loaded("k23_64x48_d1.jxl", jpeg_decoder::cLibJXL);
		if ((!pJ) || (!pJ->m_ok))
			return;
		const loaded& j = *pJ;

		// tweak(p, info, dst, n): breaks one thing. records: the Debug caller-error records expected (0: a quiet false).
		// expect_info_fail: true for parameter misuse rules (get_mip_chain_info() must fail and clear info), false for output/buffer-only rules.
		auto misuse = [&](const char* pRule, uint32_t records, bool expect_info_fail, const std::function<void(image_mip_params&, std::vector<image_mip_level_dst>&, uint32_t&, bool&)>& tweak)
		{
			if (!case_begin("image/mip/misuse/%s", pRule))
				return;
			image_transcoder t;
			if (!t.init(j.m_data.data(), j.m_data.size_u32(), j.m_pFile->m_fmt, j.m_dec))
				case_fail("init() failed");
			image_mip_params p;
			p.m_fmt = tf::cTFBC7_RGBA;
			image_mip_chain_info info;
			if (!t.get_mip_chain_info(p, info))
				case_fail("the valid info failed");
			std::vector<guarded> g(info.m_total_levels + 1);
			std::vector<image_mip_level_dst> d(info.m_total_levels + 1);
			for (uint32_t k = 0; k <= info.m_total_levels; k++)
			{
				const uint32_t bytes_k = (k < info.m_total_levels) ? info.m_levels[k].m_size_in_bytes : 1024;
				g[k].init(bytes_k, 0x42);
				d[k].m_pData = g[k].data();
				d[k].m_size_in_blocks_or_pixels = (k < info.m_total_levels) ? info.m_levels[k].m_size_in_blocks_or_pixels : 64;
			}
			uint32_t n = info.m_total_levels;
			bool uninit = false;
			tweak(p, d, n, uninit);
			if (uninit)
				t.clear();
			const bool res = t.transcode_mip_chain(p, d.size() ? d.data() : nullptr, n);
			expect_caller_error(s_file, s_mip_funcs, records, records);
			bool untouched = true;
			for (const guarded& gg : g)
				untouched = untouched && gg.untouched();
			if ((res) || (!untouched))
				case_fail("accepted (%u), or wrote a level", res);
			// The info call with the same params: must fail (cleared) iff expect_info_fail.
			if (!uninit)
			{
				image_mip_chain_info i2;
				i2.m_total_levels = 7;
				const bool info_ok = t.get_mip_chain_info(p, i2);
				expect_caller_error(s_file, s_mip_funcs, expect_info_fail ? records : 0, expect_info_fail ? records : 0);
				if (info_ok != !expect_info_fail)
					case_fail("get_mip_chain_info() returned %u, expected %u", (unsigned)info_ok, (unsigned)!expect_info_fail);
				if ((!info_ok) && (i2.m_total_levels != 0))
					case_fail("get_mip_chain_info() failed without clearing the info (m_total_levels=%u)", i2.m_total_levels);
			}
			// A valid call on the same object afterwards works.
			if (!uninit)
			{
				image_mip_params v;
				v.m_fmt = tf::cTFBC7_RGBA;
				std::vector<bytes> outs;
				if (!run_chain(t, v, 0xCD, outs))
					case_fail("a valid call after the misuse failed");
			}
			case_end();
		};

		typedef std::vector<image_mip_level_dst> dv;
		misuse("not_initialized", 1, true, [](image_mip_params&, dv&, uint32_t&, bool& u) { u = true; });
		misuse("bad_format", 1, true, [](image_mip_params& p, dv&, uint32_t&, bool&) { p.m_fmt = tf::cTFBC6H; });
		misuse("bad_format_value", 1, true, [](image_mip_params& p, dv&, uint32_t&, bool&) { p.m_fmt = (tf)200; });
		misuse("swizzle_6", 1, true, [](image_mip_params& p, dv&, uint32_t&, bool&) { p.m_swizzle[3] = 6; });
		misuse("swizzle_m2", 1, true, [](image_mip_params& p, dv&, uint32_t&, bool&) { p.m_swizzle[0] = -2; });
		misuse("div4_mode", 1, true, [](image_mip_params& p, dv&, uint32_t&, bool&) { p.m_div4_mode = (image_mip0_div4_mode)3; });
		misuse("fixup", 1, true, [](image_mip_params& p, dv&, uint32_t&, bool&) { p.m_fixup = (image_mip_fixup)2; });
		misuse("filter", 1, true, [](image_mip_params& p, dv&, uint32_t&, bool&) { p.m_filter = (image_mip_filter)2; });
		misuse("srgb_mask_16", 1, true, [](image_mip_params& p, dv&, uint32_t&, bool&) { p.m_srgb_mask = 16; });
		misuse("smallest_0", 1, true, [](image_mip_params& p, dv&, uint32_t&, bool&) { p.m_smallest_dimension = 0; });
		misuse("num_levels_more", 1, false, [](image_mip_params&, dv&, uint32_t& n, bool&) { n++; });
		misuse("num_levels_less", 1, false, [](image_mip_params&, dv&, uint32_t& n, bool&) { n--; });
		misuse("null_array", 1, false, [](image_mip_params&, dv& d, uint32_t&, bool&) { d.clear(); });
		misuse("null_level", 1, false, [](image_mip_params&, dv& d, uint32_t& n, bool&) { d[n - 1].m_pData = nullptr; });
		misuse("small_level", 1, false, [](image_mip_params&, dv& d, uint32_t&, bool&) { d[2].m_size_in_blocks_or_pixels--; });
		misuse("overlap", 1, false, [](image_mip_params&, dv& d, uint32_t& n, bool&) { d[n - 1].m_pData = static_cast<uint8_t*>(d[1].m_pData) + 8; });
		misuse("pvrtc1_npot", 0, true, [](image_mip_params& p, dv&, uint32_t&, bool&) { p.m_fmt = tf::cTFPVRTC1_4_RGBA; });

		// get_mip_chain_info() on an uninitialized object.
		if (case_begin("image/mip/misuse/info_not_initialized"))
		{
			image_transcoder t;
			image_mip_params p;
			image_mip_chain_info info;
			info.m_total_levels = 5;
			if (t.get_mip_chain_info(p, info) || info.m_total_levels)
				case_fail("accepted, or didn't clear the info");
			expect_caller_error(s_file, s_mip_funcs);
			case_end();
		}

		// A 3x3 image with PVRTC1: replicate / point make it 4x4 (valid), cNone is a quiet false.
		if ((case_begin("image/mip/misuse/pvrtc1_3x3_div4")) && (!skip_no_png()))
		{
			std::unique_ptr<synth_input> si = make_png_input("p3", 3, 3, random_rgba(3, 3, 5));
			const tf f[] = { tf::cTFPVRTC1_4_RGB, tf::cTFPVRTC1_4_RGBA };
			for (uint32_t m = 0; m < 3; m++)
			{
				image_mip_params p;
				p.m_div4_mode = (image_mip0_div4_mode)m;
				if (!si->m_l.m_ok)
					case_fail("the input couldn't be prepared");
				else
					expect_chain(si->m_l, p, f, 2);	// m == 0: expects the quiet false
			}
			case_end();
		}

		// Corrupt files: init() succeeds (the header is intact), the chain fails, nothing written.
		for (const auto& lp : g_loaded)
		{
			const loaded& in = *lp;
			const char* pN = in.m_pFile->m_pName;
			if (strcmp(pN, "k23_64x48.jpg") && strcmp(pN, "k23_64x48_prog.jpg") && strcmp(pN, "k23_61x37_rgba.png") && strcmp(pN, "k23_64x48_lossy_alpha.webp") &&
				strcmp(pN, "k23_256x256_d1.jxl") && strcmp(pN, "k23_64x48_alpha_d1.jxl"))
				continue;
			for (uint32_t mode = 0; mode < 2; mode++)
			{
				if ((mode == 1) && (in.m_pFile->m_fmt != image_format::cJPEG))
					continue;
				if (!case_begin("image/mip/corrupt/%s/%s", in.m_id.c_str(), mode ? "garbage_before_eoi" : "truncated"))
					continue;
				bytes data = in.m_data;
				if (mode == 0)
					data.resize(data.size() * 6 / 10);
				else
				{
					// 16 bytes of garbage before the final EOI marker (libjpeg: "extraneous data", a warning = an error here).
					bytes junk(16, 0x5A);
					data.insert(data.size() - 2, junk.data(), junk.size());
				}
				image_transcoder t;
				if (!t.init(data.data(), data.size_u32(), in.m_pFile->m_fmt, in.m_dec))
					case_fail("init() failed (the header is intact)");
				else
				{
					static const tf s_f[] = { tf::cTFRGBA32, tf::cTFBC7_RGBA, tf::cTFPVRTC1_4_RGBA };
					for (tf fmt : s_f)
					{
						image_mip_params p;
						p.m_fmt = fmt;
						p.m_div4_mode = image_mip0_div4_mode::cPointResample;
						image_mip_chain_info info;
						if (!t.get_mip_chain_info(p, info))
							continue;	// PVRTC1 at a non-power-of-2 size
						std::vector<guarded> g(info.m_total_levels);
						std::vector<image_mip_level_dst> d(info.m_total_levels);
						for (uint32_t k = 0; k < info.m_total_levels; k++)
						{
							g[k].init(info.m_levels[k].m_size_in_bytes, 0x42);
							d[k].m_pData = g[k].data();
							d[k].m_size_in_blocks_or_pixels = info.m_levels[k].m_size_in_blocks_or_pixels;
						}
						const bool res = t.transcode_mip_chain(p, d.data(), info.m_total_levels);
						bool untouched = true;
						for (const guarded& gg : g)
							untouched = untouched && gg.untouched();
						const bool must_fail = (mode == 0) || (in.m_dec == jpeg_decoder::cLibJPEG);
						if (res && must_fail)
							case_fail("%s: the corrupt file was accepted", fmt_name(fmt));
						if ((!res) && (!untouched))
							case_fail("%s: failed but wrote a level", fmt_name(fmt));
						if (g_opts.m_verbose && (mode == 1) && (in.m_dec == jpeg_decoder::cWuffs))
							printf("  %s %s garbage before EOI on Wuffs: %s\n", in.m_id.c_str(), fmt_name(fmt), res ? "accepted" : "rejected");
					}
				}
				case_end();
			}
		}
	}

	// image/mip/filter/...: the separable mip filter (image_mip_filter cCR4).
	// image/mip/pitch/...: image_mip_level_dst::m_row_pitch_in_blocks_or_pixels (0 = tight, the default). rows: every level with pitch = row, row + 1,
	// row + 5 (blocks, or pixels for uncompressed formats), the buffer exactly (rows - 1) * pitch + row: each row equals the tight chain's (run_chain(),
	// pitch 0), the padding and the guard bytes are untouched; box and cr4; block formats and uncompressed (61x37: odd widths at every level, so the
	// uncompressed writer's partial last block column is clipped to the level's width). misuse/<rule>: a pitch below the row by 1, above the maximum
	// (32768 pixels / 8192 blocks), PVRTC1 with a wider pitch, a buffer 1 unit short of the pitched extent: caller errors (Debug: one record), nothing
	// written to any level.
	static void check_mip_pitch()
	{
		const loaded* pIn = find_loaded("k23_61x37_rgba.png", jpeg_decoder::cWuffs);
		const loaded* pPot = find_loaded("k23_32x32_rgba.png", jpeg_decoder::cWuffs);

		// The level's row and rows in pitch units.
		auto units = [](const image_mip_level_info& l, tf fmt, uint32_t& row, uint32_t& rows)
		{
			const bool unc = basis_transcoder_format_is_uncompressed(fmt);
			row = unc ? l.m_width : l.m_num_blocks_x;
			rows = unc ? l.m_height : l.m_num_blocks_y;
		};

		if ((case_begin("image/mip/pitch/rows")) && (!skip_no_png()))
		{
			image_transcoder t;
			if ((!pIn) || (!pIn->m_ok) || (!t.init(pIn->m_data.data(), pIn->m_data.size_u32(), image_format::cPNG)))
				case_fail("the input couldn't be prepared");
			else
			{
				const tf s_f[] = { tf::cTFRGBA32, tf::cTFRGB565, tf::cTFRGBA4444, tf::cTFBC7_RGBA, tf::cTFBC1_RGB, tf::cTFBC4_R, tf::cTFETC2_RGBA, tf::cTFASTC_4x4_RGBA };
				for (const image_mip_filter filt : { image_mip_filter::cBox, image_mip_filter::cCR4 })
					for (const tf fmt : s_f)
					{
						image_mip_params p;
						p.m_fmt = fmt;
						p.m_filter = filt;
						image_mip_chain_info info;
						std::vector<bytes> tight;
						if ((!t.get_mip_chain_info(p, info)) || (!run_chain(t, p, 0xCD, tight)))
						{
							case_fail("%s: the tight chain failed", fmt_name(fmt));
							continue;
						}
						const uint32_t bpb = basis_get_bytes_per_block_or_pixel(fmt);
						for (const uint32_t extra : { 0U, 1U, 5U })
						{
							std::vector<guarded> g(info.m_total_levels);
							std::vector<image_mip_level_dst> d(info.m_total_levels);
							for (uint32_t k = 0; k < info.m_total_levels; k++)
							{
								uint32_t row, rows;
								units(info.m_levels[k], fmt, row, rows);
								const uint32_t pitch = row + extra;
								const uint32_t n = (rows - 1) * pitch + row;
								g[k].init((size_t)n * bpb, 0xA5);
								d[k].m_pData = g[k].data();
								d[k].m_size_in_blocks_or_pixels = n;
								d[k].m_row_pitch_in_blocks_or_pixels = pitch;
							}
							if (!t.transcode_mip_chain(p, d.data(), info.m_total_levels))
							{
								case_fail("%s filter %u, pitch row + %u: failed", fmt_name(fmt), (uint32_t)filt, extra);
								continue;
							}
							for (uint32_t k = 0; k < info.m_total_levels; k++)
							{
								uint32_t row, rows;
								units(info.m_levels[k], fmt, row, rows);
								const size_t pitch_b = (size_t)(row + extra) * bpb, row_b = (size_t)row * bpb;
								bool rows_ok = true, pad_ok = g[k].guard_ok();
								for (uint32_t r = 0; r < rows; r++)
								{
									if (memcmp(g[k].data() + r * pitch_b, tight[k].data() + r * row_b, row_b))
										rows_ok = false;
									if (r + 1 < rows)
										for (size_t i = row_b; i < pitch_b; i++)
											if (g[k].data()[r * pitch_b + i] != 0xA5)
												pad_ok = false;
								}
								if ((!rows_ok) || (!pad_ok))
									case_fail("%s filter %u, pitch row + %u, level %u: rows %s, padding/guard %s", fmt_name(fmt), (uint32_t)filt, extra, k,
										rows_ok ? "ok" : "DIFFER from the tight chain", pad_ok ? "ok" : "WRITTEN");
							}
						}
					}
			}
			case_end();
		}

		// rule: tweak(d, info, fmt) breaks one level's pitch or size. The buffers are sized for what the tweaked fields claim, plus a guard.
		auto misuse = [&](const char* pRule, const loaded* pL, tf fmt, const std::function<void(std::vector<image_mip_level_dst>&, const image_mip_chain_info&)>& tweak)
		{
			if (!case_begin("image/mip/pitch/misuse/%s", pRule))
				return;
			if (skip_no_png())
				return;
			image_transcoder t;
			image_mip_params p;
			p.m_fmt = fmt;
			image_mip_chain_info info;
			if ((!pL) || (!pL->m_ok) || (!t.init(pL->m_data.data(), pL->m_data.size_u32(), image_format::cPNG)) || (!t.get_mip_chain_info(p, info)))
			{
				case_fail("the input couldn't be prepared");
				case_end();
				return;
			}
			const uint32_t bpb = basis_get_bytes_per_block_or_pixel(fmt);
			std::vector<image_mip_level_dst> d(info.m_total_levels);
			for (uint32_t k = 0; k < info.m_total_levels; k++)
				d[k].m_size_in_blocks_or_pixels = info.m_levels[k].m_size_in_blocks_or_pixels;
			tweak(d, info);
			std::vector<guarded> g(info.m_total_levels);
			for (uint32_t k = 0; k < info.m_total_levels; k++)
			{
				g[k].init((size_t)d[k].m_size_in_blocks_or_pixels * bpb, 0x42);
				d[k].m_pData = g[k].data();
			}
			const bool res = t.transcode_mip_chain(p, d.data(), info.m_total_levels);
			expect_caller_error(s_file, s_mip_funcs);
			bool untouched = true;
			for (const guarded& gg : g)
				untouched = untouched && gg.untouched();
			if (res || (!untouched))
				case_fail("accepted (%u), or wrote a level", res);
			case_end();
		};
		typedef std::vector<image_mip_level_dst> dv;
		typedef const image_mip_chain_info ci;
		const tf B = tf::cTFBC7_RGBA, U = tf::cTFRGBA32;
		misuse("narrow_by_1_blocks", pIn, B, [&](dv& d, ci& i) { uint32_t r, n; units(i.m_levels[0], B, r, n); d[0].m_row_pitch_in_blocks_or_pixels = r - 1; });
		misuse("narrow_by_1_pixels", pIn, U, [&](dv& d, ci& i) { uint32_t r, n; units(i.m_levels[1], U, r, n); d[1].m_row_pitch_in_blocks_or_pixels = r - 1; });
		misuse("too_wide_blocks", pIn, B, [&](dv& d, ci&) { d[0].m_row_pitch_in_blocks_or_pixels = 8193; d[0].m_size_in_blocks_or_pixels = 8193 * 10; });
		misuse("too_wide_pixels", pIn, U, [&](dv& d, ci&) { d[0].m_row_pitch_in_blocks_or_pixels = 32769; d[0].m_size_in_blocks_or_pixels = 32769 * 37; });
		misuse("huge_pitch", pIn, U, [&](dv& d, ci&) { d[2].m_row_pitch_in_blocks_or_pixels = 0xFFFFFFFFU; });
		misuse("short_by_1_blocks", pIn, B, [&](dv& d, ci& i) {
			uint32_t r, n; units(i.m_levels[0], B, r, n); d[0].m_row_pitch_in_blocks_or_pixels = r + 3; d[0].m_size_in_blocks_or_pixels = (n - 1) * (r + 3) + r - 1; });
		misuse("short_by_1_pixels", pIn, U, [&](dv& d, ci& i) {
			uint32_t r, n; units(i.m_levels[1], U, r, n); d[1].m_row_pitch_in_blocks_or_pixels = r + 7; d[1].m_size_in_blocks_or_pixels = (n - 1) * (r + 7) + r - 1; });
		misuse("pvrtc1_wider", pPot, tf::cTFPVRTC1_4_RGBA, [&](dv& d, ci& i) { d[0].m_row_pitch_in_blocks_or_pixels = i.m_levels[0].m_num_blocks_x + 1; d[0].m_size_in_blocks_or_pixels *= 4; });

		// The same rules on the LAST level (1x1: a pitch can't be narrower than its 1-unit row).
		misuse("last_too_wide_blocks", pIn, B, [&](dv& d, ci& i) { const uint32_t k = i.m_total_levels - 1; d[k].m_row_pitch_in_blocks_or_pixels = 8193; d[k].m_size_in_blocks_or_pixels = 8193; });
		misuse("last_too_wide_pixels", pIn, U, [&](dv& d, ci& i) { const uint32_t k = i.m_total_levels - 1; d[k].m_row_pitch_in_blocks_or_pixels = 32769; d[k].m_size_in_blocks_or_pixels = 32769; });
		misuse("last_huge_pitch", pIn, U, [&](dv& d, ci& i) { d[i.m_total_levels - 1].m_row_pitch_in_blocks_or_pixels = 0xFFFFFFFFU; });
		misuse("last_short_by_1_blocks", pIn, B, [&](dv& d, ci& i) { d[i.m_total_levels - 1].m_size_in_blocks_or_pixels--; });
		misuse("last_short_by_1_pixels_pitched", pIn, U, [&](dv& d, ci& i) {
			const uint32_t k = i.m_total_levels - 1;	// one row: the pitched extent is the row (1 pixel); 0 given
			uint32_t r, n; units(i.m_levels[k], U, r, n); d[k].m_row_pitch_in_blocks_or_pixels = r + 4; d[k].m_size_in_blocks_or_pixels = (n - 1) * (r + 4) + r - 1; });
		// (PVRTC1 with a wider pitch on the last level: image/mip/pitch/pvrtc1_smallest.)

		// PVRTC1's smallest level (1x1): stored as the 2x2 block minimum (m_size_in_blocks_or_pixels 4), but its row is m_num_blocks_x = 1. PVRTC1 is
		// always tight: a pitch of 1 (= the row) is accepted and equals the tight chain; 2 (the stored width) and 3 are caller errors, nothing written.
		if ((case_begin("image/mip/pitch/pvrtc1_smallest")) && (!skip_no_png()))
		{
			image_transcoder t;
			image_mip_params p;
			p.m_fmt = tf::cTFPVRTC1_4_RGBA;
			image_mip_chain_info info;
			std::vector<bytes> tight;
			if ((!pPot) || (!pPot->m_ok) || (!t.init(pPot->m_data.data(), pPot->m_data.size_u32(), image_format::cPNG)) || (!t.get_mip_chain_info(p, info)) ||
				(!run_chain(t, p, 0xCD, tight)))
				case_fail("the input couldn't be prepared");
			else
			{
				const uint32_t last = info.m_total_levels - 1;
				const image_mip_level_info& ll = info.m_levels[last];
				if ((ll.m_width != 1) || (ll.m_height != 1) || (ll.m_num_blocks_x != 1) || (ll.m_num_blocks_y != 1) || (ll.m_size_in_blocks_or_pixels != 4))
					case_fail("the 1x1 level: %ux%u, %ux%u blocks, %u stored (expected 1x1, 1x1, 4)", ll.m_width, ll.m_height, ll.m_num_blocks_x, ll.m_num_blocks_y, ll.m_size_in_blocks_or_pixels);
				for (const uint32_t pitch : { 1U, 2U, 3U })
				{
					std::vector<guarded> g(info.m_total_levels);
					std::vector<image_mip_level_dst> d(info.m_total_levels);
					for (uint32_t k = 0; k < info.m_total_levels; k++)
					{
						g[k].init((size_t)info.m_levels[k].m_size_in_bytes * 2, 0xA5);
						d[k].m_pData = g[k].data();
						d[k].m_size_in_blocks_or_pixels = info.m_levels[k].m_size_in_blocks_or_pixels * 2;
						d[k].m_row_pitch_in_blocks_or_pixels = (k == last) ? pitch : 0;
					}
					const bool res = t.transcode_mip_chain(p, d.data(), info.m_total_levels);
					if (pitch == 1)
					{
						// Each level's buffer is twice its size: every byte past the tight level (and the guard bytes) must be untouched.
						bool same = res;
						for (uint32_t k = 0; (k < info.m_total_levels) && same; k++)
							same = (memcmp(g[k].data(), tight[k].data(), tight[k].size()) == 0) && g[k].range_is_fill(tight[k].size(), g[k].m_buf.size());
						if (!same)
							case_fail("pitch 1 (= the row) on the 1x1 level: failed, differs from the tight chain, or wrote past it");
					}
					else
					{
						expect_caller_error(s_file, s_mip_funcs);
						bool untouched = true;
						for (const guarded& gg : g)
							untouched = untouched && gg.untouched();
						if (res || (!untouched))
							case_fail("pitch %u on the 1x1 level: accepted (%u), or wrote a level", pitch, res);
					}
				}
			}
			case_end();
		}

		// image/mip/pitch/pool/<input>: pitched levels (row + 3; PVRTC1: the row) through the job pool (2 and 16 threads, cDecodeFlagsAllowJobPool) on
		// the 512x256 WebP (large enough that the block encoders run in bands: tasks are queued, PVRTC1 too) == the serial tight chain's rows, the
		// padding untouched; with y_flip, and with y_flip + each div4 mode on the 61x37 PNG (a fix-up, no banding at that size).
		{
			const loaded* pBig = find_loaded("k23_512x256_alpha.webp", jpeg_decoder::cWuffs);
			static const uint32_t s_threads[] = { 2, 16 };
			std::vector<std::unique_ptr<basisu::job_pool>> job_pools;
			std::vector<std::unique_ptr<counting_pool>> pools;
			for (uint32_t th : s_threads)
			{
				job_pools.emplace_back(new basisu::job_pool(th));
				pools.emplace_back(new counting_pool(*job_pools.back()));
			}
			struct pset { const loaded* m_pL; const char* m_pName; bool m_flip; image_mip0_div4_mode m_div4; bool m_band; };
			const pset s_sets[] = { { pBig, "512x256", false, image_mip0_div4_mode::cNone, true }, { pBig, "512x256_flip", true, image_mip0_div4_mode::cNone, true },
				{ pIn, "61x37_flip_div4_replicate", true, image_mip0_div4_mode::cReplicate, false }, { pIn, "61x37_flip_div4_point", true, image_mip0_div4_mode::cPointResample, false },
				{ pIn, "61x37_div4_point", false, image_mip0_div4_mode::cPointResample, false } };
			static const tf s_f[] = { tf::cTFBC7_RGBA, tf::cTFETC1_RGB, tf::cTFASTC_4x4_RGBA, tf::cTFBC1_RGB, tf::cTFPVRTC1_4_RGBA, tf::cTFRGBA32, tf::cTFRGB565 };
			for (const pset& ps : s_sets)
			{
				if (!case_begin("image/mip/pitch/pool/%s", ps.m_pName))
					continue;
				if (skip_no_png())
					continue;
				image_transcoder t;
				if ((!ps.m_pL) || (!ps.m_pL->m_ok) || (!t.init(ps.m_pL->m_data.data(), ps.m_pL->m_data.size_u32(), ps.m_pL->m_pFile->m_fmt, ps.m_pL->m_dec)))
				{
					case_fail("the input couldn't be prepared");
					case_end();
					continue;
				}
				for (const image_mip_filter filt : { image_mip_filter::cBox, image_mip_filter::cCR4 })
				{
					const char* pFilt = (filt == image_mip_filter::cCR4) ? "cr4" : "box";
					for (tf fmt : s_f)
					{
						if ((!g_opts.full()) && (filt == image_mip_filter::cCR4) && ps.m_band &&
							(fmt != tf::cTFBC7_RGBA) && (fmt != tf::cTFBC1_RGB) && (fmt != tf::cTFASTC_4x4_RGBA) && (fmt != tf::cTFRGBA32))
							continue;
						image_mip_params p;
						p.m_fmt = fmt;
						p.m_filter = filt;
						p.m_y_flip = ps.m_flip;
						p.m_div4_mode = ps.m_div4;
						image_mip_chain_info info;
						std::vector<bytes> tight;
						// Only PVRTC1 at a non-power-of-2 level 0 (61x37, or 64x40 after a div4 mode) may be refused; any other refusal (or that one accepted) fails.
						uint32_t w0 = t.get_width(), h0 = t.get_height();
						if (ps.m_div4 != image_mip0_div4_mode::cNone)
						{
							w0 = (w0 + 3) & ~3U;
							h0 = (h0 + 3) & ~3U;
						}
						const bool want_refused = is_pvrtc1(fmt) && (((w0 & (w0 - 1)) != 0) || ((h0 & (h0 - 1)) != 0));
						const bool info_ok = t.get_mip_chain_info(p, info);
						if (info_ok == want_refused)
						{
							case_fail("%s (%s): get_mip_chain_info() %s (%ux%u level 0)", fmt_name(fmt), pFilt, info_ok ? "accepted a PVRTC1 non-power-of-2 chain" : "failed", w0, h0);
							continue;
						}
						if (!info_ok)
							continue;	// PVRTC1 at a non-power-of-2 size: refused, as expected
						if (!run_chain(t, p, 0xCD, tight))
						{
							case_fail("%s (%s): the serial tight chain failed", fmt_name(fmt), pFilt);
							continue;
						}
						const bool pvrtc1 = is_pvrtc1(fmt);
						const uint32_t extra = pvrtc1 ? 0 : 3;
						const uint32_t bpb = basis_get_bytes_per_block_or_pixel(fmt);
						p.m_decode_flags = cDecodeFlagsAllowJobPool;
						for (uint32_t pi = 0; pi < pools.size(); pi++)
						{
							std::vector<guarded> g(info.m_total_levels);
							std::vector<image_mip_level_dst> d(info.m_total_levels);
							for (uint32_t k = 0; k < info.m_total_levels; k++)
							{
								uint32_t row, rows;
								units(info.m_levels[k], fmt, row, rows);
								const uint32_t pitch = row + extra;
								// PVRTC1: the pitch is the row (= tight), the level its whole size (the 2x2 block minimum included).
								const uint32_t n = pvrtc1 ? info.m_levels[k].m_size_in_blocks_or_pixels : ((rows - 1) * pitch + row);
								g[k].init((size_t)n * bpb, 0xA5);
								d[k].m_pData = g[k].data();
								d[k].m_size_in_blocks_or_pixels = n;
								d[k].m_row_pitch_in_blocks_or_pixels = pitch;
							}
							const uint64_t before = pools[pi]->m_tasks;
							bool ok;
							{
								basisu::transcoder_job_pool_scope scope(pools[pi].get());
								ok = t.transcode_mip_chain(p, d.data(), info.m_total_levels);
							}
							const uint64_t tasks = pools[pi]->m_tasks - before;
							if (!ok)
							{
								case_fail("%s (%s), %u threads: the pitched chain failed", fmt_name(fmt), pFilt, s_threads[pi]);
								continue;
							}
							if (ps.m_band && (!basis_transcoder_format_is_uncompressed(fmt)) && (!tasks))
								case_fail("%s (%s), %u threads: no tasks were queued (the pool wasn't used)", fmt_name(fmt), pFilt, s_threads[pi]);
							for (uint32_t k = 0; k < info.m_total_levels; k++)
							{
								if (pvrtc1)
								{
									if ((g[k].payload() != tight[k]) || (!g[k].guard_ok()))
										case_fail("%s (%s), %u threads, level %u: differs from the serial tight chain, or wrote past it", fmt_name(fmt), pFilt, s_threads[pi], k);
									continue;
								}
								uint32_t row, rows;
								units(info.m_levels[k], fmt, row, rows);
								const size_t pitch_b = (size_t)(row + extra) * bpb, row_b = (size_t)row * bpb;
								bool rows_ok = true, pad_ok = g[k].guard_ok();
								for (uint32_t r = 0; r < rows; r++)
								{
									if (memcmp(g[k].data() + r * pitch_b, tight[k].data() + r * row_b, row_b))
										rows_ok = false;
									if (r + 1 < rows)
										for (size_t i = row_b; i < pitch_b; i++)
											if (g[k].data()[r * pitch_b + i] != 0xA5)
												pad_ok = false;
								}
								if ((!rows_ok) || (!pad_ok))
									case_fail("%s (%s), %u threads, level %u: rows %s, padding/guard %s", fmt_name(fmt), pFilt, s_threads[pi], k,
										rows_ok ? "ok" : "DIFFER from the serial tight chain", pad_ok ? "ok" : "WRITTEN");
							}
						}
					}
				}
				case_end();
			}
		}

		// PVRTC1 with the row as the pitch (allowed, = tight) equals the tight chain.
		if ((case_begin("image/mip/pitch/pvrtc1_row")) && (!skip_no_png()))
		{
			image_transcoder t;
			image_mip_params p;
			p.m_fmt = tf::cTFPVRTC1_4_RGBA;
			image_mip_chain_info info;
			std::vector<bytes> tight;
			if ((!pPot) || (!pPot->m_ok) || (!t.init(pPot->m_data.data(), pPot->m_data.size_u32(), image_format::cPNG)) || (!t.get_mip_chain_info(p, info)) ||
				(!run_chain(t, p, 0xCD, tight)))
				case_fail("the input couldn't be prepared");
			else
			{
				std::vector<guarded> g(info.m_total_levels);
				std::vector<image_mip_level_dst> d(info.m_total_levels);
				for (uint32_t k = 0; k < info.m_total_levels; k++)
				{
					g[k].init(info.m_levels[k].m_size_in_bytes, 0xA5);
					d[k].m_pData = g[k].data();
					d[k].m_size_in_blocks_or_pixels = info.m_levels[k].m_size_in_blocks_or_pixels;
					d[k].m_row_pitch_in_blocks_or_pixels = info.m_levels[k].m_num_blocks_x;
				}
				if (!t.transcode_mip_chain(p, d.data(), info.m_total_levels))
					case_fail("failed");
				else
					for (uint32_t k = 0; k < info.m_total_levels; k++)
						if ((g[k].payload() != tight[k]) || (!g[k].guard_ok()))
							case_fail("level %u differs from the tight chain, or wrote past it", k);
			}
			case_end();
		}
	}

	static void check_mip_filter()
	{
		const tf s_rgba[] = { tf::cTFRGBA32 };

		// Hand-computed: an 8x1 image (and its 1x8 transpose: the other pass) -> 4 texels. Mask 4 (B sRGB). R: a 255 spike at x = 3; G: a 255/0
		// step (cr4 overshoots to 271 at x = 1: clamped); B: the sRGB spike; A: a 128 spike.
		// x = 1, R: 9 * 255 = 2295 -> (2295 * 16 + 128) >> 8 = 143; x = 2: -255 -> 0. B in linear: 65535 * 9 -> 36863 -> sRGB 198.
		if ((case_begin("image/mip/filter/hand")) && (!skip_no_png()))
		{
			static const uint8_t s_src[4][8] = { { 0, 0, 0, 255, 0, 0, 0, 0 }, { 255, 255, 255, 255, 0, 0, 0, 0 }, { 0, 0, 0, 255, 0, 0, 0, 0 }, { 0, 0, 0, 128, 0, 0, 0, 0 } };
			static const uint8_t s_expect[4][4] = { { 0, 143, 0, 0 }, { 255, 255, 0, 0 }, { 0, 198, 0, 0 }, { 0, 72, 0, 0 } };
			bytes px(8 * 4);
			for (uint32_t i = 0; i < 8; i++)
				for (uint32_t c = 0; c < 4; c++)
					px[i * 4 + c] = s_src[c][i];
			for (uint32_t transpose = 0; transpose < 2; transpose++)
			{
				std::unique_ptr<synth_input> si = make_png_input("hand", transpose ? 1 : 8, transpose ? 8 : 1, px);
				image_transcoder t;
				if ((!si->m_l.m_ok) || (!t.init(si->m_l.m_data.data(), si->m_l.m_data.size_u32(), image_format::cPNG)))
				{
					case_fail("the input couldn't be prepared");
					continue;
				}
				image_mip_params p;
				p.m_filter = image_mip_filter::cCR4;
				p.m_srgb_mask = 4;
				p.m_max_levels = 2;
				std::vector<bytes> outs;
				if ((!run_chain(t, p, 0xCD, outs)) || (outs.size() != 2) || (outs[1].size() != 16))
				{
					case_fail("%s: the chain failed", transpose ? "1x8" : "8x1");
					continue;
				}
				for (uint32_t x = 0; x < 4; x++)
					for (uint32_t c = 0; c < 4; c++)
						if (outs[1][x * 4 + c] != s_expect[c][x])
							case_fail("%s: texel %u channel %u is %u, expected %u", transpose ? "1x8" : "8x1", x, c, outs[1][x * 4 + c], s_expect[c][x]);
			}
			case_end();
		}

		// Hand-computed odd edges: 3x1, 5x1 and 1x3 (the 3x1 transposed). Output x is centered at 2x + 0.5 with clamped taps, so the leftover last
		// column gets only the last output's outer tap: -1/16 (the box would fold it in). Mask 4 (B sRGB).
		// 3x1: R [0 0 255]: -255 -> 0; G [255 0 0]: 8 * 255 -> 128; A [10 20 200]: 8 * 10 + 9 * 20 - 200 = 60 -> (60 + 8) >> 4 = 4; B 0.
		// 5x1: G (spike at 2) x = 0: -255 -> 0, x = 1: 9 * 255 -> 143; A [255 255 255 255 0] x = 1: 17 * 255 = 4335 -> 271 -> 255 (clamped).
		if ((case_begin("image/mip/filter/hand_odd")) && (!skip_no_png()))
		{
			struct odd_case { uint32_t w, h; uint8_t src[4][5]; uint8_t expect[4][2]; };
			static const odd_case s_cases[] =
			{
				{ 3, 1, { { 0, 0, 255 }, { 255, 0, 0 }, { 0, 0, 255 }, { 10, 20, 200 } },
					{ { 0 }, { 128 }, { 0 }, { 4 } } },
				{ 1, 3, { { 0, 0, 255 }, { 255, 0, 0 }, { 0, 0, 255 }, { 10, 20, 200 } },
					{ { 0 }, { 128 }, { 0 }, { 4 } } },
				{ 5, 1, { { 0, 0, 0, 0, 255 }, { 0, 0, 255, 0, 0 }, { 0, 0, 0, 0, 255 }, { 255, 255, 255, 255, 0 } },
					{ { 0, 0 }, { 0, 143 }, { 0, 0 }, { 255, 255 } } },
			};
			for (const odd_case& oc : s_cases)
			{
				const uint32_t n = oc.w * oc.h, dn = basisu::maximum<uint32_t>(1, oc.w / 2) * basisu::maximum<uint32_t>(1, oc.h / 2);
				bytes px((size_t)n * 4);
				for (uint32_t i = 0; i < n; i++)
					for (uint32_t c = 0; c < 4; c++)
						px[i * 4 + c] = oc.src[c][i];
				std::unique_ptr<synth_input> si = make_png_input("hand_odd", oc.w, oc.h, px);
				image_transcoder t;
				if ((!si->m_l.m_ok) || (!t.init(si->m_l.m_data.data(), si->m_l.m_data.size_u32(), image_format::cPNG)))
				{
					case_fail("%ux%u: the input couldn't be prepared", oc.w, oc.h);
					continue;
				}
				image_mip_params p;
				p.m_filter = image_mip_filter::cCR4;
				p.m_srgb_mask = 4;
				p.m_max_levels = 2;
				std::vector<bytes> outs;
				if ((!run_chain(t, p, 0xCD, outs)) || (outs.size() != 2) || (outs[1].size() != dn * 4))
				{
					case_fail("%ux%u: the chain failed", oc.w, oc.h);
					continue;
				}
				for (uint32_t x = 0; x < dn; x++)
					for (uint32_t c = 0; c < 4; c++)
						if (outs[1][x * 4 + c] != oc.expect[c][x])
							case_fail("%ux%u: texel %u channel %u is %u, expected %u", oc.w, oc.h, x, c, outs[1][x * 4 + c], oc.expect[c][x]);
			}
			case_end();
		}

		// The extreme int32 sums: 0/255 patterns aligned to the tap signs in both axes (period 4), mask 15 (every channel in 16-bit linear, so
		// 255 -> 65535). R: 255 where the 2D weight w_i * w_j is positive for the aligned outputs (the largest sum, 65535 * (18^2 + 2^2): clamped to
		// 255); G: where it's negative (the most negative sum, -65535 * 2 * 18 * 2: clamped to 0); B, A: the same two swapped by
		// row parity. Even and odd sizes (the edges clamp into the pattern), every level vs the oracle, RGBA32 and BC7; plus the clamps themselves.
		if ((case_begin("image/mip/filter/worst_sum")) && (!skip_no_png()))
		{
			static const int s_cr4[4] = { -1, 9, 9, -1 };
			static const uint32_t s_sz[][2] = { { 48, 48 }, { 49, 47 }, { 96, 12 } };
			const tf s_f[] = { tf::cTFRGBA32, tf::cTFBC7_RGBA };
			// Mask 15 (every channel in 16-bit linear) and mask 0 (the all-linear int16 path, values as stored: the same clamps).
			for (const uint32_t mask : { (uint32_t)cImageMipSRGBMaskRGBA, (uint32_t)cImageMipSRGBMaskNone })
			{
				const int n = 4;
				const int* w = s_cr4;
				auto pos = [&](uint32_t c) { return w[(c + (uint32_t)(n / 2 - 1)) % (uint32_t)n] > 0; };	// tap t of an aligned output reads 2x + 1 - n / 2 + t
				for (const auto& sz : s_sz)
				{
					bytes px((size_t)sz[0] * sz[1] * 4);
					for (uint32_t y = 0; y < sz[1]; y++)
						for (uint32_t x = 0; x < sz[0]; x++)
						{
							const bool same = pos(x) == pos(y);
							uint8_t* q = &px[((size_t)y * sz[0] + x) * 4];
							q[0] = same ? 255 : 0;
							q[1] = same ? 0 : 255;
							q[2] = (y & 1) ? q[0] : q[1];
							q[3] = (y & 1) ? q[1] : q[0];
						}
					std::unique_ptr<synth_input> si = make_png_input("worst", sz[0], sz[1], px);
					image_transcoder t;
					if ((!si->m_l.m_ok) || (!t.init(si->m_l.m_data.data(), si->m_l.m_data.size_u32(), image_format::cPNG)))
					{
						case_fail("%ux%u: the input couldn't be prepared", sz[0], sz[1]);
						continue;
					}
					image_mip_params p;
					p.m_filter = image_mip_filter::cCR4;
					p.m_srgb_mask = mask;
					expect_chain(si->m_l, p, s_f, 2, false);

					// The aligned interior outputs (x, y multiples of n / 2, away from the edges) hit the clamps: R 255, G 0.
					p.m_fmt = tf::cTFRGBA32;
					p.m_max_levels = 2;
					std::vector<bytes> outs;
					if ((!run_chain(t, p, 0xCD, outs)) || (outs.size() != 2))
					{
						case_fail("%ux%u: the chain failed", sz[0], sz[1]);
						continue;
					}
					const uint32_t dw = sz[0] / 2, dh = sz[1] / 2, step = (uint32_t)n / 2;
					for (uint32_t y = step; y + step < dh; y += step)
						for (uint32_t x = step; x + step < dw; x += step)
						{
							const uint8_t* q = &outs[1][((size_t)y * dw + x) * 4];
							if ((q[0] != 255) || (q[1] != 0))
								case_fail("%ux%u mask %u: aligned output (%u, %u) is R %u G %u, expected 255, 0", sz[0], sz[1], mask, x, y, q[0], q[1]);
						}
				}
			}
			case_end();
		}

		// The default is the box; an explicit cBox is the default, byte for byte; cr4 really differs from it. The values are fixed: cBox 0, cCR4 1
		// (filter value 1 is cr4, byte for byte; 2 and up are caller errors: image/mip/misuse/filter).
		if ((case_begin("image/mip/filter/default")) && (!skip_no_png()))
		{
			image_mip_params d;
			if (d.m_filter != image_mip_filter::cBox)
				case_fail("m_filter defaults to %u", (uint32_t)d.m_filter);
			if (((uint32_t)image_mip_filter::cBox != 0) || ((uint32_t)image_mip_filter::cCR4 != 1))
				case_fail("image_mip_filter values: cBox %u, cCR4 %u (expected 0, 1)", (uint32_t)image_mip_filter::cBox, (uint32_t)image_mip_filter::cCR4);
			d.m_filter = image_mip_filter::cCR4;
			d.clear();
			if (d.m_filter != image_mip_filter::cBox)
				case_fail("clear() leaves m_filter %u", (uint32_t)d.m_filter);
			std::unique_ptr<synth_input> si = make_png_input("rnd", 67, 45, random_rgba(67, 45, 515));
			image_transcoder t;
			if ((!si->m_l.m_ok) || (!t.init(si->m_l.m_data.data(), si->m_l.m_data.size_u32(), image_format::cPNG)))
				case_fail("the input couldn't be prepared");
			else
			{
				image_mip_params p;
				std::vector<bytes> def, box, cr4, one;
				const bool ok_def = run_chain(t, p, 0xCD, def);
				p.m_filter = image_mip_filter::cBox;
				const bool ok_box = run_chain(t, p, 0xCD, box);
				p.m_filter = image_mip_filter::cCR4;
				const bool ok_cr4 = run_chain(t, p, 0xCD, cr4);
				p.m_filter = (image_mip_filter)1;
				const bool ok_one = run_chain(t, p, 0xCD, one);
				if ((!ok_def) || (!ok_box) || (!ok_cr4) || (!ok_one))
					case_fail("a chain failed");
				else
				{
					if (def != box)
						case_fail("explicit cBox differs from the default");
					if (one != cr4)
						case_fail("filter value 1 differs from cCR4");
					if (def[0] != cr4[0])
						case_fail("level 0 depends on the filter");
					if (def[1] == cr4[1])
						case_fail("level 1 of box and cr4 are the same");
				}
			}
			case_end();
		}

		// Edge sizes x every parameter set (masks incl. A, alpha, swizzles, flip, div4, limits, renormalize incl. sRGB bits), vs the oracle.
		{
			static const uint32_t s_sizes[][2] = { { 1, 1 }, { 1, 2 }, { 2, 1 }, { 1, 9 }, { 9, 1 }, { 1, 64 }, { 64, 1 }, { 2, 3 }, { 3, 3 }, { 5, 7 }, { 7, 5 },
				{ 13, 11 }, { 6, 10 }, { 4, 4 }, { 8, 8 }, { 64, 64 }, { 2, 67 }, { 63, 65 }, { 33, 9 }, { 517, 301 } };
			static const tf s_f[] = { tf::cTFRGBA32, tf::cTFBC1_RGB, tf::cTFBC7_RGBA, tf::cTFETC2_RGBA, tf::cTFASTC_LDR_4x4_RGBA, tf::cTFPVRTC1_4_RGBA };
			uint32_t seed = 300;
			for (const auto& sz : s_sizes)
			{
				seed++;
				if ((!case_begin("image/mip/filter/sizes/%ux%u", sz[0], sz[1])) || (skip_no_png()))
					continue;
				const bool big = (sz[0] * sz[1]) > 4096;
				std::unique_ptr<synth_input> si = make_png_input("synth", sz[0], sz[1], random_rgba(sz[0], sz[1], seed));
				if (!si->m_l.m_ok)
					case_fail("the input couldn't be prepared");
				else
					for (uint32_t pi = 0; pi < NUM_MIP_PSETS; pi++)
					{
						const char* pName = "";
						image_mip_params p = mip_pset(pi, &pName);
						p.m_filter = image_mip_filter::cCR4;
						if (big)
							expect_chain(si->m_l, p, s_rgba, 1, false);
						else
							expect_chain(si->m_l, p, s_f, (uint32_t)(sizeof(s_f) / sizeof(s_f[0])), pi == 0);
					}
				case_end();
			}
		}

		// Solid in, solid out: every size class and mask (the weights sum to one: no ringing on a flat image).
		if ((case_begin("image/mip/filter/solid")) && (!skip_no_png()))
		{
			static const uint32_t s_sz[][2] = { { 1, 1 }, { 1, 9 }, { 9, 1 }, { 2, 2 }, { 3, 3 }, { 7, 5 }, { 16, 16 }, { 33, 17 }, { 64, 1 }, { 1, 64 }, { 131, 77 } };
			uint32_t seed = 70;
			for (const auto& sz : s_sz)
			{
				mip_rng r(seed++);
				for (uint32_t col_i = 0; col_i < 3; col_i++)
				{
					const uint32_t col = (col_i == 0) ? 0xFFFFFFFFU : ((col_i == 1) ? 0x00000000U : r.next());
					bytes px((size_t)sz[0] * sz[1] * 4);
					for (size_t i = 0; i < px.size(); i++)
						px[i] = (uint8_t)(col >> ((i & 3) * 8));
					std::unique_ptr<synth_input> si = make_png_input("solid", sz[0], sz[1], px);
					image_transcoder t;
					if ((!si->m_l.m_ok) || (!t.init(si->m_l.m_data.data(), si->m_l.m_data.size_u32(), image_format::cPNG)))
					{
						case_fail("the input couldn't be prepared");
						continue;
					}
					for (uint32_t mask = 0; mask < 16; mask++)
					{
						image_mip_params p;
						p.m_srgb_mask = mask;
						p.m_filter = image_mip_filter::cCR4;
						std::vector<bytes> outs;
						if (!run_chain(t, p, 0xCD, outs))
							case_fail("%ux%u mask %u: failed", sz[0], sz[1], mask);
						for (const bytes& o : outs)
							for (size_t i = 0; i < o.size(); i++)
								if (o[i] != px[i & 3])
								{
									case_fail("%ux%u mask %u color %08X: a level isn't the solid color", sz[0], sz[1], mask, col);
									i = o.size();
								}
					}
				}
			}
			case_end();
		}

		// Real inputs (JPEG, RGBA PNG), every format, three parameter sets.
		const uint32_t num_fmts = (uint32_t)(sizeof(g_formats) / sizeof(g_formats[0]));
		static const char* const s_inputs[] = { "k23_64x48.jpg", "k23_61x37_rgba.png", "k23_7x1.jpg" };
		for (const auto& lp : g_loaded)
		{
			const loaded& in = *lp;
			bool listed = false;
			for (const char* pN : s_inputs)
				listed = listed || (!strcmp(pN, in.m_pFile->m_pName));
			if (!listed)
				continue;
			if (!case_begin("image/mip/filter/xcode/%s/cr4", in.m_id.c_str()))
				continue;
			if (!in.m_ok)
				case_fail("the input couldn't be prepared");
			else
			{
				static const uint32_t s_psets[] = { 0, 1, 4 };
				for (uint32_t pi : s_psets)
				{
					const char* pName = "";
					image_mip_params p = mip_pset(pi, &pName);
					p.m_filter = image_mip_filter::cCR4;
					expect_chain(in, p, g_formats, num_fmts);
				}
			}
			case_end();
		}
	}

	static void check_mip_img()
	{
		check_mip_info_sweep();
		check_mip_xcode();
		check_mip_synthetic();
		check_mip_equiv();
		check_mip_thread();
		check_mip_misuse();
		check_mip_filter();
		check_mip_pitch();
	}

	// ---- image/jxl/...: JPEG XL (BASISD_SUPPORT_IMAGE_DECODER_LIBJXL). The LDR .jxl inputs also run through every generic case above (info: the lossless
	// ones equal their source's Wuffs decode exactly; xcode, swizzle, layout, y_flip, misuse, the corrupt-file lists). Here:
	//   orientation/<o>: k23_61x37_o2..o8 == k23_61x37_rgba.png's raster transformed per the EXIF orientation (5-8 swap width and height), and y_flip
	//     flips the upright image;
	//   lossy/<file>: RGB PSNR floors vs the sources (d1, progressive, P3 converted to sRGB by the test's own matrix, gray, gray + alpha, alpha straight and
	//     premultiplied (decoded as stored: vs the premultiplied source), JPEG recompression vs Wuffs' decode of the JPEG, the animation's first frame);
	//   premul: the lossless premultiplied file == its premultiplied pixels exactly, m_alpha_premultiplied / is_alpha_premultiplied() true (a
	//     straight-alpha file: false); icc_only_int: an integer ICC-only file is accepted and decodes as stored;
	//   hdr/<file>: the _hdr files: info/init succeed with m_is_hdr and is_hdr() (3 comps, no alpha, not sRGB), every target unsupported,
	//     transcode_image_level(), get_mip_chain_info() and transcode_mip_chain() return false (no caller error, no Debug record) with the output untouched;
	//   reject/...: every prefix of a small file (no crash; a failed transcode leaves the output untouched, never a caller error), seeded bit flips,
	//     the JPEG XL size limit (8193 wide rejected, 8192 accepted), 9 extra channels rejected (8 accepted), an ICC-only float file, CMYK (the conformance corpus's cmyk_layers via $BASISU_JXL_CONFORMANCE,
	//     skipped without it), an out-of-range jpeg_decoder (caller error), cJPEG with cLibJXL (quiet false); trailing bytes after
	//     the codestream are ignored (D19: KNOWN, libjxl decides);
	//   thread/<file>: cDecodeFlagsAllowJobPool with 1, 2, 8 and 28 thread pools == serial for several formats and the mip chain; with 2+ threads the
	//     runner queues tasks (RGBA32: decode tasks only); concurrent: 4 callers on one multi-group pool, each its own file, == serial;
	//   runner: the JxlParallelRunner itself with test callbacks: empty and inverted ranges, an init() failure (nothing queued), every value once,
	//     a nested Run refused;
#if BASISD_SUPPORT_IMAGE_DECODER_LIBJXL
	int jxl_internal_runner(basist::transcoder_job_pool* pPool, void* pJpegxl_opaque, int (*pInit)(void*, size_t), void (*pFunc)(void*, uint32_t, size_t), uint32_t start_range, uint32_t end_range);
	int jxl_internal_runner_nested(basist::transcoder_job_pool* pPool, int* pInner);

	// RGB PSNR of two RGBA rasters (same size), over the pixels whose alpha in a is >= min_alpha (all with 0).
	static double jxl_psnr_rgb(const bytes& a, const bytes& b, uint32_t min_alpha = 0, uint32_t comp0 = 0, uint32_t ncomps = 3)
	{
		double sse = 0;
		uint64_t n = 0;
		for (size_t i = 0; i + 3 < a.size(); i += 4)
		{
			if (a[i + 3] < min_alpha)
				continue;
			for (uint32_t c = comp0; c < comp0 + ncomps; c++)
			{
				const double d = (double)a[i + c] - (double)b[i + c];
				sse += d * d;
				n++;
			}
		}
		if (!n)
			return 0;
		const double mse = sse / (double)n;
		return (mse <= 0) ? 99.0 : 10.0 * log10(255.0 * 255.0 / mse);
	}

	// The RGBA32 transcode of a file in memory (false if any step fails).
	static bool jxl_rgba(const bytes& data, bytes& out, uint32_t* pW = nullptr, uint32_t* pH = nullptr)
	{
		image_transcoder t;
		if (!t.init(data.data(), data.size_u32(), image_format::cJXL))
			return false;
		out.resize((size_t)t.get_width() * t.get_height() * 4);
		if (pW) *pW = t.get_width();
		if (pH) *pH = t.get_height();
		return t.transcode_image_level(out.data(), t.get_width() * t.get_height(), tf::cTFRGBA32);
	}

	// A transcoder_job_pool that supports concurrent groups (the contract's full form): each group's tasks run on their own std::threads, joined by
	// wait_group(). Counts the tasks queued.
	class jxl_group_pool : public transcoder_job_pool
	{
	public:
		explicit jxl_group_pool(uint32_t threads) : m_threads(threads) { }
		virtual uint32_t get_total_threads() const override { return m_threads; }
		virtual job_group_handle begin_group() override { return new std::vector<std::thread>(); }
		virtual void queue_task(job_group_handle h, job_task_func_ptr pTask, void* pData, uint32_t task_index) override
		{
			m_tasks++;
			static_cast<std::vector<std::thread>*>(h)->emplace_back([=] { (*pTask)(pData, task_index); });
		}
		virtual void wait_group(job_group_handle h) override
		{
			std::vector<std::thread>* pV = static_cast<std::vector<std::thread>*>(h);
			for (std::thread& t : *pV)
				t.join();
			delete pV;
		}
		uint32_t m_threads;
		std::atomic<uint64_t> m_tasks{ 0 };
	};

	// The runner unit test's callbacks: init() records the thread count (or fails with s_jxl_init_rc), func() counts each value and checks its thread_id.
	struct jxl_runner_probe
	{
		std::vector<std::atomic<uint32_t>> m_hits;
		std::atomic<uint32_t> m_init_calls{ 0 }, m_bad_ids{ 0 };
		size_t m_threads = 0;
		int m_init_rc = 0;
		explicit jxl_runner_probe(size_t n) : m_hits(n) { for (auto& h : m_hits) h = 0; }
	};
	static int jxl_probe_init(void* p, size_t num_threads)
	{
		jxl_runner_probe* pP = static_cast<jxl_runner_probe*>(p);
		pP->m_init_calls++;
		pP->m_threads = num_threads;
		return pP->m_init_rc;
	}
	static void jxl_probe_func(void* p, uint32_t value, size_t thread_id)
	{
		jxl_runner_probe* pP = static_cast<jxl_runner_probe*>(p);
		if ((thread_id >= pP->m_threads) || (value >= pP->m_hits.size()))
			pP->m_bad_ids++;
		else
			pP->m_hits[value]++;
	}

	// The orientation and lossy cases compare with PNG/WebP/JPEG references decoded by the transcoder's Wuffs. Without it (a libjxl build with Wuffs
	// OFF) they still run every check that doesn't need the reference, then report SKIP (a failed check still makes them FAIL).
#if BASISD_SUPPORT_IMAGE_DECODER_WUFFS
	static const bool s_jxl_wuffs_refs = true;
#else
	static const bool s_jxl_wuffs_refs = false;
#endif

	static void check_jxl()
	{
		if (!is_image_input_supported(image_format::cJXL))
			return;

		// ---- image/jxl/orientation/<o>
		const loaded* pRgba = find_loaded("k23_61x37_rgba.png", jpeg_decoder::cWuffs);
		for (uint32_t o = 2; o <= 8; o++)
		{
			char name[64];
			snprintf(name, sizeof(name), "k23_61x37_o%u.jxl", o);
			if (!case_begin("image/jxl/orientation/%u", o))
				continue;
			const loaded* pIn = find_loaded(name, jpeg_decoder::cLibJXL);
			const bool have_ref = pRgba && pRgba->m_ok;
			if ((!pIn) || (!pIn->m_ok) || ((!have_ref) && s_jxl_wuffs_refs))
			{
				case_fail("the inputs couldn't be prepared");
				case_end();
				continue;
			}
			// k23_61x37_rgba.png's size (the file name's) when there's no reference.
			const uint32_t W = have_ref ? pRgba->w() : 61, H = have_ref ? pRgba->h() : 37;
			const bool swap = o >= 5;
			const uint32_t ow = swap ? H : W, oh = swap ? W : H;
			if ((pIn->w() != ow) || (pIn->h() != oh))
				case_fail("%ux%u, expected %ux%u", pIn->w(), pIn->h(), ow, oh);
			else
			{
				if (have_ref)
				{
					uint32_t bad = 0;
					for (uint32_t y = 0; y < oh; y++)
						for (uint32_t x = 0; x < ow; x++)
						{
							uint32_t sx = x, sy = y;
							switch (o)
							{
							case 2: sx = W - 1 - x; break;
							case 3: sx = W - 1 - x; sy = H - 1 - y; break;
							case 4: sy = H - 1 - y; break;
							case 5: sx = y; sy = x; break;
							case 6: sx = y; sy = H - 1 - x; break;
							case 7: sx = W - 1 - y; sy = H - 1 - x; break;
							default: sx = W - 1 - y; sy = x; break;
							}
							if (memcmp(pIn->px(x, y), pRgba->px(sx, sy), 4))
								bad++;
						}
					if (bad)
						case_fail("%u pixels differ from the source transformed by orientation %u", bad, o);
				}

				// y_flip flips the upright image.
				out_spec s;
				s.m_y_flip = true;
				bytes flipped;
				if (!do_xc(*pIn, s, 0xCD, flipped))
					case_fail("the y_flip transcode failed");
				else
					for (uint32_t y = 0; y < oh; y++)
						if (memcmp(&flipped[(size_t)y * ow * 4], pIn->px(0, oh - 1 - y), (size_t)ow * 4))
						{
							case_fail("y_flip row %u isn't the upright image's row %u", y, oh - 1 - y);
							break;
						}
			}
			if (!have_ref)
				case_skip("needs BASISD_SUPPORT_IMAGE_DECODER_WUFFS for the PNG reference (size and y_flip checked)");
			case_end();
		}

		// ---- image/jxl/lossy/<file>
		{
			const loaded* pRef = find_loaded("k23_64x48_lossless.webp", jpeg_decoder::cWuffs);
			const loaded* pRefA = find_loaded("k23_64x48_lossless_alpha.webp", jpeg_decoder::cWuffs);
			const loaded* pJpg = find_loaded("k23_64x48.jpg", jpeg_decoder::cWuffs);
			const loaded* p32 = find_loaded("k23_32x32_rgba.png", jpeg_decoder::cWuffs);
			// The P3 file's expected output: the source read as Display P3 (sRGB transfer, D65), converted to sRGB primaries (clipped).
			bytes p3_ref;
			if (pRef && pRef->m_ok)
			{
				p3_ref = pRef->m_rgba;
				auto lin = [](double v) { v /= 255.0; return (v <= 0.04045) ? (v / 12.92) : pow((v + 0.055) / 1.055, 2.4); };
				auto enc = [](double v) { v = basisu::clamp(v, 0.0, 1.0); v = (v <= 0.0031308) ? (v * 12.92) : (1.055 * pow(v, 1.0 / 2.4) - 0.055); return (uint8_t)basisu::clamp((int)(v * 255.0 + 0.5), 0, 255); };
				static const double m[3][3] = { { 1.2249401, -0.2249404, 0.0 }, { -0.0420569, 1.0420571, 0.0 }, { -0.0196376, -0.0786361, 1.0982735 } };
				for (size_t i = 0; i < p3_ref.size(); i += 4)
				{
					const double r = lin(p3_ref[i]), g = lin(p3_ref[i + 1]), b = lin(p3_ref[i + 2]);
					for (uint32_t c = 0; c < 3; c++)
						p3_ref[i + c] = enc(m[c][0] * r + m[c][1] * g + m[c][2] * b);
				}
			}
			bytes gray_ref;
			if (pRef && pRef->m_ok)
			{
				// PIL's "L" conversion (the source of k23_64x48_gray_d1): L = R * 299/1000 + G * 587/1000 + B * 114/1000.
				gray_ref = pRef->m_rgba;
				for (size_t i = 0; i < gray_ref.size(); i += 4)
				{
					const uint32_t l = (gray_ref[i] * 299 + gray_ref[i + 1] * 587 + gray_ref[i + 2] * 114 + 500) / 1000;
					gray_ref[i] = gray_ref[i + 1] = gray_ref[i + 2] = (uint8_t)l;
				}
			}
			// k23_64x48_premul.jxl is decoded as stored (premultiplied): its reference is the alpha source premultiplied (round(c * a / 255)).
			bytes premul_ref;
			if (pRefA && pRefA->m_ok)
			{
				premul_ref = pRefA->m_rgba;
				for (size_t i = 0; i < premul_ref.size(); i += 4)
					for (uint32_t c = 0; c < 3; c++)
						premul_ref[i + c] = (uint8_t)((premul_ref[i + c] * premul_ref[i + 3] + 127) / 255);
			}
			bytes gray_ref_a;	// the same for k23_64x48_la_d1 (with_alpha() as gray + alpha, LA), alpha kept
			if (pRefA && pRefA->m_ok)
			{
				gray_ref_a = pRefA->m_rgba;
				for (size_t i = 0; i < gray_ref_a.size(); i += 4)
				{
					const uint32_t l = (gray_ref_a[i] * 299 + gray_ref_a[i + 1] * 587 + gray_ref_a[i + 2] * 114 + 500) / 1000;
					gray_ref_a[i] = gray_ref_a[i + 1] = gray_ref_a[i + 2] = (uint8_t)l;
				}
			}
			struct lossy { const char* m_pName; const bytes* m_pRef; uint32_t m_min_alpha; double m_floor; bool m_alpha; };
			const bytes empty;
			const lossy s_lossy[] = {
				// Floors about 1.5 dB under the values measured with libjxl 0.11.2 (-d 1 on these detailed crops gives about 31.5-33 dB); they catch an
				// adapter bug (channel order, rows, color conversion, alpha handling), not encoder quality.
				{ "k23_64x48_d1.jxl", (pRef && pRef->m_ok) ? &pRef->m_rgba : nullptr, 0, 30.0, false },
				{ "k23_64x48_prog.jxl", (pRef && pRef->m_ok) ? &pRef->m_rgba : nullptr, 0, 30.0, false },
				{ "k23_64x48_p3_d1.jxl", p3_ref.size() ? &p3_ref : nullptr, 0, 31.0, false },
				{ "k23_64x48_gray_d1.jxl", gray_ref.size() ? &gray_ref : nullptr, 0, 30.0, false },
				{ "k23_64x48_alpha_d1.jxl", (pRefA && pRefA->m_ok) ? &pRefA->m_rgba : nullptr, 128, 30.0, true },
				{ "k23_64x48_la_d1.jxl", gray_ref_a.size() ? &gray_ref_a : nullptr, 128, 30.0, true },
				{ "k23_64x48_premul.jxl", premul_ref.size() ? &premul_ref : nullptr, 128, 27.5, true },	// decoded premultiplied: 28.93 dB measured
				{ "k23_64x48_jpeg.jxl", (pJpg && pJpg->m_ok) ? &pJpg->m_rgba : nullptr, 0, 40.0, false },
				{ "k23_32x32_anim.jxl", (p32 && p32->m_ok) ? &p32->m_rgba : nullptr, 0, 31.0, false } };
			for (const lossy& l : s_lossy)
			{
				if (!case_begin("image/jxl/lossy/%s", l.m_pName))
					continue;
				const loaded* pIn = find_loaded(l.m_pName, jpeg_decoder::cLibJXL);
				if ((!pIn) || (!pIn->m_ok) || ((!l.m_pRef) && s_jxl_wuffs_refs) || (l.m_pRef && (l.m_pRef->size() != pIn->m_rgba.size())))
					case_fail("the inputs couldn't be prepared");
				else if (!l.m_pRef)
					case_skip("needs BASISD_SUPPORT_IMAGE_DECODER_WUFFS for the PNG/WebP/JPEG reference (the file decoded)");
				else
				{
					const double psnr = jxl_psnr_rgb(*l.m_pRef, pIn->m_rgba, l.m_min_alpha);
					vlog("  %s: RGB PSNR %.2f dB (floor %.1f)\n", l.m_pName, psnr, l.m_floor);
					if (psnr < l.m_floor)
						case_fail("RGB PSNR %.2f dB is below %.1f dB", psnr, l.m_floor);
					if (l.m_alpha)
					{
						const double ap = jxl_psnr_rgb(*l.m_pRef, pIn->m_rgba, 0, 3, 1);
						vlog("  %s: alpha PSNR %.2f dB\n", l.m_pName, ap);
						if (ap < 40.0)
							case_fail("alpha PSNR %.2f dB is below 40 dB", ap);
					}
				}
				case_end();
			}
		}

		// ---- image/jxl/hdr/<file>
		for (const char* pName : { "k23_61x37_pq_hdr.jxl", "k23_61x37_hlg_hdr.jxl", "k23_61x37_lin16_hdr.jxl", "k23_61x37_float_hdr.jxl" })
		{
			if (!case_begin("image/jxl/hdr/%s", pName))
				continue;
			bytes d;
			image_info info;
			image_transcoder t;
			if (!read_input(pName, d))
				case_fail("can't read %s", pName);
			else if (!get_image_info(d.data(), d.size_u32(), image_format::cJXL, info))
				case_fail("get_image_info() failed");
			else if ((!info.m_is_hdr) || (info.m_num_comps != 3) || (info.m_has_alpha) || (info.m_is_srgb) || (info.m_width != 61) || (info.m_height != 37) ||
				(info.m_format != image_format::cJXL) || (info.m_decoder != jpeg_decoder::cLibJXL))
				case_fail("info: hdr %u comps %u alpha %u srgb %u %ux%u", info.m_is_hdr, info.m_num_comps, info.m_has_alpha, info.m_is_srgb, info.m_width, info.m_height);
			else if (!t.init(d.data(), d.size_u32(), image_format::cJXL))
				case_fail("init() failed");
			else
			{
				for (uint32_t i = 0; i < (uint32_t)tf::cTFTotalTextureFormats; i++)
					if (t.is_transcode_format_supported((tf)i))
						case_fail("format %s is supported for an HDR image", fmt_name((tf)i));
				if (t.get_swizzled_has_alpha())
					case_fail("get_swizzled_has_alpha() is true");
				if ((!t.is_hdr()) || (t.is_alpha_premultiplied()))
					case_fail("is_hdr() %u is_alpha_premultiplied() %u", t.is_hdr(), t.is_alpha_premultiplied());
				// The file's content, not a caller error: quiet falses (no Debug assert record: any record fails the case).
				guarded g;
				g.init(61 * 37 * 4, 0x42);
				const bool res = t.transcode_image_level(g.data(), 61 * 37, tf::cTFRGBA32);
				if (res || (!g.untouched()))
					case_fail("transcode_image_level(): accepted (%u) or wrote the output", (unsigned)res);
				image_mip_params p;
				image_mip_chain_info ci;
				const bool res2 = t.get_mip_chain_info(p, ci);
				if (res2)
					case_fail("get_mip_chain_info() accepted it");
				image_mip_level_dst dst = { g.data(), 61 * 37 };
				const bool res3 = t.transcode_mip_chain(p, &dst, 1);
				if (res3 || (!g.untouched()))
					case_fail("transcode_mip_chain(): accepted (%u) or wrote the output", (unsigned)res3);
			}
			case_end();
		}

		// ---- image/jxl/reject/...
		if (case_begin("image/jxl/reject/prefixes"))
		{
			// Every prefix of a small lossy file with alpha and of a container file: no crash; init() may accept a prefix whose header is complete, then the
			// transcode must fail (the image data is cut) with the output untouched and no caller error.
			for (const char* pName : { "k23_64x48_alpha_d1.jxl", "k23_61x37_container_ll.jxl" })
			{
				bytes d;
				if (!read_input(pName, d))
				{
					case_fail("can't read %s", pName);
					continue;
				}
				uint32_t inits = 0, accepted = 0;
				for (uint32_t n = 0; n < d.size_u32(); n++)
				{
					image_transcoder t;
					if (!t.init(n ? d.data() : nullptr, n, image_format::cJXL))
						continue;
					inits++;
					guarded g;
					g.init((size_t)t.get_width() * t.get_height() * 4, 0x42);
					const bool ok = t.transcode_image_level(g.data(), t.get_width() * t.get_height(), tf::cTFRGBA32);
					if (!g.guard_ok())
						case_fail("%s cut to %u bytes: wrote past the output", pName, n);
					if (ok)
					{
						accepted++;
						if ((uint64_t)n * 10 <= (uint64_t)d.size_u32() * 6)
							case_fail("%s cut to %u of %u bytes (<= 60%%): accepted", pName, n, d.size_u32());
					}
					else if (!g.untouched())
						case_fail("%s cut to %u bytes: failed but wrote the output", pName, n);
				}
				if (!inits)
					case_fail("%s: no prefix passed init()", pName);
				vlog("  %s: %u of %u prefixes passed init(), %u decoded\n", pName, inits, d.size_u32(), accepted);
				if (accepted)
					vlog("  %s: libjxl decoded %u truncated prefixes (libjxl's call)\n", pName, accepted);
			}
			case_end();
		}
		if (case_begin("image/jxl/reject/bit_flips"))
		{
			for (const char* pName : { "k23_64x48_alpha_d1.jxl", "k23_61x37_container_ll.jxl", "k23_61x37_ll.jxl" })
			{
				bytes d;
				if (!read_input(pName, d))
				{
					case_fail("can't read %s", pName);
					continue;
				}
				uint32_t seed = 777, rejected = 0, accepted = 0;
				for (uint32_t k = 0; k < 300; k++)
				{
					bytes b(d);
					seed = seed * 1664525u + 1013904223u;
					b[(seed >> 8) % b.size()] ^= (uint8_t)(1u << ((seed >> 4) & 7));
					image_transcoder t;
					if (!t.init(b.data(), b.size_u32(), image_format::cJXL))
					{
						rejected++;
						continue;
					}
					if (t.get_info().m_is_hdr)
						continue;
					for (tf fmt : { tf::cTFRGBA32, tf::cTFBC7_RGBA })
					{
						const uint32_t units = out_units(fmt, t.get_width(), t.get_height());
						guarded g;
						g.init((size_t)units * unit_bytes(fmt), 0x42);
						if (t.transcode_image_level(g.data(), units, fmt))
							accepted++;
						else
						{
							rejected++;
							if (!g.untouched())
								case_fail("%s flip %u: failed but wrote the output", pName, k);
						}
						if (!g.guard_ok())
							case_fail("%s flip %u: wrote past the output", pName, k);
					}
				}
				vlog("  %s: %u bit-flipped decodes accepted, %u rejected\n", pName, accepted, rejected);
			}
			case_end();
		}
		if (case_begin("image/jxl/reject/dimension_cap"))
		{
			// The JPEG XL size limit, BASISU_IMAGE_TRANSCODER_MAX_JXL_DIMENSION (default 8192; JPEG/PNG/WebP keep 16384: image/reject/dimension_cap).
			bytes big, ok;
			if ((!read_input("cap_8193x1.jxl", big)) || (!read_input("cap_8192x1.jxl", ok)))
				case_fail("can't read cap_*.jxl");
			else if ((BASISU_IMAGE_TRANSCODER_MAX_JXL_DIMENSION) != 8192)
				case_skip("built with a non-default BASISU_IMAGE_TRANSCODER_MAX_JXL_DIMENSION (the cap files are 8192/8193 wide)");
			else
			{
				expect_reject(big.data(), big.size_u32(), image_format::cJXL, jpeg_decoder::cAuto, "8193x1 JPEG XL");
				image_info info;
				if ((!get_image_info(ok.data(), ok.size_u32(), image_format::cJXL, info)) || (info.m_width != 8192) || (info.m_height != 1))
					case_fail("8192x1 (the JPEG XL limit): rejected or misreported");
				image_transcoder t;
				std::vector<uint8_t> px(8192 * 4);
				if ((!t.init(ok.data(), ok.size_u32(), image_format::cJXL)) || (!t.transcode_image_level(px.data(), 8192, tf::cTFRGBA32)) || (px[0] != 128) || (px[3] != 255))
					case_fail("8192x1 (the JPEG XL limit): the RGBA32 transcode failed or is wrong");
			}
			case_end();
		}
		if (case_begin("image/jxl/reject/icc_only_float"))
		{
			// Float samples whose color space is only an ICC profile: rejected by get_image_info() and init() (no caller error).
			bytes d;
			if (!read_input("k23_61x37_iccfloat.jxl", d))
				case_fail("can't read k23_61x37_iccfloat.jxl");
			else
				expect_reject(d.data(), d.size_u32(), image_format::cJXL, jpeg_decoder::cAuto, "ICC-only float JPEG XL");
			case_end();
		}
		if (case_begin("image/jxl/reject/extra_channels"))
		{
			// The extra-channel cap (8, alpha counts as one), checked at BASIC_INFO: 9 rejected (no caller error), 8 accepted and decoded as RGBA (the
			// other extra channels are ignored).
			bytes d8, d9, out;
			const loaded* pRef = find_loaded("k23_61x37_rgba.png", jpeg_decoder::cWuffs);
			if ((!read_input("k23_61x37_ec8.jxl", d8)) || (!read_input("k23_61x37_ec9.jxl", d9)))
				case_fail("can't read k23_61x37_ec8/ec9.jxl");
			else
			{
				expect_reject(d9.data(), d9.size_u32(), image_format::cJXL, jpeg_decoder::cAuto, "JPEG XL with 9 extra channels");
				image_info info;
				if ((!get_image_info(d8.data(), d8.size_u32(), image_format::cJXL, info)) || (info.m_num_comps != 4) || (info.m_alpha_premultiplied))
					case_fail("8 extra channels: rejected or misreported (%u comps)", info.m_num_comps);
				else if (!jxl_rgba(d8, out))
					case_fail("8 extra channels: the RGBA32 transcode failed");
				else if (pRef && pRef->m_ok && (out != pRef->m_rgba))
					case_fail("8 extra channels: the RGBA32 output differs from k23_61x37_rgba.png");
			}
			case_end();
		}
		if (case_begin("image/jxl/icc_only_int"))
		{
			// Integer samples whose color space is only an ICC profile: accepted, LDR, decoded as stored (the profile is ignored).
			bytes d, out;
			image_info info;
			const loaded* pRef = find_loaded("k23_61x37.png", jpeg_decoder::cWuffs);
			if (!read_input("k23_61x37_iccint.jxl", d))
				case_fail("can't read k23_61x37_iccint.jxl");
			else if ((!get_image_info(d.data(), d.size_u32(), image_format::cJXL, info)) || (info.m_is_hdr) || (info.m_num_comps != 3) || (!info.m_is_srgb))
				case_fail("rejected or misreported (hdr %u comps %u srgb %u)", info.m_is_hdr, info.m_num_comps, info.m_is_srgb);
			else if (!jxl_rgba(d, out))
				case_fail("the RGBA32 transcode failed");
			else if (pRef && pRef->m_ok && (out != pRef->m_rgba))
				case_fail("the RGBA32 output differs from k23_61x37.png");
			case_end();
		}
		if (case_begin("image/jxl/premul"))
		{
			// Alpha is passed through as stored: the lossless premultiplied file decodes to exactly its premultiplied pixels (round(c * a / 255) of
			// k23_64x48_lossless_alpha.webp) with m_alpha_premultiplied / is_alpha_premultiplied() true; a straight-alpha file reports false.
			bytes d, ds, out;
			const loaded* pRefA = find_loaded("k23_64x48_lossless_alpha.webp", jpeg_decoder::cWuffs);
			image_info info;
			image_transcoder t;
			if ((!read_input("k23_64x48_premul_ll.jxl", d)) || (!read_input("k23_61x37_rgba_ll.jxl", ds)))
				case_fail("can't read the inputs");
			else if ((!get_image_info(d.data(), d.size_u32(), image_format::cJXL, info)) || (!info.m_alpha_premultiplied) || (!info.m_has_alpha) ||
				(!t.init(d.data(), d.size_u32(), image_format::cJXL)) || (!t.is_alpha_premultiplied()))
				case_fail("premultiplied: not reported");
			else if (!jxl_rgba(d, out))
				case_fail("premultiplied: the RGBA32 transcode failed");
			else if (pRefA && pRefA->m_ok)
			{
				bytes pm = pRefA->m_rgba;
				for (size_t i = 0; i < pm.size(); i += 4)
					for (uint32_t c = 0; c < 3; c++)
						pm[i + c] = (uint8_t)((pm[i + c] * pm[i + 3] + 127) / 255);
				if (out != pm)
					case_fail("premultiplied: the RGBA32 output isn't the stored premultiplied pixels");
			}
			else if (s_jxl_wuffs_refs)
				case_fail("the WebP reference couldn't be prepared");
			image_info si;
			image_transcoder st;
			if ((!get_image_info(ds.data(), ds.size_u32(), image_format::cJXL, si)) || (si.m_alpha_premultiplied) || (!st.init(ds.data(), ds.size_u32(), image_format::cJXL)) ||
				(st.is_alpha_premultiplied()))
				case_fail("straight alpha: reported as premultiplied, or rejected");
			case_end();
		}
		if (case_begin("image/jxl/reject/cmyk"))
		{
			// CMYK (a black extra channel) is rejected. No CMYK sample is committed (owner: not a use case, no CMYK samples): the libjxl conformance
			// corpus's cmyk_layers/input.jxl (BSD), found through $BASISU_JXL_CONFORMANCE (its testcases/ directory); skipped without it.
			std::string dir;
#ifdef _MSC_VER
			// MSVC deprecates getenv() (C4996), as in at_ktx2bc.cpp.
			char* pEnv = nullptr;
			size_t len = 0;
			if ((_dupenv_s(&pEnv, &len, "BASISU_JXL_CONFORMANCE") == 0) && (pEnv))
				dir = pEnv;
			free(pEnv);
#else
			const char* pEnv = getenv("BASISU_JXL_CONFORMANCE");
			if (pEnv)
				dir = pEnv;
#endif
			bytes d;
			if (dir.empty())
				case_skip("set BASISU_JXL_CONFORMANCE to the libjxl conformance corpus's testcases/ directory");
			else if (!basisu::read_file_to_vec((dir + "/cmyk_layers/input.jxl").c_str(), d))
				case_fail("can't read %s/cmyk_layers/input.jxl", dir.c_str());
			else
				expect_reject(d.data(), d.size_u32(), image_format::cJXL, jpeg_decoder::cAuto, "CMYK JPEG XL (conformance cmyk_layers)");
			case_end();
		}
		if (case_begin("image/jxl/reject/decoder_values"))
		{
			bytes d;
			if (!read_input("k23_61x37_ll.jxl", d))
				case_fail("can't read k23_61x37_ll.jxl");
			else
			{
				// Any valid jpeg_decoder is ignored for cJXL; cJPEG with cLibJXL is a quiet false.
				for (jpeg_decoder dec : g_all_decs)
				{
					image_info info;
					if ((!get_image_info(d.data(), d.size_u32(), image_format::cJXL, info, dec)) || (info.m_decoder != jpeg_decoder::cLibJXL))
						case_fail("decoder %s: get_image_info() failed or misreported", dec_name(dec));
				}
				bytes j;
				if (!read_input("k23_64x48.jpg", j))
					case_fail("can't read k23_64x48.jpg");
				else
					expect_reject(j.data(), j.size_u32(), image_format::cJPEG, jpeg_decoder::cLibJXL, "JPEG with cLibJXL");
				// An out-of-range value is a caller error.
				image_info info;
				const bool res = get_image_info(d.data(), d.size_u32(), image_format::cJXL, info, (jpeg_decoder)(uint32_t)((uint32_t)jpeg_decoder::cLibJXL + 1));
				expect_caller_error(s_file, "check_decoder_arg");
				if (res || (!info_is_clear(info)))
					case_fail("an out-of-range jpeg_decoder was accepted");
			}
			case_end();
		}
		if (case_begin("image/jxl/reject/trailing_data"))
		{
			// D19 (KNOWN): data after the codestream (or after the container's boxes) isn't read: the image decodes as without it.
			bytes d, out0, out1;
			if (read_input("k23_61x37_ll.jxl", d) && jxl_rgba(d, out0))
			{
				for (uint32_t i = 0; i < 32; i++)
					d.push_back((uint8_t)(0xA5 ^ i));
				if ((!jxl_rgba(d, out1)) || (!same(out0, out1)))
					case_fail("trailing bytes changed the result");
			}
			else
				case_fail("k23_61x37_ll.jxl didn't decode");
			case_end();
		}

		// ---- image/jxl/thread/<file>
		{
			std::vector<std::unique_ptr<basisu::job_pool>> job_pools;
			std::vector<std::unique_ptr<counting_pool>> pools;
			for (uint32_t th : { 1u, 2u, 8u, 28u })
			{
				job_pools.emplace_back(new basisu::job_pool(th));
				pools.emplace_back(new counting_pool(*job_pools.back()));
			}
			for (const char* pName : { "k23_256x256_d1.jxl", "k23_64x48_alpha_d1.jxl", "k23_61x37_ll.jxl" })
			{
				if (!case_begin("image/jxl/thread/%s", pName))
					continue;
				const loaded* pIn = find_loaded(pName, jpeg_decoder::cLibJXL);
				if ((!pIn) || (!pIn->m_ok))
				{
					case_fail("the input couldn't be prepared");
					case_end();
					continue;
				}
				// Only the 256x256 file has parallel sections with 2+ work items (the small lossless one is a single group: libjxl's ranges have one item, so
				// the runner runs them on the calling thread); the others are logged.
				const bool threaded = !strcmp(pName, "k23_256x256_d1.jxl");
				for (tf fmt : { tf::cTFRGBA32, tf::cTFBC7_RGBA, tf::cTFETC1_RGB, tf::cTFASTC_LDR_4x4_RGBA, tf::cTFPVRTC1_4_RGBA })
				{
					if (is_pvrtc1(fmt) && !(basisu::is_pow2(pIn->w()) && basisu::is_pow2(pIn->h())))
						continue;
					out_spec s;
					s.m_fmt = fmt;
					bytes serial;
					if (!do_xc(*pIn, s, 0xCD, serial))
					{
						case_fail("%s: the serial transcode failed", fmt_name(fmt));
						continue;
					}
					for (size_t pi = 0; pi < pools.size(); pi++)
					{
						counting_pool& cp = *pools[pi];
						cp.m_tasks = 0;
						bytes out;
						bool ok;
						{
							basisu::transcoder_job_pool_scope scope(&cp);
							s.m_flags = cDecodeFlagsAllowJobPool;
							ok = do_xc(*pIn, s, 0xCD, out);
							s.m_flags = 0;
						}
						const uint32_t th = cp.get_total_threads();
						if ((!ok) || (!same(out, serial)))
							case_fail("%s, %u threads: failed (%u) or differs from serial", fmt_name(fmt), th, (unsigned)ok);
						// RGBA32 has no encode tasks: tasks there are libjxl's (the runner).
						if (fmt == tf::cTFRGBA32)
						{
							vlog("  %s RGBA32, %u threads: %llu tasks\n", pName, th, (unsigned long long)cp.m_tasks.load());
							if ((th < 2) && cp.m_tasks.load())
								case_fail("RGBA32, 1 thread: %llu tasks queued", (unsigned long long)cp.m_tasks.load());
							if ((th >= 2) && threaded && (!cp.m_tasks.load()))
								case_fail("RGBA32, %u threads: no task queued (the runner wasn't used)", th);
						}
					}
				}
				// The mip chain decodes through the same runner: threaded == serial.
				image_transcoder t;
				if (t.init(pIn->m_data.data(), pIn->m_data.size_u32(), image_format::cJXL))
				{
					image_mip_params p;
					p.m_fmt = tf::cTFBC7_RGBA;
					std::vector<bytes> ser, thr;
					if (!run_chain(t, p, 0xCD, ser))
						case_fail("the serial mip chain failed");
					else
					{
						basisu::transcoder_job_pool_scope scope(pools.back().get());
						p.m_decode_flags = cDecodeFlagsAllowJobPool;
						bool eq = run_chain(t, p, 0xCD, thr) && (thr.size() == ser.size());
						for (size_t k = 0; eq && (k < ser.size()); k++)
							eq = same(thr[k], ser[k]);
						if (!eq)
							case_fail("the threaded mip chain failed or differs from serial");
					}
				}
				case_end();
			}
		}
		if (case_begin("image/jxl/thread/concurrent"))
		{
			// 4 callers, each transcoding its own file 3 times on one multi-group pool, concurrently: every output == serial.
			struct job { const char* m_pName; tf m_fmt; bytes m_serial; std::vector<bytes> m_outs; bool m_ok = true; };
			std::vector<job> jobs = { { "k23_256x256_d1.jxl", tf::cTFBC7_RGBA, {}, {} }, { "k23_256x256_d1.jxl", tf::cTFRGBA32, {}, {} },
				{ "k23_64x48_alpha_d1.jxl", tf::cTFETC2_RGBA, {}, {} }, { "k23_32x32_anim.jxl", tf::cTFASTC_LDR_4x4_RGBA, {}, {} } };
			bool prepared = true;
			for (job& j : jobs)
			{
				const loaded* pIn = find_loaded(j.m_pName, jpeg_decoder::cLibJXL);
				out_spec s;
				s.m_fmt = j.m_fmt;
				if ((!pIn) || (!pIn->m_ok) || (!do_xc(*pIn, s, 0xCD, j.m_serial)))
					prepared = false;
			}
			if (!prepared)
				case_fail("the inputs couldn't be prepared");
			else
			{
				jxl_group_pool gp(4);
				{
					basisu::transcoder_job_pool_scope scope(&gp);
					std::vector<std::thread> callers;
					for (job& j : jobs)
						callers.emplace_back([&j] {
							const loaded* pIn = find_loaded(j.m_pName, jpeg_decoder::cLibJXL);
							for (uint32_t r = 0; r < 3; r++)
							{
								image_transcoder t;
								const uint32_t units = out_units(j.m_fmt, pIn->w(), pIn->h());
								bytes out;
								out.resize((size_t)units * unit_bytes(j.m_fmt));
								memset(out.data(), 0xCD, out.size());
								if ((!t.init(pIn->m_data.data(), pIn->m_data.size_u32(), image_format::cJXL)) ||
									(!t.transcode_image_level(out.data(), units, j.m_fmt, cDecodeFlagsAllowJobPool)))
									j.m_ok = false;
								j.m_outs.push_back(out);
							}
						});
					for (std::thread& c : callers)
						c.join();
				}
				for (const job& j : jobs)
				{
					bool same_all = j.m_ok;
					for (const bytes& o : j.m_outs)
						same_all = same_all && same(o, j.m_serial);
					if (!same_all)
						case_fail("%s %s: a concurrent transcode failed or differs from serial", j.m_pName, fmt_name(j.m_fmt));
				}
				vlog("  concurrent: %llu tasks queued\n", (unsigned long long)gp.m_tasks.load());
				if (!gp.m_tasks.load())
					case_fail("no task was queued");
			}
			case_end();
		}

		// ---- image/jxl/runner
		if (case_begin("image/jxl/runner"))
		{
			std::vector<std::unique_ptr<basisu::job_pool>> job_pools;
			std::vector<std::unique_ptr<counting_pool>> pools;
			for (uint32_t th : { 1u, 2u, 8u, 28u })
			{
				job_pools.emplace_back(new basisu::job_pool(th));
				pools.emplace_back(new counting_pool(*job_pools.back()));
			}
			for (auto& cpp : pools)
			{
				counting_pool& cp = *cpp;
				const uint32_t th = cp.get_total_threads();
				{
					// Empty and inverted ranges: success / runner error, init() never called, nothing queued.
					jxl_runner_probe p(8);
					cp.m_tasks = 0;
					const int r0 = jxl_internal_runner(&cp, &p, jxl_probe_init, jxl_probe_func, 5, 5);
					const int r1 = jxl_internal_runner(&cp, &p, jxl_probe_init, jxl_probe_func, 6, 5);
					if ((r0 != 0) || (r1 != -1) || p.m_init_calls.load() || cp.m_tasks.load())
						case_fail("%u threads: empty/inverted range: %i / %i, init calls %u, tasks %llu", th, r0, r1, p.m_init_calls.load(), (unsigned long long)cp.m_tasks.load());
				}
				{
					// init() fails: its code is returned, func() never runs, nothing is queued.
					jxl_runner_probe p(100);
					p.m_init_rc = 7;
					cp.m_tasks = 0;
					const int r = jxl_internal_runner(&cp, &p, jxl_probe_init, jxl_probe_func, 0, 100);
					uint32_t hits = 0;
					for (auto& h : p.m_hits)
						hits += h.load();
					if ((r != 7) || (p.m_init_calls.load() != 1) || hits || cp.m_tasks.load())
						case_fail("%u threads: init failure: %i, init calls %u, func calls %u, tasks %llu", th, r, p.m_init_calls.load(), hits, (unsigned long long)cp.m_tasks.load());
				}
				{
					// A nested Run on the same decoder's runner (from inside init()) is refused; the outer call and a later one succeed.
					int inner = 0;
					const int outer = jxl_internal_runner_nested(&cp, &inner);
					if ((outer != 0) || (inner != -1))
						case_fail("%u threads: nested run: outer %i, inner %i (expected 0, -1)", th, outer, inner);
				}
				for (uint32_t n : { 1u, 3u, 1000u })
				{
					// Every value in [10, 10 + n) once, thread ids below init()'s count, T = min(threads, values).
					jxl_runner_probe p(10 + n);
					cp.m_tasks = 0;
					const int r = jxl_internal_runner(&cp, &p, jxl_probe_init, jxl_probe_func, 10, 10 + n);
					const size_t expect_t = basisu::minimum<size_t>(th, n);
					bool once = true;
					for (uint32_t v = 0; v < 10 + n; v++)
						once = once && (p.m_hits[v].load() == ((v >= 10) ? 1u : 0u));
					if ((r != 0) || (!once) || p.m_bad_ids.load() || (p.m_init_calls.load() != 1) || (p.m_threads != expect_t) ||
						(cp.m_tasks.load() != ((expect_t >= 2) ? expect_t : 0)))
						case_fail("%u threads, %u values: rc %i, once %u, bad ids %u, init threads %u (expected %u), tasks %llu", th, n, r, (unsigned)once,
							p.m_bad_ids.load(), (uint32_t)p.m_threads, (uint32_t)expect_t, (unsigned long long)cp.m_tasks.load());
				}
			}
			case_end();
		}
	}
#endif // BASISD_SUPPORT_IMAGE_DECODER_LIBJXL

	// ---------------------------------------------------------------------------------------------
	// image/rgba32/...: raw RGBA input (image_transcoder::init_rgba32(), image_format::cRGBA32). The raw transcoder is made from a file's own RGBA32
	// raster (the decoder's pixels, l.m_rgba), so every output must equal the file transcoder's byte for byte: single level and mip chain.
	//   xcode/<input>: every format x (default, HQ, swizzle 2,0,1,5, y_flip, swizzle + y_flip, alpha-to-opaque where the file's and the raw alpha
	//     agree, a padded output pitch), raw tightly packed and with a row pitch > width (gap bytes 0x5A with alpha 0: never read, never alpha).
	//   mip/<input>: chains (box and cr4, masks RGB/none/RGBA, div4 replicate/point, y_flip + swizzle, level caps, renormalize) on BC7, ETC1,
	//     ASTC 4x4, BC1, RGBA32 and PVRTC1 (power of 2); raw (padded pitch) == file; BC7 with a 2-thread job pool == serial.
	//   info: get_info() (cRGBA32, cNone, 4 components, srgb from the argument, exact alpha), get_swizzled_has_alpha(), is_image_input_supported().
	//   has_alpha: exact (an opaque RGBA PNG reports alpha, its raw pixels don't; one A of 254 anywhere, incl. the last texel, does; gap bytes don't);
	//     the documented consequence: alpha-to-opaque ETC1 of the opaque raw image == plain ETC1, while the file's (conservative alpha) encodes A.
	//   srgb_mips: the srgb argument is only reported: chains are the same for true and false; m_srgb_mask picks the filtering (RGB != none).
	//   misuse/<rule>: null pixels, zero width/height, above 16384, pitch < width, (32-bit) an extent over size_t, get_image_info()/init() with
	//     cRGBA32: false, the object cleared, one caller-error record (Debug). cap: 16384x1 and 1x16384 work.
	static void check_rgba32_img()
	{
		static const char* const s_names[] = { "k23_61x37_rgba.png", "k23_32x32_rgba.png", "k23_64x48.jpg", "k23_64x48_gray.jpg", "k23_64x48_lossy_alpha.webp",
			"k23_61x37_rgba_ll.jxl", "k23_13x7.png" };

		// The raster copied into rows of pitch pixels (gap bytes 0x5A, gap alpha 0).
		auto padded = [](const loaded& in, uint32_t pitch) {
			bytes p((size_t)pitch * in.h() * 4, 0x5A);
			for (uint32_t y = 0; y < in.h(); y++)
			{
				memcpy(&p[(size_t)y * pitch * 4], in.px(0, y), (size_t)in.w() * 4);
				for (uint32_t x = in.w(); x < pitch; x++)
					p[((size_t)y * pitch + x) * 4 + 3] = 0;
			}
			return p;
		};

		for (const auto& lp : g_loaded)
		{
			const loaded& in = *lp;
			bool listed = false;
			for (const char* pN : s_names)
				listed = listed || !strcmp(in.m_pFile->m_pName, pN);
			if (!listed)
				continue;

			bool exact_alpha = false;
			for (size_t i = 3; i < in.m_rgba.size(); i += 4)
				exact_alpha = exact_alpha || (in.m_rgba[i] != 255);

			if (case_begin("image/rgba32/xcode/%s", in.m_id.c_str()))
			{
				image_transcoder f, r, rp;
				const uint32_t pitch = in.w() + 3;
				const bytes pad = in.m_ok ? padded(in, pitch) : bytes();
				if ((!in.m_ok) || (!f.init(in.m_data.data(), in.m_data.size_u32(), in.m_pFile->m_fmt, in.m_dec)) ||
					(!r.init_rgba32(in.m_rgba.data(), in.w(), in.h())) || (!rp.init_rgba32(pad.data(), in.w(), in.h(), pitch, false)))
					case_fail("the input couldn't be prepared");
				else
				{
					if ((r.get_has_alpha() != (exact_alpha ? 1u : 0u)) || (rp.get_has_alpha() != (exact_alpha ? 1u : 0u)))
						case_fail("raw has_alpha %u/%u, the pixels %u", r.get_has_alpha(), rp.get_has_alpha(), exact_alpha);
					for (tf fmt : g_formats)
					{
						if (is_pvrtc1(fmt) && ((!basisu::is_pow2(in.w())) || (!basisu::is_pow2(in.h()))))
							continue;
						for (uint32_t v = 0; v < 7; v++)
						{
							out_spec s;
							s.m_fmt = fmt;
							switch (v)
							{
							case 1: s.m_flags = cDecodeFlagsHighQuality | cDecodeFlagsBC7ExactOpaqueAlpha; break;
							case 2: s.set_sw(2, 0, 1, cImageSwizzleOne); break;
							case 3: s.m_y_flip = true; break;
							case 4: s.set_sw(3, 1, 0, 2); s.m_y_flip = true; break;
							case 5: if (in.alpha() != exact_alpha) continue; s.m_flags = cDecodeFlagsTranscodeAlphaDataToOpaqueFormats; break;
							case 6:
								if (is_pvrtc1(fmt)) continue;
								s.m_pitch = is_unc(fmt) ? in.w() + 5 : in.nbx() + 2;
								s.m_units = is_unc(fmt) ? s.m_pitch * in.h() : s.m_pitch * in.nby();
								break;
							default: break;
							}
							bytes a, b, c;
							const bool oa = do_xc(f, in, s, 0xCD, a), ob = do_xc(r, in, s, 0xCD, b), oc = do_xc(rp, in, s, 0xCD, c);
							if ((!oa) || (!ob) || (!oc) || (a != b) || (a != c))
								case_fail("%s variant %u: file %u, raw %u, raw padded %u, raw %s, padded %s", fmt_name(fmt), v, oa, ob, oc,
									(a == b) ? "identical" : "DIFFERS", (a == c) ? "identical" : "DIFFERS");
						}
					}
				}
				case_end();
			}

			if (case_begin("image/rgba32/mip/%s", in.m_id.c_str()))
			{
				image_transcoder f, r;
				const uint32_t pitch = in.w() + 1;
				const bytes pad = in.m_ok ? padded(in, pitch) : bytes();
				if ((!in.m_ok) || (!f.init(in.m_data.data(), in.m_data.size_u32(), in.m_pFile->m_fmt, in.m_dec)) || (!r.init_rgba32(pad.data(), in.w(), in.h(), pitch)))
					case_fail("the input couldn't be prepared");
				else
				{
					static const tf s_fmts[] = { tf::cTFBC7_RGBA, tf::cTFETC1_RGB, tf::cTFASTC_LDR_4x4_RGBA, tf::cTFBC1_RGB, tf::cTFRGBA32, tf::cTFPVRTC1_4_RGBA };
					for (tf fmt : s_fmts)
						for (uint32_t v = 0; v < 7; v++)
						{
							image_mip_params p;
							p.m_fmt = fmt;
							switch (v)
							{
							case 1: p.m_filter = image_mip_filter::cCR4; break;
							case 2: p.m_srgb_mask = cImageMipSRGBMaskNone; p.m_div4_mode = image_mip0_div4_mode::cReplicate; break;
							case 3: p.m_srgb_mask = cImageMipSRGBMaskRGBA; p.m_div4_mode = image_mip0_div4_mode::cPointResample; p.m_filter = image_mip_filter::cCR4; break;
							case 4: p.m_y_flip = true; p.m_swizzle[0] = 2; p.m_swizzle[1] = 0; p.m_swizzle[2] = 1; p.m_swizzle[3] = cImageSwizzleOne; break;
							case 5: p.m_max_levels = 3; p.m_smallest_dimension = 4; p.m_fixup = image_mip_fixup::cNormalizeXYZ; p.m_srgb_mask = 0; break;
							case 6: p.m_y_flip = true; p.m_div4_mode = image_mip0_div4_mode::cReplicate; p.m_filter = image_mip_filter::cCR4; break;
							default: break;
							}
							image_mip_chain_info fi, ri;
							const bool fok = f.get_mip_chain_info(p, fi), rok = r.get_mip_chain_info(p, ri);
							if (fok != rok)
								case_fail("%s variant %u: get_mip_chain_info() file %u, raw %u", fmt_name(fmt), v, fok, rok);
							if (!fok)
								continue;	// PVRTC1 at a non power of 2 size: a quiet false for both
							std::vector<bytes> a, b;
							const bool oa = run_chain(f, p, 0xCD, a), ob = run_chain(r, p, 0xCD, b);
							if ((!oa) || (!ob) || (a != b))
								case_fail("%s variant %u: file %u, raw %u, %s", fmt_name(fmt), v, oa, ob, (a == b) ? "identical" : "the chains DIFFER");
						}

					// Threaded raw == serial raw.
					basisu::job_pool jp(2);
					counting_pool cp(jp);
					image_mip_params p;
					p.m_fmt = tf::cTFBC7_RGBA;
					image_mip_chain_info ci;
					uint64_t expected_tasks = 0;
					if (r.get_mip_chain_info(p, ci))
						for (uint32_t lv = 0; lv < ci.m_total_levels; lv++)
							expected_tasks += rt_encode_bands(ci.m_levels[lv].m_num_blocks_x, ci.m_levels[lv].m_num_blocks_y, 2);
					std::vector<bytes> serial, thr;
					const bool os = run_chain(r, p, 0xCD, serial);
					p.m_decode_flags = cDecodeFlagsAllowJobPool;
					bool ot;
					{
						basisu::transcoder_job_pool_scope scope(&cp);
						ot = run_chain(r, p, 0xCD, thr);
					}
					if ((!os) || (!ot) || (serial != thr))
						case_fail("BC7 raw chain: 2 threads differ from serial (%u, %u)", os, ot);
					if (cp.m_tasks.load() != expected_tasks)
						case_fail("BC7 raw chain: %llu tasks queued, expected %llu", (unsigned long long)cp.m_tasks.load(), (unsigned long long)expected_tasks);
				}
				case_end();
			}
		}

		// Large raw RGBA mip chain (>=1024 blocks) so the job pool genuinely bands and queues tasks (not a 0-task placebo).
		if (case_begin("image/rgba32/mip/threaded_256x128"))
		{
			const uint32_t w = 256, h = 128, pitch = w + 3;
			bytes pad((size_t)pitch * h * 4, 0x5A);
			for (uint32_t y = 0; y < h; y++)
			{
				for (uint32_t x = 0; x < w; x++)
				{
					uint8_t* p = &pad[((size_t)y * pitch + x) * 4];
					p[0] = (uint8_t)((x * 5 + y * 3) & 255);
					p[1] = (uint8_t)((x * 11 ^ y * 7) & 255);
					p[2] = (uint8_t)((255 - x + y * 2) & 255);
					p[3] = (uint8_t)(((x + y) & 7) ? 255 : ((x * 3 + y) & 255));
				}
				for (uint32_t x = w; x < pitch; x++)
					pad[((size_t)y * pitch + x) * 4 + 3] = 0;
			}
			image_transcoder r;
			if (!r.init_rgba32(pad.data(), w, h, pitch))
				case_fail("init_rgba32(256x128) failed");
			else
			{
				basisu::job_pool jp(2);
				counting_pool cp(jp);
				image_mip_params p;
				p.m_fmt = tf::cTFBC7_RGBA;
				image_mip_chain_info ci;
				uint64_t expected_tasks = 0;
				if (!r.get_mip_chain_info(p, ci))
					case_fail("get_mip_chain_info(256x128) failed");
				else
				{
					for (uint32_t lv = 0; lv < ci.m_total_levels; lv++)
						expected_tasks += rt_encode_bands(ci.m_levels[lv].m_num_blocks_x, ci.m_levels[lv].m_num_blocks_y, 2);
					std::vector<bytes> serial, thr;
					const bool os = run_chain(r, p, 0xCD, serial);
					p.m_decode_flags = cDecodeFlagsAllowJobPool;
					bool ot;
					{
						basisu::transcoder_job_pool_scope scope(&cp);
						ot = run_chain(r, p, 0xCD, thr);
					}
					if ((!os) || (!ot) || (serial != thr))
						case_fail("BC7 raw 256x128 chain: 2 threads differ from serial (%u, %u)", os, ot);
					if (cp.m_tasks.load() != expected_tasks)
						case_fail("BC7 raw 256x128 chain: %llu tasks queued, expected %llu", (unsigned long long)cp.m_tasks.load(), (unsigned long long)expected_tasks);
					if (g_rt_default_banding && (!cp.m_tasks.load()))
						case_fail("BC7 raw 256x128 chain: 0 tasks queued with default banding limits");
				}
			}
			case_end();
		}

		const loaded* pA = find_loaded("k23_61x37_rgba.png", jpeg_decoder::cWuffs);
		if (!pA)
			pA = find_loaded("k23_64x48.jpg", jpeg_decoder::cLibJPEG);
		if (!pA)
			pA = find_loaded("k23_61x37_rgba_ll.jxl", jpeg_decoder::cLibJXL);

		if (case_begin("image/rgba32/info"))
		{
			if (!is_image_input_supported(image_format::cRGBA32))
				case_fail("is_image_input_supported(cRGBA32) is false");
			for (jpeg_decoder dec : g_all_decs)
				if (!is_image_input_supported(image_format::cRGBA32, dec))
					case_fail("is_image_input_supported(cRGBA32, %s) is false", dec_name(dec));
			if (pA && pA->m_ok)
			{
				for (bool srgb : { true, false })
				{
					image_transcoder r;
					if (!r.init_rgba32(pA->m_rgba.data(), pA->w(), pA->h(), 0, srgb))
					{
						case_fail("init_rgba32() failed");
						continue;
					}
					const image_info& i = r.get_info();
					if ((i.m_format != image_format::cRGBA32) || (i.m_decoder != jpeg_decoder::cNone) || (i.m_width != pA->w()) || (i.m_height != pA->h()) ||
						(i.m_num_comps != 4) || (i.m_is_srgb != srgb) || (r.is_srgb() != srgb) || (i.m_is_hdr) || (!r.is_valid()) || (!r.start_transcoding()) ||
						(r.get_levels() != 1) || (r.get_width() != pA->w()) || (r.get_height() != pA->h()))
						case_fail("srgb %u: get_info() fmt %u dec %u %ux%u comps %u srgb %u hdr %u", srgb, (uint32_t)i.m_format, (uint32_t)i.m_decoder, i.m_width, i.m_height,
							i.m_num_comps, i.m_is_srgb, i.m_is_hdr);
					for (uint32_t k = 0; k < (uint32_t)tf::cTFTotalTextureFormats; k++)
						if (r.is_transcode_format_supported((tf)k) != in_format_set((tf)k))
							case_fail("is_transcode_format_supported(%s) = %u", fmt_name((tf)k), r.is_transcode_format_supported((tf)k));
					// get_swizzled_has_alpha(): A from A is the exact alpha; the other rules unchanged.
					if ((r.get_swizzled_has_alpha() != i.m_has_alpha) || (!r.get_swizzled_has_alpha(-1, -1, -1, 0)) || (r.get_swizzled_has_alpha(-1, -1, -1, cImageSwizzleOne)))
						case_fail("get_swizzled_has_alpha() rules");
					r.clear();
					if (r.is_valid() || r.get_width() || (r.get_info().m_format != image_format::cInvalid))
						case_fail("clear() left it valid");
				}
			}
			else
				case_fail("the input couldn't be prepared");
			case_end();
		}

		if ((case_begin("image/rgba32/has_alpha")) && (!skip_no_png()))
		{
			{
				// An RGBA PNG whose alpha is all 255: the decoder reports alpha (conservative), the raw pixels don't (exact).
				const uint32_t w = 23, h = 9;
				bytes rgba((size_t)w * h * 4);
				for (size_t i = 0; i < (size_t)w * h; i++)
				{
					rgba[i * 4 + 0] = (uint8_t)(i * 7); rgba[i * 4 + 1] = (uint8_t)(i * 13 + 5); rgba[i * 4 + 2] = (uint8_t)(255 - i); rgba[i * 4 + 3] = 255;
				}
				std::unique_ptr<synth_input> si = make_png_input("rgba32_opaque.png", w, h, rgba);
				const loaded& l = si->m_l;
				image_transcoder f, r;
				if ((!l.m_ok) || (!f.init(l.m_data.data(), l.m_data.size_u32(), image_format::cPNG, jpeg_decoder::cWuffs)) || (!r.init_rgba32(rgba.data(), w, h)))
					case_fail("the input couldn't be prepared");
				else
				{
					if ((!f.get_has_alpha()) || (r.get_has_alpha()))
						case_fail("opaque RGBA: file has_alpha %u (expected 1, conservative), raw %u (expected 0, exact)", f.get_has_alpha(), r.get_has_alpha());
					// Without alpha-to-opaque the output doesn't depend on has_alpha: identical.
					for (tf fmt : g_formats)
					{
						if (is_pvrtc1(fmt))
							continue;
						out_spec s;
						s.m_fmt = fmt;
						bytes a, b;
						if ((!do_xc(f, l, s, 0xCD, a)) || (!do_xc(r, l, s, 0xCD, b)) || (a != b))
							case_fail("%s: opaque raw != file", fmt_name(fmt));
					}
					// The documented consequence: alpha-to-opaque ETC1 encodes A only when the image has alpha.
					out_spec s, s2;
					s.m_fmt = s2.m_fmt = tf::cTFETC1_RGB;
					s2.m_flags = cDecodeFlagsTranscodeAlphaDataToOpaqueFormats;
					bytes plain, raw_a2o, file_a2o;
					if ((!do_xc(r, l, s, 0xCD, plain)) || (!do_xc(r, l, s2, 0xCD, raw_a2o)) || (!do_xc(f, l, s2, 0xCD, file_a2o)) || (raw_a2o != plain) || (file_a2o == plain))
						case_fail("alpha-to-opaque ETC1: raw == plain %u (expected 1), file == plain %u (expected 0)", raw_a2o == plain, file_a2o == plain);
				}
				// One A of 254 anywhere (first, middle, last texel) gives alpha; alpha 0 in a pitch gap doesn't.
				for (size_t at : { (size_t)0, (size_t)(w * h / 2), (size_t)(w * h - 1) })
				{
					bytes t = rgba;
					t[at * 4 + 3] = 254;
					image_transcoder r2;
					if ((!r2.init_rgba32(t.data(), w, h)) || (!r2.get_has_alpha()))
						case_fail("A 254 at texel %u: no alpha", (uint32_t)at);
				}
				bytes gap((size_t)(w + 2) * h * 4, 255);
				for (uint32_t y = 0; y < h; y++)
					for (uint32_t x = w; x < w + 2; x++)
						gap[((size_t)y * (w + 2) + x) * 4 + 3] = 0;
				image_transcoder r3;
				if ((!r3.init_rgba32(gap.data(), w, h, w + 2)) || (r3.get_has_alpha()))
					case_fail("alpha 0 in the pitch gap gave alpha");
			}
			case_end();
		}

		if (case_begin("image/rgba32/srgb_mips"))
		{
			if (pA && pA->m_ok)
			{
				image_transcoder r1, r0;
				if ((!r1.init_rgba32(pA->m_rgba.data(), pA->w(), pA->h(), 0, true)) || (!r0.init_rgba32(pA->m_rgba.data(), pA->w(), pA->h(), 0, false)))
					case_fail("init_rgba32() failed");
				else
				{
					image_mip_params p;	// m_srgb_mask: cImageMipSRGBMaskRGB
					std::vector<bytes> a, b, c;
					const bool o1 = run_chain(r1, p, 0xCD, a), o0 = run_chain(r0, p, 0xCD, b);
					p.m_srgb_mask = cImageMipSRGBMaskNone;
					const bool on = run_chain(r1, p, 0xCD, c);
					if ((!o1) || (!o0) || (!on) || (a != b))
						case_fail("the srgb argument changed the chain (it's only reported), or a chain failed");
					if ((a.size() < 2) || (a == c))
						case_fail("m_srgb_mask RGB and none gave the same chain");
				}
			}
			else
				case_fail("the input couldn't be prepared");
			case_end();
		}

		// Caller errors: false, the object cleared (a previous valid init is gone), one record.
		{
			static const uint8_t s_px[16] = { 1, 2, 3, 255, 4, 5, 6, 255, 7, 8, 9, 255, 10, 11, 12, 255 };
			bytes big((size_t)(BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION + 1) * 4, 255);
			struct rule { const char* m_pName; const void* m_p; uint32_t m_w, m_h, m_pitch; };
			const rule rules[] = { { "null_pixels", nullptr, 2, 2, 0 }, { "zero_width", s_px, 0, 2, 0 }, { "zero_height", s_px, 2, 0, 0 },
				{ "width_over_cap", big.data(), BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION + 1, 1, 0 }, { "height_over_cap", big.data(), 1, BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION + 1, 0 },
				{ "pitch_below_width", s_px, 2, 1, 1 } };
			for (const rule& ru : rules)
			{
				if (!case_begin("image/rgba32/misuse/%s", ru.m_pName))
					continue;
				image_transcoder r;
				if (!r.init_rgba32(s_px, 2, 2))
					case_fail("the valid init failed");
				const bool res = r.init_rgba32(ru.m_p, ru.m_w, ru.m_h, ru.m_pitch);
				expect_caller_error(s_file, "init_rgba32");
				if (res || r.is_valid() || r.get_width() || (r.get_info().m_format != image_format::cInvalid))
					case_fail("accepted (%u), or the object wasn't cleared", res);
				if ((!r.init_rgba32(s_px, 2, 2)) || (!r.is_valid()))
					case_fail("a valid init after the misuse failed");
				case_end();
			}
			if (case_begin("image/rgba32/misuse/extent_over_size_t"))
			{
				// 64-bit: the largest pitch with one row is fine (only width pixels are read). 32-bit: two such rows don't fit size_t.
				image_transcoder r;
				if (sizeof(size_t) >= 8)
				{
					if ((!r.init_rgba32(s_px, 2, 1, 0xFFFFFFFFu)) || r.get_has_alpha())
						case_fail("64-bit: pitch 0xFFFFFFFF with one row was rejected");
				}
				else
				{
					const bool res = r.init_rgba32(s_px, 2, 2, 0xFFFFFFFFu);
					expect_caller_error(s_file, "init_rgba32");
					if (res || r.is_valid())
						case_fail("32-bit: an extent over size_t was accepted");
				}
				case_end();
			}
			if (case_begin("image/rgba32/misuse/file_entries"))
			{
				// cRGBA32 isn't a file format: get_image_info() and init() are caller errors (info cleared); init() with cNone as the decoder too.
				image_info info;
				info.m_width = 7;
				const bool r1 = get_image_info(s_px, sizeof(s_px), image_format::cRGBA32, info);
				expect_caller_error(s_file, "read_info");
				image_transcoder t;
				const bool r2 = t.init(s_px, sizeof(s_px), image_format::cRGBA32);
				expect_caller_error(s_file, "read_info");
				bytes png;
				bool r3 = false;
				if (!read_input("k23_61x37.png", png))
					case_fail("can't read k23_61x37.png");
				else
				{
					r3 = t.init(png.data(), png.size_u32(), image_format::cPNG, jpeg_decoder::cNone);
					expect_caller_error(s_file, "check_decoder_arg");
				}
				if (r1 || r2 || r3 || (!info_is_clear(info)) || t.is_valid())
					case_fail("accepted (%u %u %u), or the info wasn't cleared", r1, r2, r3);
				case_end();
			}
			if (case_begin("image/rgba32/cap"))
			{
				// 16384x1 and 1x16384 (the cap) work: RGBA32 out == in.
				bytes px((size_t)BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION * 4);
				for (size_t i = 0; i < px.size(); i++)
					px[i] = (uint8_t)(i * 31 + (i >> 9));
				for (uint32_t k = 0; k < 2; k++)
				{
					const uint32_t w = k ? 1 : BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION, h = k ? BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION : 1;
					image_transcoder r;
					bytes out(px.size());
					if ((!r.init_rgba32(px.data(), w, h)) || (!r.transcode_image_level(out.data(), w * h, tf::cTFRGBA32)) || (out != px) || (!r.get_has_alpha()))
						case_fail("%ux%u failed or changed the pixels", w, h);
				}
				case_end();
			}
		}
	}

#endif // BASISD_SUPPORT_IMAGE_DECODER_WUFFS || BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG || BASISD_SUPPORT_IMAGE_DECODER_LIBJXL

#if BASISD_SUPPORT_IMAGE_DECODER_WUFFS || BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG || BASISD_SUPPORT_IMAGE_DECODER_LIBJXL
	// ---- image/wuffs_more/<file>: QOI, TGA, BMP and GIF (Wuffs). Each file holds exactly the pixels of its reference PNG (test_files/image_input/
	// gen_image_input.py --wuffs_more), so everything must match the PNG's: the info (except the format), every target's single level (flags, flip,
	// swizzle), and every mip chain parameter set. Truncated and corrupt files are errors.
	// m_comps, m_alpha: what Wuffs reports for the file (with m_same_info, also the reference PNG's report). The pixels always match the PNG's.
	struct wm_file { const char* m_pName; image_format m_fmt; uint32_t m_w, m_h; int m_comps; bool m_alpha; const char* m_pRef; bool m_same_info; };
	static const wm_file g_wm_files[] = {
		{ "k23_61x37.qoi", image_format::cQOI, 61, 37, 3, false, "k23_61x37.png", true }, { "k23_61x37_rgba.qoi", image_format::cQOI, 61, 37, 4, true, "k23_61x37_rgba.png", true },
		{ "k23_61x37_lin.qoi", image_format::cQOI, 61, 37, 3, false, "k23_61x37.png", true },	// QOI's linear colorspace byte: Wuffs doesn't report it, still sRGB
		{ "../bicycle_alpha.qoi", image_format::cQOI, 328, 340, 4, true, "bicycle_alpha_ref.png", true },
		{ "k23_61x37.tga", image_format::cTGA, 61, 37, 3, false, "k23_61x37.png", true }, { "k23_61x37_rle.tga", image_format::cTGA, 61, 37, 3, false, "k23_61x37.png", true },
		{ "k23_61x37_rgba.tga", image_format::cTGA, 61, 37, 4, true, "k23_61x37_rgba.png", true }, { "k23_61x37_rgba_rle.tga", image_format::cTGA, 61, 37, 4, true, "k23_61x37_rgba.png", true },
		{ "k23_61x37_gray.tga", image_format::cTGA, 61, 37, 1, false, "k23_61x37_gray.png", true },
		// TGA (ffmpeg): color-mapped with 24-bit palette entries (opaque) and 32-bit ones (index 0 transparent); 16 bits per pixel (5-5-5: Wuffs
		// reports alpha, the documented rule; its pixels decode opaque).
		{ "k23_61x37_cmap.tga", image_format::cTGA, 61, 37, 3, false, "k23_61x37_pal.png", true },
		{ "k23_61x37_cmap_trns.tga", image_format::cTGA, 61, 37, 4, true, "k23_61x37_pal_trns0.png", true },
		{ "k23_61x37_16.tga", image_format::cTGA, 61, 37, 4, true, "k23_61x37_q555.png", false },
		{ "k23_61x37.bmp", image_format::cBMP, 61, 37, 3, false, "k23_61x37.png", true },
		{ "k23_61x37_rgba.bmp", image_format::cBMP, 61, 37, 4, true, "k23_61x37_rgba.png", true },	// ImageMagick: 32-bit with an alpha mask
		{ "k23_61x37_x.bmp", image_format::cBMP, 61, 37, 3, false, "k23_61x37.png", true },	// 32-bit BI_RGB: the 4th byte isn't alpha
		// BMP (ImageMagick): palette 1/4/8-bit, RLE8; (ffmpeg) 16-bit BI_RGB 5-5-5, BI_BITFIELDS 5-6-5 and 4-4-4. All opaque (no alpha mask).
		{ "k23_61x37_1bit.bmp", image_format::cBMP, 61, 37, 3, false, "k23_61x37_p2.png", true }, { "k23_61x37_4bit.bmp", image_format::cBMP, 61, 37, 3, false, "k23_61x37_p16.png", true },
		{ "k23_61x37_8bit.bmp", image_format::cBMP, 61, 37, 3, false, "k23_61x37_pal.png", true }, { "k23_61x37_rle8.bmp", image_format::cBMP, 61, 37, 3, false, "k23_61x37_pal.png", true },
		{ "k23_61x37_555.bmp", image_format::cBMP, 61, 37, 3, false, "k23_61x37_q555.png", true }, { "k23_61x37_565.bmp", image_format::cBMP, 61, 37, 3, false, "k23_61x37_q565.png", true },
		{ "k23_61x37_444.bmp", image_format::cBMP, 61, 37, 3, false, "k23_61x37_q444.png", true },
		{ "k23_61x37_pal.gif", image_format::cGIF, 61, 37, 3, false, "k23_61x37_pal.png", true }, { "k23_61x37_pal_il.gif", image_format::cGIF, 61, 37, 3, false, "k23_61x37_pal.png", true },
		{ "k23_61x37_pal_trns.gif", image_format::cGIF, 61, 37, 4, true, "k23_61x37_pal_trns0.png", true },
		{ "k23_32x32_anim.gif", image_format::cGIF, 32, 32, 3, false, "k23_32x32_anim_f0.png", true } };	// the first of 2 frames

	// GIF pixels no frame covers: the background color Wuffs reports for the first frame (wuffs_base__frame_config__background_color(); Wuffs v0.4's GIF
	// decoder without quirks: transparent black). The one place a fill change touches.
	static const uint8_t g_gif_uncovered_fill[4] = { 0, 0, 0, 0 };

	// KNOWN compiler issue: MSVC 19.5x (VS 2026, cl 19.50+; seen with 19.52.37032) for x64 at /O1, /O2 and /Ox miscompiles Wuffs v0.4's
	// wuffs_bmp__decoder__swizzle_rle (a pointer bounds check is threaded past), so a TRUNCATED RLE BMP reads past its buffer. Complete RLE
	// BMPs decode correctly; Wuffs' source is correct (cl 19.44/19.29, clang-cl, gcc, clang and /Od are fine). Only the RLE BMP's prefix sweep
	// is skipped there: it reports its own skipped case <file>/truncated (the file's case still runs every other check).
#if defined(_MSC_VER) && !defined(__clang__) && (defined(_M_X64) || defined(_M_ARM64)) && (_MSC_VER >= 1950)
	static const bool g_msvc_x64_rle_bmp_bug = true;
#else
	static const bool g_msvc_x64_rle_bmp_bug = false;
#endif
	static const char g_msvc_x64_rle_bmp_bug_msg[] = "KNOWN: MSVC 19.5x x64/ARM64 optimizer bug miscompiles Wuffs swizzle_rle on truncated RLE BMP (a compiler issue, not "
		"Wuffs or basisu; basis_universal_test KNOWN.json K-MSVC-X64-WUFFS-BMP-RLE-TRUNC)";
	static bool wm_load(const src_file& f, const char* pName, image_format fmt, bytes& data, loaded& l, image_transcoder& t)
	{
		if (!read_input(pName, data))
		{
			case_fail("can't read %s", pName);
			return false;
		}
		l.m_pFile = &f;
		l.m_dec = jpeg_decoder::cWuffs;
		if (!get_image_info(data.data(), data.size_u32(), fmt, l.m_info))
		{
			case_fail("%s: get_image_info() failed", pName);
			return false;
		}
		if (!t.init(data.data(), data.size_u32(), fmt))
		{
			case_fail("%s: init() failed", pName);
			return false;
		}
		return true;
	}

	static void check_wuffs_more()
	{
		const uint32_t num_fmts = (uint32_t)(sizeof(g_formats) / sizeof(g_formats[0]));
		for (const wm_file& w : g_wm_files)
		{
			src_file f;
			f.m_pName = w.m_pName;
			f.m_fmt = w.m_fmt;
			f.m_w = w.m_w;
			f.m_h = w.m_h;
			f.m_comps = w.m_comps;
			f.m_pRef = w.m_pRef;
			const char* pCaseName = (f.m_pName[0] == '.') ? (f.m_pName + 3) : f.m_pName;
			const bool rle_bmp_bug = g_msvc_x64_rle_bmp_bug && (strstr(f.m_pName, "_rle8.bmp") != nullptr);
			if (case_begin("image/wuffs_more/%s", pCaseName))
			{
				do
				{
					if (!is_image_input_supported(f.m_fmt))
					{
						case_skip("Wuffs isn't compiled in");
						break;
					}
					bytes data, ref_data;
					loaded in, ref;
					image_transcoder t, rt;
					if ((!wm_load(f, f.m_pName, f.m_fmt, data, in, t)) || (!wm_load(f, f.m_pRef, image_format::cPNG, ref_data, ref, rt)))
						break;

					// The info: Wuffs' report, the same as the PNG's (except the format); always sRGB.
					const image_info& i = in.m_info;
					const image_info& r = ref.m_info;
					vlog("  %s: %ux%u comps %u alpha %u srgb %u\n", f.m_pName, i.m_width, i.m_height, i.m_num_comps, i.m_has_alpha, i.m_is_srgb);
					if ((i.m_format != f.m_fmt) || (i.m_decoder != jpeg_decoder::cWuffs) || (i.m_width != f.m_w) || (i.m_height != f.m_h) || (i.m_num_comps != (uint32_t)f.m_comps) ||
						(i.m_has_alpha != w.m_alpha) || (!i.m_is_srgb) || (i.m_is_hdr))
						case_fail("get_image_info(): format %u decoder %s %ux%u comps %u alpha %u srgb %u hdr %u, expected format %u wuffs %ux%u comps %i srgb 1 hdr 0", (uint32_t)i.m_format,
							dec_name(i.m_decoder), i.m_width, i.m_height, i.m_num_comps, i.m_has_alpha, i.m_is_srgb, i.m_is_hdr, (uint32_t)f.m_fmt, f.m_w, f.m_h, f.m_comps);
					if ((r.m_width != i.m_width) || (r.m_height != i.m_height) || (r.m_is_srgb != i.m_is_srgb) ||
						(w.m_same_info && ((r.m_num_comps != i.m_num_comps) || (r.m_has_alpha != i.m_has_alpha))))
						case_fail("the reference %s reports %ux%u comps %u alpha %u srgb %u", f.m_pRef, r.m_width, r.m_height, r.m_num_comps, r.m_has_alpha, r.m_is_srgb);
					const image_info& ti = t.get_info();
					if ((ti.m_format != i.m_format) || (ti.m_num_comps != i.m_num_comps) || (t.get_has_alpha() != (uint32_t)i.m_has_alpha) || (t.is_srgb() != i.m_is_srgb) ||
						(t.get_width() != i.m_width) || (t.get_height() != i.m_height))
						case_fail("init(): the transcoder's info differs from get_image_info()'s");
					if ((i.m_width != r.m_width) || (i.m_height != r.m_height))
						break;

					// Every target, single level: byte-identical to the PNG's (or both refused: PVRTC1 at a non-power-of-2 size).
					uint32_t compared = 0;
					for (tf fmt : g_formats)
					{
						for (uint32_t v = 0; v < 5; v++)
						{
							out_spec s;
							s.m_fmt = fmt;
							switch (v)
							{
							case 1: s.m_flags = cDecodeFlagsHighQuality; break;
							case 2: s.m_y_flip = true; break;
							case 3: s.set_sw(2, 0, 1, 3); break;
							case 4: s.m_flags = cDecodeFlagsTranscodeAlphaDataToOpaqueFormats; s.set_sw(1, 2, 0, 3); s.m_y_flip = true; break;
							default: break;
							}
							// A file whose alpha report differs from its PNG's (m_same_info false): cDecodeFlagsTranscodeAlphaDataToOpaqueFormats follows the report.
							if ((!w.m_same_info) && (s.m_flags & cDecodeFlagsTranscodeAlphaDataToOpaqueFormats))
								continue;
							bytes a, b;
							const bool ok_a = do_xc(t, in, s, 0xCD, a), ok_b = do_xc(rt, ref, s, 0xCD, b);
							if ((ok_a != ok_b) || (ok_a && (!same(a, b))))
								case_fail("%s variant %u: ok %u vs the PNG's %u, %s", fmt_name(fmt), v, ok_a, ok_b, (ok_a && ok_b) ? "the bytes differ" : "");
							if ((!ok_a) && (!(is_pvrtc1(fmt) && !(basisu::is_pow2(in.w()) && basisu::is_pow2(in.h())))))
								case_fail("%s variant %u: the transcode failed", fmt_name(fmt), v);
							compared += ok_a ? 1 : 0;
						}
					}

					// Every mip chain parameter set, every target.
					for (uint32_t pi = 0; pi < NUM_MIP_PSETS; pi++)
					{
						const char* pSet = "";
						image_mip_params p = mip_pset(pi, &pSet);
						for (uint32_t k = 0; k < num_fmts; k++)
						{
							p.m_fmt = g_formats[k];
							if ((!w.m_same_info) && (p.m_decode_flags & cDecodeFlagsTranscodeAlphaDataToOpaqueFormats))
								continue;
							std::vector<bytes> oa, ob;
							const bool ok_a = run_chain(t, p, 0xCD, oa), ok_b = run_chain(rt, p, 0xCD, ob);
							bool eq = (ok_a == ok_b) && (oa.size() == ob.size());
							for (size_t j = 0; eq && ok_a && (j < oa.size()); j++)
								eq = same(oa[j], ob[j]);
							if (!eq)
								case_fail("mip chain %s %s: ok %u vs the PNG's %u, levels %u vs %u, or the bytes differ", pSet, fmt_name(p.m_fmt), ok_a, ok_b, (uint32_t)oa.size(), (uint32_t)ob.size());
							compared += ok_a ? 1 : 0;
						}
					}
					vlog("  %u outputs equal the PNG's\n", compared);

					// Truncated: every prefix (every byte near the start and the end, every 7th in between) is either rejected (get_image_info()/init(), or the transcode
					// fails without writing), or Wuffs had every pixel it needs (it doesn't read e.g. a QOI end marker, a TGA footer, a GIF trailer or later frames):
					// then the output equals the whole file's. The file cut to 60% must be rejected (not the animated GIF: its first frame ends before 60%).
					// Measured with Wuffs v0.4 (gcc, clang, MSVC Debug): QOI and BMP reject every prefix; TGA accepts a missing footer (26 bytes, optional in TGA),
					// GIF a missing trailer (1 byte), the animated GIF any prefix holding its whole first frame. MSVC 19.5x x64: not the RLE BMP's sweep
					// (g_msvc_x64_rle_bmp_bug, a KNOWN compiler issue: the skipped case <file>/truncated below).
					if (!rle_bmp_bug)
					{
						const bool anim = (strstr(f.m_pName, "_anim.") != nullptr);
						bytes whole;
						out_spec s32;
						do_xc(t, in, s32, 0xCD, whole);
						uint32_t accepted = 0, shortest = 0;
						const uint32_t size = data.size_u32();
						for (uint32_t n = 1; n < size; n += ((n < 300) || (n + 300 >= size)) ? 1 : 7)
						{
							// The prefix in its own buffer of exactly n bytes, as a truncated file is (nothing valid follows it in memory).
							bytes cut;
							cut.resize(n);
							memcpy(cut.data(), data.data(), n);
							image_transcoder tt;
							bytes out;
							bool untouched = false;
							if (!tt.init(cut.data(), n, f.m_fmt))
								continue;
							if (!do_xc(tt, in, s32, 0xCD, out, &untouched))
							{
								if (!untouched)
									case_fail("%u of %u bytes: the transcode failed after writing the output", n, size);
								continue;
							}
							if (!same(out, whole))
								case_fail("%u of %u bytes: accepted with different pixels", n, size);
							if (!accepted)
								shortest = n;
							accepted++;
							if ((!anim) && ((uint64_t)n * 10 <= (uint64_t)size * 6))
								case_fail("%u of %u bytes (<= 60%%): accepted", n, size);
						}
						vlog("  truncation: %u prefixes accepted (shortest %u of %u bytes, all with the whole file's pixels)\n", accepted, shortest, size);
					}
				} while (false);
				case_end();
			}
			if (rle_bmp_bug && case_begin("image/wuffs_more/%s/truncated", pCaseName))
			{
				case_skip(is_image_input_supported(f.m_fmt) ? g_msvc_x64_rle_bmp_bug_msg : "Wuffs isn't compiled in");
				case_end();
			}
		}

		// image/wuffs_more/gif_subframe: a 48x40 GIF whose only frame is 32x24 at (5,7) (ImageMagick). Alpha is reported (the frame doesn't cover the
		// image); inside the frame the pixels are k23_32x24_f.png's, outside g_gif_uncovered_fill. Also flipped (y_flip).
		if (case_begin("image/wuffs_more/gif_subframe"))
		{
			bytes d, fd;
			image_info info, fi;
			image_transcoder t, ft;
			if (!is_image_input_supported(image_format::cGIF))
				case_skip("Wuffs isn't compiled in");
			else if ((!read_input("k23_48x40_sub.gif", d)) || (!read_input("k23_32x24_f.png", fd)))
				case_fail("can't read k23_48x40_sub.gif / k23_32x24_f.png");
			else if ((!get_image_info(d.data(), d.size_u32(), image_format::cGIF, info)) || (!t.init(d.data(), d.size_u32(), image_format::cGIF)) ||
				(!get_image_info(fd.data(), fd.size_u32(), image_format::cPNG, fi)) || (!ft.init(fd.data(), fd.size_u32(), image_format::cPNG)))
				case_fail("get_image_info() / init() failed");
			else if ((info.m_width != 48) || (info.m_height != 40) || (info.m_num_comps != 4) || (!info.m_has_alpha) || (fi.m_width != 32) || (fi.m_height != 24))
				case_fail("info: %ux%u comps %u alpha %u (expected 48x40 comps 4 alpha 1), frame %ux%u", info.m_width, info.m_height, info.m_num_comps, info.m_has_alpha,
					fi.m_width, fi.m_height);
			else
			{
				std::vector<uint8_t> frame(32 * 24 * 4), expect(48 * 40 * 4);
				if (!ft.transcode_image_level(frame.data(), 32 * 24, tf::cTFRGBA32))
					case_fail("the frame PNG's RGBA32 transcode failed");
				for (uint32_t y = 0; y < 40; y++)
					for (uint32_t x = 0; x < 48; x++)
					{
						const bool in = (x >= 5) && (x < 37) && (y >= 7) && (y < 31);
						memcpy(&expect[(y * 48 + x) * 4], in ? &frame[((y - 7) * 32 + (x - 5)) * 4] : g_gif_uncovered_fill, 4);
					}
				for (uint32_t flip = 0; flip < 2; flip++)
				{
					std::vector<uint8_t> got(48 * 40 * 4);
					if (!t.transcode_image_level(got.data(), 48 * 40, tf::cTFRGBA32, 0, 0, 0, cImageSwizzleDefault, cImageSwizzleDefault, cImageSwizzleDefault,
						cImageSwizzleDefault, libjpeg_decode_method::cAuto, flip != 0))
					{
						case_fail("y_flip %u: the RGBA32 transcode failed", flip);
						continue;
					}
					uint32_t bad = 0;
					for (uint32_t y = 0; y < 40; y++)
						bad += memcmp(&got[y * 48 * 4], &expect[(flip ? (39 - y) : y) * 48 * 4], 48 * 4) ? 1 : 0;
					if (bad)
						case_fail("y_flip %u: %u of 40 rows differ from the frame + the uncovered fill", flip, bad);
				}
			}
			case_end();
		}
		// image/wuffs_more/apng_subframe:
		// 1) apng_8x8_subframe.png (8x8 RGB8 APNG with 4x4 first frame at (2,2)): independently checks m_has_alpha == false,
		//    exact opaque black (0,0,0,255) outside (2,2)-(6,6), non-black opaque pixels inside, and y_flip parity.
		// 2) Synthesized minimal in-memory 8x8 RGBA8 APNG with 4x4 first frame at (2,2): checks m_has_alpha == true,
		//    exact transparent black (0,0,0,0) outside (2,2)-(6,6), exact frame pixel (200,100,50,255) inside, and y_flip.
		if (case_begin("image/wuffs_more/apng_subframe"))
		{
			if (!is_image_input_supported(image_format::cPNG))
				case_skip("Wuffs isn't compiled in");
			else
			{
				// Part 1: tracked 8x8 RGB8 APNG subframe file
				bytes d;
				image_info info;
				image_transcoder t;
				if (!read_input("apng_8x8_subframe.png", d))
					case_fail("can't read apng_8x8_subframe.png");
				else if ((!get_image_info(d.data(), d.size_u32(), image_format::cPNG, info)) || (!t.init(d.data(), d.size_u32(), image_format::cPNG)))
					case_fail("apng_8x8_subframe.png: get_image_info() / init() failed");
				else if ((info.m_width != 8) || (info.m_height != 8) || (info.m_num_comps != 3) || info.m_has_alpha)
					case_fail("apng_8x8_subframe.png info: %ux%u comps %u alpha %u (expected 8x8 comps 3 alpha 0)",
						info.m_width, info.m_height, info.m_num_comps, (uint32_t)info.m_has_alpha);
				else
				{
					std::vector<uint8_t> unflipped(8 * 8 * 4);
					static const uint8_t kOpaqueBlack[4] = { 0, 0, 0, 255 };
					for (uint32_t flip = 0; flip < 2; flip++)
					{
						std::vector<uint8_t> got(8 * 8 * 4, 0xCD);
						if (!t.transcode_image_level(got.data(), 8 * 8, tf::cTFRGBA32, 0, 0, 0, cImageSwizzleDefault, cImageSwizzleDefault, cImageSwizzleDefault,
							cImageSwizzleDefault, libjpeg_decode_method::cAuto, flip != 0))
						{
							case_fail("apng_8x8_subframe.png y_flip %u: RGBA32 transcode failed", flip);
							continue;
						}
						uint32_t bad_outside = 0, bad_alpha_in = 0, non_black_in = 0;
						for (uint32_t y = 0; y < 8; y++)
						{
							const uint32_t sy = flip ? (7u - y) : y;
							for (uint32_t x = 0; x < 8; x++)
							{
								const uint8_t* p = &got[(y * 8 + x) * 4];
								const bool inside = (x >= 2) && (x < 6) && (sy >= 2) && (sy < 6);
								if (!inside)
								{
									if (memcmp(p, kOpaqueBlack, 4) != 0)
										bad_outside++;
								}
								else
								{
									if (p[3] != 255)
										bad_alpha_in++;
									if (p[0] || p[1] || p[2])
										non_black_in++;
								}
							}
						}
						if (bad_outside || bad_alpha_in || (!non_black_in))
							case_fail("apng_8x8_subframe.png y_flip %u: bad_outside=%u bad_alpha_in=%u non_black_in=%u", flip, bad_outside, bad_alpha_in, non_black_in);
						if (flip == 0)
							unflipped = got;
						else
						{
							uint32_t bad_flip = 0;
							for (uint32_t y = 0; y < 8; y++)
								bad_flip += memcmp(&got[y * 8 * 4], &unflipped[(7 - y) * 8 * 4], 8 * 4) ? 1u : 0u;
							if (bad_flip)
								case_fail("apng_8x8_subframe.png: y_flip=1 differs from vertically flipped y_flip=0 (%u rows)", bad_flip);
						}
					}
				}

				// Part 2: minimal synthesized in-memory 8x8 RGBA8 APNG (IDAT 8x8 fallback + fcTL/fdAT 4x4 at (2,2))
				auto put_be32 = [](bytes& dst, uint32_t v)
				{
					dst.push_back((uint8_t)(v >> 24)); dst.push_back((uint8_t)(v >> 16));
					dst.push_back((uint8_t)(v >> 8)); dst.push_back((uint8_t)v);
				};
				auto crc32_png = [](const uint8_t* p, size_t n) -> uint32_t
				{
					uint32_t c = 0xFFFFFFFFu;
					for (size_t i = 0; i < n; i++)
					{
						c ^= p[i];
						for (uint32_t b = 0; b < 8; b++)
							c = (c & 1u) ? ((c >> 1) ^ 0xEDB88320u) : (c >> 1);
					}
					return c ^ 0xFFFFFFFFu;
				};
				auto append_chunk = [&](bytes& png, const char type[4], const bytes& payload)
				{
					put_be32(png, payload.size_u32());
					const size_t tpos = png.size();
					for (uint32_t i = 0; i < 4; i++)
						png.push_back((uint8_t)type[i]);
					if (!payload.empty())
						png.append(payload.data(), payload.size());
					put_be32(png, crc32_png(png.data() + tpos, 4 + payload.size()));
				};
				auto make_zlib_rgba = [&](uint32_t w, uint32_t h, const uint8_t rgba[4]) -> bytes
				{
					bytes raw;
					raw.reserve((size_t)h * (1 + (size_t)w * 4));
					for (uint32_t y = 0; y < h; y++)
					{
						raw.push_back(0); // PNG filter None
						for (uint32_t x = 0; x < w; x++)
							raw.append(rgba, 4);
					}
					const uint16_t len = (uint16_t)raw.size();
					const uint16_t nlen = (uint16_t)(~len);
					bytes z;
					z.push_back(0x78); z.push_back(0x01); // zlib header
					z.push_back(0x01);                    // BFINAL=1, BTYPE=00 (stored)
					z.push_back((uint8_t)(len & 0xFF)); z.push_back((uint8_t)(len >> 8));
					z.push_back((uint8_t)(nlen & 0xFF)); z.push_back((uint8_t)(nlen >> 8));
					z.append(raw.data(), raw.size());
					uint32_t s1 = 1u, s2 = 0u;
					for (size_t i = 0; i < raw.size(); i++)
					{
						s1 = (s1 + raw[i]) % 65521u;
						s2 = (s2 + s1) % 65521u;
					}
					put_be32(z, (s2 << 16) | s1);
					return z;
				};

				static const uint8_t kPngSig[8] = { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A };
				static const uint8_t kIdatPx[4] = { 10, 20, 30, 255 };
				static const uint8_t kFramePx[4] = { 200, 100, 50, 255 };
				static const uint8_t kTransBlack[4] = { 0, 0, 0, 0 };

				bytes apng;
				apng.append(kPngSig, 8);
				{
					bytes ihdr;
					put_be32(ihdr, 8); put_be32(ihdr, 8);
					ihdr.push_back(8); ihdr.push_back(6); ihdr.push_back(0); ihdr.push_back(0); ihdr.push_back(0);
					append_chunk(apng, "IHDR", ihdr);
				}
				{
					bytes actl;
					put_be32(actl, 1); put_be32(actl, 0);
					append_chunk(apng, "acTL", actl);
				}
				append_chunk(apng, "IDAT", make_zlib_rgba(8, 8, kIdatPx));
				{
					bytes fctl;
					put_be32(fctl, 0); // seq 0
					put_be32(fctl, 4); put_be32(fctl, 4); // 4x4
					put_be32(fctl, 2); put_be32(fctl, 2); // at (2,2)
					fctl.push_back(0); fctl.push_back(1);  // delay_num = 1
					fctl.push_back(0); fctl.push_back(10); // delay_den = 10
					fctl.push_back(0); fctl.push_back(0);  // dispose=0, blend=0
					append_chunk(apng, "fcTL", fctl);
				}
				{
					bytes fdat;
					put_be32(fdat, 1); // seq 1
					const bytes zf = make_zlib_rgba(4, 4, kFramePx);
					fdat.append(zf.data(), zf.size());
					append_chunk(apng, "fdAT", fdat);
				}
				append_chunk(apng, "IEND", bytes());

				image_info ainfo;
				image_transcoder at_dec;
				if ((!get_image_info(apng.data(), apng.size_u32(), image_format::cPNG, ainfo)) || (!at_dec.init(apng.data(), apng.size_u32(), image_format::cPNG)))
					case_fail("synthetic RGBA8 APNG: get_image_info() / init() failed");
				else if ((ainfo.m_width != 8) || (ainfo.m_height != 8) || (ainfo.m_num_comps != 4) || (!ainfo.m_has_alpha))
					case_fail("synthetic RGBA8 APNG info: %ux%u comps %u alpha %u (expected 8x8 comps 4 alpha 1)",
						ainfo.m_width, ainfo.m_height, ainfo.m_num_comps, (uint32_t)ainfo.m_has_alpha);
				else
				{
					for (uint32_t flip = 0; flip < 2; flip++)
					{
						std::vector<uint8_t> got(8 * 8 * 4, 0xCD);
						if (!at_dec.transcode_image_level(got.data(), 8 * 8, tf::cTFRGBA32, 0, 0, 0, cImageSwizzleDefault, cImageSwizzleDefault, cImageSwizzleDefault,
							cImageSwizzleDefault, libjpeg_decode_method::cAuto, flip != 0))
						{
							case_fail("synthetic RGBA8 APNG y_flip %u: RGBA32 transcode failed", flip);
							continue;
						}
						uint32_t bad_in = 0, bad_out = 0;
						for (uint32_t y = 0; y < 8; y++)
						{
							const uint32_t sy = flip ? (7u - y) : y;
							for (uint32_t x = 0; x < 8; x++)
							{
								const uint8_t* p = &got[(y * 8 + x) * 4];
								const bool inside = (x >= 2) && (x < 6) && (sy >= 2) && (sy < 6);
								if (inside)
									bad_in += (memcmp(p, kFramePx, 4) != 0) ? 1u : 0u;
								else
									bad_out += (memcmp(p, kTransBlack, 4) != 0) ? 1u : 0u;
							}
						}
						if (bad_in || bad_out)
							case_fail("synthetic RGBA8 APNG y_flip %u: bad_in=%u bad_out=%u", flip, bad_in, bad_out);
					}
				}
			}
			case_end();
		}
		// image/wuffs_more/corrupt: corrupt headers are rejected by get_image_info()/init(); a corrupt GIF LZW stream fails the transcode.
		// The offsets are this test's own knowledge of these committed files (the library never looks at bytes itself: Wuffs does).
		if (case_begin("image/wuffs_more/corrupt"))
		{
			if (!is_image_input_supported(image_format::cGIF))
				case_skip("Wuffs isn't compiled in");
			else
			{
				struct patch { const char* m_pName; image_format m_fmt; uint32_t m_ofs; uint8_t m_val; bool m_header; const char* m_pWhat; };
				static const patch s_patches[] = {
					{ "k23_61x37_rgba.qoi", image_format::cQOI, 0, 'x', true, "magic" }, { "k23_61x37_rgba.qoi", image_format::cQOI, 12, 5, true, "5 channels" },
					{ "k23_61x37_rgba.qoi", image_format::cQOI, 7, 0, true, "width 0" },
					{ "k23_61x37_rgba.tga", image_format::cTGA, 2, 0x7F, true, "image type" }, { "k23_61x37_rgba.tga", image_format::cTGA, 16, 7, true, "7 bits per pixel" },
					{ "k23_61x37_rgba.tga", image_format::cTGA, 1, 9, true, "color map type" },
					{ "k23_61x37_rgba.bmp", image_format::cBMP, 0, 'X', true, "magic" }, { "k23_61x37_rgba.bmp", image_format::cBMP, 28, 7, true, "7 bits per pixel" },
					{ "k23_61x37_rgba.bmp", image_format::cBMP, 14, 7, true, "header size" },
					{ "k23_61x37_pal.gif", image_format::cGIF, 0, 'X', true, "magic" }, { "k23_61x37_pal.gif", image_format::cGIF, 4, '1', true, "version" },
					{ "k23_61x37_pal.gif", image_format::cGIF, 215, 12, false, "LZW minimum code size 12" } };
				for (const patch& pt : s_patches)
				{
					bytes d;
					if (!read_input(pt.m_pName, d))
					{
						case_fail("can't read %s", pt.m_pName);
						continue;
					}
					if (pt.m_ofs >= d.size())
					{
						case_fail("%s: patch offset %u >= file size %u", pt.m_pName, pt.m_ofs, d.size_u32());
						continue;
					}
					d[pt.m_ofs] = pt.m_val;
					const std::string what = std::string(pt.m_pName) + " " + pt.m_pWhat;
					if (pt.m_header)
					{
						for (jpeg_decoder dec : g_all_decs)
							expect_reject(d.data(), d.size_u32(), pt.m_fmt, dec, what.c_str());
						continue;
					}
					image_info info;
					image_transcoder tt;
					if ((!get_image_info(d.data(), d.size_u32(), pt.m_fmt, info)) || (!tt.init(d.data(), d.size_u32(), pt.m_fmt)))
						continue;	// rejected earlier: also fine
					for (tf fmt : { tf::cTFRGBA32, tf::cTFBC7_RGBA })
					{
						guarded g;
						const uint32_t units = out_units(fmt, info.m_width, info.m_height);
						g.init((size_t)units * unit_bytes(fmt), 0xCD);
						if (tt.transcode_image_level(g.data(), units, fmt))
							case_fail("%s: the %s transcode succeeded", what.c_str(), fmt_name(fmt));
						if ((!g.guard_ok()) || (!g.untouched()))
							case_fail("%s: the %s transcode wrote the output before failing", what.c_str(), fmt_name(fmt));
					}
				}
			}
			case_end();
		}
	}

#endif

#if BASISD_SUPPORT_IMAGE_INPUT
	// image/api/...: in EVERY image-API build (the API is on by default, decoders or not).
	//   formats: is_image_input_supported() matches the compiled decoders (cRGBA32 always); an unsupported file format's get_image_info()/init()
	//     is a quiet false (no caller error, info cleared).
	//   raw: a procedural 13x7 RGBA image through init_rgba32(): get_info(), RGBA32 out == in (plain and y_flip), BC7/ETC1/ASTC 4x4 succeed,
	//     a box mip chain (RGBA32) whose level 0 == in.
	//   misuse/bad_decoder/<dec>: is_image_input_supported() with an out-of-range jpeg_decoder (cNone, 99) is a caller error for every format,
	//     cRGBA32 included (Debug: one record; false).
	//   rgba32_ownership: the ownership contract of init_rgba32() (see k_init_rgba32_copies).
	static void check_image_api_any_build()
	{
		typedef transcoder_texture_format xf;
		if (case_begin("image/api/formats"))
		{
			const bool wuffs = BASISD_SUPPORT_IMAGE_DECODER_WUFFS != 0, ljpeg = BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG != 0, jxl = BASISD_SUPPORT_IMAGE_DECODER_LIBJXL != 0;
#if BASISD_SUPPORT_IMAGE_DECODER_WUFFS && BASISU_SUPPORT_WEBP
			const bool webp = true;
#else
			const bool webp = false;
#endif
			struct fe { image_format m_fmt; bool m_exp; };
			const fe fes[] = { { image_format::cJPEG, wuffs || ljpeg }, { image_format::cPNG, wuffs }, { image_format::cWebP, webp }, { image_format::cJXL, jxl },
				{ image_format::cRGBA32, true }, { image_format::cQOI, wuffs }, { image_format::cTGA, wuffs }, { image_format::cBMP, wuffs }, { image_format::cGIF, wuffs } };
			static const uint8_t s_junk[64] = { 0xFF, 0xD8, 0xFF, 0x89, 0x50, 0x4E, 0x47 };
			for (const fe& e : fes)
			{
				if (is_image_input_supported(e.m_fmt) != e.m_exp)
					case_fail("is_image_input_supported(%u) != %u", (uint32_t)e.m_fmt, e.m_exp);
				if (e.m_exp)
					continue;
				image_info info;
				info.m_width = 9;
				image_transcoder t;
				const bool r1 = get_image_info(s_junk, sizeof(s_junk), e.m_fmt, info), r2 = t.init(s_junk, sizeof(s_junk), e.m_fmt);
				if (r1 || r2 || info.m_width || t.is_valid())
					case_fail("unsupported format %u: accepted (%u %u), or info not cleared", (uint32_t)e.m_fmt, r1, r2);
			}
			case_end();
		}

		if (case_begin("image/api/raw"))
		{
			const uint32_t w = 13, h = 7;
			bytes px((size_t)w * h * 4);
			for (uint32_t y = 0; y < h; y++)
				for (uint32_t x = 0; x < w; x++)
				{
					uint8_t* p = &px[((size_t)y * w + x) * 4];
					p[0] = (uint8_t)(x * 19); p[1] = (uint8_t)(y * 36); p[2] = (uint8_t)(((x ^ y) & 1) ? 230 : 20); p[3] = (uint8_t)((x < 4) ? 255 : x * 17);
				}
			image_transcoder r;
			if (!r.init_rgba32(px.data(), w, h, 0, false))
				case_fail("init_rgba32() failed");
			else
			{
				const image_info& info = r.get_info();
				if ((info.m_format != image_format::cRGBA32) || (info.m_decoder != jpeg_decoder::cNone) || (info.m_width != w) || (info.m_height != h) ||
					(info.m_num_comps != 4) || (!info.m_has_alpha) || info.m_is_srgb || info.m_is_hdr)
					case_fail("get_info() is wrong");
				guarded g_out, g_flip;
				g_out.init(px.size(), 0xCD);
				if ((!r.transcode_image_level(g_out.data(), w * h, xf::cTFRGBA32)) || (!g_out.guard_ok()) || (g_out.payload() != px))
					case_fail("RGBA32 out != in (or guard overwritten)");
				bytes flip(px.size());
				for (uint32_t y = 0; y < h; y++)
					memcpy(&flip[(size_t)y * w * 4], &px[(size_t)(h - 1 - y) * w * 4], (size_t)w * 4);
				g_flip.init(px.size(), 0x5A);
				if ((!r.transcode_image_level(g_flip.data(), w * h, xf::cTFRGBA32, 0, 0, 0, cImageSwizzleDefault, cImageSwizzleDefault, cImageSwizzleDefault,
					cImageSwizzleDefault, libjpeg_decode_method::cAuto, true)) || (!g_flip.guard_ok()) || (g_flip.payload() != flip))
					case_fail("RGBA32 y_flip out != flipped in (or guard overwritten)");
				const xf blk[] = { xf::cTFBC7_RGBA, xf::cTFETC1_RGB, xf::cTFASTC_LDR_4x4_RGBA };
				for (xf f : blk)
				{
					const uint32_t nb = out_units(f, w, h);
					const size_t bytes_n = (size_t)nb * unit_bytes(f);
					guarded g1, g2;
					g1.init(bytes_n, 0xCD);
					g2.init(bytes_n, 0x5A);
					const bool ok1 = r.transcode_image_level(g1.data(), nb, f);
					const bool ok2 = r.transcode_image_level(g2.data(), nb, f);
					if ((!ok1) || (!ok2) || (!g1.guard_ok()) || (!g2.guard_ok()))
						case_fail("transcode to %s failed or overwrote guard bytes", fmt_name(f));
					else
						expect_all_written(fmt_name(f), g1.payload(), g2.payload(), bytes_n);
				}
				image_mip_params mp;
				image_mip_chain_info ci;
				if ((!r.get_mip_chain_info(mp, ci)) || (ci.m_total_levels != 4))
					case_fail("get_mip_chain_info() failed or levels != 4");
				else
				{
					std::vector<guarded> lv(ci.m_total_levels);
					std::vector<image_mip_level_dst> dst(ci.m_total_levels);
					for (uint32_t i = 0; i < ci.m_total_levels; i++)
					{
						lv[i].init(ci.m_levels[i].m_size_in_bytes, 0xCD);
						dst[i].m_pData = lv[i].data();
						dst[i].m_size_in_blocks_or_pixels = ci.m_levels[i].m_size_in_blocks_or_pixels;
					}
					if (!r.transcode_mip_chain(mp, dst.data(), ci.m_total_levels))
						case_fail("transcode_mip_chain() failed");
					else
					{
						mimg exp;
						exp.init(w, h);
						exp.px = px;
						for (uint32_t i = 0; i < ci.m_total_levels; i++)
						{
							if (!lv[i].guard_ok())
								case_fail("mip level %u: overwrote guard bytes", i);
							if ((ci.m_levels[i].m_width != exp.w) || (ci.m_levels[i].m_height != exp.h))
								case_fail("mip level %u: dims %ux%u != expected %ux%u", i, ci.m_levels[i].m_width, ci.m_levels[i].m_height, exp.w, exp.h);
							if (lv[i].payload() != exp.px)
								case_fail("mip level %u: output differs from box oracle", i);
							if (i + 1 < ci.m_total_levels)
							{
								mimg next;
								orc_box(exp, next, mp.m_srgb_mask);
								exp = std::move(next);
							}
						}
					}
				}
			}
			case_end();
		}

		const struct { jpeg_decoder m_dec; const char* m_pName; } bad_decs[] = { { jpeg_decoder::cNone, "cNone" }, { (jpeg_decoder)99, "99" } };
		for (const auto& bd : bad_decs)
		{
			for (image_format fmt : { image_format::cJPEG, image_format::cJXL, image_format::cRGBA32 })
			{
				if (!case_begin("image/api/misuse/bad_decoder/%s/%u", bd.m_pName, (uint32_t)fmt))
					continue;
				const bool res = is_image_input_supported(fmt, bd.m_dec);
				expect_caller_error("basisu_image_transcoder.inl", "check_decoder_arg");
				if (res)
					case_fail("is_image_input_supported(%u, %s) accepted an out-of-range decoder", (uint32_t)fmt, bd.m_pName);
				case_end();
			}
		}

		// init_rgba32() BORROWS the caller's pixels (basisu_transcoder.h: the buffer must outlive every transcode call and must not change). The
		// test documents what that means today; if init_rgba32() ever copies, flip k_init_rgba32_copies (the rest of the case still holds).
		//   - get_info() / get_has_alpha() are computed once, at init: a later alpha change isn't seen (borrow or copy alike).
		//   - Borrow: a transcode reads the buffer as it is at that call (a changed pixel shows up). Copy: it never does.
		if (case_begin("image/api/rgba32_ownership"))
		{
			const bool k_init_rgba32_copies = false;
			const uint32_t w = 5, h = 3;
			bytes px((size_t)w * h * 4, 255);
			for (size_t i = 0; i < (size_t)w * h; i++)
				px[i * 4 + 0] = (uint8_t)(i * 11);
			const bytes orig(px);
			image_transcoder r;
			if ((!r.init_rgba32(px.data(), w, h)) || r.get_has_alpha())
				case_fail("init_rgba32() failed, or an opaque image has alpha");
			else
			{
				px[7 * 4 + 3] = 0;		// alpha after init: not reflected in has_alpha
				px[2 * 4 + 1] = 77;		// a color after init
				if (r.get_has_alpha() || r.get_info().m_has_alpha || r.get_swizzled_has_alpha())
					case_fail("an alpha change after init_rgba32() changed has_alpha");
				bytes out(px.size());
				if (!r.transcode_image_level(out.data(), w * h, xf::cTFRGBA32))
					case_fail("RGBA32 transcode failed");
				else if (out[2 * 4 + 1] != (k_init_rgba32_copies ? orig[2 * 4 + 1] : 77))
					case_fail("a pixel changed after init: the output got %u (k_init_rgba32_copies %u)", out[2 * 4 + 1], k_init_rgba32_copies);
			}
			case_end();
		}
	}
#endif // BASISD_SUPPORT_IMAGE_INPUT


	void check_image()
	{
		if (!group_enabled("image"))
			return;

		// get_image_libjpeg_version(): declared in every build; never null; "" iff libjpeg isn't compiled in, else "libjpeg...".
		if (case_begin("image/libjpeg_version"))
		{
			const char* pVer = basist::get_image_libjpeg_version();
			if (!pVer)
				case_fail("get_image_libjpeg_version() returned null");
			else if ((BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG != 0) != (pVer[0] != '\0'))
				case_fail("get_image_libjpeg_version() \"%s\" doesn't match BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG %u", pVer, (uint32_t)BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG);
			else if (pVer[0] && (strncmp(pVer, "libjpeg", 7) != 0))
				case_fail("get_image_libjpeg_version() \"%s\" doesn't start with \"libjpeg\"", pVer);
			case_end();
		}

		// get_image_libjxl_version(): declared in every build; never null; "" iff libjxl isn't compiled in, else "libjxl <major>.<minor>.<patch>".
		if (case_begin("image/libjxl_version"))
		{
			const char* pVer = basist::get_image_libjxl_version();
			if (!pVer)
				case_fail("get_image_libjxl_version() returned null");
			else if ((BASISD_SUPPORT_IMAGE_DECODER_LIBJXL != 0) != (pVer[0] != '\0'))
				case_fail("get_image_libjxl_version() \"%s\" doesn't match BASISD_SUPPORT_IMAGE_DECODER_LIBJXL %u", pVer, (uint32_t)BASISD_SUPPORT_IMAGE_DECODER_LIBJXL);
			else if (pVer[0] && (strncmp(pVer, "libjxl ", 7) != 0))
				case_fail("get_image_libjxl_version() \"%s\" doesn't start with \"libjxl \"", pVer);
			vlog("  %s\n", pVer ? pVer : "(null)");
			case_end();
		}

#if BASISD_SUPPORT_IMAGE_DECODER_WUFFS || BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG || BASISD_SUPPORT_IMAGE_DECODER_LIBJXL
		load_inputs();
		check_info();
		check_reject();
		check_wuffs_more();
		check_supported_img();
		check_xcode();
		check_swizzle_img();
		check_thread_img();
		check_thread_auto_img();
		check_thread_swizzle_img();
		check_stream_img();
		check_layout_img();
		check_flip_img();
		check_misuse_img();
		check_mip_img();
		check_rgba32_img();
#if BASISD_SUPPORT_IMAGE_DECODER_LIBJXL
		check_jxl();
#endif
		g_loaded.clear();
#endif
#if BASISD_SUPPORT_IMAGE_INPUT
		check_mip_tables();
		check_mip_simd();
		check_mip_cr4();
		check_image_api_any_build();
#endif
#if !BASISD_SUPPORT_IMAGE_INPUT
		if (case_begin("image/not_compiled"))
		{
			case_skip("built with BASISD_SUPPORT_IMAGE_INPUT=0 (CMake -DBASISU_IMAGE_INPUT=OFF)");
			case_end();
		}
#endif
	}
} // namespace at
