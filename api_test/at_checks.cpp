// File: at_checks.cpp - basisu_api_test: the check groups. Each group makes named cases (see case_begin()).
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

#include "api_test.h"
#include "../encoder/basisu_wasm_api.h"
#include "../encoder/basisu_tex_unpack.h"
#include "../encoder/basisu_tex_pack_containers.h"
#include "../encoder/basisu_astc_ldr_common.h"
#include "../encoder/basisu_resampler.h"
#include "../encoder/basisu_resampler_fast.h"
#include "../encoder/basisu_resampler_filters.h"
#include "../encoder/basisu_astc_ldr_gencode.h"
#include "../encoder/basisu_astc_ldr_gencode_simd.h"
#include "../encoder/basisu_sse41_emu.h"
#if BASISU_ASTCG_HAS_SSE41
#include <smmintrin.h>
#endif
#if BASISU_SUPPORT_SSE
#define CPPSPMD_NAME(a) a##_sse41
#include "../encoder/basisu_kernels_declares.h"
#undef CPPSPMD_NAME
#endif
#include "at_stdout_capture.h"
#include <map>
#include <atomic>
#include <type_traits>
#include <memory>
#include <thread>
#include <functional>
#include <math.h>
#include <cmath>
#include <limits>
#include <clocale>
#include <cctype>
#include <cfloat>
#include <cfenv>
#include <random>
#ifdef _WIN32
#include <process.h>	// _getpid()
#else
#include <unistd.h>	// getpid()
#endif

using namespace basist;

namespace at
{
	static const uint32_t TOTAL_TF = (uint32_t)transcoder_texture_format::cTFTotalTextureFormats;
	static const transcoder_texture_format RGBA32 = transcoder_texture_format::cTFRGBA32;

	// basis_get_format_name() names cTFBC7_ALT "BC7_RGBA" too: case ids must be unique.
	const char* fmt_name(transcoder_texture_format fmt) { return (fmt == transcoder_texture_format::cTFBC7_ALT) ? "BC7_ALT" : basis_get_format_name(fmt); }
	static const char* name(const input& in) { return in.m_name.c_str(); }

	bool same(const bytes& a, const bytes& b) { return (a.size() == b.size()) && ((!a.size()) || (!memcmp(a.data(), b.data(), a.size()))); }

	static bool all_bytes(const bytes& b, uint8_t v)
	{
		for (size_t i = 0; i < b.size(); i++)
			if (b[i] != v)
				return false;
		return true;
	}

	struct simd_restore_guard
	{
		bool m_prev;
		explicit simd_restore_guard(bool initial) : m_prev(transcoder_internal_set_simd(initial)) { }
		~simd_restore_guard() { transcoder_internal_set_simd(m_prev); }
		simd_restore_guard(const simd_restore_guard&) = delete;
		simd_restore_guard& operator=(const simd_restore_guard&) = delete;
	};

	// DDS sources are plain BC blocks, so for PVRTC1 the image's own dimensions count (like every format except ETC1S and UASTC LDR 4x4).
	static bool npot_pvrtc1(const opened& o, transcoder_texture_format fmt, uint32_t w, uint32_t h)
	{
		return pvrtc1_npot(fmt, (o.m_in.m_kind == container::cDDS) ? basis_tex_format::cASTC_LDR_4x4 : o.m_in.m_fmt, w, h);
	}

	// BC3's color half (bytes 8..15 of each 16 byte block: color0 and color1 little endian 565 at 8 and 10, then 2 bit indices) must be in
	// BC1's 4 color mode (which D3D always uses for BC2/BC3), since some (older) decoders decode a BC3 color block like a BC1 block, and so
	// in 3 color mode when color0 <= color1 (index 2 = (c0 + c1) / 2, index 3 = transparent black). So: color0 > color1, or color0 == color1 using only indices 0 and 1
	// (equal endpoints can't be in 4 color mode, but indices 0 and 1 are just the endpoint color in every mode and on every decoder). That's
	// how the transcoders write solid BC3 color blocks (color0 > color1 with all indices 0, or color0 1 / color1 0 with all indices 1 for
	// black); a solid 3 color block (equal endpoints, index 2, as BC1 output may use) fails, like color0 < color1.
	// (A DDS BC3 passthrough of a third party file with color0 <= color1 would be spec legal and still trip this; no such input exists.)
	void expect_bc3_four_color(const char* pWhat, transcoder_texture_format fmt, const bytes& out)
	{
		if ((fmt != transcoder_texture_format::cTFBC3_RGBA) && (fmt != transcoder_texture_format::cTFBC2_RGBA))
			return;
		for (size_t i = 0; i + 16 <= out.size(); i += 16)
		{
			const uint8_t* p = &out[i + 8];
			const uint32_t c0 = p[0] | (p[1] << 8), c1 = p[2] | (p[3] << 8);
			uint32_t max_index = 0;
			for (uint32_t s = 0; s < 16; s++)
				max_index = basisu::maximum<uint32_t>(max_index, (p[4 + (s >> 2)] >> ((s & 3) * 2)) & 3);
			if ((c0 < c1) || ((c0 == c1) && (max_index > 1)))
			{
				case_fail("%s: %s block %u's color half is a BC1 3 color block (color0 %04X, color1 %04X, largest index %u)", pWhat, fmt_name(fmt), (uint32_t)(i / 16), c0, c1, max_index);
				return;
			}
		}
	}

	void expect_all_written(const char* pWhat, const bytes& a, const bytes& b, size_t n)
	{
		size_t first = 0, diffs = 0;
		for (size_t i = 0; i < basisu::minimum(n, a.size(), b.size()); i++)
			if ((a[i] != b[i]) && (!diffs++))
				first = i;
		if ((diffs) || (a.size() != b.size()))
			case_fail("%s left %u bytes unwritten (first at offset %u): the output depends on the buffer's prefill", pWhat, (uint32_t)diffs, (uint32_t)first);
	}

	// Level 0 / layer 0 / face 0 to fmt, through the input's first API, with default layout.
	bool level0(opened& o, transcoder_texture_format fmt, bytes& out, api a)
	{
		uint32_t w = 0, h = 0;
		if (!o.dims(0, 0, 0, w, h))
			return false;
		xcode x;
		x.m_fmt = fmt;
		return run(o, a, x, out_units(fmt, w, h), out);
	}

	// Every byte must be written: the transcode x (whose 0xCD prefilled output is out) again into a buffer prefilled with 0x32 must return the
	// same and give the same bytes. (PVRTC1 levels smaller than 8x8 texels: every API fills the GL-sized 2x2 block minimum.)
	static void written_twice(opened& o, api a, const xcode& x, uint32_t w, uint32_t h, const bytes& out)
	{
		bytes out2;
		if (!run(o, a, x, out_units(x.m_fmt, w, h), out2, 0x32))
		{
			case_fail("%s level %u layer %u face %u: the same transcode into another buffer failed", api_name(a), x.m_level, x.m_layer, x.m_face);
			return;
		}
		expect_all_written(api_name(a), out, out2, out.size());
		expect_bc3_four_color(api_name(a), x.m_fmt, out);
	}

	// written_twice() for every level/layer/face but level 0 / layer 0 / face 0 (video: frames must be decoded in order, skipped).
	static void all_images_written(opened& o, api a, transcoder_texture_format fmt)
	{
		for (uint32_t level = 0; (!o.m_in.m_video) && (level < o.levels()); level++)
			for (uint32_t layer = 0; layer < o.layers(); layer++)
				for (uint32_t face = 0; face < o.faces(); face++)
				{
					uint32_t w = 0, h = 0;
					if (((!level) && (!layer) && (!face)) || (!o.dims(level, layer, face, w, h)) || (npot_pvrtc1(o, fmt, w, h)))
						continue;
					xcode x;
					x.m_fmt = fmt;
					x.m_level = level;
					x.m_layer = layer;
					x.m_face = face;
					bytes out;
					if (!run(o, a, x, out_units(fmt, w, h), out))
						case_fail("%s level %u layer %u face %u failed", api_name(a), level, layer, face);
					else
						written_twice(o, a, x, w, h, out);
				}
	}

	// ---------------------------------------------------------------------------------------------------------------------------------------
	// 1. Supported targets: every (input, target) basis_is_format_supported() allows, through every API, must succeed and give identical output.
	// The .basis and KTX2 files of one encode share their content (one compressor run), so their outputs must be identical too. A DDS file's
	// passthrough target must equal the output of the KTX2 it was made from; its other targets are only compared across its one API.
	// ---------------------------------------------------------------------------------------------------------------------------------------
	void check_supported()
	{
		std::map<std::string, bytes> ref; // "<content>/<target>" -> output of the first container seen

		for (const input& in : g_inputs)
		{
			opened o(in);
			if (case_begin("open/%s", name(in)))
			{
				if (!o.ok())
					case_fail("init()/start_transcoding() failed");
				case_end();
			}
			uint32_t w = 0, h = 0;
			if ((!o.ok()) || (!o.dims(0, 0, 0, w, h)))
				continue;

			for (uint32_t f = 0; f < TOTAL_TF; f++)
			{
				const transcoder_texture_format fmt = (transcoder_texture_format)f;
				if ((!o.supported(fmt)) || (!case_begin("supported/%s/%s", name(in), fmt_name(fmt))))
					continue;

				// PVRTC1 at non-power of 2 dimensions is a quiet false (not an error): it must fail without writing anything.
				const bool expect_ok = !npot_pvrtc1(o, fmt, w, h);
				// KTX2: is_transcode_format_supported() (C++ and C API) must match actual support including PVRTC1 PoT rules,
				// and will_deblock() must never return true when is_transcode_format_supported() is false.
				if (in.m_kind == container::cKTX2)
				{
					const bool ks = o.m_ktx2.is_transcode_format_supported(fmt);
					const bool cs = bt_ktx2_is_transcode_format_supported(o.m_capi, f) != 0;
					if ((ks != expect_ok) || (cs != expect_ok))
						case_fail("KTX2 is_transcode_format_supported(%s): cpp=%d capi=%d expected=%d (dims %ux%u)", fmt_name(fmt), ks, cs, expect_ok, w, h);
					if ((!ks) && (o.m_ktx2.will_deblock(fmt, cDecodeFlagsForceDeblockFiltering) || bt_ktx2_will_deblock(o.m_capi, f, cDecodeFlagsForceDeblockFiltering)))
						case_fail("KTX2 will_deblock(%s, force) returned true while is_transcode_format_supported() is false", fmt_name(fmt));
				}
				xcode x;
				x.m_fmt = fmt;
				bytes first;
				bool have_first = false;

				for (api a : o.apis())
				{
					bytes out;
					const bool ok = run(o, a, x, out_units(fmt, w, h), out);
					if (ok != expect_ok)
						case_fail("%s returned %d, expected %d", api_name(a), ok, expect_ok);
					else if (!ok)
					{
						if (!all_bytes(out, 0xCD))
							case_fail("%s returned false but wrote to the output", api_name(a));
					}
					else
					{
						written_twice(o, a, x, w, h, out);
						// The other levels/layers/faces too: --full for every input, --quick for one mip input and one cubemap.
						if ((g_opts.full()) || (in.m_name == "etc1s_mips_64x64.ktx2") || (in.m_name == "uastc_zstd_cube_32x32.ktx2"))
							all_images_written(o, a, fmt);
						if (!have_first)
						{
							first = out;
							have_first = true;
						}
						else if (!same(out, first))
							case_fail("%s output differs from %s output", api_name(a), api_name(o.apis()[0]));
					}
				}

				// .basis and KTX2 both follow the file's DeblockFilterID key (quality/<input>/deblock_flags checks the flags), so they're always compared.
				if (have_first)
				{
					const bool passthrough = (in.m_kind == container::cDDS) && (fmt == o.m_dds.get_format());
					const std::string key = (passthrough ? in.m_dds_source : in.m_content) + "/" + fmt_name(fmt);
					auto it = ref.find(key);
					if (it == ref.end())
					{
						if (in.m_kind != container::cDDS)
							ref[key] = first;
					}
					else if (!same(it->second, first))
						case_fail("output differs from the other container's output (%s)", key.c_str());

					// cTFBC7_ALT is an alias of cTFBC7_RGBA.
					if (fmt == transcoder_texture_format::cTFBC7_ALT)
					{
						bytes bc7;
						if ((!level0(o, transcoder_texture_format::cTFBC7_RGBA, bc7, o.apis()[0])) || (!same(bc7, first)))
							case_fail("cTFBC7_ALT output differs from cTFBC7_RGBA output");
					}
				}
				case_end();
			}
		}
	}

	// ---------------------------------------------------------------------------------------------------------------------------------------
	// 2. Quality: PSNR of level 0 against the source image. The floors are conservative: measured once (gcc x64 Release, -v prints the
	// values), then lowered by about 3 dB. They only catch gross breakage.
	// ---------------------------------------------------------------------------------------------------------------------------------------
	static double psnr_ldr(const basisu::image& a, const basisu::image& b, uint32_t chans)
	{
		double sse = 0;
		for (uint32_t y = 0; y < a.get_height(); y++)
			for (uint32_t x = 0; x < a.get_width(); x++)
				for (uint32_t c = 0; c < chans; c++)
				{
					const double d = (double)a(x, y)[c] - (double)b(x, y)[c];
					sse += d * d;
				}
		if (sse == 0)
			return 99.0;
		const double mse = sse / ((double)a.get_total_pixels() * chans);
		return 10.0 * log10(255.0 * 255.0 / mse);
	}

	// HDR: RGB only, peak = the source's largest component. Returns NaN if any decoded half-float is non-finite.
	static double psnr_hdr(const basisu::imagef& src, const bytes& half_rgba)
	{
		const uint16_t* pHalf = reinterpret_cast<const uint16_t*>(half_rgba.data());
		double sse = 0, peak = 0;
		for (uint32_t y = 0; y < src.get_height(); y++)
			for (uint32_t x = 0; x < src.get_width(); x++)
				for (uint32_t c = 0; c < 3; c++)
				{
					const double s = src(x, y)[c];
					const double v = (double)basist::half_to_float(pHalf[(x + y * src.get_width()) * 4 + c]);
					if (!std::isfinite(v))
						return std::numeric_limits<double>::quiet_NaN();
					const double d = s - v;
					sse += d * d;
					peak = basisu::maximum(peak, s);
				}
		if (sse == 0)
			return 99.0;
		if (peak <= 0.0)
			return 0.0;
		const double mse = sse / ((double)src.get_total_pixels() * 3);
		return 10.0 * log10(peak * peak / mse);
	}

	static bool decode_ldr(transcoder_texture_format fmt, const bytes& out, uint32_t w, uint32_t h, basisu::image& img)
	{
		if (fmt == RGBA32)
		{
			img.resize(w, h);
			memcpy(img.get_ptr(), out.data(), (size_t)w * h * 4);
			return true;
		}
		basisu::gpu_image gi(basis_get_basisu_texture_format(fmt), w, h);
		if (gi.get_size_in_bytes() != out.size())
			return false;
		memcpy(gi.get_ptr(), out.data(), out.size());
		return gi.unpack(img, false);
	}

	// The PSNR floor (dB) of a target for a source format. Measured minimums on these inputs (gcc/MSVC x64 Release): ETC1S 29.7 (ETC1) to 30.6,
	// UASTC LDR / XUASTC 4x4 35.3 (XUASTC -> BC7) to 36.3 (ETC1: 29.2), 6x6-12x12 30.9 (12x12 effort 2 astcg) to 32.5 (ETC1: 30.2).
	static double psnr_floor(basis_tex_format src, transcoder_texture_format fmt)
	{
		if ((fmt == transcoder_texture_format::cTFETC1_RGB) || (fmt == transcoder_texture_format::cTFETC2_RGB))
			return 26.0;
		if (src == basis_tex_format::cETC1S)
			return 27.0;
		if ((basist::basis_tex_format_is_xuastc_ldr(src) || basist::basis_tex_format_is_astc_ldr(src)) &&
			(basist::basis_tex_format_get_block_width(src) * basist::basis_tex_format_get_block_height(src) >= 36))
			return 29.0;
		return 32.0;
	}

	static void quality_psnr()
	{
		for (const input& in : g_inputs)
		{
			// The .basis output equals the KTX2 output (check 1), and DDS files are made from KTX2 outputs: KTX2 only.
			if ((in.m_kind != container::cKTX2) || (in.m_source < 0))
				continue;
			const source_image& src = g_sources[in.m_source];

			std::vector<transcoder_texture_format> fmts;
			if (in.m_hdr)
				fmts = { transcoder_texture_format::cTFRGBA_HALF };
			else if ((in.m_content != "etc1s_61x37") && (in.m_content != "uastc_61x37") && (in.m_content != "xuastc6x6_64x64") && (in.m_content != "astc6x6_50x30"))
				fmts = { RGBA32 };
			else
			{
				// A couple of files also check BC7, ETC1, ETC2 RGB and ASTC.
				const bool b6x6 = (in.m_fmt == basis_tex_format::cXUASTC_LDR_6x6) || (in.m_fmt == basis_tex_format::cASTC_LDR_6x6);
				fmts = { RGBA32, transcoder_texture_format::cTFBC7_RGBA, transcoder_texture_format::cTFETC1_RGB, transcoder_texture_format::cTFETC2_RGB,
					b6x6 ? transcoder_texture_format::cTFASTC_LDR_6x6_RGBA : transcoder_texture_format::cTFASTC_LDR_4x4_RGBA };
			}

			for (transcoder_texture_format fmt : fmts)
			{
				if (!case_begin("quality/%s/%s", name(in), fmt_name(fmt)))
					continue;
				opened o(in);
				uint32_t w = 0, h = 0;
				bytes out;
				basisu::image img;
				if ((!o.ok()) || (!o.supported(fmt)) || (!o.dims(0, 0, 0, w, h)) || (!level0(o, fmt, out, api::cKTX2)))
					case_fail("transcode failed");
				else if (in.m_hdr)
				{
					const double db = psnr_hdr(src.m_hdr, out);
					vlog("  psnr %.2f dB\n", db);
					// HDR: loose (measured 37.2 dB). Reject non-finite values explicitly so NaN/Inf cannot fail open.
					if (!std::isfinite(db) || (db < 30.0))
						case_fail("PSNR %.2f dB is non-finite or below the floor (30 dB)", db);
				}
				else if (!decode_ldr(fmt, out, w, h, img))
					case_fail("decoding the output failed");
				else
				{
					// ETC1 and ETC2 RGB have no alpha: RGB only.
					const double db = psnr_ldr(img, src.m_ldr, ((fmt == transcoder_texture_format::cTFETC1_RGB) || (fmt == transcoder_texture_format::cTFETC2_RGB)) ? 3 : 4);
					const double floor_db = psnr_floor(in.m_fmt, fmt);
					vlog("  psnr %.2f dB (floor %.0f)\n", db, floor_db);
					if (!std::isfinite(db) || (db < floor_db))
						case_fail("PSNR %.2f dB is non-finite or below the floor (%.0f dB)", db, floor_db);
				}
				case_end();
			}
		}
	}

	// --full: decode flags, channel selection, the DFD and deblocking, each against the input's own default output.
	static double psnr_chan(const basisu::image& a, uint32_t ca, const basisu::image& b, uint32_t cb)
	{
		double sse = 0;
		for (uint32_t y = 0; y < a.get_height(); y++)
			for (uint32_t x = 0; x < a.get_width(); x++)
			{
				const double d = (double)a(x, y)[ca] - (double)b(x, y)[cb];
				sse += d * d;
			}
		return (sse == 0) ? 99.0 : 10.0 * log10(255.0 * 255.0 / (sse / (double)a.get_total_pixels()));
	}

	// Level 0 through KTX2 with flags/channels, decoded to RGBA.
	static bool decode_ktx2(opened& o, transcoder_texture_format fmt, uint32_t flags, int c0, int c1, bytes& out, basisu::image& img)
	{
		uint32_t w = 0, h = 0;
		o.dims(0, 0, 0, w, h);
		guarded g;
		g.init((size_t)out_units(fmt, w, h) * unit_bytes(fmt), 0xCD);
		const bool ok = o.m_ktx2.transcode_image_level(0, 0, 0, g.data(), out_units(fmt, w, h), fmt, flags, 0, 0, c0, c1);
		if (!g.guard_ok())
			case_fail("wrote past the end of its output buffer");
		if (ok)
			expect_etc1_valid({ o.m_in.m_name, "ktx2", etc1_source_name(o.m_in), flags, 0, 0, 0 }, fmt, g.data(), g.m_size, w, h);
		out = g.payload();
		return ok && decode_ldr(fmt, out, w, h, img);
	}

	// Is cDecodeFlagsETC1SHighQualityChromaFiltering read by the transcoder? Step 1 of the flag split (plumbing) added the flag with nothing
	// reading it (false: it had to change no output at all); since step 2 it's ETC1S's only chroma filter switch (true).
	static const bool s_etc1s_chroma_flag_read = true;

	// Level 0 through KTX2 with flags, the raw output bytes (no decode).
	static bool transcode_ktx2_raw(opened& o, transcoder_texture_format fmt, uint32_t flags, bytes& out)
	{
		uint32_t w = 0, h = 0;
		o.dims(0, 0, 0, w, h);
		guarded g;
		g.init((size_t)out_units(fmt, w, h) * unit_bytes(fmt), 0xCD);
		const bool ok = o.m_ktx2.transcode_image_level(0, 0, 0, g.data(), out_units(fmt, w, h), fmt, flags);
		if (!g.guard_ok())
			case_fail("wrote past the end of its output buffer");
		if (ok)
			expect_etc1_valid({ o.m_in.m_name, "ktx2", etc1_source_name(o.m_in), flags, 0, 0, 0 }, fmt, g.data(), g.m_size, w, h);
		out = g.payload();
		return ok;
	}

	// quality/<ktx2 input>/etc1s_chroma_flag (quick and full): cDecodeFlagsETC1SHighQualityChromaFiltering (F) against the default (0) and
	// cDecodeFlagsHighQuality (HQ), level 0, on every target the ETC1S chroma filter supports plus ETC1, RGB565 and (HDR) BC6H/RGBA_HALF.
	// Non-ETC1S sources (always) and ETC1S before the flag is read (s_etc1s_chroma_flag_read false): F changes nothing (F == 0, F|HQ == HQ).
	// ETC1S once it's read: F|HQ == F, HQ == 0 on every target (HQ doesn't touch ETC1S), F == 0 for ETC1 (never filtered; expect_etc1_valid()
	// keeps it pure ETC1), RGB565 (never filtered) and ASTC LDR 4x4 of files with alpha slices (never filtered), and F changes BC7 (the filter
	// is on; every ETC1S input larger than one block has a chroma edge).
	static void quality_etc1s_chroma_flag()
	{
		const uint32_t F = cDecodeFlagsETC1SHighQualityChromaFiltering, HQ = cDecodeFlagsHighQuality;
		for (const input& in : g_inputs)
		{
			if (in.m_kind != container::cKTX2)
				continue;
			if (!case_begin("quality/%s/etc1s_chroma_flag", name(in)))
				continue;
			opened o(in);
			uint32_t w = 0, h = 0;
			if ((!o.ok()) || (!o.dims(0, 0, 0, w, h)))
			{
				case_fail("open failed");
				case_end();
				continue;
			}
			const bool etc1s = (in.m_fmt == basis_tex_format::cETC1S);
			const bool filter_on = etc1s && s_etc1s_chroma_flag_read;
			std::vector<transcoder_texture_format> fmts;
			if (in.m_hdr)
				fmts = { transcoder_texture_format::cTFBC6H, transcoder_texture_format::cTFRGBA_HALF };
			else
				fmts = { transcoder_texture_format::cTFBC7_RGBA, transcoder_texture_format::cTFBC1_RGB, transcoder_texture_format::cTFBC3_RGBA,
					transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, transcoder_texture_format::cTFETC2_RGBA, transcoder_texture_format::cTFETC2_RGB,
					RGBA32, transcoder_texture_format::cTFETC1_RGB, transcoder_texture_format::cTFRGB565 };
			bool bc7_changed = false, bc7_checked = false;
			for (transcoder_texture_format fmt : fmts)
			{
				if (!o.supported(fmt))
					continue;
				bytes d0, dhq, df, dfhq;
				if ((!transcode_ktx2_raw(o, fmt, 0, d0)) || (!transcode_ktx2_raw(o, fmt, HQ, dhq)) || (!transcode_ktx2_raw(o, fmt, F, df)) ||
					(!transcode_ktx2_raw(o, fmt, F | HQ, dfhq)))
				{
					case_fail("%s: transcode failed", fmt_name(fmt));
					continue;
				}
				if (!filter_on)
				{
					if (!(df == d0))
						case_fail("%s: the flag changed the default output (it must be a no-op here)", fmt_name(fmt));
					if (!(dfhq == dhq))
						case_fail("%s: the flag changed the cDecodeFlagsHighQuality output (it must be a no-op here)", fmt_name(fmt));
					continue;
				}
				if (!(dhq == d0))
					case_fail("%s: cDecodeFlagsHighQuality changed ETC1S output (it must not affect ETC1S)", fmt_name(fmt));
				if (!(dfhq == df))
					case_fail("%s: cDecodeFlagsHighQuality changed the chroma filtered output", fmt_name(fmt));
				if ((fmt == transcoder_texture_format::cTFETC1_RGB) && (!(df == d0)))
					case_fail("ETC1_RGB: the flag changed ETC1 output (ETC1 RGB is never filtered)");
				if ((fmt == transcoder_texture_format::cTFRGB565) && (!(df == d0)))
					case_fail("RGB565: the flag changed the output (RGB565 is never filtered)");
				if ((fmt == transcoder_texture_format::cTFASTC_LDR_4x4_RGBA) && (o.m_ktx2.get_has_alpha()) && (!(df == d0)))
					case_fail("ASTC_LDR_4x4: the flag changed the output of a file with alpha slices (never filtered)");
				if (fmt == transcoder_texture_format::cTFBC7_RGBA)
				{
					bc7_checked = true;
					bc7_changed = !(df == d0);
				}
			}
			if (filter_on && bc7_checked && (w > 4 || h > 4) && (!bc7_changed))
				case_fail("BC7: the flag changed nothing (the ETC1S chroma filter must be on)");
			case_end();
		}
	}

	// BC1 blocks with color0 <= color1 are 3 color blocks (selector 3 = transparent black, which BC3's color part and some GPUs don't support).
	static uint32_t bc1_3color_blocks(const bytes& bc1)
	{
		uint32_t n = 0;
		for (size_t i = 0; i + 8 <= bc1.size(); i += 8)
			n += (uint32_t)((bc1[i] | (bc1[i + 1] << 8)) <= (bc1[i + 2] | (bc1[i + 3] << 8)));
		return n;
	}

	static void quality_flags(const input& in)
	{
		opened o(in);
		uint32_t w = 0, h = 0;
		bytes ref_out, out;
		basisu::image ref, img;
		if ((!o.ok()) || (!o.dims(0, 0, 0, w, h)) || (!decode_ktx2(o, RGBA32, 0, -1, -1, ref_out, ref)))
			return;
		const bool etc1s = (in.m_fmt == basis_tex_format::cETC1S);

		// cDecodeFlagsTranscodeAlphaDataToOpaqueFormats: an opaque target gets the alpha channel (ETC1S: its alpha slice; BC4: channel 3).
		struct alpha_case { transcoder_texture_format m_fmt; uint32_t m_chan; };
		std::vector<alpha_case> alpha_cases = { { transcoder_texture_format::cTFBC4_R, 0 } };
		if (etc1s)
			alpha_cases = { { transcoder_texture_format::cTFETC1_RGB, 1 }, { transcoder_texture_format::cTFETC2_RGB, 1 }, { transcoder_texture_format::cTFBC1_RGB, 1 }, { transcoder_texture_format::cTFBC4_R, 0 } };
		// The other sources with alpha: ETC1 and ETC2 RGB (gray from alpha) too.
		else if (o.m_ktx2.get_has_alpha())
			alpha_cases = { { transcoder_texture_format::cTFETC1_RGB, 1 }, { transcoder_texture_format::cTFETC2_RGB, 1 }, { transcoder_texture_format::cTFBC4_R, 0 } };
		// An opaque ETC1S file has no alpha slice (the flag then transcodes the color slice).
		if (etc1s && (!o.m_ktx2.get_has_alpha()))
			alpha_cases.clear();
		for (const alpha_case& ac : alpha_cases)
		{
			if ((!o.supported(ac.m_fmt)) || (!case_begin("quality/%s/alpha_to_opaque/%s", name(in), fmt_name(ac.m_fmt))))
				continue;
			if (!decode_ktx2(o, ac.m_fmt, cDecodeFlagsTranscodeAlphaDataToOpaqueFormats, -1, -1, out, img))
				case_fail("transcode or decode failed");
			else
			{
				const double db = psnr_chan(img, ac.m_chan, ref, 3);
				vlog("  psnr vs alpha %.2f dB\n", db);
				if (db < 30.0)
					case_fail("output channel %u isn't the alpha channel (PSNR %.2f dB vs the RGBA32 alpha, floor 30)", ac.m_chan, db);
			}
			case_end();
		}

		// cDecodeFlagsBC1ForbidThreeColorBlocks: no 3 color block, and losslessly (the decoded texels equal the default output's). The "_flat"
		// inputs must have 3 color blocks by default, or this proves nothing.
		if ((o.supported(transcoder_texture_format::cTFBC1_RGB)) && (case_begin("quality/%s/bc1_forbid_3color", name(in))))
		{
			bytes def;
			basisu::image def_img;
			if ((!decode_ktx2(o, transcoder_texture_format::cTFBC1_RGB, 0, -1, -1, def, def_img)) ||
				(!decode_ktx2(o, transcoder_texture_format::cTFBC1_RGB, cDecodeFlagsBC1ForbidThreeColorBlocks, -1, -1, out, img)))
				case_fail("transcode or decode failed");
			else
			{
				vlog("  3 color blocks: %u by default, %u with the flag\n", bc1_3color_blocks(def), bc1_3color_blocks(out));
				if ((strstr(name(in), "_flat")) && (!bc1_3color_blocks(def)))
					case_fail("the default BC1 output has no 3 color block (the test input is wrong)");
				if (bc1_3color_blocks(out))
					case_fail("cDecodeFlagsBC1ForbidThreeColorBlocks output still has %u 3 color blocks", bc1_3color_blocks(out));
				else
				{
					bool same_rgb = true;
					for (uint32_t y = 0; y < img.get_height(); y++)
						for (uint32_t x = 0; x < img.get_width(); x++)
							for (uint32_t c = 0; c < 3; c++)
								same_rgb = same_rgb && (img(x, y)[c] == def_img(x, y)[c]);
					if (!same_rgb)
						case_fail("cDecodeFlagsBC1ForbidThreeColorBlocks changed the decoded texels");
				}
			}
			case_end();
		}

		// ETC1S chroma filtering, cDecodeFlagsETC1SHighQualityChromaFiltering only ("HQ" below; cDecodeFlagsHighQuality has no effect on ETC1S) (BC7, BC1, BC3, ASTC LDR 4x4 without alpha slices, ETC2 RGBA and ETC2 RGB with etc2f, RGBA32): BC3's
		// color half stays 4 color, opaque ASTC keeps alpha 255, ASTC on a file with alpha slices and ETC1 are unchanged, ETC2 RGB is exactly ETC2 RGBA's color half,
		// the PSNR vs. the (flag 0) RGBA32 output stays close, and the deprecated cDecodeFlagsDeprecatedNoETC1SChromaFiltering (was cDecodeFlagsNoETC1SChromaFiltering) has no effect.
		if (etc1s && case_begin("quality/%s/etc1s_hq_chroma", name(in)))
		{
			const bool has_alpha = o.m_ktx2.get_has_alpha();
			// (RGBA32 is checked in more detail by quality/<input>/etc1s_hq_rgba32.)
			const transcoder_texture_format fmts[] = { transcoder_texture_format::cTFBC7_RGBA, transcoder_texture_format::cTFBC1_RGB, transcoder_texture_format::cTFBC3_RGBA,
				transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, transcoder_texture_format::cTFETC1_RGB, transcoder_texture_format::cTFETC2_RGBA, transcoder_texture_format::cTFETC2_RGB, RGBA32 };
			bool bc7_changed = false, bc1_changed = false, bc3_changed = false;
			bytes etc2_def, etc2_hq;	// ETC2 RGBA's (fmts has it before ETC2 RGB)
			for (transcoder_texture_format fmt : fmts)
			{
				if (!o.supported(fmt))
					continue;
				bytes def, hq, def_nc, hq_nc;
				basisu::image def_img, hq_img, tmp_img;
				if ((!decode_ktx2(o, fmt, 0, -1, -1, def, def_img)) || (!decode_ktx2(o, fmt, cDecodeFlagsETC1SHighQualityChromaFiltering, -1, -1, hq, hq_img)) ||
					(!decode_ktx2(o, fmt, cDecodeFlagsDeprecatedNoETC1SChromaFiltering, -1, -1, def_nc, tmp_img)) ||
					(!decode_ktx2(o, fmt, cDecodeFlagsETC1SHighQualityChromaFiltering | cDecodeFlagsDeprecatedNoETC1SChromaFiltering, -1, -1, hq_nc, tmp_img)))
				{
					case_fail("%s: transcode or decode failed", fmt_name(fmt));
					continue;
				}
				if ((!(def == def_nc)) || (!(hq == hq_nc)))
					case_fail("%s: cDecodeFlagsDeprecatedNoETC1SChromaFiltering changed the output (it's deprecated and must be ignored)", fmt_name(fmt));

				if (fmt == transcoder_texture_format::cTFBC3_RGBA)
				{
					bytes color;
					for (size_t i = 0; i + 16 <= hq.size(); i += 16)
						color.append(&hq[i + 8], 8);
					if (bc1_3color_blocks(color))
						case_fail("BC3 HQ: %u 3 color blocks in the color half", bc1_3color_blocks(color));
				}

				const bool changed = !(hq == def);
				if (fmt == transcoder_texture_format::cTFBC7_RGBA)
					bc7_changed = changed;
				else if (fmt == transcoder_texture_format::cTFBC1_RGB)
					bc1_changed = changed;
				else if (fmt == transcoder_texture_format::cTFBC3_RGBA)
					bc3_changed = changed;
				else if (fmt == transcoder_texture_format::cTFETC2_RGBA)
				{
					// ETC2 RGBA's color half may be filtered (if the transcoder has etc2f), its EAC alpha blocks never.
					bool alpha_same = (hq.size() == def.size());
					for (size_t i = 0; alpha_same && (i + 16 <= hq.size()); i += 16)
						alpha_same = (memcmp(&hq[i], &def[i], 8) == 0);
					if (!alpha_same)
						case_fail("ETC2_RGBA HQ: the EAC alpha blocks changed");
					etc2_def = def;
					etc2_hq = hq;
				}
				else if (fmt == transcoder_texture_format::cTFETC2_RGB)
				{
					// ETC2 RGB may be filtered like ETC2 RGBA's color half, and is exactly it (default and HQ).
					bool same_color = (etc2_def.size() == def.size() * 2) && (etc2_hq.size() == hq.size() * 2);
					for (size_t i = 0; same_color && (i + 8 <= hq.size()); i += 8)
						same_color = (!memcmp(&hq[i], &etc2_hq[i * 2 + 8], 8)) && (!memcmp(&def[i], &etc2_def[i * 2 + 8], 8));
					if ((o.supported(transcoder_texture_format::cTFETC2_RGBA)) && (!same_color))
						case_fail("ETC2_RGB: not the ETC2_RGBA color half (default or cDecodeFlagsETC1SHighQualityChromaFiltering)");
				}

				if ((fmt == transcoder_texture_format::cTFETC1_RGB) || ((fmt == transcoder_texture_format::cTFASTC_LDR_4x4_RGBA) && has_alpha))
				{
					if (!(hq == def))
						case_fail("%s: cDecodeFlagsETC1SHighQualityChromaFiltering changed the output (ETC1S chroma filtering isn't done for it)", fmt_name(fmt));
					continue;
				}

				if ((fmt == transcoder_texture_format::cTFASTC_LDR_4x4_RGBA) && (!has_alpha))
				{
					uint32_t not_opaque = 0;
					for (uint32_t y = 0; y < hq_img.get_height(); y++)
						for (uint32_t x = 0; x < hq_img.get_width(); x++)
							not_opaque += (hq_img(x, y).a != 255);
					if (not_opaque)
						case_fail("ASTC HQ: %u texels with alpha != 255", not_opaque);
				}

				double db_def = 0, db_hq = 0;
				for (uint32_t c = 0; c < 3; c++)
				{
					db_def += psnr_chan(def_img, c, ref, c) / 3.0;
					db_hq += psnr_chan(hq_img, c, ref, c) / 3.0;
				}
				vlog("  %s: psnr vs RGBA32 %.2f dB default, %.2f dB HQ, %s\n", fmt_name(fmt), db_def, db_hq, (hq == def) ? "unchanged" : "filtered");
				// The filter moves away from the blocky ETC1S chroma (= the RGBA32 output) on purpose, so this is only a loose sanity floor (measured
				// 34-43 dB on these inputs; the default outputs are 48-51 dB).
				if (db_hq < 30.0)
					case_fail("%s HQ: PSNR vs RGBA32 %.2f dB is below the floor (30 dB)", fmt_name(fmt), db_hq);
			}

			// BC7, BC1 and BC3 make the same filter decisions, so on an input where BC7 changes, BC1 and BC3 must change too.
			// (Not when BC1/BC3's re-encoder is compiled out: AT_HQ_BC1, api_test.h.)
			vlog("  HQ changed: BC7 %d BC1 %d BC3 %d\n", (int)bc7_changed, (int)bc1_changed, (int)bc3_changed);
#if AT_HQ_BC1
			if (bc7_changed && ((!bc1_changed) || (!bc3_changed)))
				case_fail("HQ changed BC7 but not BC1 (%d) / BC3 (%d)", (int)bc1_changed, (int)bc3_changed);
#endif

			// An alpha slice transcoded to ETC2 RGB (cDecodeFlagsTranscodeAlphaDataToOpaqueFormats) isn't filtered: it's exactly ETC1 RGB's, with and without
			// cDecodeFlagsETC1SHighQualityChromaFiltering.
			if (has_alpha)
			{
				for (uint32_t extra : { 0u, (uint32_t)cDecodeFlagsETC1SHighQualityChromaFiltering })
				{
					bytes e1, e2;
					basisu::image e1_img, e2_img;
					const uint32_t f = cDecodeFlagsTranscodeAlphaDataToOpaqueFormats | extra;
					if ((!decode_ktx2(o, transcoder_texture_format::cTFETC1_RGB, f, -1, -1, e1, e1_img)) || (!decode_ktx2(o, transcoder_texture_format::cTFETC2_RGB, f, -1, -1, e2, e2_img)))
						case_fail("ETC1_RGB/ETC2_RGB alpha to opaque (flags %u): transcode or decode failed", f);
					else if (!(e1 == e2))
						case_fail("ETC2_RGB alpha to opaque (flags %u): differs from ETC1_RGB's (the alpha slice must not be filtered)", f);
				}
			}

			// An alpha slice transcoded to BC1 (cDecodeFlagsTranscodeAlphaDataToOpaqueFormats) isn't filtered.
			if (has_alpha && o.supported(transcoder_texture_format::cTFBC1_RGB))
			{
				bytes ta, ta_hq;
				basisu::image ta_img, ta_hq_img;
				if ((!decode_ktx2(o, transcoder_texture_format::cTFBC1_RGB, cDecodeFlagsTranscodeAlphaDataToOpaqueFormats, -1, -1, ta, ta_img)) ||
					(!decode_ktx2(o, transcoder_texture_format::cTFBC1_RGB, cDecodeFlagsTranscodeAlphaDataToOpaqueFormats | cDecodeFlagsETC1SHighQualityChromaFiltering, -1, -1, ta_hq, ta_hq_img)))
					case_fail("BC1 alpha to opaque: transcode or decode failed");
				else if (!(ta == ta_hq))
					case_fail("BC1 alpha to opaque: cDecodeFlagsETC1SHighQualityChromaFiltering changed the alpha slice's output");
			}
			case_end();
		}

		// channel0/1 pick the source channels of BC4/BC5/EAC R11/RG11 (ETC1S honours them too since basisu v3.0: see the channels group, at_channels.cpp).
		struct chan_case { transcoder_texture_format m_fmt; int m_c0, m_c1; };
		static const chan_case s_chan_cases[] = { { transcoder_texture_format::cTFBC4_R, 1, -1 }, { transcoder_texture_format::cTFBC5_RG, 2, 3 },
			{ transcoder_texture_format::cTFETC2_EAC_R11, 3, -1 }, { transcoder_texture_format::cTFETC2_EAC_RG11, 1, 0 } };
		for (const chan_case& cc : s_chan_cases)
		{
			if ((etc1s) || (!o.supported(cc.m_fmt)) || (!case_begin("quality/%s/channels/%s", name(in), fmt_name(cc.m_fmt))))
				continue;
			if (!decode_ktx2(o, cc.m_fmt, 0, cc.m_c0, cc.m_c1, out, img))
				case_fail("transcode or decode failed");
			else
			{
				const double db0 = psnr_chan(img, 0, ref, cc.m_c0), db1 = (cc.m_c1 < 0) ? 99.0 : psnr_chan(img, 1, ref, cc.m_c1);
				vlog("  psnr %.2f / %.2f dB\n", db0, db1);
				if ((db0 < 30.0) || (db1 < 30.0))
					case_fail("channels (%d, %d) not used: PSNR %.2f / %.2f dB vs the RGBA32 channels (floor 30)", cc.m_c0, cc.m_c1, db0, db1);
			}
			case_end();
		}
	}

	// The DFD: the transfer function the encoder was asked for, and the C API reports the same as ktx2_transcoder.
	static void quality_dfd(const input& in)
	{
		if (!case_begin("quality/%s/ktx2_dfd", name(in)))
			return;
		opened o(in);
		const bool srgb = strstr(name(in), "_srgb") != nullptr;
		const ktx2_transcoder& t = o.m_ktx2;
		if (!o.ok())
			case_fail("open failed");
		else if ((t.is_srgb() != srgb) || (t.get_dfd_transfer_func() != (srgb ? KTX2_KHR_DF_TRANSFER_SRGB : KTX2_KHR_DF_TRANSFER_LINEAR)))
			case_fail("transfer function %u, expected %s", t.get_dfd_transfer_func(), srgb ? "sRGB" : "linear");
		else if (((bt_ktx2_is_srgb(o.m_capi) != 0) != t.is_srgb()) || (bt_ktx2_get_dfd_transfer_func(o.m_capi) != t.get_dfd_transfer_func()) ||
			(bt_ktx2_get_dfd_color_model(o.m_capi) != t.get_dfd_color_model()) || (bt_ktx2_get_dfd_color_primaries(o.m_capi) != (uint32_t)t.get_dfd_color_primaries()) ||
			(bt_ktx2_get_dfd_flags(o.m_capi) != t.get_dfd_flags()) || (bt_ktx2_get_dfd_total_samples(o.m_capi) != t.get_dfd_total_samples()) ||
			(bt_ktx2_get_dfd_channel_id0(o.m_capi) != (uint32_t)t.get_dfd_channel_id0()) || (bt_ktx2_get_dfd_channel_id1(o.m_capi) != (uint32_t)t.get_dfd_channel_id1()) ||
			((bt_ktx2_has_alpha(o.m_capi) != 0) != (t.get_has_alpha() != 0)) || (bt_ktx2_get_deblocking_filter_index(o.m_capi) != t.get_deblocking_filter_index()))
			case_fail("the C API's DFD/alpha/deblocking queries disagree with ktx2_transcoder's");
		case_end();
	}

	// XUASTC / ASTC LDR deblocking (non-ASTC targets). Both containers (.basis and KTX2) by default do what the file's DeblockFilterID says (the
	// encoder writes it at block sizes >= 80 texels, and at 40-64 texels for LRDO > 20 or XUASTC quality 1-59); cDecodeFlagsForceDeblockFiltering /
	// cDecodeFlagsNoDeblockFiltering override it. Both containers' will_deblock() and key queries must agree with the outputs, .basis
	// transcode_slice() (BC7) must give transcode_image_level()'s output, and the low-level basis_will_deblock() keeps its block size default.
	static void quality_deblock(const input& in)
	{
		const input* pBasis = find_input((in.m_content + ".basis").c_str());
		const uint32_t area = basis_tex_format_get_block_width(in.m_fmt) * basis_tex_format_get_block_height(in.m_fmt);
		const bool large = area >= BASISU_DEBLOCKING_BLOCK_SIZE_THRESHOLD;
		const bool expect_key = large || ((basis_tex_format_is_xuastc_ldr(in.m_fmt)) && (strstr(name(in), "_q50") != nullptr));
		static const transcoder_texture_format s_fmts[] = { RGBA32, transcoder_texture_format::cTFBC7_RGBA };
		for (transcoder_texture_format fmt : s_fmts)
		{
			if (!case_begin("quality/%s/deblock_flags/%s", name(in), fmt_name(fmt)))
				continue;
			opened k(in);
			if ((!pBasis) || (!k.ok()))
			{
				case_fail("open failed, or no .basis file");
				case_end();
				continue;
			}
			opened b(*pBasis);
			if (in.m_deblock_key != expect_key)
				case_fail("DeblockFilterID is %s, expected %s", in.m_deblock_key ? "set" : "missing", expect_key ? "set" : "missing");
			uint32_t basis_deblock_index = 0;
			if (!b.m_basis.get_deblocking_filter_index(pBasis->m_data.data(), pBasis->m_data.size_u32(), basis_deblock_index))
				case_fail(".basis get_deblocking_filter_index() failed on a valid file");
			else if ((basis_deblock_index != 0) != in.m_deblock_key)
				case_fail(".basis get_deblocking_filter_index() disagrees with the KTX2 file's key");

			// out[container: KTX2, .basis][flags: default, force, no deblocking]
			static const uint32_t s_flags[3] = { 0, cDecodeFlagsForceDeblockFiltering, cDecodeFlagsNoDeblockFiltering };
			bytes out[2][3];
			uint32_t w = 0, h = 0;
			k.dims(0, 0, 0, w, h);
			for (uint32_t i = 0; i < 3; i++)
			{
				xcode x;
				x.m_fmt = fmt;
				x.m_flags = s_flags[i];
				if ((!run(k, api::cKTX2, x, out_units(fmt, w, h), out[0][i])) || (!run(b, api::cBasis, x, out_units(fmt, w, h), out[1][i])))
					case_fail("a transcode failed (flags %u)", s_flags[i]);
			}
			if (!same(out[0][0], out[0][in.m_deblock_key ? 1 : 2]))
				case_fail("KTX2 default output isn't the %s output", in.m_deblock_key ? "forced deblocking" : "no deblocking");
			if (!same(out[1][0], out[1][in.m_deblock_key ? 1 : 2]))
				case_fail(".basis default output isn't the %s output", in.m_deblock_key ? "forced deblocking" : "no deblocking");
			if ((!same(out[0][0], out[1][0])) || (!same(out[0][1], out[1][1])) || (!same(out[0][2], out[1][2])))
				case_fail(".basis and KTX2 outputs differ with the same decode flags");
			for (uint32_t i = 0; i < 3; i++)
			{
				const bool expect = (i == 1) || ((i == 0) && (in.m_deblock_key));
				if ((k.m_ktx2.will_deblock(fmt, s_flags[i]) != expect) ||
					(b.m_basis.will_deblock(pBasis->m_data.data(), pBasis->m_data.size_u32(), fmt, s_flags[i]) != expect))
					case_fail("will_deblock(flags %u) isn't %d (KTX2 %d, .basis %d)", s_flags[i], expect, k.m_ktx2.will_deblock(fmt, s_flags[i]),
						b.m_basis.will_deblock(pBasis->m_data.data(), pBasis->m_data.size_u32(), fmt, s_flags[i]));
				// The container-less low-level policy has no key: block sizes >= 80 texels deblock by default.
				if (basis_will_deblock(fmt, in.m_fmt, s_flags[i]) != ((i == 1) || ((i == 0) && (large))))
					case_fail("basis_will_deblock(flags %u) isn't the low-level block size policy", s_flags[i]);
			}
			// basisu_transcoder::transcode_slice() resolves the key too (BC7: one 16 byte block per 4x4 output block).
			if (fmt == transcoder_texture_format::cTFBC7_RGBA)
			{
				const int slice = b.m_basis.find_slice(pBasis->m_data.data(), pBasis->m_data.size_u32(), 0, 0, false);
				for (uint32_t i = 0; (slice >= 0) && (i < 3); i++)
				{
					bytes sl(out[1][i].size(), 0xCD);
					if ((!b.m_basis.transcode_slice(pBasis->m_data.data(), pBasis->m_data.size_u32(), (uint32_t)slice, sl.data(), (uint32_t)(sl.size() / 16),
						block_format::cBC7, 16, s_flags[i])) || (!same(sl, out[1][i])))
						case_fail(".basis transcode_slice() (flags %u) differs from transcode_image_level()", s_flags[i]);
				}
				if (slice < 0)
					case_fail("find_slice() failed");
			}
			if ((in.m_deblock_key) && (same(out[0][1], out[0][2])))
				case_fail("deblocking changed nothing");
			case_end();
		}
	}

	// ---- ETC1S cDecodeFlagsETC1SHighQualityChromaFiltering chroma filtering of uncompressed RGBA32 (--quick too)
	// The re-encoders' availability in the test's own transcoder build: AT_HQ_BC1/ASTC/ETC2 (api_test.h).

	// One transcode stream of an ETC1S input: its own opened object, so a video's frames are decoded in order (each stream's state follows its own frames).
	struct hq_stream
	{
		opened m_o;
		xcode m_x;
		uint32_t m_units = 0;
		api m_api = api::cKTX2;
		hq_stream(const input& in, transcoder_texture_format fmt, uint32_t flags, uint32_t pitch = 0, uint32_t rows = 0, uint32_t units = 0) : m_o(in)
		{
			m_x.m_fmt = fmt;
			m_x.m_flags = flags;
			m_x.m_pitch = pitch;
			m_x.m_rows = rows;
			m_units = units;
		}
		bool get(uint32_t frame, bytes& out, uint32_t w, uint32_t h, uint8_t fill = 0xCD)
		{
			m_x.m_layer = frame;
			return m_o.ok() && run(m_o, m_api, m_x, m_units ? m_units : out_units(m_x.m_fmt, w, h), out, fill);
		}
	};

	// RGBA32 (cTFRGBA32) from ETC1S with cDecodeFlagsETC1SHighQualityChromaFiltering is chroma filtered, from exactly the pixels the BC1/BC3, ASTC and ETC2 re-encoders get:
	// - every block that HQ changed in any target (RGBA32, BC1, BC3, ASTC LDR 4x4 if the file is opaque, ETC2 RGBA, ETC2 RGB) is a filtered block, so
	//   each re-encoder's own encode of the RGBA32 HQ block's pixels (a block aligned layout writes all 16) must equal its HQ block;
	// - the alpha bytes, and RGB565/BGR565/RGBA4444 (never filtered), are unchanged; the deprecated cDecodeFlagsDeprecatedNoETC1SChromaFiltering, the deblocking
	//   flags, cDecodeFlagsNoFullETC2Encoder and cDecodeFlagsTranscodeAlphaDataToOpaqueFormats (ignored by RGBA32) change nothing;
	// - padded layouts: the same bytes are written as without HQ, and the image region equals the tight output;
	// - .basis and the C API give KTX2's HQ output; every input but 1x1 (no in-slice neighbor: never filtered) has filtered blocks.
	// Video: every frame, decoded in order.
	static void etc1s_hq_rgba32_check(const input& in, const source_image* pSrc)
	{
		if (!case_begin("quality/%s/etc1s_hq_rgba32", name(in)))
			return;

		const uint32_t HQ = cDecodeFlagsETC1SHighQualityChromaFiltering;
		opened o(in);
		uint32_t w = 0, h = 0;
		if ((!o.ok()) || (!o.dims(0, 0, 0, w, h)))
		{
			case_fail("open failed");
			case_end();
			return;
		}
		const bool has_alpha = o.m_ktx2.get_has_alpha();
		const bool etc2_rgba_ok = o.supported(transcoder_texture_format::cTFETC2_RGBA);	// (not with BASISD_SUPPORT_ETC2_EAC_A8=0; ETC2 RGB always is)
		const uint32_t frames = in.m_video ? o.layers() : 1;
		const uint32_t nbx = (w + 3) / 4, nby = (h + 3) / 4, bw = nbx * 4, bh = nby * 4;
		const bool one_block = (nbx == 1) && (nby == 1);

		// Block aligned (all 16 pixels of every block written).
		hq_stream rgba_def(in, RGBA32, 0, bw, bh, bw * bh), rgba_hq(in, RGBA32, HQ, bw, bh, bw * bh);
		// Tight (the default layout).
		hq_stream rgba_def_t(in, RGBA32, 0), rgba_hq_t(in, RGBA32, HQ);
		hq_stream bc1_def(in, transcoder_texture_format::cTFBC1_RGB, 0), bc1_hq(in, transcoder_texture_format::cTFBC1_RGB, HQ);
		hq_stream bc3_def(in, transcoder_texture_format::cTFBC3_RGBA, 0), bc3_hq(in, transcoder_texture_format::cTFBC3_RGBA, HQ);
		hq_stream astc_def(in, transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, 0), astc_hq(in, transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, HQ);
		hq_stream etc2_def(in, transcoder_texture_format::cTFETC2_RGBA, 0), etc2_hq(in, transcoder_texture_format::cTFETC2_RGBA, HQ);
		hq_stream etc2rgb_def(in, transcoder_texture_format::cTFETC2_RGB, 0), etc2rgb_hq(in, transcoder_texture_format::cTFETC2_RGB, HQ);
		// Never filtered.
		static const transcoder_texture_format s_16bpp[3] = { transcoder_texture_format::cTFRGB565, transcoder_texture_format::cTFBGR565, transcoder_texture_format::cTFRGBA4444 };
		std::vector<std::unique_ptr<hq_stream>> u16;
		for (transcoder_texture_format f : s_16bpp)
		{
			u16.emplace_back(new hq_stream(in, f, 0));
			u16.emplace_back(new hq_stream(in, f, HQ));
		}
		// RGBA32 HQ through the .basis twin (if any) and the C API, each frame in order: the same as KTX2's.
		std::vector<std::unique_ptr<hq_stream>> other_apis;
		const input* pBasis = find_input((in.m_content + ".basis").c_str());
		if (pBasis)
		{
			other_apis.emplace_back(new hq_stream(*pBasis, RGBA32, HQ));
			other_apis.back()->m_api = api::cBasis;
		}
		other_apis.emplace_back(new hq_stream(in, RGBA32, HQ));
		other_apis.back()->m_api = api::cCAPI;

		uint32_t total_changed = 0, total_checked = 0;
		double sse_def = 0, sse_hq = 0;
		for (uint32_t frame = 0; frame < frames; frame++)
		{
			bytes rd, rh, rdt, rht, b1d, b1h, b3d, b3h, ad, ah, e2d, e2h, erd, erh;
			if ((!rgba_def.get(frame, rd, w, h)) || (!rgba_hq.get(frame, rh, w, h)) || (!rgba_def_t.get(frame, rdt, w, h)) || (!rgba_hq_t.get(frame, rht, w, h)) ||
				(!bc1_def.get(frame, b1d, w, h)) || (!bc1_hq.get(frame, b1h, w, h)) || (!bc3_def.get(frame, b3d, w, h)) || (!bc3_hq.get(frame, b3h, w, h)) ||
				(!astc_def.get(frame, ad, w, h)) || (!astc_hq.get(frame, ah, w, h)) ||
				((etc2_rgba_ok) && ((!etc2_def.get(frame, e2d, w, h)) || (!etc2_hq.get(frame, e2h, w, h)))) ||
				(!etc2rgb_def.get(frame, erd, w, h)) || (!etc2rgb_hq.get(frame, erh, w, h)))
			{
				case_fail("frame %u: a transcode failed", frame);
				break;
			}

			for (const std::unique_ptr<hq_stream>& s : other_apis)
			{
				bytes out;
				if ((!s->get(frame, out, w, h)) || (!same(out, rht)))
					case_fail("frame %u: RGBA32 HQ through %s failed or differs from ktx2_transcoder's", frame, api_name(s->m_api));
			}

			for (size_t i = 0; i + 1 < u16.size(); i += 2)
			{
				bytes a, b;
				if ((!u16[i]->get(frame, a, w, h)) || (!u16[i + 1]->get(frame, b, w, h)))
					case_fail("frame %u: %s transcode failed", frame, fmt_name(u16[i]->m_x.m_fmt));
				else if (!same(a, b))
					case_fail("frame %u: cDecodeFlagsETC1SHighQualityChromaFiltering changed the %s output (only RGBA32 is filtered)", frame, fmt_name(u16[i]->m_x.m_fmt));
			}

			// BC3's alpha half (bytes 0-7 of each block) is never filtered.
			for (size_t i = 0; (b3h.size() == b3d.size()) && (i + 16 <= b3h.size()); i += 16)
				if (memcmp(&b3h[i], &b3d[i], 8))
				{
					case_fail("frame %u: cDecodeFlagsETC1SHighQualityChromaFiltering changed BC3 block %u's alpha half", frame, (uint32_t)(i / 16));
					break;
				}

			// Alpha untouched, and the tight output is the block aligned one's image region.
			for (size_t i = 3; i < rdt.size(); i += 4)
				if (rdt[i] != rht[i])
				{
					case_fail("frame %u: cDecodeFlagsETC1SHighQualityChromaFiltering changed alpha byte %u", frame, (uint32_t)(i / 4));
					break;
				}
			for (uint32_t y = 0; y < h; y++)
				if ((memcmp(&rht[(size_t)y * w * 4], &rh[(size_t)y * bw * 4], (size_t)w * 4)) || (memcmp(&rdt[(size_t)y * w * 4], &rd[(size_t)y * bw * 4], (size_t)w * 4)))
				{
					case_fail("frame %u: row %u of the tight RGBA32 output differs from the block aligned output's", frame, y);
					break;
				}

			for (uint32_t y = 0; (pSrc) && (frame == 0) && (y < h); y++)
				for (uint32_t x = 0; x < w; x++)
					for (uint32_t c = 0; c < 3; c++)
					{
						const double s = pSrc->m_ldr(x, y)[c], dd = s - rdt[(y * w + x) * 4 + c], dh = s - rht[(y * w + x) * 4 + c];
						sse_def += dd * dd;
						sse_hq += dh * dh;
					}

			// Per block: a block HQ changed anywhere was filtered, so every re-encoder must give its encode of the RGBA32 HQ pixels.
			for (uint32_t by = 0; (!case_failed()) && (by < nby); by++)
				for (uint32_t bx = 0; (!case_failed()) && (bx < nbx); bx++)
				{
					const size_t b = (size_t)by * nbx + bx;
					basist::color_rgba px[16];
					bool rgb_changed = false;
					for (uint32_t y = 0; y < 4; y++)
						for (uint32_t x = 0; x < 4; x++)
						{
							const size_t ofs = (((size_t)by * 4 + y) * bw + bx * 4 + x) * 4;
							px[x + y * 4].set(rh[ofs], rh[ofs + 1], rh[ofs + 2], 255);
							rgb_changed = rgb_changed || (memcmp(&rh[ofs], &rd[ofs], 3) != 0);
						}
					BASISU_NOTE_UNUSED(px); // (if no re-encoder is compiled in)
					const bool bc1_changed = memcmp(&b1h[b * 8], &b1d[b * 8], 8) != 0;
					const bool bc3_changed = memcmp(&b3h[b * 16 + 8], &b3d[b * 16 + 8], 8) != 0;
					const bool astc_changed = (!has_alpha) && (memcmp(&ah[b * 16], &ad[b * 16], 16) != 0);
					const bool etc2_changed = (etc2_rgba_ok) && (memcmp(&e2h[b * 16 + 8], &e2d[b * 16 + 8], 8) != 0);
					const bool etc2rgb_changed = memcmp(&erh[b * 8], &erd[b * 8], 8) != 0;
					// ETC2 RGB is ETC2 RGBA's color half, default and HQ.
					if ((etc2_rgba_ok) && ((memcmp(&erh[b * 8], &e2h[b * 16 + 8], 8)) || (memcmp(&erd[b * 8], &e2d[b * 16 + 8], 8))))
						case_fail("frame %u block %u,%u: the ETC2 RGB block isn't the ETC2 RGBA color half", frame, bx, by);
					if (!(rgb_changed || bc1_changed || bc3_changed || astc_changed || etc2_changed || etc2rgb_changed))
						continue;
					total_changed += rgb_changed;
					total_checked++;
					if (one_block)
						case_fail("frame %u: a 1x1 block image (no neighbors) was filtered", frame);
#if AT_HQ_BC1
					uint8_t e1[8];
					basist::encode_bc1(e1, &px[0].r, 0);
					if (memcmp(e1, &b1h[b * 8], 8))
						case_fail("frame %u block %u,%u: the BC1 HQ block isn't encode_bc1() of the RGBA32 HQ pixels", frame, bx, by);
					if (memcmp(e1, &b3h[b * 16 + 8], 8))
						case_fail("frame %u block %u,%u: the BC3 HQ color half isn't encode_bc1() of the RGBA32 HQ pixels", frame, bx, by);
#endif
#if AT_HQ_ASTC
					if (!has_alpha)
					{
						uint8_t ea[16];
						bc7f::fast_pack_astc(ea, px, 0);
						if (memcmp(ea, &ah[b * 16], 16))
							case_fail("frame %u block %u,%u: the ASTC HQ block isn't fast_pack_astc() of the RGBA32 HQ pixels", frame, bx, by);
					}
#endif
#if AT_HQ_ETC2
					uint8_t e2[8];
					pack_etc1_etc2_state st;
					etc2f::pack_etc2(e2, px, st, false, nullptr);
					if ((etc2_rgba_ok) && (memcmp(e2, &e2h[b * 16 + 8], 8)))
						case_fail("frame %u block %u,%u: the ETC2 RGBA HQ color half isn't pack_etc2() of the RGBA32 HQ pixels", frame, bx, by);
					if (memcmp(e2, &erh[b * 8], 8))
						case_fail("frame %u block %u,%u: the ETC2 RGB HQ block isn't pack_etc2() of the RGBA32 HQ pixels", frame, bx, by);
#endif
				}
		}

		const double db_def = sse_def ? 10.0 * log10(255.0 * 255.0 * 3.0 * w * h / sse_def) : 99.0, db_hq = sse_hq ? 10.0 * log10(255.0 * 255.0 * 3.0 * w * h / sse_hq) : 99.0;
		vlog("  %u frame(s), %u blocks with HQ changes, %u with RGBA32 changes; RGB PSNR vs source (frame 0) %.3f dB default, %.3f dB HQ\n", frames, total_checked,
			total_changed, db_def, db_hq);
		if ((!one_block) && (!total_changed))
			case_fail("cDecodeFlagsETC1SHighQualityChromaFiltering filtered no RGBA32 block (the test proves nothing)");
		// The filter must not make RGBA32 worse vs the source (measured +0.5 to +1.8 dB on these inputs).
		if ((pSrc) && (total_changed) && (db_hq < db_def - 0.05))
			case_fail("RGBA32 HQ PSNR vs the source %.3f dB is below the default's %.3f dB", db_hq, db_def);

		// Level 0 / image 0 of every LDR target the filter doesn't apply to (!chroma_target_filtered(); BC7_ALT is BC7): BC4, BC5, EAC R11/RG11,
		// PVRTC1 (power of 2 only)/PVRTC2, ATC, FXT1, ETC1, ASTC of a file with alpha slices, the 16 bpp formats, and the targets whose re-encoder
		// is compiled out: HQ and the default must both succeed and give the same bytes. With alpha slices, cDecodeFlagsTranscodeAlphaDataToOpaqueFormats
		// too: every target without alpha (the alpha slice is never filtered).
		uint32_t unfiltered_compares = 0;
		for (uint32_t pass = 0; pass < (has_alpha ? 2u : 1u); pass++)
			for (uint32_t fi = 0; fi < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats; fi++)
			{
				const transcoder_texture_format f = (transcoder_texture_format)fi;
				const transcoder_texture_format fk = (f == transcoder_texture_format::cTFBC7_ALT) ? transcoder_texture_format::cTFBC7_RGBA : f;
				if ((basis_transcoder_format_is_hdr(f)) || (!o.supported(f)) || (pvrtc1_npot(f, in.m_fmt, w, h)))
					continue;
				if (pass ? basis_transcoder_format_has_alpha(f) : chroma_target_filtered(fk, has_alpha))
					continue;
				const uint32_t base = pass ? (uint32_t)cDecodeFlagsTranscodeAlphaDataToOpaqueFormats : 0U;
				xcode x;
				x.m_fmt = f;
				bytes def, hq;
				x.m_flags = base;
				const bool ok_def = run(o, api::cKTX2, x, out_units(f, w, h), def);
				x.m_flags = base | HQ;
				const bool ok_hq = run(o, api::cKTX2, x, out_units(f, w, h), hq);
				if ((!ok_def) || (!ok_hq))
					case_fail("%s, decode flags %u: the default or cDecodeFlagsETC1SHighQualityChromaFiltering transcode failed", fmt_name(f), base);
				else if (!same(def, hq))
					case_fail("%s, decode flags %u: cDecodeFlagsETC1SHighQualityChromaFiltering changed the output (that target isn't chroma filtered)", fmt_name(f), base);
				unfiltered_compares++;
			}
		vlog("  %u unfiltered target compares (HQ == default)\n", unfiltered_compares);

		if (!in.m_video)
		{
			// Flags that must not change RGBA32 HQ output.
			bytes ref, out;
			xcode x;
			x.m_fmt = RGBA32;
			x.m_flags = HQ;
			run(o, api::cKTX2, x, out_units(RGBA32, w, h), ref);
			static const uint32_t s_extra[] = { cDecodeFlagsTranscodeAlphaDataToOpaqueFormats, cDecodeFlagsDeprecatedNoETC1SChromaFiltering, cDecodeFlagsNoDeblockFiltering,
				cDecodeFlagsForceDeblockFiltering, cDecodeFlagsNoFullETC2Encoder };
			for (uint32_t f : s_extra)
			{
				x.m_flags = HQ | f;
				if ((!run(o, api::cKTX2, x, out_units(RGBA32, w, h), out)) || (!same(out, ref)))
					case_fail("RGBA32: cDecodeFlagsETC1SHighQualityChromaFiltering | %u differs from cDecodeFlagsETC1SHighQualityChromaFiltering alone", f);
			}
			// cDecodeFlagsDeprecatedNoETC1SChromaFiltering alone is ignored too.
			bytes def;
			x.m_flags = 0;
			run(o, api::cKTX2, x, out_units(RGBA32, w, h), def);
			x.m_flags = cDecodeFlagsDeprecatedNoETC1SChromaFiltering;
			if ((!run(o, api::cKTX2, x, out_units(RGBA32, w, h), out)) || (!same(out, def)))
				case_fail("RGBA32: cDecodeFlagsDeprecatedNoETC1SChromaFiltering changed the default output");
			// 565 with cDecodeFlagsTranscodeAlphaDataToOpaqueFormats (the alpha slice if the file has one, else the color slice): not filtered either.
			bytes a, b;
			x.m_fmt = transcoder_texture_format::cTFRGB565;
			x.m_flags = cDecodeFlagsTranscodeAlphaDataToOpaqueFormats;
			const bool ok_a = run(o, api::cKTX2, x, out_units(x.m_fmt, w, h), a);
			x.m_flags |= HQ;
			const bool ok_b = run(o, api::cKTX2, x, out_units(x.m_fmt, w, h), b);
			if ((!ok_a) || (!ok_b) || (!same(a, b)))
				case_fail("RGB565 with cDecodeFlagsTranscodeAlphaDataToOpaqueFormats: failed, or cDecodeFlagsETC1SHighQualityChromaFiltering changed the output");

			// Padded layout (pitch and rows not block aligned, larger than the image): HQ writes exactly the bytes the default writes. Written bytes are
			// the ones that don't depend on the fill.
			const uint32_t pitch = w + 5, rows = h + 3;
			bytes m[2][2];
			for (uint32_t hq = 0; hq < 2; hq++)
				for (uint32_t fi = 0; fi < 2; fi++)
				{
					xcode p;
					p.m_fmt = RGBA32;
					p.m_flags = hq ? HQ : 0;
					p.m_pitch = pitch;
					p.m_rows = rows;
					if (!run(o, api::cKTX2, p, pitch * rows, m[hq][fi], fi ? 0xA5 : 0x5A))
						case_fail("padded RGBA32 transcode failed");
				}
			if (!case_failed())
			{
				for (size_t i = 0; i < m[0][0].size(); i++)
					if ((m[0][0][i] == m[0][1][i]) != (m[1][0][i] == m[1][1][i]))
					{
						case_fail("padded RGBA32 (pitch %u, rows %u): HQ and default write different bytes (byte %u)", pitch, rows, (uint32_t)i);
						break;
					}
				for (uint32_t y = 0; y < h; y++)
					if (memcmp(&m[1][0][(size_t)y * pitch * 4], &ref[(size_t)y * w * 4], (size_t)w * 4))
					{
						case_fail("padded RGBA32 HQ row %u differs from the tight HQ output", y);
						break;
					}
			}

		}
		case_end();
	}

	static void quality_etc1s_hq_rgba32()
	{
		for (const input& in : g_inputs)
			if ((in.m_kind == container::cKTX2) && (in.m_fmt == basis_tex_format::cETC1S))
				etc1s_hq_rgba32_check(in, (in.m_source >= 0) ? &g_sources[in.m_source] : nullptr);

		// The tracked opaque photo (real chroma edges).
		if (!group_enabled("quality"))
			return;
		const std::string dir = test_files_dir();
		input k;
		if ((!dir.size()) || (!basisu::read_file_to_vec((dir + "/kodim23.ktx2").c_str(), k.m_data)) || (!k.m_data.size()))
			setup_fail("test_files/kodim23.ktx2 not found in ., .. or <exe dir>/.. (quality/kodim23.ktx2/etc1s_hq_rgba32)");
		else
		{
			k.m_name = "kodim23.ktx2";
			k.m_content = "kodim23_tracked";
			k.m_kind = container::cKTX2;
			k.m_fmt = basis_tex_format::cETC1S;
			etc1s_hq_rgba32_check(k, nullptr);
		}
	}

	// quality/uastc_bc1_oracle: encodes a diverse synthetic 64x64 RGBA image to UASTC LDR 4x4 (covering solid tiles,
	// smax<=2, smax<=24, sharp edges, anti-correlated R=255-G gradients, constant-channel blocks, and high-contrast
	// structured noise), then transcodes to BC1 and BC3 (default and cDecodeFlagsHighQuality): verifies strict 4-color
	// c0 > c1 on every block, BC3 color-half parity with BC1, overall RGB PSNR >= 20.0 dB floor and within 0.5 dB of
	// direct encode_bc1 (synthetic baseline ~23.2-23.4 dB due to structured noise / sharp anti-correlated blocks), and
	// per-block RMSE cliff <= 5.0 vs direct encode_bc1.
	static void quality_uastc_bc1_oracle()
	{
		if (!case_begin("quality/uastc_bc1_oracle"))
			return;
		if (!basist::basis_is_format_supported(transcoder_texture_format::cTFBC1_RGB, basis_tex_format::cUASTC_LDR_4x4))
		{
			case_skip("UASTC -> BC1 not compiled in");
			case_end();
			return;
		}

		const uint32_t W = 64, H = 64;
		basisu::image src(W, H);
		uint32_t rng = 0x51A7C0DEu;
		auto next_u32 = [&rng]() -> uint32_t { rng = rng * 1664525u + 1013904223u; return rng; };
		auto clamp8 = [](int v) -> uint8_t { return (uint8_t)((v < 0) ? 0 : ((v > 255) ? 255 : v)); };

		for (uint32_t by = 0; by < H / 4; by++)
		{
			for (uint32_t bx = 0; bx < W / 4; bx++)
			{
				const uint32_t blk_idx = by * (W / 4) + bx;
				const uint32_t cls = blk_idx & 7u;
				const uint8_t br = (uint8_t)(24u + ((bx * 37u + by * 19u) % 208u));
				const uint8_t bg = (uint8_t)(24u + ((bx * 23u + by * 41u) % 208u));
				const uint8_t bb = (uint8_t)(24u + ((bx * 53u + by * 13u) % 208u));

				for (uint32_t ly = 0; ly < 4; ly++)
				{
					for (uint32_t lx = 0; lx < 4; lx++)
					{
						const uint32_t i = ly * 4 + lx;
						uint8_t r = br, g = bg, b = bb, a = 255;
						if (cls == 0)
						{
							// Flat solid tiles (includes pure black, pure white, mid-gray, saturated RGB, and {0,128,255} alpha)
							static const uint8_t s_solid[4][3] = { { 0, 0, 0 }, { 255, 255, 255 }, { 128, 128, 128 }, { 220, 40, 90 } };
							const uint32_t s = (blk_idx >> 3) & 3u;
							r = s_solid[s][0]; g = s_solid[s][1]; b = s_solid[s][2];
							if ((blk_idx >> 5) & 1u)
								a = (i < 5) ? 0u : ((i < 11) ? 128u : 255u);
						}
						else if (cls == 1)
						{
							// Low-variance smax <= 2
							r = clamp8((int)br + (int)(next_u32() % 3u) - 1);
							g = clamp8((int)bg + (int)(next_u32() % 3u) - 1);
							b = clamp8((int)bb + (int)(next_u32() % 3u) - 1);
						}
						else if (cls == 2)
						{
							// Low-variance smax <= 24 smooth gradient
							r = clamp8((int)br + (int)lx * 6 - 9);
							g = clamp8((int)bg + (int)ly * 5 - 7);
							b = clamp8((int)bb + (int)(lx + ly) * 3 - 9);
						}
						else if (cls == 3)
						{
							// Sharp step edge (horizontal, vertical, or diagonal)
							const bool hi = ((blk_idx & 8u) ? (lx >= 2) : ((blk_idx & 16u) ? (ly >= 2) : ((lx + ly) >= 3)));
							r = hi ? 245u : 15u;
							g = hi ? 230u : 30u;
							b = hi ? 20u : 220u;
						}
						else if (cls == 4)
						{
							// Anti-correlated gradient: R = 255 - G (sr == sg)
							const uint8_t t = (uint8_t)(i * 17u);
							r = t;
							g = (uint8_t)(255u - t);
							b = (uint8_t)(64u + ((i * 7u) & 63u));
						}
						else if (cls == 5)
						{
							// Constant-channel singularity (sr==0, sg==0, or sb==0)
							const uint32_t cch = (blk_idx >> 3) % 3u;
							const uint8_t t = (uint8_t)(20u + i * 15u);
							r = (cch == 0) ? br : t;
							g = (cch == 1) ? bg : (uint8_t)(255u - t);
							b = (cch == 2) ? bb : t;
						}
						else if (cls == 6)
						{
							// High-contrast structured noise (correlated high-contrast ramp + small chroma jitter)
							const uint32_t w = next_u32() & 255u;
							const int j0 = (int)(next_u32() % 17u) - 8;
							const int j1 = (int)(next_u32() % 17u) - 8;
							const int j2 = (int)(next_u32() % 17u) - 8;
							r = clamp8((int)((w * 240u) / 255u) + 8 + j0);
							g = clamp8((int)((w * 190u) / 255u) + 32 + j1);
							b = clamp8((int)(((255u - w) * 210u) / 255u) + 20 + j2);
						}
						else
						{
							// Smooth multi-channel ramp with varying alpha
							r = (uint8_t)(30u + lx * 60u);
							g = (uint8_t)(40u + ly * 55u);
							b = (uint8_t)(200u - (lx + ly) * 25u);
							a = (uint8_t)(i * 17u);
						}
						src(bx * 4 + lx, by * 4 + ly).set(r, g, b, a);
					}
				}
			}
		}

		basisu::job_pool jpool(2);
		basisu::basis_compressor_params params;
		params.set_format_mode_and_quality_effort(basis_tex_format::cUASTC_LDR_4x4, -1, 1);
		params.set_srgb_options(false);
		params.m_status_output = false;
		params.m_create_ktx2_file = true;
		params.m_ktx2_uastc_supercompression = basist::KTX2_SS_NONE;
		params.m_multithreading = true;
		params.m_pJob_pool = &jpool;
		params.m_mip_gen = false;
		params.m_source_images.push_back(src);

		basisu::basis_compressor comp;
		if ((!comp.init(params)) || (comp.process() != basisu::basis_compressor::cECSuccess))
		{
			case_fail("UASTC LDR 4x4 encode failed");
			case_end();
			return;
		}
		const bytes& ktx2_bytes = comp.get_output_ktx2_file();
		basist::ktx2_transcoder k;
		if ((!k.init(ktx2_bytes.data(), ktx2_bytes.size_u32())) || (!k.start_transcoding()))
		{
			case_fail("ktx2_transcoder init/start_transcoding failed");
			case_end();
			return;
		}

		bytes rgba_bytes((size_t)W * H * 4, 0xCD);
		if (!k.transcode_image_level(0, 0, 0, rgba_bytes.data(), W * H, RGBA32, 0))
		{
			case_fail("RGBA32 reference transcode failed");
			case_end();
			return;
		}
		basisu::image uastc_img;
		if (!decode_ldr(RGBA32, rgba_bytes, W, H, uastc_img))
		{
			case_fail("RGBA32 decode failed");
			case_end();
			return;
		}

		const uint32_t total_blocks = (W / 4) * (H / 4);
		const bool have_bc3 = basist::basis_is_format_supported(transcoder_texture_format::cTFBC3_RGBA, basis_tex_format::cUASTC_LDR_4x4);
		static const uint32_t s_flags[2] = { 0u, (uint32_t)cDecodeFlagsHighQuality };

		for (uint32_t fl : s_flags)
		{
			const char* pMode = fl ? "HQ" : "default";
			bytes bc1_bytes((size_t)total_blocks * 8, 0xCD);
			if (!k.transcode_image_level(0, 0, 0, bc1_bytes.data(), total_blocks, transcoder_texture_format::cTFBC1_RGB, fl))
			{
				case_fail("%s: BC1 transcode failed", pMode);
				continue;
			}
			for (uint32_t bi = 0; bi < total_blocks; bi++)
			{
				const uint8_t* p = &bc1_bytes[(size_t)bi * 8];
				const uint32_t c0 = (uint32_t)p[0] | ((uint32_t)p[1] << 8);
				const uint32_t c1 = (uint32_t)p[2] | ((uint32_t)p[3] << 8);
				if (c0 <= c1)
				{
					case_fail("%s: BC1 block %u violated strict 4-color invariant (c0=0x%04X <= c1=0x%04X)", pMode, bi, c0, c1);
					break;
				}
			}

			basisu::image bc1_img;
			if (!decode_ldr(transcoder_texture_format::cTFBC1_RGB, bc1_bytes, W, H, bc1_img))
			{
				case_fail("%s: BC1 decode failed", pMode);
				continue;
			}
			// Build direct non-hinted encode_bc1() reference on the UASTC-decoded blocks so we verify zero catastrophic hint0/hint1 cliffs.
			const uint32_t bc1_enc_flags = (fl & cDecodeFlagsHighQuality) ? static_cast<uint32_t>(basist::cEncodeBC1HighQuality) : 0u;
			bytes direct_bc1((size_t)total_blocks * 8, 0);
			for (uint32_t by = 0; by < H / 4; by++)
				for (uint32_t bx = 0; bx < W / 4; bx++)
				{
					uint8_t px[64];
					for (uint32_t ly = 0; ly < 4; ly++)
						for (uint32_t lx = 0; lx < 4; lx++)
						{
							const basisu::color_rgba& c = uastc_img(bx * 4 + lx, by * 4 + ly);
							px[(ly * 4 + lx) * 4 + 0] = c.r;
							px[(ly * 4 + lx) * 4 + 1] = c.g;
							px[(ly * 4 + lx) * 4 + 2] = c.b;
							px[(ly * 4 + lx) * 4 + 3] = c.a;
						}
					basist::encode_bc1(&direct_bc1[(size_t)(by * (W / 4) + bx) * 8], px, bc1_enc_flags);
				}
			basisu::image direct_img;
			if (!decode_ldr(transcoder_texture_format::cTFBC1_RGB, direct_bc1, W, H, direct_img))
			{
				case_fail("%s: direct BC1 decode failed", pMode);
				continue;
			}
			const double psnr_db = psnr_ldr(bc1_img, uastc_img, 3);
			const double direct_psnr_db = psnr_ldr(direct_img, uastc_img, 3);
			double worst_cliff = 0.0;
			uint32_t worst_bx = 0, worst_by = 0;
			for (uint32_t by = 0; by < H / 4; by++)
			{
				for (uint32_t bx = 0; bx < W / 4; bx++)
				{
					double blk_sse = 0.0, dir_sse = 0.0;
					for (uint32_t ly = 0; ly < 4; ly++)
						for (uint32_t lx = 0; lx < 4; lx++)
							for (uint32_t c = 0; c < 3; c++)
							{
								const double ref_v = (double)uastc_img(bx * 4 + lx, by * 4 + ly)[c];
								const double d = (double)bc1_img(bx * 4 + lx, by * 4 + ly)[c] - ref_v;
								const double dd = (double)direct_img(bx * 4 + lx, by * 4 + ly)[c] - ref_v;
								blk_sse += d * d;
								dir_sse += dd * dd;
							}
					const double cliff = sqrt(blk_sse / 48.0) - sqrt(dir_sse / 48.0);
					if (cliff > worst_cliff)
					{
						worst_cliff = cliff;
						worst_bx = bx;
						worst_by = by;
					}
				}
			}
			vlog("  %s: BC1 RGB PSNR vs UASTC %.2f dB (direct %.2f dB), worst block (%u,%u) RMSE cliff +%.2f\n", pMode, psnr_db, direct_psnr_db, worst_bx, worst_by, worst_cliff);
			if ((psnr_db < 20.0) || (psnr_db < direct_psnr_db - 0.5))
				case_fail("%s: BC1 RGB PSNR %.2f dB regressed vs direct %.2f dB", pMode, psnr_db, direct_psnr_db);
			if (worst_cliff > 5.0)
				case_fail("%s: BC1 block (%u,%u) hint cliff +%.2f RMSE > 5.0 vs direct encode_bc1", pMode, worst_bx, worst_by, worst_cliff);

			if (have_bc3)
			{
				bytes bc3_bytes((size_t)total_blocks * 16, 0xCD);
				if (!k.transcode_image_level(0, 0, 0, bc3_bytes.data(), total_blocks, transcoder_texture_format::cTFBC3_RGBA, fl))
				{
					case_fail("%s: BC3 transcode failed", pMode);
					continue;
				}
				for (uint32_t bi = 0; bi < total_blocks; bi++)
				{
					const uint8_t* p = &bc3_bytes[(size_t)bi * 16 + 8];
					const uint32_t c0 = (uint32_t)p[0] | ((uint32_t)p[1] << 8);
					const uint32_t c1 = (uint32_t)p[2] | ((uint32_t)p[3] << 8);
					if (c0 <= c1)
					{
						case_fail("%s: BC3 block %u color half violated strict 4-color invariant (c0=0x%04X <= c1=0x%04X)", pMode, bi, c0, c1);
						break;
					}
					if (memcmp(p, &bc1_bytes[(size_t)bi * 8], 8) != 0)
					{
						case_fail("%s: BC3 block %u color half differs from BC1", pMode, bi);
						break;
					}
				}
				basisu::image bc3_img;
				if (!decode_ldr(transcoder_texture_format::cTFBC3_RGBA, bc3_bytes, W, H, bc3_img))
					case_fail("%s: BC3 decode failed", pMode);
				else
				{
					const double a_db = psnr_chan(bc3_img, 3, uastc_img, 3);
					if (a_db < 35.0)
						case_fail("%s: BC3 alpha PSNR %.2f dB is below floor 35.0 dB", pMode, a_db);
				}
			}
		}
		case_end();
	}

	// quality/xuastc_gap_vectors: verifies all 4 synthetic Apache-2.0 XUASTC LDR coverage-gap fixtures in test_files/
	// (gap1: range-coder multi-symbol & binary halving + bit0==bit fixup; gap2: all 64/64 CEM endpoint conversion pairs
	// + direct-CEM zero-sum nudges; gap3: IDCT summation-order / FMA sensitivity; gap4: Zstd DCT mag 255/256), checking
	// exact native ASTC, ForceDeblock RGBA32, and NoDeblock RGBA32 FNV-1a 64-bit hashes + SIMD vs scalar parity.
	static void quality_xuastc_gap_vectors()
	{
		if (!case_begin("quality/xuastc_gap_vectors"))
			return;
#if !BASISD_SUPPORT_XUASTC
		case_skip("XUASTC not compiled in");
		case_end();
		return;
#else
		const std::string dir = test_files_dir();
		if (dir.empty())
		{
			setup_fail("test_files/ not found in ., .. or <exe dir>/.. (quality/xuastc_gap_vectors)");
			case_end();
			return;
		}

		const struct
		{
			const char* m_file;
			transcoder_texture_format m_astc_fmt;
			bool m_needs_zstd;
			bool m_uses_dct;
			uint64_t m_hash_astc;
			uint64_t m_hash_db;
			uint64_t m_hash_nodb;
		} kGaps[] =
		{
			{ "xuastc_gap1_halving_s0.ktx2",        transcoder_texture_format::cTFASTC_LDR_4x4_RGBA,  false, false, 0xDEEE9DF1C2DA0028ULL, 0x22830488DA07AC99ULL, 0xD683BC012A0405BBULL },
			{ "xuastc_gap2_endpoints_all64_s0.ktx2", transcoder_texture_format::cTFASTC_LDR_4x4_RGBA,  false, false, 0x3A0D00F766842945ULL, 0x338E2980E4C6AE29ULL, 0x5AFBBB931DABE5E5ULL },
			{ "xuastc_gap3_idct_order_q45_s0.ktx2", transcoder_texture_format::cTFASTC_LDR_6x6_RGBA,  false, true,  0x54CF3B44E736BF08ULL, 0xC94A443D15D4645AULL, 0x706DBA27A3B5CE63ULL },
			{ "xuastc_gap4_dct_mag256_q100_s2.ktx2", transcoder_texture_format::cTFASTC_LDR_10x5_RGBA, true,  true,  0xAC67A97A29F209E0ULL, 0xE1FFEB227AA08BF2ULL, 0x7E58DBE1B1EB91B2ULL },
		};

		const bool simd_was_on = basist::basisu_transcoder_is_simd_enabled();
		simd_restore_guard simd_guard(simd_was_on);
		const char* pFpVar = fp_variant();

		for (const auto& g : kGaps)
		{
#if !BASISD_SUPPORT_KTX2_ZSTD
			if (g.m_needs_zstd)
				continue;
#else
			(void)g.m_needs_zstd;
#endif
			bytes data;
			const std::string path = dir + "/" + g.m_file;
			if (!basisu::read_file_to_vec(path.c_str(), data) || data.empty())
			{
				case_fail("failed reading %s", path.c_str());
				continue;
			}

			for (int pass = 0; pass < (simd_was_on ? 2 : 1); pass++)
			{
				const bool use_simd = (pass == 0) ? simd_was_on : false;
				if (simd_was_on)
					basist::basisu_transcoder_set_use_simd_for_testing(use_simd);
				const char* pMode = use_simd ? "simd" : "scalar";
				const uint8_t fill = (pass == 0) ? 0xA5u : 0x5Au;

				ktx2_transcoder k;
				if (!k.init(data.data(), (uint32_t)data.size()) || !k.start_transcoding())
				{
					case_fail("%s (%s): ktx2_transcoder init/start failed", g.m_file, pMode);
					continue;
				}
				ktx2_image_level_info li;
				if (!k.get_image_level_info(li, 0, 0, 0))
				{
					case_fail("%s (%s): get_image_level_info failed", g.m_file, pMode);
					continue;
				}

				const uint32_t astc_units = out_units(g.m_astc_fmt, li.m_orig_width, li.m_orig_height);
				const uint32_t rgba_units = out_units(transcoder_texture_format::cTFRGBA32, li.m_orig_width, li.m_orig_height);
				guarded ga, gdb, gnodb;
				ga.init((size_t)astc_units * unit_bytes(g.m_astc_fmt), fill);
				gdb.init((size_t)rgba_units * unit_bytes(transcoder_texture_format::cTFRGBA32), fill);
				gnodb.init((size_t)rgba_units * unit_bytes(transcoder_texture_format::cTFRGBA32), fill);

				const bool ok_a = k.transcode_image_level(0, 0, 0, ga.data(), astc_units, g.m_astc_fmt, cDecodeFlagsNoDeblockFiltering);
				const bool ok_db = k.transcode_image_level(0, 0, 0, gdb.data(), rgba_units, transcoder_texture_format::cTFRGBA32, cDecodeFlagsForceDeblockFiltering);
				const bool ok_nodb = k.transcode_image_level(0, 0, 0, gnodb.data(), rgba_units, transcoder_texture_format::cTFRGBA32, cDecodeFlagsNoDeblockFiltering);

				if (!ok_a || !ok_db || !ok_nodb || !ga.guard_ok() || !gdb.guard_ok() || !gnodb.guard_ok())
				{
					case_fail("%s (%s): transcode or guard failed (ok=%d/%d/%d guard=%d/%d/%d)",
						g.m_file, pMode, ok_a, ok_db, ok_nodb, ga.guard_ok(), gdb.guard_ok(), gnodb.guard_ok());
					continue;
				}

				const bool allow_fp_diff = (pFpVar != nullptr) && (!use_simd || (strcmp(pFpVar, "fma") == 0));
				const uint64_t ha = fnv1a64(ga.data(), ga.m_size);
				const uint64_t hdb = fnv1a64(gdb.data(), gdb.m_size);
				const uint64_t hnodb = fnv1a64(gnodb.data(), gnodb.m_size);
				if (ha != g.m_hash_astc)
				{
					if (g.m_uses_dct && allow_fp_diff)
						case_expected_diff("%s (%s): ASTC hash 0x%016llX != expected 0x%016llX", g.m_file, pMode, (unsigned long long)ha, (unsigned long long)g.m_hash_astc);
					else
						case_fail("%s (%s): ASTC hash 0x%016llX != expected 0x%016llX", g.m_file, pMode, (unsigned long long)ha, (unsigned long long)g.m_hash_astc);
				}
				if (hdb != g.m_hash_db)
				{
					if (allow_fp_diff)
						case_expected_diff("%s (%s): ForceDeblock RGBA32 hash 0x%016llX != expected 0x%016llX", g.m_file, pMode, (unsigned long long)hdb, (unsigned long long)g.m_hash_db);
					else
						case_fail("%s (%s): ForceDeblock RGBA32 hash 0x%016llX != expected 0x%016llX", g.m_file, pMode, (unsigned long long)hdb, (unsigned long long)g.m_hash_db);
				}
				if (hnodb != g.m_hash_nodb)
				{
					if (g.m_uses_dct && allow_fp_diff)
						case_expected_diff("%s (%s): NoDeblock RGBA32 hash 0x%016llX != expected 0x%016llX", g.m_file, pMode, (unsigned long long)hnodb, (unsigned long long)g.m_hash_nodb);
					else
						case_fail("%s (%s): NoDeblock RGBA32 hash 0x%016llX != expected 0x%016llX", g.m_file, pMode, (unsigned long long)hnodb, (unsigned long long)g.m_hash_nodb);
				}
			}
		}

		case_end();
#endif
	}

	// quality/uastc_la_rgb_match (Issue #248): UASTC LDR 4x4 on LA inputs (RRRG normal maps with alpha, and opaque grayscale)
	// must decode with R == G == B on every pixel in both RGBA32 (ASTC) and BC7 transcode outputs across L0..L4 and RDO.
	static void quality_uastc_la_rgb_match()
	{
		if (!case_begin("quality/uastc_la_rgb_match"))
			return;

		const uint32_t W = 64, H = 64;
		basisu::image rrrg_img(W, H), gray_img(W, H), rrrr_img(W, H);
		uint32_t rng = 0x248A55C3u;
		auto next_u32 = [&rng]() -> uint32_t { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; };

		for (uint32_t y = 0; y < H; y++)
		{
			for (uint32_t x = 0; x < W; x++)
			{
				const uint32_t q = ((y >= 32) ? 2u : 0u) + ((x >= 32) ? 1u : 0u);
				uint32_t l = 0, a = 255;
				if (q == 0)
				{
					// Sharp bevel/grate transitions (strongly exercises dual-plane modes 11/13/17 and mode 6)
					const bool edge = ((x % 7) < 3) ^ ((y % 5) < 2);
					l = edge ? (20u + (x * 6u)) : (240u - (y * 5u));
					a = (((x + y) % 6) < 3) ? (15u + (y * 7u)) : (245u - (x * 6u));
				}
				else if (q == 1)
				{
					// High-contrast independent L and A noise
					l = next_u32() & 255u;
					a = next_u32() & 255u;
				}
				else if (q == 2)
				{
					// Smooth normal-sphere-like gradient with small deterministic perturbation
					const int n1 = (int)(next_u32() % 11u) - 5;
					const int n2 = (int)(next_u32() % 11u) - 5;
					l = (uint32_t)basisu::clamp<int>((int)((x * 255) / (W - 1)) + n1, 0, 255);
					a = (uint32_t)basisu::clamp<int>((int)(((y - 32) * 255) / 31) + n2, 0, 255);
				}
				else
				{
					// Steep diagonal step edges with opposing L and A ramps
					const bool hi = ((x - 32) + (y - 32)) > 31;
					l = hi ? (220u - ((x - 32) * 4u)) : (10u + ((y - 32) * 5u));
					a = hi ? (30u + ((y - 32) * 6u)) : (235u - ((x - 32) * 4u));
				}
				rrrg_img(x, y).set(l, l, l, a);
				gray_img(x, y).set(l, l, l, 255);
				rrrr_img(x, y).set(l, l, l, l);
			}
		}

		struct la_case { const char* m_name; const basisu::image* m_pImg; };
		const la_case cases[3] = { { "rrrg", &rrrg_img }, { "gray", &gray_img }, { "rrrr", &rrrr_img } };
		struct enc_cfg { const char* m_name; uint32_t m_level; bool m_rdo; };
		const enc_cfg cfgs[6] =
		{
			{ "L0", basisu::cPackUASTCLevelFastest, false },
			{ "L1", basisu::cPackUASTCLevelFaster, false },
			{ "L2", basisu::cPackUASTCLevelDefault, false },
			{ "L3", basisu::cPackUASTCLevelSlower, false },
			{ "L4", basisu::cPackUASTCLevelVerySlow, false },
			{ "L2_rdo1", basisu::cPackUASTCLevelDefault, true },
		};

		basisu::job_pool jpool(2);
		const uint32_t total_blocks = (W / 4) * (H / 4);
		const bool have_bc7 = basist::basis_is_format_supported(transcoder_texture_format::cTFBC7_RGBA, basis_tex_format::cUASTC_LDR_4x4);

		for (const la_case& lc : cases)
		{
			for (const enc_cfg& cfg : cfgs)
			{
				basisu::basis_compressor_params params;
				params.set_format_mode(basis_tex_format::cUASTC_LDR_4x4);
				params.m_pack_uastc_ldr_4x4_flags = cfg.m_level;
				if (cfg.m_rdo)
				{
					params.m_rdo_uastc_ldr_4x4 = true;
					params.m_rdo_uastc_ldr_4x4_quality_scalar = 1.0f;
				}
				params.set_srgb_options(false);
				params.m_status_output = false;
				params.m_create_ktx2_file = true;
				params.m_ktx2_uastc_supercompression = basist::KTX2_SS_NONE;
				params.m_multithreading = true;
				params.m_pJob_pool = &jpool;
				params.m_mip_gen = false;
				params.m_source_images.push_back(*lc.m_pImg);

				basisu::basis_compressor comp;
				if ((!comp.init(params)) || (comp.process() != basisu::basis_compressor::cECSuccess))
				{
					case_fail("%s/%s: UASTC LDR 4x4 encode failed", lc.m_name, cfg.m_name);
					continue;
				}

				const bytes& ktx2_bytes = comp.get_output_ktx2_file();
				basist::ktx2_transcoder k;
				if ((!k.init(ktx2_bytes.data(), ktx2_bytes.size_u32())) || (!k.start_transcoding()))
				{
					case_fail("%s/%s: ktx2_transcoder init/start failed", lc.m_name, cfg.m_name);
					continue;
				}

				bytes rgba_bytes((size_t)W * H * 4, 0xCD);
				if (!k.transcode_image_level(0, 0, 0, rgba_bytes.data(), W * H, RGBA32, 0))
				{
					case_fail("%s/%s: RGBA32 transcode failed", lc.m_name, cfg.m_name);
					continue;
				}

				uint32_t bad_rgba = 0, max_diff_rgba = 0;
				for (uint32_t i = 0; i < W * H; i++)
				{
					const uint8_t r = rgba_bytes[(size_t)i * 4 + 0];
					const uint8_t g = rgba_bytes[(size_t)i * 4 + 1];
					const uint8_t b = rgba_bytes[(size_t)i * 4 + 2];
					if ((r != g) || (g != b))
					{
						bad_rgba++;
						const uint32_t d1 = (uint32_t)abs((int)r - (int)g);
						const uint32_t d2 = (uint32_t)abs((int)g - (int)b);
						max_diff_rgba = basisu::maximum(max_diff_rgba, basisu::maximum(d1, d2));
					}
				}
				if (bad_rgba)
					case_fail("%s/%s: RGBA32 had %u pixel(s) with R!=G or G!=B (max diff %u)", lc.m_name, cfg.m_name, bad_rgba, max_diff_rgba);

				if (have_bc7)
				{
					bytes bc7_bytes((size_t)total_blocks * 16, 0xCD);
					if (!k.transcode_image_level(0, 0, 0, bc7_bytes.data(), total_blocks, transcoder_texture_format::cTFBC7_RGBA, 0))
					{
						case_fail("%s/%s: BC7 transcode failed", lc.m_name, cfg.m_name);
						continue;
					}
					basisu::image bc7_img;
					if (!decode_ldr(transcoder_texture_format::cTFBC7_RGBA, bc7_bytes, W, H, bc7_img))
					{
						case_fail("%s/%s: BC7 decode failed", lc.m_name, cfg.m_name);
						continue;
					}
					uint32_t bad_bc7 = 0, max_diff_bc7 = 0;
					for (uint32_t y = 0; y < H; y++)
						for (uint32_t x = 0; x < W; x++)
						{
							const basisu::color_rgba& c = bc7_img(x, y);
							if ((c.r != c.g) || (c.g != c.b))
							{
								bad_bc7++;
								const uint32_t d1 = (uint32_t)abs((int)c.r - (int)c.g);
								const uint32_t d2 = (uint32_t)abs((int)c.g - (int)c.b);
								max_diff_bc7 = basisu::maximum(max_diff_bc7, basisu::maximum(d1, d2));
							}
						}
					if (bad_bc7)
						case_fail("%s/%s: BC7 had %u pixel(s) with R!=G or G!=B (max diff %u)", lc.m_name, cfg.m_name, bad_bc7, max_diff_bc7);
				}
			}
		}

		case_end();
	}

	void check_quality()
	{
		quality_psnr();
		quality_etc1s_chroma_flag();
		quality_etc1s_hq_rgba32();
		quality_uastc_bc1_oracle();
		quality_uastc_la_rgb_match();
		quality_xuastc_gap_vectors();
		if (!g_opts.full())
			return;
		for (const input& in : g_inputs)
		{
			if (in.m_kind != container::cKTX2)
				continue;
			quality_dfd(in);
			if (in.m_hdr)
				continue;
			quality_flags(in);
			if ((basis_tex_format_is_xuastc_ldr(in.m_fmt)) || (basis_tex_format_is_astc_ldr(in.m_fmt)))
				quality_deblock(in);
		}
	}

	// ---------------------------------------------------------------------------------------------------------------------------------------
	// 3. Threading: an opt-in multithreaded transcode (cDecodeFlagsAllowJobPool, with a global job pool) must equal the serial one.
	// The threading inputs must also really queue tasks into the pool (counting_pool, see api_test.h).
	// ---------------------------------------------------------------------------------------------------------------------------------------

	static bool quick_target(transcoder_texture_format fmt)
	{
		switch (fmt)
		{
		case transcoder_texture_format::cTFRGBA32: case transcoder_texture_format::cTFBC7_RGBA: case transcoder_texture_format::cTFETC1_RGB:
		case transcoder_texture_format::cTFETC2_RGB: case transcoder_texture_format::cTFBC1_RGB: case transcoder_texture_format::cTFASTC_LDR_4x4_RGBA: case transcoder_texture_format::cTFPVRTC1_4_RGB:
		case transcoder_texture_format::cTFBC6H: case transcoder_texture_format::cTFRGBA_HALF:
			return true;
		default:
			return false;
		}
	}

	static void check_threading_etc1s_chroma();
	static void check_threading_capi_pool();

	void check_threading()
	{
		{
			basisu::job_pool jp(4);
			counting_pool pool(jp);
			basisu::transcoder_job_pool_scope scope(&pool);

			for (const input& in : g_inputs)
			{
				if (in.m_kind == container::cDDS)
					continue;
				opened o(in);
				uint32_t w = 0, h = 0;
				if ((!o.ok()) || (!o.dims(0, 0, 0, w, h)))
					continue;

				for (uint32_t f = 0; f < TOTAL_TF; f++)
				{
					const transcoder_texture_format fmt = (transcoder_texture_format)f;
					if ((!o.supported(fmt)) || ((!g_opts.full()) && (!quick_target(fmt))) || (npot_pvrtc1(o, fmt, w, h)))
						continue;
					if (!case_begin("thread/%s/%s", name(in), fmt_name(fmt)))
						continue;
					for (api a : o.apis())
					{
						xcode x;
						x.m_fmt = fmt;
						bytes serial, threaded;
						const bool ok_serial = run(o, a, x, out_units(fmt, w, h), serial, 0xCD);
						x.m_flags = cDecodeFlagsAllowJobPool;
						const bool ok_threaded = run(o, a, x, out_units(fmt, w, h), threaded, 0x5A);
						if ((!ok_serial) || (!ok_threaded))
							case_fail("%s failed (serial %d, threaded %d)", api_name(a), ok_serial, ok_threaded);
						else if (!same(serial, threaded))
							case_fail("%s threaded output differs from serial output", api_name(a));

						// ETC1S RGBA32 with cDecodeFlagsETC1SHighQualityChromaFiltering (the chroma filter) and the job pool allowed: the chroma filter post-pass may run in bands
						// (large levels only), and must equal the serial output. (Video: frame 0 only, an I-frame. The full ETC1S HQ thread checks, every chroma
						// target, level, frame and thread count: check_threading_etc1s_chroma().)
						if ((in.m_fmt == basis_tex_format::cETC1S) && (fmt == RGBA32))
						{
							x.m_flags = cDecodeFlagsETC1SHighQualityChromaFiltering;
							const bool ok_hq_serial = run(o, a, x, out_units(fmt, w, h), serial, 0xCD);
							const uint64_t tasks_before = pool.m_tasks;
							x.m_flags = cDecodeFlagsETC1SHighQualityChromaFiltering | cDecodeFlagsAllowJobPool;
							const bool ok_hq_threaded = run(o, a, x, out_units(fmt, w, h), threaded, 0x5A);
							if ((!ok_hq_serial) || (!ok_hq_threaded) || (!same(serial, threaded)))
								case_fail("%s cDecodeFlagsETC1SHighQualityChromaFiltering: threaded output differs from serial output, or failed", api_name(a));
							vlog("  %s ETC1S RGBA32 HQ queued %u tasks\n", api_name(a), (uint32_t)(pool.m_tasks - tasks_before));
						}
					}
					case_end();
				}

				// ETC1S: only the cDecodeFlagsETC1SHighQualityChromaFiltering chroma filter post-pass is threaded.
				// (A band size override larger than the default may make the ETC1S inputs' filter pass serial: then ETC1S isn't checked here.)
			if ((in.m_thread_input) && ((in.m_fmt != basis_tex_format::cETC1S) || (g_chroma_default_banding)) && ((!in.m_hdr) || (g_hdr_default_banding)) &&
				(case_begin("thread/%s/queues_tasks", name(in))))
				{
					for (api a : o.apis())
					{
						const uint64_t before = pool.m_tasks;
						// (HDR inputs: RGBA_HALF, one of their threaded targets; they have no RGBA32 output.)
						const transcoder_texture_format qfmt = in.m_hdr ? transcoder_texture_format::cTFRGBA_HALF : RGBA32;
						xcode x;
						x.m_fmt = qfmt;
						x.m_flags = cDecodeFlagsAllowJobPool | ((in.m_fmt == basis_tex_format::cETC1S) ? (uint32_t)cDecodeFlagsETC1SHighQualityChromaFiltering : 0U);
						bytes out;
						if (!run(o, a, x, out_units(qfmt, w, h), out))
							case_fail("%s failed", api_name(a));
						else if (pool.m_tasks == before)
							case_fail("%s queued no tasks into the job pool", api_name(a));
						vlog("  %s queued %u tasks\n", api_name(a), (uint32_t)(pool.m_tasks - before));
					}
					case_end();
				}
			}
		} // the 4-thread pool's scope

		check_threading_etc1s_chroma();
		check_threading_capi_pool();
	}

	// The C API's own job pool (bt_set_job_pool_threads(), bt_get_job_pool_threads(), bt_is_job_pool_supported()): with pools of 1, 3 and 8 extra
	// threads (quick: 1 and 3), BT_DECODE_FLAGS_ALLOW_JOB_POOL transcodes of the KTX2 thread inputs through the C API (RGBA32, BC7, ASTC 4x4; HDR: BC6H, RGBA_HALF) and
	// BT_RT_ENCODE_FLAGS_ALLOW_JOB_POOL bt_rt_encode_image() calls (BC7, ETC1, 256x256) equal the serial output; the pool is installed as the
	// transcoder's global job pool with the requested size and cleared by bt_set_job_pool_threads(0). Misuse: more than BT_MAX_JOB_POOL_EXTRA_THREADS.
	static void check_threading_capi_pool()
	{
		if (case_begin("thread/capi_pool/basics"))
		{
			if (!bt_is_job_pool_supported())
				case_fail("bt_is_job_pool_supported() is false in a native build");
			if ((bt_get_job_pool_threads() != 0) || (basisu_transcoder_get_job_pool() != nullptr))
				case_fail("a job pool is already set");
			if (!bt_set_job_pool_threads(0))
				case_fail("bt_set_job_pool_threads(0) without a pool failed");
			case_end();
		}

		// A 256x256 RGBA raster for the RT encode checks (deterministic noise plus a gradient).
		const uint32_t rw = 256, rh = 256;
		bytes raster((size_t)rw * rh * 4);
		uint32_t seed = 0x9E3779B9u;
		for (size_t i = 0; i < raster.size(); i++)
		{
			seed = seed * 1664525u + 1013904223u;
			raster[i] = (uint8_t)(((seed >> 24) & 0x3F) + (uint8_t)(((i / 4) % rw) / 2));
		}
		static const transcoder_texture_format s_rt_fmts[2] = { transcoder_texture_format::cTFBC7_RGBA, transcoder_texture_format::cTFETC1_RGB };
		const uint32_t rt_blocks = (rw / 4) * (rh / 4);
		auto rt_encode = [&](transcoder_texture_format fmt, uint32_t rt_flags, bytes& out) {
			out.assign((size_t)rt_blocks * unit_bytes(fmt), 0xCD);
			return bt_rt_encode_image(capi_ptr(raster.data()), rw, rh, 4, 0, capi_ptr(out.data()), rt_blocks, (uint32_t)fmt, rt_flags, BT_RT_ENCODE_SWIZZLE_IDENTITY, 0, 0, 0) != 0;
		};

		static const uint32_t s_pool_sizes[3] = { 1, 3, 8 };
		static const transcoder_texture_format s_fmts[5] = { RGBA32, transcoder_texture_format::cTFBC7_RGBA, transcoder_texture_format::cTFASTC_LDR_4x4_RGBA,
			transcoder_texture_format::cTFBC6H, transcoder_texture_format::cTFRGBA_HALF };
		for (uint32_t pi = 0; pi < (g_opts.full() ? 3u : 2u); pi++)
		{
			const uint32_t extra = s_pool_sizes[pi];
			if (!case_begin("thread/capi_pool/%u_extra_threads", extra))
				continue;
			const transcoder_job_pool* pPool = nullptr;
			if ((!bt_set_job_pool_threads(extra)) || (bt_get_job_pool_threads() != extra) || ((pPool = basisu_transcoder_get_job_pool()) == nullptr) ||
				(pPool->get_total_threads() != extra + 1))
			{
				case_fail("bt_set_job_pool_threads(%u) didn't install a %u thread pool", extra, extra + 1);
				bt_set_job_pool_threads(0);
				case_end();
				continue;
			}

			for (const input& in : g_inputs)
			{
				if ((in.m_kind != container::cKTX2) || (!in.m_thread_input) || (case_failed()))
					continue;
				opened o(in);
				uint32_t w = 0, h = 0;
				if ((!o.ok()) || (!o.dims(0, 0, 0, w, h)))
					continue;
				for (transcoder_texture_format fmt : s_fmts)
				{
					if ((!o.supported(fmt)) || (case_failed()))
						continue;
					for (api a : { api::cCAPI, api::cCAPIState })
					{
						xcode x;
						x.m_fmt = fmt;
						bytes serial, threaded;
						const bool ok_serial = run(o, a, x, out_units(fmt, w, h), serial, 0xCD);
						x.m_flags = BT_DECODE_FLAGS_ALLOW_JOB_POOL;
						const bool ok_threaded = run(o, a, x, out_units(fmt, w, h), threaded, 0x5A);
						if ((!ok_serial) || (!ok_threaded) || (!same(serial, threaded)))
							case_fail("%s %s %s: pooled output differs from serial (or failed: serial %d, pooled %d)", name(in), api_name(a), fmt_name(fmt), ok_serial, ok_threaded);
					}
				}
			}

			for (transcoder_texture_format fmt : s_rt_fmts)
			{
				bytes serial, threaded;
				const bool ok_serial = rt_encode(fmt, 0, serial), ok_threaded = rt_encode(fmt, BT_RT_ENCODE_FLAGS_ALLOW_JOB_POOL, threaded);
				if ((!ok_serial) || (!ok_threaded) || (!same(serial, threaded)))
					case_fail("bt_rt_encode_image %s: pooled output differs from serial (or failed: serial %d, pooled %d)", fmt_name(fmt), ok_serial, ok_threaded);
			}

			if ((!bt_set_job_pool_threads(0)) || (bt_get_job_pool_threads() != 0) || (basisu_transcoder_get_job_pool() != nullptr))
				case_fail("bt_set_job_pool_threads(0) didn't clear the pool");
			case_end();
		}

		// Resizing straight from one size to another, and the same size again (a no-op that keeps the installed pool).
		if (case_begin("thread/capi_pool/resize"))
		{
			if ((!bt_set_job_pool_threads(2)) || (!bt_set_job_pool_threads(5)) || (bt_get_job_pool_threads() != 5) ||
				(!basisu_transcoder_get_job_pool()) || (basisu_transcoder_get_job_pool()->get_total_threads() != 6))
				case_fail("resizing the pool from 2 to 5 extra threads failed");
			const transcoder_job_pool* pBefore = basisu_transcoder_get_job_pool();
			if ((!bt_set_job_pool_threads(5)) || (basisu_transcoder_get_job_pool() != pBefore))
				case_fail("setting the same size again replaced the pool");
			if ((!bt_set_job_pool_threads(0)) || (basisu_transcoder_get_job_pool() != nullptr))
				case_fail("bt_set_job_pool_threads(0) didn't clear the pool");
			case_end();
		}

		// Concurrent opt-in calls from several threads share one pool (each thread with its own handle and state): every output equals serial.
		if (case_begin("thread/capi_pool/concurrent_callers"))
		{
			const input* pIn = nullptr;
			for (const input& in : g_inputs)
				if ((in.m_kind == container::cKTX2) && (in.m_thread_input) && (!pIn))
					pIn = &in;
			if (!pIn)
				case_fail("no KTX2 threading input");
			bytes serial;
			uint32_t w = 0, h = 0;
			if (pIn)
			{
				opened o(*pIn);
				xcode x;
				if ((!o.ok()) || (!o.dims(0, 0, 0, w, h)) || (!run(o, api::cCAPI, x, out_units(RGBA32, w, h), serial, 0xCD)))
					case_fail("serial transcode of %s failed", name(*pIn));
			}
			if ((!case_failed()) && (bt_set_job_pool_threads(3)))
			{
				const uint32_t NUM_CALLERS = 4, ITERS = 3;
				std::atomic<uint32_t> bad(0);
				std::vector<std::thread> callers;
				for (uint32_t t = 0; t < NUM_CALLERS; t++)
					callers.emplace_back([&] {
						opened o(*pIn);
						for (uint32_t i = 0; i < ITERS; i++)
						{
							xcode x;
							x.m_flags = BT_DECODE_FLAGS_ALLOW_JOB_POOL;
							bytes out;
							if ((!o.ok()) || (!run(o, api::cCAPIState, x, out_units(RGBA32, w, h), out, 0x5A)) || (!same(out, serial)))
								bad++;
						}
					});
				for (std::thread& t : callers)
					t.join();
				if (bad)
					case_fail("%u of %u concurrent pooled transcodes of %s failed or differ from serial", bad.load(), NUM_CALLERS * ITERS, name(*pIn));
				bt_set_job_pool_threads(0);
			}
			else if (!case_failed())
				case_fail("bt_set_job_pool_threads(3) failed");
			case_end();
		}

		if (case_begin("misuse/capi_pool/too_many_threads/bt_set_job_pool_threads"))
		{
			if (bt_set_job_pool_threads(BT_MAX_JOB_POOL_EXTRA_THREADS + 1))
				case_fail("bt_set_job_pool_threads(%u) succeeded", BT_MAX_JOB_POOL_EXTRA_THREADS + 1);
			expect_caller_error("basisu_wasm_transcoder_api.cpp", "bt_set_job_pool_threads");
			if ((bt_get_job_pool_threads() != 0) || (basisu_transcoder_get_job_pool() != nullptr))
				case_fail("a rejected bt_set_job_pool_threads() call changed the pool");
			case_end();
		}
	}

	// ETC1S cDecodeFlagsETC1SHighQualityChromaFiltering chroma filter post-pass threading (see transcoder_job_pool in basisu_transcoder.h): for every chroma target, every
	// level/layer/face (video: frames in order; each pass opens the input afresh, so it starts with a fresh video state), in the tight layout and a padded
	// one (pitch and, uncompressed, rows larger than the image), the output with cDecodeFlagsAllowJobPool and job pools of 1, 2, 3, 4, 8 and 16 threads
	// must equal the serial output (no global job pool) byte for byte. Without cDecodeFlagsETC1SHighQualityChromaFiltering, ETC1S with the job pool allowed must equal the serial
	// output and queue no task.
	// Task counts (counting_pool): every pass must queue exactly the documented number of bands (chroma_filter_bands(), api_test.h) of every
	// level/layer/face whose target is filtered (chroma_target_filtered(): not ASTC LDR 4x4 of a file with alpha slices, nor a re-encoder compiled out
	// of the build): none with a 1-thread pool, none for levels of <= BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS blocks or that give fewer than 2
	// bands. With the default band size the m_thread_input inputs and kodim23.ktx2 must queue tasks with 2 or more threads for every filtered target,
	// and their HQ output must differ from the default output, so the checks can't silently pass serial-only.
	// --quick: the m_thread_input ETC1S inputs and kodim23.ktx2 through their first API, padded layout with 2 and 16 threads only. --full: every
	// ETC1S input (not DDS) through every API, both layouts with every thread count.
	// Case ids: thread/<input>/etc1s_hq_chroma/<target>.
	static const transcoder_texture_format g_chroma_targets[] = { transcoder_texture_format::cTFBC7_RGBA, transcoder_texture_format::cTFBC1_RGB,
		transcoder_texture_format::cTFBC3_RGBA, transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, transcoder_texture_format::cTFETC2_RGBA, transcoder_texture_format::cTFETC2_RGB, RGBA32 };

	static bool input_has_alpha_slices(const input& in)
	{
		if (in.m_kind == container::cKTX2)
		{
			ktx2_transcoder t;
			return t.init(in.m_data.data(), in.m_data.size_u32()) && (t.get_has_alpha() != 0);
		}
		basisu_transcoder t;
		basisu_file_info fi;
		return t.get_file_info(in.m_data.data(), in.m_data.size_u32(), fi) && fi.m_has_alpha_slices;
	}

	// Transcodes every level/layer/face of in (frames in order) through API a with flags into one concatenated buffer, opening it afresh.
	// pad: 0 = the default (tight) layout, else the row pitch is the row's blocks/pixels + pad, and uncompressed targets get 2 extra rows.
	// expected_tasks: the bands the chroma filter passes queue with a threads-thread pool if the target is filtered (see chroma_filter_bands()).
	static bool chroma_all_images(const input& in, api a, transcoder_texture_format fmt, uint32_t flags, uint32_t pad, bytes& out, uint32_t threads, uint64_t& expected_tasks)
	{
		out.clear();
		expected_tasks = 0;
		opened o(in);
		if (!o.ok())
			return false;
		const bool uncompressed = basis_transcoder_format_is_uncompressed(fmt);
		for (uint32_t layer = 0; layer < o.layers(); layer++)
			for (uint32_t face = 0; face < o.faces(); face++)
				for (uint32_t level = 0; level < o.levels(); level++)
				{
					uint32_t w = 0, h = 0;
					if (!o.dims(level, layer, face, w, h))
						return false;
					xcode x;
					x.m_level = level;
					x.m_layer = layer;
					x.m_face = face;
					x.m_fmt = fmt;
					x.m_flags = flags;
					uint32_t units = out_units(fmt, w, h);
					if (pad)
					{
						x.m_pitch = (uncompressed ? w : ((w + 3) / 4)) + pad;
						x.m_rows = uncompressed ? (h + 2) : 0;
						units = x.m_pitch * (uncompressed ? x.m_rows : ((h + 3) / 4));
					}
					expected_tasks += chroma_filter_bands((w + 3) / 4, (h + 3) / 4, threads);
					bytes img;
					if (!run(o, a, x, units, img, 0x5A))
						return false;
					out.append(img);
				}
		return true;
	}

	static void etc1s_chroma_thread_check(const input& in, bool big, counting_pool* const* ppPools)
	{
		const bool has_alpha = input_has_alpha_slices(in);
		std::vector<api> apis;
		{
			opened o(in);
			if (!o.ok())
			{
				setup_fail("%s: open failed (thread/etc1s_hq_chroma)", name(in));
				return;
			}
			apis = o.apis();
		}
		if (!g_opts.full())
			apis.resize(1);

		for (transcoder_texture_format fmt : g_chroma_targets)
		{
			if ((!basis_is_format_supported(fmt, basis_tex_format::cETC1S)) || (!case_begin("thread/%s/etc1s_hq_chroma/%s", name(in), fmt_name(fmt))))
				continue;
			// ASTC LDR 4x4 output of a file with alpha slices isn't chroma filtered (see etc1s_pixel_chroma_filter_target()), nor a target whose
			// re-encoder is compiled out.
			const bool filtered = chroma_target_filtered(fmt, has_alpha);

			for (api a : apis)
			{
				bytes hq_tight;
				for (uint32_t pad : { 0u, 3u })
				{
					bytes serial, threaded;
					uint64_t expected = 0;
					if (!chroma_all_images(in, a, fmt, cDecodeFlagsETC1SHighQualityChromaFiltering, pad, serial, 1, expected))
					{
						case_fail("%s pad %u: the serial cDecodeFlagsETC1SHighQualityChromaFiltering transcode failed", api_name(a), pad);
						continue;
					}
					if (!pad)
						hq_tight = serial;
					for (uint32_t t = 0; t < NUM_CHROMA_THREAD_COUNTS; t++)
					{
						const uint32_t threads = g_chroma_thread_counts[t];
						if ((pad) && (!g_opts.full()) && (threads != 2) && (threads != 16))
							continue;
						counting_pool& pool = *ppPools[t];
						const uint64_t before = pool.m_tasks;
						bool ok;
						{
							basisu::transcoder_job_pool_scope scope(&pool);
							ok = chroma_all_images(in, a, fmt, cDecodeFlagsETC1SHighQualityChromaFiltering | cDecodeFlagsAllowJobPool, pad, threaded, threads, expected);
						}
						if (!filtered)
							expected = 0;
						const uint64_t tasks = pool.m_tasks - before;
						vlog("  %s pad %u %u threads: %u tasks (expected %u)\n", api_name(a), pad, threads, (uint32_t)tasks, (uint32_t)expected);
						if (!ok)
							case_fail("%s pad %u, %u threads: the threaded cDecodeFlagsETC1SHighQualityChromaFiltering transcode failed", api_name(a), pad, threads);
						else if (!same(serial, threaded))
							case_fail("%s pad %u, %u threads: threaded cDecodeFlagsETC1SHighQualityChromaFiltering output differs from serial output", api_name(a), pad, threads);
						if (tasks != expected)
							case_fail("%s pad %u, %u threads: queued %u tasks, expected %u (the chroma filter bands)", api_name(a), pad, threads, (uint32_t)tasks, (uint32_t)expected);
						else if ((threads > 1) && (big) && (filtered) && (g_chroma_default_banding) && (!tasks))
							case_fail("%s pad %u, %u threads: queued no tasks (the chroma filter pass wasn't threaded)", api_name(a), pad, threads);
					}
				}

				// Without cDecodeFlagsETC1SHighQualityChromaFiltering: no filter, so no task, and the serial output.
				bytes def, def_threaded;
				counting_pool& pool = *ppPools[NUM_CHROMA_THREAD_COUNTS - 1];
				const uint64_t before = pool.m_tasks;
				uint64_t unused = 0;
				bool ok = chroma_all_images(in, a, fmt, 0, 0, def, 1, unused);
				{
					basisu::transcoder_job_pool_scope scope(&pool);
					ok = chroma_all_images(in, a, fmt, cDecodeFlagsAllowJobPool, 0, def_threaded, 1, unused) && ok;
				}
				if ((!ok) || (!same(def, def_threaded)))
					case_fail("%s: without cDecodeFlagsETC1SHighQualityChromaFiltering, the job pool output differs from the serial output, or failed", api_name(a));
				else if (pool.m_tasks != before)
					case_fail("%s: without cDecodeFlagsETC1SHighQualityChromaFiltering, ETC1S queued %u tasks", api_name(a), (uint32_t)(pool.m_tasks - before));
				// The big inputs have chroma edges: a filtered target's HQ output must differ from the default (or the byte identity above would be vacuous).
				if ((ok) && (big) && (filtered) && (same(def, hq_tight)))
					case_fail("%s: cDecodeFlagsETC1SHighQualityChromaFiltering output equals the default output (not chroma filtered)", api_name(a));
			}
			case_end();
		}
	}

	static void check_threading_etc1s_chroma()
	{
		if (!group_enabled("thread"))
			return;

		std::vector<std::unique_ptr<basisu::job_pool>> job_pools;
		std::vector<std::unique_ptr<counting_pool>> pools;
		counting_pool* pool_ptrs[NUM_CHROMA_THREAD_COUNTS];
		job_pools.reserve(NUM_CHROMA_THREAD_COUNTS);
		pools.reserve(NUM_CHROMA_THREAD_COUNTS);
		for (uint32_t t = 0; t < NUM_CHROMA_THREAD_COUNTS; t++)
		{
			job_pools.emplace_back(new basisu::job_pool(g_chroma_thread_counts[t]));
			pools.emplace_back(new counting_pool(*job_pools.back()));
			pool_ptrs[t] = pools.back().get();
		}

		for (const input& in : g_inputs)
		{
			if ((in.m_kind == container::cDDS) || (in.m_fmt != basis_tex_format::cETC1S) || ((!g_opts.full()) && (!in.m_thread_input)))
				continue;
			etc1s_chroma_thread_check(in, in.m_thread_input, pool_ptrs);
		}

		// The tracked opaque photo (768x512: 192x128 blocks).
		const std::string dir = test_files_dir();
		input k;
		if ((!dir.size()) || (!basisu::read_file_to_vec((dir + "/kodim23.ktx2").c_str(), k.m_data)) || (!k.m_data.size()))
		{
			if (!g_opts.m_list)
				setup_fail("test_files/kodim23.ktx2 not found in ., .. or <exe dir>/.. (thread/kodim23.ktx2/etc1s_hq_chroma)");
		}
		else
		{
			k.m_name = "kodim23.ktx2";
			k.m_content = "kodim23_tracked";
			k.m_kind = container::cKTX2;
			k.m_fmt = basis_tex_format::cETC1S;
			etc1s_chroma_thread_check(k, true, pool_ptrs);
		}
	}

	// ---------------------------------------------------------------------------------------------------------------------------------------
	// 4. Layout: a larger output row pitch (and, for uncompressed targets, more rows) must give the default output re-strided. The buffer is
	// pitch * rows (pitch * block rows), which every API accepts (DDS passthrough copies require it). Block formats: the padding must be untouched.
	// Uncompressed formats: only the image is compared, since the texels of the edge blocks past the width/height may be written into the
	// padding (documented). PVRTC1 is skipped: it's swizzled, so every API rejects a padded pitch (see misuse/<input>/pvrtc1_padded_pitch).
	// ---------------------------------------------------------------------------------------------------------------------------------------
	void check_layout()
	{
		// (pad, extra rows of uncompressed targets): quick pitch+3, --full pitch+1/3/17, --extended also pitch+31/64 and, uncompressed only,
		// pitch+1 with 1 or 7 extra rows (ids .../pitch+1/rows+1, rows+7). The extra rows themselves aren't checked: an edge block may write its
		// texels past the height into them (documented, see above).
		struct layout_case { uint32_t m_pad, m_extra_rows; };
		std::vector<layout_case> pads = { { 3, 2 } };
		if (g_opts.full())
			pads = { { 1, 2 }, { 3, 2 }, { 17, 2 } };
		if (g_opts.extended())
			pads.insert(pads.end(), { { 31, 2 }, { 64, 2 }, { 1, 1 }, { 1, 7 } });

		for (const input& in : g_inputs)
		{
			if ((!g_opts.full()) && (in.m_thread_input))
				continue;
			opened o(in);
			uint32_t w = 0, h = 0;
			if ((!o.ok()) || (!o.dims(0, 0, 0, w, h)))
				continue;

			for (uint32_t f = 0; f < TOTAL_TF; f++)
			{
				const transcoder_texture_format fmt = (transcoder_texture_format)f;
				if ((!o.supported(fmt)) || (is_pvrtc1(fmt)))
					continue;

				const bool uncompressed = basis_transcoder_format_is_uncompressed(fmt);
				const uint32_t bw = basis_get_block_width(fmt), bh = basis_get_block_height(fmt);
				const uint32_t row_units = uncompressed ? w : ((w + bw - 1) / bw);
				const uint32_t num_rows = uncompressed ? h : ((h + bh - 1) / bh);
				const size_t row_bytes = (size_t)row_units * unit_bytes(fmt);

				for (const layout_case& lc : pads)
				{
					const uint32_t pad = lc.m_pad;
					char rows_id[32] = "";
					if (lc.m_extra_rows != 2)
						snprintf(rows_id, sizeof(rows_id), "/rows+%u", lc.m_extra_rows);
					if (((lc.m_extra_rows != 2) && (!uncompressed)) || (!case_begin("layout/%s/%s/pitch+%u%s", name(in), fmt_name(fmt), pad, rows_id)))
						continue;

					xcode x, def;
					x.m_fmt = def.m_fmt = fmt;
					x.m_pitch = row_units + pad;
					x.m_rows = uncompressed ? (h + lc.m_extra_rows) : 0;
					const uint32_t units = x.m_pitch * (uncompressed ? x.m_rows : num_rows);
					const size_t pitch_bytes = (size_t)x.m_pitch * unit_bytes(fmt);

					for (api a : o.apis())
					{
						bytes def_out, out;
						if ((!run(o, a, def, out_units(fmt, w, h), def_out)) || (!run(o, a, x, units, out, 0x5A)))
						{
							case_fail("%s failed", api_name(a));
							continue;
						}

						// Block formats: the expected buffer is all fill, plus the default output's rows at the new pitch.
						bool ok = true;
						if (uncompressed)
						{
							for (uint32_t r = 0; r < num_rows; r++)
								ok = ok && !memcmp(&out[r * pitch_bytes], &def_out[r * row_bytes], row_bytes);
						}
						else
						{
							bytes expected(out.size(), 0x5A);
							for (uint32_t r = 0; r < num_rows; r++)
								memcpy(&expected[r * pitch_bytes], &def_out[r * row_bytes], row_bytes);
							ok = same(out, expected);
						}
						if (!ok)
							case_fail("%s output with row pitch %u%s isn't the default output re-strided", api_name(a), x.m_pitch, uncompressed ? (std::string(" and ") + std::to_string(x.m_rows) + " rows").c_str() : "");
					}
					case_end();
				}
			}
		}
	}

	// ---------------------------------------------------------------------------------------------------------------------------------------
	// 5. Quiet queries: basis_is_format_supported() and dds_transcoder::is_transcode_format_supported() take EVERY in-range pair and must never
	// assert (an assert ends the run). The C API's bt_basis_is_format_supported() must agree with the C++ one.
	// ---------------------------------------------------------------------------------------------------------------------------------------
	void check_quiet_queries()
	{
		if (case_begin("quiet/basis_is_format_supported"))
		{
			uint32_t total_supported = 0;
			for (uint32_t f = 0; f < TOTAL_TF; f++)
			{
				for (uint32_t b = 0; b < (uint32_t)basis_tex_format::cTotalFormats; b++)
				{
					const bool cpp = basis_is_format_supported((transcoder_texture_format)f, (basis_tex_format)b);
					if (cpp != (bt_basis_is_format_supported(f, b) != 0))
						case_fail("bt_basis_is_format_supported(%u, %u) disagrees with basis_is_format_supported()", f, b);
					total_supported += cpp;
				}
			}
			if (!total_supported)
				case_fail("no pair is supported");

			// Every block_format enumerator must have a non-empty name (zero caller-error records).
			for (uint32_t bf = 0; bf < (uint32_t)block_format::cTotalBlockFormats; bf++)
			{
				const char* pName = basis_get_block_format_name(static_cast<block_format>(bf));
				if ((!pName) || (!pName[0]))
					case_fail("basis_get_block_format_name(%u) returned empty", bf);
			}

			// block_format_is_hdr() must include the uncompressed HDR formats.
			if ((!block_format_is_hdr(block_format::cRGBA_HALF)) || (!block_format_is_hdr(block_format::cRGB_HALF)) ||
				(!block_format_is_hdr(block_format::cRGB_9E5)) || (block_format_is_hdr(block_format::cRGBA32)))
				case_fail("block_format_is_hdr() mismatch on uncompressed HDR/LDR formats");

			// Out-of-range LDR helpers and basis_validate_output_buffer_size() must quietly return false.
			for (uint32_t bad_tf : { TOTAL_TF, TOTAL_TF + 1, 255u, 0xFFFFFFFFu })
			{
				if (basis_transcoder_format_is_ldr(static_cast<transcoder_texture_format>(bad_tf)))
					case_fail("basis_transcoder_format_is_ldr(%u) returned true", bad_tf);
				if (basis_validate_output_buffer_size(static_cast<transcoder_texture_format>(bad_tf), 1024, 16, 16, 0, 0))
					case_fail("basis_validate_output_buffer_size(%u) returned true", bad_tf);
			}
			for (uint32_t bad_btf : { (uint32_t)basis_tex_format::cTotalFormats, (uint32_t)basis_tex_format::cTotalFormats + 1, 255u, 0xFFFFFFFFu })
				if (basis_tex_format_is_ldr(static_cast<basis_tex_format>(bad_btf)))
					case_fail("basis_tex_format_is_ldr(%u) returned true", bad_btf);

			// Uninitialized, failed-init, and cleared dds_transcoder / ktx2_transcoder must assert BASIST_ASSERT_CALLER_ERROR()
			// in Debug and return false for all formats.
			{
				static const uint8_t bad_bytes[16] = { 0, 1, 2, 3 };
				dds_transcoder d;
				ktx2_transcoder k;
				for (uint32_t pass = 0; pass < 3; pass++)
				{
					if (pass == 1)
					{
						if (d.init(bad_bytes, sizeof(bad_bytes)) || k.init(bad_bytes, sizeof(bad_bytes)))
							case_fail("garbage bytes accepted by init()");
					}
					else if (pass == 2)
					{
						d.clear();
						k.clear();
					}
					for (uint32_t f = 0; f < TOTAL_TF; f++)
					{
						const transcoder_texture_format fmt = static_cast<transcoder_texture_format>(f);
						if (d.is_transcode_format_supported(fmt))
							case_fail("uninitialized/failed/cleared dds_transcoder::is_transcode_format_supported(%s) returned true (pass %u)", fmt_name(fmt), pass);
						expect_caller_error("basisu_dds_transcoder.inl", "is_transcode_format_supported");

						if (k.is_transcode_format_supported(fmt))
							case_fail("uninitialized/failed/cleared ktx2_transcoder::is_transcode_format_supported(%s) returned true (pass %u)", fmt_name(fmt), pass);
						expect_caller_error("basisu_ktx2_bc_transcoder.inl", "is_transcode_format_supported");

						if (k.will_deblock(fmt, 0))
							case_fail("uninitialized/failed/cleared ktx2_transcoder::will_deblock(%s, 0) returned true (pass %u)", fmt_name(fmt), pass);
						expect_caller_error("basisu_transcoder.cpp", "will_deblock");

						if (k.will_deblock(fmt, cDecodeFlagsForceDeblockFiltering))
							case_fail("uninitialized/failed/cleared ktx2_transcoder::will_deblock(%s, force) returned true (pass %u)", fmt_name(fmt), pass);
						expect_caller_error("basisu_transcoder.cpp", "will_deblock");
					}
				}
			}

			case_end();
		}

		for (const input& in : g_inputs)
		{
			if ((in.m_kind != container::cDDS) || (!case_begin("quiet/dds_is_transcode_format_supported/%s", name(in))))
				continue;
			opened o(in);
			uint32_t total_supported = 0;
			for (uint32_t f = 0; f < TOTAL_TF; f++)
			{
				const bool cpp = o.m_dds.is_transcode_format_supported((transcoder_texture_format)f);
				// The C API's quiet query must agree (and never assert).
				if (cpp != (bt_dds_is_transcode_format_supported(o.m_dds_capi, f) != 0))
					case_fail("bt_dds_is_transcode_format_supported(%u) disagrees with dds_transcoder::is_transcode_format_supported()", f);
				total_supported += cpp;
			}
			// Out of range targets and bad handles: false, no assert.
			uint64_t junk[64] = {};
			for (uint32_t f : { TOTAL_TF, TOTAL_TF + 1, 255u, 0xFFFFFFFFu })
				if (bt_dds_is_transcode_format_supported(o.m_dds_capi, f))
					case_fail("bt_dds_is_transcode_format_supported(%u) returned true", f);
			const uint64_t state = bt_ktx2_create_transcode_state();
			if ((bt_dds_is_transcode_format_supported(0, (uint32_t)RGBA32)) || (bt_dds_is_transcode_format_supported(capi_ptr(junk), (uint32_t)RGBA32)) ||
				(bt_dds_is_transcode_format_supported(state, (uint32_t)RGBA32)))
				case_fail("bt_dds_is_transcode_format_supported() on a bad handle returned true");
			bt_ktx2_destroy_transcode_state(state);
			if ((!o.ok()) || (!total_supported))
				case_fail("no target is supported");
			case_end();
		}

		// bt_ktx2_get_level_num_stripes() on every image of every KTX2 input (after bt_ktx2_start_transcoding()): it must equal
		// ktx2_transcoder::get_image_level_num_stripes() (valid: every input's stripe data is), be 1 for formats other than XUASTC LDR / XUBC7,
		// and never assert. The threading input xuastc6x6_256x256 is written with forced stripes, so it must report more than 1. --extended also
		// checks its 128x128 seed files (g_ext_inputs, empty otherwise), which include a striped XUBC7 file.
		for (const std::vector<input>* pList : { &g_inputs, &g_ext_inputs })
		for (const input& in : *pList)
		{
			if ((in.m_kind != container::cKTX2) || (!case_begin("quiet/ktx2_level_num_stripes/%s", name(in))))
				continue;
			opened o(in);
			if (!o.ok())
				case_fail("the input didn't open");
			uint32_t max_stripes = 0;
			const basis_tex_format src_fmt = o.m_ktx2.get_basis_tex_format();
			const bool can_stripe = basis_tex_format_is_xuastc_ldr(src_fmt) || (src_fmt == basis_tex_format::cXUBC7);
			for (uint32_t level = 0; (o.ok()) && (level < o.levels()) && (!case_failed()); level++)
				for (uint32_t layer = 0; (layer < o.layers()) && (!case_failed()); layer++)
					for (uint32_t face = 0; (face < o.faces()) && (!case_failed()); face++)
					{
						bool valid = false;
						const uint32_t cpp = o.m_ktx2.get_image_level_num_stripes(level, layer, face, nullptr, &valid);
						const uint32_t c = bt_ktx2_get_level_num_stripes(o.m_capi, level, layer, face);
						if ((!valid) || (c != cpp) || (c < 1) || (c > 16) || ((!can_stripe) && (c != 1)))
							case_fail("level %u layer %u face %u: bt_ktx2_get_level_num_stripes() %u, get_image_level_num_stripes() %u (valid %u)", level, layer,
								face, c, cpp, valid);
						max_stripes = basisu::maximum(max_stripes, c);
					}
			if ((!case_failed()) && (in.m_thread_input) && (basis_tex_format_is_xuastc_ldr(src_fmt)) && (max_stripes < 2))
				case_fail("the striped threading input reports %u stripes", max_stripes);
			case_end();
		}

		// bt_dds_open() never asserts: not DDS data, a truncated header, a null pointer, zeros.
		if (case_begin("quiet/bt_dds_open"))
		{
			const input* pKtx2 = find_input("etc1s_mips_64x64.ktx2");
			const input* pDds = find_input("uastc_61x37_bc7.dds");
			uint8_t zeros[256] = {};
			if ((!pKtx2) || (!pDds))
				case_fail("inputs missing");
			else
			{
				uint64_t h = bt_dds_open(capi_ptr(pKtx2->m_data.data()), pKtx2->m_data.size_u32());
				if (h)
					case_fail("bt_dds_open() accepted a KTX2 file");
				bt_dds_close(h);
				for (uint32_t len : { 0u, 4u, 127u, 128u, 147u })
				{
					h = bt_dds_open(capi_ptr(pDds->m_data.data()), basisu::minimum<uint32_t>(len, pDds->m_data.size_u32()));
					if (h)
						case_fail("bt_dds_open() accepted %u bytes", len);
					bt_dds_close(h);
				}
				h = bt_dds_open(0, pDds->m_data.size_u32());
				if (h)
					case_fail("bt_dds_open() accepted a null pointer");
				bt_dds_close(h);
				h = bt_dds_open(capi_ptr(zeros), sizeof(zeros));
				if (h)
					case_fail("bt_dds_open() accepted zeros");
				bt_dds_close(h);
				// The KTX2 opener must not take a DDS file either.
				h = bt_ktx2_open(capi_ptr(pDds->m_data.data()), pDds->m_data.size_u32());
				if (h)
					case_fail("bt_ktx2_open() accepted a DDS file");
				bt_ktx2_close(h);
				if (!(bt_get_capabilities() & BT_CAP_DDS))
					case_fail("BT_CAP_DDS isn't set");
			}
			case_end();
		}

		// Issue #259: KTX2 m_iframe_flag semantics across ETC1S & non-ETC1S videos (with KTXanimData) and non-ETC1S still textures.
		if (case_begin("quiet/ktx2_video_iframe_flag"))
		{
			auto make_frame = [](uint32_t w, uint32_t h, uint32_t frame_idx) -> basisu::image
			{
				basisu::image img(w, h);
				for (uint32_t y = 0; y < h; y++)
				{
					for (uint32_t x = 0; x < w; x++)
					{
						const uint32_t r = ((x * 13u + frame_idx * 53u) ^ (y * 7u)) & 255u;
						const uint32_t g = ((y * 17u + frame_idx * 37u) + x * 3u) & 255u;
						const uint32_t b = (((x + y) * 11u) + frame_idx * 71u) & 255u;
						img(x, y).set((uint8_t)r, (uint8_t)g, (uint8_t)b, 255);
					}
				}
				return img;
			};

			auto encode_ktx2 = [&](basis_tex_format fmt, basist::basis_texture_type tex_type, uint32_t num_layers, bool zstd, bool add_anim_data, bytes& out_ktx2) -> bool
			{
				basisu::job_pool jpool(1);
				basisu::basis_compressor_params params;
				const int quality = (fmt == basis_tex_format::cETC1S) ? 75 : -1;
				params.set_format_mode_and_quality_effort(fmt, quality, 0);
				params.m_status_output = false;
				params.m_create_ktx2_file = true;
				params.m_ktx2_uastc_supercompression = zstd ? basist::KTX2_SS_ZSTANDARD : basist::KTX2_SS_NONE;
				params.m_tex_type = tex_type;
				params.m_mip_gen = false;
				params.m_multithreading = false;
				params.m_pJob_pool = &jpool;

				for (uint32_t i = 0; i < num_layers; i++)
					params.m_source_images.push_back(make_frame(16, 16, i));

				if (add_anim_data)
				{
					basist::key_value kv;
					const char* pKey = "KTXanimData";
					kv.m_key.resize(strlen(pKey) + 1);
					memcpy(kv.m_key.data(), pKey, kv.m_key.size());
					basist::ktx2_animdata ad;
					ad.m_duration = 1;
					ad.m_timescale = 24;
					ad.m_loopcount = 0;
					kv.m_value.resize(sizeof(ad));
					memcpy(kv.m_value.data(), &ad, sizeof(ad));
					params.m_key_values.push_back(kv);
				}

				basisu::basis_compressor comp;
				if ((!comp.init(params)) || (comp.process() != basisu::basis_compressor::cECSuccess))
					return false;

				out_ktx2 = comp.get_output_ktx2_file();
				return !out_ktx2.empty();
			};

			// 1) 4-frame ETC1S KTX2 video (with KTXanimData):
			//    Before start_transcoding(): m_iframe_flag == false on all frames (0..3).
			//    After  start_transcoding(): frame 0 == true, frames 1..3 == false (both C++ & C API).
			{
				bytes ktx2;
				if (!encode_ktx2(basis_tex_format::cETC1S, basist::cBASISTexTypeVideoFrames, 4, false, true, ktx2))
					case_fail("ETC1S 4-frame video encode failed");
				else
				{
					ktx2_transcoder kt;
					const uint64_t ch = bt_ktx2_open(capi_ptr(ktx2.data()), ktx2.size_u32());
					if ((!kt.init(ktx2.data(), ktx2.size_u32())) || (!ch))
						case_fail("ETC1S 4-frame video open/init failed");
					else
					{
						if ((!kt.is_video()) || (!bt_ktx2_is_video(ch)))
							case_fail("ETC1S 4-frame video: is_video() false before start_transcoding()");

						for (uint32_t f = 0; f < 4; f++)
						{
							ktx2_image_level_info li;
							if (!kt.get_image_level_info(li, 0, f, 0))
								case_fail("ETC1S video frame %u: get_image_level_info failed before start_transcoding()", f);
							else if (li.m_iframe_flag)
								case_fail("ETC1S video frame %u: m_iframe_flag was true before start_transcoding()", f);

							if (bt_ktx2_get_level_iframe_flag(ch, 0, f, 0) != 0)
								case_fail("ETC1S video frame %u: bt_ktx2_get_level_iframe_flag was true before start_transcoding()", f);
						}

						if ((!kt.start_transcoding()) || (!bt_ktx2_start_transcoding(ch)))
							case_fail("ETC1S 4-frame video start_transcoding() failed");
						else
						{
							for (uint32_t f = 0; f < 4; f++)
							{
								const bool expected = (f == 0);
								ktx2_image_level_info li;
								if (!kt.get_image_level_info(li, 0, f, 0))
									case_fail("ETC1S video frame %u: get_image_level_info failed after start_transcoding()", f);
								else if (li.m_iframe_flag != expected)
									case_fail("ETC1S video frame %u: m_iframe_flag=%u, expected %u", f, (uint32_t)li.m_iframe_flag, (uint32_t)expected);

								const bool c_flag = (bt_ktx2_get_level_iframe_flag(ch, 0, f, 0) != 0);
								if (c_flag != expected)
									case_fail("ETC1S video frame %u: bt_ktx2_get_level_iframe_flag=%u, expected %u", f, (uint32_t)c_flag, (uint32_t)expected);
							}
						}
					}
					bt_ktx2_close(ch);
				}
			}

			// 2) 4-frame non-ETC1S KTX2 videos (UASTC LDR 4x4 plain & Zstd, XUASTC LDR, XUBC7, with KTXanimData):
			//    is_video() == true, every frame 0..3 reports m_iframe_flag == true (C++ & C API), and random-access seek [3,1,2,0] is 0-bit identical to [0,1,2,3].
			struct video_case { const char* m_pName; basis_tex_format m_fmt; bool m_zstd; };
			static const video_case s_video_cases[] =
			{
				{ "uastc_ldr_4x4_plain", basis_tex_format::cUASTC_LDR_4x4, false },
				{ "uastc_ldr_4x4_zstd",  basis_tex_format::cUASTC_LDR_4x4, true  },
				{ "xuastc_ldr_4x4",      basis_tex_format::cXUASTC_LDR_4x4, false },
				{ "xubc7",               basis_tex_format::cXUBC7,         false },
			};

			for (const video_case& vc : s_video_cases)
			{
				bytes ktx2;
				if (!encode_ktx2(vc.m_fmt, basist::cBASISTexTypeVideoFrames, 4, vc.m_zstd, true, ktx2))
				{
					case_fail("%s 4-frame video encode failed", vc.m_pName);
					continue;
				}

				ktx2_transcoder kt_seq, kt_seek;
				const uint64_t ch = bt_ktx2_open(capi_ptr(ktx2.data()), ktx2.size_u32());
				if ((!kt_seq.init(ktx2.data(), ktx2.size_u32())) || (!kt_seq.start_transcoding()) || (!ch) || (!bt_ktx2_start_transcoding(ch)))
				{
					case_fail("%s 4-frame video open/start_transcoding failed", vc.m_pName);
					bt_ktx2_close(ch);
					continue;
				}

				if ((!kt_seq.is_video()) || (!bt_ktx2_is_video(ch)))
					case_fail("%s 4-frame video: is_video() returned false", vc.m_pName);

				bytes seq_frames[4];
				const uint32_t pixels = 16u * 16u;
				for (uint32_t f = 0; f < 4; f++)
				{
					ktx2_image_level_info li;
					if (!kt_seq.get_image_level_info(li, 0, f, 0))
						case_fail("%s video frame %u: get_image_level_info failed", vc.m_pName, f);
					else if (!li.m_iframe_flag)
						case_fail("%s video frame %u: m_iframe_flag=false, expected true", vc.m_pName, f);

					if (bt_ktx2_get_level_iframe_flag(ch, 0, f, 0) == 0)
						case_fail("%s video frame %u: bt_ktx2_get_level_iframe_flag=false, expected true", vc.m_pName, f);

					seq_frames[f].resize(pixels * 4u);
					if (!kt_seq.transcode_image_level(0, f, 0, seq_frames[f].data(), pixels, transcoder_texture_format::cTFRGBA32))
						case_fail("%s video frame %u: sequential RGBA32 transcode failed", vc.m_pName, f);
				}
				bt_ktx2_close(ch);

				// Random-access seek verification on a fresh transcoder: [3, 1, 2, 0] must be 0-bit identical to [0, 1, 2, 3].
				if ((!kt_seek.init(ktx2.data(), ktx2.size_u32())) || (!kt_seek.start_transcoding()))
					case_fail("%s 4-frame video fresh seek transcoder init/start failed", vc.m_pName);
				else
				{
					static const uint32_t s_seek_order[4] = { 3, 1, 2, 0 };
					for (uint32_t idx = 0; idx < 4; idx++)
					{
						const uint32_t f = s_seek_order[idx];
						bytes seek_buf(pixels * 4u);
						if (!kt_seek.transcode_image_level(0, f, 0, seek_buf.data(), pixels, transcoder_texture_format::cTFRGBA32))
							case_fail("%s video frame %u: random-access seek transcode failed", vc.m_pName, f);
						else if ((seek_buf.size() != seq_frames[f].size()) || (memcmp(seek_buf.data(), seq_frames[f].data(), seek_buf.size()) != 0))
							case_fail("%s video frame %u: random-access seek output differed from sequential transcode", vc.m_pName, f);
					}
				}
			}

			// 3) Non-ETC1S still KTX2 textures (UASTC LDR 4x4, XUASTC LDR, XUBC7; 2D & 2D array without KTXanimData):
			//    is_video() == false and m_iframe_flag == false on every layer (0 change vs master).
			struct still_case { const char* m_pName; basis_tex_format m_fmt; basist::basis_texture_type m_type; uint32_t m_layers; };
			static const still_case s_still_cases[] =
			{
				{ "uastc_2d",        basis_tex_format::cUASTC_LDR_4x4,   basist::cBASISTexType2D,      1 },
				{ "uastc_2d_array",  basis_tex_format::cUASTC_LDR_4x4,   basist::cBASISTexType2DArray, 3 },
				{ "xuastc_2d",       basis_tex_format::cXUASTC_LDR_4x4,  basist::cBASISTexType2D,      1 },
				{ "xuastc_2d_array", basis_tex_format::cXUASTC_LDR_4x4,  basist::cBASISTexType2DArray, 3 },
				{ "xubc7_2d",        basis_tex_format::cXUBC7,           basist::cBASISTexType2D,      1 },
				{ "xubc7_2d_array",  basis_tex_format::cXUBC7,           basist::cBASISTexType2DArray, 3 },
			};

			for (const still_case& sc : s_still_cases)
			{
				bytes ktx2;
				if (!encode_ktx2(sc.m_fmt, sc.m_type, sc.m_layers, false, false, ktx2))
				{
					case_fail("%s still encode failed", sc.m_pName);
					continue;
				}

				ktx2_transcoder kt;
				const uint64_t ch = bt_ktx2_open(capi_ptr(ktx2.data()), ktx2.size_u32());
				if ((!kt.init(ktx2.data(), ktx2.size_u32())) || (!kt.start_transcoding()) || (!ch) || (!bt_ktx2_start_transcoding(ch)))
				{
					case_fail("%s still open/start_transcoding failed", sc.m_pName);
					bt_ktx2_close(ch);
					continue;
				}

				if (kt.is_video() || bt_ktx2_is_video(ch))
					case_fail("%s still: is_video() returned true", sc.m_pName);

				for (uint32_t layer = 0; layer < sc.m_layers; layer++)
				{
					ktx2_image_level_info li;
					if (!kt.get_image_level_info(li, 0, layer, 0))
						case_fail("%s still layer %u: get_image_level_info failed", sc.m_pName, layer);
					else if (li.m_iframe_flag)
						case_fail("%s still layer %u: m_iframe_flag=true, expected false", sc.m_pName, layer);

					if (bt_ktx2_get_level_iframe_flag(ch, 0, layer, 0) != 0)
						case_fail("%s still layer %u: bt_ktx2_get_level_iframe_flag=true, expected false", sc.m_pName, layer);
				}
				bt_ktx2_close(ch);
			}

			case_end();
		}
	}

	// ---------------------------------------------------------------------------------------------------------------------------------------
	// 6. Misuse: each case makes ONE call that's caller misuse, id misuse/<input>/<rule>/<call>. It must return false (or 0), leave the output
	// buffer completely untouched, make its expected caller-error records (Debug; Release: none; see expect_misuse_records()), and leave the
	// object usable: a following valid transcode must still give the right output.
	// ---------------------------------------------------------------------------------------------------------------------------------------
	static const char* const g_src_transcoder = "basisu_transcoder.cpp";
	static const char* const g_src_dds = "basisu_dds_transcoder.inl";
	static const char* const g_src_capi = "basisu_wasm_transcoder_api.cpp";

	// The 4 inputs quick and --full run the misuse cases on (--extended: every input).
	static const char* const g_misuse_inputs[] = { "etc1s_mips_64x64.basis", "etc1s_mips_64x64.ktx2", "uastc_zstd_64x64.ktx2", "uastc_61x37_bc7.dds" };

	static bool misuse_input(const input& in)
	{
		for (const char* pName : g_misuse_inputs)
			if (in.m_name == pName)
				return true;
		return false;
	}

	// The caller-error records a misuse of api a's transcode call makes, checked by the first record's function (and file): normally one, in
	// the API's own entry point or the low-level transcode_image() it validates in. Except:
	// - .basis level_out_of_range: none (a quiet false). Which levels an image has depends on the file's slices, so basisu_transcoder treats
	//   a missing level as file data, not as a caller error.
	// - KNOWN CASCADES (reported library findings: one misuse call asserts more than once; harmless with a plain assert, which stops at the
	//   first). Each accepts 1..max records and any of the cascade's functions first, so a library cleaned up to assert once still passes:
	//   - a bogus target: basis_get_bytes_per_block_or_pixel() and/or basis_is_format_supported(), then the low-level transcode_image()
	//     (.basis ETC1S: 3, other .basis: up to 3 (--extended inputs), KTX2: 2);
	//   - short_padded_buffer: basis_validate_output_buffer_size(), then the low-level transcode_image() (.basis/KTX2: 2);
	//   - the C API's level/layer/face out of range: ktx2_transcoder::get_image_level_info(), then bt_ktx2_transcode_image_level() (2).
	// The 4 quick/--full misuse inputs keep exactly these expectations; the other inputs (--extended) also accept what their formats do: an
	// XUASTC/ASTC LDR source rejects an unsupported target in its low-level transcode_slice(), and an HDR (BC6H) DDS checks the buffer in
	// transcode_bc6h_image_level().
	static void expect_misuse_records(const input& in, api a, const char* pRule)
	{
		const bool capi = (a == api::cCAPI) || (a == api::cCAPIState), basis_or_ktx2 = (a != api::cDDS) && (a != api::cDDSCAPI) && (!capi);
		const bool bogus = !strncmp(pRule, "bogus_target", 12), out_of_range = (strstr(pRule, "_out_of_range") != nullptr);
		const bool wide = !misuse_input(in);
		const bool slice_target = (wide) && ((basis_tex_format_is_xuastc_ldr(in.m_fmt)) || (basis_tex_format_is_astc_ldr(in.m_fmt)));
		if ((a == api::cBasis) && (!strcmp(pRule, "level_out_of_range")))
			expect_caller_error(g_src_transcoder, "", 0, 0);
		else if (a == api::cDDSCAPI)
			// The DDS C API checks every caller error itself, before calling dds_transcoder: exactly one record, no cascade.
			expect_caller_error(g_src_capi, "bt_dds_transcode_image_level");
		else if ((basis_or_ktx2) && (bogus))
			expect_caller_error(g_src_transcoder, "basis_get_bytes_per_block_or_pixel|basis_is_format_supported|transcode_image", 1,
				((a == api::cBasis) && ((wide) || (in.m_fmt == basis_tex_format::cETC1S))) ? 3 : 2);
		else if ((capi) && (!strcmp(pRule, "pvrtc1_padded_pitch")))
			// basis_validate_output_buffer_size() (called by bt_ktx2_transcode_image_level()) records first, then the C API function.
			expect_caller_error("basisu_transcoder.cpp|basisu_wasm_transcoder_api.cpp", "basis_validate_output_buffer_size|bt_ktx2_transcode_image_level", 1, 2);
		else if ((basis_or_ktx2) && ((!strcmp(pRule, "short_padded_buffer")) || (!strcmp(pRule, "pvrtc1_padded_pitch"))))
			expect_caller_error(g_src_transcoder, "basis_validate_output_buffer_size|transcode_image", 1, 2);
		else if ((capi) && (out_of_range))
			expect_caller_error("basisu_transcoder.cpp|basisu_wasm_transcoder_api.cpp", "get_image_level_info|bt_ktx2_transcode_image_level", 1, 2);
		else if (capi)
			expect_caller_error(g_src_capi, "bt_ktx2_transcode_image_level");
		else if (a == api::cDDS)
			expect_caller_error(g_src_dds, ((wide) && (in.m_hdr)) ? "transcode_image_level|transcode_bc6h_image_level" : "transcode_image_level");
		else
			// The container checks its own arguments; the target and the buffer size are checked by the low-level transcoder.
			expect_caller_error(g_src_transcoder, (!strcmp(pRule, "too_small_buffer")) ? "transcode_image" :
				((!strcmp(pRule, "unsupported_target")) ? (slice_target ? "transcode_image|transcode_slice" : "transcode_image") : "transcode_image_level"));
	}

	static bool misuse_begin(const input& in, const char* pRule, const char* pCall)
	{
		return case_begin("misuse/%s/%s/%s", name(in), pRule, pCall);
	}

	// The target the misuse cases transcode to (and size their buffers for): RGBA32, or RGBA_HALF for HDR inputs (--extended has those).
	static transcoder_texture_format misuse_base(const input& in)
	{
		return in.m_hdr ? transcoder_texture_format::cTFRGBA_HALF : RGBA32;
	}

	// The object must still work: level 0 to the base target through api a must give ref.
	static void expect_usable(opened& o, api a, const bytes& ref)
	{
		const transcoder_texture_format base = misuse_base(o.m_in);
		bytes out;
		if ((!level0(o, base, out, a)) || (!same(out, ref)))
			case_fail("%s: a valid transcode after the misuse failed or gave different output", api_name(a));
	}

	static void expect_rejected(const char* pWhat, bool ok, const guarded& g)
	{
		if (ok)
			case_fail("%s returned true", pWhat);
		if (!g.untouched())
			case_fail("%s wrote to the output buffer", pWhat);
	}

	struct misuse_case
	{
		const char* m_name;
		xcode m_x;
		uint32_t m_units;
		bool m_null_output;
	};

	static void misuse_params(const input& in)
	{
		opened o(in);
		const transcoder_texture_format base = misuse_base(in);
		uint32_t w = 0, h = 0;
		if ((!o.ok()) || (!o.dims(0, 0, 0, w, h)))
			return;

		const uint32_t units = out_units(base, w, h);
		transcoder_texture_format unsupported = base;
		for (uint32_t f = 0; f < TOTAL_TF; f++)
			if (!o.supported((transcoder_texture_format)f))
				unsupported = (transcoder_texture_format)f;

		std::vector<misuse_case> cases;
		misuse_case c;
		c.m_units = units;
		c.m_null_output = false;
		c.m_name = "null_output"; c.m_null_output = true; cases.push_back(c); c.m_null_output = false;
		c.m_name = "too_small_buffer"; c.m_units = units - 1; cases.push_back(c); c.m_units = units;
		c.m_name = "level_out_of_range"; c.m_x.m_level = o.levels(); cases.push_back(c); c.m_x = xcode();
		c.m_name = "layer_out_of_range"; c.m_x.m_layer = o.layers(); cases.push_back(c); c.m_x = xcode();
		// .basis numbers its images layer * faces + face, so a face past the last one is the next layer's image if there is one.
		if ((in.m_kind != container::cBasis) || (o.layers() == 1))
		{
			c.m_name = "face_out_of_range"; c.m_x.m_face = o.faces(); cases.push_back(c); c.m_x = xcode();
		}
		c.m_name = "unsupported_target"; c.m_x.m_fmt = unsupported; cases.push_back(c); c.m_x = xcode();
		c.m_name = "bogus_target_total"; c.m_x.m_fmt = transcoder_texture_format::cTFTotalTextureFormats; cases.push_back(c); c.m_x = xcode();
		c.m_name = "bogus_target_255"; c.m_x.m_fmt = (transcoder_texture_format)255; cases.push_back(c); c.m_x = xcode();
		// A padded row pitch with a buffer of only the tight block count (< (block rows - 1) * pitch + blocks per row; with 1 block row it isn't).
		const uint32_t bx = (w + 3) / 4, by = (h + 3) / 4;
		if (by > 1)
		{
			c.m_name = "short_padded_buffer"; c.m_x.m_fmt = in.m_hdr ? transcoder_texture_format::cTFBC6H : transcoder_texture_format::cTFBC7_RGBA; c.m_x.m_pitch = bx + 3; c.m_units = bx * by;
			cases.push_back(c); c.m_x = xcode(); c.m_units = units;
		}
		// PVRTC1 at power of 2 dimensions with a padded row pitch: a caller error on every API (it's swizzled, so the pitch must be 0 or the blocks
		// per row). The buffer holds the padded layout, so only the pitch is wrong. (8x8+ only: the buffer is sized for the base target. DDS inputs have
		// their own case in the DDS misuse group.)
		const transcoder_texture_format pvrtc = o.supported(transcoder_texture_format::cTFPVRTC1_4_RGBA) ? transcoder_texture_format::cTFPVRTC1_4_RGBA : transcoder_texture_format::cTFPVRTC1_4_RGB;
		if ((in.m_kind != container::cDDS) && (!in.m_hdr) && (w >= 8) && (h >= 8) && (o.supported(pvrtc)) && (!npot_pvrtc1(o, pvrtc, w, h)))
		{
			c.m_name = "pvrtc1_padded_pitch"; c.m_x.m_fmt = pvrtc; c.m_x.m_pitch = bx + 1; c.m_units = basisu::maximum<uint32_t>(out_units(pvrtc, w, h), (bx + 1) * by);
			cases.push_back(c); c.m_x = xcode(); c.m_units = units;
		}
		// xcode() targets RGBA32: HDR inputs use RGBA_HALF (not for unsupported_target, whose target is the unsupported one).
		for (misuse_case& mc : cases)
			if ((mc.m_x.m_fmt == RGBA32) && (strcmp(mc.m_name, "unsupported_target")))
				mc.m_x.m_fmt = base;

		for (api a : o.apis())
		{
			bytes ref;
			level0(o, base, ref, a);
			for (const misuse_case& mc : cases)
			{
				if (!misuse_begin(in, mc.m_name, api_name(a)))
					continue;
				if ((!strcmp(mc.m_name, "unsupported_target")) && (unsupported == base))
					case_fail("found no unsupported target");
				// The buffer is the base target's size: >= every other target's size here, except for the 1x1 --extended inputs (one 4 or 8 byte
				// pixel vs a 16 byte block). A misuse call writes nothing, and the guard bytes catch any write anyway.
				guarded g;
				g.init((size_t)units * unit_bytes(base), 0xA5);
				const bool ok = o.transcode(a, mc.m_x, mc.m_null_output ? nullptr : g.data(), mc.m_units);
				expect_misuse_records(in, a, mc.m_name);
				expect_rejected(api_name(a), ok, g);
				expect_usable(o, a, ref);
				case_end();
			}
		}
	}

	// transcode_image_level() before start_transcoding(), then start and check the object works. (.basis: every format needs it; KTX2: ETC1S,
	// UASTC HDR 6x6i, XUASTC LDR and XUBC7 need it, so only ETC1S is checked.)
	static void misuse_before_start(const input& in)
	{
		opened o(in);
		const transcoder_texture_format base = misuse_base(in);
		uint32_t w = 0, h = 0;
		if ((!o.ok()) || (!o.dims(0, 0, 0, w, h)))
			return;
		const uint32_t units = out_units(base, w, h);
		const uint8_t* pData = in.m_data.data();
		const uint32_t size = in.m_data.size_u32();
		bytes ref;
		level0(o, base, ref, o.apis()[0]);
		guarded g, good;
		const bool ktx2_etc1s = (in.m_kind == container::cKTX2) && (in.m_fmt == basis_tex_format::cETC1S);

		if ((in.m_kind == container::cBasis) && (misuse_begin(in, "before_start_transcoding", "basis")))
		{
			basisu_transcoder t;
			g.init((size_t)units * unit_bytes(base), 0xA5);
			expect_rejected("basisu_transcoder", t.transcode_image_level(pData, size, 0, 0, g.data(), units, base), g);
			expect_caller_error(g_src_transcoder, "transcode_image_level");
			good.init((size_t)units * unit_bytes(base), 0xA5);
			if ((!t.start_transcoding(pData, size)) || (!t.transcode_image_level(pData, size, 0, 0, good.data(), units, base)) || (!same(good.payload(), ref)))
				case_fail("the transcoder doesn't work after start_transcoding()");
			case_end();
		}

		if ((ktx2_etc1s) && (misuse_begin(in, "before_start_transcoding", "ktx2")))
		{
			ktx2_transcoder t;
			g.init((size_t)units * unit_bytes(base), 0xA5);
			expect_rejected("ktx2_transcoder", (!t.init(pData, size)) || t.transcode_image_level(0, 0, 0, g.data(), units, base), g);
			expect_caller_error(g_src_transcoder, "transcode_image_level");
			good.init((size_t)units * unit_bytes(base), 0xA5);
			if ((!t.start_transcoding()) || (!t.transcode_image_level(0, 0, 0, good.data(), units, base)) || (!same(good.payload(), ref)))
				case_fail("the transcoder doesn't work after start_transcoding()");
			case_end();
		}

		if ((ktx2_etc1s) && (misuse_begin(in, "before_start_transcoding", "capi")))
		{
			const uint64_t h2 = bt_ktx2_open(capi_ptr(pData), size);
			g.init((size_t)units * unit_bytes(base), 0xA5);
			expect_rejected("bt_ktx2_transcode_image_level", (!h2) || bt_ktx2_transcode_image_level(h2, 0, 0, 0, capi_ptr(g.data()), units, (uint32_t)base, 0, 0, 0, -1, -1, 0), g);
			expect_caller_error(g_src_capi, "bt_ktx2_transcode_image_level");
			good.init((size_t)units * unit_bytes(base), 0xA5);
			if ((!bt_ktx2_start_transcoding(h2)) || (!bt_ktx2_transcode_image_level(h2, 0, 0, 0, capi_ptr(good.data()), units, (uint32_t)base, 0, 0, 0, -1, -1, 0)) ||
				(!same(good.payload(), ref)))
				case_fail("the handle doesn't work after bt_ktx2_start_transcoding()");
			bt_ktx2_close(h2);
			case_end();
		}
	}

	// C API bt_ktx2_get_level_transcoded_size_in_bytes() / _in_blocks_or_pixels(): for every level (layer 0, face 0) and every TF_* format they
	// equal basis_compute_transcoded_image_size_in_bytes() of the level's original dimensions, and that / the format's bytes per block or
	// pixel (out_units(), the buffer size the transcode tests pass). Misuse: a null handle, an out of range level and a bogus format return 0.
	static void capi_level_sizes(const input& in)
	{
		opened o(in);
		if (!o.ok())
			return;

		static const char* s_calls[2] = { "bt_ktx2_get_level_transcoded_size_in_bytes", "bt_ktx2_get_level_transcoded_size_in_blocks_or_pixels" };
		auto call = [&](uint32_t c, uint64_t handle, uint32_t level, uint32_t fmt) {
			return c ? bt_ktx2_get_level_transcoded_size_in_blocks_or_pixels(handle, level, 0, 0, fmt) : bt_ktx2_get_level_transcoded_size_in_bytes(handle, level, 0, 0, fmt);
		};

		const uint32_t levels = bt_ktx2_get_levels(o.m_capi);
		if (case_begin("capi/level_size/%s", name(in)))
		{
			for (uint32_t level = 0; (level < levels) && (!case_failed()); level++)
			{
				const uint32_t w = bt_ktx2_get_level_orig_width(o.m_capi, level, 0, 0), h = bt_ktx2_get_level_orig_height(o.m_capi, level, 0, 0);
				for (uint32_t f = 0; f < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats; f++)
				{
					const transcoder_texture_format fmt = (transcoder_texture_format)f;
					const uint32_t ref_bytes = basis_compute_transcoded_image_size_in_bytes(fmt, w, h);
					const uint32_t got_bytes = call(0, o.m_capi, level, f), got_units = call(1, o.m_capi, level, f);
					if ((got_bytes != ref_bytes) || (got_units != (ref_bytes ? out_units(fmt, w, h) : 0)))
					{
						case_fail("level %u (%ux%u) %s: got %u bytes / %u units, expected %u bytes / %u units", level, w, h, fmt_name(fmt),
							got_bytes, got_units, ref_bytes, ref_bytes ? out_units(fmt, w, h) : 0);
						break;
					}
				}
			}
			case_end();
		}

		// Misuse: each rule's first caller-error record is in the function that validates it.
		static const char* s_rules[3] = { "null_handle", "level_out_of_range", "bogus_target" };
		for (uint32_t r = 0; r < 3; r++)
		{
			for (uint32_t c = 0; c < 2; c++)
			{
				if (!misuse_begin(in, s_rules[r], s_calls[c]))
					continue;
				const uint32_t got = call(c, r ? o.m_capi : 0, (r == 1) ? levels : 0, (r == 2) ? (uint32_t)transcoder_texture_format::cTFTotalTextureFormats : (uint32_t)transcoder_texture_format::cTFRGBA32);
				if (got)
					case_fail("%s returned %u, expected 0", s_calls[c], got);
				if (r == 0)
					expect_caller_error(g_src_capi, "get_ktx2_handle");
				else if (r == 1)
					expect_caller_error(g_src_transcoder, "get_image_level_info");
				else
					expect_caller_error(g_src_capi, "bt_basis_compute_transcoded_image_size_in_bytes");
				case_end();
			}
		}
	}

	// C API bt_ktx2_get_level_num_stripes() misuse: a null handle and out of range level/layer/face indices return 0 with one record (the handle
	// check, or ktx2_transcoder::get_image_level_info() for the indices). The quiet group checks its valid results.
	static void misuse_capi_num_stripes(const input& in)
	{
		opened o(in);
		if (!o.ok())
			return;
		// The valid image's stripe count, from the C++ transcoder (no C API call outside a misuse case): level 0 may be striped (e.g. the threading
		// inputs encoded with forced stripes), so the post-misuse check compares against it, not against 1.
		const uint32_t valid_stripes = o.m_ktx2.get_image_level_num_stripes(0, 0, 0);
		struct idx_case { const char* m_name; uint64_t m_handle; uint32_t m_level, m_layer, m_face; };
		const idx_case cases[] = { { "null_handle", 0, 0, 0, 0 }, { "level_out_of_range", o.m_capi, o.levels(), 0, 0 },
			{ "layer_out_of_range", o.m_capi, 0, o.layers(), 0 }, { "face_out_of_range", o.m_capi, 0, 0, o.faces() } };
		for (const idx_case& ic : cases)
		{
			if (!misuse_begin(in, ic.m_name, "bt_ktx2_get_level_num_stripes"))
				continue;
			const uint32_t got = bt_ktx2_get_level_num_stripes(ic.m_handle, ic.m_level, ic.m_layer, ic.m_face);
			if (got)
				case_fail("bt_ktx2_get_level_num_stripes returned %u, expected 0", got);
			if (ic.m_handle)
				expect_caller_error(g_src_transcoder, "get_image_level_info");
			else
				expect_caller_error(g_src_capi, "get_ktx2_handle");
			const uint32_t after = bt_ktx2_get_level_num_stripes(o.m_capi, 0, 0, 0);
			if ((!valid_stripes) || (after != valid_stripes))
				case_fail("bt_ktx2_get_level_num_stripes() of a valid image is %u after the misuse, expected %u", after, valid_stripes);
			case_end();
		}
	}

	// bt_ktx2_get_level_num_stripes() on an XUASTC LDR or XUBC7 file before bt_ktx2_start_transcoding(): 0 and one record; 1 or more after it.
	static void misuse_capi_num_stripes_before_start(const input& in)
	{
		if (!misuse_begin(in, "before_start_transcoding", "bt_ktx2_get_level_num_stripes"))
			return;
		const uint64_t h = bt_ktx2_open(capi_ptr(in.m_data.data()), in.m_data.size_u32());
		if (!h)
			case_fail("bt_ktx2_open() failed");
		else
		{
			const uint32_t got = bt_ktx2_get_level_num_stripes(h, 0, 0, 0);
			if (got)
				case_fail("bt_ktx2_get_level_num_stripes returned %u before bt_ktx2_start_transcoding(), expected 0", got);
			expect_caller_error(g_src_capi, "bt_ktx2_get_level_num_stripes");
			if ((!bt_ktx2_start_transcoding(h)) || (!bt_ktx2_get_level_num_stripes(h, 0, 0, 0)))
				case_fail("bt_ktx2_get_level_num_stripes() returned 0 after bt_ktx2_start_transcoding()");
			bt_ktx2_close(h);
		}
		case_end();
	}

	// C API: null and invalid handles, a state handle passed as a file handle, and out of range key/value indices, one call per case.
	// --quick: the transcode call per bad handle and the first out of range index only.
	static void misuse_capi(const input& in)
	{
		opened o(in);
		const transcoder_texture_format base = misuse_base(in);
		uint32_t w = 0, h = 0;
		if ((!o.ok()) || (!o.dims(0, 0, 0, w, h)))
			return;
		const uint32_t units = out_units(base, w, h);
		bytes ref;
		level0(o, base, ref, api::cCAPI);

		uint64_t junk[64] = {}; // not a handle: its magic number is 0
		const uint64_t bad_handles[3] = { 0, capi_ptr(junk), o.m_capi_state };
		const char* bad_names[3] = { "null_handle", "invalid_handle", "state_as_file_handle" };
		static const char* s_calls[] = { "bt_ktx2_transcode_image_level", "bt_ktx2_get_width", "bt_ktx2_get_levels", "bt_ktx2_start_transcoding", "bt_ktx2_get_total_key_values" };
		for (uint32_t i = 0; i < 3; i++)
		{
			for (uint32_t c = 0; c < (g_opts.full() ? 5u : 1u); c++)
			{
				if (!misuse_begin(in, bad_names[i], s_calls[c]))
					continue;
				const uint64_t bh = bad_handles[i];
				if (!c)
				{
					guarded g;
					g.init((size_t)units * unit_bytes(base), 0xA5);
					expect_rejected(s_calls[c], bt_ktx2_transcode_image_level(bh, 0, 0, 0, capi_ptr(g.data()), units, (uint32_t)base, 0, 0, 0, -1, -1, 0) != 0, g);
				}
				else if (((c == 1) && (bt_ktx2_get_width(bh))) || ((c == 2) && (bt_ktx2_get_levels(bh))) || ((c == 3) && (bt_ktx2_start_transcoding(bh))) ||
					((c == 4) && (bt_ktx2_get_total_key_values(bh))))
					case_fail("%s on a bad handle returned nonzero", s_calls[c]);
				expect_caller_error(g_src_capi, c ? "get_ktx2_handle" : "bt_ktx2_transcode_image_level");
				expect_usable(o, api::cCAPI, ref);
				case_end();
			}
		}

		if (misuse_begin(in, "invalid_state_handle", "bt_ktx2_transcode_image_level"))
		{
			guarded g;
			g.init((size_t)units * unit_bytes(base), 0xA5);
			expect_rejected("bt_ktx2_transcode_image_level", bt_ktx2_transcode_image_level(o.m_capi, 0, 0, 0, capi_ptr(g.data()), units, (uint32_t)base, 0, 0, 0, -1, -1, capi_ptr(junk)) != 0, g);
			expect_caller_error(g_src_capi, "bt_ktx2_transcode_image_level");
			expect_usable(o, api::cCAPIState, ref);
			case_end();
		}

		static const char* s_kv_calls[] = { "bt_ktx2_get_key_name_size", "bt_ktx2_get_key_value_size", "bt_ktx2_get_key_name", "bt_ktx2_get_key_value" };
		const uint32_t n = bt_ktx2_get_total_key_values(o.m_capi);
		const uint32_t indices[3] = { n, n + 1, 0xFFFFFFFFu };
		const char* index_names[3] = { "n", "n_plus_1", "max" };
		for (uint32_t i = 0; i < (g_opts.full() ? 3u : 1u); i++)
		{
			for (uint32_t c = 0; c < 4; c++)
			{
				const std::string call = std::string(s_kv_calls[c]) + "_" + index_names[i];
				if (!misuse_begin(in, "key_value_index_out_of_range", call.c_str()))
					continue;
				guarded g;
				g.init(256, 0xA5);
				const uint32_t index = indices[i];
				if (((c == 0) && (bt_ktx2_get_key_name_size(o.m_capi, index))) || ((c == 1) && (bt_ktx2_get_key_value_size(o.m_capi, index))))
					case_fail("%s(%u) returned nonzero", s_kv_calls[c], index);
				if (c == 2)
					expect_rejected(s_kv_calls[c], bt_ktx2_get_key_name(o.m_capi, index, capi_ptr(g.data()), 256) != 0, g);
				if (c == 3)
					expect_rejected(s_kv_calls[c], bt_ktx2_get_key_value(o.m_capi, index, capi_ptr(g.data()), 256) != 0, g);
				expect_caller_error(g_src_capi, "get_ktx2_key_value");
				// Still usable: the last valid entry can be read.
				if ((!n) || (!bt_ktx2_get_key_name_size(o.m_capi, n - 1)) || (!bt_ktx2_get_key_name(o.m_capi, n - 1, capi_ptr(g.data()), 256)))
					case_fail("reading a valid key/value entry failed");
				expect_usable(o, api::cCAPI, ref);
				case_end();
			}
		}
	}

	// The DDS C API (bt_dds_*): the level queries vs dds_transcoder, the sizes vs basis_compute_transcoded_image_size_in_bytes(), and misuse: bad
	// handles (null, junk, a KTX2 file handle), out of range indices, a bogus target, channel > 3, a padded PVRTC1 pitch and closing a bad handle,
	// each ONE caller-error record in the bt_dds_* function (or its handle/level helper). PVRTC1 at non-power of 2 sizes: a quiet false. A clipped
	// uncompressed output (pitch/rows below the image) is valid.
	static void misuse_dds_capi(const input& in)
	{
		opened o(in);
		uint32_t w = 0, h = 0;
		if ((!o.ok()) || (!o.m_dds_capi) || (!o.dims(0, 0, 0, w, h)))
			return;
		const uint64_t dh = o.m_dds_capi;
		const transcoder_texture_format base = misuse_base(in);
		const uint32_t units = out_units(base, w, h);
		bytes ref;
		level0(o, base, ref, api::cDDSCAPI);

		if (case_begin("capi/dds_level_info/%s", name(in)))
		{
			for (uint32_t level = 0; level < o.levels(); level++)
				for (uint32_t layer = 0; layer < o.layers(); layer++)
					for (uint32_t face = 0; face < o.faces(); face++)
					{
						uint32_t lw = 0, lh = 0;
						o.dims(level, layer, face, lw, lh);
						if ((bt_dds_get_level_orig_width(dh, level, layer, face) != lw) || (bt_dds_get_level_orig_height(dh, level, layer, face) != lh))
							case_fail("level %u layer %u face %u: the C API's dimensions differ", level, layer, face);
						for (uint32_t f = 0; (f < TOTAL_TF) && (!case_failed()); f++)
						{
							const transcoder_texture_format fmt = (transcoder_texture_format)f;
							const uint32_t ref_bytes = basis_compute_transcoded_image_size_in_bytes(fmt, lw, lh);
							const uint32_t got_bytes = bt_dds_get_level_transcoded_size_in_bytes(dh, level, layer, face, f);
							const uint32_t got_units = bt_dds_get_level_transcoded_size_in_blocks_or_pixels(dh, level, layer, face, f);
							if ((got_bytes != ref_bytes) || (got_units != (ref_bytes ? out_units(fmt, lw, lh) : 0)))
								case_fail("level %u %s: got %u bytes / %u units, expected %u bytes", level, fmt_name(fmt), got_bytes, got_units, ref_bytes);
						}
					}
			case_end();
		}

		uint64_t junk[64] = {}; // not a handle: its magic number is 0
		const input* pKtx2 = find_input("etc1s_mips_64x64.ktx2");
		const uint64_t ktx2_handle = pKtx2 ? bt_ktx2_open(capi_ptr(pKtx2->m_data.data()), pKtx2->m_data.size_u32()) : 0;
		const uint64_t bad_handles[3] = { 0, capi_ptr(junk), ktx2_handle ? ktx2_handle : capi_ptr(junk) };
		const char* bad_names[3] = { "null_handle", "invalid_handle", "ktx2_handle_as_dds_handle" };
		static const char* s_calls[] = { "bt_dds_transcode_image_level", "bt_dds_get_width", "bt_dds_get_levels", "bt_dds_get_format", "bt_dds_has_alpha",
			"bt_dds_get_level_orig_width", "bt_dds_get_level_transcoded_size_in_bytes" };
		const uint32_t num_calls = (uint32_t)(sizeof(s_calls) / sizeof(s_calls[0]));
		for (uint32_t i = 0; i < 3; i++)
		{
			for (uint32_t c = 0; c < (g_opts.full() ? num_calls : 2u); c++)
			{
				if (!misuse_begin(in, bad_names[i], s_calls[c]))
					continue;
				const uint64_t bh = bad_handles[i];
				bool nonzero = false;
				if (!c)
				{
					guarded g;
					g.init((size_t)units * unit_bytes(base), 0xA5);
					expect_rejected(s_calls[c], bt_dds_transcode_image_level(bh, 0, 0, 0, capi_ptr(g.data()), units, (uint32_t)base, 0, 0, 0, -1, -1) != 0, g);
				}
				else if (c == 1) nonzero = bt_dds_get_width(bh) != 0;
				else if (c == 2) nonzero = bt_dds_get_levels(bh) != 0;
				else if (c == 3) nonzero = bt_dds_get_format(bh) != 0;
				else if (c == 4) nonzero = bt_dds_has_alpha(bh) != 0;
				else if (c == 5) nonzero = bt_dds_get_level_orig_width(bh, 0, 0, 0) != 0;
				else nonzero = bt_dds_get_level_transcoded_size_in_bytes(bh, 0, 0, 0, (uint32_t)base) != 0;
				if (nonzero)
					case_fail("%s on a bad handle returned nonzero", s_calls[c]);
				expect_caller_error(g_src_capi, c ? "get_dds_handle" : "bt_dds_transcode_image_level");
				expect_usable(o, api::cDDSCAPI, ref);
				case_end();
			}
		}
		bt_ktx2_close(ktx2_handle);

		// Out of range indices and a bogus target in the level queries: one record, in the level helper (indices) or the size function (target).
		struct idx_case { const char* m_name; uint32_t m_level, m_layer, m_face, m_fmt; };
		const idx_case idx_cases[] = { { "level_out_of_range", o.levels(), 0, 0, (uint32_t)base }, { "layer_out_of_range", 0, o.layers(), 0, (uint32_t)base },
			{ "face_out_of_range", 0, 0, o.faces(), (uint32_t)base }, { "bogus_target", 0, 0, 0, TOTAL_TF } };
		static const char* s_level_calls[4] = { "bt_dds_get_level_orig_width", "bt_dds_get_level_orig_height", "bt_dds_get_level_transcoded_size_in_bytes",
			"bt_dds_get_level_transcoded_size_in_blocks_or_pixels" };
		for (const idx_case& ic : idx_cases)
		{
			const bool bogus = !strcmp(ic.m_name, "bogus_target");
			for (uint32_t c = bogus ? 2u : 0u; c < 4; c++)
			{
				if (!misuse_begin(in, ic.m_name, s_level_calls[c]))
					continue;
				uint32_t got = 0;
				if (c == 0) got = bt_dds_get_level_orig_width(dh, ic.m_level, ic.m_layer, ic.m_face);
				else if (c == 1) got = bt_dds_get_level_orig_height(dh, ic.m_level, ic.m_layer, ic.m_face);
				else if (c == 2) got = bt_dds_get_level_transcoded_size_in_bytes(dh, ic.m_level, ic.m_layer, ic.m_face, ic.m_fmt);
				else got = bt_dds_get_level_transcoded_size_in_blocks_or_pixels(dh, ic.m_level, ic.m_layer, ic.m_face, ic.m_fmt);
				if (got)
					case_fail("%s returned %u, expected 0", s_level_calls[c], got);
				expect_caller_error(g_src_capi, bogus ? "dds_level_transcoded_size_in_bytes" : "get_dds_level_info");
				expect_usable(o, api::cDDSCAPI, ref);
				case_end();
			}
		}

		// channel0 / channel1 > 3 for BC4 / BC5 (LDR inputs).
		for (transcoder_texture_format fmt : { transcoder_texture_format::cTFBC4_R, transcoder_texture_format::cTFBC5_RG })
		{
			const bool bc4 = (fmt == transcoder_texture_format::cTFBC4_R);
			if ((!o.supported(fmt)) || (!misuse_begin(in, bc4 ? "channel0_4" : "channel1_4", fmt_name(fmt))))
				continue;
			const uint32_t n = out_units(fmt, w, h);
			guarded g;
			g.init((size_t)n * unit_bytes(fmt), 0xA5);
			expect_rejected("bt_dds_transcode_image_level", bt_dds_transcode_image_level(dh, 0, 0, 0, capi_ptr(g.data()), n, (uint32_t)fmt, 0, 0, 0, bc4 ? 4 : 0, bc4 ? -1 : 4) != 0, g);
			expect_caller_error(g_src_capi, "bt_dds_transcode_image_level");
			expect_usable(o, api::cDDSCAPI, ref);
			case_end();
		}

		// PVRTC1: at non-power of 2 dimensions a quiet false (no record, nothing written); at power of 2 dimensions a padded row pitch is a caller error.
		const transcoder_texture_format pvrtc = transcoder_texture_format::cTFPVRTC1_4_RGBA;
		const bool pot = basisu::is_pow2(w) && basisu::is_pow2(h);
		if ((!in.m_hdr) && (misuse_begin(in, pot ? "pvrtc1_padded_pitch" : "pvrtc1_npot", "bt_dds_transcode_image_level")))
		{
			const uint32_t bx = (w + 3) / 4, by = (h + 3) / 4;
			const uint32_t n = basisu::maximum<uint32_t>(out_units(pvrtc, w, h), (bx + 1) * by);
			guarded g;
			g.init((size_t)n * unit_bytes(pvrtc), 0xA5);
			expect_rejected("bt_dds_transcode_image_level", bt_dds_transcode_image_level(dh, 0, 0, 0, capi_ptr(g.data()), n, (uint32_t)pvrtc, 0, pot ? bx + 1 : 0, 0, -1, -1) != 0, g);
			if (pot)
				expect_caller_error(g_src_capi, "bt_dds_transcode_image_level");
			else
				expect_caller_error(g_src_capi, "", 0, 0);
			expect_usable(o, api::cDDSCAPI, ref);
			case_end();
		}

		// Uncompressed targets clip: a pitch and rows smaller than the image are valid (the full output's top-left texels).
		if ((w > 1) && (h > 1) && (case_begin("capi/dds_clipped_output/%s", name(in))))
		{
			const uint32_t cw = w - 1, ch = h - 1;
			const size_t ub = unit_bytes(base);
			guarded g;
			g.init((size_t)cw * ch * ub, 0xA5);
			if (!bt_dds_transcode_image_level(dh, 0, 0, 0, capi_ptr(g.data()), cw * ch, (uint32_t)base, 0, cw, ch, -1, -1))
				case_fail("a clipped transcode failed");
			else if (!g.guard_ok())
				case_fail("a clipped transcode wrote past the end of its buffer");
			else if (ref.size() >= (size_t)w * h * ub)
			{
				const bytes out = g.payload();
				for (uint32_t y = 0; y < ch; y++)
					if (memcmp(&out[(size_t)y * cw * ub], &ref[(size_t)y * w * ub], (size_t)cw * ub))
					{
						case_fail("clipped row %u differs from the full output", y);
						break;
					}
			}
			case_end();
		}

		// Closing a bad (non-null) handle: one record, nothing freed. (0 is ignored: no record.)
		if (misuse_begin(in, "invalid_handle", "bt_dds_close"))
		{
			bt_dds_close(capi_ptr(junk));
			expect_caller_error(g_src_capi, "bt_dds_close");
			bt_dds_close(0);
			expect_usable(o, api::cDDSCAPI, ref);
			case_end();
		}
	}

	// 32-bit builds: basis_compressor rejects sources above BASISU_32BIT_MAX_SOURCE_TEXELS (the higher limit for ETC1S/UASTC LDR 4x4/UASTC HDR
	// 4x4/XUBC7 and for process_source_images()) up front, in read_source_images(), before any encoding (so the rejections are fast). The cap
	// counts every image's level 0 after any resampling/padding. 64-bit builds have no such cap, and these cases aren't registered there (so
	// the 64-bit case counts are unchanged).
	static void misuse_32bit_texel_cap()
	{
		if constexpr (sizeof(void*) == sizeof(uint32_t))
		{
			enum class run { cProcess, cPrepareOnly };
			struct cap_case
			{
				const char* m_pName; basis_tex_format m_fmt; uint32_t m_w, m_h;
				uint32_t m_num_images;						// each m_w x m_h
				uint32_t m_resample_w, m_resample_h;		// 0: no resampling
				bool m_div4_pad;							// m_ensure_div4_mode cReplicate
				run m_run;
				bool m_expect_ok;
				float m_resample_factor = 0.0f;				// 0: none
				bool m_div4_resize = false;					// m_ensure_div4_mode cResize
				bool m_chain = false;						// a supplied mipmap level 1 per image (never resized or padded)
				bool m_hdr_images = false;					// HDR source images whatever m_fmt is (init() then switches to HDR)
				bool m_hdr_mode_6x6 = false;				// m_hdr_mode = cASTC_HDR_6X6 after m_fmt, m_hdr left as m_fmt set it
				bool m_div4_point = false;					// m_ensure_div4_mode cPointResample
			};
			const cap_case cases[] =
			{
				{ "xuastc6x6", basis_tex_format::cXUASTC_LDR_6x6, 2049, 2048, 1, 0, 0, false, run::cProcess, false },	// 4,196,352 > 4M
				{ "astc4x4", basis_tex_format::cASTC_LDR_4x4, 2049, 2048, 1, 0, 0, false, run::cProcess, false },
				{ "astchdr6x6", basis_tex_format::cASTC_HDR_6x6, 2049, 2048, 1, 0, 0, false, run::cProcess, false },	// HDR source images
				{ "two_images", basis_tex_format::cXUASTC_LDR_6x6, 2048, 1025, 2, 0, 0, false, run::cProcess, false },	// 2 x 2,099,200: the total counts
				{ "etc1s", basis_tex_format::cETC1S, 4097, 3072, 1, 0, 0, false, run::cProcess, false },			// 12,585,984 > 12M (the higher limit)
				{ "uastc4x4_8m", basis_tex_format::cUASTC_LDR_4x4, 4096, 2048, 1, 0, 0, false, run::cProcess, true },	// 8,388,608: under the higher limit
				{ "uastc4x4_over", basis_tex_format::cUASTC_LDR_4x4, 4097, 3072, 1, 0, 0, false, run::cProcess, false },
				{ "xubc7_8m", basis_tex_format::cXUBC7, 4096, 2048, 1, 0, 0, false, run::cProcess, true },
				{ "xubc7_over", basis_tex_format::cXUBC7, 4097, 3072, 1, 0, 0, false, run::cProcess, false },
				{ "resample_up", basis_tex_format::cXUASTC_LDR_6x6, 1000, 1000, 1, 2049, 2048, false, run::cProcess, false },	// counted after resampling
				{ "resample_down", basis_tex_format::cXUASTC_LDR_6x6, 2049, 2048, 1, 1000, 1000, false, run::cProcess, true },	// over before, 1M after: encodes
				{ "div4_padded", basis_tex_format::cXUASTC_LDR_6x6, 2049, 2045, 1, 0, 0, true, run::cProcess, false },	// 4,190,205 -> padded 2052x2048 = 4,202,496
				{ "prepare_only", basis_tex_format::cXUASTC_LDR_6x6, 2049, 2048, 1, 0, 0, false, run::cPrepareOnly, true },	// prepare only: the higher limit
				{ "prepare_only_over", basis_tex_format::cXUASTC_LDR_6x6, 4097, 3072, 1, 0, 0, false, run::cPrepareOnly, false },
				{ "at_cap_xuastc6x6", basis_tex_format::cXUASTC_LDR_6x6, 2048, 2048, 1, 0, 0, false, run::cProcess, true },	// exactly 4M: encodes
				// The cap is checked BEFORE the resample/pad allocations and the per-image copies (each image's final size is estimated up
				// front), so these fail fast with the cap error. Before that, the HDR ones aborted: a 16384x8192 vec4F temp (2 GB) is over
				// basisu::vector's 32-bit size limit (container_abort()), and the LDR one allocated and filtered 1 GB first.
				{ "early_resample_huge_ldr", basis_tex_format::cXUASTC_LDR_6x6, 64, 64, 1, 16384, 16384, false, run::cProcess, false },
				{ "early_resample_huge_hdr", basis_tex_format::cASTC_HDR_6x6, 64, 64, 1, 16384, 8192, false, run::cProcess, false },
				{ "early_resample_huge_hdr_prepare", basis_tex_format::cASTC_HDR_6x6, 64, 64, 1, 16384, 8192, false, run::cPrepareOnly, false },
				{ "early_resample_factor_huge_hdr", basis_tex_format::cASTC_HDR_6x6, 164, 82, 1, 0, 0, false, run::cProcess, false, 100.0f },	// -> 16384x8192 (clamped)
				{ "early_resample_factor_huge_ldr", basis_tex_format::cUASTC_LDR_4x4, 164, 164, 1, 0, 0, false, run::cProcess, false, 100.0f },	// -> 16384x16384
				{ "early_many_images_ldr", basis_tex_format::cXUASTC_LDR_6x6, 64, 64, 1025, 0, 0, false, run::cProcess, false },	// 1025 x 4096 = 4,198,400
				{ "early_many_images_hdr", basis_tex_format::cASTC_HDR_6x6, 64, 64, 1025, 0, 0, false, run::cProcess, false },
				{ "early_div4_resize_resample", basis_tex_format::cXUASTC_LDR_6x6, 100, 100, 1, 2049, 2045, false, run::cProcess, false, 0.0f, true },	// -> 2052x2048
				{ "early_div4_resize", basis_tex_format::cXUASTC_LDR_6x6, 2049, 2045, 1, 0, 0, false, run::cProcess, false, 0.0f, true },	// -> 2052x2048
				{ "early_div4_resize_hdr", basis_tex_format::cASTC_HDR_6x6, 2049, 2045, 1, 0, 0, false, run::cProcess, false, 0.0f, true },
				{ "early_div4_pad_hdr", basis_tex_format::cASTC_HDR_6x6, 2049, 2045, 1, 0, 0, true, run::cProcess, false },
				{ "early_div4_point", basis_tex_format::cXUASTC_LDR_6x6, 2049, 2045, 1, 0, 0, false, run::cProcess, false, 0.0f, false, false, false, false, true },
				{ "early_div4_point_hdr", basis_tex_format::cASTC_HDR_6x6, 2049, 2045, 1, 0, 0, false, run::cProcess, false, 0.0f, false, false, false, false, true },
				// Supplied mipmap levels: never padded, so the estimate must not count padding: 4,194,303 texels encode.
				{ "early_div4_pad_chain", basis_tex_format::cXUASTC_LDR_6x6, 2049, 2047, 1, 0, 0, true, run::cProcess, true, 0.0f, false, true },
				// HDR images with an LDR format selected: init() switches to HDR (m_hdr_mode), and the pre-init check must resolve the same
				// format: XUASTC LDR selected -> UASTC HDR 4x4 (the 12M limit), so 8M encodes; ETC1S selected with m_hdr_mode 6x6 -> ASTC HDR 6x6
				// (the 4M limit), so 4.2M is rejected.
				{ "hdr_images_xuastc_ldr_selected_8m", basis_tex_format::cXUASTC_LDR_6x6, 4096, 2048, 1, 0, 0, false, run::cProcess, true, 0.0f, false, false, true },
				{ "hdr_images_etc1s_selected_6x6_mode_over", basis_tex_format::cETC1S, 2049, 2048, 1, 0, 0, false, run::cProcess, false, 0.0f, false, false, true, true },
			};
			for (const cap_case& c : cases)
			{
				if (!case_begin("misuse/encoder/32bit_texel_cap/%s", c.m_pName))
					continue;
				basisu::basis_compressor_params params;
				params.set_format_mode_and_quality_effort(c.m_fmt, (c.m_fmt == basis_tex_format::cETC1S) ? 75 : -1, c.m_expect_ok ? 0 : 2);
				params.m_status_output = false;
				params.m_create_ktx2_file = true;
				params.m_multithreading = false;
				basisu::job_pool jpool(1);	// init() requires a job pool
				params.m_pJob_pool = &jpool;
				if (c.m_resample_w)
				{
					params.m_resample_width = c.m_resample_w;
					params.m_resample_height = c.m_resample_h;
				}
				if (c.m_resample_factor > 0.0f)
					params.m_resample_factor = c.m_resample_factor;
				if (c.m_div4_pad)
					params.m_ensure_div4_mode = basisu::ensure_div4_mode::cReplicate;
				if (c.m_div4_resize)
					params.m_ensure_div4_mode = basisu::ensure_div4_mode::cResize;
				if (c.m_div4_point)
					params.m_ensure_div4_mode = basisu::ensure_div4_mode::cPointResample;
				if (c.m_hdr_mode_6x6)
					params.m_hdr_mode = basisu::hdr_modes::cASTC_HDR_6X6;
				const bool hdr = (c.m_fmt == basis_tex_format::cASTC_HDR_6x6) || c.m_hdr_images;
				const uint32_t mip_w = basisu::maximum<uint32_t>(1, c.m_w >> 1), mip_h = basisu::maximum<uint32_t>(1, c.m_h >> 1);
				for (uint32_t i = 0; i < c.m_num_images; i++)
				{
					if (hdr)
					{
						basisu::imagef img(c.m_w, c.m_h);
						img.set_all(basisu::vec4F(0.25f, 0.5f, 1.5f, 1.0f));
						params.m_source_images_hdr.push_back(img);
						if (c.m_chain)
						{
							params.m_source_mipmap_images_hdr.enlarge(1)->push_back(basisu::imagef(mip_w, mip_h));
							params.m_source_mipmap_images_hdr.back().back().set_all(basisu::vec4F(0.25f, 0.5f, 1.5f, 1.0f));
						}
					}
					else
					{
						basisu::image img(c.m_w, c.m_h);
						img.set_all(basisu::color_rgba(64, 128, 192, 255));
						params.m_source_images.push_back(img);
						if (c.m_chain)
						{
							params.m_source_mipmap_images.enlarge(1)->push_back(basisu::image(mip_w, mip_h));
							params.m_source_mipmap_images.back().back().set_all(basisu::color_rgba(64, 128, 192, 255));
						}
					}
				}
				// The public pre-init check (the Emscripten wrapper's) must agree with process()'s.
				const bool precheck_ok = basisu::check_32bit_source_texel_cap(params, c.m_run == run::cPrepareOnly);
				basisu::basis_compressor comp;
				if (precheck_ok != c.m_expect_ok)
					case_fail("%u x %ux%u %s: check_32bit_source_texel_cap() returned %i, expected %i", c.m_num_images, c.m_w, c.m_h, c.m_pName, (int)precheck_ok, (int)c.m_expect_ok);
				else if (!comp.init(params))
					case_fail("init() failed");
				else
				{
					const basisu::basis_compressor::error_code ec = (c.m_run == run::cPrepareOnly) ? comp.process_source_images() : comp.process();
					if (c.m_expect_ok)
					{
						if (ec != basisu::basis_compressor::cECSuccess)
							case_fail("%u x %ux%u %s: returned %i, expected success (within the 32-bit texel cap)", c.m_num_images, c.m_w, c.m_h, c.m_pName, (int)ec);
						else if ((c.m_run == run::cProcess) && (!comp.get_output_ktx2_file().size()))
							case_fail("%u x %ux%u %s: success but no KTX2 output", c.m_num_images, c.m_w, c.m_h, c.m_pName);
					}
					else
					{
						if (ec != basisu::basis_compressor::cECFailedReadingSourceImages)
							case_fail("%u x %ux%u %s: returned %i, expected cECFailedReadingSourceImages (the 32-bit texel cap)", c.m_num_images, c.m_w, c.m_h, c.m_pName, (int)ec);
						else if (comp.get_output_ktx2_file().size())
							case_fail("%u x %ux%u %s: rejected, but KTX2 output was produced", c.m_num_images, c.m_w, c.m_h, c.m_pName);
					}
				}
				case_end();
			}
		}
	}

	static void misuse_uninit_bc_astc_guards()
	{
		if (!case_begin("misuse/uninit_bc_astc_guards"))
			return;

		// Build a minimal valid 4x4 BC7 DDS + KTX2 while the transcoder is initialized.
		basisu::packed_texture tex;
		tex.m_format = basisu::cDDSFmtBC7;
		tex.m_width = 4;
		tex.m_height = 4;
		tex.m_levels = 1;
		tex.m_layers = 1;
		tex.m_faces = 1;
		tex.m_hdr = false;
		tex.m_srgb = false;
		tex.m_subresources.resize(1);
		tex.m_subresources[0].assign(16, 0);
		tex.m_subresources[0][0] = 0x40; // valid BC7 mode 6 block

		bytes dds_data, ktx2_data;
		basisu::ktx2_write_params kp;
		kp.m_writer = "basisu_api_test";
		kp.m_zstd = false;
		std::string err;
		dds_transcoder d;
		ktx2_transcoder k;
		if (!basisu::write_dds_from_packed(dds_data, tex, err) ||
			!basisu::write_ktx2_from_packed(ktx2_data, tex, kp, err) ||
			!d.init(dds_data.data(), dds_data.size_u32()) || !d.start_transcoding() ||
			!k.init(ktx2_data.data(), ktx2_data.size_u32()) || !k.start_transcoding())
		{
			case_fail("failed to build/open synthetic BC7 DDS/KTX2: %s", err.c_str());
			case_end();
			return;
		}

		struct uninit_scope
		{
			bool m_prev;
			uninit_scope() : m_prev(hdrimage_internal_set_initialized(false)) { }
			~uninit_scope() { hdrimage_internal_set_initialized(m_prev); }
		};

		const transcoder_texture_format fmt = d.is_transcode_format_supported(transcoder_texture_format::cTFASTC_LDR_4x4_RGBA) ?
			transcoder_texture_format::cTFASTC_LDR_4x4_RGBA : RGBA32;
		const uint32_t units = out_units(fmt, 4, 4);
		const size_t nbytes = (size_t)units * unit_bytes(fmt);

		// 1. dds_transcoder::transcode_image_level()
		{
			guarded g;
			g.init(nbytes, 0xA5);
			bool ok = false;
			{
				uninit_scope u;
				ok = d.transcode_image_level(0, 0, 0, g.data(), units, fmt);
			}
			expect_caller_error("basisu_dds_transcoder.inl", "transcode_image_level");
			if (ok)
				case_fail("dds_transcoder::transcode_image_level() succeeded while uninitialized");
			if (!g.untouched())
				case_fail("dds_transcoder::transcode_image_level() wrote to the output buffer while uninitialized");
		}

		// 2. ktx2_transcoder::transcode_bc_image_level() (via ktx2_transcoder::transcode_image_level on a BC7 KTX2)
		{
			guarded g;
			g.init(nbytes, 0xA5);
			bool ok = false;
			{
				uninit_scope u;
				ok = k.transcode_image_level(0, 0, 0, g.data(), units, fmt);
			}
			expect_caller_error("basisu_ktx2_bc_transcoder.inl", "transcode_bc_image_level");
			if (ok)
				case_fail("ktx2_transcoder::transcode_bc_image_level() succeeded while uninitialized");
			if (!g.untouched())
				case_fail("ktx2_transcoder::transcode_bc_image_level() wrote to the output buffer while uninitialized");
		}

		// 3. basisu_rt_encode_image() & basisu_rt_encode_image_etc1_rgb_a()
#if BASISD_SUPPORT_XUASTC
		{
			uint8_t src[16 * 4];
			memset(src, 0x80, sizeof(src));
			const transcoder_texture_format rt_fmt = basisu_rt_encode_is_format_supported(transcoder_texture_format::cTFASTC_LDR_4x4_RGBA) ?
				transcoder_texture_format::cTFASTC_LDR_4x4_RGBA : transcoder_texture_format::cTFBC7_RGBA;
			guarded g;
			g.init(16, 0xA5);
			bool ok = false;
			{
				uninit_scope u;
				ok = basisu_rt_encode_image(src, 4, 4, 4, 0, g.data(), 1, rt_fmt, rt_encode_params());
			}
			expect_caller_error("basisu_rt_encode.inl", "basisu_rt_encode_image");
			if (ok)
				case_fail("basisu_rt_encode_image() succeeded while uninitialized");
			if (!g.untouched())
				case_fail("basisu_rt_encode_image() wrote to the output buffer while uninitialized");

			guarded g1, g2;
			g1.init(8, 0xA5);
			g2.init(8, 0xA5);
			{
				uninit_scope u;
				ok = basisu_rt_encode_image_etc1_rgb_a(src, 4, 4, 4, 0, g1.data(), 1, g2.data(), 1, rt_encode_params());
			}
			expect_caller_error("basisu_rt_encode.inl", "basisu_rt_encode_image_etc1_rgb_a");
			if (ok)
				case_fail("basisu_rt_encode_image_etc1_rgb_a() succeeded while uninitialized");
			if ((!g1.untouched()) || (!g2.untouched()))
				case_fail("basisu_rt_encode_image_etc1_rgb_a() wrote to an output buffer while uninitialized");
		}
#endif

		// Sanity: restoring initialization makes valid calls succeed again.
		{
			guarded gd, gk;
			gd.init(nbytes, 0xCD);
			gk.init(nbytes, 0xCD);
			if ((!d.transcode_image_level(0, 0, 0, gd.data(), units, fmt)) ||
				(!k.transcode_image_level(0, 0, 0, gk.data(), units, fmt)) ||
				(!same(gd.payload(), gk.payload())))
				case_fail("DDS/KTX2 transcode failed or differed after restoring initialization");
		}

		case_end();
	}

	void check_misuse()
	{
		misuse_32bit_texel_cap();
		misuse_uninit_bc_astc_guards();

		// Quick and --full: g_misuse_inputs; --extended: every input (the same ids for those 4).
		std::vector<const input*> inputs;
		for (const char* pName : g_misuse_inputs)
		{
			inputs.push_back(find_input(pName));
			if (!inputs.back())
				setup_fail("misuse input %s is missing", pName);
		}
		for (const input& in : g_inputs)
			if ((g_opts.extended()) && (std::find(inputs.begin(), inputs.end(), &in) == inputs.end()))
				inputs.push_back(&in);

		for (const input* pIn : inputs)
		{
			if (!pIn)
				continue;
			misuse_params(*pIn);
			misuse_before_start(*pIn);
			if (pIn->m_kind == container::cKTX2)
			{
				misuse_capi(*pIn);
				capi_level_sizes(*pIn);
				misuse_capi_num_stripes(*pIn);
			}
			else if (pIn->m_kind == container::cDDS)
				misuse_dds_capi(*pIn);
		}

		// Every tier: one XUASTC LDR and the XUBC7 KTX2 input (if this tier has them; --extended: every XUASTC LDR / XUBC7 KTX2 input).
		for (const input& in : g_inputs)
		{
			const bool can_stripe = basis_tex_format_is_xuastc_ldr(in.m_fmt) || (in.m_fmt == basis_tex_format::cXUBC7);
			if ((in.m_kind != container::cKTX2) || (!can_stripe))
				continue;
			if ((g_opts.extended()) || (in.m_name == "xuastc4x4_61x37.ktx2") || (in.m_name == "xubc7_61x37.ktx2"))
				misuse_capi_num_stripes_before_start(in);
		}
	}

	// ---------------------------------------------------------------------------------------------------------------------------------------
	// 7. Stale state: objects and states reused across files (or after a failure) must give the same output as fresh ones.
	// ---------------------------------------------------------------------------------------------------------------------------------------
	static bool ktx2_rgba(ktx2_transcoder& t, ktx2_transcoder_state* pState, bytes& out)
	{
		ktx2_image_level_info info;
		if (!t.get_image_level_info(info, 0, 0, 0))
			return false;
		const uint32_t units = out_units(RGBA32, info.m_orig_width, info.m_orig_height);
		out.resize((size_t)units * 4);
		memset(out.data(), 0xCD, out.size());
		return t.transcode_image_level(0, 0, 0, out.data(), units, RGBA32, 0, 0, 0, -1, -1, pState);
	}

	static bool capi_rgba(uint64_t handle, uint64_t state, bytes& out)
	{
		const uint32_t units = out_units(RGBA32, bt_ktx2_get_level_orig_width(handle, 0, 0, 0), bt_ktx2_get_level_orig_height(handle, 0, 0, 0));
		out.resize((size_t)units * 4);
		memset(out.data(), 0xCD, out.size());
		return bt_ktx2_transcode_image_level(handle, 0, 0, 0, capi_ptr(out.data()), units, (uint32_t)RGBA32, 0, 0, 0, -1, -1, state) != 0;
	}

	// A then B through one state (cleared in between, or not): B's output must equal a fresh state's.
	static void two_zstd_files(const input& a, const input& b, bool clear_between)
	{
		ktx2_transcoder ta, tb;
		ktx2_transcoder_state state, fresh;
		bytes out_a, out_b, ref_b;
		if ((!ta.init(a.m_data.data(), a.m_data.size_u32())) || (!ta.start_transcoding()) || (!tb.init(b.m_data.data(), b.m_data.size_u32())) || (!tb.start_transcoding()))
		{
			case_fail("init failed");
			return;
		}
		if (!ktx2_rgba(ta, &state, out_a))
			case_fail("file A failed");
		if (clear_between)
			state.clear();
		if ((!ktx2_rgba(tb, &state, out_b)) || (!ktx2_rgba(tb, &fresh, ref_b)) || (!same(out_b, ref_b)))
			case_fail("ktx2_transcoder_state reused for file B: wrong output");
	}

	static void two_zstd_files_capi(const input& a, const input& b, bool clear_between)
	{
		const uint64_t ha = bt_ktx2_open(capi_ptr(a.m_data.data()), a.m_data.size_u32()), hb = bt_ktx2_open(capi_ptr(b.m_data.data()), b.m_data.size_u32());
		const uint64_t state = bt_ktx2_create_transcode_state();
		bytes out_a, out_b, ref_b;
		if ((!ha) || (!hb) || (!bt_ktx2_start_transcoding(ha)) || (!bt_ktx2_start_transcoding(hb)))
			case_fail("open failed");
		else
		{
			if (!capi_rgba(ha, state, out_a))
				case_fail("file A failed");
			if (clear_between)
				bt_ktx2_clear_transcode_state(state);
			if ((!capi_rgba(hb, state, out_b)) || (!capi_rgba(hb, 0, ref_b)) || (!same(out_b, ref_b)))
				case_fail("C API state reused for file B: wrong output");
		}
		bt_ktx2_destroy_transcode_state(state);
		bt_ktx2_close(ha);
		bt_ktx2_close(hb);
	}

	void check_stale_state()
	{
		// .basis: start_transcoding() on a corrupt copy (endpoint count 0, header CRC16 fixed up) must fail, then a valid file must still work.
		for (const input& in : g_inputs)
		{
			if ((in.m_kind != container::cBasis) || (in.m_fmt != basis_tex_format::cETC1S) || (!case_begin("stale/%s/basis_start_corrupt_then_valid", name(in))))
				continue;
			bytes bad(in.m_data);
			basis_file_header* pHdr = reinterpret_cast<basis_file_header*>(bad.data());
			pHdr->m_total_endpoints = 0;
			pHdr->m_header_crc16 = basist::crc16(&pHdr->m_data_size, sizeof(basis_file_header) - BASISU_OFFSETOF(basis_file_header, m_data_size), 0);

			opened o(in);
			basisu_transcoder t;
			const uint8_t* pData = in.m_data.data();
			const uint32_t size = in.m_data.size_u32();
			uint32_t w = 0, h = 0;
			bytes ref;
			guarded g;
			if (t.start_transcoding(bad.data(), bad.size_u32()))
				case_fail("start_transcoding() accepted the corrupt copy");
			if ((!o.ok()) || (!o.dims(0, 0, 0, w, h)) || (!level0(o, RGBA32, ref, api::cBasis)))
				case_fail("the valid file failed");
			g.init((size_t)out_units(RGBA32, w, h) * 4, 0xCD);
			if ((!t.start_transcoding(pData, size)) || (!t.transcode_image_level(pData, size, 0, 0, g.data(), out_units(RGBA32, w, h), RGBA32)) || (!same(g.payload(), ref)))
				case_fail("the transcoder doesn't work on a valid file after the failed start_transcoding()");
			case_end();
		}

		// One state used for two Zstd files: correct after clear(), and also without clear() (a caller error: the transcoder detects it, asserts
		// (here: one caller-error record) and self-heals).
		const input* pA = find_input("uastc_zstd_64x64.ktx2");
		const input* pB = find_input("uastc_zstd_cube_32x32.ktx2");
		if ((!pA) || (!pB))
			setup_fail("the Zstd inputs are missing");
		else
		{
			for (int capi = 0; capi < 2; capi++)
			{
				for (int clear = 1; clear >= 0; clear--)
				{
					if (!case_begin("stale/%s_state_%s", capi ? "capi" : "ktx2", clear ? "clear_between_zstd_files" : "reuse_across_zstd_files_selfheal"))
						continue;
					if (capi)
						two_zstd_files_capi(*pA, *pB, clear != 0);
					else
						two_zstd_files(*pA, *pB, clear != 0);
					// Without clear(): exactly one caller-error record (the reuse), in the transcoder (the C API passes the state through).
					if (!clear)
						expect_caller_error(g_src_transcoder, "transcode_image_level");
					case_end();
				}
			}
		}

		// ETC1S video: frames decoded in order through one long-lived object (and state) must equal a fresh in-order decode up to each frame.
		for (const input& in : g_inputs)
		{
			if ((!in.m_video) || (!case_begin("stale/%s/video_in_order", name(in))))
				continue;
			opened o(in);
			uint32_t w = 0, h = 0;
			if ((!o.ok()) || (!o.dims(0, 0, 0, w, h)) || (o.layers() < 2))
				case_fail("open failed, or not a video");
			for (api a : o.apis())
			{
				for (uint32_t frame = 0; o.ok() && (frame < o.layers()); frame++)
				{
					xcode x;
					x.m_layer = frame;
					bytes out, ref;
					if (!run(o, a, x, out_units(RGBA32, w, h), out))
						case_fail("%s frame %u failed", api_name(a), frame);
					opened fresh(in);
					for (uint32_t i = 0; i <= frame; i++)
					{
						x.m_layer = i;
						run(fresh, a, x, out_units(RGBA32, w, h), ref);
					}
					if (!same(out, ref))
						case_fail("%s frame %u differs from a fresh in-order decode", api_name(a), frame);
				}
			}
			case_end();
		}
	}

	// ---------------------------------------------------------------------------------------------------------------------------------------
	// 8. Corrupt data smoke test: truncated copies, copies with a few flipped bytes (fixed seed), (--full) header field mutants, and
	// (--extended) the xmut mutants of the 128x128 seed files. Every call must return false or give output, and never crash, assert (Debug
	// too) or write past the output buffer. Buffers are sized from the corrupt file's own level info.
	// ---------------------------------------------------------------------------------------------------------------------------------------
	static const transcoder_texture_format g_corrupt_targets[] = { transcoder_texture_format::cTFRGBA32, transcoder_texture_format::cTFBC7_RGBA,
		transcoder_texture_format::cTFETC1_RGB, transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, transcoder_texture_format::cTFBC1_RGB,
		transcoder_texture_format::cTFRGBA_HALF, transcoder_texture_format::cTFBC6H, transcoder_texture_format::cTFETC2_RGB };

	template<typename F> static void corrupt_transcode(const char* pAPI, transcoder_texture_format fmt, uint32_t w, uint32_t h, F&& fn)
	{
		// A corrupt header can claim a huge image: don't allocate it.
		if ((!w) || (!h) || ((uint64_t)w * h > (1u << 22)))
			return;
		const uint32_t units = out_units(fmt, w, h);
		guarded g;
		g.init((size_t)units * unit_bytes(fmt), 0xCD);
		if constexpr (std::is_same<decltype(fn(g.data(), units)), bool>::value)
		{
			if (fn(g.data(), units))
				expect_etc1_valid({ "(corrupt file, see the case id)", pAPI, "corrupt", 0, 0, -1, -1 }, fmt, g.data(), g.m_size, w, h);
		}
		else
			fn(g.data(), units);
		if (!g.guard_ok())
			case_fail("%s wrote past the end of its output buffer (%s)", pAPI, fmt_name(fmt));
	}

	static bool fmt_ok(basis_tex_format fmt, transcoder_texture_format target)
	{
		return ((uint32_t)fmt < (uint32_t)basis_tex_format::cTotalFormats) && basis_is_format_supported(target, fmt);
	}

	// XUASTC LDR / ASTC LDR: ASTC LDR 4x4 is also transcoded with cDecodeFlagsForceDeblockFiltering (the deblocked re-encode, also from 4x4 files).
	static bool force_deblock_astc_4x4(basis_tex_format fmt)
	{
		return ((uint32_t)fmt < (uint32_t)basis_tex_format::cTotalFormats) && ((basis_tex_format_is_xuastc_ldr(fmt)) || (basis_tex_format_is_astc_ldr(fmt))) &&
			basis_is_format_supported(transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, fmt);
	}

	// The objects probe() uses: fresh per call, or long-lived (the mutants), which must then still work on a valid file.
	struct corrupt_objs
	{
		basisu_transcoder m_basis;
		ktx2_transcoder m_ktx2;
		dds_transcoder m_dds;
	};

	static void probe(container kind, const bytes& data, corrupt_objs& objs)
	{
		const uint8_t* pData = data.data();
		const uint32_t size = data.size_u32();
		ktx2_image_level_info info;

		if (kind == container::cBasis)
		{
			basisu_transcoder& t = objs.m_basis;
			uint32_t w = 0, h = 0, total_blocks = 0;
			if ((!t.validate_header(pData, size)) || (!t.start_transcoding(pData, size)) || (!t.get_total_images(pData, size)) ||
				(!t.get_total_image_levels(pData, size, 0)) || (!t.get_image_level_desc(pData, size, 0, 0, w, h, total_blocks)))
				return;
			const basis_tex_format fmt = t.get_basis_tex_format(pData, size);
			for (transcoder_texture_format target : g_corrupt_targets)
				if (fmt_ok(fmt, target))
					corrupt_transcode("basis", target, w, h, [&](void* pOut, uint32_t units) { return t.transcode_image_level(pData, size, 0, 0, pOut, units, target); });
			if (force_deblock_astc_4x4(fmt))
				corrupt_transcode("basis", transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, w, h, [&](void* pOut, uint32_t units) {
					return t.transcode_image_level(pData, size, 0, 0, pOut, units, transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, cDecodeFlagsForceDeblockFiltering); });
		}
		else if (kind == container::cKTX2)
		{
			ktx2_transcoder& t = objs.m_ktx2;
			if ((t.init(pData, size)) && (t.start_transcoding()) && (t.get_levels()) && (t.get_image_level_info(info, 0, 0, 0)))
			{
				for (transcoder_texture_format target : g_corrupt_targets)
					if (fmt_ok(t.get_basis_tex_format(), target))
						corrupt_transcode("ktx2", target, info.m_orig_width, info.m_orig_height,
							[&](void* pOut, uint32_t units) { return t.transcode_image_level(0, 0, 0, pOut, units, target); });
				if (force_deblock_astc_4x4(t.get_basis_tex_format()))
					corrupt_transcode("ktx2", transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, info.m_orig_width, info.m_orig_height, [&](void* pOut, uint32_t units) {
						return t.transcode_image_level(0, 0, 0, pOut, units, transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, cDecodeFlagsForceDeblockFiltering); });
			}

			const uint64_t handle = bt_ktx2_open(capi_ptr(pData), size);
			if ((handle) && (bt_ktx2_start_transcoding(handle)) && (bt_ktx2_get_levels(handle)))
			{
				const uint32_t w = bt_ktx2_get_level_orig_width(handle, 0, 0, 0), h = bt_ktx2_get_level_orig_height(handle, 0, 0, 0);
				for (transcoder_texture_format target : g_corrupt_targets)
					if (fmt_ok((basis_tex_format)bt_ktx2_get_basis_tex_format(handle), target))
						corrupt_transcode("capi", target, w, h, [&](void* pOut, uint32_t units) {
							return bt_ktx2_transcode_image_level(handle, 0, 0, 0, capi_ptr(pOut), units, (uint32_t)target, 0, 0, 0, -1, -1, 0) != 0; });
				// bt_ktx2_get_level_num_stripes() on corrupt data: 0 (unreadable stripe data) or 1-16, never a caller error (the case fails on any
				// pending caller error record)
				for (uint32_t lv = 0; lv < bt_ktx2_get_levels(handle); lv++)
				{
					const uint32_t ns = bt_ktx2_get_level_num_stripes(handle, lv, 0, 0);
					if (ns > 16)
						case_fail("bt_ktx2_get_level_num_stripes() of corrupt level %u returned %u", lv, ns);
				}
			}
			bt_ktx2_close(handle);
		}
		else
		{
			dds_transcoder& t = objs.m_dds;
			const bool init_ok = t.init(pData, size);
			if ((init_ok) && (t.start_transcoding()) && (t.get_levels()) && (t.get_image_level_info(info, 0, 0, 0)))
			{
				for (transcoder_texture_format target : g_corrupt_targets)
					if (t.is_transcode_format_supported(target))
						corrupt_transcode("dds", target, info.m_orig_width, info.m_orig_height,
							[&](void* pOut, uint32_t units) { return t.transcode_image_level(0, 0, 0, pOut, units, target); });
			}

			// The C API: bt_dds_open() (never asserts) must accept exactly what init() accepts.
			const uint64_t handle = bt_dds_open(capi_ptr(pData), size);
			if ((handle != 0) != init_ok)
				case_fail("bt_dds_open() returned %s, dds_transcoder::init() %d", handle ? "a handle" : "0", init_ok);
			if ((handle) && (bt_dds_get_levels(handle)))
			{
				const uint32_t w = bt_dds_get_level_orig_width(handle, 0, 0, 0), h = bt_dds_get_level_orig_height(handle, 0, 0, 0);
				for (transcoder_texture_format target : g_corrupt_targets)
					if (bt_dds_is_transcode_format_supported(handle, (uint32_t)target))
						corrupt_transcode("dds_capi", target, w, h, [&](void* pOut, uint32_t units) {
							return bt_dds_transcode_image_level(handle, 0, 0, 0, capi_ptr(pOut), units, (uint32_t)target, 0, 0, 0, -1, -1) != 0; });
			}
			bt_dds_close(handle);
		}
	}

	static uint32_t next_rand(uint32_t& s)
	{
		s ^= s << 13;
		s ^= s >> 17;
		s ^= s << 5;
		return s;
	}

	// Header field mutants (--full): 1-3 edits of fixed header / level index / slice desc fields, with values that tend to break size math.
	// Each mutant's seed is fnv1a64(--seed, input, k), so --case reruns one alone. Then the same long-lived objects open the original file,
	// which must still decode exactly as with fresh objects (no stale state from the corrupt file).
	struct field { uint32_t m_ofs, m_size; };

	static uint64_t read_le(const bytes& d, uint32_t ofs, uint32_t size)
	{
		uint64_t v = 0;
		for (uint32_t i = 0; i < size; i++)
			v |= (uint64_t)d[ofs + i] << (8 * i);
		return v;
	}

	static std::vector<field> mutant_fields(container kind, const bytes& d)
	{
		std::vector<field> f;
		if (kind == container::cBasis)
		{
			// basis_file_header (the CRC16 fields are fixed up afterwards), then the first 4 basis_slice_desc's.
			f = { { 2, 2 }, { 4, 2 }, { 8, 4 }, { 14, 3 }, { 17, 3 }, { 20, 1 }, { 21, 2 }, { 23, 1 }, { 39, 2 }, { 41, 4 }, { 45, 3 }, { 48, 2 }, { 50, 4 },
				{ 54, 3 }, { 57, 4 }, { 61, 4 }, { 65, 4 }, { 69, 4 }, { 73, 4 } };
			const uint32_t slices_ofs = (uint32_t)read_le(d, 65, 4);
			static const field s_slice[] = { { 0, 3 }, { 3, 1 }, { 4, 1 }, { 5, 2 }, { 7, 2 }, { 9, 2 }, { 11, 2 }, { 13, 4 }, { 17, 4 } };
			for (uint32_t s = 0; s < 4; s++)
				for (const field& sf : s_slice)
					f.push_back({ slices_ofs + s * 23 + sf.m_ofs, sf.m_size });
		}
		else if (kind == container::cKTX2)
		{
			// The KTX2 header, then the level index (byteOffset, byteLength, uncompressedByteLength) of the first 3 levels.
			f = { { 12, 4 }, { 16, 4 }, { 20, 4 }, { 24, 4 }, { 28, 4 }, { 32, 4 }, { 36, 4 }, { 40, 4 }, { 44, 4 }, { 48, 4 }, { 52, 4 }, { 56, 4 }, { 60, 4 },
				{ 64, 8 }, { 72, 8 } };
			for (uint32_t l = 0; l < basisu::minimum<uint32_t>((uint32_t)read_le(d, 40, 4), 3); l++)
				for (uint32_t i = 0; i < 3; i++)
					f.push_back({ 80 + l * 24 + i * 8, 8 });
		}
		else
		{
			// DDS_HEADER (dwSize .. dwCaps2, incl. the pixel format), then the DX10 header if the FourCC is "DX10".
			f = { { 4, 4 }, { 8, 4 }, { 12, 4 }, { 16, 4 }, { 20, 4 }, { 24, 4 }, { 28, 4 }, { 76, 4 }, { 80, 4 }, { 84, 4 }, { 88, 4 }, { 92, 4 }, { 96, 4 },
				{ 100, 4 }, { 104, 4 }, { 108, 4 }, { 112, 4 } };
			if (read_le(d, 84, 4) == 0x30315844)
				f.insert(f.end(), { { 128, 4 }, { 132, 4 }, { 136, 4 }, { 140, 4 }, { 144, 4 } });
		}
		return f;
	}

	static bytes make_mutant(const input& in, uint32_t k, std::string& edits)
	{
		// The seed's inputs as explicit little endian bytes, so every platform makes the same mutants.
		const uint8_t seed_le[4] = { (uint8_t)g_opts.m_seed, (uint8_t)(g_opts.m_seed >> 8), (uint8_t)(g_opts.m_seed >> 16), (uint8_t)(g_opts.m_seed >> 24) };
		const uint8_t k_le[4] = { (uint8_t)k, (uint8_t)(k >> 8), (uint8_t)(k >> 16), (uint8_t)(k >> 24) };
		uint64_t h = fnv1a64(seed_le, 4);
		h = fnv1a64(in.m_name.data(), in.m_name.size(), h);
		h = fnv1a64(k_le, 4, h);
		uint32_t s = (uint32_t)(h ^ (h >> 32)) | 1;

		bytes d(in.m_data);
		const std::vector<field> f = mutant_fields(in.m_kind, d);
		const uint32_t total_edits = 1 + next_rand(s) % 3;
		for (uint32_t e = 0; e < total_edits; e++)
		{
			const field& fd = f[next_rand(s) % f.size()];
			if (fd.m_ofs + fd.m_size > d.size())
				continue;
			const uint64_t mask = (fd.m_size == 8) ? ~0ull : ((1ull << (8 * fd.m_size)) - 1);
			const uint64_t old = read_le(d, fd.m_ofs, fd.m_size);
			uint64_t v = 0;
			switch (next_rand(s) % 9)
			{
			case 0: v = 0; break;
			case 1: v = 1; break;
			case 2: v = mask; break;
			case 3: v = mask >> 1; break;
			case 4: v = (mask >> 1) + 1; break;
			case 5: v = old + 1; break;
			case 6: v = old - 1; break;
			case 7: v = old * 2; break;
			default: v = ((uint64_t)next_rand(s) << 32) | next_rand(s); break;
			}
			v &= mask;
			for (uint32_t i = 0; i < fd.m_size; i++)
				d[fd.m_ofs + i] = (uint8_t)(v >> (8 * i));
			char buf[64];
			snprintf(buf, sizeof(buf), " @%u/%u=0x%llx", fd.m_ofs, fd.m_size, (unsigned long long)v);
			edits += buf;
		}

		if (in.m_kind == container::cBasis)
		{
			basis_file_header* pHdr = reinterpret_cast<basis_file_header*>(d.data());
			pHdr->m_header_crc16 = basist::crc16(&pHdr->m_data_size, sizeof(basis_file_header) - BASISU_OFFSETOF(basis_file_header, m_data_size), 0);
		}
		return d;
	}

	// Level 0 of data through the long-lived objects (default layout), as level0() does through fresh ones.
	static bool reuse_decode(const input& in, corrupt_objs& objs, transcoder_texture_format fmt, bytes& out)
	{
		const uint8_t* pData = in.m_data.data();
		const uint32_t size = in.m_data.size_u32();
		uint32_t w = 0, h = 0, total_blocks = 0;
		ktx2_image_level_info info = {};
		bool ok = false;
		if (in.m_kind == container::cBasis)
			ok = objs.m_basis.start_transcoding(pData, size) && objs.m_basis.get_image_level_desc(pData, size, 0, 0, w, h, total_blocks);
		else if (in.m_kind == container::cKTX2)
			ok = objs.m_ktx2.init(pData, size) && objs.m_ktx2.start_transcoding() && objs.m_ktx2.get_image_level_info(info, 0, 0, 0);
		else
			ok = objs.m_dds.init(pData, size) && objs.m_dds.start_transcoding() && objs.m_dds.get_image_level_info(info, 0, 0, 0);
		if (!ok)
			return false;
		if (in.m_kind != container::cBasis)
		{
			w = info.m_orig_width;
			h = info.m_orig_height;
		}
		const uint32_t units = out_units(fmt, w, h);
		out.resize((size_t)units * unit_bytes(fmt));
		memset(out.data(), 0xCD, out.size());
		if (in.m_kind == container::cBasis)
			return objs.m_basis.transcode_image_level(pData, size, 0, 0, out.data(), units, fmt);
		if (in.m_kind == container::cKTX2)
			return objs.m_ktx2.transcode_image_level(0, 0, 0, out.data(), units, fmt);
		return objs.m_dds.transcode_image_level(0, 0, 0, out.data(), units, fmt);
	}

	static void mutants(const input& in)
	{
		const transcoder_texture_format fmt = in.m_hdr ? transcoder_texture_format::cTFRGBA_HALF : RGBA32;
		opened o(in);
		bytes ref;
		const bool ref_ok = o.ok() && level0(o, fmt, ref, o.apis()[0]);
		for (uint32_t k = 0; k < 16; k++)
		{
			if (!case_begin("corrupt/%s/mut_%u", name(in), k))
				continue;
			if (!ref_ok)
				case_fail("the original file doesn't decode");
			// Fresh objects per mutant (so --case reruns it exactly), reused for the original afterwards.
			corrupt_objs objs;
			std::string edits;
			const bytes d = make_mutant(in, k, edits);
			// Flushed: a crash or assert in probe() must not lose it.
			vlog("  edits:%s\n", edits.c_str());
			fflush(stdout);
			probe(in.m_kind, d, objs);
			bytes out;
			if ((!reuse_decode(in, objs, fmt, out)) || (!same(out, ref)))
				case_fail("after this mutant the same objects don't decode the original file correctly");
			if (case_failed())
				printf("  edits:%s\n", edits.c_str());
			case_end();
		}
	}

	// --extended: corrupt/<input>/xmut_<k>, g_xmut_per_input mutants of each 128x128 seed file (g_ext_inputs; DESIGN.md, "--extended"): field
	// edits with a wider value set, bit flips per region, truncations at structural boundaries, and 3 targeted edits. Every image (all
	// levels, layers, faces, capped) to the base target and one more per mutant, each transcoded twice: same result and bytes (determinism).
	// The KTX2 C API's level 0 must agree with ktx2_transcoder. Then the same objects must decode the original file exactly as fresh ones.
	static const uint32_t g_xmut_per_input = 960;

	struct regions { uint32_t m_header_end = 0, m_data_start = 0; std::vector<uint32_t> m_boundaries; };

	// The header / metadata (codebooks, SGD, DFD, KVD, slice descs) / image data split of the original file, and its structural boundaries.
	static regions file_regions(const input& in)
	{
		const bytes& d = in.m_data;
		const uint32_t n = d.size_u32();
		regions r;
		std::vector<uint32_t>& b = r.m_boundaries;
		if (in.m_kind == container::cBasis)
		{
			r.m_header_end = sizeof(basis_file_header);
			r.m_data_start = n;
			const uint32_t slices_ofs = (uint32_t)read_le(d, 65, 4), total_slices = (uint32_t)read_le(d, 14, 3);
			b = { r.m_header_end, slices_ofs + 23 * total_slices };
			// The endpoint and selector codebooks, the tables, and the extended (key/value) section: offset, offset + size.
			for (uint32_t f : { 41u, 50u, 57u, 69u })
				b.insert(b.end(), { (uint32_t)read_le(d, f, 4), (uint32_t)(read_le(d, f, 4) + read_le(d, f + 4, ((f == 57) || (f == 69)) ? 4 : 3)) });
			for (uint32_t s = 0; s < total_slices; s++)
			{
				const uint32_t ofs = (uint32_t)read_le(d, slices_ofs + s * 23 + 13, 4);
				b.insert(b.end(), { ofs, ofs + (uint32_t)read_le(d, slices_ofs + s * 23 + 17, 4) });
				r.m_data_start = basisu::minimum(r.m_data_start, ofs);
			}
		}
		else if (in.m_kind == container::cKTX2)
		{
			const uint32_t levels = basisu::maximum<uint32_t>((uint32_t)read_le(d, 40, 4), 1);
			r.m_header_end = 80;
			r.m_data_start = n;
			b = { 80, 80 + 24 * levels };
			for (uint32_t f : { 48u, 56u })
				b.insert(b.end(), { (uint32_t)read_le(d, f, 4), (uint32_t)(read_le(d, f, 4) + read_le(d, f + 4, 4)) });
			b.insert(b.end(), { (uint32_t)read_le(d, 64, 8), (uint32_t)(read_le(d, 64, 8) + read_le(d, 72, 8)) });
			for (uint32_t l = 0; l < levels; l++)
			{
				const uint32_t ofs = (uint32_t)read_le(d, 80 + l * 24, 8);
				b.insert(b.end(), { ofs, ofs + (uint32_t)read_le(d, 80 + l * 24 + 8, 8) });
				r.m_data_start = basisu::minimum(r.m_data_start, ofs);
			}
		}
		else
		{
			r.m_header_end = (read_le(d, 84, 4) == 0x30315844) ? 148 : 128;
			r.m_data_start = r.m_header_end;
			b = { 4, 128, r.m_header_end, n / 2 };
		}
		b.insert(b.end(), { 0, 1, 3, n - 1 });
		r.m_data_start = basisu::clamp<uint32_t>(r.m_data_start, r.m_header_end, n);
		return r;
	}

	// One mutation of d (see xmutants()), drawn from s. edits describes it.
	static void mutate_once(const input& in, const regions& rg, uint32_t& s, bytes& d, std::string& edits)
	{
		const uint32_t n = d.size_u32();
		char buf[96];
		const uint32_t kind = next_rand(s) % 100;
		if (kind < 45)
		{
			// 1-3 field edits (the mut_k field maps) with section 6's interesting values.
			static const uint64_t s_values[] = { 0, 1, 2, 3, 4, 7, 8, 15, 16, 17, 63, 64, 255, 256, 4095, 4096, 4097, 0xFFFF, 0x10000, 0x7FFFFFFF,
				0x80000000, 0xFFFFFFFF };
			const std::vector<field> f = mutant_fields(in.m_kind, d);
			for (uint32_t e = 0, total = 1 + next_rand(s) % 3; e < total; e++)
			{
				const field& fd = f[next_rand(s) % f.size()];
				if (fd.m_ofs + fd.m_size > n)
					continue;
				const uint64_t mask = (fd.m_size == 8) ? ~0ull : ((1ull << (8 * fd.m_size)) - 1);
				const uint64_t old = read_le(d, fd.m_ofs, fd.m_size);
				const uint32_t c = next_rand(s) % (sizeof(s_values) / sizeof(s_values[0]) + 5);
				const uint64_t v = ((c == 0) ? old + 1 : (c == 1) ? old - 1 : (c == 2) ? old * 2 : (c == 3) ? old / 2 : (c == 4) ? mask : s_values[c - 5]) & mask;
				for (uint32_t i = 0; i < fd.m_size; i++)
					d[fd.m_ofs + i] = (uint8_t)(v >> (8 * i));
				snprintf(buf, sizeof(buf), " @%u/%u=0x%llx", fd.m_ofs, fd.m_size, (unsigned long long)v);
				edits += buf;
			}
		}
		else if (kind < 75)
		{
			// 1, 2, 4 or 16 bit flips in one region: the header, the metadata, or the image data.
			static const uint32_t s_flips[] = { 1, 2, 4, 16 };
			const uint32_t region = next_rand(s) % 3;
			uint32_t a = (region == 0) ? 0 : ((region == 1) ? rg.m_header_end : rg.m_data_start), b = (region == 0) ? rg.m_header_end : ((region == 1) ? rg.m_data_start : n);
			if (a >= b)
			{
				a = 0;
				b = rg.m_header_end;
			}
			for (uint32_t i = 0, total = s_flips[next_rand(s) % 4]; i < total; i++)
			{
				const uint32_t pos = a + next_rand(s) % (b - a), bit = next_rand(s) % 8;
				d[pos] ^= (uint8_t)(1 << bit);
				snprintf(buf, sizeof(buf), " flip@%u.%u", pos, bit);
				edits += buf;
			}
		}
		else if (kind < 92)
		{
			// A truncation at a structural boundary -1, +0 or +1 (inside the file, and never empty: an empty file has no data pointer); at
			// boundary 0: 1, 2 or 3 bytes.
			const uint32_t base = rg.m_boundaries[next_rand(s) % rg.m_boundaries.size()], r = next_rand(s) % 3;
			const uint32_t size = basisu::clamp<uint32_t>(base ? (base + r - 1) : (1 + r), 1, n - 1);
			bytes t(size);	// an exact size allocation (ASan sees overreads)
			memcpy(t.data(), d.data(), size);
			d.swap(t);
			snprintf(buf, sizeof(buf), " truncate=%u", size);
			edits += buf;
		}
		else
		{
			// Targeted edits, 3 per container and format: ETC1S .basis: the selector codebook's first byte = 0xFF, the endpoint or selector count
			// = 0; other .basis: slice 0's size = 0, its offset = the file size, its block width = 0xFFFF; ETC1S KTX2: the selector codebook's first
			// byte (after the SGD header, the image descs and the endpoint codebook) = 0xFF; KTX2: level 0's byteLength = 1, its
			// uncompressedByteLength doubled (or 1 if 0), the level count + 1; DDS: dwHeight = 0x10000, dwMipMapCount = 32, dwPitchOrLinearSize = 0.
			const uint32_t t = next_rand(s) % 3;
			const bool etc1s = (in.m_fmt == basis_tex_format::cETC1S);
			uint32_t ofs = 0, size = 4;
			uint64_t v = 0;
			if (in.m_kind == container::cBasis)
			{
				const uint32_t slices_ofs = (uint32_t)read_le(d, 65, 4);
				if (etc1s)
				{
					ofs = (t == 0) ? (uint32_t)read_le(d, 50, 4) : ((t == 1) ? 39 : 48);
					size = (t == 0) ? 1 : 2;
					v = (t == 0) ? 0xFF : 0;
				}
				else
				{
					ofs = slices_ofs + ((t == 0) ? 17 : ((t == 1) ? 13 : 9));
					size = (t == 2) ? 2 : 4;
					v = (t == 0) ? 0 : ((t == 1) ? n : 0xFFFF);
				}
			}
			else if (in.m_kind == container::cKTX2)
			{
				const uint32_t images = basisu::maximum<uint32_t>((uint32_t)read_le(d, 40, 4), 1) * basisu::maximum<uint32_t>((uint32_t)read_le(d, 32, 4), 1) *
					basisu::maximum<uint32_t>((uint32_t)read_le(d, 36, 4), 1);
				const uint32_t sgd = (uint32_t)read_le(d, 64, 8);
				if ((etc1s) && (t == 0))
				{
					ofs = sgd + 20 + images * 20 + (uint32_t)read_le(d, sgd + 4, 4);
					size = 1;
					v = 0xFF;
				}
				else
				{
					ofs = (t == 0) ? 88 : ((t == 1) ? 96 : 40);
					size = (t == 2) ? 4 : 8;
					v = (t == 0) ? 1 : ((t == 1) ? basisu::maximum<uint64_t>(read_le(d, 96, 8) * 2, 1) : read_le(d, 40, 4) + 1);	// (non-Zstd files store 0 in uncompressedByteLength: 1)
				}
			}
			else
			{
				ofs = (t == 0) ? 12 : ((t == 1) ? 28 : 20);
				v = (t == 0) ? 0x10000 : ((t == 1) ? 32 : 0);
			}
			if (ofs + size <= n)
				for (uint32_t i = 0; i < size; i++)
					d[ofs + i] = (uint8_t)(v >> (8 * i));
			snprintf(buf, sizeof(buf), " @%u/%u=0x%llx (targeted)", ofs, size, (unsigned long long)v);
			edits += buf;
		}

		// .basis: the header CRC16 is fixed up (so the mutant gets past the header check); the data CRC16 intentionally isn't (the transcoder
		// only checks it in validate_file_checksums(), which these probes don't call).
		if ((in.m_kind == container::cBasis) && (d.size() >= sizeof(basis_file_header)))
		{
			basis_file_header* pHdr = reinterpret_cast<basis_file_header*>(d.data());
			pHdr->m_header_crc16 = basist::crc16(&pHdr->m_data_size, sizeof(basis_file_header) - BASISU_OFFSETOF(basis_file_header, m_data_size), 0);
		}
	}

	// Mutant k of in. A mutation that leaves the file unchanged (a field edit to its current value, a flip of the .basis header CRC, which
	// the fix-up rewrites) is redrawn from the same random sequence, so the mutant still depends only on (--seed, input, k) and is never
	// the seed file itself.
	static bytes make_xmutant(const input& in, const regions& rg, uint32_t k, std::string& edits)
	{
		const uint8_t salt[4] = { 'x', 'm', 'u', 't' };
		const uint8_t seed_le[4] = { (uint8_t)g_opts.m_seed, (uint8_t)(g_opts.m_seed >> 8), (uint8_t)(g_opts.m_seed >> 16), (uint8_t)(g_opts.m_seed >> 24) };
		const uint8_t k_le[4] = { (uint8_t)k, (uint8_t)(k >> 8), (uint8_t)(k >> 16), (uint8_t)(k >> 24) };
		uint64_t h = fnv1a64(salt, 4);
		h = fnv1a64(seed_le, 4, h);
		h = fnv1a64(in.m_name.data(), in.m_name.size(), h);
		h = fnv1a64(k_le, 4, h);
		uint32_t s = (uint32_t)(h ^ (h >> 32)) | 1;

		bytes d;
		for (uint32_t attempt = 0; ; attempt++)
		{
			d = in.m_data;
			edits.clear();
			if (attempt)
				edits = " (redrawn " + std::to_string(attempt) + "x)";
			mutate_once(in, rg, s, d, edits);
			if ((!same(d, in.m_data)) || (attempt == 999))
				return d;
		}
	}

	// One transcode of a mutant, twice: both runs must give the same result and bytes, and keep the guards.
	template<typename F> static void xmut_transcode(const char* pAPI, transcoder_texture_format fmt, uint32_t w, uint32_t h, bool deterministic, F&& fn,
		bool* pOk = nullptr, bytes* pOut = nullptr)
	{
		if ((!w) || (!h) || ((uint64_t)w * h > (1u << 22)))
			return;
		const uint32_t units = out_units(fmt, w, h);
		guarded g[2];
		bool ok[2] = {};
		for (uint32_t i = 0; i < (deterministic ? 2u : 1u); i++)
		{
			g[i].init((size_t)units * unit_bytes(fmt), 0xCD);
			ok[i] = fn(g[i].data(), units);
			if (!g[i].guard_ok())
				case_fail("%s wrote past the end of its output buffer (%s)", pAPI, fmt_name(fmt));
		}
		if ((deterministic) && ((ok[0] != ok[1]) || (!same(g[0].payload(), g[1].payload()))))
			case_fail("%s: the same transcode twice gave different results (%d, %d) or bytes (%s)", pAPI, ok[0], ok[1], fmt_name(fmt));
		if (ok[0])
			expect_etc1_valid({ "(mutant, see the case id)", pAPI, "corrupt", 0, -1, -1, -1 }, fmt, g[0].data(), g[0].m_size, w, h);
		if (pOk)
			*pOk = ok[0];
		if (pOut)
			*pOut = g[0].payload();
	}

	// The targets of mutant k: the base target, and one of the others the format supports (chosen by k).
	static std::vector<transcoder_texture_format> xmut_targets(basis_tex_format fmt, bool dds, const dds_transcoder& dt, uint32_t k)
	{
		static const transcoder_texture_format s_ldr[] = { transcoder_texture_format::cTFBC7_RGBA, transcoder_texture_format::cTFETC1_RGB,
			transcoder_texture_format::cTFBC1_RGB, transcoder_texture_format::cTFBC3_RGBA, transcoder_texture_format::cTFPVRTC1_4_RGB,
			transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, transcoder_texture_format::cTFASTC_LDR_6x6_RGBA, transcoder_texture_format::cTFASTC_LDR_12x12_RGBA,
			transcoder_texture_format::cTFETC2_RGB };
		static const transcoder_texture_format s_hdr[] = { transcoder_texture_format::cTFBC6H, transcoder_texture_format::cTFASTC_HDR_4x4_RGBA,
			transcoder_texture_format::cTFASTC_HDR_6x6_RGBA };
		auto ok = [&](transcoder_texture_format t) { return dds ? dt.is_transcode_format_supported(t) : fmt_ok(fmt, t); };
		const bool hdr = ok(transcoder_texture_format::cTFRGBA_HALF) && (!ok(RGBA32));
		std::vector<transcoder_texture_format> all, targets = { hdr ? transcoder_texture_format::cTFRGBA_HALF : RGBA32 };
		for (transcoder_texture_format t : hdr ? std::vector<transcoder_texture_format>(s_hdr, s_hdr + BASISU_ARRAY_SIZE(s_hdr)) : std::vector<transcoder_texture_format>(s_ldr, s_ldr + BASISU_ARRAY_SIZE(s_ldr)))
			if (ok(t))
				all.push_back(t);
		if (all.size())
			targets.push_back(all[k % all.size()]);
		return targets;
	}

	// probe() for the --extended mutants: every image (at most 16 levels x 8 layer/face images) to xmut_targets(), each twice.
	static void xmut_probe(container kind, const bytes& data, corrupt_objs& objs, uint32_t k)
	{
		const uint8_t* pData = data.data();
		const uint32_t size = data.size_u32();
		if (kind == container::cBasis)
		{
			basisu_transcoder& t = objs.m_basis;
			if ((!t.validate_header(pData, size)) || (!t.start_transcoding(pData, size)))
				return;
			const basis_tex_format fmt = t.get_basis_tex_format(pData, size);
			const bool video = (t.get_texture_type(pData, size) == cBASISTexTypeVideoFrames);
			const uint32_t images = basisu::minimum<uint32_t>(t.get_total_images(pData, size), 8);
			for (transcoder_texture_format target : xmut_targets(fmt, false, objs.m_dds, k))
				for (uint32_t i = 0; i < images; i++)
					for (uint32_t l = 0; l < basisu::minimum<uint32_t>(t.get_total_image_levels(pData, size, i), 16); l++)
					{
						uint32_t w = 0, h = 0, total_blocks = 0;
						if (t.get_image_level_desc(pData, size, i, l, w, h, total_blocks))
							xmut_transcode("basis", target, w, h, !video, [&](void* pOut, uint32_t units) { return t.transcode_image_level(pData, size, i, l, pOut, units, target); });
					}
		}
		else if (kind == container::cKTX2)
		{
			ktx2_transcoder& t = objs.m_ktx2;
			ktx2_image_level_info info;
			if ((!t.init(pData, size)) || (!t.start_transcoding()))
				return;
			const std::vector<transcoder_texture_format> targets = xmut_targets(t.get_basis_tex_format(), false, objs.m_dds, k);
			const uint32_t layers = basisu::maximum<uint32_t>(t.get_layers(), 1), faces = t.get_faces();
			for (transcoder_texture_format target : targets)
				for (uint32_t l = 0; l < basisu::minimum<uint32_t>(t.get_levels(), 16); l++)
					for (uint32_t i = 0; i < basisu::minimum<uint32_t>(layers * faces, 8); i++)
						if (t.get_image_level_info(info, l, i / faces, i % faces))
							xmut_transcode("ktx2", target, info.m_orig_width, info.m_orig_height, !t.is_video(),
								[&](void* pOut, uint32_t units) { return t.transcode_image_level(l, i / faces, i % faces, pOut, units, target); });

			// The C API must accept the file exactly when a fresh ktx2_transcoder does, and its level 0 must agree with it (not for video: frames
			// depend on the previous ones).
			bool ok_c = false, ok_k = false;
			bytes out_c, out_k;
			const uint64_t handle = bt_ktx2_open(capi_ptr(pData), size);
			ktx2_transcoder fresh;
			const bool accept_c = (handle) && (bt_ktx2_start_transcoding(handle)) && (bt_ktx2_get_levels(handle));
			const bool accept_k = (fresh.init(pData, size)) && (fresh.start_transcoding()) && (fresh.get_levels());
			if (accept_c != accept_k)
				case_fail("the C API %s the file, ktx2_transcoder %s it", accept_c ? "accepts" : "rejects", accept_k ? "accepts" : "rejects");
			if ((accept_c) && (accept_k) && (!t.is_video()) && (fresh.get_image_level_info(info, 0, 0, 0)))
			{
				const transcoder_texture_format target = targets[0];
				const uint32_t w = bt_ktx2_get_level_orig_width(handle, 0, 0, 0), h = bt_ktx2_get_level_orig_height(handle, 0, 0, 0);
				xmut_transcode("capi", target, w, h, true, [&](void* pOut, uint32_t units) {
					return bt_ktx2_transcode_image_level(handle, 0, 0, 0, capi_ptr(pOut), units, (uint32_t)target, 0, 0, 0, -1, -1, 0) != 0; }, &ok_c, &out_c);
				xmut_transcode("ktx2", target, w, h, false, [&](void* pOut, uint32_t units) { return fresh.transcode_image_level(0, 0, 0, pOut, units, target); }, &ok_k, &out_k);
				if ((w != info.m_orig_width) || (h != info.m_orig_height))
					case_fail("the C API's level 0 is %ux%u, ktx2_transcoder's %ux%u", w, h, info.m_orig_width, info.m_orig_height);
				else if ((ok_c != ok_k) || (!same(out_c, out_k)))
					case_fail("the C API's level 0 (%d) differs from ktx2_transcoder's (%d)", ok_c, ok_k);
			}
			bt_ktx2_close(handle);
		}
		else
		{
			dds_transcoder& t = objs.m_dds;
			ktx2_image_level_info info;
			if ((!t.init(pData, size)) || (!t.start_transcoding()))
				return;
			const uint32_t layers = basisu::maximum<uint32_t>(t.get_layers(), 1), faces = t.get_faces();
			for (transcoder_texture_format target : xmut_targets(basis_tex_format::cETC1S, true, t, k))
				for (uint32_t l = 0; l < basisu::minimum<uint32_t>(t.get_levels(), 16); l++)
					for (uint32_t i = 0; i < basisu::minimum<uint32_t>(layers * faces, 8); i++)
						if (t.get_image_level_info(info, l, i / faces, i % faces))
							xmut_transcode("dds", target, info.m_orig_width, info.m_orig_height, true,
								[&](void* pOut, uint32_t units) { return t.transcode_image_level(l, i / faces, i % faces, pOut, units, target); });
		}
	}

	static void xmutants(const input& in)
	{
		const transcoder_texture_format fmt = in.m_hdr ? transcoder_texture_format::cTFRGBA_HALF : RGBA32;
		opened o(in);
		bytes ref;
		const bool ref_ok = o.ok() && level0(o, fmt, ref, o.apis()[0]);
		const regions rg = file_regions(in);
		for (uint32_t k = 0; k < g_xmut_per_input; k++)
		{
			if (!case_begin("corrupt/%s/xmut_%u", name(in), k))
				continue;
			if (!ref_ok)
				case_fail("the original file doesn't decode");
			corrupt_objs objs;
			std::string edits;
			const bytes d = make_xmutant(in, rg, k, edits);
			if (same(d, in.m_data))
				case_fail("the mutant is the seed file itself");
			vlog("  edits:%s\n", edits.c_str());
			fflush(stdout);
			xmut_probe(in.m_kind, d, objs, k);
			bytes out;
			if ((!reuse_decode(in, objs, fmt, out)) || (!same(out, ref)))
				case_fail("after this mutant the same objects don't decode the original file correctly");
			if ((case_failed()) || (caller_errors_pending()))
				printf("  edits:%s\n", edits.c_str());
			case_end();
		}
	}

	// KTX2 level 0's byteOffset + byteLength must not wrap past 2^64: byteOffset = ~0 ("max"), or 2^64-16 with byteLength grown by the old
	// end + 16, so the sum wraps to the original end ("end"). Opening or transcoding it (C++ and C API) must fail.
	static void level_wrap(const input& in, bool to_end)
	{
		bytes d(in.m_data);
		const uint64_t end = read_le(d, 80, 8) + read_le(d, 88, 8);
		const uint64_t ofs = to_end ? (0ull - 16) : ~0ull, len = to_end ? (end + 16) : read_le(d, 88, 8);
		for (uint32_t i = 0; i < 8; i++)
		{
			d[80 + i] = (uint8_t)(ofs >> (8 * i));
			d[88 + i] = (uint8_t)(len >> (8 * i));
		}
		const transcoder_texture_format fmt = in.m_hdr ? transcoder_texture_format::cTFRGBA_HALF : RGBA32;
		ktx2_transcoder t;
		ktx2_image_level_info info;
		if ((t.init(d.data(), d.size_u32())) && (t.start_transcoding()) && (t.get_image_level_info(info, 0, 0, 0)))
		{
			bool ok = true;
			corrupt_transcode("ktx2", fmt, info.m_orig_width, info.m_orig_height, [&](void* pOut, uint32_t units) { ok = t.transcode_image_level(0, 0, 0, pOut, units, fmt); });
			if (ok)
				case_fail("ktx2_transcoder accepted and transcoded a level index whose offset + length wraps");
		}
		const uint64_t handle = bt_ktx2_open(capi_ptr(d.data()), d.size_u32());
		if ((handle) && (bt_ktx2_start_transcoding(handle)))
		{
			bool ok = true;
			corrupt_transcode("capi", fmt, bt_ktx2_get_level_orig_width(handle, 0, 0, 0), bt_ktx2_get_level_orig_height(handle, 0, 0, 0), [&](void* pOut, uint32_t units) {
				ok = bt_ktx2_transcode_image_level(handle, 0, 0, 0, capi_ptr(pOut), units, (uint32_t)fmt, 0, 0, 0, -1, -1, 0) != 0; });
			if (ok)
				case_fail("the C API accepted and transcoded a level index whose offset + length wraps");
		}
		bt_ktx2_close(handle);
	}

	// .basis key/value ("extended") section: a section that is present but malformed makes the FILE malformed (the owner's rule, as KTX2's init()
	// rejects a malformed KVD), for every format: validate_header(), validate_file_checksums(), get_file_info(), start_transcoding(),
	// get_key_values() and get_deblocking_filter_index() fail, will_deblock() is false, and basis_file_has_malformed_key_values() (what the tools
	// use to say why) is true. No section, a valid section and an empty well-formed section are fine. Inputs: an XUASTC LDR 12x12 file (it has the
	// DeblockFilterID key) and an ETC1S file with a user key (the encoder always writes BasisULibVers, so every new file has a section; no_section
	// removes it, like a file from before v2.20). Each mutant gets its
	// KV CRC-16 (unless the case is about it), data CRC-16 and header CRC-16 recomputed, so the KV section is the only thing wrong with it.
	// corrupt/basis_kv/<file>/<case>.
	static bytes kv_encode(basis_tex_format fmt, bool user_key, const key_value_vec* pExtra_keys = nullptr, bool* pEncode_failed = nullptr)
	{
		basisu::job_pool jpool(2);
		basisu::basis_compressor_params params;
		params.set_format_mode_and_quality_effort(fmt, (fmt == basis_tex_format::cETC1S) ? 75 : -1, 2);
		params.set_srgb_options(false);
		params.m_status_output = false;
		params.m_multithreading = true;
		params.m_pJob_pool = &jpool;
		basisu::image img(37, 29);
		for (uint32_t y = 0; y < img.get_height(); y++)
			for (uint32_t x = 0; x < img.get_width(); x++)
				img(x, y).set((uint8_t)(x * 7), (uint8_t)(y * 9), (uint8_t)((x + y) * 3), 255);
		params.m_source_images.push_back(img);
		if (user_key)
		{
			basist::key_value kv;
			const char* pKey = "api_test_key";
			kv.m_key.append(reinterpret_cast<const uint8_t*>(pKey), strlen(pKey) + 1);
			const char* pVal = "value";
			kv.m_value.append(reinterpret_cast<const uint8_t*>(pVal), strlen(pVal) + 1);
			params.m_key_values.push_back(kv);
		}
		if (pExtra_keys)
			params.m_key_values.append(*pExtra_keys);
		basisu::basis_compressor comp;
		if (pEncode_failed)
			*pEncode_failed = false;
		if ((!comp.init(params)) || (comp.process() != basisu::basis_compressor::cECSuccess))
		{
			if (pEncode_failed)
				*pEncode_failed = true;
			return bytes();
		}
		return comp.get_output_basis_file();
	}

	// Recomputes the KV section's CRC-16 (if fix_kv_crc and the section fits), then the data and header CRC-16s.
	static void kv_fixup(bytes& d, bool fix_kv_crc)
	{
		basis_file_header* pHdr = reinterpret_cast<basis_file_header*>(d.data());
		const uint64_t ofs = pHdr->m_extended_file_ofs, size = pHdr->m_extended_file_size;
		if ((fix_kv_crc) && (size >= sizeof(basis_key_value_data_header)) && (ofs >= sizeof(basis_file_header)) && ((ofs + size) <= d.size()))
		{
			basis_key_value_data_header* pKV = reinterpret_cast<basis_key_value_data_header*>(d.data() + ofs);
			pKV->m_crc16 = basist::crc16(d.data() + ofs + sizeof(basis_key_value_data_header), (size_t)(size - sizeof(basis_key_value_data_header)), 0);
		}
		if ((uint64_t)pHdr->m_data_size + sizeof(basis_file_header) <= d.size())
			pHdr->m_data_crc16 = basist::crc16(d.data() + sizeof(basis_file_header), pHdr->m_data_size, 0);
		pHdr->m_header_crc16 = basist::crc16(&pHdr->m_data_size, sizeof(basis_file_header) - BASISU_OFFSETOF(basis_file_header, m_data_size), 0);
	}

	// The file must be fully valid: every check passes, the key/values read back, and level 0 transcodes to RGBA32.
	static void kv_expect_valid(const bytes& d, uint32_t expect_entries, uint32_t expect_deblock_index)
	{
		const uint8_t* p = d.data();
		const uint32_t n = d.size_u32();
		basisu_transcoder t;
		basisu_file_info fi;
		key_value_vec kvs;
		uint32_t idx = 0xFFFF;
		if (!t.validate_header(p, n))
			case_fail("validate_header() rejected a valid file");
		if (!t.validate_file_checksums(p, n, true))
			case_fail("validate_file_checksums() rejected a valid file");
		if (!t.get_file_info(p, n, fi))
			case_fail("get_file_info() rejected a valid file");
		if ((!t.get_key_values(p, n, kvs)) || (kvs.size() != expect_entries))
			case_fail("get_key_values() failed or returned %u entries (expected %u)", (uint32_t)kvs.size(), expect_entries);
		if ((!t.get_deblocking_filter_index(p, n, idx)) || (idx != expect_deblock_index))
			case_fail("get_deblocking_filter_index() failed or returned %u (expected %u)", idx, expect_deblock_index);
		if (basisu::basis_file_has_malformed_key_values(p, n))
			case_fail("basis_file_has_malformed_key_values() is true for a valid file");
		const basis_tex_format fmt = t.get_basis_tex_format(p, n);
		if ((basis_tex_format_is_xuastc_ldr(fmt)) && (t.will_deblock(p, n, RGBA32, 0) != (expect_deblock_index != 0)))
			case_fail("will_deblock(RGBA32, 0) isn't %d", expect_deblock_index != 0);
		uint32_t w = 0, h = 0, blocks = 0;
		if ((!t.start_transcoding(p, n)) || (!t.get_image_level_desc(p, n, 0, 0, w, h, blocks)))
		{
			case_fail("start_transcoding() rejected a valid file");
			return;
		}
		bytes out((size_t)w * h * 4);
		if (!t.transcode_image_level(p, n, 0, 0, out.data(), w * h, RGBA32))
			case_fail("transcode_image_level() failed on a valid file");
	}

	// The file is malformed (only its KV section): every check must reject it, with no caller-error record (it's a data error).
	static void kv_expect_rejected(const bytes& d)
	{
		const uint8_t* p = d.data();
		const uint32_t n = d.size_u32();
		basisu_transcoder t;
		basisu_file_info fi;
		key_value_vec kvs;
		uint32_t idx = 0xFFFF;
		if (!t.get_total_images(p, n))
			case_fail("the mutant's header fails the quick checks (the test broke more than the KV section)");
		if (t.validate_header(p, n))
			case_fail("validate_header() accepted a malformed KV section");
		if (t.validate_file_checksums(p, n, true))
			case_fail("validate_file_checksums() accepted a malformed KV section");
		if (t.get_file_info(p, n, fi))
			case_fail("get_file_info() accepted a malformed KV section");
		if ((t.get_key_values(p, n, kvs)) || (kvs.size()))
			case_fail("get_key_values() accepted a malformed KV section (or returned entries)");
		if ((t.get_deblocking_filter_index(p, n, idx)) || (idx != 0))
			case_fail("get_deblocking_filter_index() accepted a malformed KV section (or set index %u)", idx);
		for (uint32_t flags : { 0u, (uint32_t)cDecodeFlagsForceDeblockFiltering, (uint32_t)cDecodeFlagsNoDeblockFiltering })
			for (transcoder_texture_format f : { RGBA32, transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, transcoder_texture_format::cTFBC7_RGBA })
				if (t.will_deblock(p, n, f, flags))
					case_fail("will_deblock(%s, flags %u) is true for a malformed file", fmt_name(f), flags);
		if (!basisu::basis_file_has_malformed_key_values(p, n))
			case_fail("basis_file_has_malformed_key_values() is false");
		if (t.start_transcoding(p, n))
			case_fail("start_transcoding() accepted a malformed KV section");
		// A failed start_transcoding() leaves the object unusable for transcoding (transcode_image_level() would be a caller error), and the same
		// object must still work on a valid file afterwards: the callers check that with kv_expect_valid() on fresh objects.
	}

	// corrupt/basis_kv/entry_cap: basist::BASISU_MAX_KEY_VALUE_ENTRIES (4096, owner 2026-11-26). ETC1S files with n user keys (the first,
	// "api_cap_split", has a 32 byte value) plus the encoder's BasisULibVers. split: the first entry (50 bytes) is rewritten in place as two
	// entries of the same total size ("a" with no value, "b" with 38 bytes), so the count goes up by one with nothing else moved. 4094 user keys
	// + 1 = 4095, split = 4096: valid (the control); 4095 + 1 = 4096: valid, split = 4097: rejected as malformed (no assert). Encoder side
	// (Release only: its caller-error assert(0) is not hooked): 4096 user keys + BasisULibVers = 4097 entries fail the encode.
	static void basis_kv_cap_cases()
	{
		const auto make_keys = [](uint32_t n) -> key_value_vec
		{
			key_value_vec kvs;
			for (uint32_t i = 0; i < n; i++)
			{
				const std::string k = i ? basisu::string_format("key%05u", i) : std::string("api_cap_split");
				const std::string v = i ? std::string("v") : std::string(32, 'x');
				basist::key_value kv;
				kv.m_key.append(reinterpret_cast<const uint8_t*>(k.c_str()), k.size() + 1);
				kv.m_value.append(reinterpret_cast<const uint8_t*>(v.data()), v.size());
				kvs.push_back(kv);
			}
			return kvs;
		};
		// Splits the first entry in two (see above). False if the file doesn't look as expected.
		const auto split_first = [](bytes& d) -> bool
		{
			basis_file_header* pHdr = reinterpret_cast<basis_file_header*>(d.data());
			const uint32_t ext_ofs = pHdr->m_extended_file_ofs;
			const uint32_t e = ext_ofs + (uint32_t)sizeof(basis_key_value_data_header);
			if ((!pHdr->m_extended_file_size) || ((uint64_t)e + 50 > d.size()) || (d[e] != 13) || (d[e + 1] != 32) || memcmp(&d[e + 5], "api_cap_split", 13))
				return false;
			uint8_t* p = &d[e];
			p[0] = 1; p[1] = 0; p[2] = 0; p[3] = 0; p[4] = 0; p[5] = 'a';
			p[6] = 1; p[7] = 38; p[8] = 0; p[9] = 0; p[10] = 0; p[11] = 'b';
			memset(p + 12, 'y', 38);
			basis_key_value_data_header* pKV = reinterpret_cast<basis_key_value_data_header*>(d.data() + ext_ofs);
			pKV->m_num = (uint32_t)pKV->m_num + 1;
			kv_fixup(d, true);
			return true;
		};

		const uint32_t cap = basist::BASISU_MAX_KEY_VALUE_ENTRIES;
		for (uint32_t user : { cap - 2, cap - 1 })
		{
			const key_value_vec keys(make_keys(user));
			const bytes orig = kv_encode(basis_tex_format::cETC1S, false, &keys);
			if (orig.empty())
			{
				setup_fail("corrupt/basis_kv/entry_cap: encoding %u user keys failed", user);
				continue;
			}
			if (case_begin("corrupt/basis_kv/entry_cap/encoded_%u", user + 1))
			{
				kv_expect_valid(orig, user + 1, 0);
				case_end();
			}
			if (case_begin("corrupt/basis_kv/entry_cap/split_%u", user + 2))
			{
				bytes d(orig);
				if (!split_first(d))
					case_fail("the encoder didn't write the first key where expected");
				else if (user + 2 <= cap)
					kv_expect_valid(d, user + 2, 0);
				else
					kv_expect_rejected(d);
				case_end();
			}
		}

		if (case_begin("corrupt/basis_kv/entry_cap/encoder_rejects_%u", cap + 1))
		{
			if (!g_release)
				case_skip("Debug: the encoder's caller-error assert(0) isn't hooked");
			else
			{
				const key_value_vec keys(make_keys(cap));
				bool failed = false;
				const bytes d = kv_encode(basis_tex_format::cETC1S, false, &keys, &failed);
				if ((!failed) || d.size())
					case_fail("the encoder wrote a .basis file with %u key/value entries", cap + 1);
			}
			case_end();
		}

		// KTX2 writer (create_ktx2_file()): a 16x16 UASTC LDR 4x4 KTX2 without supercompression gets KTXwriter, and the 0x7F alignment padding key
		// when its KVD doesn't end 16-byte aligned; the writer keeps that key's slot free whether it's needed or not. So cap - 2 caller keys
		// always encode and open (4095 or 4096 entries), and cap - 1 caller keys (which pass the .basis check: + BasisULibVers = cap) always fail
		// in create_ktx2_file(), at each of 4 lengths of one key (so the KVD size steps through 4 bytes mod 16 and the padding key is needed in
		// some of them). The failing half is Release only (the encoder's caller-error assert(0) isn't hooked).
		const auto ktx2_encode = [&](uint32_t num_keys, uint32_t key_len, basisu::basis_compressor::error_code& ec) -> bytes
		{
			key_value_vec kvs;
			for (uint32_t i = 0; i < num_keys; i++)
			{
				const std::string k = i ? basisu::string_format("key%05u", i) : std::string(key_len, 'A');
				basist::key_value kv;
				kv.m_key.append(reinterpret_cast<const uint8_t*>(k.c_str()), k.size() + 1);
				kv.m_value.push_back((uint8_t)'v');
				kvs.push_back(kv);
			}
			basisu::job_pool jpool(2);
			basisu::basis_compressor_params params;
			params.set_format_mode_and_quality_effort(basis_tex_format::cUASTC_LDR_4x4, -1, 0);
			params.set_srgb_options(false);
			params.m_status_output = false;
			params.m_create_ktx2_file = true;
			params.m_ktx2_uastc_supercompression = basist::KTX2_SS_NONE;
			params.m_multithreading = true;
			params.m_pJob_pool = &jpool;
			basisu::image img(16, 16);
			for (uint32_t y = 0; y < 16; y++)
				for (uint32_t x = 0; x < 16; x++)
					img(x, y).set((uint8_t)(x * 16), (uint8_t)(y * 16), 128, 255);
			params.m_source_images.push_back(img);
			params.m_key_values = kvs;
			basisu::basis_compressor comp;
			ec = basisu::basis_compressor::cECFailedInitializing;
			if (!comp.init(params))
				return bytes();
			ec = comp.process();
			return (ec == basisu::basis_compressor::cECSuccess) ? comp.get_output_ktx2_file() : bytes();
		};
		if (case_begin("corrupt/basis_kv/entry_cap/ktx2_writer_%u_keys", cap - 2))
		{
			bool padded = false, unpadded = false;
			for (uint32_t key_len = 1; key_len <= 4; key_len++)
			{
				basisu::basis_compressor::error_code ec;
				const bytes f = ktx2_encode(cap - 2, key_len, ec);
				ktx2_transcoder t;
				if (f.empty())
					case_fail("key length %u: the encode failed (error %d)", key_len, (int)ec);
				else if (!t.init(f.data(), f.size_u32()))
					case_fail("key length %u: ktx2_transcoder rejected the file the encoder wrote", key_len);
				else if (t.get_key_values().size() == cap)
					padded = true;
				else if (t.get_key_values().size() == cap - 1)
					unpadded = true;
				else
					case_fail("key length %u: %u key/value entries (expected %u or %u)", key_len, t.get_key_values().size_u32(), cap - 1, cap);
			}
			if (!padded || !unpadded)
				case_fail("the 4 key lengths didn't give both a padded and an unpadded KVD (the test no longer covers the padding key)");
			case_end();
		}
		if (case_begin("corrupt/basis_kv/entry_cap/ktx2_writer_rejects_%u_keys", cap - 1))
		{
			if (!g_release)
				case_skip("Debug: the encoder's caller-error assert(0) isn't hooked");
			else
			{
				for (uint32_t key_len = 1; key_len <= 4; key_len++)
				{
					basisu::basis_compressor::error_code ec;
					const bytes f = ktx2_encode(cap - 1, key_len, ec);
					if (ec != basisu::basis_compressor::cECFailedCreateKTX2File)
						case_fail("key length %u: error %d, expected cECFailedCreateKTX2File (%u bytes written)", key_len, (int)ec, f.size_u32());
				}
			}
			case_end();
		}
	}

	static void basis_kv_cases()
	{
		if (!group_enabled("corrupt"))
			return;

		basis_kv_cap_cases();

		// find_slice() returns -1 (not slice 0) for a file whose header fails the quick checks: a .basis truncated to 40 bytes. Control: the
		// full file finds slice 0.
		if (case_begin("corrupt/basis_find_slice/truncated_40"))
		{
			const bytes f = kv_encode(basis_tex_format::cETC1S, false);
			basisu_transcoder t;
			if (f.size() < 80)
				case_fail("the ETC1S encode failed");
			else if (t.find_slice(f.data(), f.size_u32(), 0, 0, false) != 0)
				case_fail("control: find_slice() didn't find slice 0 in the full file");
			else
			{
				bytes d(40);
				memcpy(d.data(), f.data(), 40);
				const int s = t.find_slice(d.data(), d.size_u32(), 0, 0, false);
				if (s != -1)
					case_fail("find_slice() returned %d for a file truncated to 40 bytes (expected -1)", s);
			}
			case_end();
		}

		struct kv_input { const char* m_name; basis_tex_format m_fmt; bool m_user_key; uint32_t m_deblock; };
		static const kv_input s_inputs[] =
		{
			{ "xuastc12x12_37x29", basis_tex_format::cXUASTC_LDR_12x12, false, 1 },
			{ "etc1s_key_37x29", basis_tex_format::cETC1S, true, 0 },
		};

		for (const kv_input& ki : s_inputs)
		{
			const bytes orig = kv_encode(ki.m_fmt, ki.m_user_key);
			if (orig.empty())
			{
				setup_fail("corrupt/basis_kv: encoding %s failed", ki.m_name);
				continue;
			}
			const basis_file_header* pOrigHdr = reinterpret_cast<const basis_file_header*>(orig.data());
			const uint32_t ext_ofs = pOrigHdr->m_extended_file_ofs, ext_size = pOrigHdr->m_extended_file_size;
			basisu_transcoder t0;
			key_value_vec orig_kvs;
			t0.get_key_values(orig.data(), orig.size_u32(), orig_kvs);

			if (case_begin("corrupt/basis_kv/%s/valid", ki.m_name))
			{
				// The encoder always writes a section (BasisULibVers, plus the file's other keys).
				if ((!ext_size) || (orig_kvs.size() < (1u + (ki.m_user_key ? 1u : 0u) + (ki.m_deblock ? 1u : 0u))))
					case_fail("the encoder wrote no key/value section, or too few keys (%u)", (uint32_t)orig_kvs.size());
				kv_expect_valid(orig, orig_kvs.size_u32(), ki.m_deblock);
				case_end();
			}

			if (!ext_size)
				continue;

			// The section removed (offset and size 0): a valid file without keys (XUASTC: no DeblockFilterID, so no deblocking by default).
			if (case_begin("corrupt/basis_kv/%s/no_section", ki.m_name))
			{
				bytes d(orig);
				basis_file_header* pHdr = reinterpret_cast<basis_file_header*>(d.data());
				pHdr->m_extended_file_ofs = 0;
				pHdr->m_extended_file_size = 0;
				kv_fixup(d, false);
				kv_expect_valid(d, 0, 0);
				case_end();
			}

			// An empty, well formed section (0 entries, just the header, its CRC-16 over 0 bytes): valid, no keys.
			if (case_begin("corrupt/basis_kv/%s/empty_section", ki.m_name))
			{
				bytes d(orig);
				basis_file_header* pHdr = reinterpret_cast<basis_file_header*>(d.data());
				pHdr->m_extended_file_size = (uint32_t)sizeof(basis_key_value_data_header);
				reinterpret_cast<basis_key_value_data_header*>(d.data() + ext_ofs)->m_num = 0;
				kv_fixup(d, true);
				kv_expect_valid(d, 0, 0);
				case_end();
			}

			struct mutation { const char* m_name; std::function<void(bytes&)> m_fn; bool m_fix_kv_crc; };
			const uint32_t n = orig.size_u32();
			auto hdr = [](bytes& d) { return reinterpret_cast<basis_file_header*>(d.data()); };
			auto kvh = [ext_ofs](bytes& d) { return reinterpret_cast<basis_key_value_data_header*>(d.data() + ext_ofs); };
			const uint32_t first_entry = ext_ofs + (uint32_t)sizeof(basis_key_value_data_header);
			const std::vector<mutation> muts =
			{
				// Size: smaller than the KV header, one byte short (the last entry is truncated), past the end of the file.
				{ "size_lt_header",		[&](bytes& d) { hdr(d)->m_extended_file_size = (uint32_t)sizeof(basis_key_value_data_header) - 1; }, true },
				{ "size_minus_1",		[&](bytes& d) { hdr(d)->m_extended_file_size = ext_size - 1; }, true },
				{ "size_past_end",		[&](bytes& d) { hdr(d)->m_extended_file_size = n - ext_ofs + 1; }, true },
				{ "size_huge",			[&](bytes& d) { hdr(d)->m_extended_file_size = 0xFFFFFFFFu; }, true },
				// Offset: inside the header, at the end of the file, wrapping.
				{ "ofs_zero",			[&](bytes& d) { hdr(d)->m_extended_file_ofs = 0; }, false },
				{ "ofs_in_header",		[&](bytes& d) { hdr(d)->m_extended_file_ofs = (uint32_t)sizeof(basis_file_header) - 1; }, false },
				{ "ofs_at_end",			[&](bytes& d) { hdr(d)->m_extended_file_ofs = n; }, false },
				{ "ofs_wrap",			[&](bytes& d) { hdr(d)->m_extended_file_ofs = 0xFFFFFFFFu - 2; }, false },
				// The KV header: signature, CRC-16.
				{ "bad_sig",			[&](bytes& d) { kvh(d)->m_sig = cBASISKVDataSig ^ 1; }, true },
				{ "bad_crc",			[&](bytes& d) { kvh(d)->m_crc16 = (uint16_t)(kvh(d)->m_crc16 ^ 0x5A5A); }, false },
				// Entries: one more than the section holds (truncated entries), one fewer (bytes after the last entry), a huge count, an empty key,
				// a key with a 0 byte, a value size past the section, a key size past the section.
				{ "num_plus_1",			[&](bytes& d) { kvh(d)->m_num = (uint32_t)kvh(d)->m_num + 1; }, true },
				{ "num_minus_1",		[&](bytes& d) { kvh(d)->m_num = (uint32_t)kvh(d)->m_num - 1; }, true },
				{ "num_huge",			[&](bytes& d) { kvh(d)->m_num = 0xFFFFFFFFu; }, true },
				{ "empty_key",			[&](bytes& d) { d[first_entry] = 0; }, true },
				{ "key_has_zero",		[&](bytes& d) { d[first_entry + 5] = 0; }, true },
				{ "val_size_past_end",	[&](bytes& d) { d[first_entry + 1] = 0xFF; d[first_entry + 2] = 0xFF; }, true },
				{ "key_size_past_end",	[&](bytes& d) { d[first_entry] = 0xFF; }, true },
				// A truncated file: the section's end is past the end of the data (the header and slice descs still fit).
				{ "file_truncated",		[&](bytes& d) { d.resize(ext_ofs + ext_size - 1); }, true },
			};
			for (const mutation& m : muts)
			{
				if (!case_begin("corrupt/basis_kv/%s/%s", ki.m_name, m.m_name))
					continue;
				bytes d(orig);
				m.m_fn(d);
				// file_truncated: the encoder puts the KV section right after the header, so the slice descs and slices are gone too: the file
				// must be rejected, but not necessarily for its KV section (no kv_expect_rejected() and its "only the KV section is wrong" checks).
				const bool truncated = (d.size() != orig.size());
				if (!truncated)
					kv_fixup(d, m.m_fix_kv_crc);
				if (truncated)
				{
					basisu_transcoder t;
					basisu_file_info fi;
					if ((t.validate_header(d.data(), d.size_u32())) || (t.get_file_info(d.data(), d.size_u32(), fi)) || (t.start_transcoding(d.data(), d.size_u32())))
						case_fail("a file truncated inside its KV section was accepted");
				}
				else
					kv_expect_rejected(d);
				case_end();
			}
		}
	}

	void check_corrupt()
	{
		basis_kv_cases();

		for (const input& in : g_inputs)
		{
			if ((!g_opts.full()) && (in.m_thread_input))
				continue;
			const uint32_t n = in.m_data.size_u32();

			// Truncations: inside the header, and at a few fractions of the file. Each copy is an exact-size allocation (ASan sees overreads).
			for (uint32_t size : { 16u, 80u, n / 4, n / 2, (n * 3) / 4, n - 1 })
			{
				if ((!size) || (size >= n) || (!case_begin("corrupt/%s/truncate_%u", name(in), size)))
					continue;
				bytes d(size);
				memcpy(d.data(), in.m_data.data(), size);
				corrupt_objs objs;
				probe(in.m_kind, d, objs);
				case_end();
			}

			// A few flipped bytes per copy.
			uint32_t seed = 0x1234567u;
			for (char ch : in.m_name)
				seed = seed * 31 + (uint8_t)ch;
			const uint32_t total_mutants = g_opts.full() ? 48 : 8;
			for (uint32_t m = 0; m < total_mutants; m++)
			{
				bytes d(in.m_data);
				const uint32_t flips = 1 + next_rand(seed) % 4;
				for (uint32_t i = 0; i < flips; i++)
				{
					const uint32_t pos = next_rand(seed) % n;
					d[pos] ^= (uint8_t)(1 + next_rand(seed) % 255);
				}
				if (!case_begin("corrupt/%s/flip_%u", name(in), m))
					continue;
				corrupt_objs objs;
				probe(in.m_kind, d, objs);
				case_end();
			}

			// --quick: level_wrap_end of one ETC1S and one UASTC Zstd file only.
			const bool wrap_quick = (in.m_name == "etc1s_mips_64x64.ktx2") || (in.m_name == "uastc_zstd_64x64.ktx2");
			for (int to_end = 1; (in.m_kind == container::cKTX2) && ((g_opts.full()) || (wrap_quick)) && (to_end >= (g_opts.full() ? 0 : 1)); to_end--)
			{
				if (!case_begin("corrupt/%s/level_wrap_%s", name(in), to_end ? "end" : "max"))
					continue;
				level_wrap(in, to_end != 0);
				case_end();
			}

			// .basis: a header m_tex_format that isn't a .basis format (34..255) must be rejected when the file is opened (file data: false, no
			// assert), even with a correct header CRC16. Before this check, start_transcoding() succeeded and get_basis_tex_format() returned it.
			if ((in.m_kind == container::cBasis) && (case_begin("corrupt/%s/bad_tex_format", name(in))))
			{
				basisu_transcoder t;
				if ((!t.validate_header(in.m_data.data(), n)) || (!t.start_transcoding(in.m_data.data(), n)))
					case_fail("the unmodified file was rejected");
				for (uint32_t v = (uint32_t)basis_tex_format::cBC1; v <= 255; v++)
				{
					bytes d(in.m_data);
					basis_file_header* pHdr = reinterpret_cast<basis_file_header*>(d.data());
					pHdr->m_tex_format = v;
					pHdr->m_header_crc16 = basist::crc16(&pHdr->m_data_size, sizeof(basis_file_header) - BASISU_OFFSETOF(basis_file_header, m_data_size), 0);
					basisu_file_info fi;
					if ((t.validate_header(d.data(), n)) || (t.start_transcoding(d.data(), n)) || (t.get_file_info(d.data(), n, fi)) || (t.get_total_images(d.data(), n)))
					{
						case_fail("tex format %u was accepted", v);
						break;
					}
				}
				case_end();
			}

			if (g_opts.full())
				mutants(in);
		}

		// DDS BC7 with reserved-mode blocks (first byte 0, no texels): every supported target must succeed (ASTC 4x4 used to fail and assert
		// in fast_pack_astc()), with the reserved blocks decoded as transparent black (they used to re-encode uninitialized texels).
		if (case_begin("corrupt/dds_bc7_reserved_mode"))
		{
			const input* pIn = find_input("uastc_61x37_bc7.dds");
			basist::dds_transcoder d0;
			basist::dds_transcoder::slice_desc sd;
			if ((!pIn) || (!d0.init(pIn->m_data.data(), pIn->m_data.size_u32())) || (!d0.get_slice_desc(sd, 0, 0, 0)))
				case_fail("the BC7 DDS input is missing or didn't open");
			else
			{
				bytes d(pIn->m_data);
				for (uint32_t b = 0; b < sd.m_num_blocks_x * sd.m_num_blocks_y; b += 3)
					memset(d.data() + sd.m_ofs + (uint64_t)b * 16, 0, 16);	// every third block reserved (all-zero block)
				basist::dds_transcoder t;
				if ((!t.init(d.data(), d.size_u32())) || (!t.start_transcoding()))
					case_fail("the modified DDS didn't open");
				for (uint32_t f = 0; f < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats; f++)
				{
					const transcoder_texture_format fmt = (transcoder_texture_format)f;
					if (!t.is_transcode_format_supported(fmt))
						continue;
					const bool unc = basis_transcoder_format_is_uncompressed(fmt);
					const uint32_t units = unc ? (sd.m_width * sd.m_height) : (sd.m_num_blocks_x * sd.m_num_blocks_y);
					bytes a((size_t)units * basis_get_bytes_per_block_or_pixel(fmt)), b(a.size());
					memset(a.data(), 0x00, a.size());
					memset(b.data(), 0xFF, b.size());
					if ((!t.transcode_image_level(0, 0, 0, a.data(), units, fmt)) || (!t.transcode_image_level(0, 0, 0, b.data(), units, fmt)))
						case_fail("%s: transcode failed", fmt_name(fmt));
					else if (!same(a, b))
						case_fail("%s: output isn't deterministic", fmt_name(fmt));
					else if (fmt == RGBA32)
					{
						// Block 0 is reserved: its 4x4 texels must be (0,0,0,0).
						for (uint32_t y = 0; y < 4; y++)
							for (uint32_t x = 0; x < 4; x++)
								for (uint32_t c = 0; c < 4; c++)
									if (a[((size_t)y * sd.m_width + x) * 4 + c])
									{
										case_fail("RGBA32: reserved block texel (%u,%u) isn't transparent black", x, y);
										x = y = 4; c = 4;
									}
					}
				}
			}
			case_end();
		}

		// P2-5: Malformed/corrupt XUASTC LDR stream scalar-vs-SIMD parity at the public validation boundary.
		// Mutated streams (truncations, whole-file flips, payload-tail flips, and --full header mutants) are decoded
		// through fresh basisu_transcoder / ktx2_transcoder instances with SIMD OFF vs SIMD ON: status codes must match,
		// guard bytes must stay untouched, and whenever transcode succeeds the RGBA32 output must be bit-identical.
		if (case_begin("corrupt/xuastc_simd_parity"))
		{
#if BASISD_SUPPORT_XUASTC
			const bool simd_ok = (mip_internal_simd_kind() != 0) && basist::basisu_transcoder_is_simd_available();
			simd_restore_guard sguard(false);

			auto run_once = [](container kind, const bytes& d, bool use_simd, bool& out_started, bool& out_transcoded, bytes& out_rgba, bool& out_guard_ok)
			{
				out_started = false;
				out_transcoded = false;
				out_guard_ok = true;
				out_rgba.clear();
				transcoder_internal_set_simd(use_simd);
				const uint8_t* pData = d.data();
				const uint32_t sz = d.size_u32();
				const uint32_t kMaxDim = 4096u;
				const uint64_t kMaxPixels = 4ull * 1024ull * 1024ull;

				if (kind == container::cBasis)
				{
					basisu_transcoder t;
					uint32_t w = 0, h = 0, total_blocks = 0;
					if (!t.validate_header(pData, sz) || !t.start_transcoding(pData, sz) ||
						!t.get_total_images(pData, sz) || !t.get_total_image_levels(pData, sz, 0) ||
						!t.get_image_level_desc(pData, sz, 0, 0, w, h, total_blocks))
						return;
					out_started = true;
					if (!fmt_ok(t.get_basis_tex_format(pData, sz), RGBA32))
						return;
					if (!w || !h || (w > kMaxDim) || (h > kMaxDim) || ((uint64_t)w * h > kMaxPixels))
						return;
					const uint32_t units = out_units(RGBA32, w, h);
					guarded g;
					g.init((size_t)units * unit_bytes(RGBA32), use_simd ? 0xA5u : 0x5Au);
					out_transcoded = t.transcode_image_level(pData, sz, 0, 0, g.data(), units, RGBA32);
					out_guard_ok = g.guard_ok();
					if (out_transcoded)
						out_rgba = g.payload();
				}
				else if (kind == container::cKTX2)
				{
					ktx2_transcoder t;
					ktx2_image_level_info info = {};
					if (!t.init(pData, sz) || !t.start_transcoding() || !t.get_levels() || !t.get_image_level_info(info, 0, 0, 0))
						return;
					out_started = true;
					if (!fmt_ok(t.get_basis_tex_format(), RGBA32))
						return;
					const uint32_t w = info.m_orig_width, h = info.m_orig_height;
					if (!w || !h || (w > kMaxDim) || (h > kMaxDim) || ((uint64_t)w * h > kMaxPixels))
						return;
					const uint32_t units = out_units(RGBA32, w, h);
					guarded g;
					g.init((size_t)units * unit_bytes(RGBA32), use_simd ? 0xA5u : 0x5Au);
					out_transcoded = t.transcode_image_level(0, 0, 0, g.data(), units, RGBA32);
					out_guard_ok = g.guard_ok();
					if (out_transcoded)
						out_rgba = g.payload();
				}
			};

			auto check_buf = [&](const char* in_name, container kind, const char* tag, uint32_t id, const bytes& d, bool require_simd_hook)
			{
				bool st_sc = false, tc_sc = false, gd_sc = true;
				bytes out_sc;
				transcoder_internal_reset_astc_dec_simd_calls();
				run_once(kind, d, false, st_sc, tc_sc, out_sc, gd_sc);
				const uint64_t hook_sc = transcoder_internal_astc_dec_simd_total_calls();
				if (!gd_sc)
				{
					case_fail("%s %s#%u: scalar transcode clobbered guard bytes", in_name, tag, id);
					return;
				}
				if (hook_sc != 0u)
				{
					case_fail("%s %s#%u: ASTC dec SIMD hook fired %llu times with SIMD OFF", in_name, tag, id, (unsigned long long)hook_sc);
					return;
				}

				if (simd_ok)
				{
					bool st_si = false, tc_si = false, gd_si = true;
					bytes out_si;
					transcoder_internal_reset_astc_dec_simd_calls();
					run_once(kind, d, true, st_si, tc_si, out_si, gd_si);
					const uint64_t hook_si = transcoder_internal_astc_dec_simd_total_calls();
					if (!gd_si)
					{
						case_fail("%s %s#%u: SIMD transcode clobbered guard bytes", in_name, tag, id);
						return;
					}
					if ((st_sc != st_si) || (tc_sc != tc_si))
					{
						case_fail("%s %s#%u: scalar vs SIMD status mismatch (started %d/%d, transcoded %d/%d)",
							in_name, tag, id, (int)st_sc, (int)st_si, (int)tc_sc, (int)tc_si);
						return;
					}
					if (tc_sc && !same(out_sc, out_si))
					{
						case_fail("%s %s#%u: scalar vs SIMD RGBA32 output mismatch on accepted stream", in_name, tag, id);
						return;
					}
					if (require_simd_hook && tc_si && (hook_si == 0u))
					{
						case_fail("%s %s#%u: control SIMD transcode succeeded with 0 ASTC dec SIMD hook calls", in_name, tag, id);
						return;
					}
				}
			};

			uint32_t xuastc_inputs_tested = 0;
			for (const input& in : g_inputs)
			{
				if (case_failed())
					break;
				if (!basis_tex_format_is_xuastc_ldr(in.m_fmt) || (in.m_kind == container::cDDS))
					continue;
				if (!g_opts.full() && in.m_thread_input)
					continue;
				const uint32_t n = in.m_data.size_u32();
				if (n < 32u)
					continue;
				xuastc_inputs_tested++;

				// 1. Control unmodified input (verifies SIMD hook genuinely fires on valid XUASTC RGBA32 transcode).
				check_buf(name(in), in.m_kind, "ctrl", 0u, in.m_data, true);

				// 2. Exact-size truncations.
				for (uint32_t size : { 16u, 80u, n / 4u, n / 2u, (n * 3u) / 4u, n - 1u })
				{
					if (case_failed() || !size || (size >= n))
						continue;
					bytes d(size);
					memcpy(d.data(), in.m_data.data(), size);
					check_buf(name(in), in.m_kind, "trunc", size, d, false);
				}

				// 3. Whole-file random byte flips + payload-region (second half) random byte flips.
				uint32_t seed = 0xA57C51ADu ^ g_opts.m_seed;
				for (char ch : in.m_name)
					seed = seed * 31u + (uint8_t)ch;
				seed |= 1u;

				const uint32_t n_whole = g_opts.full() ? 24u : 8u;
				for (uint32_t m = 0; (m < n_whole) && !case_failed(); m++)
				{
					bytes d(in.m_data);
					const uint32_t flips = 1u + next_rand(seed) % 4u;
					for (uint32_t i = 0; i < flips; i++)
					{
						const uint32_t pos = next_rand(seed) % n;
						d[pos] ^= (uint8_t)(1u + next_rand(seed) % 255u);
					}
					check_buf(name(in), in.m_kind, "flip", m, d, false);
				}

				const uint32_t pay_start = n / 2u;
				const uint32_t pay_len = n - pay_start;
				const uint32_t n_pay = g_opts.full() ? 64u : 16u;
				for (uint32_t m = 0; (m < n_pay) && !case_failed(); m++)
				{
					bytes d(in.m_data);
					const uint32_t flips = 1u + next_rand(seed) % 3u;
					for (uint32_t i = 0; i < flips; i++)
					{
						const uint32_t pos = pay_start + (next_rand(seed) % pay_len);
						d[pos] ^= (uint8_t)(1u + next_rand(seed) % 255u);
					}
					check_buf(name(in), in.m_kind, "payload_flip", m, d, false);
				}

				// 4. --full: header field mutants.
				if (g_opts.full())
				{
					for (uint32_t k = 0; (k < 8u) && !case_failed(); k++)
					{
						std::string edits;
						const bytes d = make_mutant(in, k, edits);
						check_buf(name(in), in.m_kind, "mut", k, d, false);
					}
				}
			}
			if (!case_failed() && (xuastc_inputs_tested == 0u))
				case_fail("corrupt/xuastc_simd_parity: no XUASTC LDR inputs were tested");
#else
			case_skip("BASISD_SUPPORT_XUASTC=0");
#endif
			case_end();
		}

		// --extended: the mutants of the 128x128 seed files.
		for (const input& in : g_ext_inputs)
			xmutants(in);
	}
	// ---------------------------------------------------------------------------------------------------------------------------------------
	// Group mips: user-supplied mipmap levels (basisu::basis_compressor_params::m_source_mipmap_images) get the same per-image source processing as
	// level 0, through the C++ API (the C API doesn't expose these settings):
	// - mips/renormalize: m_renormalize renormalizes the supplied levels too (every decoded texel of every level is a unit vector).
	// - mips/no_alpha_check: m_check_for_alpha off forces the supplied levels' alpha to 255 too (ETC1S: no alpha slices, opaque output).
	// - mips/resample_rejected: resampling only resizes level 0, so it can't be combined with supplied levels (process() fails).
	// - mips/wrap_default: generated mips clamp by default (m_mip_wrapping defaults to false): a default encode equals an explicit
	//   m_mip_wrapping = false encode, and m_mip_wrapping = true changes the output.
	// ---------------------------------------------------------------------------------------------------------------------------------------
	static basisu::image mips_test_image(uint32_t w, uint32_t h, uint32_t level, bool short_normals, bool with_alpha)
	{
		basisu::image img(w, h);
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++)
			{
				// A smooth normal field; short_normals scales the vectors to about 0.6 of unit length.
				const float a = (float)(x + level * 3) * 0.37f, b = (float)(y + level * 5) * 0.29f;
				float vx = cosf(a) * 0.5f, vy = sinf(b) * 0.5f, vz = sqrtf(basisu::maximum(0.0f, 1.0f - vx * vx - vy * vy));
				const float s = short_normals ? 0.6f : 1.0f;
				img(x, y).set((int)((vx * s + 1.0f) * 127.5f + .5f), (int)((vy * s + 1.0f) * 127.5f + .5f), (int)((vz * s + 1.0f) * 127.5f + .5f),
					with_alpha ? (int)((x * 37 + y * 11 + level * 50) & 255) : 255);
			}
		return img;
	}

	// A 2-layer 16x16 array with supplied levels 1-4. Returns the KTX2 file, or an empty vector if the compressor fails.
	static bytes mips_encode(basis_tex_format fmt, bool short_normals, bool with_alpha, const std::function<void(basisu::basis_compressor_params&)>& setup)
	{
		basisu::job_pool jpool(2);
		basisu::basis_compressor_params params;
		params.set_format_mode_and_quality_effort(fmt, (fmt == basis_tex_format::cETC1S) ? 100 : -1, 2);
		params.set_srgb_options(false);
		params.m_status_output = false;
		params.m_create_ktx2_file = true;
		params.m_tex_type = basist::cBASISTexType2DArray;
		params.m_multithreading = true;
		params.m_pJob_pool = &jpool;
		params.m_source_mipmap_images.resize(2);
		for (uint32_t layer = 0; layer < 2; layer++)
		{
			params.m_source_images.push_back(mips_test_image(16, 16, layer * 10, short_normals, with_alpha));
			for (uint32_t level = 1; level <= 4; level++)
				params.m_source_mipmap_images[layer].push_back(mips_test_image(16 >> level, 16 >> level, layer * 10 + level, short_normals, with_alpha));
		}
		setup(params);
		basisu::basis_compressor comp;
		if ((!comp.init(params)) || (comp.process() != basisu::basis_compressor::cECSuccess))
			return bytes();
		return comp.get_output_ktx2_file();
	}

	// Calls fn(level, layer, rgba image) for every level/layer of a 2D array KTX2 file decoded to RGBA32.
	static bool mips_for_each(const bytes& ktx2, const std::function<void(uint32_t, uint32_t, const basisu::image&)>& fn)
	{
		ktx2_transcoder t;
		if ((!t.init(ktx2.data(), ktx2.size_u32())) || (!t.start_transcoding()) || (t.get_levels() != 5) || (t.get_layers() != 2))
			return false;
		for (uint32_t level = 0; level < 5; level++)
			for (uint32_t layer = 0; layer < 2; layer++)
			{
				ktx2_image_level_info info;
				if (!t.get_image_level_info(info, level, layer, 0))
					return false;
				basisu::image img(info.m_orig_width, info.m_orig_height);
				if (!t.transcode_image_level(level, layer, 0, img.get_ptr(), img.get_total_pixels(), RGBA32))
					return false;
				fn(level, layer, img);
			}
		return true;
	}

	// Encodes images with the given level sizes (chains[image][level], level 0 first; any levels past 0 are supplied in m_source_mipmap_images)
	// in a texture type and container. variant: 0 UASTC LDR 4x4, 1 ETC1S with alpha, 2 UASTC HDR 4x4. gen_mips: m_mip_gen (no supplied levels).
	// Returns process()'s error code (cECFailedInitializing if init() fails).
	static basisu::basis_compressor::error_code chain_encode(uint32_t variant, basist::basis_texture_type type, bool ktx2,
		const std::vector<std::vector<std::pair<uint32_t, uint32_t>>>& chains, bool gen_mips = false)
	{
		const bool hdr = (variant == 2);
		basisu::job_pool jpool(2);
		basisu::basis_compressor_params params;
		params.set_format_mode_and_quality_effort((variant == 0) ? basis_tex_format::cUASTC_LDR_4x4 : ((variant == 1) ? basis_tex_format::cETC1S : basis_tex_format::cUASTC_HDR_4x4), (variant == 1) ? 100 : -1, 0);
		params.set_srgb_options(false);
		params.m_status_output = false;
		params.m_create_ktx2_file = ktx2;
		params.m_tex_type = type;
		params.m_multithreading = true;
		params.m_pJob_pool = &jpool;
		params.m_mip_gen = gen_mips;
		bool any_levels = false;
		for (const auto& c : chains)
			any_levels = any_levels || (c.size() > 1);
		if (any_levels)
		{
			// every image gets a (possibly empty) chain entry
			if (hdr)
				params.m_source_mipmap_images_hdr.resize((uint32_t)chains.size());
			else
				params.m_source_mipmap_images.resize((uint32_t)chains.size());
		}
		for (uint32_t i = 0; i < chains.size(); i++)
		{
			for (uint32_t l = 0; l < chains[i].size(); l++)
			{
				const uint32_t w = chains[i][l].first, h = chains[i][l].second;
				if (hdr)
				{
					basisu::imagef img(w, h);
					for (uint32_t y = 0; y < h; y++)
						for (uint32_t x = 0; x < w; x++)
							img(x, y).set(0.25f + x * 0.01f + i * 0.1f, 0.5f + y * 0.02f, 1.0f + l * 0.5f, 1.0f);
					if (!l)
						params.m_source_images_hdr.push_back(img);
					else
						params.m_source_mipmap_images_hdr[i].push_back(img);
				}
				else
				{
					const basisu::image img = mips_test_image(w, h, i * 10 + l, false, variant == 1);
					if (!l)
						params.m_source_images.push_back(img);
					else
						params.m_source_mipmap_images[i].push_back(img);
				}
			}
		}
		basisu::basis_compressor comp;
		if (!comp.init(params))
			return basisu::basis_compressor::cECFailedInitializing;
		return comp.process();
	}

	void check_mips()
	{
		if (case_begin("mips/renormalize"))
		{
			// Short (~0.6) normals at every level: with m_renormalize every decoded texel must be close to unit length, at every level.
			const bytes f = mips_encode(basis_tex_format::cUASTC_LDR_4x4, true, false, [](basisu::basis_compressor_params& p) { p.m_renormalize = true; });
			float worst = 0;
			if ((!f.size()) || (!mips_for_each(f, [&](uint32_t, uint32_t, const basisu::image& img) {
				for (uint32_t i = 0; i < img.get_total_pixels(); i++)
				{
					const basisu::color_rgba& c = img.get_ptr()[i];
					const float vx = c.r / 127.5f - 1.0f, vy = c.g / 127.5f - 1.0f, vz = c.b / 127.5f - 1.0f;
					worst = basisu::maximum(worst, fabsf(sqrtf(vx * vx + vy * vy + vz * vz) - 1.0f));
				} })))
				case_fail("encode or transcode failed");
			else if (worst > 0.15f) // renormalize_normal_map() leaves |length - 1| <= 0.077 alone, plus codec error; unrenormalized these are ~0.4
				case_fail("a decoded normal is %.3f away from unit length (supplied levels not renormalized?)", worst);
			vlog("  worst |length - 1| %.4f\n", worst);
			case_end();
		}

		if (case_begin("mips/no_alpha_check"))
		{
			// Alpha varies at every level; with m_check_for_alpha off ETC1S must write no alpha and decode alpha 255 at every level.
			const bytes f = mips_encode(basis_tex_format::cETC1S, false, true, [](basisu::basis_compressor_params& p) { p.m_check_for_alpha = false; });
			ktx2_transcoder t;
			uint32_t non_opaque = 0;
			if ((!f.size()) || (!t.init(f.data(), f.size_u32())))
				case_fail("encode failed");
			else if (t.get_has_alpha())
				case_fail("the file has alpha (the supplied levels' alpha was checked)");
			else if (!mips_for_each(f, [&](uint32_t, uint32_t, const basisu::image& img) {
				for (uint32_t i = 0; i < img.get_total_pixels(); i++)
					non_opaque += (img.get_ptr()[i].a != 255); }))
				case_fail("transcode failed");
			else if (non_opaque)
				case_fail("%u decoded texels aren't opaque", non_opaque);
			case_end();
		}

		if (case_begin("mips/wrap_default"))
		{
			// Generated mipmaps (not supplied levels) of a 37x29 non-tiling image, UASTC LDR 4x4, raw KTX2. Kaiser at scale 1 reaches past the
			// edges, so wrap and clamp give different border texels in the smaller levels.
			auto gen = [](int wrap) -> bytes {
				basisu::job_pool jpool(2);
				basisu::basis_compressor_params params;
				params.set_format_mode_and_quality_effort(basis_tex_format::cUASTC_LDR_4x4, -1, 0);
				params.set_srgb_options(false);
				params.m_status_output = false;
				params.m_create_ktx2_file = true;
				params.m_multithreading = true;
				params.m_pJob_pool = &jpool;
				params.m_mip_gen = true;
				if (wrap >= 0)
					params.m_mip_wrapping = (wrap != 0);
				params.m_source_images.push_back(mips_test_image(37, 29, 3, false, true));
				basisu::basis_compressor comp;
				if ((!comp.init(params)) || (comp.process() != basisu::basis_compressor::cECSuccess))
					return bytes();
				return comp.get_output_ktx2_file();
			};
			const basisu::basis_compressor_params defaults;
			if (defaults.m_mip_wrapping)
				case_fail("a default-constructed basis_compressor_params has m_mip_wrapping == true (expected clamp)");
			const bytes d = gen(-1), c = gen(0), w = gen(1);
			if ((!d.size()) || (!c.size()) || (!w.size()))
				case_fail("encode failed");
			else if (d != c)
				case_fail("the default encode differs from an explicit m_mip_wrapping = false encode");
			else if (d == w)
				case_fail("m_mip_wrapping = true gave the same file as the default (the switch did nothing)");
			case_end();
		}

		// bu_get_error_string(): every BU_COMP_ERROR_* code has a description starting with its name; the result is always 0-terminated
		// (truncated to dst_size - 1), the return value is the full length, dst_size 0 writes nothing, and an unknown code is "unknown error".
		if (case_begin("capi/error_string"))
		{
			auto get = [](uint32_t code) {
				std::string s(bu_get_error_string(code, 0, 0), '\0');
				const uint32_t len = bu_get_error_string(code, (uint64_t)(uintptr_t)&s[0], (uint32_t)s.size() + 1);
				return (len == s.size()) ? s : std::string("length mismatch");
			};
			for (uint32_t code = BU_COMP_ERROR_SUCCESS; code <= BU_COMP_ERROR_FAILED_INVALID_PARAMETERS; code++)
			{
				const std::string s = get(code);
				if ((s.compare(0, 14, "BU_COMP_ERROR_") != 0) || (s.find(": ") == std::string::npos) || (strlen(s.c_str()) != s.size()))
					case_fail("code %u: bad description \"%s\"", code, s.c_str());
			}
			if (get(BU_COMP_ERROR_FAILED_INVALID_PARAMETERS).compare(0, 41, "BU_COMP_ERROR_FAILED_INVALID_PARAMETERS: ") != 0)
				case_fail("BU_COMP_ERROR_FAILED_INVALID_PARAMETERS has the wrong description");
			if ((get(BU_COMP_ERROR_FAILED_INVALID_PARAMETERS + 1) != "unknown error") || (get(0xFFFFFFFFu) != "unknown error"))
				case_fail("an unknown code didn't give \"unknown error\"");

			const std::string full = get(BU_COMP_ERROR_FAILED_INVALID_PARAMETERS);
			const uint32_t full_len = (uint32_t)full.size();
			for (uint32_t dst_size : { 0u, 1u, 2u, 5u, full_len, full_len + 1, full_len + 8 })
			{
				char buf[256];
				memset(buf, 'x', sizeof(buf));
				const uint32_t r = bu_get_error_string(BU_COMP_ERROR_FAILED_INVALID_PARAMETERS, (uint64_t)(uintptr_t)buf, dst_size);
				bool ok = (r == full_len);
				if (!dst_size)
					ok = ok && (buf[0] == 'x');	// nothing written
				else
				{
					const uint32_t n = basisu::minimum<uint32_t>(full_len, dst_size - 1);
					ok = ok && (memcmp(buf, full.data(), n) == 0) && (buf[n] == '\0') && (buf[n + 1] == 'x');	// the prefix, its terminator, nothing past it
				}
				if (!ok)
					case_fail("dst_size %u: returned %u (full length %u), or wrote the wrong bytes", dst_size, r, full_len);
			}
			case_end();
		}

		// A negative quality level other than -1 is treated as -1 (not set): the old-style float (here a UASTC LDR 4x4 RDO lambda) must still apply.
		if (case_begin("quality/negative_is_unset"))
		{
			basisu::vector<basisu::image> src(1);
			src[0].resize(32, 32);
			for (uint32_t y = 0; y < 32; y++)
				for (uint32_t x = 0; x < 32; x++)
					src[0](x, y).set((uint8_t)(x * 8), (uint8_t)(y * 8), (uint8_t)((x ^ y) * 8), 255);
			auto enc = [&](int q, float lambda) {
				size_t size = 0;
				void* p = basisu::basis_compress_internal(basis_tex_format::cUASTC_LDR_4x4, &src, nullptr, basisu::cFlagKTX2, lambda, &size, nullptr, q, -1);
				bytes r;
				if (p)
				{
					r.resize(size);
					memcpy(r.data(), p, size);
					basisu::basis_free_data(p);
				}
				return r;
			};
			const bytes ref = enc(-1, 4.0f), neg = enc(-5, 4.0f), no_rdo = enc(-1, 0.0f);
			if ((!ref.size()) || (!neg.size()) || (!no_rdo.size()))
				case_fail("an encode failed");
			else if ((neg.size() != ref.size()) || memcmp(neg.data(), ref.data(), ref.size()))
				case_fail("quality -5 with an RDO lambda didn't give the quality -1 output");
			else if ((ref.size() == no_rdo.size()) && (!memcmp(ref.data(), no_rdo.data(), ref.size())))
				case_fail("the RDO lambda had no effect, so the check proves nothing");
			case_end();
		}

#ifdef NDEBUG
		// set_format_mode() and its _and_effort/_and_quality_effort variants: a mode the encoder can't produce is a caller error. They return
		// false and leave the parameters unchanged. Release only: in Debug the encoder's BASISU_ASSERT_CALLER_ERROR() is a plain assert.
		if (case_begin("misuse/encoder/set_format_mode_invalid"))
		{
			basisu::basis_compressor_params p;
			if (!p.set_format_mode(basis_tex_format::cUASTC_LDR_4x4))
				case_fail("a valid mode was rejected");
			const auto same_state = [&]() {
				return (p.get_format_mode() == basis_tex_format::cUASTC_LDR_4x4) && (p.m_uastc) && (!p.m_hdr) && (p.m_xuastc_or_astc_ldr_basis_tex_format == -1);
			};
			for (uint32_t v : { (uint32_t)basis_tex_format::cBC1, (uint32_t)basis_tex_format::cBC7, (uint32_t)basis_tex_format::cBC6H, (uint32_t)basis_tex_format::cASTC_HDR_4x4, (uint32_t)basis_tex_format::cASTC_HDR_5x4, (uint32_t)basis_tex_format::cASTC_HDR_8x8, (uint32_t)basis_tex_format::cASTC_HDR_12x12, (uint32_t)basis_tex_format::cTotalFormats, 99u, 0xFFFFu, 0xFFFFFFFFu })
			{
				const basis_tex_format bad = (basis_tex_format)v;
				if ((p.set_format_mode(bad)) || (!same_state()))
					case_fail("set_format_mode(%u) didn't fail, or changed the parameters", v);
				if ((p.set_format_mode_and_effort(bad, 5)) || (!same_state()))
					case_fail("set_format_mode_and_effort(%u) didn't fail, or changed the parameters", v);
				if ((p.set_format_mode_and_quality_effort(bad, 50, 5)) || (!same_state()))
					case_fail("set_format_mode_and_quality_effort(%u) didn't fail, or changed the parameters", v);
			}

			// basis_compress_internal() with such a mode fails (cECFailedInvalidParameters) instead of encoding with the default format.
			basisu::vector<basisu::image> src(1);
			src[0].resize(16, 16);
			src[0].set_all(basisu::color_rgba(64, 128, 192, 255));
			for (uint32_t v : { (uint32_t)basis_tex_format::cBC1, (uint32_t)basis_tex_format::cBC7, (uint32_t)basis_tex_format::cBC6H, (uint32_t)basis_tex_format::cASTC_HDR_4x4, (uint32_t)basis_tex_format::cASTC_HDR_5x4, (uint32_t)basis_tex_format::cASTC_HDR_8x8, (uint32_t)basis_tex_format::cASTC_HDR_12x12, (uint32_t)basis_tex_format::cTotalFormats, 99u })
			{
				for (int q : { -1, 50 })
				{
					size_t size = 0;
					basisu::basis_compressor::error_code ec = basisu::basis_compressor::cECSuccess;
					void* pOut = basisu::basis_compress_internal((basis_tex_format)v, &src, nullptr, basisu::cFlagKTX2, 0.0f, &size, nullptr, q, -1, &ec, nullptr);
					if (pOut)
					{
						basisu::basis_free_data(pOut);
						case_fail("basis_compress_internal() mode %u (quality %d) produced a file", v, q);
					}
					else if (ec != basisu::basis_compressor::cECFailedInvalidParameters)
						case_fail("basis_compress_internal() mode %u (quality %d): error code %u, expected cECFailedInvalidParameters", v, q, (uint32_t)ec);
				}
			}
			case_end();
		}
#endif

		// basis_tex_format_is_encodable(): every format below cBC1 is encodable; cBC1-cBC7/cBC6H and cASTC_HDR_4x4/cASTC_HDR_5x4-cASTC_HDR_12x12 (KTX2-read-only) and anything past them aren't.
		if (case_begin("quiet/basis_tex_format_is_encodable"))
		{
			for (uint32_t v = 0; v < 300; v++)
				if (basisu::basis_tex_format_is_encodable((basis_tex_format)v) != (v < (uint32_t)basis_tex_format::cBC1))
					case_fail("basis_tex_format_is_encodable(%u) is wrong", v);
			case_end();
		}

		if (case_begin("mips/resample_rejected"))
		{
			if (mips_encode(basis_tex_format::cUASTC_LDR_4x4, false, false, [](basisu::basis_compressor_params& p) { p.m_resample_factor = 0.5f; }).size())
				case_fail("m_resample_factor with supplied levels didn't fail");
			if (mips_encode(basis_tex_format::cUASTC_LDR_4x4, false, false, [](basisu::basis_compressor_params& p) { p.m_resample_width = 8; p.m_resample_height = 8; }).size())
				case_fail("m_resample_width/height with supplied levels didn't fail");
			// The same encode without resampling works.
			if (!mips_encode(basis_tex_format::cUASTC_LDR_4x4, false, false, [](basisu::basis_compressor_params&) {}).size())
				case_fail("the plain encode with supplied levels failed");

			// HDR: the same refusal (a 2-layer UASTC HDR 4x4 array with float levels 1-4).
			auto hdr_encode = [](float factor) {
				basisu::job_pool jpool(2);
				basisu::basis_compressor_params params;
				params.set_format_mode_and_quality_effort(basis_tex_format::cUASTC_HDR_4x4, -1, 2);
				params.m_status_output = false;
				params.m_create_ktx2_file = true;
				params.m_tex_type = basist::cBASISTexType2DArray;
				params.m_multithreading = true;
				params.m_pJob_pool = &jpool;
				if (factor > 0.0f)
					params.m_resample_factor = factor;	// not 0: param<> clamps it to its 0.00125 minimum, which resamples
				params.m_source_mipmap_images_hdr.resize(2);
				for (uint32_t layer = 0; layer < 2; layer++)
				{
					basisu::imagef img(16, 16);
					img.set_all(basisu::vec4F(1.0f + layer, 0.5f, 0.25f, 1.0f));
					params.m_source_images_hdr.push_back(img);
					for (uint32_t level = 1; level <= 4; level++)
					{
						basisu::imagef m(16 >> level, 16 >> level);
						m.set_all(basisu::vec4F(1.0f + layer, 0.5f * level, 0.25f, 1.0f));
						params.m_source_mipmap_images_hdr[layer].push_back(m);
					}
				}
				basisu::basis_compressor comp;
				return (comp.init(params)) && (comp.process() == basisu::basis_compressor::cECSuccess);
			};
			if (hdr_encode(0.5f))
				case_fail("HDR: m_resample_factor with supplied levels didn't fail");
			if (!hdr_encode(0.0f))
				case_fail("HDR: the plain encode with supplied levels failed");
			case_end();
		}

		// mips/chain_*: the always-on mipmap chain check (validate_texture_type_constraints()): every level of each image must be exactly
		// max(1, w0 >> l) x max(1, h0 >> l) of that image's own level 0, with no level past 1x1, for every texture type and container.
		if (case_begin("mips/chain_valid"))
		{
			// Valid supplied chains pass: full and truncated chains, odd sizes, 1xN, one dimension reaching 1 first, ETC1S with alpha (two slices
			// per level), LDR and HDR, every texture type, both containers.
			struct shape { uint32_t m_w, m_h, m_levels; };	// m_levels includes level 0
			const shape shapes[] = { { 16, 16, 5 }, { 16, 16, 3 }, { 5, 5, 3 }, { 61, 37, 6 }, { 1, 16, 5 }, { 16, 4, 5 }, { 13, 7, 2 }, { 1, 1, 1 } };
			const basist::basis_texture_type types[] = { basist::cBASISTexType2D, basist::cBASISTexType2DArray, basist::cBASISTexTypeCubemapArray, basist::cBASISTexTypeVideoFrames };
			for (const shape& s : shapes)
				for (basist::basis_texture_type type : types)
					for (uint32_t variant = 0; variant < 3; variant++)	// 0 UASTC LDR 4x4, 1 ETC1S with alpha, 2 UASTC HDR 4x4
						for (bool ktx2 : { false, true })
						{
							if ((type == basist::cBASISTexTypeCubemapArray) && (s.m_w != s.m_h))
								continue;
							const uint32_t num_images = (type == basist::cBASISTexTypeCubemapArray) ? 6 : ((type == basist::cBASISTexType2D) ? 1 : 2);
							std::vector<std::vector<std::pair<uint32_t, uint32_t>>> chains(num_images);
							for (auto& c : chains)
								for (uint32_t l = 0; l < s.m_levels; l++)
									c.push_back({ basisu::maximum<uint32_t>(1, s.m_w >> l), basisu::maximum<uint32_t>(1, s.m_h >> l) });
							const basisu::basis_compressor::error_code ec = chain_encode(variant, type, ktx2, chains);
							if (ec != basisu::basis_compressor::cECSuccess)
								case_fail("%ux%u %u levels, type %u, variant %u, %s: error %u", s.m_w, s.m_h, s.m_levels, (uint32_t)type, variant, ktx2 ? "KTX2" : ".basis", (uint32_t)ec);
						}

			// A non-uniform 2D .basis (allowed on purpose): images with different sizes AND mip counts.
			for (uint32_t variant = 0; variant < 3; variant++)
			{
				const std::vector<std::vector<std::pair<uint32_t, uint32_t>>> chains = { { { 16, 16 }, { 8, 8 }, { 4, 4 }, { 2, 2 }, { 1, 1 } }, { { 13, 7 }, { 6, 3 }, { 3, 1 } }, { { 9, 3 } } };
				const basisu::basis_compressor::error_code ec = chain_encode(variant, basist::cBASISTexType2D, false, chains);
				if (ec != basisu::basis_compressor::cECSuccess)
					case_fail("non-uniform 2D .basis, variant %u: error %u", variant, (uint32_t)ec);
			}

			// Generated mipmaps (m_mip_gen) pass in every type and container, incl. a 1xN and an odd-sized image.
			for (basist::basis_texture_type type : types)
				for (uint32_t variant = 0; variant < 3; variant++)
					for (bool ktx2 : { false, true })
						for (const shape& s : { shape{ 61, 37, 1 }, shape{ 1, 16, 1 }, shape{ 7, 7, 1 } })
						{
							if ((type == basist::cBASISTexTypeCubemapArray) && (s.m_w != s.m_h))
								continue;
							const uint32_t num_images = (type == basist::cBASISTexTypeCubemapArray) ? 6 : ((type == basist::cBASISTexType2D) ? 1 : 2);
							std::vector<std::vector<std::pair<uint32_t, uint32_t>>> chains(num_images, std::vector<std::pair<uint32_t, uint32_t>>{ { s.m_w, s.m_h } });
							const basisu::basis_compressor::error_code ec = chain_encode(variant, type, ktx2, chains, true);
							if (ec != basisu::basis_compressor::cECSuccess)
								case_fail("generated mips %ux%u, type %u, variant %u, %s: error %u", s.m_w, s.m_h, (uint32_t)type, variant, ktx2 ? "KTX2" : ".basis", (uint32_t)ec);
						}
			case_end();
		}

#ifdef NDEBUG
		// Rejections. Release only: in Debug the check's BASISU_ASSERT_CALLER_ERROR() is a plain assert.
		if (case_begin("mips/chain_rejected"))
		{
			typedef std::vector<std::vector<std::pair<uint32_t, uint32_t>>> chain_vec;
			struct bad { const char* m_pName; basist::basis_texture_type m_type; chain_vec m_chains; };
			const bad bads[] =
			{
				{ "5x5 with a 3x3 level 1", basist::cBASISTexType2D, { { { 5, 5 }, { 3, 3 } } } },
				{ "16x16 with an 8x4 level 1", basist::cBASISTexType2D, { { { 16, 16 }, { 8, 4 } } } },
				{ "16x16 with a level 2 the size of level 1", basist::cBASISTexType2D, { { { 16, 16 }, { 8, 8 }, { 8, 8 } } } },
				{ "4x4 with a level past 1x1", basist::cBASISTexType2D, { { { 4, 4 }, { 2, 2 }, { 1, 1 }, { 1, 1 } } } },
				{ "1x1 with a level past 1x1", basist::cBASISTexType2D, { { { 1, 1 }, { 1, 1 } } } },
				{ "1x16 with a 1x7 level 1", basist::cBASISTexType2D, { { { 1, 16 }, { 1, 7 } } } },
				{ "2D .basis, second image wrong", basist::cBASISTexType2D, { { { 16, 16 }, { 8, 8 } }, { { 13, 7 }, { 7, 3 } } } },
				{ "array, second layer wrong", basist::cBASISTexType2DArray, { { { 16, 16 }, { 8, 8 } }, { { 16, 16 }, { 8, 7 } } } },
				{ "cubemap, last face wrong", basist::cBASISTexTypeCubemapArray, { { { 8, 8 }, { 4, 4 } }, { { 8, 8 }, { 4, 4 } }, { { 8, 8 }, { 4, 4 } }, { { 8, 8 }, { 4, 4 } }, { { 8, 8 }, { 4, 4 } }, { { 8, 8 }, { 4, 3 } } } },
				{ "video, past 1x1", basist::cBASISTexTypeVideoFrames, { { { 2, 2 }, { 1, 1 }, { 1, 1 } }, { { 2, 2 }, { 1, 1 }, { 1, 1 } } } },
			};
			for (const bad& b : bads)
				for (uint32_t variant = 0; variant < 3; variant++)
					for (bool ktx2 : { false, true })
					{
						// (the non-uniform 2D case: .basis only, KTX2 rejects non-uniform images anyway)
						if (ktx2 && (b.m_chains.size() > 1) && (b.m_type == basist::cBASISTexType2D))
							continue;
						const basisu::basis_compressor::error_code ec = chain_encode(variant, b.m_type, ktx2, b.m_chains);
						if (ec != basisu::basis_compressor::cECFailedValidating)
							case_fail("%s, variant %u, %s: error %u, expected cECFailedValidating", b.m_pName, variant, ktx2 ? "KTX2" : ".basis", (uint32_t)ec);
					}

			// The 2D extra-images form of basis_compress_internal() (extra images = levels 1+), LDR and HDR: a 5x5 with a 3x3 level fails, the
			// valid 5x5 + 2x2 + 1x1 chain encodes.
			for (bool hdr : { false, true })
				for (bool valid : { false, true })
				{
					basisu::vector<basisu::image> src;
					basisu::vector<basisu::imagef> src_hdr;
					const uint32_t sizes[3] = { 5, valid ? 2u : 3u, 1 };
					for (uint32_t l = 0; l < (valid ? 3u : 2u); l++)
					{
						src.push_back(mips_test_image(sizes[l], sizes[l], l, false, false));
						basisu::imagef f(sizes[l], sizes[l]);
						f.set_all(basisu::vec4F(1.0f, 0.5f, 0.25f, 1.0f));
						src_hdr.push_back(f);
					}
					size_t size = 0;
					basisu::basis_compressor::error_code ec = basisu::basis_compressor::cECSuccess;
					void* p = basisu::basis_compress_internal(hdr ? basis_tex_format::cUASTC_HDR_4x4 : basis_tex_format::cUASTC_LDR_4x4, hdr ? nullptr : &src, hdr ? &src_hdr : nullptr,
						basisu::cFlagKTX2, 0.0f, &size, nullptr, -1, 0, &ec, nullptr);
					if (p)
						basisu::basis_free_data(p);
					if (valid && (!p))
						case_fail("extra-images form, %s, valid 5x5 chain: error %u", hdr ? "HDR" : "LDR", (uint32_t)ec);
					else if ((!valid) && ((p) || (ec != basisu::basis_compressor::cECFailedValidating)))
						case_fail("extra-images form, %s, 5x5 + 3x3: error %u, expected cECFailedValidating", hdr ? "HDR" : "LDR", (uint32_t)ec);
				}
			case_end();
		}
#endif

		if (case_begin("mips/alpha_kept"))
		{
			// m_check_for_alpha off but m_force_alpha, or an alpha swizzle: the supplied levels keep their (varying) alpha.
			auto has_non_opaque_level = [](const bytes& f, uint32_t& non_opaque) {
				non_opaque = 0;
				return mips_for_each(f, [&](uint32_t level, uint32_t, const basisu::image& img) {
					for (uint32_t i = 0; (level > 0) && (i < img.get_total_pixels()); i++)
						non_opaque += (img.get_ptr()[i].a != 255); });
			};
			struct variant { const char* m_pName; std::function<void(basisu::basis_compressor_params&)> m_setup; };
			const variant variants[] =
			{
				{ "force_alpha", [](basisu::basis_compressor_params& p) { p.m_check_for_alpha = false; p.m_force_alpha = true; } },
				{ "alpha_swizzle", [](basisu::basis_compressor_params& p) { p.m_check_for_alpha = false; p.m_swizzle[3] = 0; } },	// alpha from R
				// alpha checking on, level 0 opaque, alpha only in the supplied levels: the file must still have alpha
				{ "levels_only", [](basisu::basis_compressor_params& p) { for (basisu::image& img : p.m_source_images) img.set_alpha(255); } },
			};
			for (const variant& v : variants)
			{
				const bytes f = mips_encode(basis_tex_format::cETC1S, false, true, v.m_setup);
				ktx2_transcoder t;
				uint32_t non_opaque = 0;
				if ((!f.size()) || (!t.init(f.data(), f.size_u32())))
					case_fail("%s: encode failed", v.m_pName);
				else if (!t.get_has_alpha())
					case_fail("%s: the file has no alpha", v.m_pName);
				else if (!has_non_opaque_level(f, non_opaque))
					case_fail("%s: transcode failed", v.m_pName);
				else if (!non_opaque)
					case_fail("%s: the supplied levels decode fully opaque (their alpha was dropped)", v.m_pName);
			}
			case_end();
		}
	}

	// ---------------------------------------------------------------------------------------------------------------------------------------
	// Group levelcount: KTX2 section 3.7, levelCount <= floor(log2(max(pixelWidth, pixelHeight, pixelDepth))) + 1 (the full mip chain), checked
	// by ktx2_transcoder::init() with basisu::get_max_mip_levels() (FT-KTX2-LEVELCOUNT-MAX-1).
	// - levelcount/max_mip_levels: get_max_mip_levels() edge cases (exact integer bit length, 0 dimensions count as 1, 3D), and a plain halving
	//   loop over 1..70000 and every power of 2 +-1.
	// - levelcount/<w>x<h>: a UASTC LDR 4x4 KTX2 (no supercompression) with the full chain, exactly the maximum, opens and transcodes every level;
	//   the same file with one more level (a copy of the 1x1 level, the offsets moved) is rejected. Control: the full chain rebuilt the same way
	//   from its first max-1 levels opens and transcodes (not for 1x1: max 1), and (every shape, 1x1 included) the max+1 file with only its
	//   levelCount set back to the maximum opens and transcodes, so the max+1 rejection comes from the levelCount rule.
	// - levelcount/zero: levelCount 0 is rejected (3.7 allows 0 except for block-compressed formats, and every format the transcoder reads is one).
	// - levelcount/3d: pixelDepth 4 (a 3D texture) is rejected (2D, cubemap and array textures only), at the 3D maximum level count too.
	// ---------------------------------------------------------------------------------------------------------------------------------------
	static uint32_t lc_rd32(const bytes& f, size_t ofs) { return f[ofs] | (f[ofs + 1] << 8) | (f[ofs + 2] << 16) | ((uint32_t)f[ofs + 3] << 24); }
	static uint64_t lc_rd64(const bytes& f, size_t ofs) { return lc_rd32(f, ofs) | ((uint64_t)lc_rd32(f, ofs + 4) << 32); }
	static void lc_wr32(bytes& f, size_t ofs, uint32_t v) { for (uint32_t i = 0; i < 4; i++) f[ofs + i] = (uint8_t)(v >> (i * 8)); }
	static void lc_wr64(bytes& f, size_t ofs, uint64_t v) { lc_wr32(f, ofs, (uint32_t)v); lc_wr32(f, ofs + 4, (uint32_t)(v >> 32)); }

	// A w x h UASTC LDR 4x4 KTX2 file with a generated full mip chain and no supercompression (empty if the encode fails).
	static bytes lc_encode(uint32_t w, uint32_t h)
	{
		basisu::job_pool jpool(2);
		basisu::basis_compressor_params params;
		params.set_format_mode_and_quality_effort(basis_tex_format::cUASTC_LDR_4x4, -1, 0);
		params.set_srgb_options(false);
		params.m_status_output = false;
		params.m_create_ktx2_file = true;
		params.m_ktx2_uastc_supercompression = basist::KTX2_SS_NONE;
		params.m_multithreading = true;
		params.m_pJob_pool = &jpool;
		params.m_mip_gen = true;
		params.m_source_images.push_back(mips_test_image(w, h, 0, false, false));
		basisu::basis_compressor comp;
		if ((!comp.init(params)) || (comp.process() != basisu::basis_compressor::cECSuccess))
			return bytes();
		return comp.get_output_ktx2_file();
	}

	// Rebuilds a KTX2 file without supercompression global data (16-byte blocks, no supercompression) as its first keep levels plus a copy of
	// level keep - 1's data as level keep: levelCount keep + 1. (Level keep - 1 is one block in every use here, the size level keep needs too.)
	// The result keeps the KTX 2.0 layout ktx2_transcoder::init() requires (sections 2, 3.13, 3.13.2, 3.9.7): the DFD and key/value data right
	// after the new level index, then the levels smallest first, each on the next 16-byte boundary after zero mipPadding, ending the file.
	// Empty if f isn't such a file.
	static bytes lc_relevel(const bytes& f, uint32_t keep)
	{
		if (f.size() < 80)
			return bytes();
		const uint32_t levels = lc_rd32(f, 40);
		const size_t old_index_end = 80 + (size_t)levels * 24;
		if ((!keep) || (keep > levels) || (f.size() < old_index_end) || lc_rd64(f, 72))
			return bytes();
		const uint32_t dfd_ofs = lc_rd32(f, 48), dfd_len = lc_rd32(f, 52), kvd_ofs = lc_rd32(f, 56), kvd_len = lc_rd32(f, 60);
		const size_t meta_end = kvd_len ? ((size_t)kvd_ofs + kvd_len) : ((size_t)dfd_ofs + dfd_len);
		if ((dfd_ofs < old_index_end) || (kvd_len && (kvd_ofs < dfd_ofs)) || (meta_end > f.size()))
			return bytes();
		const size_t new_index_end = 80 + (size_t)(keep + 1) * 24;
		bytes o;
		o.resize(new_index_end);
		memset(o.data(), 0, o.size());
		memcpy(o.data(), f.data(), 80);
		o.append(f.data() + dfd_ofs, meta_end - dfd_ofs);	// the DFD and key/value data
		lc_wr32(o, 40, keep + 1);
		lc_wr32(o, 48, (uint32_t)new_index_end);
		if (kvd_len)
			lc_wr32(o, 56, (uint32_t)(new_index_end + (kvd_ofs - dfd_ofs)));
		for (int l = (int)keep; l >= 0; l--)
		{
			const uint32_t src = (l == (int)keep) ? (keep - 1) : (uint32_t)l;
			const uint64_t src_ofs = lc_rd64(f, 80 + src * 24), src_len = lc_rd64(f, 88 + src * 24);
			if ((src_ofs > f.size()) || (src_len > f.size() - src_ofs))
				return bytes();
			while (o.size() & 15)
				o.push_back(0);
			memcpy(o.data() + 80 + l * 24, f.data() + 80 + src * 24, 24);
			lc_wr64(o, 80 + l * 24, o.size());
			o.append(f.data() + (size_t)src_ofs, (size_t)src_len);
		}
		return o;
	}

	// init(), start_transcoding() and an RGBA32 transcode of every level succeed, and the file has expect_levels levels.
	static bool lc_opens(const bytes& f, uint32_t expect_levels)
	{
		ktx2_transcoder t;
		if ((!f.size()) || (!t.init(f.data(), f.size_u32())) || (!t.start_transcoding()) || (t.get_levels() != expect_levels))
			return false;
		for (uint32_t level = 0; level < expect_levels; level++)
		{
			ktx2_image_level_info info;
			if (!t.get_image_level_info(info, level, 0, 0))
				return false;
			basisu::image img(info.m_orig_width, info.m_orig_height);
			if (!t.transcode_image_level(level, 0, 0, img.get_ptr(), img.get_total_pixels(), RGBA32))
				return false;
		}
		return true;
	}

	static bool lc_init_rejects(const bytes& f)
	{
		ktx2_transcoder t;
		return f.size() && (!t.init(f.data(), f.size_u32()));
	}

	// ---- group resample: source resampling (m_resample_width/height, m_resample_factor) with m_resample_filter / m_resample_filter_scale.

	struct rs_result
	{
		basisu::basis_compressor::error_code m_ec = basisu::basis_compressor::cECFailedInitializing;
		bytes m_ktx2;
		std::string m_out, m_err;	// everything the encode printed to stdout / stderr
	};

	// Encodes in-memory images (a 2D array if there are several) to KTX2, without mips, with status output off. ldr: UASTC LDR 4x4 from
	// ldr_images (m_perceptual = srgb), else UASTC HDR 4x4 from hdr_images.
	static rs_result rs_encode(bool ldr, bool srgb, const std::vector<basisu::image>& ldr_images, const std::vector<basisu::imagef>& hdr_images,
		const std::function<void(basisu::basis_compressor_params&)>& setup)
	{
		rs_result r;
		basisu::job_pool jpool(2);
		basisu::basis_compressor_params params;
		params.set_format_mode_and_quality_effort(ldr ? basis_tex_format::cUASTC_LDR_4x4 : basis_tex_format::cUASTC_HDR_4x4, -1, 1);
		params.set_srgb_options(srgb);
		params.m_status_output = false;
		params.m_create_ktx2_file = true;
		params.m_tex_type = ((ldr ? ldr_images.size() : hdr_images.size()) > 1) ? basist::cBASISTexType2DArray : basist::cBASISTexType2D;
		params.m_multithreading = true;
		params.m_pJob_pool = &jpool;
		for (const basisu::image& img : ldr_images)
			params.m_source_images.push_back(img);
		for (const basisu::imagef& img : hdr_images)
			params.m_source_images_hdr.push_back(img);
		if (setup)
			setup(params);
		basisu::basis_compressor comp;
		stdout_capture cap_err(stderr);
		stdout_capture cap_out;
		if (comp.init(params))
		{
			r.m_ec = comp.process();
			if (r.m_ec == basisu::basis_compressor::cECSuccess)
				r.m_ktx2 = comp.get_output_ktx2_file();
		}
		r.m_out = cap_out.finish();
		r.m_err = cap_err.finish();
		return r;
	}

	static uint32_t rs_count(const std::string& s, const char* pSub)
	{
		uint32_t n = 0;
		for (size_t pos = s.find(pSub); pos != std::string::npos; pos = s.find(pSub, pos + 1))
			n++;
		return n;
	}

	// A 61x37 LDR test image (mips_test_image()-like content, varying alpha).
	static basisu::image rs_ldr_image(uint32_t w, uint32_t h, uint32_t seed)
	{
		basisu::image img(w, h);
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++)
			{
				const uint32_t n = (x * 7919u + y * 104729u + seed * 1299709u) * 2654435761u;
				img(x, y).set((int)((x * 255) / basisu::maximum<uint32_t>(1, w - 1) + (n >> 29)) & 255, (int)(y * 255 / basisu::maximum<uint32_t>(1, h - 1)) & 255,
					(int)((x ^ y) * 9 + seed * 40) & 255, (int)((x * 5 + y * 3 + seed * 17) & 255));
			}
		return img;
	}

	static basisu::imagef rs_hdr_image(uint32_t w, uint32_t h, uint32_t seed, float peak)
	{
		basisu::imagef img(w, h);
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++)
				img(x, y).set(0.01f + peak * (float)((x * 13 + y * 7 + seed) % 31) / 30.0f, 0.5f + 0.25f * (float)y / (float)basisu::maximum<uint32_t>(1, h - 1),
					0.1f + 0.05f * (float)((x ^ y ^ seed) & 7), 1.0f);
		return img;
	}

	// The 90-degree step normal map: +X (255,128,128) on the left half, +Y (128,255,128) on the right.
	static basisu::image rs_step_normals(uint32_t w, uint32_t h)
	{
		basisu::image img(w, h);
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++)
				img(x, y) = (x < w / 2) ? basisu::color_rgba(255, 128, 128, 255) : basisu::color_rgba(128, 255, 128, 255);
		return img;
	}

	// The largest |length - 1| of the image's normals (renormalize_normal_map()'s mapping), skipping the (128,128,128) "no normal" texels.
	static float rs_max_len_err(const basisu::image& img)
	{
		float m = 0.0f;
		for (uint32_t y = 0; y < img.get_height(); y++)
			for (uint32_t x = 0; x < img.get_width(); x++)
			{
				const basisu::color_rgba& c = img(x, y);
				if ((c.r == 128) && (c.g == 128) && (c.b == 128))
					continue;
				basisu::vec3F v(c.r, c.g, c.b);
				v = (v * (2.0f / 255.0f)) - basisu::vec3F(1.0f);
				m = basisu::maximum(m, fabsf(v.length() - 1.0f));
			}
		return m;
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

	void check_resample()
	{
		const basisu::image src = rs_ldr_image(61, 37, 1);
		const uint32_t DW = 100, DH = 60;
		auto resized = [&](const basisu::image& s, bool srgb, const char* pFilter, float scale) {
			basisu::image d(DW, DH);
			if (!basisu::image_resample(s, d, srgb, pFilter, scale, false, 0, 4))
				d.clear();
			return d;
		};
		auto set_size = [](basisu::basis_compressor_params& p) { p.m_resample_width = 100; p.m_resample_height = 60; };

		// The default is tent, kernel scale 1.0, edges clamped, 4 components, in linear light for sRGB data: the same bytes as encoding the image
		// resampled that way in memory. -resample_factor goes the same way.
		if (case_begin("resample/default_tent"))
		{
			basisu::basis_compressor_params p;
			if ((p.m_resample_filter != "tent") || (p.m_resample_filter_scale != 1.0f))
				case_fail("defaults: \"%s\" %f, expected \"tent\" 1.0", p.m_resample_filter.c_str(), (float)p.m_resample_filter_scale);
			p.m_resample_filter = "box";
			p.m_resample_filter_scale = 2.0f;
			p.clear();
			if ((p.m_resample_filter != "tent") || (p.m_resample_filter_scale != 1.0f) || (p.m_resample_filter_scale.was_changed()))
				case_fail("clear() didn't restore \"tent\" 1.0");
			const basisu::image pre = resized(src, true, "tent", 1.0f);
			const rs_result a = rs_encode(true, true, { src }, {}, set_size);
			const rs_result b = rs_encode(true, true, { pre }, {}, nullptr);
			if ((!pre.get_total_pixels()) || (a.m_ec != basisu::basis_compressor::cECSuccess) || (b.m_ec != basisu::basis_compressor::cECSuccess))
				case_fail("encode failed: %u %u", (uint32_t)a.m_ec, (uint32_t)b.m_ec);
			else if (a.m_ktx2 != b.m_ktx2)
				case_fail("-resample 100 60 differs from encoding the in-memory tent resample");
			// resample_factor: ceil(61 * 2) x ceil(37 * 2) = 122x74
			basisu::image pre2(122, 74);
			const rs_result c = rs_encode(true, true, { src }, {}, [](basisu::basis_compressor_params& p) { p.m_resample_factor = 2.0f; });
			if ((!basisu::image_resample(src, pre2, true, "tent", 1.0f, false, 0, 4)) || (c.m_ec != basisu::basis_compressor::cECSuccess) ||
				(c.m_ktx2 != rs_encode(true, true, { pre2 }, {}, nullptr).m_ktx2))
				case_fail("-resample_factor 2 differs from encoding the in-memory tent resample");
			if (a.m_out.size() || a.m_err.size() || c.m_out.size() || c.m_err.size())
				case_fail("unexpected output: \"%s\" \"%s\" \"%s\" \"%s\"", a.m_out.c_str(), a.m_err.c_str(), c.m_out.c_str(), c.m_err.c_str());
			case_end();
		}

		// "box" is exactly the old call (image_resample(src, dst, m_perceptual, "box")), sRGB and linear.
		if (case_begin("resample/box_is_old_output"))
		{
			for (bool srgb : { true, false })
			{
				basisu::image pre(DW, DH);
				const bool ok = basisu::image_resample(src, pre, srgb, "box");
				const rs_result a = rs_encode(true, srgb, { src }, {}, [&](basisu::basis_compressor_params& p) { set_size(p); p.m_resample_filter = "box"; });
				if ((!ok) || (a.m_ec != basisu::basis_compressor::cECSuccess) || (a.m_ktx2 != rs_encode(true, srgb, { pre }, {}, nullptr).m_ktx2))
					case_fail("%s: box differs from the old call", srgb ? "sRGB" : "linear");
			}
			case_end();
		}

		// The filter and the scale take effect: kaiser and scale 2.0 each give a different file from the default, and match their in-memory resample.
		if (case_begin("resample/filter_and_scale"))
		{
			const rs_result def = rs_encode(true, true, { src }, {}, set_size);
			const rs_result k = rs_encode(true, true, { src }, {}, [&](basisu::basis_compressor_params& p) { set_size(p); p.m_resample_filter = "kaiser"; });
			const rs_result s2 = rs_encode(true, true, { src }, {}, [&](basisu::basis_compressor_params& p) { set_size(p); p.m_resample_filter_scale = 2.0f; });
			if ((def.m_ec != basisu::basis_compressor::cECSuccess) || (k.m_ec != basisu::basis_compressor::cECSuccess) || (s2.m_ec != basisu::basis_compressor::cECSuccess))
				case_fail("encode failed");
			else
			{
				if ((k.m_ktx2 == def.m_ktx2) || (s2.m_ktx2 == def.m_ktx2) || (k.m_ktx2 == s2.m_ktx2))
					case_fail("kaiser / scale 2.0 / the default don't all differ");
				if (k.m_ktx2 != rs_encode(true, true, { resized(src, true, "kaiser", 1.0f) }, {}, nullptr).m_ktx2)
					case_fail("kaiser differs from its in-memory resample");
				if (s2.m_ktx2 != rs_encode(true, true, { resized(src, true, "tent", 2.0f) }, {}, nullptr).m_ktx2)
					case_fail("tent at scale 2.0 differs from its in-memory resample");
			}
			case_end();
		}

		// Linear box enlarging = nearest neighbour: dst texel i takes src texel floor((i + 0.5) * S / D) (checked in memory, then through the encoder).
		if (case_begin("resample/linear_box_is_nearest"))
		{
			basisu::image nn(DW, DH);
			for (uint32_t y = 0; y < DH; y++)
				for (uint32_t x = 0; x < DW; x++)
					nn(x, y) = src((uint32_t)(((x + 0.5) * 61.0) / DW), (uint32_t)(((y + 0.5) * 37.0) / DH));
			const basisu::image box = resized(src, false, "box", 1.0f);
			if (!rs_same(box, nn))
				case_fail("the linear box resample isn't nearest neighbour");
			const rs_result a = rs_encode(true, false, { src }, {}, [&](basisu::basis_compressor_params& p) { set_size(p); p.m_resample_filter = "box"; });
			if ((a.m_ec != basisu::basis_compressor::cECSuccess) || (a.m_ktx2 != rs_encode(true, false, { nn }, {}, nullptr).m_ktx2))
				case_fail("the encoder's linear box resample isn't nearest neighbour");
			case_end();
		}

		// Without cResize, resampling always clamps: m_mip_wrapping (true or false) doesn't change it (no mips here, so the whole file is the same); and it equals
		// the clamped in-memory resample, which differs from the wrapped one.
		if (case_begin("resample/clamp_not_mip_wrapping"))
		{
			const rs_result a = rs_encode(true, true, { src }, {}, [&](basisu::basis_compressor_params& p) { set_size(p); p.m_mip_wrapping = true; });
			const rs_result b = rs_encode(true, true, { src }, {}, [&](basisu::basis_compressor_params& p) { set_size(p); p.m_mip_wrapping = false; });
			basisu::image wrapped(DW, DH);
			basisu::image_resample(src, wrapped, true, "tent", 1.0f, true, 0, 4);
			if ((a.m_ec != basisu::basis_compressor::cECSuccess) || (a.m_ktx2 != b.m_ktx2))
				case_fail("m_mip_wrapping changed the resampled level 0");
			else if (rs_same(wrapped, resized(src, true, "tent", 1.0f)))
				case_fail("the wrapped resample equals the clamped one (the case proves nothing)");
			case_end();
		}

		// HDR: always tent, with m_resample_filter_scale; another filter is ignored with one warning per run (a 2-image run); tent gives none.
		if (case_begin("resample/hdr"))
		{
			const std::vector<basisu::imagef> hsrc = { rs_hdr_image(61, 37, 1, 4.0f), rs_hdr_image(61, 37, 2, 4.0f) };
			const char* pWarn = "-resample_filter \"kaiser\" ignored for HDR images: HDR resampling always uses tent";
			const rs_result def = rs_encode(false, false, {}, hsrc, set_size);
			const rs_result k = rs_encode(false, false, {}, hsrc, [&](basisu::basis_compressor_params& p) { set_size(p); p.m_resample_filter = "kaiser"; });
			const rs_result s2 = rs_encode(false, false, {}, hsrc, [&](basisu::basis_compressor_params& p) { set_size(p); p.m_resample_filter_scale = 2.0f; });
			if ((def.m_ec != basisu::basis_compressor::cECSuccess) || (k.m_ec != basisu::basis_compressor::cECSuccess) || (s2.m_ec != basisu::basis_compressor::cECSuccess))
				case_fail("encode failed");
			else
			{
				if (k.m_ktx2 != def.m_ktx2)
					case_fail("kaiser changed the HDR output");
				if (rs_count(k.m_out, pWarn) != 1)
					case_fail("expected the HDR filter warning once on stdout, got: \"%s\"", k.m_out.c_str());
				if (rs_count(def.m_out, "ignored for HDR") || rs_count(s2.m_out, "ignored for HDR") || k.m_err.size() || def.m_err.size())
					case_fail("unexpected output: \"%s\" \"%s\" \"%s\" \"%s\"", def.m_out.c_str(), s2.m_out.c_str(), k.m_err.c_str(), def.m_err.c_str());
				if (s2.m_ktx2 == def.m_ktx2)
					case_fail("scale 2.0 didn't change the HDR output");
				std::vector<basisu::imagef> pre(2);
				for (uint32_t i = 0; i < 2; i++)
				{
					pre[i].resize(DW, DH);
					basisu::image_resample(hsrc[i], pre[i], "tent", 1.0f, false, 0, 4);
				}
				if (def.m_ktx2 != rs_encode(false, false, {}, pre, nullptr).m_ktx2)
					case_fail("HDR -resample differs from encoding the in-memory tent resample");
			}
			// No resampling: no warning, even with kaiser.
			const rs_result none = rs_encode(false, false, {}, hsrc, [](basisu::basis_compressor_params& p) { p.m_resample_filter = "kaiser"; });
			if ((none.m_ec != basisu::basis_compressor::cECSuccess) || rs_count(none.m_out, "ignored for HDR"))
				case_fail("without resampling: error %u, or the warning printed", (uint32_t)none.m_ec);

			// Tent never overshoots (non-negative weights): in memory, min >= 0 and max <= the source's max, up and down.
			const basisu::imagef bright = rs_hdr_image(61, 37, 3, 50000.0f);
			float src_max = 0.0f;
			for (uint32_t y = 0; y < bright.get_height(); y++)
				for (uint32_t x = 0; x < bright.get_width(); x++)
					for (uint32_t c = 0; c < 3; c++)
						src_max = basisu::maximum(src_max, bright(x, y)[c]);
			for (uint32_t t = 0; t < 2; t++)
			{
				basisu::imagef d(t ? 23 : 130, t ? 15 : 77);
				if (!basisu::image_resample(bright, d, "tent", t ? 2.0f : 1.0f, false, 0, 4))
					case_fail("HDR in-memory resample failed");
				for (uint32_t y = 0; y < d.get_height(); y++)
					for (uint32_t x = 0; x < d.get_width(); x++)
						for (uint32_t c = 0; c < 3; c++)
							if ((!(d(x, y)[c] >= 0.0f)) || (d(x, y)[c] > src_max * (1.0f + 1e-6f)))
							{
								case_fail("HDR tent resample out of bounds: %f (source max %f)", d(x, y)[c], src_max);
								y = d.get_height(); x = d.get_width(); break;
							}
			}

			// KTXmapRange: an image too bright for ASTC HDR is scaled from the source (prepass), so resampling doesn't change the key.
			const std::vector<basisu::imagef> hot = { rs_hdr_image(61, 37, 4, 200000.0f) };
			const rs_result h0 = rs_encode(false, false, {}, hot, nullptr), h1 = rs_encode(false, false, {}, hot, set_size);
			ktx2_transcoder ta, tb;
			const basisu::uint8_vec* pa = nullptr, * pb = nullptr;
			if ((h0.m_ec != basisu::basis_compressor::cECSuccess) || (h1.m_ec != basisu::basis_compressor::cECSuccess) ||
				(!ta.init(h0.m_ktx2.data(), h0.m_ktx2.size_u32())) || (!tb.init(h1.m_ktx2.data(), h1.m_ktx2.size_u32())))
				case_fail("HDR KTXmapRange: encode failed");
			else if ((pa = ta.find_key("KTXmapRange")) == nullptr)
				case_fail("HDR KTXmapRange: no KTXmapRange key (the image wasn't scaled, so the check proves nothing)");
			else if (((pb = tb.find_key("KTXmapRange")) == nullptr) || (*pa != *pb))
				case_fail("HDR KTXmapRange: resampling changed the key");
			case_end();
		}

		// m_renormalize: once, after resampling, before the swizzle (in the encoder: resample, renormalize, swizzle). With a swizzle (rrrg, as
		// -separate_rg_to_color_alpha) X survives: the renormalize sees the source XYZ, not the swizzled RRR.
		if (case_begin("resample/renorm"))
		{
			const basisu::image step = rs_step_normals(61, 37);
			const basisu::image plain = resized(step, false, "tent", 1.0f);
			basisu::image renormed = plain;
			renormed.renormalize_normal_map();
			if (rs_max_len_err(plain) <= 0.077f)
				case_fail("the resampled step has no texel more than 0.077 off unit length (the case proves nothing)");
			if (rs_max_len_err(renormed) > 0.077f)
				case_fail("a renormalized texel is %f off unit length", rs_max_len_err(renormed));
			const rs_result a = rs_encode(true, false, { step }, {}, [&](basisu::basis_compressor_params& p) { set_size(p); p.m_renormalize = true; });
			const rs_result off = rs_encode(true, false, { step }, {}, set_size);
			if ((a.m_ec != basisu::basis_compressor::cECSuccess) || (a.m_ktx2 != rs_encode(true, false, { renormed }, {}, nullptr).m_ktx2))
				case_fail("-renorm + resample differs from resample then renormalize_normal_map()");
			if ((off.m_ec != basisu::basis_compressor::cECSuccess) || (off.m_ktx2 != rs_encode(true, false, { plain }, {}, nullptr).m_ktx2))
				case_fail("resample without -renorm differs from the plain resample");

			// With a swizzle (rrrg): resample, renormalize the source XYZ, then swizzle; no warning (2-image run).
			basisu::image sw = renormed;
			for (uint32_t y = 0; y < sw.get_height(); y++)
				for (uint32_t x = 0; x < sw.get_width(); x++)
				{
					const basisu::color_rgba c = sw(x, y);
					sw(x, y).set(c.r, c.r, c.r, c.g);
				}
			const rs_result b = rs_encode(true, false, { step, step }, {}, [&](basisu::basis_compressor_params& p) {
				set_size(p); p.m_renormalize = true; p.m_swizzle[0] = 0; p.m_swizzle[1] = 0; p.m_swizzle[2] = 0; p.m_swizzle[3] = 1; });
			if ((b.m_ec != basisu::basis_compressor::cECSuccess) || (b.m_ktx2 != rs_encode(true, false, { sw, sw }, {}, nullptr).m_ktx2))
				case_fail("-renorm + swizzle + resample differs from resample, renormalize, swizzle");
			if ((rs_count(a.m_out, "arning")) || (rs_count(b.m_out, "arning")) || (rs_count(b.m_out, "renorm")))
				case_fail("unexpected output: \"%s\" / \"%s\"", a.m_out.c_str(), b.m_out.c_str());
			case_end();
		}

		// m_mip_renormalize + a non-identity swizzle: generated mips are made from the swizzled level 0 and renormalized there (kept as is, owner
		// 2026-11-25), with one warning per output file (a 2-image run). The output is the same as encoding the pre-swizzled images with no
		// swizzle. No warning without generated levels (no m_mip_gen, a single level, supplied levels), with the identity swizzle, or for HDR.
		if (case_begin("resample/mip_renorm_swizzle"))
		{
			const char* pWarn = "Warning: -mip_renorm with swizzle rrrg: mip levels 1+ are made from the swizzled level 0 and then renormalized";
			const basisu::image step = rs_step_normals(61, 37);
			basisu::image sw = step;
			for (uint32_t y = 0; y < sw.get_height(); y++)
				for (uint32_t x = 0; x < sw.get_width(); x++)
				{
					const basisu::color_rgba c = sw(x, y);
					sw(x, y).set(c.r, c.r, c.r, c.g);
				}
			auto rrrg = [](basisu::basis_compressor_params& p) { p.m_swizzle[0] = 0; p.m_swizzle[1] = 0; p.m_swizzle[2] = 0; p.m_swizzle[3] = 1; };
			auto mips = [](basisu::basis_compressor_params& p) { p.m_mip_gen = true; p.m_mip_renormalize = true; };
			const rs_result a = rs_encode(true, false, { step, step }, {}, [&](basisu::basis_compressor_params& p) { mips(p); rrrg(p); });
			const rs_result ref = rs_encode(true, false, { sw, sw }, {}, mips);
			if ((a.m_ec != basisu::basis_compressor::cECSuccess) || (ref.m_ec != basisu::basis_compressor::cECSuccess))
				case_fail("encode failed: %u %u", (uint32_t)a.m_ec, (uint32_t)ref.m_ec);
			else if (a.m_ktx2 != ref.m_ktx2)
				case_fail("-mip_renorm + swizzle differs from encoding the swizzled images (the behaviour changed)");
			if ((rs_count(a.m_out, pWarn) != 1) || (rs_count(a.m_out, "Warning") != 1) || a.m_err.size())
				case_fail("expected the warning once on stdout, nothing on stderr: \"%s\" / \"%s\"", a.m_out.c_str(), a.m_err.c_str());
			if (rs_count(ref.m_out, "-mip_renorm"))
				case_fail("identity swizzle warned: \"%s\"", ref.m_out.c_str());

			// Any non-identity swizzle names itself (abgr).
			const rs_result b = rs_encode(true, false, { step }, {}, [&](basisu::basis_compressor_params& p) {
				mips(p); p.m_swizzle[0] = 3; p.m_swizzle[1] = 2; p.m_swizzle[2] = 1; p.m_swizzle[3] = 0; });
			if ((b.m_ec != basisu::basis_compressor::cECSuccess) || (rs_count(b.m_out, "Warning: -mip_renorm with swizzle abgr: ") != 1))
				case_fail("abgr: error %u, stdout \"%s\"", (uint32_t)b.m_ec, b.m_out.c_str());

			// No warning: no mips, a single level (m_mip_smallest_dimension above the size), no m_mip_renormalize, supplied levels, HDR.
			const rs_result n1 = rs_encode(true, false, { step }, {}, [&](basisu::basis_compressor_params& p) { rrrg(p); p.m_mip_renormalize = true; });
			const rs_result n2 = rs_encode(true, false, { step }, {}, [&](basisu::basis_compressor_params& p) { mips(p); rrrg(p); p.m_mip_smallest_dimension = 64; });
			const rs_result n3 = rs_encode(true, false, { step }, {}, [&](basisu::basis_compressor_params& p) { rrrg(p); p.m_mip_gen = true; });
			basisu::image l1(30, 18), l2(15, 9);
			basisu::image_resample(step, l1, false, "box", 1.0f, false, 0, 4);
			basisu::image_resample(l1, l2, false, "box", 1.0f, false, 0, 4);
			const rs_result n4 = rs_encode(true, false, { step }, {}, [&](basisu::basis_compressor_params& p) {
				mips(p); rrrg(p); p.m_source_mipmap_images.resize(1); p.m_source_mipmap_images[0].push_back(l1); p.m_source_mipmap_images[0].push_back(l2); });
			const rs_result n5 = rs_encode(false, false, {}, { rs_hdr_image(61, 37, 1, 4.0f) }, [&](basisu::basis_compressor_params& p) { mips(p); rrrg(p); });
			const rs_result* const pNone[] = { &n1, &n2, &n3, &n4, &n5 };
			for (uint32_t i = 0; i < 5; i++)
				if ((pNone[i]->m_ec != basisu::basis_compressor::cECSuccess) || rs_count(pNone[i]->m_out, "-mip_renorm") || pNone[i]->m_err.size())
					case_fail("no-warning case %u: error %u, stdout \"%s\", stderr \"%s\"", i + 1, (uint32_t)pNone[i]->m_ec, pNone[i]->m_out.c_str(), pNone[i]->m_err.c_str());
			case_end();
		}

		// HDR source images with an LDR format (combo audit S3). set_format_mode(ETC1S / UASTC LDR 4x4) switches to UASTC HDR 4x4 with one
		// warning, like XUASTC/ASTC LDR (the same file as the UASTC HDR 4x4 encode); the untouched default (m_hdr never set, as "basisu x.exr")
		// switches silently. XUBC7 (LDR only) fails reading the source images, with an error on stderr that says why.
		if (case_begin("resample/hdr_input_ldr_format"))
		{
			const std::vector<basisu::imagef> hsrc = { rs_hdr_image(61, 37, 1, 4.0f) };
			const rs_result ref = rs_encode(false, false, {}, hsrc, nullptr);
			struct fc { basis_tex_format m_fmt; const char* m_pName; };
			static const fc s_fmts[] = { { basis_tex_format::cETC1S, "ETC1S" }, { basis_tex_format::cUASTC_LDR_4x4, "UASTC LDR 4x4" }, { basis_tex_format::cXUASTC_LDR_6x6, "XUASTC/ASTC LDR" },
				{ basis_tex_format::cASTC_LDR_4x4, "XUASTC/ASTC LDR" } };
			if ((ref.m_ec != basisu::basis_compressor::cECSuccess) || rs_count(ref.m_out, "Warning") || ref.m_err.size())
				case_fail("UASTC HDR 4x4: error %u, stdout \"%s\", stderr \"%s\"", (uint32_t)ref.m_ec, ref.m_out.c_str(), ref.m_err.c_str());
			for (const fc& f : s_fmts)
			{
				const rs_result a = rs_encode(false, false, {}, hsrc, [&](basisu::basis_compressor_params& p) { p.set_format_mode(f.m_fmt); });
				const std::string warn = std::string("Warning: HDR source image(s): the selected LDR format (") + f.m_pName + ") can't be used, encoding to UASTC_HDR_4x4 instead\n";
				if ((a.m_ec != basisu::basis_compressor::cECSuccess) || (a.m_ktx2 != ref.m_ktx2))
					case_fail("%s: error %u, or not the UASTC HDR 4x4 file", f.m_pName, (uint32_t)a.m_ec);
				if ((rs_count(a.m_out, warn.c_str()) != 1) || (rs_count(a.m_out, "Warning") != 1) || a.m_err.size())
					case_fail("%s: expected the warning once on stdout, nothing on stderr: \"%s\" / \"%s\"", f.m_pName, a.m_out.c_str(), a.m_err.c_str());
			}

			// The untouched default: a fresh basis_compressor_params is ETC1S with m_hdr never set (rs_encode always calls set_format_mode(), so
			// undo its marks): no warning, the UASTC HDR 4x4 file (rs_encode's effort settings are kept).
			const rs_result d = rs_encode(false, false, {}, hsrc, [&](basisu::basis_compressor_params& p) {
				p.set_format_mode(basis_tex_format::cETC1S); p.m_hdr.set_changed(false); p.m_uastc.set_changed(false); });
			if ((d.m_ec != basisu::basis_compressor::cECSuccess) || (d.m_ktx2 != ref.m_ktx2) || rs_count(d.m_out, "Warning") || d.m_err.size())
				case_fail("default format: error %u, a different file, or output: \"%s\" / \"%s\"", (uint32_t)d.m_ec, d.m_out.c_str(), d.m_err.c_str());

			// XUBC7: an error naming the problem (no source file names here), no warning, no file.
			const rs_result x = rs_encode(false, false, {}, hsrc, [&](basisu::basis_compressor_params& p) { p.set_format_mode(basis_tex_format::cXUBC7); });
			if ((x.m_ec != basisu::basis_compressor::cECFailedReadingSourceImages) || x.m_ktx2.size() ||
				(rs_count(x.m_err, "HDR source images need an HDR format (such as UASTC HDR 4x4); XUBC7 is LDR only") != 1) || rs_count(x.m_out, "Warning"))
				case_fail("XUBC7: error %u, stdout \"%s\", stderr \"%s\"", (uint32_t)x.m_ec, x.m_out.c_str(), x.m_err.c_str());

			// XUBC7 with LDR images still works.
			const rs_result xl = rs_encode(true, false, { rs_ldr_image(61, 37, 1) }, {}, [&](basisu::basis_compressor_params& p) { p.set_format_mode(basis_tex_format::cXUBC7); });
			if ((xl.m_ec != basisu::basis_compressor::cECSuccess) || rs_count(xl.m_err, "XUBC7"))
				case_fail("XUBC7 with LDR images: error %u, stderr \"%s\"", (uint32_t)xl.m_ec, xl.m_err.c_str());
			case_end();
		}

#ifdef NDEBUG
		// An unknown filter name (names are case sensitive) fails init(), with the error on stderr. Release only: Debug asserts (caller error).
		if (case_begin("resample/unknown_filter"))
		{
			for (const char* pName : { "bogus", "Tent", "" })
			{
				const rs_result a = rs_encode(true, true, { src }, {}, [&](basisu::basis_compressor_params& p) { p.m_resample_filter = pName; });
				if ((a.m_ec != basisu::basis_compressor::cECFailedInitializing) || (rs_count(a.m_err, "unknown m_resample_filter") != 1))
					case_fail("\"%s\": error %u, stderr \"%s\"", pName, (uint32_t)a.m_ec, a.m_err.c_str());
			}
			case_end();
		}
#endif

		// P0/P1 safety regressions for classic Resampler, Fast 2D RGBA Resampler, and image_resample() overloads.
		if (case_begin("resample/resampler_safety"))
		{
			// 1. find_resample_filter(nullptr) must safely return -1.
			if (basisu::find_resample_filter(nullptr) != -1)
				case_fail("find_resample_filter(nullptr) did not return -1");
			if (basisu::find_resample_filter("does_not_exist") != -1)
				case_fail("find_resample_filter(\"does_not_exist\") did not return -1");

			// 2. Resampler::reflect(INT_MIN, ...) must stay in-bounds without signed overflow UB.
			for (int op = 0; op < 3; op++)
			{
				const basisu::Resampler::Boundary_Op bop = (basisu::Resampler::Boundary_Op)op;
				const int r0 = basisu::Resampler::reflect(INT_MIN, 16, bop);
				const int r1 = basisu::Resampler::reflect(INT_MIN, 1, bop);
				const int r2 = basisu::Resampler::reflect(INT_MAX, 16, bop);
				if ((r0 < 0) || (r0 >= 16) || (r1 != 0) || (r2 < 0) || (r2 >= 16))
					case_fail("Resampler::reflect extreme input out of bounds (op=%d: %d, %d, %d)", op, r0, r1, r2);
			}

			// 3. Large downscales (8192x1 -> 1x1 and 16384x1 -> 1x1) with wide filters (kaiser, lanczos12)
			//    previously overflowed uint16_t Contrib_List::n. Verify both fast & scalar paths succeed and match.
			for (const uint32_t wide_w : { 8192u, 16384u })
			{
				for (const char* pFilt : { "kaiser", "lanczos12" })
				{
					basisu::image wide_src(wide_w, 1);
					for (uint32_t x = 0; x < wide_w; x++)
						wide_src(x, 0).set((uint8_t)((x * 37u) & 255u), (uint8_t)((x * 73u + 11u) & 255u), (uint8_t)((x * 131u + 5u) & 255u), (uint8_t)((x * 19u + 200u) & 255u));

					basisu::image dst_fast(1, 1), dst_sc(1, 1);
					if (!basisu::image_resample(wide_src, dst_fast, true, pFilt, 1.0f, false, 0, 4, -1.0f, nullptr, true))
						case_fail("wide %ux1 -> 1x1 %s fast image_resample failed", wide_w, pFilt);
					else if (!basisu::image_resample(wide_src, dst_sc, true, pFilt, 1.0f, false, 0, 4, -1.0f, nullptr, false))
						case_fail("wide %ux1 -> 1x1 %s scalar image_resample failed", wide_w, pFilt);
					else
					{
						const basisu::color_rgba f = dst_fast(0, 0), s = dst_sc(0, 0);
						const char* pFPVariant = fp_variant();
						const bool is_x87_fp = (pFPVariant != nullptr) && (strcmp(pFPVariant, "x87") == 0);
						const bool wide_ok = is_x87_fp
							? ((std::abs((int)f.r - (int)s.r) <= 1) && (std::abs((int)f.g - (int)s.g) <= 1) &&
							   (std::abs((int)f.b - (int)s.b) <= 1) && (std::abs((int)f.a - (int)s.a) <= 1))
							: (f == s);
						if (!wide_ok)
							case_fail("wide %ux1 -> 1x1 %s fast != scalar: fast=(%u,%u,%u,%u) sc=(%u,%u,%u,%u)",
								wide_w, pFilt, f.r, f.g, f.b, f.a, s.r, s.g, s.b, s.a);
					}
				}
			}

			// 4. Invalid filter_scale / filter_scale_y (<=0, NaN, Inf), invalid channel slices, invalid dims,
			//    and unknown filter even on 1:1 size must cleanly return false.
			{
				basisu::image img4(4, 4), dst4(4, 4), dst2(2, 2);
				img4.set_all(basisu::color_rgba(10, 20, 30, 40));
				const float qnan = std::numeric_limits<float>::quiet_NaN();
				const float pinf = std::numeric_limits<float>::infinity();
				const float ninf = -pinf;
				for (const float bad_s : { 0.0f, -1.0f, qnan, pinf, ninf })
				{
					if (basisu::image_resample(img4, dst2, true, "kaiser", bad_s, false, 0, 4))
						case_fail("LDR image_resample accepted invalid filter_scale=%g", bad_s);
				}
				for (const float bad_sy : { 0.0f, qnan, pinf, ninf })
				{
					if (basisu::image_resample(img4, dst2, true, "kaiser", 1.0f, false, 0, 4, bad_sy))
						case_fail("LDR image_resample accepted invalid filter_scale_y=%g", bad_sy);
				}
				if (basisu::image_resample(img4, dst2, true, "kaiser", 1.0f, false, 3, 2))
					case_fail("LDR image_resample accepted first_comp=3, num_comps=2");
				if (basisu::image_resample(img4, dst2, true, "kaiser", 1.0f, false, 0, 0))
					case_fail("LDR image_resample accepted num_comps=0");
				if (basisu::image_resample(img4, dst4, true, "nonexistent_filter_1to1", 1.0f, false, 0, 4))
					case_fail("LDR image_resample accepted unknown filter on 1:1 size");

				// 1:1 partial-channel copy must preserve untouched channels (0 and 3).
				dst4.set_all(basisu::color_rgba(0xAA, 0xBB, 0xCC, 0xDD));
				if (!basisu::image_resample(img4, dst4, false, "kaiser", 1.0f, false, 1, 2))
					case_fail("LDR 1:1 partial-channel image_resample failed");
				else
				{
					const basisu::color_rgba p = dst4(2, 2);
					if ((p.r != 0xAA) || (p.g != 20) || (p.b != 30) || (p.a != 0xDD))
						case_fail("LDR 1:1 partial-channel overwrote untouched channels: (%u,%u,%u,%u)", p.r, p.g, p.b, p.a);
				}

				// Same checks for HDR imagef overload.
				basisu::imagef fsrc4(4, 4), fdst4(4, 4), fdst2(2, 2);
				fsrc4.set_all(basisu::vec4F(1.0f, 2.0f, 3.0f, 4.0f));
				for (const float bad_s : { 0.0f, -0.5f, qnan, pinf, ninf })
				{
					if (basisu::image_resample(fsrc4, fdst2, "kaiser", bad_s, false, 0, 4))
						case_fail("HDR image_resample accepted invalid filter_scale=%g", bad_s);
				}
				if (basisu::image_resample(fsrc4, fdst2, "kaiser", 1.0f, false, 2, 3))
					case_fail("HDR image_resample accepted first_comp=2, num_comps=3");
				if (basisu::image_resample(fsrc4, fdst4, "nonexistent_filter_1to1", 1.0f, false, 0, 4))
					case_fail("HDR image_resample accepted unknown filter on 1:1 size");

				fdst4.set_all(basisu::vec4F(9.0f, 8.0f, 7.0f, 6.0f));
				if (!basisu::image_resample(fsrc4, fdst4, "kaiser", 1.0f, false, 1, 2))
					case_fail("HDR 1:1 partial-channel image_resample failed");
				else
				{
					const basisu::vec4F p = fdst4(2, 2);
					if ((p[0] != 9.0f) || (p[1] != 2.0f) || (p[2] != 3.0f) || (p[3] != 6.0f))
						case_fail("HDR 1:1 partial-channel overwrote untouched channels: (%g,%g,%g,%g)", p[0], p[1], p[2], p[3]);
				}
			}

			// 5. Direct Resampler safety: invalid dims, bad filter, non-finite filter_scale/src_ofs,
			//    put_line()/get_line() after failed ctor, and NaN / -0.0f clamping.
			{
				const float qnan = std::numeric_limits<float>::quiet_NaN();
				const float pinf = std::numeric_limits<float>::infinity();
				const float dummy_row[4] = { 0.0f, 0.25f, 0.5f, 1.0f };

				basisu::Resampler r_bad_filt(4, 4, 2, 2, basisu::Resampler::BOUNDARY_CLAMP, 0.0f, 1.0f, "bogus_filter_xyz");
				if (r_bad_filt.status() != basisu::Resampler::STATUS_BAD_FILTER_NAME)
					case_fail("Resampler bad filter status=%d", (int)r_bad_filt.status());
				if (r_bad_filt.put_line(dummy_row) || (r_bad_filt.get_line() != nullptr))
					case_fail("Resampler put_line/get_line succeeded after bad filter ctor");

				basisu::Resampler r_bad_dim0(0, 4, 2, 2);
				if ((r_bad_dim0.status() == basisu::Resampler::STATUS_OKAY) || r_bad_dim0.put_line(dummy_row) || (r_bad_dim0.get_line() != nullptr))
					case_fail("Resampler accepted src_x=0");

				basisu::Resampler r_bad_dim_hi(BASISU_RESAMPLER_MAX_DIMENSION + 1, 4, 2, 2);
				if ((r_bad_dim_hi.status() == basisu::Resampler::STATUS_OKAY) || r_bad_dim_hi.put_line(dummy_row) || (r_bad_dim_hi.get_line() != nullptr))
					case_fail("Resampler accepted src_x > MAX_DIMENSION");

				const float ninf = -std::numeric_limits<float>::infinity();
				for (const float bad_s : { 0.0f, -1.0f, qnan, pinf, ninf })
				{
					basisu::Resampler r_bad_scale(4, 4, 2, 2, basisu::Resampler::BOUNDARY_CLAMP, 0.0f, 1.0f, "kaiser", nullptr, nullptr, bad_s, 1.0f);
					if ((r_bad_scale.status() == basisu::Resampler::STATUS_OKAY) || r_bad_scale.put_line(dummy_row) || (r_bad_scale.get_line() != nullptr))
						case_fail("Resampler accepted invalid filter_scale=%g", bad_s);
				}

				basisu::Resampler r_bad_ofs(4, 4, 2, 2, basisu::Resampler::BOUNDARY_CLAMP, 0.0f, 1.0f, "kaiser", nullptr, nullptr, 1.0f, 1.0f, pinf, 0.0f);
				if (r_bad_ofs.status() == basisu::Resampler::STATUS_OKAY)
					case_fail("Resampler accepted Inf src_x_ofs");

				// Narrow box kernel that produces zero total weight on some output pixels must fail cleanly (no float-div-by-zero).
				basisu::Resampler r_narrow(16, 16, 4, 4, basisu::Resampler::BOUNDARY_CLAMP, 0.0f, 1.0f, "box", nullptr, nullptr, 1e-5f, 1.0f);
				if (r_narrow.status() == basisu::Resampler::STATUS_OKAY)
					case_fail("Resampler unexpectedly accepted 1e-5f box scale with zero-weight pixels");

				// NaN sample clamping: must clamp to sample_low (0.0f) rather than propagating NaN;
				// also verify < lo, in-range, and > hi clamping.
				basisu::Resampler r_nan(4, 2, 4, 2, basisu::Resampler::BOUNDARY_CLAMP, 0.0f, 1.0f, "box");
				if (r_nan.status() != basisu::Resampler::STATUS_OKAY)
					case_fail("Resampler r_nan init failed");
				else
				{
					const float row0[4] = { qnan, -0.5f, 0.5f, 1.5f };
					const float row1[4] = { qnan, -0.5f, 0.5f, 1.5f };
					if (!r_nan.put_line(row0) || !r_nan.put_line(row1))
						case_fail("Resampler r_nan put_line failed");
					else
					{
						const float* out0 = r_nan.get_line();
						if (!out0)
							case_fail("Resampler r_nan get_line returned null");
						else if (std::isnan(out0[0]) || (out0[0] != 0.0f) || (out0[1] != 0.0f) || (out0[2] != 0.5f) || (out0[3] != 1.0f))
							case_fail("Resampler clamp_sample unexpected output: (%g, %g, %g, %g)", out0[0], out0[1], out0[2], out0[3]);
					}
				}
			}

			case_end();
		}
	}

	void check_level_count()
	{
		if (case_begin("levelcount/max_mip_levels"))
		{
			struct tc { uint32_t w, h, d, expect; };
			static const tc s_cases[] = {
				{ 1, 1, 1, 1 }, { 1, 1, 0, 1 }, { 0, 0, 0, 1 }, { 2, 1, 1, 2 }, { 3, 3, 1, 2 }, { 4, 4, 1, 3 }, { 5, 5, 1, 3 }, { 7, 7, 1, 3 }, { 8, 8, 1, 4 },
				{ 61, 37, 1, 6 }, { 37, 61, 1, 6 }, { 255, 1, 1, 8 }, { 256, 1, 1, 9 }, { 1, 256, 1, 9 }, { 257, 257, 1, 9 }, { 511, 2, 1, 9 }, { 512, 2, 1, 10 },
				{ 16383, 16383, 1, 14 }, { 16384, 16384, 1, 15 }, { 16384, 1, 0, 15 }, { 16385, 1, 1, 15 }, { 32768, 1, 1, 16 },
				{ 4, 4, 64, 7 }, { 1, 1, 256, 9 }, { 64, 4, 4, 7 }, { 4, 64, 4, 7 }, { 0x7FFFFFFFu, 1, 1, 31 }, { 0x80000000u, 0, 0, 32 }, { 1, 1, 0xFFFFFFFFu, 32 } };
			for (const tc& c : s_cases)
			{
				const uint32_t got = basisu::get_max_mip_levels(c.w, c.h, c.d);
				if (got != c.expect)
					case_fail("get_max_mip_levels(%u, %u, %u) = %u, expected %u", c.w, c.h, c.d, got, c.expect);
			}
			auto halving = [](uint32_t m) { uint32_t n = 1; while (m > 1) { m >>= 1; n++; } return n; };
			uint32_t bad = 0;
			for (uint32_t v = 1; v <= 70000; v++)
				bad += (basisu::get_max_mip_levels(v, 1) != halving(v)) + (basisu::get_max_mip_levels(1, v) != halving(v)) + (basisu::get_max_mip_levels(1, 1, v) != halving(v));
			for (uint32_t b = 0; b < 32; b++)
				for (int64_t k = -1; k <= 1; k++)
				{
					const int64_t v = ((int64_t)1 << b) + k;
					if ((v >= 1) && (v <= 0xFFFFFFFFll))
						bad += (basisu::get_max_mip_levels((uint32_t)v, 1) != halving((uint32_t)v));
				}
			if (bad)
				case_fail("%u get_max_mip_levels() results differ from the halving loop", bad);
			case_end();
		}

		struct shape { uint32_t w, h, max_levels; };
		static const shape s_shapes[] = { { 1, 1, 1 }, { 4, 4, 3 }, { 5, 5, 3 }, { 61, 37, 6 }, { 256, 1, 9 }, { 1, 256, 9 }, { 257, 257, 9 } };
		for (const shape& s : s_shapes)
		{
			if (!case_begin("levelcount/%ux%u", s.w, s.h))
				continue;
			const bytes f = lc_encode(s.w, s.h);
			if (f.size() < 80)
				case_fail("encode failed");
			else if (lc_rd32(f, 40) != s.max_levels)
				case_fail("the encoder wrote levelCount %u, expected the full chain %u", lc_rd32(f, 40), s.max_levels);
			else
			{
				if (!lc_opens(f, s.max_levels))
					case_fail("the full chain (levelCount %u, exactly the maximum) didn't open or transcode", s.max_levels);
				const bytes over = lc_relevel(f, s.max_levels);
				if ((over.size() < 80) || (lc_rd32(over, 40) != s.max_levels + 1))
					case_fail("couldn't build the levelCount %u file", s.max_levels + 1);
				else if (!lc_init_rejects(over))
					case_fail("levelCount %u (the maximum + 1) was accepted", s.max_levels + 1);
				// Control: the full chain rebuilt the same way from levels 0..max-2 (its last level a copy of level max-2, as the over file's is of
				// level max-1) opens and transcodes, so the rejection above comes from the levelCount rule and not from the rebuild. (Setting only
				// levelCount back in the over file isn't a control any more: its extra level's bytes would then lie before the smallest level, which
				// KTX 2.0 sections 2 and 3.13.2 don't allow.) For 1x1 (1 level) the unmodified file above is the control.
				if (s.max_levels > 1)
				{
					const bytes control = lc_relevel(f, s.max_levels - 1);
					if (!lc_opens(control, s.max_levels))
						case_fail("control: the full chain rebuilt from levels 0-%u didn't open or transcode (so the max+1 check proves nothing)", s.max_levels - 2);
				}
			}
			case_end();
		}

		for (uint32_t k = 0; k < 2; k++)
		{
			if (!case_begin(k ? "levelcount/3d" : "levelcount/zero"))
				continue;
			bytes f = lc_encode(4, 4);
			if (f.size() < 80)
				case_fail("encode failed");
			else
			{
				if (k)
					lc_wr32(f, 28, 4);	// pixelDepth 4: 4x4x4, whose maximum is 3 levels, what the file has
				else
					lc_wr32(f, 40, 0);	// levelCount 0
				if (!lc_init_rejects(f))
					case_fail(k ? "pixelDepth 4 was accepted" : "levelCount 0 was accepted");
			}
			case_end();
		}
	}

	// ---------------------------------------------------------------------------------------------------------------------------------------
	// Group kvdstrict: KTX2 section 3.11 key/value data, ktx2_transcoder::read_key_values() (owner 2026-11-15: malformed files are errors).
	// Every case is an 8x8 UASTC LDR 4x4 KTX2 (no supercompression) with its KVD replaced (kv_rebuild(): the levels follow on the next 16-byte boundary).
	// - kvdstrict/valid_*: accepted, opened and transcoded, and find_key() returns every value: no KVD; entries that need 1-3 padding bytes; a
	//   last entry ending exactly at the KVD end (no padding); keys that are prefixes of each other; unsorted unique keys (the spec wants them
	//   sorted, but that is not rejected); 2000 distinct keys.
	// - kvdstrict/trailing_*: 1-3 stray bytes, or a lone 4 byte length (0, 8, 0xFFFFFFFF), after the last entry and its padding: rejected.
	// - kvdstrict/dup_*: a key that appears twice (adjacent, apart, different values, empty values, two empty keys, keys that differ only
	//   after an embedded NUL (a key ends at its first NUL), the last of 2001 keys): rejected.
	// - kvdstrict/no_final_padding: the last entry's padding missing (rejected before 2026-11-15 too): still rejected.
	// Each rejection has a control: the same entries, properly padded, without the tail and with the duplicate renamed, open.
	// ---------------------------------------------------------------------------------------------------------------------------------------
	struct kv_entry { std::string key; std::string value; };

	// The KVD bytes for these entries: keyAndValueByteLength, key, NUL, value, then zero padding to 4 bytes (the KVD starts 4-byte aligned).
	static bytes kv_make(const std::vector<kv_entry>& e, bool pad_last = true)
	{
		bytes k;
		for (size_t i = 0; i < e.size(); i++)
		{
			const uint32_t l = (uint32_t)(e[i].key.size() + 1 + e[i].value.size());
			for (uint32_t b = 0; b < 4; b++)
				k.push_back((uint8_t)(l >> (b * 8)));
			k.append((const uint8_t*)e[i].key.c_str(), e[i].key.size() + 1);
			k.append((const uint8_t*)e[i].value.data(), e[i].value.size());
			if (pad_last || (i + 1 < e.size()))
				while (k.size() & 3)
					k.push_back(0);
		}
		return k;
	}

	// f (no SGD, 16-byte blocks, no supercompression) with its KVD replaced by kvd (no KVD if kvd is empty). The levels follow the new KVD on the
	// next 16-byte boundary (zero mipPadding, KTX 2.0 section 3.13.2), all moved by the same amount. Empty if f isn't such a file.
	static bytes kv_rebuild(const bytes& f, const bytes& kvd)
	{
		if ((f.size() < 80) || lc_rd64(f, 72))
			return bytes();
		const uint32_t ofs = lc_rd32(f, 56), len = lc_rd32(f, 60), levels = lc_rd32(f, 40);
		if ((!ofs) || ((uint64_t)ofs + len > f.size()) || (80 + (uint64_t)levels * 24 > ofs))
			return bytes();
		uint64_t first = f.size();		// the first level's offset (the smallest level's)
		for (uint32_t l = 0; l < levels; l++)
			first = basisu::minimum<uint64_t>(first, lc_rd64(f, 80 + l * 24));
		if (first < (uint64_t)ofs + len)
			return bytes();
		const uint64_t new_first = ((uint64_t)ofs + kvd.size() + 15) & ~(uint64_t)15;
		const int64_t delta = (int64_t)new_first - (int64_t)first;
		bytes o;
		o.append(f.data(), ofs);
		if (kvd.size())
			o.append(kvd.data(), kvd.size());
		while (o.size() < new_first)
			o.push_back(0);
		o.append(f.data() + first, f.size() - (size_t)first);
		lc_wr32(o, 56, kvd.size() ? ofs : 0);
		lc_wr32(o, 60, kvd.size_u32());
		for (uint32_t l = 0; l < levels; l++)
			lc_wr64(o, 80 + l * 24, (uint64_t)((int64_t)lc_rd64(f, 80 + l * 24) + delta));
		return o;
	}

	// ---------------------------------------------------------------------------------------------------------------------------------------
	// Group ktx2strict: the KTX 2.0 rules ktx2_transcoder::init() enforces (owner 2026-11-26: "We do not accept malformed files"; batch
	// ktx2-init-strict). Every crafted file is one valid encoder output with one rule broken; each valid file is the positive control.
	// - ktx2strict/level_size_helper: basist::ktx2_get_level_data_size() against hand-computed sizes (KTX 2.0 section 3.9.7).
	// - ktx2strict/uastc/*: an 8x8 UASTC LDR 4x4 file (no supercompression, full mip chain) and a 6-face cubemap: wrong level sizes (3 faces,
	//   padded, uncompressedByteLength != byteLength), layout (a gap or unaligned level, non-zero mipPadding, overlapping levels, levels largest
	//   first, the DFD inside the level index or after a gap), SGD with scheme 0 or an SGD offset without a length, DFD header fields, a non-square
	//   cubemap, faceCount 3, pixelDepth 1, BasisLZ with UASTC data; the Zstd file with a wrong uncompressedByteLength.
	// - ktx2strict/etc1s/*: BasisLZ global data with trailing bytes or extendedByteLength != 0 (Appendix C), alpha slice fields in a 1-slice file
	//   (C.7.3), a slice past its level (C.7.2), ETC1S without BasisLZ.
	// - ktx2strict/failed_init_*: a failed init() leaves the object cleared; start_transcoding() and transcode_image_level() then refuse.
	// ---------------------------------------------------------------------------------------------------------------------------------------
	static bytes ks_encode(basis_tex_format fmt, uint32_t w, uint32_t h, uint32_t faces, bool zstd)
	{
		basisu::job_pool jpool(2);
		basisu::basis_compressor_params params;
		params.set_format_mode_and_quality_effort(fmt, (fmt == basis_tex_format::cETC1S) ? 75 : -1, 0);
		params.set_srgb_options(false);
		params.m_status_output = false;
		params.m_create_ktx2_file = true;
		params.m_ktx2_uastc_supercompression = zstd ? basist::KTX2_SS_ZSTANDARD : basist::KTX2_SS_NONE;
		params.m_multithreading = true;
		params.m_pJob_pool = &jpool;
		params.m_mip_gen = true;
		if (faces == 6)
			params.m_tex_type = basist::cBASISTexTypeCubemapArray;
		for (uint32_t i = 0; i < faces; i++)
			params.m_source_images.push_back(mips_test_image(w, h, i, false, false));
		basisu::basis_compressor comp;
		if ((!comp.init(params)) || (comp.process() != basisu::basis_compressor::cECSuccess))
			return bytes();
		return comp.get_output_ktx2_file();
	}

	static bool ks_init(const bytes& f)
	{
		ktx2_transcoder t;
		return f.size() && t.init(f.data(), f.size_u32());
	}

	// f with n zero bytes inserted at pos; every level offset at or after pos moves (and the SGD offset if it's at or after pos).
	static bytes ks_insert(const bytes& f, size_t pos, size_t n)
	{
		bytes o;
		o.append(f.data(), pos);
		o.resize(o.size() + n);
		memset(o.data() + pos, 0, n);
		o.append(f.data() + pos, f.size() - pos);
		const uint32_t levels = basisu::maximum<uint32_t>(lc_rd32(f, 40), 1);
		for (uint32_t l = 0; l < levels; l++)
			if (lc_rd64(f, 80 + l * 24) >= pos)
				lc_wr64(o, 80 + l * 24, lc_rd64(f, 80 + l * 24) + n);
		if (lc_rd64(f, 72) && (lc_rd64(f, 64) >= pos))
			lc_wr64(o, 64, lc_rd64(f, 64) + n);
		return o;
	}

	// The first byte after the key/value data that belongs to the next region: the SGD if there is one, else the first (smallest) level.
	static uint64_t ks_next_region(const bytes& f)
	{
		if (lc_rd64(f, 72))
			return lc_rd64(f, 64);
		const uint32_t levels = basisu::maximum<uint32_t>(lc_rd32(f, 40), 1);
		uint64_t first = f.size();
		for (uint32_t l = 0; l < levels; l++)
			first = basisu::minimum<uint64_t>(first, lc_rd64(f, 80 + l * 24));
		return first;
	}

	// f with its last key/value entry's value 4 bytes longer ("ABCD" appended, keyAndValueByteLength and kvdByteLength + 4) and the next region (the
	// SGD, or the first level) moved to the next multiple of align after the key/value data, zero padding in between; the SGD and every level move
	// by the same amount. A valid file whose padding before the next region changed (used to make a file that has padding). Empty if f has no
	// key/value data.
	static bytes ks_grow_kvd(const bytes& f, uint32_t align)
	{
		const uint32_t kvd_ofs = lc_rd32(f, 56), kvd_len = lc_rd32(f, 60);
		if ((!kvd_len) || ((uint64_t)kvd_ofs + kvd_len > f.size()))
			return bytes();
		uint32_t last = kvd_ofs;
		for (uint32_t pos = kvd_ofs; pos < kvd_ofs + kvd_len; )
		{
			last = pos;
			pos += 4 + ((lc_rd32(f, pos) + 3) & ~3u);
		}
		const uint32_t l = lc_rd32(f, last);
		const uint64_t old_next = ks_next_region(f);
		const uint64_t new_kvd_end = (uint64_t)kvd_ofs + kvd_len + 4;
		const uint64_t new_next = (new_kvd_end + align - 1) / align * align;
		bytes o;
		o.append(f.data(), last + 4 + l);
		o.append((const uint8_t*)"ABCD", 4);
		while (o.size() < new_next)
			o.push_back(0);
		o.append(f.data() + old_next, f.size() - (size_t)old_next);
		lc_wr32(o, last, l + 4);
		lc_wr32(o, 60, kvd_len + 4);
		const int64_t delta = (int64_t)new_next - (int64_t)old_next;
		if (lc_rd64(f, 72))
			lc_wr64(o, 64, (uint64_t)((int64_t)lc_rd64(f, 64) + delta));
		const uint32_t levels = basisu::maximum<uint32_t>(lc_rd32(f, 40), 1);
		for (uint32_t i = 0; i < levels; i++)
			lc_wr64(o, 80 + i * 24, (uint64_t)((int64_t)lc_rd64(f, 80 + i * 24) + delta));
		return o;
	}

	// f (no SGD) with sgd_len zero bytes of supercompression global data placed as section 3.12.1 wants (the next 8-byte boundary after the key/value
	// data) and the levels moved to the next multiple of level_align after it. Breaks only the "no SGD with this scheme" rule (section 3.9.6).
	static bytes ks_add_sgd(const bytes& f, uint32_t sgd_len, uint32_t level_align)
	{
		const uint32_t kvd_ofs = lc_rd32(f, 56), kvd_len = lc_rd32(f, 60);
		const uint64_t meta_end = kvd_len ? ((uint64_t)kvd_ofs + kvd_len) : ((uint64_t)lc_rd32(f, 48) + lc_rd32(f, 52));
		const uint64_t old_next = ks_next_region(f);
		const uint64_t sgd_ofs = (meta_end + 7) & ~(uint64_t)7;
		const uint64_t new_next = (sgd_ofs + sgd_len + level_align - 1) / level_align * level_align;
		bytes o;
		o.append(f.data(), (size_t)meta_end);
		while (o.size() < new_next)
			o.push_back(0);
		o.append(f.data() + old_next, f.size() - (size_t)old_next);
		lc_wr64(o, 64, sgd_ofs);
		lc_wr64(o, 72, sgd_len);
		const int64_t delta = (int64_t)new_next - (int64_t)old_next;
		const uint32_t levels = basisu::maximum<uint32_t>(lc_rd32(f, 40), 1);
		for (uint32_t i = 0; i < levels; i++)
			lc_wr64(o, 80 + i * 24, (uint64_t)((int64_t)lc_rd64(f, 80 + i * 24) + delta));
		return o;
	}

	void check_ktx2_strict()
	{
		if (!group_enabled("ktx2strict"))
			return;

		if (case_begin("ktx2strict/level_size_helper"))
		{
			// { w, h, layers, faces, level, block w, block h, bytes per block, min blocks, image size, level size }: hand-computed from section 3.9.7
			// (num_blocks = max(1, ceil(max(1, dim >> level) / block dim)), rows tightly packed), PVRTC1 with its 2 x 2 block minimum.
			struct sc { uint32_t w, h, layers, faces, level, bw, bh, bpb, minb; uint64_t image, level_size; };
			static const sc s_cases[] = {
				{ 16, 16, 0, 1, 0, 4, 4, 16, 1, 256, 256 }, { 16, 16, 0, 1, 1, 4, 4, 16, 1, 64, 64 }, { 16, 16, 0, 1, 2, 4, 4, 16, 1, 16, 16 },
				{ 16, 16, 0, 1, 3, 4, 4, 16, 1, 16, 16 }, { 16, 16, 0, 1, 4, 4, 4, 16, 1, 16, 16 },								// 4x4 blocks, the full chain
				{ 13, 9, 0, 1, 0, 5, 4, 16, 1, 144, 144 }, { 13, 9, 0, 1, 1, 5, 4, 16, 1, 32, 32 }, { 13, 9, 0, 1, 2, 5, 4, 16, 1, 16, 16 },
				{ 13, 9, 0, 1, 3, 5, 4, 16, 1, 16, 16 },																		// ASTC 5x4: 3x3, 2x1, 1x1, 1x1 blocks
				{ 100, 50, 0, 1, 0, 6, 6, 16, 1, 2448, 2448 },																	// ASTC 6x6: 17 x 9 blocks
				{ 33, 11, 0, 1, 0, 8, 5, 16, 1, 240, 240 },																		// ASTC 8x5: 5 x 3
				{ 12, 12, 0, 1, 0, 12, 12, 16, 1, 16, 16 }, { 25, 25, 0, 1, 0, 12, 12, 16, 1, 144, 144 },						// ASTC 12x12
				{ 3, 5, 0, 1, 0, 4, 4, 8, 1, 16, 16 }, { 3, 5, 0, 1, 0, 4, 4, 16, 1, 32, 32 }, { 1, 1, 0, 1, 0, 4, 4, 8, 1, 8, 8 },	// BC1 vs BC7, 3x5, 1x1
				{ 61, 37, 0, 1, 0, 4, 4, 16, 1, 2560, 2560 }, { 61, 37, 0, 1, 1, 4, 4, 16, 1, 640, 640 }, { 61, 37, 0, 1, 2, 4, 4, 16, 1, 192, 192 },
				{ 61, 37, 0, 1, 3, 4, 4, 16, 1, 32, 32 }, { 61, 37, 0, 1, 4, 4, 4, 16, 1, 16, 16 }, { 61, 37, 0, 1, 5, 4, 4, 16, 1, 16, 16 },	// BC7 61x37 chain
				{ 8, 8, 0, 6, 0, 4, 4, 16, 1, 64, 384 }, { 8, 8, 0, 6, 1, 4, 4, 16, 1, 16, 96 },								// a 6-face cubemap
				{ 8, 8, 3, 1, 0, 4, 4, 8, 1, 32, 96 }, { 8, 8, 1, 1, 0, 4, 4, 8, 1, 32, 32 }, { 8, 8, 3, 6, 0, 4, 4, 8, 1, 32, 576 },	// arrays, a cube array
				{ 3, 5, 0, 1, 0, 1, 1, 4, 1, 60, 60 }, { 3, 5, 0, 1, 1, 1, 1, 4, 1, 8, 8 }, { 3, 5, 0, 1, 0, 1, 1, 8, 1, 120, 120 },	// RGBA8, RGBA16F
				{ 3, 5, 0, 1, 0, 1, 1, 1, 1, 15, 15 }, { 3, 5, 0, 1, 0, 1, 1, 2, 1, 30, 30 }, { 7, 3, 0, 1, 0, 1, 1, 3, 1, 63, 63 },	// R8, RG8, RGB8 (no row padding)
				{ 4, 4, 0, 1, 0, 4, 4, 8, 2, 32, 32 }, { 16, 16, 0, 1, 0, 4, 4, 8, 2, 128, 128 }, { 8, 8, 0, 1, 3, 4, 4, 8, 2, 32, 32 },	// PVRTC1 4bpp
				{ 16, 8, 0, 1, 0, 8, 4, 8, 2, 32, 32 }, { 32, 8, 0, 1, 0, 8, 4, 8, 2, 64, 64 },								// PVRTC1 2bpp (8x4 blocks)
				{ 1u << 24, 1u << 24, 0, 6, 0, 4, 4, 16, 1, 1ull << 48, 6ull << 48 },												// large: 64-bit sizes
			};
			for (const sc& c : s_cases)
			{
				uint64_t image = 1, level = 1;
				if ((!basist::ktx2_get_level_data_size(c.w, c.h, c.layers, c.faces, c.level, c.bw, c.bh, c.bpb, c.minb, image, level)) || (image != c.image) ||
					(level != c.level_size))
					case_fail("%ux%u layers %u faces %u level %u, %ux%u blocks of %u bytes (min %u): %llu/%llu, expected %llu/%llu", c.w, c.h, c.layers, c.faces,
						c.level, c.bw, c.bh, c.bpb, c.minb, (unsigned long long)image, (unsigned long long)level, (unsigned long long)c.image,
						(unsigned long long)c.level_size);
			}
			// Invalid arguments and overflow: false, sizes 0.
			struct bc { uint32_t w, h, layers, faces, level, bw, bh, bpb, minb; };
			static const bc s_bad[] = { { 0, 4, 0, 1, 0, 4, 4, 16, 1 }, { 4, 0, 0, 1, 0, 4, 4, 16, 1 }, { 4, 4, 0, 0, 0, 4, 4, 16, 1 }, { 4, 4, 0, 1, 0, 0, 4, 16, 1 },
				{ 4, 4, 0, 1, 0, 4, 0, 16, 1 }, { 4, 4, 0, 1, 0, 4, 4, 0, 1 }, { 4, 4, 0, 1, 0, 4, 4, 16, 0 }, { 4, 4, 0, 1, 32, 4, 4, 16, 1 },
				{ 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 6, 0, 1, 1, 0xFFFFFFFFu, 1 } };
			for (const bc& c : s_bad)
			{
				uint64_t image = 1, level = 1;
				if (basist::ktx2_get_level_data_size(c.w, c.h, c.layers, c.faces, c.level, c.bw, c.bh, c.bpb, c.minb, image, level) || image || level)
					case_fail("%ux%u layers %u faces %u level %u, %ux%u x %u (min %u) wasn't rejected with sizes 0", c.w, c.h, c.layers, c.faces, c.level, c.bw,
						c.bh, c.bpb, c.minb);
			}
			case_end();
		}

		const bytes mips = ks_encode(basis_tex_format::cUASTC_LDR_4x4, 8, 8, 1, false);
		const bytes cube = ks_encode(basis_tex_format::cUASTC_LDR_4x4, 8, 8, 6, false);
		const bytes zmips = ks_encode(basis_tex_format::cUASTC_LDR_4x4, 8, 8, 1, true);
		const bytes etc1s = ks_encode(basis_tex_format::cETC1S, 8, 8, 1, false);
		// mips: 8x8, 4 levels (2x2, 1, 1, 1 blocks), no supercompression, a KVD, no SGD; cube: the same, 6 faces; zmips: Zstd; etc1s: BasisLZ, 1 slice.
		if ((mips.size() < 80) || (cube.size() < 80) || (zmips.size() < 80) || (etc1s.size() < 80) || (lc_rd32(mips, 40) != 4) || (lc_rd32(cube, 36) != 6) ||
			(lc_rd32(mips, 44) != basist::KTX2_SS_NONE) || (lc_rd32(zmips, 44) != basist::KTX2_SS_ZSTANDARD) || (lc_rd32(etc1s, 44) != basist::KTX2_SS_BASISLZ) ||
			lc_rd64(mips, 72) || (!lc_rd64(etc1s, 72)) || (lc_rd32(etc1s, 52) != 44))
		{
			setup_fail("ktx2strict: the 8x8 UASTC LDR 4x4 / cubemap / Zstd / ETC1S encodes failed or aren't the expected files (sizes %u %u %u %u, levels %u, "
				"faces %u, schemes %u %u %u, ETC1S DFD %u bytes)", mips.size_u32(), cube.size_u32(), zmips.size_u32(), etc1s.size_u32(), (mips.size() >= 80) ? lc_rd32(mips, 40) : 0,
				(cube.size() >= 80) ? lc_rd32(cube, 36) : 0, (mips.size() >= 80) ? lc_rd32(mips, 44) : 0, (zmips.size() >= 80) ? lc_rd32(zmips, 44) : 0,
				(etc1s.size() >= 80) ? lc_rd32(etc1s, 44) : 0, (etc1s.size() >= 80) ? lc_rd32(etc1s, 52) : 0);
			return;
		}

		if (case_begin("ktx2strict/valid_files_accepted"))
		{
			if ((!lc_opens(mips, 4)) || (!lc_opens(cube, 4)) || (!lc_opens(zmips, 4)) || (!lc_opens(etc1s, 4)))
				case_fail("an unmodified encoder output didn't open and transcode (so the rejections below prove nothing)");
			case_end();
		}

		// The level index of level p: offset 80 + 24p (byteOffset), +8 (byteLength), +16 (uncompressedByteLength). Level 0 (the largest) is the
		// last in the file, the smallest (level 3) the first.
		const uint64_t l0_len = lc_rd64(mips, 88), cube_l0_len = lc_rd64(cube, 88);
		const uint32_t dfd_ofs = lc_rd32(mips, 48);
		struct rcase { const char* m_pName; bytes m_file; };
		std::vector<rcase> rejects;
		{
			// Section 3.9.7: a cubemap level holding 3 faces (byteLength and uncompressedByteLength say so too, the file ends after them).
			bytes f = cube;
			f.resize(f.size() - (size_t)(cube_l0_len / 2));
			lc_wr64(f, 88, cube_l0_len / 2);
			lc_wr64(f, 96, cube_l0_len / 2);
			rejects.push_back({ "uastc/cube_level_3_faces", f });
		}
		{
			// Section 3.9.7: level 0 16 bytes longer than its data (byteLength = uncompressedByteLength, 16 zero bytes appended).
			bytes f = mips;
			f.resize(f.size() + 16);
			lc_wr64(f, 88, l0_len + 16);
			lc_wr64(f, 96, l0_len + 16);
			rejects.push_back({ "uastc/padded_byte_length", f });
		}
		{
			bytes f = mips;
			lc_wr64(f, 96, l0_len + 16);	// section 3.9.7: uncompressedByteLength != byteLength without supercompression
			rejects.push_back({ "uastc/uncompressed_length_differs", f });
		}
		{
			// Section 2: 16 zero bytes between the level index and the DFD (the DFD and key/value data move with them; the levels stay 16-byte aligned
			// after the same mipPadding): dfdByteOffset must be 80 + 24 * max(1, levelCount) (Khronos' ktx validate: error-3021).
			bytes f = ks_insert(mips, dfd_ofs, 16);
			lc_wr32(f, 48, dfd_ofs + 16);
			if (lc_rd32(f, 60))
				lc_wr32(f, 56, lc_rd32(f, 56) + 16);
			rejects.push_back({ "uastc/gap_before_dfd", f });
		}
		// Sections 2 and 3.13.2: 16 zero bytes before level 0 (still 16-byte aligned, but more than mipPadding's lcm(16, 4) - 1 bytes).
		rejects.push_back({ "uastc/gap_before_level_0", ks_insert(mips, (size_t)lc_rd64(mips, 80), 16) });
		// Section 3.13.2: 4 zero bytes before level 0: its offset isn't a multiple of 16.
		rejects.push_back({ "uastc/unaligned_level_0", ks_insert(mips, (size_t)lc_rd64(mips, 80), 4) });
		{
			// Sections 2 and 3.13: level 2 at level 3's offset (overlapping it).
			bytes f = mips;
			lc_wr64(f, 80 + 2 * 24, lc_rd64(f, 80 + 3 * 24));
			rejects.push_back({ "uastc/overlapping_levels", f });
		}
		{
			// Section 3.13: levels 2 and 3 (both 16 bytes) swapped: the larger level first.
			bytes f = mips;
			const uint64_t o2 = lc_rd64(f, 80 + 2 * 24), o3 = lc_rd64(f, 80 + 3 * 24);
			lc_wr64(f, 80 + 2 * 24, o3);
			lc_wr64(f, 80 + 3 * 24, o2);
			rejects.push_back({ "uastc/levels_largest_first", f });
		}
		{
			// Section 2: level 3 (the first level) at the DFD's offset.
			bytes f = mips;
			lc_wr64(f, 80 + 3 * 24, dfd_ofs);
			rejects.push_back({ "uastc/level_overlaps_dfd", f });
		}
		{
			// Section 3.9.6: 8 bytes of supercompression global data with scheme 0 (an offset and length inside the file).
			bytes f = mips;
			lc_wr64(f, 64, lc_rd64(f, 80));
			lc_wr64(f, 72, 8);
			rejects.push_back({ "uastc/sgd_with_scheme_none", f });
		}
		{
			bytes f = mips;
			lc_wr64(f, 64, 8);		// section 3.9.5: sgdByteOffset must be 0 when sgdByteLength is 0
			rejects.push_back({ "uastc/sgd_offset_without_length", f });
		}
		{
			bytes f = mips;
			lc_wr32(f, 48, 80 + 2 * 24);	// section 2: the DFD can't start inside the level index (4 entries: 80..176)
			rejects.push_back({ "uastc/dfd_inside_level_index", f });
		}
		{
			// Section 3.10.5 / KDF 4.1: descriptorBlockSize (high 16 bits of the DFD's third word) must be dfdTotalSize - 4 (40 here).
			bytes f = mips;
			lc_wr32(f, dfd_ofs + 8, (lc_rd32(f, dfd_ofs + 8) & 0xFFFF) | (24u << 16));
			rejects.push_back({ "uastc/dfd_block_size", f });
			bytes g = mips;
			lc_wr32(g, dfd_ofs + 8, (lc_rd32(g, dfd_ofs + 8) & 0xFFFF0000u) | 1);		// versionNumber 1
			rejects.push_back({ "uastc/dfd_version", g });
			bytes v = mips;
			lc_wr32(v, dfd_ofs + 4, 1);												// vendorId 1
			rejects.push_back({ "uastc/dfd_vendor", v });
		}
		{
			bytes f = cube;
			lc_wr32(f, 24, 4);		// section 3.4: a 6-face cubemap must be square (8x4)
			rejects.push_back({ "uastc/cube_not_square", f });
			bytes g = cube;
			lc_wr32(g, 36, 3);		// section 3.6: faceCount must be 1 or 6
			rejects.push_back({ "uastc/face_count_3", g });
		}
		{
			bytes f = mips;
			lc_wr32(f, 28, 1);		// 3D textures aren't supported (pixelDepth 1)
			rejects.push_back({ "uastc/pixel_depth_1", f });
		}
		{
			// Sections 3.8.1 / Appendix C: BasisLZ is ETC1S only (UASTC data); uncompressedByteLength 0 as BasisLZ requires.
			bytes f = mips;
			lc_wr32(f, 44, basist::KTX2_SS_BASISLZ);
			for (uint32_t l = 0; l < 4; l++)
				lc_wr64(f, 96 + l * 24, 0);
			rejects.push_back({ "uastc/basislz_with_uastc", f });
		}
		{
			bytes f = zmips;
			lc_wr64(f, 96, lc_rd64(f, 96) + 16);	// section 3.9.7: a Zstd level's uncompressedByteLength must be its exact size (now checked in init())
			rejects.push_back({ "uastc/zstd_uncompressed_length", f });
		}

		// ETC1S (BasisLZ). The SGD: 20-byte header, imageCount (4) 20-byte image descs, then the endpoint/selector/table data.
		{
			const uint64_t sgd_ofs = lc_rd64(etc1s, 64), sgd_len = lc_rd64(etc1s, 72);
			// Appendix C: 8 bytes after the global data (sgdByteLength covers them, the levels move).
			bytes f = ks_insert(etc1s, (size_t)(sgd_ofs + sgd_len), 8);
			lc_wr64(f, 72, sgd_len + 8);
			rejects.push_back({ "etc1s/sgd_trailing_bytes", f });
			// C.6: the same 8 bytes as extendedData (the size formula holds, but extendedByteLength must be 0 for ETC1S).
			bytes g = f;
			lc_wr32(g, (size_t)sgd_ofs + 16, 8);
			rejects.push_back({ "etc1s/sgd_extended_length", g });
			// Section 3.10.3: ETC1S must use BasisLZ (here no supercompression, SGD kept: also section 3.9.6).
			bytes h = etc1s;
			lc_wr32(h, 44, basist::KTX2_SS_NONE);
			rejects.push_back({ "etc1s/scheme_none", h });
		}

		for (const rcase& rc : rejects)
		{
			if (!case_begin("ktx2strict/%s", rc.m_pName))
				continue;
			if (ks_init(rc.m_file))
				case_fail("init() accepted it");
			case_end();
		}

		// Accepted: bytes after level 0, the last level in the file (owner 2026-11-26: Khronos' ktx validate accepts them; they're ignored). The file
		// opens and transcodes every level like the unmodified one.
		if (case_begin("ktx2strict/uastc/trailing_bytes_accepted"))
		{
			bytes f = mips;
			f.resize(f.size() + 16);
			memset(f.data() + mips.size(), 0xA5, 16);
			if (!lc_opens(f, 4))
				case_fail("16 bytes after level 0 were rejected");
			case_end();
		}

		// Each rule alone (review B, mutation testing): a valid control that opens, and its twin that breaks only that rule, so removing the rule
		// makes the twin open.
		const bytes xubc7 = ks_encode(basis_tex_format::cXUBC7, 8, 8, 1, false);
		// A file with padding before the region after its key/value data: the file itself if it has some, else its key/value data grown by 4 bytes.
		const auto with_padding = [](const bytes& f, uint32_t align) -> bytes
		{
			const uint64_t kvd_end = (uint64_t)lc_rd32(f, 56) + lc_rd32(f, 60);
			return ((kvd_end % align) != 0) ? f : ks_grow_kvd(f, align);
		};
		const bytes mips_pad = with_padding(mips, 16), etc1s_pad = with_padding(etc1s, 8);
		struct icase { const char* m_pName; bytes m_control; uint32_t m_levels; bytes m_bad; };
		std::vector<icase> isolated;
		if ((xubc7.size() >= 80) && (lc_rd32(xubc7, 44) == basist::KTX2_SS_XUBC7))
		{
			// The scheme the format needs (sections 3.8.1, 3.10.3): XUBC7 data labelled BasisLZ (both have global data and uncompressedByteLength 0,
			// so only the format/scheme match fails in init()).
			bytes f = xubc7;
			lc_wr32(f, 44, basist::KTX2_SS_BASISLZ);
			isolated.push_back({ "scheme_doesnt_match_format", xubc7, 4, f });
		}
		else
			setup_fail("ktx2strict: the 8x8 XUBC7 encode failed or doesn't use supercompression scheme 6");
		{
			// Section 3.12.1: the SGD 8 bytes past the next 8-byte boundary (8 zero bytes inserted before it; the levels move with it).
			const bytes f = ks_insert(etc1s, (size_t)lc_rd64(etc1s, 64), 8);
			isolated.push_back({ "etc1s/sgd_not_on_next_8_byte_boundary", etc1s, 4, f });
		}
		{
			// Section 2: sgdPadding is 0-filled. etc1s_pad has some (4 bytes); one is set.
			const uint64_t kvd_end = (uint64_t)lc_rd32(etc1s_pad, 56) + lc_rd32(etc1s_pad, 60), sgd_ofs = lc_rd64(etc1s_pad, 64);
			bytes f = etc1s_pad;
			if (sgd_ofs > kvd_end)
				f[(size_t)sgd_ofs - 1] = 0x5A;
			isolated.push_back({ "etc1s/sgd_padding_not_zero", etc1s_pad, 4, (sgd_ofs > kvd_end) ? f : bytes() });
		}
		{
			// Section 3.13.2: mipPadding is 0-filled. mips_pad has some before its first (smallest) level; one is set.
			const uint64_t first = ks_next_region(mips_pad), kvd_end = (uint64_t)lc_rd32(mips_pad, 56) + lc_rd32(mips_pad, 60);
			bytes f = mips_pad;
			if (first > kvd_end)
				f[(size_t)first - 1] = 0x5A;
			isolated.push_back({ "uastc/mip_padding_not_zero", mips_pad, 4, (first > kvd_end) ? f : bytes() });
		}
		// Section 3.9.6: 8 bytes of global data with scheme 0, placed where section 3.12.1 puts an SGD, the levels after it on a 16-byte boundary.
		isolated.push_back({ "uastc/sgd_with_scheme_none_placed_correctly", mips, 4, ks_add_sgd(mips, 8, 16) });
		{
			// Section 2: the DFD exactly at 80 + 24 * levelCount (the gap case above, kept here with its control).
			bytes f = ks_insert(mips, dfd_ofs, 16);
			lc_wr32(f, 48, dfd_ofs + 16);
			if (lc_rd32(f, 60))
				lc_wr32(f, 56, lc_rd32(f, 56) + 16);
			isolated.push_back({ "uastc/dfd_not_right_after_level_index", mips, 4, f });
		}
		for (const icase& c : isolated)
		{
			if (!case_begin("ktx2strict/isolated/%s", c.m_pName))
				continue;
			if (!c.m_bad.size())
				case_fail("couldn't build the file (no padding to change)");
			else if (!lc_opens(c.m_control, c.m_levels))
				case_fail("the control didn't open and transcode (so the rejection proves nothing)");
			else if (ks_init(c.m_bad))
				case_fail("init() accepted it");
			case_end();
		}
		if (case_begin("ktx2strict/isolated/grown_kvd_controls"))
		{
			// The padded controls themselves are valid: the grown key/value data, the moved SGD/levels and their zero padding.
			if ((!lc_opens(mips_pad, 4)) || (!lc_opens(etc1s_pad, 4)))
				case_fail("a file with its key/value data grown by 4 bytes didn't open");
			case_end();
		}

		// ETC1S image descs (checked by start_transcoding(), where the global data is decoded): C.7.3, a 1-slice file's alpha slice offset and length
		// must be 0; C.7.2, a slice can't run past its level.
		{
			const size_t desc0 = (size_t)lc_rd64(etc1s, 64) + 20;
			bytes a = etc1s, b = etc1s;
			lc_wr32(a, desc0 + 16, 1);		// image 0's alphaSliceByteLength
			lc_wr32(b, desc0 + 8, (uint32_t)lc_rd64(etc1s, 88) + 1);		// image 0's rgbSliceByteLength > level 0's byteLength
			const bytes* const pFiles[2] = { &a, &b };
			const char* const pNames[2] = { "etc1s/alpha_slice_in_1_slice_file", "etc1s/slice_past_level" };
			for (uint32_t i = 0; i < 2; i++)
			{
				if (!case_begin("ktx2strict/%s", pNames[i]))
					continue;
				ktx2_transcoder t;
				if ((!t.init(pFiles[i]->data(), pFiles[i]->size_u32())) || t.start_transcoding())
					case_fail("init() failed, or start_transcoding() accepted it");
				case_end();
			}
		}

		// A failed init() leaves the object cleared (P-M1; the Tier 2 assert sweep's repros): init() fails before its SGD checks, with a wild SGD
		// offset or a level count of 0, so a start_transcoding() that trusted the header would read the SGD out of bounds (or assert on image_count
		// 0). It must fail without reading anything, the getters report an empty object, and start_transcoding() and transcode_image_level() refuse,
		// each a caller error (Debug records one per call).
		struct fcase { const char* m_pName; uint32_t m_ofs; uint32_t m_val; bool m_wild_sgd; };
		static const fcase s_fails[] = {
			{ "failed_init_pixel_width_0_wild_sgd", 20, 0, true },
			{ "failed_init_type_size_2_wild_sgd", 16, 2, true },		// repro_init_fail.ktx2
			{ "failed_init_level_count_0", 40, 0, false },			// repro_init_fail_lvl0.ktx2 (BASIST_ASSERT(image_count) before)
		};
		for (const fcase& fc : s_fails)
		{
			if (!case_begin("ktx2strict/%s", fc.m_pName))
				continue;
			bytes f = etc1s;
			lc_wr32(f, fc.m_ofs, fc.m_val);
			if (fc.m_wild_sgd)
				lc_wr64(f, 64, 0x7FFFFFFF0000ull);
			ktx2_transcoder t;
			bytes out(4096, 0);
			if (t.init(f.data(), f.size_u32()))
				case_fail("init() accepted it");
			else
			{
				const bool started = t.start_transcoding();
				expect_caller_error(g_src_transcoder, "start_transcoding");
				if (started)
					case_fail("start_transcoding() succeeded after a failed init()");
				if (t.get_data() || t.get_data_size() || t.get_levels() || t.get_width() || t.get_height() || t.get_faces() || t.get_layers() ||
					t.get_key_values().size() || t.get_dfd().size() || t.get_has_alpha())
					case_fail("the object isn't cleared after a failed init()");
				const bool ok = t.transcode_image_level(0, 0, 0, out.data(), 64, transcoder_texture_format::cTFRGBA32);
				expect_caller_error(g_src_transcoder, "transcode_image_level");
				if (ok)
					case_fail("transcode_image_level() succeeded after a failed init()");
			}
			case_end();
		}

		// A failed init() after a successful one also clears the object: the old file's state doesn't survive.
		if (case_begin("ktx2strict/failed_init_clears_previous_file"))
		{
			bytes bad = mips;
			lc_wr32(bad, 28, 1);
			ktx2_transcoder t;
			if ((!t.init(mips.data(), mips.size_u32())) || (!t.start_transcoding()) || (t.get_levels() != 4))
				case_fail("the valid file didn't open");
			else if (t.init(bad.data(), bad.size_u32()))
				case_fail("init() accepted pixelDepth 1");
			else if (t.get_data() || t.get_levels())
				case_fail("the previous file's state survived a failed init()");
			else
			{
				const bool started = t.start_transcoding();
				expect_caller_error(g_src_transcoder, "start_transcoding");
				if (started)
					case_fail("start_transcoding() succeeded after a failed init()");
			}
			case_end();
		}

		// texture_file_reader (basisu_unpack's reader): a failed init() keeps only the diagnostics (container, structure notes, warnings), no file
		// data, sizes or key/value entries; an init() that fails after a successful one drops the old file too.
		if (case_begin("ktx2strict/reader_failed_init_cleared"))
		{
			basisu::packed_texture tex;
			tex.m_format = basisu::cDDSFmtBC7;
			tex.m_width = 4;
			tex.m_height = 4;
			tex.m_levels = 1;
			tex.m_layers = 1;
			tex.m_faces = 1;
			tex.m_hdr = false;
			tex.m_srgb = false;
			tex.m_subresources.resize(1);
			tex.m_subresources[0].assign(16, 0);
			tex.m_subresources[0][0] = 0x40; // valid BC7 mode 6 block

			bytes std_ktx2;
			basisu::ktx2_write_params kp;
			kp.m_writer = "basisu_api_test";
			kp.m_zstd = false;
			std::string err;

			bytes uastc_ktx2 = mips, bad = mips;
			lc_wr32(bad, 28, 1);

			basisu::texture_file_reader r;
			basisu::texture_file_params params;
			if (!basisu::write_ktx2_from_packed(std_ktx2, tex, kp, err))
				case_fail("failed to build synthetic standard BC7 KTX2: %s", err.c_str());
			else
			{
				err.clear();
				const bool ok_valid = r.init(std_ktx2.data(), std_ktx2.size(), params, err);
				if ((!ok_valid) || (!r.is_valid()) || (!r.get_num_images()) || (!r.get_file_data()) || (!r.get_file_size()) ||
					(!r.get_num_key_values()) || (r.get_info().m_width != 4) || (r.get_info().m_container != basisu::texture_container::cKTX2))
				{
					case_fail("valid standard BC7 KTX2 did not open in texture_file_reader: %s", err.c_str());
				}
				else
				{
					// Now re-init with an invalid KTX2 (pixelDepth=1): must fail, drop all prior state, and record diagnostics.
					err.clear();
					const bool ok_bad = r.init(bad.data(), bad.size(), params, err);
					if (ok_bad || r.is_valid() || r.get_file_data() || r.get_file_size() || r.get_num_images() || r.get_num_key_values() ||
						r.get_info().m_width || (r.get_info().m_container != basisu::texture_container::cKTX2) || err.empty())
					{
						case_fail("failed init() after a valid file left prior state behind or dropped diagnostics (ok=%d err=\"%s\")", (int)ok_bad, err.c_str());
					}
					else
					{
						// Also check a UASTC KTX2 (vkFormat 0): rejected after parsing header and key/value data, must leave no state behind.
						err.clear();
						const bool ok_uastc = r.init(uastc_ktx2.data(), uastc_ktx2.size(), params, err);
						if (ok_uastc || r.is_valid() || r.get_file_data() || r.get_file_size() || r.get_num_images() || r.get_num_key_values() ||
							r.get_info().m_width || (r.get_info().m_container != basisu::texture_container::cKTX2) || err.empty())
						{
							case_fail("a rejected UASTC KTX2 left file data, images, key/values or sizes behind (or lost diagnostics)");
						}
					}
				}
			}
			case_end();
		}
	}

	void check_kvd_strict()
	{
		if (!group_enabled("kvdstrict"))
			return;
		const bytes base = lc_encode(8, 8);
		if ((base.size() < 80) || lc_rd64(base, 72) || (!lc_rd32(base, 56)))
		{
			setup_fail("kvdstrict: the 8x8 UASTC LDR 4x4 KTX2 encode failed, or the file has no KVD or has an SGD");
			return;
		}
		const uint32_t base_levels = lc_rd32(base, 40);

		std::vector<kv_entry> many;
		for (uint32_t i = 0; i < 2000; i++)
			many.push_back({ basisu::string_format("key%05u", i), "v" });

		struct valid_case { const char* m_pName; std::vector<kv_entry> m_e; };
		const valid_case valids[] = {
			{ "valid_no_kvd", {} },
			{ "valid_padded", { { "KTXwriter", "abc" }, { "k1", "" }, { "k2", "xy" }, { "k3", "xyz" } } },		// lengths 13, 3, 5, 6: 3, 1, 3, 2 pad bytes
			{ "valid_exact_end", { { "KTXwriter", std::string("ab\0", 3) }, { "kk", "x" } } },					// 13 (3 pad), then 4: ends at the KVD end
			{ "valid_prefix_keys", { { "a", "1" }, { "ab", "2" }, { "abc", "3" } } },
			{ "valid_unsorted", { { "zzz", "1" }, { "KTXwriter", "w" }, { "aaa", "2" } } },
			{ "valid_many", many },
		};
		for (const valid_case& c : valids)
		{
			if (!case_begin("kvdstrict/%s", c.m_pName))
				continue;
			const bytes kvd = kv_make(c.m_e);
			const bytes f = kv_rebuild(base, kvd);
			ktx2_transcoder t;
			if (f.size() < 80)
				case_fail("couldn't build the file");
			else if (!lc_opens(f, base_levels))
				case_fail("a valid KVD (%u entries, %u bytes) was rejected", (uint32_t)c.m_e.size(), kvd.size_u32());
			else if (!t.init(f.data(), f.size_u32()))
				case_fail("init() failed");
			else
			{
				if (t.get_key_values().size() != c.m_e.size())
					case_fail("%u key/values, expected %u", t.get_key_values().size_u32(), (uint32_t)c.m_e.size());
				for (const kv_entry& e : c.m_e)
				{
					// In memory the value has a NUL appended.
					const basisu::uint8_vec* pV = t.find_key(e.key);
					if ((!pV) || (pV->size() != e.value.size() + 1) || (e.value.size() && memcmp(pV->data(), e.value.data(), e.value.size())))
					{
						case_fail("find_key(\"%s\") didn't return its value", e.key.c_str());
						break;
					}
				}
			}
			case_end();
		}

		struct reject_case { const char* m_pName; std::vector<kv_entry> m_e; std::vector<uint8_t> m_tail; bool m_pad_last; };
		const std::vector<kv_entry> two = { { "KTXwriter", "abc" }, { "kk", "x" } };	// 13 + 3 pad, then 4: 24 bytes
		const reject_case rejects[] = {
			{ "trailing_1", two, { 0 }, true },
			{ "trailing_2", two, { 0, 0 }, true },
			{ "trailing_3", two, { 0xAB, 0xCD, 0xEF }, true },
			{ "trailing_len0", two, { 0, 0, 0, 0 }, true },
			{ "trailing_len8", two, { 8, 0, 0, 0 }, true },
			{ "trailing_len_max", two, { 0xFF, 0xFF, 0xFF, 0xFF }, true },
			{ "trailing_after_pad", { { "KTXwriter", "abc" } }, { 1 }, true },		// 13 + 3 pad, then 1 stray byte
			{ "dup_adjacent", { { "a", "1" }, { "a", "1" } }, {}, true },
			{ "dup_apart", { { "a", "1" }, { "b", "2" }, { "c", "3" }, { "a", "4" } }, {}, true },
			{ "dup_values_differ", { { "KTXwriter", "one" }, { "KTXwriter", "two" } }, {}, true },
			{ "dup_empty_values", { { "kk", "" }, { "kk", "" } }, {}, true },
			{ "dup_one_byte_keys", { { "k", "x" }, { "k", "y" } }, {}, true },	// the shortest key (1 byte) twice
			{ "dup_after_embedded_nul", { { std::string("a\0x", 3), "1" }, { std::string("a\0y", 3), "2" } }, {}, true },	// both keys are "a"
			{ "no_final_padding", { { "KTXwriter", "abc" } }, {}, false },
			// KTX2 section 3.11.1: a key is at least 1 byte ("a 1 byte key plus its NUL terminator"), so an empty key with a value is malformed.
			{ "empty_key", { { "", "x" } }, {}, true },
			{ "empty_key_twice", { { "", "x" }, { "", "y" } }, {}, true },	// rejected for the empty key, before the duplicate check
			{ "empty_key_after_valid", { { "KTXwriter", "abc" }, { "", "xyz" } }, {}, true },
		};
		for (const reject_case& c : rejects)
		{
			if (!case_begin("kvdstrict/%s", c.m_pName))
				continue;
			bytes kvd = kv_make(c.m_e, c.m_pad_last);
			for (uint8_t b : c.m_tail)
				kvd.push_back(b);
			const bytes f = kv_rebuild(base, kvd);
			if (f.size() < 80)
				case_fail("couldn't build the file");
			else if (!lc_init_rejects(f))
				case_fail("a malformed KVD (%u bytes) was accepted", kvd.size_u32());
			else
			{
				// The control renames the duplicate within its key (before any embedded NUL, where the key ends), and gives an empty key a name.
				std::vector<kv_entry> e(c.m_e);
				if (!strncmp(c.m_pName, "dup_", 4))
				{
					std::string& k = e.back().key;
					k.insert(std::min(k.find('\0'), k.size()), "_unique");
				}
				for (size_t i = 0; i < e.size(); i++)
					if (e[i].key.empty() || (e[i].key[0] == '\0'))
						e[i].key.insert(0, basisu::string_format("named%u", (uint32_t)i));
				if (!lc_opens(kv_rebuild(base, kv_make(e)), base_levels))
					case_fail("control: the fixed KVD didn't open (so the rejection proves nothing)");
			}
			case_end();
		}

		if (case_begin("kvdstrict/dup_many"))
		{
			std::vector<kv_entry> e(many);
			e.push_back({ "key01234", "again" });
			if (!lc_init_rejects(kv_rebuild(base, kv_make(e))))
				case_fail("a duplicate key after 2000 distinct keys was accepted");
			std::vector<kv_entry> ok(many);
			ok.push_back({ "key99999", "fine" });
			if (!lc_opens(kv_rebuild(base, kv_make(ok)), base_levels))
				case_fail("control: 2001 distinct keys didn't open");
			case_end();
		}

		// ---- kvdstrict/entry_cap: basist::BASISU_MAX_KEY_VALUE_ENTRIES (4096, owner 2026-11-26): exactly that many distinct keys open in
		// ktx2_transcoder and texture_unpacker (basisu_unpack's reader); one more is malformed in both (texture_unpacker would otherwise
		// fall back to its reader route when the transcoder rejects the file). No assert either way.
		if (case_begin("kvdstrict/entry_cap"))
		{
			std::vector<kv_entry> e;
			for (uint32_t i = 0; i < basist::BASISU_MAX_KEY_VALUE_ENTRIES; i++)
				e.push_back({ basisu::string_format("key%05u", i), "v" });
			const bytes at_cap = kv_rebuild(base, kv_make(e));
			e.push_back({ "key99999", "over" });
			const bytes over_cap = kv_rebuild(base, kv_make(e));

			basisu::unpack_params up;
			std::string err;
			if (!lc_opens(at_cap, base_levels))
				case_fail("%u distinct keys (the cap) didn't open", basist::BASISU_MAX_KEY_VALUE_ENTRIES);
			else
			{
				basisu::texture_unpacker u;
				if (!u.init(at_cap.data(), at_cap.size(), up, err))
					case_fail("texture_unpacker rejected %u keys (the cap): %s", basist::BASISU_MAX_KEY_VALUE_ENTRIES, err.c_str());
			}
			if (!lc_init_rejects(over_cap))
				case_fail("ktx2_transcoder accepted %u keys (one over the cap)", basist::BASISU_MAX_KEY_VALUE_ENTRIES + 1);
			{
				basisu::texture_unpacker u;
				err.clear();
				if (u.init(over_cap.data(), over_cap.size(), up, err))
					case_fail("texture_unpacker accepted %u keys (one over the cap)", basist::BASISU_MAX_KEY_VALUE_ENTRIES + 1);
				else if (err.find("key/value entries") == std::string::npos)
					case_fail("texture_unpacker's error doesn't name the entry cap: %s", err.c_str());
			}
			case_end();
		}

		// ---- kvdstrict/nonzero_padding: KTX2 section 3.11.3: valuePadding "Contains between 0 and 3 bytes of value 0x00". "KTXwriter\0abc"
		// (13 bytes) is followed by 3 padding bytes (KVD bytes 17-19): any non-zero one is malformed; likewise the last entry's padding. Controls:
		// the same KVDs with zero padding.
		if (case_begin("kvdstrict/nonzero_padding"))
		{
			const bytes kvd = kv_make({ { "KTXwriter", "abc" }, { "kk", "x" } });
			if (!lc_opens(kv_rebuild(base, kvd), base_levels))
				case_fail("control: the zero-padded KVD didn't open");
			for (uint32_t i = 17; i < 20; i++)
			{
				for (uint8_t v : { (uint8_t)1, (uint8_t)0x80, (uint8_t)0xFF })
				{
					bytes k(kvd);
					k[i] = v;
					if (!lc_init_rejects(kv_rebuild(base, k)))
						case_fail("padding byte %u = 0x%02X was accepted", i - 17, v);
				}
			}
			// The LAST entry's padding too: "kk\0xy" (5 bytes, KVD bytes 24-28) is padded by KVD bytes 29-31. Control: zero padding.
			const bytes kvd_last = kv_make({ { "KTXwriter", "abc" }, { "kk", "xy" } });
			if (!lc_opens(kv_rebuild(base, kvd_last), base_levels))
				case_fail("control: the zero-padded KVD with a padded last entry didn't open");
			for (uint32_t i = 29; i < 32; i++)
			{
				bytes k(kvd_last);
				k[i] = 0x5A;
				if (!lc_init_rejects(kv_rebuild(base, k)))
					case_fail("the last entry's padding byte %u = 0x5A was accepted", i - 29);
			}
			case_end();
		}

		// ---- kvdstrict/unaligned_kvd: KTX2 section 3.11.3 pads each value to a FILE offset that's a multiple of 4, and section 3.11's formula
		// requires kvdByteLength = sum of 4 + keyAndValueByteLength rounded up to 4. Both only hold for entries at aligned offsets (section 3.10.5),
		// so key/value data at an unaligned offset is malformed with either padding (no alignment rule of its own). One byte is inserted before
		// the DFD (the DFD/KVD gap of section 3.10.4 is kept) and the last `drop` KVD bytes removed; the level offsets move with them.
		if (case_begin("kvdstrict/unaligned_kvd"))
		{
			const bytes one = kv_rebuild(base, kv_make({ { "KTXwriter", "abc" } }));		// 4 + 13 + 3 padding = 20 bytes
			const auto shift = [&](uint32_t drop) -> bytes
			{
				const uint32_t dfd = lc_rd32(one, 48), kvd = lc_rd32(one, 56), kvd_len = lc_rd32(one, 60);
				bytes o;
				o.append(one.data(), dfd);
				o.push_back(0);
				o.append(one.data() + dfd, kvd + kvd_len - drop - dfd);
				o.append(one.data() + kvd + kvd_len, one.size() - kvd - kvd_len);
				lc_wr32(o, 48, dfd + 1);
				lc_wr32(o, 56, kvd + 1);
				lc_wr32(o, 60, kvd_len - drop);
				for (uint32_t l = 0; l < base_levels; l++)
					lc_wr64(o, 80 + l * 24, lc_rd64(one, 80 + l * 24) + 1 - drop);
				return o;
			};
			if ((one.size() < 80) || !lc_opens(one, base_levels))
				case_fail("control: the aligned one-entry KVD didn't open");
			else if (lc_rd32(one, 56) & 3)
				case_fail("control: the KVD isn't aligned");
			else
			{
				if (!lc_init_rejects(shift(0)))
					case_fail("an unaligned KVD with KVD-relative padding (1 stray byte by file-relative padding) was accepted");
				if (!lc_init_rejects(shift(1)))
					case_fail("an unaligned KVD with file-relative padding (breaking section 3.11's length formula) was accepted");
			}
			case_end();
		}
	}

	// ---- Group kvdwrite: the encoder's key/value rule (owner 2026-11-15; KTX 2.0 section 3.11: keys sorted by Unicode code point, no key twice;
	// section 3.11.1/3.11.2: a key ends at its NUL). basisu::check_and_dedup_key_values(), used by create_ktx2_file(),
	// create_basis_file_and_transcode() and basis_compress_internal(): identical key+value pairs are written once, the same key with different
	// values fails, a key with a zero byte before its terminator fails. The failing cases assert in Debug (BASISU_ASSERT_CALLER_ERROR()), so
	// they run in Release only.
	struct kw_result
	{
		basisu::basis_compressor::error_code m_ec = basisu::basis_compressor::cECFailedInitializing;
		bytes m_ktx2, m_basis;
		std::string m_out;
	};

	// An 8x8 UASTC LDR 4x4 (or 8x8 UASTC HDR 4x4) KTX2 + .basis encode with these caller keys (C++ params path).
	static kw_result kw_encode(bool hdr, const basist::key_value_vec& keys)
	{
		kw_result r;
		basisu::job_pool jpool(2);
		basisu::basis_compressor_params params;
		params.set_format_mode_and_quality_effort(hdr ? basis_tex_format::cUASTC_HDR_4x4 : basis_tex_format::cUASTC_LDR_4x4, -1, 0);
		params.set_srgb_options(false);
		params.m_status_output = false;
		params.m_create_ktx2_file = true;
		params.m_ktx2_uastc_supercompression = basist::KTX2_SS_NONE;
		params.m_multithreading = true;
		params.m_pJob_pool = &jpool;
		if (hdr)
		{
			basisu::imagef img(8, 8);
			for (uint32_t y = 0; y < 8; y++)
				for (uint32_t x = 0; x < 8; x++)
					img(x, y).set(0.05f + 3.0f * (float)x / 7.0f, 0.5f + 0.1f * (float)y, 0.2f, 1.0f);
			params.m_source_images_hdr.push_back(img);
		}
		else
			params.m_source_images.push_back(mips_test_image(8, 8, 0, false, false));
		params.m_key_values = keys;
		basisu::basis_compressor comp;
		stdout_capture cap, cap_err(stderr);
		if (comp.init(params))
		{
			r.m_ec = comp.process();
			if (r.m_ec == basisu::basis_compressor::cECSuccess)
			{
				r.m_ktx2 = comp.get_output_ktx2_file();
				r.m_basis = comp.get_output_basis_file();
			}
		}
		r.m_out = cap.finish() + cap_err.finish();		// stdout (warnings), then stderr (errors)
		return r;
	}

	// The KTX2 file's keys in file order (ktx2_transcoder::init() must accept the file: it also rejects duplicates and bad padding).
	static bool kw_ktx2_keys(const bytes& f, std::vector<std::string>& keys, std::vector<bytes>& values)
	{
		keys.clear();
		values.clear();
		ktx2_transcoder t;
		if ((!f.size()) || (!t.init(f.data(), f.size_u32())) || (!t.start_transcoding()))
			return false;
		for (const basist::key_value& kv : t.get_key_values())
		{
			keys.push_back((const char*)kv.m_key.data());
			bytes v;
			if (kv.m_value.size() > 1)
				v.append(kv.m_value.data(), kv.m_value.size() - 1);		// in memory the value has a NUL appended
			values.push_back(v);
		}
		return true;
	}

	static uint32_t kw_count(const std::vector<std::string>& keys, const char* pKey)
	{
		uint32_t n = 0;
		for (const std::string& k : keys)
			n += (k == pKey) ? 1 : 0;
		return n;
	}

	// The .basis file's keys (basisu_transcoder::get_key_values()).
	static bool kw_basis_keys(const bytes& f, std::vector<std::string>& keys)
	{
		keys.clear();
		basisu_transcoder t;
		basist::key_value_vec kvs;
		if ((!f.size()) || (!t.get_key_values(f.data(), f.size_u32(), kvs)))
			return false;
		for (const basist::key_value& kv : kvs)
			keys.push_back((const char*)kv.m_key.data());
		return true;
	}

	static basist::key_value kw_kv(const std::string& key, const bytes& value)
	{
		basist::key_value kv;
		kv.m_key.append((const uint8_t*)key.data(), key.size());
		kv.m_key.push_back(0);
		kv.m_value = value;
		return kv;
	}

	static bytes kw_bytes(const char* p) { bytes b; b.append((const uint8_t*)p, strlen(p) + 1); return b; }	// a NUL terminated string value

	void check_kvd_write()
	{
		if (!group_enabled("kvdwrite"))
			return;

		// ---- kvdwrite/dup_identical: written once to KTX2 and .basis; the file opens; it's byte-identical to the encode with the key given once.
		if (case_begin("kvdwrite/dup_identical"))
		{
			basist::key_value_vec once, twice;
			once.push_back(kw_kv("ApiDup", kw_bytes("x")));
			once.push_back(kw_kv("ApiOther", kw_bytes("o")));
			twice = once;
			twice.push_back(kw_kv("ApiDup", kw_bytes("x")));
			const kw_result a = kw_encode(false, once), b = kw_encode(false, twice);
			std::vector<std::string> keys, bkeys;
			std::vector<bytes> values;
			if ((a.m_ec != basisu::basis_compressor::cECSuccess) || (b.m_ec != basisu::basis_compressor::cECSuccess))
				case_fail("encode failed (%u, %u): %s", (uint32_t)a.m_ec, (uint32_t)b.m_ec, b.m_out.c_str());
			else if (!kw_ktx2_keys(b.m_ktx2, keys, values))
				case_fail("ktx2_transcoder rejected the KTX2 file");
			else if (kw_count(keys, "ApiDup") != 1)
				case_fail("KTX2: ApiDup written %u times", kw_count(keys, "ApiDup"));
			else if (!kw_basis_keys(b.m_basis, bkeys) || (kw_count(bkeys, "ApiDup") != 1))
				case_fail(".basis: ApiDup written %u times (or get_key_values() failed)", kw_count(bkeys, "ApiDup"));
			else if ((a.m_ktx2 != b.m_ktx2) || (a.m_basis != b.m_basis))
				case_fail("the output differs from the encode with the key given once");
			else if (b.m_out.size())
				case_fail("printed \"%s\"", b.m_out.c_str());
			case_end();
		}

		// ---- kvdwrite/sorted_code_points: KTX2 keys are in Unicode code point order (byte-wise unsigned UTF-8): "zkey" (U+007A) before
		// "\xC3\xA9key" (U+00E9), which a signed char compare would put first. .basis keeps the caller's order.
		if (case_begin("kvdwrite/sorted_code_points"))
		{
			basist::key_value_vec kv;
			kv.push_back(kw_kv("\xC3\xA9key", kw_bytes("e")));
			kv.push_back(kw_kv("zkey", kw_bytes("z")));
			kv.push_back(kw_kv("Akey", kw_bytes("a")));
			const kw_result r = kw_encode(false, kv);
			std::vector<std::string> keys, bkeys;
			std::vector<bytes> values;
			if (r.m_ec != basisu::basis_compressor::cECSuccess)
				case_fail("encode failed (%u)", (uint32_t)r.m_ec);
			else if (!kw_ktx2_keys(r.m_ktx2, keys, values))
				case_fail("ktx2_transcoder rejected the KTX2 file");
			else
			{
				for (size_t i = 1; i < keys.size(); i++)
					if (strcmp(keys[i - 1].c_str(), keys[i].c_str()) >= 0)
						case_fail("KTX2 keys not in code point order: \"%s\" then \"%s\"", keys[i - 1].c_str(), keys[i].c_str());
				size_t z = keys.size(), e = keys.size();
				for (size_t i = 0; i < keys.size(); i++)
				{
					if (keys[i] == "zkey")
						z = i;
					if (keys[i] == "\xC3\xA9key")
						e = i;
				}
				if ((z == keys.size()) || (e == keys.size()) || (z > e))
					case_fail("\"zkey\" isn't before the U+00E9 key");
				if (!kw_basis_keys(r.m_basis, bkeys) || (bkeys.size() < 3) || (bkeys[0] != "\xC3\xA9key") || (bkeys[1] != "zkey") || (bkeys[2] != "Akey"))
					case_fail(".basis keys aren't in the caller's order");
			}
			case_end();
		}

		// ---- kvdwrite/map_range_same: an HDR caller KTXmapRange equal to the writer's: written once, the file identical to the encode without it.
		bytes writer_map_range;
		kw_result hdr_plain;
		auto ensure_writer_map_range = [&](std::string& fail_msg) -> bool
		{
			if (writer_map_range.size() == 8)
				return true;
			hdr_plain = kw_encode(true, basist::key_value_vec());
			std::vector<std::string> keys;
			std::vector<bytes> values;
			if ((hdr_plain.m_ec != basisu::basis_compressor::cECSuccess) || !kw_ktx2_keys(hdr_plain.m_ktx2, keys, values))
			{
				fail_msg = basisu::string_format("the HDR encode failed (%u), or its KTX2 file didn't open", (uint32_t)hdr_plain.m_ec);
				return false;
			}
			for (size_t i = 0; i < keys.size(); i++)
				if (keys[i] == "KTXmapRange")
					writer_map_range = values[i];
			if (writer_map_range.size() != 8)
			{
				fail_msg = basisu::string_format("the writer's KTXmapRange is %u bytes", (uint32_t)writer_map_range.size());
				return false;
			}
			return true;
		};
		if (case_begin("kvdwrite/map_range_same"))
		{
			std::string fail_msg;
			if (!ensure_writer_map_range(fail_msg))
				case_fail("%s", fail_msg.c_str());
			else
			{
				std::vector<std::string> keys;
				std::vector<bytes> values;
				basist::key_value_vec kv;
				kv.push_back(kw_kv("KTXmapRange", writer_map_range));
				const kw_result r = kw_encode(true, kv);
				if ((r.m_ec != basisu::basis_compressor::cECSuccess) || !kw_ktx2_keys(r.m_ktx2, keys, values))
					case_fail("encode with the same KTXmapRange failed (%u): %s", (uint32_t)r.m_ec, r.m_out.c_str());
				else if (kw_count(keys, "KTXmapRange") != 1)
					case_fail("KTXmapRange written %u times", kw_count(keys, "KTXmapRange"));
				else if (r.m_ktx2 != hdr_plain.m_ktx2)
					case_fail("the KTX2 file differs from the encode without the caller's KTXmapRange");
			}
			case_end();
		}

		// ---- kvdwrite/reserved_7f_keys: keys made only of 0x7F bytes (the KTX2 writer's padding key) are reserved: bu_comp_params_add_key_value()
		// and basis_compress_internal() reject them (KTX2 and .basis alike), like the "KTX" prefix. Controls: a key with one other byte is fine,
		// in the C++ params path too (the encode opens and has the key once).
		if (case_begin("kvdwrite/reserved_7f_keys"))
		{
			for (uint32_t m : { 1u, 2u, 6u, 14u, 255u })
			{
				const std::string key(m, '\x7F');
				if (!basisu::basis_compress_is_reserved_key(key.c_str()) || !basisu::basis_compress_is_ktx2_padding_key(key.c_str()))
					case_fail("a key of %u 0x7F bytes isn't reserved", m);
				const uint64_t params = bu_new_comp_params();
				const uint64_t ko = bu_alloc(m), vo = bu_alloc(1);
				memcpy((void*)(uintptr_t)ko, key.data(), m);
				memset((void*)(uintptr_t)vo, 0, 1);
				if (bu_comp_params_add_key_value(params, ko, m, vo, 1))
					case_fail("bu_comp_params_add_key_value() accepted a key of %u 0x7F bytes", m);
				bu_free(ko);
				bu_free(vo);
				bu_delete_comp_params(params);
			}
			for (const char* pOk : { "\x7F" "a", "a" "\x7F", "\x7F\x7E" })
				if (basisu::basis_compress_is_reserved_key(pOk) || basisu::basis_compress_is_ktx2_padding_key(pOk))
					case_fail("key \"%s\" is reserved", pOk);
			basisu::vector<basisu::image> src;
			src.push_back(mips_test_image(8, 8, 0, false, false));
			for (uint32_t ktx2 = 0; ktx2 < 2; ktx2++)
			{
				basisu::basis_compress_extra_params extra;
				extra.m_key_values.push_back(kw_kv(std::string(6, '\x7F'), bytes(1)));
				size_t size = 0;
				stdout_capture cap, cap_err(stderr);
				void* p = basisu::basis_compress_internal(basis_tex_format::cUASTC_LDR_4x4, &src, nullptr, ktx2 ? (uint32_t)basisu::cFlagKTX2 : 0u, 0.0f, &size,
					nullptr, -1, 0, nullptr, &extra);
				cap.finish();
				cap_err.finish();
				if (p)
				{
					basisu::basis_free_data(p);
					case_fail("basis_compress_internal() (%s) accepted a key of 6 0x7F bytes", ktx2 ? "KTX2" : ".basis");
				}
			}
			basist::key_value_vec kv;
			kv.push_back(kw_kv(std::string("\x7F\x7F" "a"), bytes(1)));
			const kw_result r = kw_encode(false, kv);
			std::vector<std::string> keys;
			std::vector<bytes> values;
			if ((r.m_ec != basisu::basis_compressor::cECSuccess) || !kw_ktx2_keys(r.m_ktx2, keys, values) || (kw_count(keys, "\x7F\x7F" "a") != 1))
				case_fail("control: the key \"\\x7F\\x7Fa\" failed (%u), or wasn't written once: %s", (uint32_t)r.m_ec, r.m_out.c_str());
			case_end();
		}

		// ---- kvdwrite/capi_dup_identical: basis_compress_internal() with an identical duplicate (KTX2 and .basis): written once.
		if (case_begin("kvdwrite/capi_dup_identical"))
		{
			basisu::vector<basisu::image> src;
			src.push_back(mips_test_image(8, 8, 0, false, false));
			for (uint32_t ktx2 = 0; ktx2 < 2; ktx2++)
			{
				basisu::basis_compress_extra_params extra;
				extra.m_key_values.push_back(kw_kv("ApiDup", kw_bytes("x")));
				extra.m_key_values.push_back(kw_kv("ApiDup", kw_bytes("x")));
				size_t size = 0;
				stdout_capture cap, cap_err(stderr);
				void* p = basisu::basis_compress_internal(basis_tex_format::cUASTC_LDR_4x4, &src, nullptr, ktx2 ? (uint32_t)basisu::cFlagKTX2 : 0u, 0.0f, &size,
					nullptr, -1, 0, nullptr, &extra);
				const std::string out = cap.finish() + cap_err.finish();
				bytes f;
				if (p)
				{
					f.append((const uint8_t*)p, size);
					basisu::basis_free_data(p);
				}
				std::vector<std::string> keys;
				std::vector<bytes> values;
				if (!f.size())
					case_fail("%s: basis_compress_internal() failed: %s", ktx2 ? "KTX2" : ".basis", out.c_str());
				else if (ktx2 ? !kw_ktx2_keys(f, keys, values) : !kw_basis_keys(f, keys))
					case_fail("%s: the file didn't open", ktx2 ? "KTX2" : ".basis");
				else if (kw_count(keys, "ApiDup") != 1)
					case_fail("%s: ApiDup written %u times", ktx2 ? "KTX2" : ".basis", kw_count(keys, "ApiDup"));
			}
			case_end();
		}

#ifdef NDEBUG
		// ---- kvdwrite/rejects (Release only: Debug asserts): a conflicting duplicate, an embedded NUL in a key, and a caller KTXmapRange that
		// differs from the writer's fail, each with an error naming the key; the control encodes succeed.
		if (case_begin("kvdwrite/rejects"))
		{
			struct reject { const char* m_pName; bool m_hdr; basist::key_value_vec m_kv; const char* m_pErr; basisu::basis_compressor::error_code m_ec; };
			std::vector<reject> rs;
			{
				reject r{ "conflict", false, {}, "key/value key \"ApiDup\" appears more than once with different values",
					basisu::basis_compressor::cECFailedCreateBasisFile };		// the .basis file is written first (it always is)
				r.m_kv.push_back(kw_kv("ApiDup", kw_bytes("x")));
				r.m_kv.push_back(kw_kv("ApiDup", kw_bytes("y")));
				rs.push_back(r);
			}
			{
				reject r{ "embedded_nul", false, {}, "invalid key/value key \"a?b\"", basisu::basis_compressor::cECFailedCreateBasisFile };
				r.m_kv.push_back(kw_kv(std::string("a\0b", 3), kw_bytes("x")));
				rs.push_back(r);
			}
			std::string mr_fail;
			if (ensure_writer_map_range(mr_fail))
			{
				bytes other(writer_map_range);
				other[0] ^= 1;
				reject r{ "map_range_differs", true, {}, "key/value key \"KTXmapRange\" appears more than once with different values",
					basisu::basis_compressor::cECFailedCreateKTX2File };		// .basis keeps a caller's KTXmapRange (it skips its own)
				r.m_kv.push_back(kw_kv("KTXmapRange", other));
				rs.push_back(r);
			}
			else
				case_fail("could not obtain writer KTXmapRange: %s", mr_fail.c_str());
			for (const reject& r : rs)
			{
				const kw_result e = kw_encode(r.m_hdr, r.m_kv);
				if (e.m_ec != r.m_ec)
					case_fail("%s: error code %u, expected %u", r.m_pName, (uint32_t)e.m_ec, (uint32_t)r.m_ec);
				if (e.m_out.find(r.m_pErr) == std::string::npos)
					case_fail("%s: printed \"%s\", expected \"%s\"", r.m_pName, e.m_out.c_str(), r.m_pErr);
			}
			// Keys made only of 0x7F bytes are reserved for the KTX2 writer's alignment padding key (2, 6 or 14 bytes of 0x7F, value one 0 byte; only
			// without supercompression): with KTX2 output every such caller key fails with cECFailedCreateKTX2File, whatever the key/value data's
			// size. A filler key (value 0-12 bytes) moves the KVD end through every 4-byte step, so the padding key the writer needs varies.
			for (uint32_t fill = 0; fill < 4; fill++)
			{
				for (uint32_t m : { 1u, 2u, 6u, 7u, 14u, 20u })
				{
					basist::key_value_vec kv;
					bytes fv;
					for (uint32_t i = 0; i < fill * 4; i++)
						fv.push_back('f');
					kv.push_back(kw_kv("ApiFill", fv));
					kv.push_back(kw_kv(std::string(m, '\x7F'), bytes(1)));
					const kw_result e = kw_encode(false, kv);
					if ((e.m_ec != basisu::basis_compressor::cECFailedCreateKTX2File) ||
						(e.m_out.find("0x7F bytes is reserved: the KTX2 writer uses keys made only of 0x7F bytes") == std::string::npos))
						case_fail("0x7F key: fill %u, length %u: error code %u, printed \"%s\"", fill, m, (uint32_t)e.m_ec, e.m_out.c_str());
				}
			}

			// Controls: the same encodes with distinct keys succeed.
			basist::key_value_vec ok;
			ok.push_back(kw_kv("ApiDup", kw_bytes("x")));
			ok.push_back(kw_kv("ApiDup2", kw_bytes("y")));
			if (kw_encode(false, ok).m_ec != basisu::basis_compressor::cECSuccess)
				case_fail("control: distinct keys failed");

			// basis_compress_internal(): a conflicting duplicate fails (KTX2 and .basis); the embedded NUL fails its existing key check.
			basisu::vector<basisu::image> src;
			src.push_back(mips_test_image(8, 8, 0, false, false));
			for (uint32_t ktx2 = 0; ktx2 < 2; ktx2++)
			{
				for (uint32_t kind = 0; kind < 2; kind++)
				{
					basisu::basis_compress_extra_params extra;
					if (kind == 0)
					{
						extra.m_key_values.push_back(kw_kv("ApiDup", kw_bytes("x")));
						extra.m_key_values.push_back(kw_kv("ApiDup", kw_bytes("y")));
					}
					else
						extra.m_key_values.push_back(kw_kv(std::string("a\0b", 3), kw_bytes("x")));
					size_t size = 0;
					stdout_capture cap, cap_err(stderr);
					void* p = basisu::basis_compress_internal(basis_tex_format::cUASTC_LDR_4x4, &src, nullptr, ktx2 ? (uint32_t)basisu::cFlagKTX2 : 0u, 0.0f, &size,
						nullptr, -1, 0, nullptr, &extra);
					const std::string out = cap.finish() + cap_err.finish();
					if (p)
					{
						basisu::basis_free_data(p);
						case_fail("basis_compress_internal() (%s) accepted %s", ktx2 ? "KTX2" : ".basis", kind ? "a key with an embedded NUL" : "a conflicting duplicate key");
					}
					else if (!kind && (out.find("key/value key \"ApiDup\" appears more than once with different values") == std::string::npos))
						case_fail("basis_compress_internal(): printed \"%s\"", out.c_str());
				}
			}
			case_end();
		}
#endif
	}
	// ---------------------------------------------------------------------------------------------------------------------------------------
	// Group locale: numbers in key values don't depend on the C locale (owner 2026-11-27). atof() and "%f"/"%g" follow setlocale(): under a
	// comma decimal locale atof("2.5") was 2.0 and the encoder wrote "2,500000". Every case runs twice: locale/C/... in the "C" locale and
	// locale/comma/... in a comma decimal locale (Windows "de-DE"; POSIX de_DE.UTF-8 and the like, or fr_FR; skipped if none is installed).
	// - locale/<loc>/ktx2_read/<name>: an 8x8 UASTC LDR 4x4 KTX2 (kvdstrict's base file) with an LDRUpconversionMultiplier key holding the
	//   value text: ktx2_transcoder::init() accepts the file and get_ldr_hdr_upconversion_nit_multiplier() is the expected value (0 for
	//   anything that isn't an ASCII decimal number, or is negative or doesn't fit in a float: optional metadata, the file still loads).
	// - locale/<loc>/parse/<name>, locale/<loc>/parse/limits: basist::parse_decimal_float() directly (the grammar, limits, NUL/length
	//   handling, every byte value after a digit).
	// - locale/<loc>/format: basisu::format_float_c_locale() is byte-identical to fmt_string("{}") / fmt_string("{g}") ("%f"/"%g") in the "C"
	//   locale (so the files the encoder writes don't change), on fixed and seeded random floats in [0, 65504] (the multiplier's range), in
	//   both locales; and parse_decimal_float() reads each of those "C" locale texts back bit-identical to (float)atof() in the "C" locale.
	// - locale/<loc>/write: an LDR source upconverted to UASTC HDR 4x4 with multiplier 2.5: the KTX2 value is "2.500000", the .basis value
	//   "2.5", and the KTX2 file reads back 2.5.
	// ---------------------------------------------------------------------------------------------------------------------------------------

	// Saves the C locale and restores it on destruction.
	struct locale_restorer
	{
		std::string m_saved;
		locale_restorer() { const char* p = setlocale(LC_ALL, nullptr); m_saved = p ? p : "C"; }
		~locale_restorer() { setlocale(LC_ALL, m_saved.c_str()); }
	};

	// Switches to a comma decimal C locale; returns its name, or nullptr (back in the "C" locale) if none is installed.
	static const char* locale_set_comma()
	{
		static const char* const s_names[] = { "de-DE", "de_DE.UTF-8", "de_DE.utf8", "de_DE", "German_Germany.1252", "German", "fr-FR", "fr_FR.UTF-8", "fr_FR.utf8", "fr_FR", "French_France.1252" };
		for (const char* pName : s_names)
		{
			if (setlocale(LC_ALL, pName))
			{
				const struct lconv* pL = localeconv();
				char buf[32] = {};
				snprintf(buf, sizeof(buf), "%.1f", 1.5);
				if (pL && pL->decimal_point && (strcmp(pL->decimal_point, ",") == 0) && (strcmp(buf, "1,5") == 0))
					return pName;
			}
		}
		setlocale(LC_ALL, "C");
		return nullptr;
	}

	// Switches to a Turkish C locale (preferring single-byte codepages where tolower('I') != 'i'); returns its name, or nullptr if none is installed.
	static const char* locale_set_turkish()
	{
		static const char* const s_names[] = {
			"tr_TR.ISO-8859-9", "tr_TR.iso88599", "Turkish_Turkey.1254", "tr_TR", "tr-TR", "tr_TR.UTF-8", "tr_TR.utf8", "Turkish"
		};
		for (const char* pName : s_names)
		{
			if (setlocale(LC_ALL, pName))
				return pName;
		}
		setlocale(LC_ALL, "C");
		return nullptr;
	}

	static std::string locale_printable(const std::string& s);

	// Helper to run all Bucket-1 library locale-independence checks under the currently active C locale.
	static void locale_library_cases(const char* pLoc, const std::string& ref_rdo_json)
	{
		// 1. parse_float_strict() & parse_opt_float() (parsing '.' decimals, rejecting ',', and range error message with '.')
		if (case_begin("locale/%s/parse_float", pLoc))
		{
			double d = -1.0;
			if ((!basisu::parse_float_strict("2.5", -100.0, 100.0, d)) || (d != 2.5))
				case_fail("parse_float_strict(\"2.5\") failed (got %.17g)", d);
			if ((!basisu::parse_float_strict("0.00125", -100.0, 100.0, d)) || (d != 0.00125))
				case_fail("parse_float_strict(\"0.00125\") failed (got %.17g)", d);
			if ((!basisu::parse_float_strict("-1.5e-3", -100.0, 100.0, d)) || (d != -1.5e-3))
				case_fail("parse_float_strict(\"-1.5e-3\") failed (got %.17g)", d);

			double sentinel = 42.0;
			if (basisu::parse_float_strict("2,5", -100.0, 100.0, sentinel) || (sentinel != 42.0))
				case_fail("parse_float_strict(\"2,5\") should fail and leave val untouched");

			float f = -1.0f;
			std::string err;
			if ((!basisu::parse_opt_float("-opt", "2.5", 0.0f, 10.0f, f, err)) || (f != 2.5f))
				case_fail("parse_opt_float(\"2.5\") failed: %s", err.c_str());
			if ((!basisu::parse_opt_float("-opt", "0.00125", 0.0f, 10.0f, f, err)) || (f != 0.00125f))
				case_fail("parse_opt_float(\"0.00125\") failed: %s", err.c_str());
			if ((!basisu::parse_opt_float("-opt", "-1.5e-3", -10.0f, 10.0f, f, err)) || (f != -1.5e-3f))
				case_fail("parse_opt_float(\"-1.5e-3\") failed: %s", err.c_str());
			if (basisu::parse_opt_float("-opt", "2,5", 0.0f, 10.0f, f, err))
				case_fail("parse_opt_float(\"2,5\") should fail");

			err.clear();
			if (basisu::parse_opt_float("-opt", "9.5", 0.5f, 2.5f, f, err))
				case_fail("parse_opt_float out-of-range should fail");
			else if (err.find("[0.5,2.5]") == std::string::npos)
				case_fail("parse_opt_float range error used non-C decimal point: \"%s\"", err.c_str());

			// Direct parse_double_c_locale() checks (decimal-only grammar, ppEnd, -0.0, inf/nan/hex, nullptr)
			const char* pEnd = nullptr;
			if ((basisu::parse_double_c_locale(".5", &pEnd) != 0.5) || (!pEnd) || (*pEnd != '\0'))
				case_fail("parse_double_c_locale(\".5\") failed");
			if ((basisu::parse_double_c_locale("1.", &pEnd) != 1.0) || (!pEnd) || (*pEnd != '\0'))
				case_fail("parse_double_c_locale(\"1.\") failed");
			if ((basisu::parse_double_c_locale("1.5e+", &pEnd) != 1.5) || (!pEnd) || (strcmp(pEnd, "e+") != 0))
				case_fail("parse_double_c_locale(\"1.5e+\") failed (end=\"%s\")", pEnd ? pEnd : "<null>");
			const double neg_zero_exp = -0.0;
			const double neg_zero_got = basisu::parse_double_c_locale("-0.0", &pEnd);
			if ((memcmp(&neg_zero_got, &neg_zero_exp, sizeof(double)) != 0) || (!pEnd) || (*pEnd != '\0'))
				case_fail("parse_double_c_locale(\"-0.0\") failed");
			if ((basisu::parse_double_c_locale("  2.5xyz", &pEnd) != 2.5) || (!pEnd) || (strcmp(pEnd, "xyz") != 0))
				case_fail("parse_double_c_locale(\"  2.5xyz\") failed");
			if ((basisu::parse_double_c_locale("2,5", &pEnd) != 2.0) || (!pEnd) || (strcmp(pEnd, ",5") != 0))
				case_fail("parse_double_c_locale(\"2,5\") failed");
			const char* pInf = "inf";
			if ((basisu::parse_double_c_locale(pInf, &pEnd) != 0.0) || (pEnd != pInf))
				case_fail("parse_double_c_locale(\"inf\") should not consume");
			const char* pNan = "nan";
			if ((basisu::parse_double_c_locale(pNan, &pEnd) != 0.0) || (pEnd != pNan))
				case_fail("parse_double_c_locale(\"nan\") should not consume");
			const char* pHex = "0x1p1";
			if ((basisu::parse_double_c_locale(pHex, &pEnd) != 0.0) || (pEnd != pHex + 1))
				case_fail("parse_double_c_locale(\"0x1p1\") should stop at 'x'");
			pEnd = pHex;
			if ((basisu::parse_double_c_locale(nullptr, &pEnd) != 0.0) || (pEnd != nullptr))
				case_fail("parse_double_c_locale(nullptr) failed");

			case_end();
		}

		// 2. write_rgbe() + read_rgbe() round-trip preserving exact EXPOSURE and GAMMA
		if (case_begin("locale/%s/rgbe_roundtrip", pLoc))
		{
			basisu::imagef img(4, 4);
			for (uint32_t y = 0; y < 4; y++)
				for (uint32_t x = 0; x < 4; x++)
					img(x, y).set(1.0f, 0.5f, 0.25f, 1.0f);

			basisu::rgbe_header_info winfo;
			winfo.m_exposure = 2.5;
			winfo.m_has_exposure = true;
			winfo.m_gamma = 2.2;
			winfo.m_has_gamma = true;

			basisu::uint8_vec buf;
			if (!basisu::write_rgbe(buf, img, winfo))
				case_fail("write_rgbe() failed");
			else
			{
				const std::string hdr_str(reinterpret_cast<const char*>(buf.data()), std::min<size_t>(buf.size(), 256));
				if (hdr_str.find("EXPOSURE=2.5\n") == std::string::npos)
					case_fail("write_rgbe() header missing EXPOSURE=2.5");
				if (hdr_str.find("GAMMA=2.2\n") == std::string::npos)
					case_fail("write_rgbe() header missing GAMMA=2.2");

				basisu::imagef decoded;
				basisu::rgbe_header_info rinfo;
				if (!basisu::read_rgbe(buf, decoded, rinfo))
					case_fail("read_rgbe() failed");
				else if ((!rinfo.m_has_exposure) || (rinfo.m_exposure != 2.5) || (!rinfo.m_has_gamma) || (rinfo.m_gamma != 2.2))
					case_fail("read_rgbe() round-trip mismatch: has_exp=%u exp=%.17g has_gamma=%u gamma=%.17g",
						(uint32_t)rinfo.m_has_exposure, rinfo.m_exposure, (uint32_t)rinfo.m_has_gamma, rinfo.m_gamma);

				// Also verify lowercase header keys + leading spaces/tabs in EXPOSURE=/GAMMA=
				std::string hdr_mod(reinterpret_cast<const char*>(buf.data()), buf.size());
				const size_t pos_exp = hdr_mod.find("EXPOSURE=2.5\n");
				if (pos_exp != std::string::npos)
					hdr_mod.replace(pos_exp, 13, "exposure= \t2.5\n");
				const size_t pos_gam = hdr_mod.find("GAMMA=2.2\n");
				if (pos_gam != std::string::npos)
					hdr_mod.replace(pos_gam, 10, "gamma=  2.2\n");
				basisu::uint8_vec buf_mod(hdr_mod.size());
				memcpy(buf_mod.data(), hdr_mod.data(), hdr_mod.size());
				basisu::imagef decoded2;
				basisu::rgbe_header_info rinfo2;
				if ((!basisu::read_rgbe(buf_mod, decoded2, rinfo2)) || (!rinfo2.m_has_exposure) || (rinfo2.m_exposure != 2.5) || (!rinfo2.m_has_gamma) || (rinfo2.m_gamma != 2.2))
					case_fail("read_rgbe() lowercase/whitespace header mismatch: exp=%.17g gamma=%.17g", rinfo2.m_exposure, rinfo2.m_gamma);
			}
			case_end();
		}

		// 3. xuastc_ldr_rdo_tuning::get_json() produces valid C-locale JSON matching reference
		if (case_begin("locale/%s/rdo_tuning_json", pLoc))
		{
			basisu::astc_ldr::xuastc_ldr_rdo_tuning t;
			t.m_lambda_scale = 0.6f;
			t.m_seam_weight = 1.25f;
			t.m_mask_lo = 0.05f;
			const std::string json = t.get_json();
			if (json != ref_rdo_json)
				case_fail("get_json() differed from C locale:\n  got: %s\n  ref: %s", json.c_str(), ref_rdo_json.c_str());
			// Ensure no decimal comma after ':' (e.g. ":0,6")
			for (size_t i = 0; i + 2 < json.size(); i++)
			{
				if ((json[i] == ',') && (json[i + 1] >= '0') && (json[i + 1] <= '9'))
				{
					case_fail("get_json() contains comma-decimal: %s", json.c_str());
					break;
				}
			}
			// Non-finite guard still emits 0 (not nan/inf or comma)
			basisu::astc_ldr::xuastc_ldr_rdo_tuning t_nan;
			t_nan.m_lambda_scale = std::numeric_limits<float>::quiet_NaN();
			const std::string json_nan = t_nan.get_json();
			if (json_nan.find("\"lambda_scale\":0,") == std::string::npos)
				case_fail("get_json() non-finite guard failed: %s", json_nan.c_str());
			case_end();
		}

		// 4. set_convar() / convar::get_val_as_string() round-trip under active locale
		if (case_begin("locale/%s/convar", pLoc))
		{
			basisu::convar* pCV = nullptr;
			for (basisu::convar* p : basisu::get_convars())
			{
				if (p && (p->get_name() == "astc_refine_cross_block_penalty_weight"))
				{
					pCV = p;
					break;
				}
			}
			if (!pCV)
				case_fail("float convar astc_refine_cross_block_penalty_weight not found");
			else
			{
				struct convar_restorer
				{
					std::string m_name;
					~convar_restorer() { stdout_capture cap; basisu::reset_convar(m_name); (void)cap.finish(); }
				} cv_restore{ pCV->get_name() };

				{
					stdout_capture cap;
					basisu::set_convar(pCV->get_name(), "0.5");
					(void)cap.finish();
				}
				if ((pCV->get_float() != 0.5f) || (pCV->get_val_as_string() != "0.500000"))
					case_fail("set_convar(\"0.5\"): val=%.9g str=\"%s\"", pCV->get_float(), pCV->get_val_as_string().c_str());

				{
					stdout_capture cap;
					basisu::set_convar(pCV->get_name(), "1.25");
					(void)cap.finish();
				}
				if ((pCV->get_float() != 1.25f) || (pCV->get_val_as_string() != "1.250000"))
					case_fail("set_convar(\"1.25\"): val=%.9g str=\"%s\"", pCV->get_float(), pCV->get_val_as_string().c_str());

				// Reject comma-decimal and non-finite inputs without overwriting current value
				{
					stdout_capture cap;
					basisu::set_convar(pCV->get_name(), "2,5");
					basisu::set_convar(pCV->get_name(), "nan");
					basisu::set_convar(pCV->get_name(), "inf");
					(void)cap.finish();
				}
				if (pCV->get_float() != 1.25f)
					case_fail("set_convar() accepted invalid value; val changed to %.9g", pCV->get_float());
			}

			// Integer convar round-trip + invalid rejection
			basisu::convar* pIntCV = nullptr;
			for (basisu::convar* p : basisu::get_convars())
			{
				if (p && (p->get_name() == "astc_refine_max_new_blocks"))
				{
					pIntCV = p;
					break;
				}
			}
			if (!pIntCV)
				case_fail("int convar astc_refine_max_new_blocks not found");
			else
			{
				struct int_convar_restorer
				{
					std::string m_name;
					~int_convar_restorer() { stdout_capture cap; basisu::reset_convar(m_name); (void)cap.finish(); }
				} icv_restore{ pIntCV->get_name() };

				{
					stdout_capture cap;
					basisu::set_convar(pIntCV->get_name(), "32");
					(void)cap.finish();
				}
				if ((pIntCV->get_int() != 32) || (pIntCV->get_val_as_string() != "32"))
					case_fail("set_convar(int, \"32\"): val=%i str=\"%s\"", pIntCV->get_int(), pIntCV->get_val_as_string().c_str());

				{
					stdout_capture cap;
					basisu::set_convar(pIntCV->get_name(), "12.5");
					basisu::set_convar(pIntCV->get_name(), "abc");
					basisu::set_convar(pIntCV->get_name(), "99999999999999999999");
					(void)cap.finish();
				}
				if (pIntCV->get_int() != 32)
					case_fail("set_convar(int) accepted invalid value; val changed to %i", pIntCV->get_int());
			}
			case_end();
		}

		// 5. fmt_string() float/double formatting, format_float_c_locale(precision), and metadata_list::format_value()
		if (case_begin("locale/%s/fmt_and_metadata", pLoc))
		{
			const std::string s1 = basisu::fmt_string("{}", 1.5f);
			if (s1 != "1.500000")
				case_fail("fmt_string(\"{}\", 1.5f) = \"%s\", expected \"1.500000\"", s1.c_str());

			const std::string s2 = basisu::fmt_string("{.3f}", 1.25);
			if (s2 != "1.250")
				case_fail("fmt_string(\"{.3f}\", 1.25) = \"%s\", expected \"1.250\"", s2.c_str());

			const std::string s3 = basisu::fmt_string("{#.0f}", 1.0f);
			if (s3 != "1.")
				case_fail("fmt_string(\"{#.0f}\", 1.0f) = \"%s\", expected \"1.\"", s3.c_str());

			const std::string s4 = basisu::fmt_string("{#.0e}", 1.0);
			if (s4.find("1.e") != 0)
				case_fail("fmt_string(\"{#.0e}\", 1.0) = \"%s\", expected prefix \"1.e\"", s4.c_str());

			const std::string s5 = basisu::fmt_string("{+08.2f}", 1.5);
			if (s5 != "+0001.50")
				case_fail("fmt_string(\"{+08.2f}\", 1.5) = \"%s\", expected \"+0001.50\"", s5.c_str());

			const std::string fp6 = basisu::format_float_c_locale(1.5, true, 6);
			if (fp6 != "1.5")
				case_fail("format_float_c_locale(1.5, true, 6) = \"%s\", expected \"1.5\"", fp6.c_str());

			basisu::metadata_list ml;
			ml.add_float("scale", 1.5);
			ml.add_float("gamma", 2.25);
			const std::string mv0 = ml.format_value(0);
			const std::string mv1 = ml.format_value(1);
			if ((mv0 != "1.5") || (mv1 != "2.25"))
				case_fail("metadata_list::format_value() = \"%s\" / \"%s\", expected \"1.5\" / \"2.25\"", mv0.c_str(), mv1.c_str());

			case_end();
		}

		// 6. Pure-ASCII case helpers, string_tolower UTF-8 preservation, string_begins_with, parse_opt_swizzle, parse_dds_output_format
		if (case_begin("locale/%s/ascii_case", pLoc))
		{
			const std::string utf8_in = "caf\xC3\xA9_QOI_JFIF_I";
			const std::string utf8_exp = "caf\xC3\xA9_qoi_jfif_i";
			const std::string utf8_got = basisu::string_tolower(utf8_in);
			if (utf8_got != utf8_exp)
				case_fail("string_tolower(\"caf\\xC3\\xA9_QOI_JFIF_I\") = \"%s\", expected \"%s\"", locale_printable(utf8_got).c_str(), locale_printable(utf8_exp).c_str());

			if ((basisu::ascii_tolower('I') != 'i') || (basisu::ascii_toupper('i') != 'I') || (basisu::ascii_tolower('\xC3') != '\xC3') || (basisu::ascii_toupper('\xE9') != '\xE9'))
				case_fail("ascii_tolower/ascii_toupper failed on 'I'/'i'/UTF-8 bytes");

			if (!basisu::string_begins_with("IMAGE_HDR", "image_"))
				case_fail("string_begins_with(\"IMAGE_HDR\", \"image_\") returned false");
			if (basisu::string_begins_with("IMG", "image_"))
				case_fail("string_begins_with(\"IMG\", \"image_\") returned true");

			if (basisu::ascii_strcasecmp("QOI", "qoi") != 0)
				case_fail("ascii_strcasecmp(\"QOI\", \"qoi\") != 0");
			if (basisu::ascii_strcasecmp("JFIF", "jfif") != 0)
				case_fail("ascii_strcasecmp(\"JFIF\", \"jfif\") != 0");
			if (basisu::ascii_strncasecmp("IMAGE_HDR", "image_", 6) != 0)
				case_fail("ascii_strncasecmp(\"IMAGE_HDR\", \"image_\", 6) != 0");
			if ((basisu::ascii_strncasecmp("abc", "xyz", 0) != 0) || (basisu::ascii_strncasecmp(nullptr, nullptr, 0) != 0))
				case_fail("ascii_strncasecmp(..., 0) != 0");
			if (basisu::ascii_strcasecmp("\xFF", "a") <= 0)
				case_fail("ascii_strcasecmp(\"\\xFF\", \"a\") <= 0 (expected unsigned byte order)");

			int sw[4] = { -1, -1, -1, -1 };
			std::string err;
			if ((!basisu::parse_opt_swizzle("-swizzle", "rgba", sw, err)) || (sw[0] != 0) || (sw[1] != 1) || (sw[2] != 2) || (sw[3] != 3))
				case_fail("parse_opt_swizzle(\"rgba\") failed: %s", err.c_str());
			if ((!basisu::parse_opt_swizzle("-swizzle", "BGRA", sw, err)) || (sw[0] != 2) || (sw[1] != 1) || (sw[2] != 0) || (sw[3] != 3))
				case_fail("parse_opt_swizzle(\"BGRA\") failed: %s", err.c_str());
			if (basisu::parse_opt_swizzle("-swizzle", "Irgb", sw, err))
				case_fail("parse_opt_swizzle(\"Irgb\") should fail");

			basisu::dds_output_format dds_fmt = basisu::cDDSFmtInvalid;
			if ((!basisu::parse_dds_output_format("BC7", dds_fmt)) || (dds_fmt != basisu::cDDSFmtBC7))
				case_fail("parse_dds_output_format(\"BC7\") failed");
			if ((!basisu::parse_dds_output_format("A1R5G6B5", dds_fmt)) || (dds_fmt != basisu::cDDSFmtA1R5G5B5))
				case_fail("parse_dds_output_format(\"A1R5G6B5\") failed");
			if ((!basisu::parse_dds_output_format("RGBA8", dds_fmt)) || (dds_fmt != basisu::cDDSFmtA8B8G8R8))
				case_fail("parse_dds_output_format(\"RGBA8\") failed");

			case_end();
		}

		// 7. Image format dispatch with uppercase .QOI / .HDR / .EXR extensions (sensitive to Turkish 'I')
		if (case_begin("locale/%s/image_ext_dispatch", pLoc))
		{
			if (!basisu::is_image_filename_hdr("test.HDR") || !basisu::is_image_filename_hdr("test.EXR") || basisu::is_image_filename_hdr("test.QOI"))
				case_fail("is_image_filename_hdr() failed on uppercase extensions");

			// Minimal valid 2x2 RGBA QOI image in memory: 14-byte header + 4x QOI_OP_RUN/RGBA (here 4 black pixels via QOI_OP_RUN(4) = 0xC3) + 8-byte end marker.
			static const uint8_t s_qoi_2x2[23] = {
				'q', 'o', 'i', 'f',
				0, 0, 0, 2,			// width = 2
				0, 0, 0, 2,			// height = 2
				4, 0,				// channels = 4 (RGBA), colorspace = 0 (sRGB)
				0xC3,				// QOI_OP_RUN: repeat previous pixel (0,0,0,255) 4 times
				0, 0, 0, 0, 0, 0, 0, 1
			};

			uint32_t w = 0, h = 0;
			if ((!basisu::get_ldr_image_info(s_qoi_2x2, sizeof(s_qoi_2x2), "QOI", w, h)) || (w != 2) || (h != 2))
				case_fail("get_ldr_image_info(..., \"QOI\") failed (got %ux%u)", w, h);

			// Also test load_image() on a temp file with uppercase .QOI extension
#ifdef _WIN32
			std::string qoi_path = ".";
#ifdef _MSC_VER
			char* pTmp = nullptr;
			size_t tmp_len = 0;
			if ((_dupenv_s(&pTmp, &tmp_len, "TEMP") == 0) && pTmp)
			{
				if (pTmp[0])
					qoi_path = pTmp;
				free(pTmp);
			}
#else
			const char* pTmp = getenv("TEMP");
			if ((!pTmp) || (!pTmp[0]))
				pTmp = getenv("TMP");
			if (pTmp && pTmp[0])
				qoi_path = pTmp;
#endif
#else
			const char* pTmp = getenv("TMPDIR");
			std::string qoi_path = (pTmp && pTmp[0]) ? std::string(pTmp) : std::string("/tmp");
#endif
#ifdef _WIN32
			const int pid = _getpid();
#else
			const int pid = (int)getpid();
#endif
			qoi_path += basisu::string_format("/basisu_api_test_locale_%s_%i.QOI", pLoc, pid);
			if (!basisu::write_data_to_file(qoi_path.c_str(), s_qoi_2x2, sizeof(s_qoi_2x2)))
				case_fail("couldn't write temp QOI file %s", qoi_path.c_str());
			else
			{
				basisu::image loaded;
				const bool ok = basisu::load_image(qoi_path.c_str(), loaded);
				remove(qoi_path.c_str());
				if ((!ok) || (loaded.get_width() != 2) || (loaded.get_height() != 2))
					case_fail("load_image(\"%s\") failed (ok=%u, %ux%u)", qoi_path.c_str(), (uint32_t)ok, loaded.get_width(), loaded.get_height());
			}

			case_end();
		}
	}

	// m_parse_ok / m_parse_v: parse_decimal_float()'s own result (it accepts negative numbers; the reader clamps them to 0).
	struct locale_read_case { const char* m_pName; std::string m_text; bool m_nul; float m_expect; bool m_parse_ok; float m_parse_v; };

	static std::vector<locale_read_case> locale_read_cases()
	{
		std::vector<locale_read_case> c;
		c.push_back({ "2.5", "2.5", true, 2.5f, true, 2.5f });
		c.push_back({ "100_f", "100.000000", true, 100.0f, true, 100.0f });		// what the KTX2 writer writes for the default
		c.push_back({ "2.500000", "2.500000", true, 2.5f, true, 2.5f });
		c.push_back({ "1", "1", true, 1.0f, true, 1.0f });
		c.push_back({ "0.000001", "0.000001", true, 0.000001f, true, 0.000001f });
		c.push_back({ "65504", "65504.000000", true, 65504.0f, true, 65504.0f });
		c.push_back({ "80.5_no_nul", "80.5", false, 80.5f, true, 80.5f });		// no terminating NUL in the file
		c.push_back({ "1e+06", "1e+06", true, 1e6f, true, 1e6f });				// "%g" form (the .basis writer)
		c.push_back({ "1.5E2", "1.5E2", true, 150.0f, true, 150.0f });
		c.push_back({ "plus", "+3", true, 3.0f, true, 3.0f });
		c.push_back({ "neg", "-2.5", true, 0.0f, true, -2.5f });					// negative: the existing clamp
		c.push_back({ "lead_space", " 3.0", true, 0.0f, false, 0.0f });			// not a decimal number (atof() gave 3)
		c.push_back({ "trail_space", "3.0 ", true, 0.0f, false, 0.0f });
		c.push_back({ "comma", "2,5", true, 0.0f, false, 0.0f });					// atof(): 2 in "C", 2.5 in a comma locale
		c.push_back({ "comma_writer", "2,500000", true, 0.0f, false, 0.0f });		// what the old writer wrote under a comma locale
		c.push_back({ "garbage", "abc", true, 0.0f, false, 0.0f });
		c.push_back({ "trailing_text", "2.5x", true, 0.0f, false, 0.0f });
		c.push_back({ "empty", "", true, 0.0f, false, 0.0f });
		c.push_back({ "dot", ".", true, 0.0f, false, 0.0f });
		c.push_back({ "nan", "nan", true, 0.0f, false, 0.0f });
		c.push_back({ "inf", "inf", true, 0.0f, false, 0.0f });
		c.push_back({ "infinity", "-INFINITY", true, 0.0f, false, 0.0f });
		c.push_back({ "hex", "0x10", true, 0.0f, false, 0.0f });
		c.push_back({ "huge_exp", "1e999999999999999999", true, 0.0f, false, 0.0f });		// doesn't fit in a float
		c.push_back({ "tiny_exp", "1e-999999999999999999", true, 0.0f, true, 0.0f });		// 0 (fits)
		c.push_back({ "flt_max_over", "3.5e38", true, 0.0f, false, 0.0f });
		c.push_back({ "long_int", std::string(400, '7'), true, 0.0f, false, 0.0f });			// 400 digits: doesn't fit
		c.push_back({ "long_frac", "1." + std::string(400, '0') + "1", true, 1.0f, true, 1.0f });	// digits beyond the kept precision are dropped
		c.push_back({ "long_zeros", "0." + std::string(400, '0') + "5", true, 0.0f, true, 0.0f });
		c.push_back({ "long_lead_zeros", std::string(400, '0') + "42.25", true, 42.25f, true, 42.25f });
		c.push_back({ "high_byte", "2\xB2", true, 0.0f, false, 0.0f });		// a superscript two in Latin-1 (isdigit() may accept it in some locales)
		return c;
	}

	// The direct parse_decimal_float() and format_float_c_locale() cases (the helpers this group tests).
	static void locale_helper_cases(const char* pLoc, const std::vector<float>& vals, const std::vector<std::string>& c_f, const std::vector<std::string>& c_g,
		const std::vector<float>& c_atof_f, const std::vector<float>& c_atof_g)
	{
		for (const locale_read_case& rc : locale_read_cases())
		{
			if (!case_begin("locale/%s/parse/%s", pLoc, rc.m_pName))
				continue;
			float v = -1.0f;
			const bool ok = basist::parse_decimal_float(rc.m_text.data(), rc.m_text.size(), v);
			if ((ok != rc.m_parse_ok) || (memcmp(&v, &rc.m_parse_v, sizeof(float)) != 0))
				case_fail("parse_decimal_float(\"%s\"): returned %u, value %.9g; expected %u, %.9g", (rc.m_text.size() > 60) ? "<long>" : rc.m_text.c_str(),
					(uint32_t)ok, v, (uint32_t)rc.m_parse_ok, rc.m_parse_v);
			case_end();
		}

		if (case_begin("locale/%s/parse/limits", pLoc))
		{
			struct lim { const char* m_pText; size_t m_len; bool m_ok; float m_v; };
			const lim lims[] = {
				{ "340282346638528859811704183484516925440.000000", SIZE_MAX, true, FLT_MAX },		// "%f" of FLT_MAX
				{ "3.40282347e+38", SIZE_MAX, true, FLT_MAX },
				{ "1.4e-45", SIZE_MAX, true, 1.4e-45f },											// the smallest denormal
				{ "-0", SIZE_MAX, true, -0.0f },
				{ "2.5", 1, true, 2.0f },															// str_len ends the text
				{ "2.5", 0, false, 0.0f },
				{ "1e", SIZE_MAX, false, 0.0f },
				{ "1e+", SIZE_MAX, false, 0.0f },
				{ "e5", SIZE_MAX, false, 0.0f },
				{ "--1", SIZE_MAX, false, 0.0f },
				{ "1..2", SIZE_MAX, false, 0.0f },
				{ ".5", SIZE_MAX, true, 0.5f },
				{ "5.", SIZE_MAX, true, 5.0f },
			};
			for (const lim& l : lims)
			{
				const size_t len = (l.m_len == SIZE_MAX) ? strlen(l.m_pText) : l.m_len;
				float v = -1.0f;
				const bool ok = basist::parse_decimal_float(l.m_pText, len, v);
				if ((ok != l.m_ok) || (memcmp(&v, &l.m_v, sizeof(float)) != 0))
					case_fail("parse_decimal_float(\"%s\", %u): returned %u, value %.9g; expected %u, %.9g", l.m_pText, (uint32_t)len, (uint32_t)ok, v, (uint32_t)l.m_ok, l.m_v);
			}
			// The text ends at the first NUL; a null pointer is rejected.
			float v = -1.0f;
			if ((!basist::parse_decimal_float("7.5\0garbage", 11, v)) || (v != 7.5f))
				case_fail("parse_decimal_float(\"7.5\\0garbage\"): not 7.5");
			if (basist::parse_decimal_float(nullptr, 3, v) || (v != 0.0f))
				case_fail("parse_decimal_float(nullptr): accepted");
			// Every byte value after "1": only a NUL, a digit or '.' gives a number ('e'/'E' need exponent digits).
			for (uint32_t b = 0; b < 256; b++)
			{
				const char s[3] = { '1', (char)b, 0 };
				const bool ok = basist::parse_decimal_float(s, 2, v);
				const bool expect_ok = (b == 0) || ((b >= '0') && (b <= '9')) || (b == '.');
				if (ok != expect_ok)
					case_fail("parse_decimal_float(\"1\" + byte 0x%02X): returned %u", b, (uint32_t)ok);
			}
			case_end();
		}

		if (case_begin("locale/%s/format", pLoc))
		{
			uint32_t mismatches = 0;
			for (size_t i = 0; i < vals.size(); i++)
			{
				const std::string f = basisu::format_float_c_locale(vals[i], false), g = basisu::format_float_c_locale(vals[i], true);
				if ((f != c_f[i]) || (g != c_g[i]))
				{
					if (mismatches++ < 8)
						case_fail("format_float_c_locale(%.9g): \"%s\" / \"%s\", the \"C\" locale's \"%%f\"/\"%%g\" gave \"%s\" / \"%s\"", vals[i], f.c_str(), g.c_str(), c_f[i].c_str(), c_g[i].c_str());
				}
				float pf = -1.0f, pg = -1.0f;
				const bool okf = basist::parse_decimal_float(c_f[i].data(), c_f[i].size(), pf), okg = basist::parse_decimal_float(c_g[i].data(), c_g[i].size(), pg);
				if ((!okf) || (!okg) || (memcmp(&pf, &c_atof_f[i], sizeof(float)) != 0) || (memcmp(&pg, &c_atof_g[i], sizeof(float)) != 0))
				{
					if (mismatches++ < 8)
						case_fail("parse_decimal_float(\"%s\" / \"%s\") = %.9g / %.9g, (float)atof() in the \"C\" locale: %.9g / %.9g", c_f[i].c_str(), c_g[i].c_str(), pf, pg, c_atof_f[i], c_atof_g[i]);
				}
			}
			if (mismatches)
				case_fail("%u mismatches in %u values", mismatches, (uint32_t)vals.size());
			vlog("locale/%s/format: %u values\n", pLoc, (uint32_t)vals.size());
			case_end();
		}
	}

	// An 8x8 LDR source upconverted to UASTC HDR 4x4 with this multiplier: the KTX2 and .basis LDRUpconversionMultiplier values (with their
	// NULs), and what the KTX2 file reads back as.
	static bool locale_encode_upconverted(float multiplier, std::string& ktx2_value, std::string& basis_value, float& ktx2_read, std::string& err)
	{
		basisu::job_pool jpool(2);
		basisu::basis_compressor_params params;
		params.set_format_mode_and_quality_effort(basis_tex_format::cUASTC_HDR_4x4, -1, 0);
		params.m_status_output = false;
		params.m_create_ktx2_file = true;
		params.m_ktx2_uastc_supercompression = basist::KTX2_SS_NONE;
		params.m_multithreading = true;
		params.m_pJob_pool = &jpool;
		params.m_ldr_hdr_upconversion_nit_multiplier = multiplier;
		// The encoder upconverts LDR sources only when it reads them from files: an 8x8 PNG in the temp directory, named with the process id
		// (parallel api_test runs must not share it), removed after the encode.
#ifdef _MSC_VER
		std::string png = ".";
		char* pTmp = nullptr;
		size_t tmp_len = 0;
		if ((_dupenv_s(&pTmp, &tmp_len, "TEMP") == 0) && pTmp)
		{
			if (pTmp[0])
				png = pTmp;
			free(pTmp);
		}
#else
		const char* pTmp = getenv("TMPDIR");
		std::string png = (pTmp && pTmp[0]) ? std::string(pTmp) : std::string("/tmp");
#endif
#ifdef _WIN32
		const int pid = _getpid();
#else
		const int pid = (int)getpid();
#endif
		png += basisu::string_format("/basisu_api_test_locale_ldr_%i.png", pid);
		if (!basisu::save_png(png, mips_test_image(8, 8, 0, false, false)))
		{
			err = "couldn't write " + png;
			return false;
		}
		params.m_read_source_images = true;
		params.m_source_filenames.push_back(png);
		basisu::basis_compressor comp;
		stdout_capture cap, cap_err(stderr);
		const bool init_ok = comp.init(params);
		const basisu::basis_compressor::error_code ec = init_ok ? comp.process() : basisu::basis_compressor::cECFailedInitializing;
		remove(png.c_str());	// our own temp file, no longer needed
		const std::string out = cap.finish() + cap_err.finish();
		if ((!init_ok) || (ec != basisu::basis_compressor::cECSuccess))
		{
			err = basisu::string_format("the encode failed (%s, error code %i): %s", init_ok ? "process()" : "init()", (int)ec, out.c_str());
			return false;
		}
		ktx2_value.clear();
		basis_value.clear();
		const bytes& k = comp.get_output_ktx2_file();
		ktx2_transcoder t;
		if (!t.init(k.data(), k.size_u32()))
		{
			err = "ktx2_transcoder::init() failed";
			return false;
		}
		ktx2_read = t.get_ldr_hdr_upconversion_nit_multiplier();
		const basisu::uint8_vec* pK = t.find_key("LDRUpconversionMultiplier");
		if (pK)
			ktx2_value.assign((const char*)pK->data(), pK->size());
		const bytes& b = comp.get_output_basis_file();
		basisu_transcoder bt;
		basist::key_value_vec kvs;
		if (!bt.get_key_values(b.data(), b.size_u32(), kvs))
		{
			err = "basisu_transcoder::get_key_values() failed";
			return false;
		}
		for (const basist::key_value& kv : kvs)
			if (!strcmp((const char*)kv.m_key.data(), "LDRUpconversionMultiplier"))
				basis_value.assign((const char*)kv.m_value.data(), kv.m_value.size());
		return true;
	}

	static std::string locale_printable(const std::string& s)
	{
		std::string r;
		for (char c : s)
			r += ((c >= 32) && (c < 127)) ? std::string(1, c) : basisu::string_format("\\x%02X", (uint32_t)(uint8_t)c);
		return r;
	}

	// ---- group simd: after the normal startup (main()'s basisu_encoder_init(), which calls basisu_transcoder_init(use_simd_if_available)),
	// the transcoder uses the SIMD path this build has: SSE 4.1 / WASM SIMD / NEON where compiled in and supported, else none; toggling off forces "none".
	bool popcount_internal_check(std::string& err_msg);	// at_transcoder.cpp

	void check_simd()
	{
		if (case_begin("simd/enabled"))
		{
			const uint32_t compiled = mip_internal_simd_kind();
#if defined(__EMSCRIPTEN__)
			const char* pSSE = "WASM SIMD";
#else
			const char* pSSE = "SSE 4.1";
#endif
			const bool avail = basist::basisu_transcoder_is_simd_available();
			const char* pWant = (!avail) ? "none" : ((compiled == 2) ? "NEON" : ((compiled == 1) ? pSSE : "none"));
			const char* pKind = basist::basisu_transcoder_get_simd_kind();
			if ((!pKind) || (strcmp(pKind, pWant) != 0))
				case_fail("basisu_transcoder_get_simd_kind() = \"%s\", expected \"%s\" (compiled SIMD kind %u, avail %d)", pKind ? pKind : "(null)", pWant, compiled, (int)avail);
			if (basist::basisu_transcoder_is_simd_enabled() != (strcmp(pWant, "none") != 0))
				case_fail("basisu_transcoder_is_simd_enabled() = %d, expected %d", basist::basisu_transcoder_is_simd_enabled(), strcmp(pWant, "none") != 0);

			// Verify disabling SIMD at runtime forces is_simd_enabled()==false and get_simd_kind()=="none" while is_simd_available() stays unchanged!
			{
				simd_restore_guard simd_guard(false);
				if (basist::basisu_transcoder_is_simd_enabled() || (strcmp(basist::basisu_transcoder_get_simd_kind(), "none") != 0))
					case_fail("with SIMD disabled: is_simd_enabled()=%d kind=\"%s\", expected 0 / \"none\"", (int)basist::basisu_transcoder_is_simd_enabled(), basist::basisu_transcoder_get_simd_kind());
				if (basist::basisu_transcoder_is_simd_available() != avail)
					case_fail("with SIMD disabled: is_simd_available() changed from %d to %d", (int)avail, (int)basist::basisu_transcoder_is_simd_available());
			}
			case_end();
		}

		// simd/no_fp_contraction: runtime IEEE-754 probe verifying FMA contraction (a * b + c fused into a single rounding)
		// is disabled across GCC, Clang, Apple Clang, MSVC, and clang-cl builds (only --golden-dump relaxes this).
		if (case_begin("simd/no_fp_contraction"))
		{
			float f32_res = 0.0f;
			double f64_res = 0.0;
			if (fma_contraction_detected(&f32_res, &f64_res))
			{
				if (g_opts.m_golden_dump.size())
					case_expected_diff("FP contraction (FMA fusion) is active (f32=%g, f64=%g)", f32_res, f64_res);
				else
					case_fail("FP contraction (FMA fusion) is active (f32=%g, f64=%g): build with -ffp-contract=off (GCC/Clang), /clang:-ffp-contract=off (clang-cl), or /fp:precise (MSVC)", f32_res, f64_res);
			}
			case_end();
		}

		// simd/fp_env: verify basisu::check_fp_environment() and basist::basisu_fp_semantics_check() pass cleanly
		// on normal IEEE-754 compliant builds (ok==true, fast_math==false, fma_contract==false, ftz_daz==false).
		if (case_begin("simd/fp_env"))
		{
			const basisu::fp_env_status st = basisu::check_fp_environment();
			const uint32_t tc_fp = basist::basisu_fp_semantics_check();
			if (st.m_fast_math || st.m_fast_math_macro || st.m_no_nans || st.m_reassociation || st.m_signed_zero_broken || st.m_reciprocal_approx)
				case_fail("check_fp_environment() detected fast-math (macro=%d no_nans=%d reassoc=%d sz=%d recip=%d)",
					(int)st.m_fast_math_macro, (int)st.m_no_nans, (int)st.m_reassociation, (int)st.m_signed_zero_broken, (int)st.m_reciprocal_approx);
			if (st.m_ftz_daz)
				case_fail("check_fp_environment() detected runtime FTZ/DAZ subnormal flushing");
			if (st.m_non_default_rounding)
				case_fail("check_fp_environment() detected non-default IEEE rounding mode under default FE_TONEAREST");
			if (st.m_fma_contract)
			{
				if (g_opts.m_golden_dump.size())
					case_expected_diff("check_fp_environment() detected FMA contraction");
				else
					case_fail("check_fp_environment() detected FMA contraction in encoder library");
			}
			if (!st.m_ok && !case_failed() && !g_opts.m_golden_dump.size())
				case_fail("check_fp_environment().m_ok is false despite all sub-flags clear");

			const uint32_t tc_non_fma = tc_fp & ~basist::cFPProblemFPContraction;
			if (tc_non_fma != 0u)
				case_fail("basisu_fp_semantics_check() detected fast-math/FTZ-DAZ/rounding hazards (mask=0x%X)", tc_non_fma);
			if ((tc_fp & basist::cFPProblemFPContraction) != 0u)
			{
				if (g_opts.m_golden_dump.size())
					case_expected_diff("basisu_fp_semantics_check() detected FMA contraction in transcoder");
				else
					case_fail("basisu_fp_semantics_check() detected FMA contraction in transcoder (mask=0x%X)", tc_fp);
			}

#if !defined(__EMSCRIPTEN__) && !defined(__wasi__) && defined(FE_TONEAREST) && (defined(FE_DOWNWARD) || defined(FE_UPWARD) || defined(FE_TOWARDZERO))
			// Verify non-default IEEE rounding modes (FE_DOWNWARD / FE_UPWARD / FE_TOWARDZERO) are cleanly detected
			// by both encoder and transcoder probes without cascading false fast-math/FMA flags, then restore FE_TONEAREST.
			if (!case_failed())
			{
				struct fenv_restore_guard
				{
					int m_prev;
					fenv_restore_guard() : m_prev(std::fegetround()) {}
					~fenv_restore_guard() { std::fesetround(m_prev >= 0 ? m_prev : FE_TONEAREST); }
				} guard;

				const struct { int m_mode; const char* m_name; } kNonDefaultModes[] =
				{
#ifdef FE_DOWNWARD
					{ FE_DOWNWARD, "FE_DOWNWARD" },
#endif
#ifdef FE_UPWARD
					{ FE_UPWARD, "FE_UPWARD" },
#endif
#ifdef FE_TOWARDZERO
					{ FE_TOWARDZERO, "FE_TOWARDZERO" },
#endif
				};
				uint32_t tested_modes = 0;
				for (const auto& rm : kNonDefaultModes)
				{
					if (std::fesetround(rm.m_mode) != 0)
						continue;
					tested_modes++;
					const basisu::fp_env_status rm_st = basisu::check_fp_environment();
					const uint32_t rm_tc = basist::basisu_fp_semantics_check();
					std::fesetround(FE_TONEAREST);

					if (!rm_st.m_non_default_rounding || rm_st.m_ok)
						case_fail("check_fp_environment() missed non-default rounding mode %s (m_ok=%d m_non_default_rounding=%d)",
							rm.m_name, (int)rm_st.m_ok, (int)rm_st.m_non_default_rounding);
					if (rm_st.m_reassociation || rm_st.m_signed_zero_broken || rm_st.m_reciprocal_approx || rm_st.m_fma_contract)
						case_fail("check_fp_environment() cascaded bogus fast-math/FMA flags under %s (reassoc=%d sz=%d recip=%d fma=%d)",
							rm.m_name, (int)rm_st.m_reassociation, (int)rm_st.m_signed_zero_broken, (int)rm_st.m_reciprocal_approx, (int)rm_st.m_fma_contract);
					if ((rm_tc & basist::cFPProblemRoundingMode) == 0u)
						case_fail("basisu_fp_semantics_check() missed cFPProblemRoundingMode under %s (mask=0x%X)", rm.m_name, rm_tc);
					const uint32_t rm_tc_bogus = rm_tc & (basist::cFPProblemReassociation | basist::cFPProblemSignedZero | basist::cFPProblemReciprocal | basist::cFPProblemFPContraction);
					if (rm_tc_bogus != 0u)
						case_fail("basisu_fp_semantics_check() cascaded bogus flags under %s (mask=0x%X)", rm.m_name, rm_tc);
				}
				if (tested_modes == 0u)
					case_fail("fesetround() failed for all non-default rounding modes");
			}
#endif
			case_end();
		}

		// simd/init_contract: pre-init contract when g_transcoder_initialized == false:
		// is_simd_available() still reports hardware capability, while is_simd_enabled()==false and get_simd_kind()=="none".
		if (case_begin("simd/init_contract"))
		{
			const bool avail = basist::basisu_transcoder_is_simd_available();
			const bool was_enabled = basist::basisu_transcoder_is_simd_enabled();
			const std::string was_kind = basist::basisu_transcoder_get_simd_kind() ? basist::basisu_transcoder_get_simd_kind() : "";

			{
				struct init_restore_guard
				{
					bool m_prev;
					init_restore_guard() : m_prev(hdrimage_internal_set_initialized(false)) { }
					~init_restore_guard() { hdrimage_internal_set_initialized(m_prev); }
				} guard;

				if (basist::basisu_transcoder_is_simd_available() != avail)
					case_fail("pre-init: basisu_transcoder_is_simd_available()=%d, expected %d", (int)basist::basisu_transcoder_is_simd_available(), (int)avail);
				if (basist::basisu_transcoder_is_simd_enabled())
					case_fail("pre-init: basisu_transcoder_is_simd_enabled() returned true, expected false");
				const char* pPreKind = basist::basisu_transcoder_get_simd_kind();
				if ((!pPreKind) || (strcmp(pPreKind, "none") != 0))
					case_fail("pre-init: basisu_transcoder_get_simd_kind()=\"%s\", expected \"none\"", pPreKind ? pPreKind : "(null)");
			}

			if ((basist::basisu_transcoder_is_simd_enabled() != was_enabled) ||
				(!basist::basisu_transcoder_get_simd_kind()) || (was_kind != basist::basisu_transcoder_get_simd_kind()))
				case_fail("post-restore: SIMD state did not restore cleanly");
			case_end();
		}

		// simd/bc1_exact: verify encode_bc1() with SIMD enabled is 100% bit-identical to SIMD disabled (scalar)
		// across all quality modes (plus UseSelectors) and diverse block classes (solid, pure black/white, smax<=2, smax<=24,
		// constant-R/G/B channels, high-spread PCA, ties, singular LS). On scalar builds, runs scalar invariants + guard checks and asserts 0 SIMD hooks.
		if (case_begin("simd/bc1_exact"))
		{
			const bool simd_ok = (mip_internal_simd_kind() != 0) && basist::basisu_transcoder_is_simd_available();
			simd_restore_guard simd_guard(false);
			if (simd_ok)
			{
				if (basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/bc1_exact: SIMD still enabled after transcoder_internal_set_simd(false)");
				transcoder_internal_set_simd(true);
				if (!basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/bc1_exact: SIMD not enabled after transcoder_internal_set_simd(true)");
			}
			uint32_t rng = 0x13579BDFu;
			auto next8 = [&rng]() -> uint8_t { rng = rng * 1664525u + 1013904223u; return (uint8_t)(rng >> 24); };
			const uint32_t num_blocks = g_opts.full() ? 2048u : 512u;
			static const uint32_t s_flags[5] = {
				0u,
				basist::cEncodeBC1HighQuality,
				basist::cEncodeBC1HigherQuality,
				basist::cEncodeBC1HighQuality | basist::cEncodeBC1HigherQuality,
				basist::cEncodeBC1UseSelectors
			};
			static const char* const s_flag_names[5] = { "0", "HQ", "HigherQ", "HQ|HigherQ", "UseSelectors" };
			uint64_t bc1_simd_off_calls = 0, bc1_usesel_simd_calls = 0;
			uint64_t bc1_simd_on_per_flag[4] = { 0, 0, 0, 0 };
			for (uint32_t b = 0; (b < num_blocks) && (!case_failed()); b++)
			{
				uint8_t px[64];
				const uint32_t cls = b & 7u;
				const uint8_t br = (b == 0) ? 0u : ((b == 1) ? 255u : next8());
				const uint8_t bg = (b == 0) ? 0u : ((b == 1) ? 255u : next8());
				const uint8_t bb = (b == 0) ? 0u : ((b == 1) ? 255u : next8());
				for (uint32_t i = 0; i < 16; i++)
				{
					uint8_t r = br, g = bg, bl = bb;
					if (b <= 1) { /* pure black / pure white solid */ }
					else if (cls == 1) { r = (uint8_t)(br + (next8() % 3) - (br >= 254 ? 2 : 0)); g = (uint8_t)(bg + (next8() % 3) - (bg >= 254 ? 2 : 0)); bl = (uint8_t)(bb + (next8() % 3) - (bb >= 254 ? 2 : 0)); }
					else if (cls == 2) { r = (uint8_t)((br & 0xE0) + (next8() % 23)); g = (uint8_t)((bg & 0xE0) + (next8() % 23)); bl = (uint8_t)((bb & 0xE0) + (next8() % 23)); }
					else if (cls == 3) { r = (uint8_t)(i * 17); g = (uint8_t)(255 - i * 17); bl = (uint8_t)((i & 3) * 85); }
					else if (cls == 4)
					{
						const uint8_t v = (i & 1) ? 255 : 0;
						const uint32_t const_ch = (b >> 3) % 3u; // exercise sr==0, sg==0, and sb==0
						r = (const_ch == 0) ? br : v;
						g = (const_ch == 1) ? bg : (uint8_t)(255 - v);
						bl = (const_ch == 2) ? bb : v;
					}
					else if (cls >= 5) { r = next8(); g = next8(); bl = next8(); }
					px[i * 4 + 0] = r; px[i * 4 + 1] = g; px[i * 4 + 2] = bl; px[i * 4 + 3] = next8();
				}
				for (uint32_t fi = 0; fi < 5u; fi++)
				{
					const uint32_t fl = s_flags[fi];
					uint8_t blk_scalar[8], blk_simd[8];
					// UseSelectors reads selectors from the upper 32 bits of dst; prefill deterministically.
					uint64_t seed_blk = ((uint64_t)b << 32) | 0x00112233u;
					memcpy(blk_scalar, &seed_blk, 8);
					memcpy(blk_simd, &seed_blk, 8);
					transcoder_internal_reset_bc1_simd_calls();
					transcoder_internal_set_simd(false);
					basist::encode_bc1(blk_scalar, px, fl);
					bc1_simd_off_calls += transcoder_internal_bc1_simd_calls();

					if (simd_ok)
					{
						transcoder_internal_reset_bc1_simd_calls();
						transcoder_internal_set_simd(true);
						basist::encode_bc1(blk_simd, px, fl);
						if ((fl & basist::cEncodeBC1UseSelectors) != 0)
							bc1_usesel_simd_calls += transcoder_internal_bc1_simd_calls();
						else
							bc1_simd_on_per_flag[fi] += transcoder_internal_bc1_simd_calls();

						if (memcmp(blk_scalar, blk_simd, 8) != 0)
						{
							case_fail("block %u (cls %u, flags %s): SIMD BC1 output differs from scalar", b, cls, s_flag_names[fi]);
							break;
						}
					}
					// Also verify unaligned pPixels (+1..+15, full mod-16 coverage) and unaligned pDst (+1..+7) match aligned across scalar (and SIMD ON when available).
					if (b < 16u)
					{
						const uint32_t src_ofs = 1u + (b % 15u);
						const uint32_t dst_ofs = 1u + ((b + fl) % 7u);
						std::vector<uint8_t> src_unaligned(src_ofs + 64u, 0xCC);
						memcpy(src_unaligned.data() + src_ofs, px, 64);

						uint8_t dst_sc[16], dst_si[16];
						memset(dst_sc, 0xA5, sizeof(dst_sc));
						memset(dst_si, 0xA5, sizeof(dst_si));
						memcpy(dst_sc + dst_ofs, &seed_blk, 8);
						memcpy(dst_si + dst_ofs, &seed_blk, 8);

						transcoder_internal_reset_bc1_simd_calls();
						transcoder_internal_set_simd(false);
						basist::encode_bc1(dst_sc + dst_ofs, src_unaligned.data() + src_ofs, fl);
						bc1_simd_off_calls += transcoder_internal_bc1_simd_calls();

						if (memcmp(dst_sc + dst_ofs, blk_scalar, 8) != 0)
						{
							case_fail("block %u (cls %u, flags %s): unaligned src+%u/dst+%u scalar BC1 differs from aligned", b, cls, s_flag_names[fi], src_ofs, dst_ofs);
							break;
						}
						if (simd_ok)
						{
							transcoder_internal_reset_bc1_simd_calls();
							transcoder_internal_set_simd(true);
							basist::encode_bc1(dst_si + dst_ofs, src_unaligned.data() + src_ofs, fl);
							if ((fl & basist::cEncodeBC1UseSelectors) != 0)
								bc1_usesel_simd_calls += transcoder_internal_bc1_simd_calls();
							else
								bc1_simd_on_per_flag[fi] += transcoder_internal_bc1_simd_calls();

							if (memcmp(dst_si + dst_ofs, blk_simd, 8) != 0)
							{
								case_fail("block %u (cls %u, flags %s): unaligned src+%u/dst+%u SIMD BC1 differs from aligned", b, cls, s_flag_names[fi], src_ofs, dst_ofs);
								break;
							}
						}
						bool guards_ok = true;
						for (uint32_t gi = 0; gi < 16u; gi++)
						{
							if ((gi < dst_ofs) || (gi >= dst_ofs + 8u))
								guards_ok = guards_ok && (dst_sc[gi] == 0xA5u) && (!simd_ok || (dst_si[gi] == 0xA5u));
						}
						if (!guards_ok)
						{
							case_fail("block %u (cls %u, flags %s): unaligned dst+%u overwrote guard bytes", b, cls, s_flag_names[fi], dst_ofs);
							break;
						}
					}
				}
			}
			if (!case_failed())
			{
				if (bc1_simd_off_calls != 0)
					case_fail("simd/bc1_exact: BC1 SIMD dispatch hook fired %llu times during SIMD OFF / scalar pass (expected 0)", (unsigned long long)bc1_simd_off_calls);
				if (simd_ok)
				{
					if (bc1_usesel_simd_calls != 0)
						case_fail("simd/bc1_exact: BC1 SIMD dispatch hook fired %llu times with cEncodeBC1UseSelectors (expected 0)", (unsigned long long)bc1_usesel_simd_calls);
					for (uint32_t fi = 0; fi < 4u; fi++)
					{
						vlog("  bc1_exact flags=%s simd_on_calls=%llu\n", s_flag_names[fi], (unsigned long long)bc1_simd_on_per_flag[fi]);
						if (bc1_simd_on_per_flag[fi] == 0)
							case_fail("simd/bc1_exact: BC1 SIMD dispatch hook never fired for flags=%s during SIMD ON pass (expected > 0)", s_flag_names[fi]);
					}
				}
			}
			case_end();
		}

		// simd/idct_parity: verify XUASTC LDR DCT weight-grid transcoding with SIMD enabled is bit-identical
		// to SIMD disabled (scalar) across native ASTC, RGBA32, and BC1 targets, and verify leaf IDCT hooks.
		if (case_begin("simd/idct_parity"))
		{
			const bool simd_ok = (mip_internal_simd_kind() != 0) && basist::basisu_transcoder_is_simd_available();
			const std::string dir = test_files_dir();
			if (dir.empty())
			{
				case_skip("test_files directory not found");
			}
			else
			{
				simd_restore_guard simd_guard(false);
				if (simd_ok)
				{
					if (basist::basisu_transcoder_is_simd_enabled())
						case_fail("simd/idct_parity: SIMD still enabled after transcoder_internal_set_simd(false)");
					transcoder_internal_set_simd(true);
					if (!basist::basisu_transcoder_is_simd_enabled())
						case_fail("simd/idct_parity: SIMD not enabled after transcoder_internal_set_simd(true)");
				}
				static const char* const s_files[] = { "lake_xuastc_zstd.ktx2", "lake_xuastc_arith.ktx2" };
				static const transcoder_texture_format s_fmts[] = {
					transcoder_texture_format::cTFASTC_LDR_5x4_RGBA,
					transcoder_texture_format::cTFRGBA32,
					transcoder_texture_format::cTFBC1_RGB
				};
				uint64_t idct_simd_off[basist::cIdctSimd_Count] = {};
				uint64_t idct_simd_on[basist::cIdctSimd_Count] = {};
				auto add_idct_calls = [](uint64_t dst[basist::cIdctSimd_Count])
				{
					for (uint32_t k = 0; k < (uint32_t)basist::cIdctSimd_Count; k++)
						dst[k] += transcoder_internal_idct_simd_calls((basist::idct_simd_kernel_id)k);
				};
				for (const char* pFile : s_files)
				{
					if (case_failed())
						break;
					bytes data;
					if (!basisu::read_file_to_vec((dir + "/" + pFile).c_str(), data) || data.empty())
					{
						case_fail("failed reading %s", pFile);
						break;
					}
					basist::ktx2_transcoder k;
					if (!k.init(data.data(), (uint32_t)data.size()) || !k.start_transcoding())
					{
						case_fail("%s: ktx2_transcoder init/start_transcoding failed", pFile);
						break;
					}
					basist::ktx2_image_level_info info;
					if (!k.get_image_level_info(info, 0, 0, 0))
					{
						case_fail("%s: get_image_level_info(0) failed", pFile);
						break;
					}
					for (transcoder_texture_format fmt : s_fmts)
					{
						const uint32_t units = out_units(fmt, info.m_orig_width, info.m_orig_height);
						const size_t nbytes = (size_t)units * basist::basis_get_bytes_per_block_or_pixel(fmt);
						bytes out_scalar(nbytes, 0xA5), out_simd(nbytes, 0x5A);
						transcoder_internal_reset_idct_simd_calls();
						transcoder_internal_set_simd(false);
						if (!k.transcode_image_level(0, 0, 0, out_scalar.data(), units, fmt))
						{
							case_fail("%s fmt %u: scalar transcode_image_level failed", pFile, (uint32_t)fmt);
							break;
						}
						add_idct_calls(idct_simd_off);

						if (simd_ok)
						{
							transcoder_internal_reset_idct_simd_calls();
							transcoder_internal_set_simd(true);
							if (!k.transcode_image_level(0, 0, 0, out_simd.data(), units, fmt))
							{
								case_fail("%s fmt %u: SIMD transcode_image_level failed", pFile, (uint32_t)fmt);
								break;
							}
							add_idct_calls(idct_simd_on);

							if (memcmp(out_scalar.data(), out_simd.data(), nbytes) != 0)
							{
								size_t diff_i = 0;
								while ((diff_i < nbytes) && (out_scalar[diff_i] == out_simd[diff_i]))
									diff_i++;
								case_fail("%s fmt %u: SIMD output differs from scalar at byte %zu (scalar 0x%02X vs SIMD 0x%02X)",
									pFile, (uint32_t)fmt, diff_i, (uint32_t)out_scalar[diff_i], (uint32_t)out_simd[diff_i]);
								break;
							}
						}
					}
				}
				if (!case_failed())
				{
					static const char* const s_idct_names[basist::cIdctSimd_Count] = {
						"Idct2D", "Idct2DWeightIndices", "LookupWeights", "FinalWeights"
					};
					for (uint32_t k = 0; k < (uint32_t)basist::cIdctSimd_Count; k++)
					{
						vlog("  idct_parity hook[%u] %s: off=%llu on=%llu\n", k, s_idct_names[k],
							(unsigned long long)idct_simd_off[k], (unsigned long long)idct_simd_on[k]);
						if (idct_simd_off[k] != 0)
							case_fail("simd/idct_parity: IDCT SIMD hook '%s' fired %llu times during SIMD OFF / scalar pass (expected 0)",
								s_idct_names[k], (unsigned long long)idct_simd_off[k]);
					}
					if (simd_ok && !case_failed())
					{
						if (idct_simd_on[basist::cIdctSimd_Idct2DWeightIndices] == 0)
							case_fail("simd/idct_parity: IDCT SIMD hook 'Idct2DWeightIndices' never fired during SIMD ON pass (expected > 0)");
						if (idct_simd_on[basist::cIdctSimd_LookupWeights] == 0)
							case_fail("simd/idct_parity: IDCT SIMD hook 'LookupWeights' never fired during SIMD ON pass (expected > 0)");
					}
				}
			}
			case_end();
		}

		// simd/idct_all_grids: directly sweep every valid (grid_w, grid_h) pair (2..12 x 2..12, grid_w * grid_h <= 64),
		// both single-plane and dual-plane (both planes with 0xA5 other-plane sentinel), clamping edges (<= 0, >= 64),
		// and sparse/dense random DCT coefficients across ISE ranges 0..11, comparing SIMD ON vs SIMD OFF across both
		// decode_block_weights_simd() and decode_block_weights() and asserting all 4 IDCT leaf hooks. Runs on scalar builds too.
		if (case_begin("simd/idct_all_grids"))
		{
#if !BASISD_SUPPORT_XUASTC
			case_skip("BASISD_SUPPORT_XUASTC disabled");
#else
			std::string err;
			const uint32_t iters = g_opts.full() ? 8u : 2u;
			if (!idct_internal_parity_check(iters, err))
				case_fail("%s", err.c_str());
#endif
			case_end();
		}

		// simd/xbc7_idct_parity: direct bit-exact parity for XUBC7 4x4 fixed16_16 IDCT (idct_4x4 and idct_4x4_to_weights)
		// comparing SIMD ON vs SIMD OFF (scalar) and dct2fx::inverse_check across boundary, impulse, sparse, and dense Q15.16 inputs,
		// non-4 strides, in-place aliasing, all weight bit depths 2/3/4, guard sentinels, and dispatch hooks,
		// plus end-to-end XUBC7 encode -> KTX2 transcode (BC7_RGBA & RGBA32) SIMD ON vs OFF byte parity and dispatch hooks.
		if (case_begin("simd/xbc7_idct_parity"))
		{
#if !BASISD_SUPPORT_XUASTC
			case_skip("BASISD_SUPPORT_XUASTC disabled");
#else
			std::string err;
			const uint32_t iters = g_opts.full() ? 8u : 2u;
			if (!xbc7_idct_internal_parity_check(iters, err))
				case_fail("%s", err.c_str());

			// End-to-end XUBC7 encode -> KTX2 transcode SIMD ON vs OFF byte-parity + dispatch-hook verification.
			if (!case_failed())
			{
				const uint32_t img_w = 64u, img_h = 48u;
				basisu::image src_img(img_w, img_h);
				uint32_t rng = 0x58424337u;
				auto next8 = [&rng]() -> uint8_t { rng = rng * 1664525u + 1013904223u; return (uint8_t)(rng >> 24); };
				for (uint32_t y = 0; y < img_h; y++)
				{
					for (uint32_t x = 0; x < img_w; x++)
					{
						const uint8_t r = (uint8_t)(((x * 4u) + (next8() & 31u)) & 255u);
						const uint8_t g = (uint8_t)(((y * 5u) + (next8() & 31u)) & 255u);
						const uint8_t b = (uint8_t)((((x ^ y) * 3u) + (next8() & 63u)) & 255u);
						const uint8_t a = (y < img_h / 2u) ? 255u : (uint8_t)(((x * 4u) + (next8() & 15u)) & 255u);
						src_img(x, y).set(r, g, b, a);
					}
				}

				basisu::job_pool jpool(1);
				basisu::basis_compressor_params params;
				params.set_format_mode_and_quality_effort(basist::basis_tex_format::cXUBC7, 65, 2);
				params.m_status_output = false;
				params.m_create_ktx2_file = true;
				params.m_ktx2_uastc_supercompression = basist::KTX2_SS_ZSTANDARD;
				params.m_multithreading = false;
				params.m_pJob_pool = &jpool;
				params.m_source_images.push_back(src_img);

				basisu::basis_compressor comp;
				if (!comp.init(params) || (comp.process() != basisu::basis_compressor::cECSuccess) || comp.get_output_ktx2_file().empty())
				{
					case_fail("E2E XUBC7 encode failed");
				}
				else
				{
					const basisu::uint8_vec& ktx2_data = comp.get_output_ktx2_file();
					basist::ktx2_transcoder k;
					basist::ktx2_image_level_info info;
					if (!k.init(ktx2_data.data(), (uint32_t)ktx2_data.size()) || !k.start_transcoding() || !k.get_image_level_info(info, 0, 0, 0))
					{
						case_fail("E2E XUBC7 ktx2_transcoder init/start_transcoding failed");
					}
					else
					{
						const bool simd_ok = (mip_internal_simd_kind() != 0) && basist::basisu_transcoder_is_simd_available();
						simd_restore_guard simd_guard(false);
						uint64_t e2e_off[basist::cXbc7IdctSimd_Count] = {};
						uint64_t e2e_on[basist::cXbc7IdctSimd_Count] = {};
						static const transcoder_texture_format s_e2e_fmts[] = {
							transcoder_texture_format::cTFBC7_RGBA,
							transcoder_texture_format::cTFRGBA32
						};
						for (transcoder_texture_format fmt : s_e2e_fmts)
						{
							const uint32_t units = out_units(fmt, info.m_orig_width, info.m_orig_height);
							const size_t nbytes = (size_t)units * basist::basis_get_bytes_per_block_or_pixel(fmt);
							bytes out_scalar(nbytes, 0xA5), out_simd(nbytes, 0x5A);

							transcoder_internal_reset_xbc7_idct_simd_calls();
							transcoder_internal_set_simd(false);
							if (!k.transcode_image_level(0, 0, 0, out_scalar.data(), units, fmt))
							{
								case_fail("E2E XUBC7 scalar transcode_image_level failed (fmt %u)", (uint32_t)fmt);
								break;
							}
							for (uint32_t hk = 0; hk < (uint32_t)basist::cXbc7IdctSimd_Count; hk++)
								e2e_off[hk] += transcoder_internal_xbc7_idct_simd_calls((basist::xbc7_idct_simd_kernel_id)hk);

							if (simd_ok)
							{
								transcoder_internal_reset_xbc7_idct_simd_calls();
								transcoder_internal_set_simd(true);
								if (!k.transcode_image_level(0, 0, 0, out_simd.data(), units, fmt))
								{
									case_fail("E2E XUBC7 SIMD transcode_image_level failed (fmt %u)", (uint32_t)fmt);
									break;
								}
								for (uint32_t hk = 0; hk < (uint32_t)basist::cXbc7IdctSimd_Count; hk++)
									e2e_on[hk] += transcoder_internal_xbc7_idct_simd_calls((basist::xbc7_idct_simd_kernel_id)hk);

								if (memcmp(out_scalar.data(), out_simd.data(), nbytes) != 0)
								{
									size_t diff_i = 0;
									while ((diff_i < nbytes) && (out_scalar[diff_i] == out_simd[diff_i]))
										diff_i++;
									case_fail("E2E XUBC7 fmt %u: SIMD output differs from scalar at byte %zu (scalar 0x%02X vs SIMD 0x%02X)",
										(uint32_t)fmt, diff_i, (uint32_t)out_scalar[diff_i], (uint32_t)out_simd[diff_i]);
									break;
								}
							}
						}
						if (!case_failed())
						{
							for (uint32_t hk = 0; hk < (uint32_t)basist::cXbc7IdctSimd_Count; hk++)
							{
								if (e2e_off[hk] != 0)
									case_fail("E2E XUBC7: XBC7 IDCT SIMD hook %u fired %llu times with SIMD OFF (expected 0)",
										hk, (unsigned long long)e2e_off[hk]);
							}
							if (simd_ok && !case_failed() && (e2e_on[basist::cXbc7IdctSimd_Idct4x4ToWeights] == 0))
								case_fail("E2E XUBC7: XBC7 IDCT SIMD hook 'Idct4x4ToWeights' never fired with SIMD ON (expected > 0)");
						}
					}
				}
			}
#endif
			case_end();
		}

		// simd/popcount: exhaustive 16-bit (+ upper-16-bit garbage), 32-bit, and 64-bit popcount validation
		// across SWAR, HW, and everyday helpers in both simulated pre-init (g_transcoder_has_popcnt=false) and active states.
		if (case_begin("simd/popcount"))
		{
			std::string err;
			if (!popcount_internal_check(err))
				case_fail("%s", err.c_str());
			case_end();
		}

		// Deterministic diverse 4x4 block generator for simd/bc7f_exact and simd/bc7f_astc_exact.
		auto make_bc7f_block = [](uint32_t b, bool has_alpha, uint32_t& rng, color_rgba px[16])
		{
			auto next8 = [&rng]() -> uint8_t { rng = rng * 1664525u + 1013904223u; return (uint8_t)(rng >> 24); };
			const uint32_t cls = b % 12u;
			const uint8_t br = (b == 0) ? 0u : ((b == 1) ? 255u : next8());
			const uint8_t bg = (b == 0) ? 0u : ((b == 1) ? 255u : next8());
			const uint8_t bb = (b == 0) ? 0u : ((b == 1) ? 255u : next8());
			const uint8_t ba = !has_alpha ? 255u : ((b == 0) ? 0u : ((b == 1) ? 255u : next8()));
			const uint8_t c2r = next8(), c2g = next8(), c2b = next8(), c2a = !has_alpha ? 255u : next8();
			for (uint32_t i = 0; i < 16u; i++)
			{
				uint8_t r = br, g = bg, bl = bb, a = ba;
				if (b <= 1u || cls == 0u) { /* solid */ }
				else if (cls == 1u)
				{
					r = (uint8_t)basisu::clamp<int>((int)br + (int)(next8() % 5u) - 2, 0, 255);
					g = (uint8_t)basisu::clamp<int>((int)bg + (int)(next8() % 5u) - 2, 0, 255);
					bl = (uint8_t)basisu::clamp<int>((int)bb + (int)(next8() % 5u) - 2, 0, 255);
					if (has_alpha) a = (uint8_t)basisu::clamp<int>((int)ba + (int)(next8() % 5u) - 2, 0, 255);
				}
				else if (cls == 2u)
				{
					const int t = (int)i;
					r = (uint8_t)((br * (15 - t) + c2r * t + 7) / 15);
					g = (uint8_t)((bg * (15 - t) + c2g * t + 7) / 15);
					bl = (uint8_t)((bb * (15 - t) + c2b * t + 7) / 15);
					if (has_alpha) a = (uint8_t)((ba * (15 - t) + c2a * t + 7) / 15);
				}
				else if (cls == 3u)
				{
					if ((((i & 3u) + (i >> 2u)) >= (b & 7u))) { r = c2r; g = c2g; bl = c2b; a = c2a; }
				}
				else if (cls == 4u)
				{
					const uint8_t v = (i & 1u) ? 255u : 0u;
					const uint32_t ch = (b / 12u) % 4u;
					r = (ch == 0u) ? br : v;
					g = (ch == 1u) ? bg : (uint8_t)(255u - v);
					bl = (ch == 2u) ? bb : v;
					if (has_alpha) a = (ch == 3u) ? ba : ((i & 2u) ? 255u : 0u);
				}
				else if (cls == 5u)
				{
					const int t = (int)(i & 3u), s = (int)(i >> 2u);
					r = (uint8_t)((br * (3 - t) + c2r * t) / 3);
					g = (uint8_t)((bg * (3 - t) + c2g * t) / 3);
					bl = (uint8_t)((bb * (3 - t) + c2b * t) / 3);
					if (has_alpha) a = (uint8_t)((ba * (3 - s) + c2a * s) / 3);
				}
				else if (cls == 6u)
				{
					r = next8(); g = next8(); bl = next8();
					if (has_alpha) a = (next8() & 1u) ? 255u : 0u;
				}
				else if (cls == 7u)
				{
					const uint8_t gv = (uint8_t)(i * 17u);
					r = gv; g = gv; bl = gv;
					if (has_alpha) a = (uint8_t)(255u - gv);
				}
				else if (cls == 8u)
				{
					r = next8(); g = next8(); bl = next8();
					if (has_alpha) a = (uint8_t)(253u + (next8() % 3u));
				}
				else if (cls == 9u)
				{
					const uint32_t cl = i % 3u;
					if (cl == 1u) { r = c2r; g = c2g; bl = c2b; a = c2a; }
					else if (cl == 2u) { r = (uint8_t)(br ^ 0xFFu); g = (uint8_t)(bg ^ 0x55u); bl = (uint8_t)(bb ^ 0xAAu); if (has_alpha) a = (uint8_t)(ba ^ 0xFFu); }
				}
				else if (cls == 10u)
				{
					const uint32_t q = (i >> 2u) * 4u;
					r = (uint8_t)((br + q * 13u) & 255u);
					g = (uint8_t)((bg + q * 29u) & 255u);
					bl = (uint8_t)((bb + q * 47u) & 255u);
					if (has_alpha) a = (uint8_t)((ba + q * 61u) & 255u);
				}
				else
				{
					r = next8(); g = next8(); bl = next8();
					if (has_alpha) a = next8();
				}
				px[i].set(r, g, bl, has_alpha ? a : 255u);
			}
		};

		static const char* const s_bc7f_simd_kernel_names[] = {
			"stats_and_icov_rgb",
			"stats_and_icov_rgb_a",
			"stats_and_icov_rgba",
			"project_minmax",
			"eval_weights_16_rgba",
			"eval_weights_16_1d",
			"compute_ls_endpoints_1D_16",
			"compute_ls_endpoints_3D_16",
			"compute_ls_endpoints_4D_16"
		};
		static_assert(BASISU_ARRAY_SIZE(s_bc7f_simd_kernel_names) == (size_t)bc7f::cBC7FSimdKernelCount,
			"s_bc7f_simd_kernel_names must stay in sync with bc7f::bc7f_simd_kernel_id");

		auto add_bc7f_kernel_calls = [](uint64_t dst[bc7f::cBC7FSimdKernelCount])
		{
			for (uint32_t k = 0; k < (uint32_t)bc7f::cBC7FSimdKernelCount; k++)
				dst[k] += transcoder_internal_bc7f_simd_calls((bc7f::bc7f_simd_kernel_id)k);
		};

		// Decoded 4x4 RGBA block closeness helper (used only on AT_FP_X87 builds where 80-bit x87 scalar math
		// legitimately rounds differently from float32 SSE).
		auto measure_4x4_rgba_diff = [](const color_rgba src[16], const color_rgba dec_sc[16], const color_rgba dec_si[16],
			double& out_diff_rmse, uint32_t& out_max_ch_diff, double& out_src_rmse_sc, double& out_src_rmse_si, double& out_src_rmse_delta)
		{
			uint64_t diff_sse = 0, src_sse_sc = 0, src_sse_si = 0;
			uint32_t max_ch = 0;
			for (uint32_t i = 0; i < 16u; i++)
			{
				for (uint32_t c = 0; c < 4u; c++)
				{
					const int d = (int)dec_sc[i][c] - (int)dec_si[i][c];
					const uint32_t ad = (uint32_t)((d < 0) ? -d : d);
					if (ad > max_ch) max_ch = ad;
					diff_sse += (uint64_t)(d * d);

					const int e_sc = (int)dec_sc[i][c] - (int)src[i][c];
					const int e_si = (int)dec_si[i][c] - (int)src[i][c];
					src_sse_sc += (uint64_t)(e_sc * e_sc);
					src_sse_si += (uint64_t)(e_si * e_si);
				}
			}
			out_diff_rmse = sqrt((double)diff_sse / 64.0);
			out_max_ch_diff = max_ch;
			out_src_rmse_sc = sqrt((double)src_sse_sc / 64.0);
			out_src_rmse_si = sqrt((double)src_sse_si / 64.0);
			out_src_rmse_delta = fabs(out_src_rmse_sc - out_src_rmse_si);
		};
		auto x87_block_close = [](double diff_rmse, double src_rmse_sc, double src_rmse_si, double src_rmse_delta) -> bool
		{
			// Both encodings must have nearly identical fidelity to the source block (<= 2.0 RMSE delta out of 255),
			// and decoded pixel-to-pixel RMSE must stay tightly bounded (<= 4.0 on low-error blocks, <= 24.0 hard cap
			// when near-tied partitions flip on high-entropy random blocks).
			const double max_diff_rmse = basisu::minimum(24.0, basisu::maximum(4.0, 0.75 * (src_rmse_sc + src_rmse_si)));
			return (src_rmse_delta <= 2.0) && (diff_rmse <= max_diff_rmse);
		};

		const char* const pFPVariant = fp_variant();
		const bool is_x87_fp = (pFPVariant != nullptr) && (strcmp(pFPVariant, "x87") == 0);
		const bool allow_fp_variant = (pFPVariant != nullptr);

		// simd/bc7f_exact: verify bc7f BC7 encoding with SIMD (SSE 4.1, WASM SIMD, or ARM64 NEON) enabled is
		// 100% bit-identical to scalar across RGB and RGBA, all presets, all 12 diverse block classes, and unaligned pointers.
		// On non-reference FP-variant builds (32-bit x87 or FMA-contracting builds such as standalone builds omitting -ffp-contract=off),
		// cross-backend scalar vs float32-SIMD byte diffs relax to case_expected_diff() only if both blocks decode validly and
		// remain tightly bounded in RGBA error; all other checks remain strict.
		if (case_begin("simd/bc7f_exact"))
		{
			const bool simd_ok = (mip_internal_simd_kind() != 0) && basist::basisu_transcoder_is_simd_available();
			simd_restore_guard simd_guard(false);
			if (simd_ok)
			{
				if (basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/bc7f_exact: SIMD still enabled after transcoder_internal_set_simd(false)");
				transcoder_internal_set_simd(true);
				if (!basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/bc7f_exact: SIMD not enabled after transcoder_internal_set_simd(true)");
			}
			uint32_t rng = 0x2468ACE1u;
			const uint32_t num_blocks = g_opts.full() ? 1024u : 256u;
			static const uint32_t s_bc7_flags[] = {
				bc7f::cPackBC7FlagDefault,
				bc7f::cPackBC7FlagDefaultPartiallyAnalytical,
				bc7f::cPackBC7FlagDefaultNonAnalytical,
				bc7f::cPackBC7FlagDefaultFast,
				bc7f::cPackBC7FlagDefaultFaster,
				bc7f::cPackBC7FlagDefaultFastest,
				bc7f::cPackBC7FlagDefault | bc7f::cPackBC7FlagASTCCompatible,
				bc7f::cPackBC7FlagDefault | bc7f::cPackBC7FlagExactOpaqueAlpha
			};

			uint64_t bc7f_simd_off_calls[bc7f::cBC7FSimdKernelCount] = {};
			uint64_t bc7f_simd_on_calls[bc7f::cBC7FSimdKernelCount] = {};
			uint32_t x87_diff_blocks = 0, x87_max_ch_diff = 0;
			double x87_max_diff_rmse = 0.0, x87_max_src_rmse_delta = 0.0;
			uint32_t x87_first_b = 0, x87_first_fl = 0;
			bool x87_first_alpha = false;

			for (uint32_t kind = 0; (kind < 2u) && (!case_failed()); kind++)
			{
				const bool has_alpha = (kind == 1u);
				for (uint32_t b = 0; (b < num_blocks) && (!case_failed()); b++)
				{
					color_rgba px[16];
					make_bc7f_block(b, has_alpha, rng, px);

					for (uint32_t fi = 0; fi < BASISU_ARRAY_SIZE(s_bc7_flags); fi++)
					{
						const uint32_t fl = s_bc7_flags[fi];
						if ((fl == bc7f::cPackBC7FlagDefaultNonAnalytical) && (b >= (g_opts.full() ? 64u : 32u)))
							continue;
						uint8_t blk_sc[16], blk_si[16];
						transcoder_internal_reset_bc7f_simd_calls();
						transcoder_internal_set_simd(false);
						const uint32_t sse_sc = has_alpha ? bc7f::fast_pack_bc7_auto_rgba(blk_sc, px, fl) : bc7f::fast_pack_bc7_auto_rgb(blk_sc, px, fl);
						add_bc7f_kernel_calls(bc7f_simd_off_calls);

						uint32_t sse_si = sse_sc;
						if (simd_ok)
						{
							transcoder_internal_reset_bc7f_simd_calls();
							transcoder_internal_set_simd(true);
							sse_si = has_alpha ? bc7f::fast_pack_bc7_auto_rgba(blk_si, px, fl) : bc7f::fast_pack_bc7_auto_rgb(blk_si, px, fl);
							add_bc7f_kernel_calls(bc7f_simd_on_calls);

							const bool differs = (memcmp(blk_sc, blk_si, 16) != 0) || (sse_sc != sse_si);
							if (!allow_fp_variant)
							{
								if (differs)
								{
									case_fail("BC7 %s block %u (cls %u, flags 0x%X): SIMD output differs from scalar (sse sc=%u si=%u)",
										has_alpha ? "RGBA" : "RGB", b, b % 12u, fl, sse_sc, sse_si);
									break;
								}
							}
							else
							{
								color_rgba dec_sc[16], dec_si[16];
								if (!bc7u::unpack_bc7(blk_sc, dec_sc) || !bc7u::unpack_bc7(blk_si, dec_si))
								{
									case_fail("BC7 %s block %u (cls %u, flags 0x%X): unpack_bc7 failed on %s build",
										has_alpha ? "RGBA" : "RGB", b, b % 12u, fl, pFPVariant);
									break;
								}
								if (differs)
								{
									if (memcmp(blk_sc, blk_si, 16) == 0)
									{
										case_fail("BC7 %s block %u (cls %u, flags 0x%X): identical BC7 bytes returned different SSE on %s build (sc=%u si=%u)",
											has_alpha ? "RGBA" : "RGB", b, b % 12u, fl, pFPVariant, sse_sc, sse_si);
										break;
									}
									double diff_rmse = 0.0, src_rmse_sc = 0.0, src_rmse_si = 0.0, src_rmse_delta = 0.0;
									uint32_t max_ch = 0;
									measure_4x4_rgba_diff(px, dec_sc, dec_si, diff_rmse, max_ch, src_rmse_sc, src_rmse_si, src_rmse_delta);
									if (!x87_block_close(diff_rmse, src_rmse_sc, src_rmse_si, src_rmse_delta))
									{
										case_fail("BC7 %s block %u (cls %u, flags 0x%X): %s scalar vs SIMD decoded pixels diverged (diff_rmse=%.2f max_ch=%u src_rmse sc=%.2f si=%.2f delta=%.2f sse sc=%u si=%u)",
											has_alpha ? "RGBA" : "RGB", b, b % 12u, fl, pFPVariant, diff_rmse, max_ch, src_rmse_sc, src_rmse_si, src_rmse_delta, sse_sc, sse_si);
										break;
									}
									if (x87_diff_blocks == 0u)
									{
										x87_first_b = b;
										x87_first_fl = fl;
										x87_first_alpha = has_alpha;
									}
									x87_diff_blocks++;
									if (diff_rmse > x87_max_diff_rmse) x87_max_diff_rmse = diff_rmse;
									if (max_ch > x87_max_ch_diff) x87_max_ch_diff = max_ch;
									if (src_rmse_delta > x87_max_src_rmse_delta) x87_max_src_rmse_delta = src_rmse_delta;
								}
							}
						}
						else
						{
							color_rgba dec_sc[16];
							if (!bc7u::unpack_bc7(blk_sc, dec_sc))
							{
								case_fail("BC7 %s block %u (cls %u, flags 0x%X): scalar unpack_bc7 failed",
									has_alpha ? "RGBA" : "RGB", b, b % 12u, fl);
								break;
							}
						}

						if ((b < 16u) && (fi <= 1u))
						{
							const uint32_t src_ofs = 1u + (b % 3u);
							const uint32_t dst_ofs = 1u + ((b + kind) % 7u);
							std::vector<uint8_t> src_unaligned(src_ofs + 64u, 0xCC);
							memcpy(src_unaligned.data() + src_ofs, px, 64);

							uint8_t dst_sc[16 + 8], dst_si[16 + 8];
							memset(dst_sc, 0xA5, sizeof(dst_sc));
							memset(dst_si, 0xA5, sizeof(dst_si));

							transcoder_internal_reset_bc7f_simd_calls();
							transcoder_internal_set_simd(false);
							const uint32_t u_sse_sc = has_alpha
								? bc7f::fast_pack_bc7_auto_rgba(dst_sc + dst_ofs, reinterpret_cast<const color_rgba*>(src_unaligned.data() + src_ofs), fl)
								: bc7f::fast_pack_bc7_auto_rgb(dst_sc + dst_ofs, reinterpret_cast<const color_rgba*>(src_unaligned.data() + src_ofs), fl);
							add_bc7f_kernel_calls(bc7f_simd_off_calls);

							uint32_t u_sse_si = u_sse_sc;
							if (simd_ok)
							{
								transcoder_internal_reset_bc7f_simd_calls();
								transcoder_internal_set_simd(true);
								u_sse_si = has_alpha
									? bc7f::fast_pack_bc7_auto_rgba(dst_si + dst_ofs, reinterpret_cast<const color_rgba*>(src_unaligned.data() + src_ofs), fl)
									: bc7f::fast_pack_bc7_auto_rgb(dst_si + dst_ofs, reinterpret_cast<const color_rgba*>(src_unaligned.data() + src_ofs), fl);
								add_bc7f_kernel_calls(bc7f_simd_on_calls);
							}

							bool guards_ok = true;
							for (uint32_t gi = 0; gi < sizeof(dst_sc); gi++)
							{
								if ((gi < dst_ofs) || (gi >= dst_ofs + 16u))
									guards_ok = guards_ok && (dst_sc[gi] == 0xA5u) && (!simd_ok || (dst_si[gi] == 0xA5u));
							}
							if (!guards_ok || (u_sse_sc != sse_sc) || (memcmp(dst_sc + dst_ofs, blk_sc, 16) != 0) ||
								(simd_ok && ((u_sse_si != sse_si) || (memcmp(dst_si + dst_ofs, blk_si, 16) != 0) ||
									(!allow_fp_variant && (memcmp(dst_sc, dst_si, sizeof(dst_sc)) != 0)))))
							{
								case_fail("BC7 %s block %u (flags 0x%X): unaligned src+%u/dst+%u mismatch or clobbered guard bytes (guards=%d sse sc=%u si=%u ref_sc=%u ref_si=%u)",
									has_alpha ? "RGBA" : "RGB", b, fl, src_ofs, dst_ofs, (int)guards_ok, u_sse_sc, u_sse_si, sse_sc, sse_si);
								break;
							}
						}
					}
				}
			}
			if (!case_failed())
			{
				for (uint32_t k = 0; k < (uint32_t)bc7f::cBC7FSimdKernelCount; k++)
				{
					vlog("  bc7f_exact kernel[%u] %s: off=%llu on=%llu\n", k, s_bc7f_simd_kernel_names[k],
						(unsigned long long)bc7f_simd_off_calls[k], (unsigned long long)bc7f_simd_on_calls[k]);
					if (bc7f_simd_off_calls[k] != 0)
						case_fail("simd/bc7f_exact: BC7F SIMD kernel '%s' fired %llu times during SIMD OFF / scalar pass (expected 0)",
							s_bc7f_simd_kernel_names[k], (unsigned long long)bc7f_simd_off_calls[k]);
					if (simd_ok && (bc7f_simd_on_calls[k] == 0))
						case_fail("simd/bc7f_exact: BC7F SIMD kernel '%s' never fired during SIMD ON pass (expected > 0)",
							s_bc7f_simd_kernel_names[k]);
				}
				if (!case_failed() && simd_ok && allow_fp_variant && (x87_diff_blocks > 0u))
				{
					case_expected_diff("%u BC7 block(s) differed between %s scalar and float32 SIMD (first: %s block %u flags 0x%X; max diff_rmse=%.2f max_ch=%u max src_rmse_delta=%.2f)",
						x87_diff_blocks, pFPVariant, x87_first_alpha ? "RGBA" : "RGB", x87_first_b, x87_first_fl,
						x87_max_diff_rmse, x87_max_ch_diff, x87_max_src_rmse_delta);
				}
			}
			case_end();
		}

		// simd/bc7f_astc_exact: verify end-to-end bc7f::fast_pack_astc() -> physical ASTC_LDR_4x4 block with SIMD enabled
		// is 100% bit-identical to scalar and produces valid XUASTC-compatible ASTC 4x4 blocks across RGB and RGBA presets.
		// On scalar builds, validates scalar XUASTC/ASTC4x4 packing + decode and asserts all 9 BC7F SIMD hooks == 0.
		if (case_begin("simd/bc7f_astc_exact"))
		{
			const bool simd_ok = (mip_internal_simd_kind() != 0) && basist::basisu_transcoder_is_simd_available();
			simd_restore_guard simd_guard(false);
			if (simd_ok)
			{
				if (basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/bc7f_astc_exact: SIMD still enabled after transcoder_internal_set_simd(false)");
				transcoder_internal_set_simd(true);
				if (!basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/bc7f_astc_exact: SIMD not enabled after transcoder_internal_set_simd(true)");
			}
			uint32_t rng = 0x13572468u;
			const uint32_t num_blocks = g_opts.full() ? 512u : 128u;
			static const uint32_t s_astc_flags[] = {
				bc7f::cPackBC7FlagDefault,
				bc7f::cPackBC7FlagDefaultPartiallyAnalytical,
				bc7f::cPackBC7FlagDefaultFast
			};

			uint64_t bc7f_simd_off_calls[bc7f::cBC7FSimdKernelCount] = {};
			uint64_t bc7f_simd_on_calls[bc7f::cBC7FSimdKernelCount] = {};
			uint32_t x87_diff_blocks = 0, x87_max_ch_diff = 0;
			double x87_max_diff_rmse = 0.0, x87_max_src_rmse_delta = 0.0;
			uint32_t x87_first_b = 0, x87_first_fl = 0;
			bool x87_first_alpha = false;

			for (uint32_t kind = 0; (kind < 2u) && (!case_failed()); kind++)
			{
				const bool has_alpha = (kind == 1u);
				for (uint32_t b = 0; (b < num_blocks) && (!case_failed()); b++)
				{
					color_rgba px[16];
					make_bc7f_block(b, has_alpha, rng, px);

					for (uint32_t fi = 0; fi < BASISU_ARRAY_SIZE(s_astc_flags); fi++)
					{
						const uint32_t fl = s_astc_flags[fi];
						astc_helpers::log_astc_block log_sc, log_si;
						astc_helpers::astc_block phys_sc, phys_si;

						transcoder_internal_reset_bc7f_simd_calls();
						transcoder_internal_set_simd(false);
						const bool ok_sc = bc7f::fast_pack_astc(log_sc, px, fl) && astc_helpers::pack_astc_block(phys_sc, log_sc);
						add_bc7f_kernel_calls(bc7f_simd_off_calls);

						if (!ok_sc)
						{
							case_fail("ASTC4x4 %s block %u (flags 0x%X): scalar fast_pack_astc/pack_astc_block failed",
								has_alpha ? "RGBA" : "RGB", b, fl);
							break;
						}
						if (!astc_helpers::is_block_xuastc_ldr(log_sc))
						{
							case_fail("ASTC4x4 %s block %u (flags 0x%X): scalar output is not valid XUASTC LDR",
								has_alpha ? "RGBA" : "RGB", b, fl);
							break;
						}

						if (!simd_ok)
						{
							astc_helpers::log_astc_block unp_sc;
							color_rgba dec_sc[16];
							if (!astc_helpers::unpack_block(phys_sc.m_vals, unp_sc, 4, 4) ||
								!astc_helpers::decode_block(unp_sc, dec_sc, 4, 4, astc_helpers::cDecodeModeLDR8))
							{
								case_fail("ASTC4x4 %s block %u (flags 0x%X): scalar ASTC unpack/decode failed",
									has_alpha ? "RGBA" : "RGB", b, fl);
								break;
							}
							continue;
						}

						transcoder_internal_reset_bc7f_simd_calls();
						transcoder_internal_set_simd(true);
						const bool ok_si = bc7f::fast_pack_astc(log_si, px, fl) && astc_helpers::pack_astc_block(phys_si, log_si);
						add_bc7f_kernel_calls(bc7f_simd_on_calls);

						if (!ok_si)
						{
							case_fail("ASTC4x4 %s block %u (flags 0x%X): SIMD fast_pack_astc/pack_astc_block failed",
								has_alpha ? "RGBA" : "RGB", b, fl);
							break;
						}
						if (!astc_helpers::is_block_xuastc_ldr(log_si))
						{
							case_fail("ASTC4x4 %s block %u (flags 0x%X): SIMD output is not valid XUASTC LDR",
								has_alpha ? "RGBA" : "RGB", b, fl);
							break;
						}
						const bool differs = (memcmp(phys_sc.m_vals, phys_si.m_vals, 16) != 0);
						if (!allow_fp_variant)
						{
							if (differs)
							{
								case_fail("ASTC4x4 %s block %u (cls %u, flags 0x%X): SIMD physical ASTC block differs from scalar",
									has_alpha ? "RGBA" : "RGB", b, b % 12u, fl);
								break;
							}
						}
						else
						{
							astc_helpers::log_astc_block unp_sc, unp_si;
							color_rgba dec_sc[16], dec_si[16];
							if (!astc_helpers::unpack_block(phys_sc.m_vals, unp_sc, 4, 4) ||
								!astc_helpers::decode_block(unp_sc, dec_sc, 4, 4, astc_helpers::cDecodeModeLDR8) ||
								!astc_helpers::unpack_block(phys_si.m_vals, unp_si, 4, 4) ||
								!astc_helpers::decode_block(unp_si, dec_si, 4, 4, astc_helpers::cDecodeModeLDR8))
							{
								case_fail("ASTC4x4 %s block %u (cls %u, flags 0x%X): ASTC unpack/decode failed on %s build",
									has_alpha ? "RGBA" : "RGB", b, b % 12u, fl, pFPVariant);
								break;
							}
							if (differs)
							{
								double diff_rmse = 0.0, src_rmse_sc = 0.0, src_rmse_si = 0.0, src_rmse_delta = 0.0;
								uint32_t max_ch = 0;
								measure_4x4_rgba_diff(px, dec_sc, dec_si, diff_rmse, max_ch, src_rmse_sc, src_rmse_si, src_rmse_delta);
								if (!x87_block_close(diff_rmse, src_rmse_sc, src_rmse_si, src_rmse_delta))
								{
									case_fail("ASTC4x4 %s block %u (cls %u, flags 0x%X): %s scalar vs SIMD decoded pixels diverged (diff_rmse=%.2f max_ch=%u src_rmse sc=%.2f si=%.2f delta=%.2f)",
										has_alpha ? "RGBA" : "RGB", b, b % 12u, fl, pFPVariant, diff_rmse, max_ch, src_rmse_sc, src_rmse_si, src_rmse_delta);
									break;
								}
								if (x87_diff_blocks == 0u)
								{
									x87_first_b = b;
									x87_first_fl = fl;
									x87_first_alpha = has_alpha;
								}
								x87_diff_blocks++;
								if (diff_rmse > x87_max_diff_rmse) x87_max_diff_rmse = diff_rmse;
								if (max_ch > x87_max_ch_diff) x87_max_ch_diff = max_ch;
								if (src_rmse_delta > x87_max_src_rmse_delta) x87_max_src_rmse_delta = src_rmse_delta;
							}
						}
					}
				}
			}
			if (!case_failed())
			{
				for (uint32_t k = 0; k < (uint32_t)bc7f::cBC7FSimdKernelCount; k++)
				{
					vlog("  bc7f_astc_exact kernel[%u] %s: off=%llu on=%llu\n", k, s_bc7f_simd_kernel_names[k],
						(unsigned long long)bc7f_simd_off_calls[k], (unsigned long long)bc7f_simd_on_calls[k]);
					if (bc7f_simd_off_calls[k] != 0)
						case_fail("simd/bc7f_astc_exact: BC7F SIMD kernel '%s' fired %llu times during SIMD OFF / scalar pass (expected 0)",
							s_bc7f_simd_kernel_names[k], (unsigned long long)bc7f_simd_off_calls[k]);
					if (simd_ok && (bc7f_simd_on_calls[k] == 0))
						case_fail("simd/bc7f_astc_exact: BC7F SIMD kernel '%s' never fired during SIMD ON pass (expected > 0)",
							s_bc7f_simd_kernel_names[k]);
				}
				if (!case_failed() && simd_ok && allow_fp_variant && (x87_diff_blocks > 0u))
				{
					case_expected_diff("%u ASTC4x4 block(s) differed between %s scalar and float32 SIMD (first: %s block %u flags 0x%X; max diff_rmse=%.2f max_ch=%u max src_rmse_delta=%.2f)",
						x87_diff_blocks, pFPVariant, x87_first_alpha ? "RGBA" : "RGB", x87_first_b, x87_first_fl,
						x87_max_diff_rmse, x87_max_ch_diff, x87_max_src_rmse_delta);
				}
			}
			case_end();
		}

		// simd/bc7_astc_exact: verify BC7 / BC7F -> ASTC LDR 4x4 transcoding (physical bc7_block, logical bc7u::log_bc7_block,
		// and both logical + physical ASTC outputs) is 100% bit-identical across SIMD ON vs OFF and matches astc_helpers::pack_astc_block(),
		// covering Mode 6 opaque (4x4, 3x4, 4x3, tie-breaks, solid/near-solid, extremal weights/endpoints), Mode 6 RGBA,
		// all Modes 0..7 + unmappable fallbacks + Mode 4/5 solid + invalid blocks, tight ASan buffers, unaligned offsets, and leaf hooks.
		// Runs full invariant + scalar checks and asserts all hooks == 0 on scalar builds (never skips).
		if (case_begin("simd/bc7_astc_exact"))
		{
			const bool simd_ok = (mip_internal_simd_kind() != 0) && basist::basisu_transcoder_is_simd_available();
			simd_restore_guard simd_guard(false);
			if (simd_ok)
			{
				if (basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/bc7_astc_exact: SIMD still enabled after transcoder_internal_set_simd(false)");
				transcoder_internal_set_simd(true);
				if (!basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/bc7_astc_exact: SIMD not enabled after transcoder_internal_set_simd(true)");
			}

			uint64_t rng = 0x5A3C9617D1B54A32ull;
			auto next64 = [&]() -> uint64_t {
				rng ^= rng << 13;
				rng ^= rng >> 7;
				rng ^= rng << 17;
				return rng;
			};

			uint64_t bc7_astc_off_calls[bc7f::cBC7ASTCSimd_Count] = {};
			uint64_t bc7_astc_on_calls[bc7f::cBC7ASTCSimd_Count] = {};
			uint64_t astc_pack_off_calls = 0;
			uint64_t astc_pack_on_calls = 0;
			uint32_t x87_diff_blocks = 0;
			const char* x87_first_tag = "";
			double x87_max_diff_rmse = 0.0;
			double x87_max_src_rmse_delta = 0.0;

			auto bc7_is_pure_int_mode = [](const basist::bc7_block& blk) -> bool {
				const uint8_t b0 = reinterpret_cast<const uint8_t*>(&blk)[0];
				if (!b0) return true;
				uint32_t mode = 0;
				while ((mode < 8u) && (((b0 >> mode) & 1u) == 0u))
					mode++;
				return (mode == 4u) || (mode == 5u) || (mode == 6u);
			};

			auto check_x87_astc_diff = [&](const char* tag, uint32_t idx, const basist::bc7_block& blk,
				const uint8_t phys_sc[16], const uint8_t phys_si[16]) -> bool {
				astc_helpers::log_astc_block unp_sc, unp_si;
				color_rgba src_px[16], dec_sc[16], dec_si[16];
				if (!bc7u::unpack_bc7(&blk, src_px) ||
					!astc_helpers::unpack_block(phys_sc, unp_sc, 4, 4) ||
					!astc_helpers::decode_block(unp_sc, dec_sc, 4, 4, astc_helpers::cDecodeModeLDR8) ||
					!astc_helpers::unpack_block(phys_si, unp_si, 4, 4) ||
					!astc_helpers::decode_block(unp_si, dec_si, 4, 4, astc_helpers::cDecodeModeLDR8))
				{
					case_fail("simd/bc7_astc_exact[%s #%u]: x87 ASTC unpack/decode failed", tag, idx);
					return false;
				}
				double diff_rmse = 0.0, src_rmse_sc = 0.0, src_rmse_si = 0.0, src_rmse_delta = 0.0;
				uint32_t max_ch = 0;
				measure_4x4_rgba_diff(src_px, dec_sc, dec_si, diff_rmse, max_ch, src_rmse_sc, src_rmse_si, src_rmse_delta);
				if (!x87_block_close(diff_rmse, src_rmse_sc, src_rmse_si, src_rmse_delta))
				{
					case_fail("simd/bc7_astc_exact[%s #%u]: x87 scalar vs SSE decoded pixels diverged (diff_rmse=%.2f max_ch=%u src_rmse sc=%.2f si=%.2f delta=%.2f)",
						tag, idx, diff_rmse, max_ch, src_rmse_sc, src_rmse_si, src_rmse_delta);
					return false;
				}
				if (x87_diff_blocks == 0u) x87_first_tag = tag;
				x87_diff_blocks++;
				if (diff_rmse > x87_max_diff_rmse) x87_max_diff_rmse = diff_rmse;
				if (src_rmse_delta > x87_max_src_rmse_delta) x87_max_src_rmse_delta = src_rmse_delta;
				return true;
			};

			auto add_hooks = [&](bool simd_on) {
				for (uint32_t k = 0; k < (uint32_t)bc7f::cBC7ASTCSimd_Count; k++)
				{
					const uint64_t c = transcoder_internal_bc7_astc_simd_calls((bc7f::bc7_astc_simd_kernel_id)k);
					if (simd_on) bc7_astc_on_calls[k] += c;
					else bc7_astc_off_calls[k] += c;
				}
				const uint64_t pc = transcoder_internal_astc_pack_simd_total_calls();
				if (simd_on) astc_pack_on_calls += pc;
				else astc_pack_off_calls += pc;
			};

			auto check_phys_bc7 = [&](const char* tag, uint32_t idx, const basist::bc7_block& blk, bool expect_ok = true, bool test_unaligned = false) {
				if (case_failed()) return;

				// Tight heap allocations for ASan
				std::vector<uint8_t> phys_sc(16, 0xCC), phys_si(16, 0xCC);
				astc_helpers::log_astc_block log_sc, log_si;
				astc_helpers::astc_block ref_from_log_sc, ref_from_log_si;

				transcoder_internal_reset_bc7_astc_simd_calls();
				transcoder_internal_reset_astc_pack_simd_calls();
				transcoder_internal_set_simd(false);
				const bool ok_phys_sc = bc7f::fast_pack_astc(phys_sc.data(), blk, 0);
				const bool ok_log_sc = bc7f::fast_pack_astc(log_sc, blk, 0);
				add_hooks(false);

				if ((ok_phys_sc != expect_ok) || (ok_log_sc != expect_ok))
				{
					case_fail("simd/bc7_astc_exact[%s #%u]: scalar status phys=%d log=%d expected=%d",
						tag, idx, (int)ok_phys_sc, (int)ok_log_sc, (int)expect_ok);
					return;
				}
				if (!expect_ok)
				{
					static const uint8_t s_zero[16] = { 0 };
					if (memcmp(phys_sc.data(), s_zero, 16) != 0)
					{
						case_fail("simd/bc7_astc_exact[%s #%u]: failed scalar fast_pack_astc did not zero output block", tag, idx);
						return;
					}
				}
				else
				{
					if (!astc_helpers::pack_astc_block(ref_from_log_sc, log_sc))
					{
						case_fail("simd/bc7_astc_exact[%s #%u]: scalar astc_helpers::pack_astc_block failed", tag, idx);
						return;
					}
					if (memcmp(phys_sc.data(), ref_from_log_sc.m_vals, 16) != 0)
					{
						case_fail("simd/bc7_astc_exact[%s #%u]: scalar phys output differs from log_blk + astc_helpers::pack_astc_block", tag, idx);
						return;
					}
					if (!astc_helpers::is_block_xuastc_ldr(log_sc))
					{
						case_fail("simd/bc7_astc_exact[%s #%u]: scalar output is not valid XUASTC LDR", tag, idx);
						return;
					}
					astc_helpers::log_astc_block unp;
					color_rgba dec[16];
					if (!astc_helpers::unpack_block(phys_sc.data(), unp, 4, 4) ||
						!astc_helpers::decode_block(unp, dec, 4, 4, astc_helpers::cDecodeModeLDR8))
					{
						case_fail("simd/bc7_astc_exact[%s #%u]: scalar ASTC unpack/decode failed", tag, idx);
						return;
					}
				}

				if (simd_ok)
				{
					transcoder_internal_reset_bc7_astc_simd_calls();
					transcoder_internal_reset_astc_pack_simd_calls();
					transcoder_internal_set_simd(true);
					const bool ok_phys_si = bc7f::fast_pack_astc(phys_si.data(), blk, 0);
					const bool ok_log_si = bc7f::fast_pack_astc(log_si, blk, 0);
					add_hooks(true);

					if ((ok_phys_si != expect_ok) || (ok_log_si != expect_ok))
					{
						case_fail("simd/bc7_astc_exact[%s #%u]: SIMD status phys=%d log=%d expected=%d",
							tag, idx, (int)ok_phys_si, (int)ok_log_si, (int)expect_ok);
						return;
					}
					if (!expect_ok)
					{
						static const uint8_t s_zero[16] = { 0 };
						if (memcmp(phys_si.data(), s_zero, 16) != 0)
						{
							case_fail("simd/bc7_astc_exact[%s #%u]: failed SIMD fast_pack_astc did not zero output block", tag, idx);
							return;
						}
					}
					else
					{
						if (!astc_helpers::pack_astc_block(ref_from_log_si, log_si))
						{
							case_fail("simd/bc7_astc_exact[%s #%u]: SIMD astc_helpers::pack_astc_block failed", tag, idx);
							return;
						}
						if (memcmp(phys_si.data(), ref_from_log_si.m_vals, 16) != 0)
						{
							case_fail("simd/bc7_astc_exact[%s #%u]: SIMD phys output differs from log_blk + astc_helpers::pack_astc_block", tag, idx);
							return;
						}
						if (memcmp(phys_sc.data(), phys_si.data(), 16) != 0)
						{
							if ((!is_x87_fp) || bc7_is_pure_int_mode(blk))
							{
								case_fail("simd/bc7_astc_exact[%s #%u]: SIMD phys output differs from scalar", tag, idx);
								return;
							}
							if (!check_x87_astc_diff(tag, idx, blk, phys_sc.data(), phys_si.data()))
								return;
						}
					}
				}

				if (test_unaligned && expect_ok)
				{
					const uint32_t dst_ofs = 1u + (idx % 7u);
					uint8_t dst_buf[16 + 8];
					memset(dst_buf, 0xA5, sizeof(dst_buf));
					transcoder_internal_set_simd(simd_ok);
					const bool ok_u = bc7f::fast_pack_astc(dst_buf + dst_ofs, blk, 0);
					bool guards_ok = true;
					for (uint32_t gi = 0; gi < sizeof(dst_buf); gi++)
						if ((gi < dst_ofs) || (gi >= dst_ofs + 16u))
							guards_ok = guards_ok && (dst_buf[gi] == 0xA5u);
					const uint8_t* pRef = simd_ok ? phys_si.data() : phys_sc.data();
					if (!ok_u || !guards_ok || (memcmp(dst_buf + dst_ofs, pRef, 16) != 0))
					{
						case_fail("simd/bc7_astc_exact[%s #%u]: unaligned dst+%u mismatch or clobbered guard bytes", tag, idx, dst_ofs);
						return;
					}
				}
			};

			auto check_log_bc7 = [&](const char* tag, uint32_t idx, const bc7u::log_bc7_block& lbc7) {
				if (case_failed()) return;

				basist::bc7_block phys_bc7;
				if (!bc7u::pack_bc7(lbc7, &phys_bc7))
				{
					case_fail("simd/bc7_astc_exact[%s #%u]: pack_bc7 failed on valid log_bc7_block", tag, idx);
					return;
				}

				std::vector<uint8_t> out_via_phys_sc(16, 0xCC), out_via_log_sc(16, 0xCC);
				transcoder_internal_reset_bc7_astc_simd_calls();
				transcoder_internal_reset_astc_pack_simd_calls();
				transcoder_internal_set_simd(false);
				const bool ok_p_sc = bc7f::fast_pack_astc(out_via_phys_sc.data(), phys_bc7, 0);
				const bool ok_l_sc = bc7f::fast_pack_astc(out_via_log_sc.data(), lbc7, 0);
				add_hooks(false);

				if (!ok_p_sc || !ok_l_sc || (memcmp(out_via_phys_sc.data(), out_via_log_sc.data(), 16) != 0))
				{
					case_fail("simd/bc7_astc_exact[%s #%u]: scalar log_bc7_block overload differs from pack_bc7 + phys (ok_p=%d ok_l=%d)",
						tag, idx, (int)ok_p_sc, (int)ok_l_sc);
					return;
				}

				if (simd_ok)
				{
					std::vector<uint8_t> out_via_phys_si(16, 0xCC), out_via_log_si(16, 0xCC);
					transcoder_internal_reset_bc7_astc_simd_calls();
					transcoder_internal_reset_astc_pack_simd_calls();
					transcoder_internal_set_simd(true);
					const bool ok_p_si = bc7f::fast_pack_astc(out_via_phys_si.data(), phys_bc7, 0);
					const bool ok_l_si = bc7f::fast_pack_astc(out_via_log_si.data(), lbc7, 0);
					add_hooks(true);

					if (!ok_p_si || !ok_l_si || (memcmp(out_via_phys_si.data(), out_via_log_si.data(), 16) != 0))
					{
						case_fail("simd/bc7_astc_exact[%s #%u]: SIMD log_bc7_block overload differs from pack_bc7 + phys (ok_p=%d ok_l=%d)",
							tag, idx, (int)ok_p_si, (int)ok_l_si);
						return;
					}
					if (memcmp(out_via_log_sc.data(), out_via_log_si.data(), 16) != 0)
					{
						if ((!is_x87_fp) || bc7_is_pure_int_mode(phys_bc7))
						{
							case_fail("simd/bc7_astc_exact[%s #%u]: SIMD log_bc7_block output differs from scalar", tag, idx);
							return;
						}
						if (!check_x87_astc_diff(tag, idx, phys_bc7, out_via_log_sc.data(), out_via_log_si.data()))
							return;
					}
				}
			};

			// Helper to pack a Mode 6 physical block from explicit fields via bc7u::pack_bc7()
			auto make_m6 = [](uint32_t r0, uint32_t g0, uint32_t b0, uint32_t a0, uint32_t p0,
				uint32_t r1, uint32_t g1, uint32_t b1, uint32_t a1, uint32_t p1, const uint8_t w[16]) -> basist::bc7_block {
				bc7u::log_bc7_block lb;
				bc7u::init_log_blk(lb, 6);
				lb.m_endpoints[0][0][0] = (uint8_t)r0; lb.m_endpoints[0][0][1] = (uint8_t)g0; lb.m_endpoints[0][0][2] = (uint8_t)b0; lb.m_endpoints[0][0][3] = (uint8_t)a0;
				lb.m_endpoints[0][1][0] = (uint8_t)r1; lb.m_endpoints[0][1][1] = (uint8_t)g1; lb.m_endpoints[0][1][2] = (uint8_t)b1; lb.m_endpoints[0][1][3] = (uint8_t)a1;
				lb.m_pbits[0] = (uint8_t)p0; lb.m_pbits[1] = (uint8_t)p1;
				memcpy(lb.m_weights[0], w, 16);
				basist::bc7_block blk;
				bc7u::pack_bc7(lb, &blk);
				return blk;
			};

			// 1. Targeted Mode 6 opaque edge cases (4x4, 3x4, 4x3, tie-breaks, solid/near-solid, extremal weights/endpoints, BC ties)
			{
				static const uint8_t k_w_patterns[][16] = {
					{ 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0 },             // constant 0 (3x4/4x3 tie: d43==d34==0 -> 4x3)
					{ 7,7,7,7, 7,7,7,7, 7,7,7,7, 7,7,7,7 },             // constant 7
					{ 0,5,10,15, 0,5,10,15, 0,5,10,15, 0,5,10,15 },     // pure horizontal gradient (3x4 exact / 4x3 exact)
					{ 0,0,0,0, 5,5,5,5, 10,10,10,10, 15,15,15,15 },     // pure vertical gradient (4x3 exact)
					{ 0,15,0,15, 15,0,15,0, 0,15,0,15, 15,0,15,0 },     // checkerboard (forces 4x4)
					{ 0,1,2,3, 4,5,6,7, 8,9,10,11, 12,13,14,15 },       // all 16 weights
					{ 0,15,14,1, 2,13,12,3, 4,11,10,5, 6,9,8,7 },       // adversarial mixed weights
					{ 1,2,3,4, 1,2,3,4, 1,2,3,4, 1,2,3,4 },             // smooth horizontal -> 3x4
					{ 1,1,1,1, 2,2,2,2, 3,3,3,3, 4,4,4,4 },             // smooth vertical -> 4x3
					{ 0,2,3,5, 6,8,9,11, 12,13,14,15, 1,4,7,10 },       // odd rounding sums (p1+p2+1)>>1
				};
				uint32_t m6_idx = 0;
				for (uint32_t pi = 0; (pi < BASISU_ARRAY_SIZE(k_w_patterns)) && (!case_failed()); pi++)
				{
					// Extremal endpoints, equal endpoints, BC rgb_sum tie, blue-clamped, near-solid
					check_phys_bc7("m6_opq_ext0", m6_idx++, make_m6(0, 0, 0, 127, 0, 127, 127, 127, 127, 1, k_w_patterns[pi]), true, (pi < 4u));
					check_phys_bc7("m6_opq_eq", m6_idx++, make_m6(64, 64, 64, 127, 1, 64, 64, 64, 127, 1, k_w_patterns[pi]));
					check_phys_bc7("m6_opq_bctie", m6_idx++, make_m6(40, 80, 60, 127, 0, 80, 40, 60, 127, 0, k_w_patterns[pi]));
					check_phys_bc7("m6_opq_noclamp", m6_idx++, make_m6(50, 52, 48, 127, 1, 70, 68, 72, 127, 0, k_w_patterns[pi]));
					check_phys_bc7("m6_opq_clamp", m6_idx++, make_m6(127, 0, 0, 127, 1, 0, 127, 0, 127, 0, k_w_patterns[pi]));
					check_phys_bc7("m6_opq_tiny", m6_idx++, make_m6(60, 60, 60, 127, 0, 61, 61, 60, 127, 1, k_w_patterns[pi]));
				}

				// Targeted Mode 6 RGBA edge cases (a0 < 127, a1 < 127, both < 127, all 16 weights, BC & non-BC)
				for (uint32_t pi = 0; (pi < BASISU_ARRAY_SIZE(k_w_patterns)) && (!case_failed()); pi++)
				{
					check_phys_bc7("m6_rgba_a0", m6_idx++, make_m6(10, 20, 30, 0, 0, 100, 110, 120, 127, 1, k_w_patterns[pi]), true, (pi < 4u));
					check_phys_bc7("m6_rgba_a1", m6_idx++, make_m6(120, 110, 100, 127, 1, 10, 20, 30, 50, 0, k_w_patterns[pi]));
					check_phys_bc7("m6_rgba_both", m6_idx++, make_m6(60, 62, 58, 32, 0, 64, 60, 62, 96, 1, k_w_patterns[pi]));
				}
			}

			// 2. Random physical BC7 blocks across ALL 8 modes (0..7) + Mode 4/5 solid + invalid mode byte 0x00
			{
				const uint32_t per_mode = g_opts.full() ? 256u : 64u;
				for (uint32_t mode = 0; (mode < 8u) && (!case_failed()); mode++)
				{
					for (uint32_t i = 0; (i < per_mode) && (!case_failed()); i++)
					{
						basist::bc7_block blk;
						uint64_t lo = next64(), hi = next64();
						// Force exact mode bit (1 << mode) in lowest (mode + 1) bits
						const uint64_t mode_mask = (1ull << (mode + 1u)) - 1ull;
						lo = (lo & ~mode_mask) | (1ull << mode);
						// For Mode 6, make half opaque (a0==127 && a1==127) and half RGBA, with some small spans to hit 3x4/4x3
						if (mode == 6u)
						{
							if ((i & 1u) == 0u)
								lo |= (127ull << 49) | (127ull << 56);
							if ((i & 7u) == 0u)
							{
								// Low-contrast endpoints to trigger 3x4/4x3 grid selection
								const uint64_t base = (next64() & 120ull);
								lo = (1ull << 6) | (base << 7) | ((base + 2ull) << 14) | (base << 21) | ((base + 1ull) << 28) |
									(base << 35) | ((base + 2ull) << 42) | (127ull << 49) | (127ull << 56) | ((i & 8u) ? (1ull << 63) : 0ull);
							}
						}
						memcpy(&blk, &lo, 8);
						memcpy(reinterpret_cast<uint8_t*>(&blk) + 8, &hi, 8);
						check_phys_bc7("rand_mode", (mode << 12) | i, blk, true, (i < 2u));
					}
				}

				// Mode 4 & Mode 5 solid blocks (all comp_rot 0..3, index_mode 0..1)
				for (uint32_t m = 4u; (m <= 5u) && (!case_failed()); m++)
				{
					for (uint32_t rot = 0; rot < 4u; rot++)
					{
						for (uint32_t im = 0; im < ((m == 4u) ? 2u : 1u); im++)
						{
							bc7u::log_bc7_block lb;
							bc7u::init_log_blk(lb, m);
							lb.m_dp_rotation_index = (uint8_t)rot;
							lb.m_mode4_index_selector = (uint8_t)im;
							const uint32_t rgb_mask = (m == 4u) ? 31u : 127u;
							const uint32_t a_mask = (m == 4u) ? 63u : 255u;
							for (uint32_t e = 0; e < 2u; e++)
							{
								for (uint32_t c = 0; c < 3u; c++)
									lb.m_endpoints[0][e][c] = (uint8_t)(next64() & rgb_mask);
								lb.m_endpoints[0][e][3] = (uint8_t)(next64() & a_mask);
							}
							memset(lb.m_weights[0], (uint8_t)(next64() & 3u), 16);
							memset(lb.m_weights[1], (uint8_t)(next64() & ((m == 4u) ? 7u : 3u)), 16);
							basist::bc7_block blk;
							bc7u::pack_bc7(lb, &blk);
							const uint32_t m45_id = (m << 4) | (rot << 1) | im;
							check_phys_bc7("m45_solid", m45_id, blk, true, true);
							if (case_failed()) break;
							// Also exercise the Mode 4/5 solid direct shortcut in fast_pack_astc(void*, const log_bc7_block&, ...)
							check_log_bc7("m45_solid_log", m45_id, lb);
							if (case_failed()) break;
							bc7u::log_bc7_block lb_nc = lb;
							for (uint32_t p = 0; p < lb_nc.m_num_planes; p++)
							{
								const uint8_t mask = (uint8_t)((1u << lb_nc.m_weight_bits[p]) - 1u);
								for (uint32_t w = 0; w < 16u; w++)
									lb_nc.m_weights[p][w] ^= mask;
							}
							check_log_bc7("m45_solid_log_noncanon", m45_id, lb_nc);
						}
					}
				}

				// Direct solid void-extent shortcut in fast_pack_astc(void*, const color_rgba*, 0)
				{
					static const color_rgba k_solid_colors[] = {
						color_rgba(0, 0, 0, 255),
						color_rgba(255, 255, 255, 255),
						color_rgba(17, 134, 240, 255),
						color_rgba(200, 50, 90, 0),
						color_rgba(123, 45, 67, 128),
					};
					for (uint32_t si = 0; (si < BASISU_ARRAY_SIZE(k_solid_colors)) && (!case_failed()); si++)
					{
						color_rgba px[16];
						for (uint32_t i = 0; i < 16u; i++) px[i] = k_solid_colors[si];

						uint8_t phys_sc[16], phys_si[16];
						astc_helpers::log_astc_block log_sc;
						astc_helpers::astc_block ref_blk;

						transcoder_internal_set_simd(false);
						const bool ok_sc = bc7f::fast_pack_astc(phys_sc, px, 0);
						const bool ok_log = bc7f::fast_pack_astc(log_sc, px, 0);
						if (!ok_sc || !ok_log || !astc_helpers::pack_astc_block(ref_blk, log_sc) ||
							(memcmp(phys_sc, ref_blk.m_vals, 16) != 0) || !astc_helpers::is_block_xuastc_ldr(log_sc))
						{
							case_fail("simd/bc7_astc_exact[solid_px #%u]: scalar solid fast_pack_astc mismatch", si);
							break;
						}
						astc_helpers::log_astc_block unp;
						color_rgba dec[16];
						if (!astc_helpers::unpack_block(phys_sc, unp, 4, 4) ||
							!astc_helpers::decode_block(unp, dec, 4, 4, astc_helpers::cDecodeModeLDR8))
						{
							case_fail("simd/bc7_astc_exact[solid_px #%u]: solid ASTC unpack/decode failed", si);
							break;
						}
						for (uint32_t i = 0; i < 16u; i++)
						{
							if (dec[i] != k_solid_colors[si])
							{
								case_fail("simd/bc7_astc_exact[solid_px #%u]: decoded solid pixel %u mismatch", si, i);
								break;
							}
						}
						if (case_failed()) break;

						if (simd_ok)
						{
							transcoder_internal_set_simd(true);
							const bool ok_si = bc7f::fast_pack_astc(phys_si, px, 0);
							if (!ok_si || (memcmp(phys_sc, phys_si, 16) != 0))
							{
								case_fail("simd/bc7_astc_exact[solid_px #%u]: SIMD solid fast_pack_astc differs from scalar", si);
								break;
							}
						}

						const uint32_t dst_ofs = 1u + (si % 7u);
						uint8_t dst_buf[16 + 8];
						memset(dst_buf, 0xA5, sizeof(dst_buf));
						transcoder_internal_set_simd(simd_ok);
						const bool ok_u = bc7f::fast_pack_astc(dst_buf + dst_ofs, px, 0);
						bool guards_ok = true;
						for (uint32_t gi = 0; gi < sizeof(dst_buf); gi++)
							if ((gi < dst_ofs) || (gi >= dst_ofs + 16u))
								guards_ok = guards_ok && (dst_buf[gi] == 0xA5u);
						if (!ok_u || !guards_ok || (memcmp(dst_buf + dst_ofs, phys_sc, 16) != 0))
						{
							case_fail("simd/bc7_astc_exact[solid_px #%u]: unaligned solid dst+%u mismatch or guard clobber", si, dst_ofs);
							break;
						}
					}
				}

				// Invalid BC7 block (first byte 0x00) must return false and zero output block
				{
					basist::bc7_block bad_blk;
					memset(&bad_blk, 0xFF, sizeof(bad_blk));
					reinterpret_cast<uint8_t*>(&bad_blk)[0] = 0;
					check_phys_bc7("invalid_mode", 0u, bad_blk, false, false);
				}
			}

			// 3. XUBC7 bc7u::log_bc7_block -> ASTC overload parity (all Modes 0..7, canonical AND non-canonical anchor bits, unmappable partitions, invalid modes)
			{
				const uint32_t per_mode = g_opts.full() ? 64u : 24u;
				for (uint32_t mode = 0; (mode < 8u) && (!case_failed()); mode++)
				{
					for (uint32_t i = 0; (i < per_mode) && (!case_failed()); i++)
					{
						basist::bc7_block seed_blk;
						uint64_t lo = next64(), hi = next64();
						const uint64_t mode_mask = (1ull << (mode + 1u)) - 1ull;
						lo = (lo & ~mode_mask) | (1ull << mode);
						if ((mode == 6u) && ((i & 1u) == 0u))
							lo |= (127ull << 49) | (127ull << 56);
						memcpy(&seed_blk, &lo, 8);
						memcpy(reinterpret_cast<uint8_t*>(&seed_blk) + 8, &hi, 8);

						bc7u::log_bc7_block lbc7;
						if (!bc7u::unpack_bc7(&seed_blk, lbc7))
						{
							case_fail("simd/bc7_astc_exact: unpack_bc7 failed on valid mode %u seed", mode);
							break;
						}

						// Test canonical unpacked block AND deliberately non-canonical (anchor MSB set!) block
						check_log_bc7("log_bc7_canon", (mode << 12) | i, lbc7);
						if (case_failed()) break;

						bc7u::canonicalize_endpoints(lbc7);
						// Also force anchor MSB flips directly on odd iterations so every swap branch is guaranteed hit
						if (i & 1u)
						{
							for (uint32_t p = 0; p < lbc7.m_num_planes; p++)
							{
								const uint8_t mask = (uint8_t)((1u << lbc7.m_weight_bits[p]) - 1u);
								for (uint32_t w = 0; w < 16u; w++)
									lbc7.m_weights[p][w] ^= mask;
							}
						}
						check_log_bc7("log_bc7_noncanon", (mode << 12) | i, lbc7);
					}
				}

				// Invalid log_bc7_block modes must fail cleanly (no assert) and zero output
				if (!case_failed())
				{
					static const uint8_t s_zero[16] = { 0 };
					for (int bad_m : { -1, 8 })
					{
						bc7u::log_bc7_block bad_l;
						bad_l.clear();
						bad_l.m_mode = (int8_t)bad_m;
						uint8_t out_b[16];
						memset(out_b, 0xCC, 16);
						const bool ok_bad = bc7f::fast_pack_astc(out_b, bad_l, 0);
						if (ok_bad || (memcmp(out_b, s_zero, 16) != 0))
						{
							case_fail("simd/bc7_astc_exact: invalid log_bc7_block (m_mode=%d) did not fail + zero output", bad_m);
							break;
						}
					}
				}
			}

			// 4. Verify symmetric leaf dispatch hooks
			if (!case_failed())
			{
				static const char* const s_bc7_astc_names[bc7f::cBC7ASTCSimd_Count] = {
					"EvalDeq64", "Mode6RGBAWeights"
				};
				for (uint32_t k = 0; k < (uint32_t)bc7f::cBC7ASTCSimd_Count; k++)
				{
					vlog("  bc7_astc_exact kernel[%u] %s: off=%llu on=%llu\n", k, s_bc7_astc_names[k],
						(unsigned long long)bc7_astc_off_calls[k], (unsigned long long)bc7_astc_on_calls[k]);
					if (bc7_astc_off_calls[k] != 0)
						case_fail("simd/bc7_astc_exact: BC7->ASTC SIMD kernel '%s' fired %llu times during SIMD OFF / scalar pass (expected 0)",
							s_bc7_astc_names[k], (unsigned long long)bc7_astc_off_calls[k]);
					if (simd_ok && (bc7_astc_on_calls[k] == 0))
						case_fail("simd/bc7_astc_exact: BC7->ASTC SIMD kernel '%s' never fired during SIMD ON pass (expected > 0)",
							s_bc7_astc_names[k]);
				}
				vlog("  bc7_astc_exact astc_pack_simd total: off=%llu on=%llu\n",
					(unsigned long long)astc_pack_off_calls, (unsigned long long)astc_pack_on_calls);
				if (astc_pack_off_calls != 0)
					case_fail("simd/bc7_astc_exact: astc_pack SIMD hook fired %llu times during SIMD OFF pass (expected 0)",
						(unsigned long long)astc_pack_off_calls);
				if (simd_ok && (astc_pack_on_calls == 0))
					case_fail("simd/bc7_astc_exact: astc_pack SIMD hook never fired during SIMD ON pass (expected > 0)");
			}
			if (!case_failed() && (x87_diff_blocks > 0u))
				case_expected_diff("x87 scalar vs SSE float fallback differed on %u block(s) (first %s, max diff_rmse=%.2f, max src_rmse_delta=%.2f; all within x87_block_close)",
					x87_diff_blocks, x87_first_tag, x87_max_diff_rmse, x87_max_src_rmse_delta);
			case_end();
		}

		// simd/bc4_exact: verify encode_bc4() with SIMD (SSE 4.1, WASM SIMD, or ARM64 NEON) enabled is
		// 100% bit-identical to scalar across solid, all Mode 8 deltas (1..255), {0,255}-only, mode6_single,
		// sse_tiebreak (sse8==0, sse6<sse8, sse6==sse8, sse6>sse8), failed <6/7 gate, strides {1,2,3,4,5,8},
		// all 4 RGBA channel offsets (no OOB past byte 60), and unaligned pDst with guard bytes.
		// On scalar builds, runs all scalar invariants + sse_tie_eq1 + guard bands and asserts bc4_simd_calls == 0.
		if (case_begin("simd/bc4_exact"))
		{
			const bool simd_ok = (mip_internal_simd_kind() != 0) && basist::basisu_transcoder_is_simd_available();
			simd_restore_guard simd_guard(false);
			if (simd_ok)
			{
				if (basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/bc4_exact: SIMD still enabled after transcoder_internal_set_simd(false)");
				transcoder_internal_set_simd(true);
				if (!basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/bc4_exact: SIMD not enabled after transcoder_internal_set_simd(true)");
			}
			uint32_t rng = 0x51A7BEEFu;
			auto next8 = [&rng]() -> uint8_t { rng = rng * 1664525u + 1013904223u; return (uint8_t)(rng >> 24); };
			uint64_t bc4_simd_off_calls = 0, bc4_simd_on_calls = 0;

			auto check_bc4_block = [&](const char* tag, uint32_t id, const uint8_t vals[16]) -> bool
			{
				static const uint32_t s_strides[] = { 1u, 4u, 2u, 3u, 5u, 8u };
				const uint32_t num_s = (id < 32u) ? BASISU_ARRAY_SIZE(s_strides) : 2u;
				uint8_t ref_blk[8];
				for (uint32_t si = 0; si < num_s; si++)
				{
					const uint32_t stride = s_strides[si];
					const uint32_t max_ch = (stride == 4u) ? 4u : 1u;
					for (uint32_t ch = 0; ch < max_ch; ch++)
					{
						std::vector<uint8_t> buf(stride == 4u ? 64u : (size_t)(16u * stride), 0xCCu);
						for (uint32_t i = 0; i < 16u; i++)
							buf[i * stride + ch] = vals[i];

						uint8_t dst_sc[16], dst_si[16];
						memset(dst_sc, 0xA5, sizeof(dst_sc));
						memset(dst_si, 0xA5, sizeof(dst_si));
						const uint32_t dofs = (id < 32u) ? (1u + ((id + stride + ch) % 7u)) : 0u;

						transcoder_internal_reset_bc4_simd_calls();
						transcoder_internal_set_simd(false);
						basist::encode_bc4(dst_sc + dofs, buf.data() + ch, stride);
						bc4_simd_off_calls += transcoder_internal_bc4_simd_calls();

						if (simd_ok)
						{
							transcoder_internal_reset_bc4_simd_calls();
							transcoder_internal_set_simd(true);
							basist::encode_bc4(dst_si + dofs, buf.data() + ch, stride);
							bc4_simd_on_calls += transcoder_internal_bc4_simd_calls();
						}

						bool guards_ok = true;
						for (uint32_t gi = 0; gi < sizeof(dst_sc); gi++)
						{
							if ((gi < dofs) || (gi >= dofs + 8u))
								guards_ok = guards_ok && (dst_sc[gi] == 0xA5u) && (!simd_ok || (dst_si[gi] == 0xA5u));
						}
						if (!guards_ok || (simd_ok && (memcmp(dst_sc, dst_si, sizeof(dst_sc)) != 0)))
						{
							case_fail("BC4 %s #%u (stride=%u ch=%u dofs=%u): SIMD output differs from scalar or clobbered guards (guards=%d)",
								tag, id, stride, ch, dofs, (int)guards_ok);
							return false;
						}
						if (si == 0u && ch == 0u)
							memcpy(ref_blk, dst_sc + dofs, 8);
						else if (memcmp(dst_sc + dofs, ref_blk, 8) != 0)
						{
							case_fail("BC4 %s #%u (stride=%u ch=%u): strided output differs from stride=1", tag, id, stride, ch);
							return false;
						}
					}
				}
				return true;
			};

			// 1. Solid blocks
			static const uint8_t s_solids[] = { 0, 1, 2, 127, 128, 254, 255 };
			for (uint32_t i = 0; (i < BASISU_ARRAY_SIZE(s_solids)) && (!case_failed()); i++)
			{
				uint8_t v[16];
				memset(v, s_solids[i], 16);
				check_bc4_block("solid", i, v);
			}

			// 2. Exhaustive Mode 8 delta sweep (delta = 1..255)
			for (uint32_t delta = 1u; (delta <= 255u) && (!case_failed()); delta++)
			{
				const uint32_t base = (delta == 255u) ? 0u : ((delta == 254u) ? 1u : (1u + (delta * 37u) % (254u - delta)));
				uint8_t v[16];
				v[0] = (uint8_t)base;
				v[15] = (uint8_t)(base + delta);
				for (uint32_t i = 1u; i < 15u; i++)
					v[i] = (uint8_t)(base + (i * delta) / 15u);
				check_bc4_block("delta", delta, v);
			}

			// 3. {0, 255}-only cutout blocks
			for (uint32_t b = 0; (b < 16u) && (!case_failed()); b++)
			{
				uint8_t v[16];
				for (uint32_t i = 0; i < 16u; i++)
					v[i] = ((i == 0u) ? 0u : ((i == 15u) ? 255u : ((next8() & 1u) ? 255u : 0u)));
				check_bc4_block("cutout0255", b, v);
			}

			// 4. mode6_single ({0, val_int, 255})
			static const uint8_t s_m6s[] = { 1, 2, 31, 64, 127, 128, 200, 253, 254 };
			for (uint32_t b = 0; (b < BASISU_ARRAY_SIZE(s_m6s)) && (!case_failed()); b++)
			{
				uint8_t v[16];
				for (uint32_t i = 0; i < 16u; i++)
					v[i] = (i % 3u == 0u) ? 0u : ((i % 3u == 1u) ? 255u : s_m6s[b]);
				check_bc4_block("mode6_single", b, v);
			}

			// 5. Diverse random + extremes/tiebreak/gate-fail stress
			const uint32_t num_rand = g_opts.full() ? 4096u : 1024u;
			for (uint32_t b = 0; (b < num_rand) && (!case_failed()); b++)
			{
				uint8_t v[16];
				const uint32_t cls = b % 6u;
				if (cls == 0u)
				{
					const uint8_t lo = (uint8_t)(20u + (next8() % 120u));
					const uint8_t span = (uint8_t)(1u + (next8() % 60u));
					for (uint32_t i = 0; i < 16u; i++)
					{
						const uint8_t r = next8();
						if (r < 40u) v[i] = 0u;
						else if (r < 80u) v[i] = 255u;
						else v[i] = (uint8_t)basisu::minimum<uint32_t>(254u, lo + (r % (span + 1u)));
					}
					v[0] = 0u; v[1] = 255u;
				}
				else if (cls == 1u)
				{
					const uint32_t max_v = (b & 8u) ? 255u : (70u + (next8() % 180u));
					const uint32_t min_v = (b & 8u) ? (next8() % 100u) : 0u;
					for (uint32_t i = 0; i < 16u; i++)
					{
						const uint32_t k = next8() & 7u;
						v[i] = (k == 0u) ? (uint8_t)min_v : ((k == 7u) ? (uint8_t)max_v : (uint8_t)((k * max_v + (7u - k) * min_v) / 7u));
					}
					v[0] = (uint8_t)min_v; v[15] = (uint8_t)max_v;
				}
				else if (cls == 2u)
				{
					for (uint32_t i = 0; i < 16u; i++) v[i] = (uint8_t)(1u + (next8() % 254u));
					v[0] = 0u; v[1] = 2u; v[2] = 253u; v[3] = 255u;
				}
				else if (cls == 3u)
				{
					const uint8_t hi = (uint8_t)(100u + (next8() % 150u));
					const uint8_t lo = (uint8_t)(hi - (1u + (next8() % 40u)));
					for (uint32_t i = 0; i < 16u; i++) v[i] = (i < 4u) ? 0u : (uint8_t)(lo + (next8() % (hi - lo + 1u)));
				}
				else if (cls == 4u)
				{
					const uint8_t lo = (uint8_t)(1u + (next8() % 80u));
					const uint8_t hi = (uint8_t)(lo + 1u + (next8() % 40u));
					for (uint32_t i = 0; i < 16u; i++) v[i] = (i < 4u) ? 255u : (uint8_t)(lo + (next8() % (hi - lo + 1u)));
				}
				else
				{
					for (uint32_t i = 0; i < 16u; i++) v[i] = next8();
				}
				check_bc4_block("rand", b, v);
			}

			// 6. Deterministic nonzero sse6 == sse8 == 1 tie-break vector: passes <6/7 gate, must choose Mode 8 (sse6 < sse8).
			if (!case_failed())
			{
				const uint8_t tie_v[16] = { 0u, 2u, 7u, 8u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u };
				static const uint8_t kExpectedMode8[8] = { 0x08u, 0x00u, 0xB1u, 0x90u, 0x24u, 0x49u, 0x92u, 0x24u };
				check_bc4_block("sse_tie_eq1", 0u, tie_v);
				if (!case_failed())
				{
					uint8_t got_sc[8], got_si[8];
					transcoder_internal_reset_bc4_simd_calls();
					transcoder_internal_set_simd(false);
					basist::encode_bc4(got_sc, tie_v, 1u);
					bc4_simd_off_calls += transcoder_internal_bc4_simd_calls();
					if (memcmp(got_sc, kExpectedMode8, 8) != 0)
						case_fail("simd/bc4_exact: scalar nonzero sse6==sse8 tie vector did not emit expected Mode 8 bytes");
					if (simd_ok && !case_failed())
					{
						transcoder_internal_reset_bc4_simd_calls();
						transcoder_internal_set_simd(true);
						basist::encode_bc4(got_si, tie_v, 1u);
						bc4_simd_on_calls += transcoder_internal_bc4_simd_calls();
						if (memcmp(got_si, kExpectedMode8, 8) != 0)
							case_fail("simd/bc4_exact: SIMD nonzero sse6==sse8 tie vector did not emit expected Mode 8 bytes");
					}
				}
			}

			if (!case_failed())
			{
				if (bc4_simd_off_calls != 0)
					case_fail("simd/bc4_exact: BC4 SIMD dispatch hook fired %llu times during SIMD OFF / scalar pass (expected 0)", (unsigned long long)bc4_simd_off_calls);
				if (simd_ok && (bc4_simd_on_calls == 0))
					case_fail("simd/bc4_exact: BC4 SIMD dispatch hook never fired during SIMD ON pass (expected > 0)");
			}
			case_end();
		}

		// simd/astc_dec_exact: verify Phase-1 XUASTC LDR decoder & weight-infill SIMD (SSE 4.1, WASM SIMD, or ARM64 NEON)
		// is 100% bit-identical to scalar across all 14 ASTC block sizes, all grids, all 12 weight ISE ranges,
		// 1-3 subsets, single/dual plane x 4 CCS, solid blocks, LDR8 & SRGB8, poisoned unused slots, tight buffers,
		// unaligned output pointers with 0xA5 guards, pre-upsampled weights (and dual-plane ignore), and sub-rects;
		// validates g_astc_dec_upsample_1d / weight-dequant tables + exhaustive 8,519,680 interpolation tuples (P2-2)
		// and per-kernel SIMD dispatch hook counters on eligible vs ineligible/scalar calls (P2-1).
		// Also runs table, arithmetic, scalar-wrapper, and zero-hook checks on scalar-only builds.
		if (case_begin("simd/astc_dec_exact"))
		{
#if BASISD_SUPPORT_XUASTC
			// P2-2: Always run deterministic upsample-table, bilinear-weight, dequant-table, and interpolation checks
			// (all 256*256*65*2 = 8,519,680 tuples in --full and Release; dense 1,006,720 boundary+stride subset in Debug --quick).
			{
				std::string math_err;
				if (!astc_dec_internal_arithmetic_and_tables_check(g_opts.full() || g_release, math_err))
					case_fail("simd/astc_dec_exact: %s", math_err.c_str());
			}

			const bool simd_ok = (mip_internal_simd_kind() != 0) && basist::basisu_transcoder_is_simd_available();
			simd_restore_guard simd_guard(false);
			if (!case_failed())
			{
				if (basist::basisu_transcoder_is_simd_enabled() || transcoder_internal_astc_dec_simd_active())
					case_fail("simd/astc_dec_exact: ASTC dec SIMD still active after transcoder_internal_set_simd(false)");
				if (simd_ok)
				{
					transcoder_internal_set_simd(true);
					if (!basist::basisu_transcoder_is_simd_enabled() || !transcoder_internal_astc_dec_simd_active())
						case_fail("simd/astc_dec_exact: ASTC dec SIMD backend not active after transcoder_internal_set_simd(true)");
				}
			}

			static const uint32_t s_sizes[14][2] = {
				{4,4},{5,4},{5,5},{6,5},{6,6},{8,5},{8,6},
				{10,5},{10,6},{8,8},{10,8},{10,10},{12,10},{12,12}
			};

			uint64_t rng = 0xA57CDEC51AD0001ULL;
			auto next64 = [&rng]() -> uint64_t {
				uint64_t z = (rng += 0x9E3779B97F4A7C15ULL);
				z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
				z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
				return z ^ (z >> 31);
			};

			const size_t kGuard = 16u;
			auto check_guard_band = [&](const std::vector<uint8_t>& buf, size_t payload_len) -> bool
			{
				for (size_t k = 0; k < kGuard; k++)
					if (buf[k] != 0xA5u) return false;
				for (size_t k = kGuard + payload_len; k < buf.size(); k++)
					if (buf[k] != 0xA5u) return false;
				return true;
			};

			// Per-kernel dispatch hook accounting (P2-1).
			uint64_t up_simd_on_calls = 0;
			uint64_t deq_up_simd_on_calls = 0;
			uint64_t dec_simd_on_calls = 0;
			uint64_t equal_grid_checked = 0;
			uint64_t non_astc_up_checked = 0;
			uint64_t non_astc_deq_up_checked = 0;
			uint64_t non_astc_dec_checked = 0;
			uint64_t explicit_full_bounds_checked = 0;
			uint64_t partial_zero_bounds_checked = 0;
			uint64_t subrect_checked = 0;

			auto expect_zero_hooks = [&](const char* what) -> bool
			{
				const uint64_t tot = transcoder_internal_astc_dec_simd_total_calls();
				if (tot != 0u)
				{
					case_fail("simd/astc_dec_exact: %s fired %llu ASTC dec SIMD hooks (expected 0)", what, (unsigned long long)tot);
					return false;
				}
				return true;
			};
			auto expect_exact_hook = [&](basist::astc_dec_simd_kernel_id expected_id, const char* what) -> bool
			{
				const uint64_t got = transcoder_internal_astc_dec_simd_calls(expected_id);
				const uint64_t tot = transcoder_internal_astc_dec_simd_total_calls();
				if ((got != 1u) || (tot != 1u))
				{
					case_fail("simd/astc_dec_exact: %s fired hook[%u]=%llu total=%llu (expected 1/1)",
						what, (uint32_t)expected_id, (unsigned long long)got, (unsigned long long)tot);
					return false;
				}
				return true;
			};

			// 1. Standalone astc_dec_upsample_weight_grid (single & dual plane, 0xA5 guards, ASTC + non-ASTC 2..12 dims, in-place wx==bx&&wy==by)
			uint32_t up_case = 0;
			for (uint32_t bx = 2u; (bx <= 12u) && (!case_failed()); bx++)
			{
				for (uint32_t by = 2u; (by <= 12u) && (!case_failed()); by++)
				{
					const bool is_astc = astc_helpers::is_valid_block_size(bx, by);
					const bool is_non_astc_probe =
						((bx == 3u || bx == 7u || bx == 11u) && (by == 3u || by == 7u || by == 11u)) ||
						((bx == 4u) && (by == 7u)) ||
						((bx == 7u) && (by == 4u));
					if (!is_astc && !is_non_astc_probe)
						continue;
					for (uint32_t wx = 2u; (wx <= bx) && (!case_failed()); wx++)
					{
						for (uint32_t wy = 2u; (wy <= by) && (!case_failed()); wy++)
						{
							if (wx * wy > 64u) continue;
							const uint32_t cur_up = up_case++;
							if (!g_opts.full() && ((cur_up & 3u) != 0u) && (wx != bx || wy != by) && (wx != 2u || wy != 2u))
								continue;
							const bool can_dual = (wx * wy <= 32u);
							const uint32_t d_begin = g_opts.full() ? 0u : ((can_dual && ((cur_up & 1u) != 0u)) ? 1u : 0u);
							const uint32_t d_end = g_opts.full() ? (can_dual ? 2u : 1u) : (d_begin + 1u);

							for (uint32_t d_i = d_begin; (d_i < d_end) && (!case_failed()); d_i++)
							{
								const bool dual = (d_i != 0u);
								const bool equal_grid = (wx == bx) && (wy == by);
								const size_t n_dst = (size_t)bx * by;
								std::vector<uint8_t> src0(wx * wy), src1;
								for (uint32_t i = 0; i < wx * wy; i++) src0[i] = (uint8_t)(next64() % 65u);
								if (dual)
								{
									src1.resize(wx * wy);
									for (uint32_t i = 0; i < wx * wy; i++) src1[i] = (uint8_t)(next64() % 65u);
								}
								std::vector<uint8_t> dst0_sc(kGuard + n_dst + kGuard, 0xA5), dst0_si(kGuard + n_dst + kGuard, 0xA5);
								memset(dst0_sc.data() + kGuard, 0x5A, n_dst);
								memset(dst0_si.data() + kGuard, 0xC3, n_dst);
								std::vector<uint8_t> dst1_sc, dst1_si;
								if (dual)
								{
									dst1_sc.assign(kGuard + n_dst + kGuard, 0xA5);
									dst1_si.assign(kGuard + n_dst + kGuard, 0xA5);
									memset(dst1_sc.data() + kGuard, 0x5A, n_dst);
									memset(dst1_si.data() + kGuard, 0xC3, n_dst);
								}

								transcoder_internal_reset_astc_dec_simd_calls();
								transcoder_internal_set_simd(false);
								basist::astc_dec_upsample_weight_grid(bx, by, wx, wy, src0.data(), dst0_sc.data() + kGuard,
									dual ? src1.data() : nullptr, dual ? (dst1_sc.data() + kGuard) : nullptr);
								if (!expect_zero_hooks("upsample_weight_grid (SIMD OFF)"))
									break;

								if (simd_ok)
								{
									transcoder_internal_reset_astc_dec_simd_calls();
									transcoder_internal_set_simd(true);
									basist::astc_dec_upsample_weight_grid(bx, by, wx, wy, src0.data(), dst0_si.data() + kGuard,
										dual ? src1.data() : nullptr, dual ? (dst1_si.data() + kGuard) : nullptr);
									if (equal_grid)
									{
										equal_grid_checked++;
										if (!expect_zero_hooks("upsample_weight_grid equal-grid (SIMD ON)"))
											break;
									}
									else if (!is_astc)
									{
										non_astc_up_checked++;
										if (!expect_zero_hooks("upsample_weight_grid non-ASTC dim (SIMD ON)"))
											break;
									}
									else
									{
										if (!expect_exact_hook(basist::cASTCDecKernelUpsample, "upsample_weight_grid (SIMD ON)"))
											break;
										up_simd_on_calls++;
									}
								}
								else
								{
									// Scalar-only build: cross-check wrapper directly against astc_helpers reference.
									if (equal_grid)
									{
										equal_grid_checked++;
										memcpy(dst0_si.data() + kGuard, src0.data(), n_dst);
										if (dual) memcpy(dst1_si.data() + kGuard, src1.data(), n_dst);
									}
									else
									{
										if (!is_astc)
											non_astc_up_checked++;
										astc_helpers::upsample_weight_grid_xuastc_ldr(bx, by, wx, wy, src0.data(), dst0_si.data() + kGuard,
											dual ? src1.data() : nullptr, dual ? (dst1_si.data() + kGuard) : nullptr);
									}
								}

								const bool guards_ok = check_guard_band(dst0_sc, n_dst) && check_guard_band(dst0_si, n_dst) &&
									(!dual || (check_guard_band(dst1_sc, n_dst) && check_guard_band(dst1_si, n_dst)));
								if (!guards_ok ||
									memcmp(dst0_sc.data() + kGuard, dst0_si.data() + kGuard, n_dst) != 0 ||
									(dual && memcmp(dst1_sc.data() + kGuard, dst1_si.data() + kGuard, n_dst) != 0))
								{
									case_fail("astc_dec_upsample_weight_grid %ux%u<-%ux%u dual=%u mismatch (guards=%d)", bx, by, wx, wy, (uint32_t)dual, (int)guards_ok);
									break;
								}

								// When wx == bx && wy == by, also test in-place (pDst0 == pSrc0, pDst1 == pSrc1) with 0xA5 guard bands.
								if (equal_grid)
								{
									std::vector<uint8_t> ip0_sc(kGuard + n_dst + kGuard, 0xA5), ip0_si(kGuard + n_dst + kGuard, 0xA5);
									memcpy(ip0_sc.data() + kGuard, src0.data(), n_dst);
									memcpy(ip0_si.data() + kGuard, src0.data(), n_dst);
									std::vector<uint8_t> ip1_sc, ip1_si;
									if (dual)
									{
										ip1_sc.assign(kGuard + n_dst + kGuard, 0xA5);
										ip1_si.assign(kGuard + n_dst + kGuard, 0xA5);
										memcpy(ip1_sc.data() + kGuard, src1.data(), n_dst);
										memcpy(ip1_si.data() + kGuard, src1.data(), n_dst);
									}
									transcoder_internal_reset_astc_dec_simd_calls();
									transcoder_internal_set_simd(false);
									basist::astc_dec_upsample_weight_grid(bx, by, wx, wy, ip0_sc.data() + kGuard, ip0_sc.data() + kGuard,
										dual ? (ip1_sc.data() + kGuard) : nullptr, dual ? (ip1_sc.data() + kGuard) : nullptr);
									if (!expect_zero_hooks("upsample_weight_grid in-place (SIMD OFF)"))
										break;

									if (simd_ok)
									{
										transcoder_internal_reset_astc_dec_simd_calls();
										transcoder_internal_set_simd(true);
										basist::astc_dec_upsample_weight_grid(bx, by, wx, wy, ip0_si.data() + kGuard, ip0_si.data() + kGuard,
											dual ? (ip1_si.data() + kGuard) : nullptr, dual ? (ip1_si.data() + kGuard) : nullptr);
										if (!expect_zero_hooks("upsample_weight_grid in-place equal-grid (SIMD ON)"))
											break;
									}

									const bool ip_guards_ok = check_guard_band(ip0_sc, n_dst) && check_guard_band(ip0_si, n_dst) &&
										(!dual || (check_guard_band(ip1_sc, n_dst) && check_guard_band(ip1_si, n_dst)));
									if (!ip_guards_ok ||
										memcmp(ip0_sc.data() + kGuard, src0.data(), n_dst) != 0 ||
										memcmp(ip0_si.data() + kGuard, src0.data(), n_dst) != 0 ||
										(dual && (memcmp(ip1_sc.data() + kGuard, src1.data(), n_dst) != 0 ||
											memcmp(ip1_si.data() + kGuard, src1.data(), n_dst) != 0)))
									{
										case_fail("astc_dec_upsample_weight_grid in-place %ux%u dual=%u mismatch (guards=%d)", bx, by, (uint32_t)dual, (int)ip_guards_ok);
										break;
									}
								}
							}
						}
					}
				}
			}

			// 2. Stratified XUASTC LDR blocks across all 14 sizes with poisoned unused slots
			const uint64_t blocks_per_size = simd_ok ? (g_opts.full() ? 1024ULL : 128ULL) : (g_opts.full() ? 128ULL : 32ULL);
			for (uint32_t si = 0; (si < 14u) && (!case_failed()); si++)
			{
				const uint32_t bw = s_sizes[si][0], bh = s_sizes[si][1];
				const uint32_t npix = bw * bh;

				basisu::astc_ldr::random_log_astc_block_params p;
				p.m_mode = basisu::astc_ldr::cRandomASTCModeXUASTCLDR;
				p.m_poison_unused_slots = true;

				basisu::astc_ldr::random_astc_block_sampler sampler;
				if (!sampler.init(bw, bh, p))
				{
					case_fail("random_astc_block_sampler::init(%ux%u) failed", bw, bh);
					break;
				}

				const uint64_t seed = 0x517CC1B727220A95ULL + (uint64_t)si * 1337ULL;
				std::vector<uint8_t> guard_sc(16 + 4 + npix * 4 + 16);
				std::vector<uint8_t> guard_si(16 + 4 + npix * 4 + 16);
				std::vector<uint8_t> guard_gen(16 + 4 + npix * 4 + 16);
				std::vector<uint8_t> ref_ldr(npix * 4), ref_srgb(npix * 4);
				bool tested_nonsolid_subrect = false;

				for (uint64_t idx = 0; (idx < blocks_per_size) && (!case_failed()); idx++)
				{
					astc_helpers::log_astc_block blk;
					if (!sampler.generate(idx, seed, blk))
					{
						case_fail("sampler.generate(%ux%u, %llu) failed", bw, bh, (unsigned long long)idx);
						break;
					}

					for (int dm = 0; (dm < 2) && (!case_failed()); dm++)
					{
						const astc_helpers::decode_mode mode = (dm == 0) ? astc_helpers::cDecodeModeLDR8 : astc_helpers::cDecodeModeSRGB8;
						std::vector<uint8_t>& ref_sc = (dm == 0) ? ref_ldr : ref_srgb;
						const size_t align_off = (size_t)((idx + (uint64_t)dm) & 3U);
						const size_t start_off = 16u + align_off;
						memset(guard_sc.data(), 0x5A, guard_sc.size());
						memset(guard_si.data(), 0xA5, guard_si.size());
						memset(guard_gen.data(), 0x3C, guard_gen.size());

						transcoder_internal_reset_astc_dec_simd_calls();
						transcoder_internal_set_simd(false);
						const bool ok_sc = basist::astc_dec_decode_block_xuastc_ldr(blk, guard_sc.data() + start_off, bw, bh, mode);
						if (!expect_zero_hooks("decode_block_xuastc_ldr (SIMD OFF)"))
							break;

						bool ok_si = true;
						if (simd_ok)
						{
							transcoder_internal_reset_astc_dec_simd_calls();
							transcoder_internal_set_simd(true);
							ok_si = basist::astc_dec_decode_block_xuastc_ldr(blk, guard_si.data() + start_off, bw, bh, mode);
							if (!expect_exact_hook(basist::cASTCDecKernelDecodeBlock, "decode_block_xuastc_ldr (SIMD ON)"))
								break;
							dec_simd_on_calls++;
						}
						else
						{
							ok_si = basist::astc_dec_decode_block_xuastc_ldr(blk, guard_si.data() + start_off, bw, bh, mode);
							if (!expect_zero_hooks("decode_block_xuastc_ldr (scalar-only)"))
								break;
						}

						const bool ok_gen = astc_helpers::decode_block(blk, guard_gen.data() + start_off, bw, bh, mode);

						bool guards_ok = true;
						for (size_t k = 0; k < start_off; k++)
						{
							if ((guard_sc[k] != 0x5A) || (guard_si[k] != 0xA5) || (guard_gen[k] != 0x3C))
								guards_ok = false;
						}
						for (size_t k = start_off + npix * 4u; k < guard_si.size(); k++)
						{
							if ((guard_sc[k] != 0x5A) || (guard_si[k] != 0xA5) || (guard_gen[k] != 0x3C))
								guards_ok = false;
						}

						memcpy(ref_sc.data(), guard_sc.data() + start_off, npix * 4u);

						if (!ok_sc || !ok_si || !ok_gen || !guards_ok ||
							memcmp(guard_si.data() + start_off, ref_sc.data(), npix * 4u) != 0 ||
							memcmp(guard_si.data() + start_off, guard_gen.data() + start_off, npix * 4u) != 0)
						{
							case_fail("astc_dec_decode_block_xuastc_ldr %ux%u idx=%llu mode=%d mismatch (guards=%d)", bw, bh, (unsigned long long)idx, dm, (int)guards_ok);
							break;
						}
					}

					// Direct astc_dec_dequant_and_upsample_single_plane (with 0xA5 guards), pre-upsampled weights, and dual-plane ignore
					if (!case_failed() && !blk.m_solid_color_flag_ldr && ((idx & 3u) == 0u))
					{
						if (!blk.m_dual_plane)
						{
							std::vector<uint8_t> ups_sc(kGuard + npix + kGuard, 0xA5), ups_si(kGuard + npix + kGuard, 0xA5);
							memset(ups_sc.data() + kGuard, 0x5A, npix);
							memset(ups_si.data() + kGuard, 0xC3, npix);
							transcoder_internal_reset_astc_dec_simd_calls();
							transcoder_internal_set_simd(false);
							basist::astc_dec_dequant_and_upsample_single_plane(blk, ups_sc.data() + kGuard, bw, bh);
							if (!expect_zero_hooks("dequant_and_upsample_single_plane (SIMD OFF)"))
								break;

							if (simd_ok)
							{
								transcoder_internal_reset_astc_dec_simd_calls();
								transcoder_internal_set_simd(true);
								basist::astc_dec_dequant_and_upsample_single_plane(blk, ups_si.data() + kGuard, bw, bh);
								if (!expect_exact_hook(basist::cASTCDecKernelDequantUpsample1P, "dequant_and_upsample_single_plane (SIMD ON)"))
									break;
								deq_up_simd_on_calls++;
							}
							else
							{
								memcpy(ups_si.data() + kGuard, ups_sc.data() + kGuard, npix);
							}

							const bool ups_guards_ok = check_guard_band(ups_sc, npix) && check_guard_band(ups_si, npix);
							if (!ups_guards_ok || (memcmp(ups_sc.data() + kGuard, ups_si.data() + kGuard, npix) != 0))
							{
								case_fail("astc_dec_dequant_and_upsample_single_plane %ux%u idx=%llu mismatch (guards=%d)", bw, bh, (unsigned long long)idx, (int)ups_guards_ok);
								break;
							}

							// Non-ASTC dim check (7x7) on astc_dec_dequant_and_upsample_single_plane: must stay scalar (0 SIMD hooks).
							if ((non_astc_deq_up_checked < 4u) && (blk.m_grid_width <= 7u) && (blk.m_grid_height <= 7u))
							{
								const size_t n77 = 49u;
								std::vector<uint8_t> na_sc(kGuard + n77 + kGuard, 0xA5), na_si(kGuard + n77 + kGuard, 0xA5);
								memset(na_sc.data() + kGuard, 0x5A, n77);
								memset(na_si.data() + kGuard, 0xC3, n77);
								transcoder_internal_reset_astc_dec_simd_calls();
								transcoder_internal_set_simd(false);
								basist::astc_dec_dequant_and_upsample_single_plane(blk, na_sc.data() + kGuard, 7u, 7u);
								if (!expect_zero_hooks("dequant_and_upsample_single_plane non-ASTC 7x7 (SIMD OFF)"))
									break;
								if (simd_ok)
								{
									transcoder_internal_reset_astc_dec_simd_calls();
									transcoder_internal_set_simd(true);
									basist::astc_dec_dequant_and_upsample_single_plane(blk, na_si.data() + kGuard, 7u, 7u);
									if (!expect_zero_hooks("dequant_and_upsample_single_plane non-ASTC 7x7 (SIMD ON)"))
										break;
								}
								else
								{
									memcpy(na_si.data() + kGuard, na_sc.data() + kGuard, n77);
								}
								non_astc_deq_up_checked++;
								if (!check_guard_band(na_sc, n77) || !check_guard_band(na_si, n77) ||
									(memcmp(na_sc.data() + kGuard, na_si.data() + kGuard, n77) != 0))
								{
									case_fail("astc_dec_dequant_and_upsample_single_plane non-ASTC 7x7 mismatch");
									break;
								}
							}

							astc_helpers::log_astc_block blk_pw = blk;
							memset(blk_pw.m_weights, 0xFF, sizeof(blk_pw.m_weights));
							std::vector<uint8_t> ups_tight_sc(ups_sc.begin() + kGuard, ups_sc.begin() + kGuard + npix);
							std::vector<uint8_t> ups_tight_si(ups_si.begin() + kGuard, ups_si.begin() + kGuard + npix);
							std::vector<uint8_t> pw_sc(npix * 4u, 0x5A), pw_si(npix * 4u, 0xA5);
							transcoder_internal_reset_astc_dec_simd_calls();
							transcoder_internal_set_simd(false);
							const bool ok_pw_sc = basist::astc_dec_decode_block_xuastc_ldr(blk_pw, pw_sc.data(), bw, bh, astc_helpers::cDecodeModeSRGB8, ups_tight_sc.data());
							if (!expect_zero_hooks("decode_block pre-upsampled (SIMD OFF)"))
								break;
							bool ok_pw_si = ok_pw_sc;
							if (simd_ok)
							{
								transcoder_internal_reset_astc_dec_simd_calls();
								transcoder_internal_set_simd(true);
								ok_pw_si = basist::astc_dec_decode_block_xuastc_ldr(blk_pw, pw_si.data(), bw, bh, astc_helpers::cDecodeModeSRGB8, ups_tight_si.data());
								if (!expect_exact_hook(basist::cASTCDecKernelDecodeBlock, "decode_block pre-upsampled (SIMD ON)"))
									break;
							}
							else
							{
								memcpy(pw_si.data(), pw_sc.data(), npix * 4u);
							}
							if (!ok_pw_sc || !ok_pw_si ||
								(memcmp(pw_sc.data(), pw_si.data(), npix * 4u) != 0) ||
								(memcmp(pw_si.data(), ref_srgb.data(), npix * 4u) != 0))
							{
								case_fail("astc_dec pre-upsampled %ux%u idx=%llu mismatch (ok sc=%d si=%d)", bw, bh, (unsigned long long)idx, (int)ok_pw_sc, (int)ok_pw_si);
								break;
							}
						}
						else
						{
							std::vector<uint8_t> dummy_w(npix, 0xFE);
							std::vector<uint8_t> dp_sc(npix * 4u, 0x5A), dp_si(npix * 4u, 0xA5);
							transcoder_internal_reset_astc_dec_simd_calls();
							transcoder_internal_set_simd(false);
							const bool ok_dp_sc = basist::astc_dec_decode_block_xuastc_ldr(blk, dp_sc.data(), bw, bh, astc_helpers::cDecodeModeLDR8, dummy_w.data());
							if (!expect_zero_hooks("decode_block dual-plane ignore (SIMD OFF)"))
								break;
							bool ok_dp_si = ok_dp_sc;
							if (simd_ok)
							{
								transcoder_internal_reset_astc_dec_simd_calls();
								transcoder_internal_set_simd(true);
								ok_dp_si = basist::astc_dec_decode_block_xuastc_ldr(blk, dp_si.data(), bw, bh, astc_helpers::cDecodeModeLDR8, dummy_w.data());
								if (!expect_exact_hook(basist::cASTCDecKernelDecodeBlock, "decode_block dual-plane ignore (SIMD ON)"))
									break;
							}
							else
							{
								memcpy(dp_si.data(), dp_sc.data(), npix * 4u);
							}
							if (!ok_dp_sc || !ok_dp_si ||
								(memcmp(dp_sc.data(), dp_si.data(), npix * 4u) != 0) ||
								(memcmp(dp_si.data(), ref_ldr.data(), npix * 4u) != 0))
							{
								case_fail("astc_dec dual-plane ignore %ux%u idx=%llu mismatch (ok sc=%d si=%d)", bw, bh, (unsigned long long)idx, (int)ok_dp_sc, (int)ok_dp_si);
								break;
							}
						}
					}

					// Sub-rect check: verify return status, exact match inside [sx, sx+2) x [sy, sy+2) vs ref_srgb,
					// exact 0xA5 preservation outside the sub-rect (for non-solid blocks; solid blocks fill the whole block),
					// and ZERO SIMD hook calls even with SIMD ON (sub-rects intentionally take scalar path).
					if (!case_failed() && (((idx & 31u) == 0u) || (!tested_nonsolid_subrect && !blk.m_solid_color_flag_ldr)))
					{
						const uint32_t sx = (bw >= 6u) ? 2u : 1u, sy = (bh >= 6u) ? 2u : 1u;
						std::vector<uint8_t> sub_sc(npix * 4u, 0xA5), sub_si(npix * 4u, 0xA5);
						transcoder_internal_reset_astc_dec_simd_calls();
						transcoder_internal_set_simd(false);
						const bool ok_sub_sc = basist::astc_dec_decode_block_xuastc_ldr(blk, sub_sc.data(), bw, bh, astc_helpers::cDecodeModeSRGB8, nullptr, sx, sy, sx + 2u, sy + 2u);
						if (!expect_zero_hooks("decode_block sub-rect (SIMD OFF)"))
							break;

						bool ok_sub_si = ok_sub_sc;
						if (simd_ok)
						{
							transcoder_internal_reset_astc_dec_simd_calls();
							transcoder_internal_set_simd(true);
							ok_sub_si = basist::astc_dec_decode_block_xuastc_ldr(blk, sub_si.data(), bw, bh, astc_helpers::cDecodeModeSRGB8, nullptr, sx, sy, sx + 2u, sy + 2u);
							if (!expect_zero_hooks("decode_block sub-rect (SIMD ON)"))
								break;
						}
						else
						{
							memcpy(sub_si.data(), sub_sc.data(), npix * 4u);
						}
						subrect_checked++;

						bool sub_ok = ok_sub_sc && ok_sub_si && (memcmp(sub_sc.data(), sub_si.data(), npix * 4u) == 0);
						if (sub_ok)
						{
							if (blk.m_solid_color_flag_ldr)
							{
								sub_ok = (memcmp(sub_si.data(), ref_srgb.data(), npix * 4u) == 0);
							}
							else
							{
								tested_nonsolid_subrect = true;
								for (uint32_t y = 0; (y < bh) && sub_ok; y++)
								{
									for (uint32_t x = 0; (x < bw) && sub_ok; x++)
									{
										const size_t po = ((size_t)y * bw + x) * 4u;
										const bool inside = (x >= sx) && (x < sx + 2u) && (y >= sy) && (y < sy + 2u);
										if (inside)
										{
											sub_ok = (memcmp(sub_sc.data() + po, ref_srgb.data() + po, 4u) == 0) &&
												(memcmp(sub_si.data() + po, ref_srgb.data() + po, 4u) == 0);
										}
										else
										{
											for (size_t c = 0; c < 4u; c++)
												if ((sub_sc[po + c] != 0xA5u) || (sub_si[po + c] != 0xA5u))
													sub_ok = false;
										}
									}
								}
							}
						}
						if (!sub_ok)
						{
							case_fail("astc_dec sub-rect %ux%u idx=%llu mismatch or outside-rect write (ok sc=%d si=%d solid=%d)",
								bw, bh, (unsigned long long)idx, (int)ok_sub_sc, (int)ok_sub_si, (int)blk.m_solid_color_flag_ldr);
							break;
						}
					}

					// Defensive-guard checks on astc_dec_decode_block_xuastc_ldr():
					// (a) explicit full bounds (0, 0, bw, bh) must match (0, 0, 0, 0) and fire cASTCDecKernelDecodeBlock on SIMD builds;
					// (b) partial-zero bounds (0, 0, 0, 2) and (0, 0, 2, 0) must stay scalar (0 SIMD hooks), match scalar, and never write OOB;
					// (c) non-ASTC block dim 7x7 (Release only: basisu_astc_helpers.h:3853 BASIST_ASSERTs is_valid_block_size in Debug)
					//     must stay scalar (0 SIMD hooks) and match scalar bit-for-bit with intact guards.
					if (!case_failed() && (idx == 0u || (!blk.m_solid_color_flag_ldr && (explicit_full_bounds_checked < 14u))))
					{
						// (a) Explicit full bounds (0, 0, bw, bh)
						std::vector<uint8_t> fb_sc(kGuard + npix * 4u + kGuard, 0xA5);
						std::vector<uint8_t> fb_si(kGuard + npix * 4u + kGuard, 0xA5);
						memset(fb_sc.data() + kGuard, 0x5A, npix * 4u);
						memset(fb_si.data() + kGuard, 0xC3, npix * 4u);
						transcoder_internal_reset_astc_dec_simd_calls();
						transcoder_internal_set_simd(false);
						const bool ok_fb_sc = basist::astc_dec_decode_block_xuastc_ldr(blk, fb_sc.data() + kGuard, bw, bh, astc_helpers::cDecodeModeSRGB8, nullptr, 0u, 0u, bw, bh);
						if (!expect_zero_hooks("decode_block explicit full bounds (SIMD OFF)"))
							break;
						bool ok_fb_si = ok_fb_sc;
						if (simd_ok)
						{
							transcoder_internal_reset_astc_dec_simd_calls();
							transcoder_internal_set_simd(true);
							ok_fb_si = basist::astc_dec_decode_block_xuastc_ldr(blk, fb_si.data() + kGuard, bw, bh, astc_helpers::cDecodeModeSRGB8, nullptr, 0u, 0u, bw, bh);
							if (!expect_exact_hook(basist::cASTCDecKernelDecodeBlock, "decode_block explicit full bounds (SIMD ON)"))
								break;
						}
						else
						{
							memcpy(fb_si.data() + kGuard, fb_sc.data() + kGuard, npix * 4u);
						}
						explicit_full_bounds_checked++;
						if (!ok_fb_sc || !ok_fb_si || !check_guard_band(fb_sc, npix * 4u) || !check_guard_band(fb_si, npix * 4u) ||
							(memcmp(fb_sc.data() + kGuard, ref_srgb.data(), npix * 4u) != 0) ||
							(memcmp(fb_si.data() + kGuard, ref_srgb.data(), npix * 4u) != 0))
						{
							case_fail("astc_dec explicit full bounds (0,0,%u,%u) idx=%llu mismatch or guard violation", bw, bh, (unsigned long long)idx);
							break;
						}

						// (b) Partial-zero bounds: (0, 0, 0, 2) => [0..bw) x [0..2), and (0, 0, 2, 0) => [0..2) x [0..bh)
						for (uint32_t pz = 0; (pz < 2u) && (!case_failed()); pz++)
						{
							const uint32_t ex = (pz == 0u) ? 0u : 2u;
							const uint32_t ey = (pz == 0u) ? 2u : 0u;
							const uint32_t eff_ex = ex ? ex : bw;
							const uint32_t eff_ey = ey ? ey : bh;
							std::vector<uint8_t> pz_sc(kGuard + npix * 4u + kGuard, 0xA5);
							std::vector<uint8_t> pz_si(kGuard + npix * 4u + kGuard, 0xA5);
							transcoder_internal_reset_astc_dec_simd_calls();
							transcoder_internal_set_simd(false);
							const bool ok_pz_sc = basist::astc_dec_decode_block_xuastc_ldr(blk, pz_sc.data() + kGuard, bw, bh, astc_helpers::cDecodeModeSRGB8, nullptr, 0u, 0u, ex, ey);
							if (!expect_zero_hooks("decode_block partial-zero bounds (SIMD OFF)"))
								break;
							bool ok_pz_si = ok_pz_sc;
							if (simd_ok)
							{
								transcoder_internal_reset_astc_dec_simd_calls();
								transcoder_internal_set_simd(true);
								ok_pz_si = basist::astc_dec_decode_block_xuastc_ldr(blk, pz_si.data() + kGuard, bw, bh, astc_helpers::cDecodeModeSRGB8, nullptr, 0u, 0u, ex, ey);
								if (!expect_zero_hooks("decode_block partial-zero bounds (SIMD ON)"))
									break;
							}
							else
							{
								memcpy(pz_si.data() + kGuard, pz_sc.data() + kGuard, npix * 4u);
							}
							partial_zero_bounds_checked++;
							bool pz_ok = ok_pz_sc && ok_pz_si && check_guard_band(pz_sc, npix * 4u) && check_guard_band(pz_si, npix * 4u) &&
								(memcmp(pz_sc.data() + kGuard, pz_si.data() + kGuard, npix * 4u) == 0);
							if (pz_ok)
							{
								if (blk.m_solid_color_flag_ldr)
								{
									pz_ok = (memcmp(pz_si.data() + kGuard, ref_srgb.data(), npix * 4u) == 0);
								}
								else
								{
									for (uint32_t y = 0; (y < bh) && pz_ok; y++)
									{
										for (uint32_t x = 0; (x < bw) && pz_ok; x++)
										{
											const size_t po = ((size_t)y * bw + x) * 4u;
											if ((x < eff_ex) && (y < eff_ey))
												pz_ok = (memcmp(pz_si.data() + kGuard + po, ref_srgb.data() + po, 4u) == 0);
											else
												for (size_t c = 0; c < 4u; c++)
													if (pz_si[kGuard + po + c] != 0xA5u)
														pz_ok = false;
										}
									}
								}
							}
							if (!pz_ok)
							{
								case_fail("astc_dec partial-zero bounds (0,0,%u,%u) %ux%u idx=%llu mismatch or OOB write",
									ex, ey, bw, bh, (unsigned long long)idx);
								break;
							}
						}
					}

					// (c) Non-ASTC block dim 7x7 on astc_dec_decode_block_xuastc_ldr() (Release only: Debug BASIST_ASSERTs is_valid_block_size(7, 7)).
					if (!case_failed() && g_release && (non_astc_dec_checked < 4u) &&
						(blk.m_solid_color_flag_ldr || ((blk.m_grid_width <= 7u) && (blk.m_grid_height <= 7u))))
					{
						const size_t n77_bytes = 49u * 4u;
						std::vector<uint8_t> d77_sc(kGuard + n77_bytes + kGuard, 0xA5);
						std::vector<uint8_t> d77_si(kGuard + n77_bytes + kGuard, 0xA5);
						memset(d77_sc.data() + kGuard, 0x5A, n77_bytes);
						memset(d77_si.data() + kGuard, 0xC3, n77_bytes);
						transcoder_internal_reset_astc_dec_simd_calls();
						transcoder_internal_set_simd(false);
						const bool ok_77_sc = basist::astc_dec_decode_block_xuastc_ldr(blk, d77_sc.data() + kGuard, 7u, 7u, astc_helpers::cDecodeModeSRGB8);
						if (!expect_zero_hooks("decode_block non-ASTC 7x7 (SIMD OFF)"))
							break;
						bool ok_77_si = ok_77_sc;
						if (simd_ok)
						{
							transcoder_internal_reset_astc_dec_simd_calls();
							transcoder_internal_set_simd(true);
							ok_77_si = basist::astc_dec_decode_block_xuastc_ldr(blk, d77_si.data() + kGuard, 7u, 7u, astc_helpers::cDecodeModeSRGB8);
							if (!expect_zero_hooks("decode_block non-ASTC 7x7 (SIMD ON)"))
								break;
						}
						else
						{
							memcpy(d77_si.data() + kGuard, d77_sc.data() + kGuard, n77_bytes);
						}
						non_astc_dec_checked++;
						if (!ok_77_sc || !ok_77_si || !check_guard_band(d77_sc, n77_bytes) || !check_guard_band(d77_si, n77_bytes) ||
							(memcmp(d77_sc.data() + kGuard, d77_si.data() + kGuard, n77_bytes) != 0))
						{
							case_fail("astc_dec_decode_block_xuastc_ldr non-ASTC 7x7 mismatch or guard violation");
							break;
						}
					}
				}
			}

			if (!case_failed())
			{
				if (simd_ok && ((up_simd_on_calls == 0u) || (deq_up_simd_on_calls == 0u) || (dec_simd_on_calls == 0u)))
					case_fail("simd/astc_dec_exact: expected nonzero SIMD kernel counts (upsample=%llu, deq_up_1p=%llu, decode=%llu)",
						(unsigned long long)up_simd_on_calls, (unsigned long long)deq_up_simd_on_calls, (unsigned long long)dec_simd_on_calls);
				if ((equal_grid_checked == 0u) || (non_astc_up_checked == 0u) || (non_astc_deq_up_checked == 0u) ||
					(subrect_checked == 0u) || (explicit_full_bounds_checked == 0u) || (partial_zero_bounds_checked == 0u) ||
					(g_release && (non_astc_dec_checked == 0u)))
					case_fail("simd/astc_dec_exact: expected nonzero ineligible/guard checks (eq=%llu non_astc_up=%llu non_astc_deq=%llu non_astc_dec=%llu subrect=%llu full=%llu pz=%llu)",
						(unsigned long long)equal_grid_checked, (unsigned long long)non_astc_up_checked,
						(unsigned long long)non_astc_deq_up_checked, (unsigned long long)non_astc_dec_checked,
						(unsigned long long)subrect_checked, (unsigned long long)explicit_full_bounds_checked,
						(unsigned long long)partial_zero_bounds_checked);
			}
#else
			case_skip("BASISD_SUPPORT_XUASTC=0");
#endif
			case_end();
		}

		// simd/astc_helpers_unaligned: explicitly exercise every alignment-hardened function and branch in
		// transcoder/basisu_astc_helpers.h (write_error_block, decode_block solid LDR/HDR and non-solid LDR/HDR/mixed,
		// decode_block_xuastc_ldr solid LDR including 4-pixel unrolled + tail loops) at aligned (0) and unaligned
		// (1, 2, 3) byte offsets with pre/post guard bands, asserting exact byte-for-byte expected pixel output.
		if (case_begin("simd/astc_helpers_unaligned"))
		{
			const size_t kGuard = 16u;
			const uint8_t kGuardByte = 0xA5u;
			const uint32_t kErrRGBA = 0xFFFF00FFu;
			const uint32_t kErrRGB9E5 = astc_helpers::pack_rgb9e5(1.0f, 0.0f, 1.0f);

			auto make_guard_buf = [&](size_t payload_bytes, size_t align_off) -> std::vector<uint8_t>
			{
				std::vector<uint8_t> buf(kGuard + 4u + payload_bytes + kGuard, kGuardByte);
				memset(buf.data() + kGuard + align_off, 0x5Au, payload_bytes);
				return buf;
			};

			auto check_guards = [&](const std::vector<uint8_t>& buf, size_t payload_bytes, size_t align_off) -> bool
			{
				const size_t start = kGuard + align_off;
				for (size_t i = 0; i < start; i++)
					if (buf[i] != kGuardByte)
						return false;
				for (size_t i = start + payload_bytes; i < buf.size(); i++)
					if (buf[i] != kGuardByte)
						return false;
				return true;
			};

			auto check_repeated_bytes = [](const uint8_t* p, uint32_t count, const void* elem, size_t elem_size) -> bool
			{
				for (uint32_t i = 0; i < count; i++)
					if (memcmp(p + (size_t)i * elem_size, elem, elem_size) != 0)
						return false;
				return true;
			};

			// All 14 ASTC 2D block sizes (covering npix % 4 == 0, 1 (5x5=25), and 2 (6x5=30, 10x5=50) so both 4-pixel unrolled and tail loops run).
			static const uint32_t kSizes[14][2] = {
				{ 4u, 4u }, { 5u, 4u }, { 5u, 5u }, { 6u, 5u }, { 6u, 6u }, { 8u, 5u }, { 8u, 6u },
				{ 10u, 5u }, { 10u, 6u }, { 8u, 8u }, { 10u, 8u }, { 10u, 10u }, { 12u, 10u }, { 12u, 12u }
			};

			for (uint32_t si = 0; (si < 14u) && (!case_failed()); si++)
			{
				const uint32_t bw = kSizes[si][0], bh = kSizes[si][1];
				const uint32_t npix = bw * bh;
				const size_t bytes32 = (size_t)npix * sizeof(uint32_t);
				const size_t bytes64 = (size_t)npix * sizeof(basist::half_float) * 4u;

				// 1. write_error_block() via decode_block(m_error_flag=true) for RGB9E5, LDR8, SRGB8, HDR16
				{
					astc_helpers::log_astc_block err_blk;
					err_blk.clear();
					err_blk.m_error_flag = true;

					const astc_helpers::decode_mode modes[4] = {
						astc_helpers::cDecodeModeRGB9E5,
						astc_helpers::cDecodeModeLDR8,
						astc_helpers::cDecodeModeSRGB8,
						astc_helpers::cDecodeModeHDR16
					};
					for (int mi = 0; (mi < 4) && (!case_failed()); mi++)
					{
						const astc_helpers::decode_mode mode = modes[mi];
						const size_t nbytes = (mode == astc_helpers::cDecodeModeHDR16) ? bytes64 : bytes32;
						for (size_t align_off = 0; (align_off < 4u) && (!case_failed()); align_off++)
						{
							std::vector<uint8_t> buf = make_guard_buf(nbytes, align_off);
							const bool ok = astc_helpers::decode_block(err_blk, buf.data() + kGuard + align_off, bw, bh, mode);
							bool match = (!ok) && check_guards(buf, nbytes, align_off);
							if (match)
							{
								const uint8_t* p = buf.data() + kGuard + align_off;
								if (mode == astc_helpers::cDecodeModeHDR16)
								{
									for (size_t k = 0; k < nbytes; k++)
										if (p[k] != 0xFFu)
											match = false;
								}
								else if (mode == astc_helpers::cDecodeModeRGB9E5)
								{
									match = check_repeated_bytes(p, npix, &kErrRGB9E5, sizeof(uint32_t));
								}
								else
								{
									match = check_repeated_bytes(p, npix, &kErrRGBA, sizeof(uint32_t));
								}
							}
							if (!match)
								case_fail("write_error_block %ux%u mode=%d align=%zu failed", bw, bh, (int)mode, align_off);
						}
					}
				}

				// 2. decode_block() solid LDR: HDR16, RGB9E5, LDR8, SRGB8
				if (!case_failed())
				{
					astc_helpers::log_astc_block solid_ldr;
					solid_ldr.clear();
					solid_ldr.m_solid_color_flag_ldr = true;
					solid_ldr.m_solid_color[0] = 0xFFFFu;
					solid_ldr.m_solid_color[1] = 0x8000u;
					solid_ldr.m_solid_color[2] = 0x1234u;
					solid_ldr.m_solid_color[3] = 0xABCDu;

					basist::half_float exp_h[4];
					for (uint32_t c = 0; c < 4u; c++)
						exp_h[c] = (solid_ldr.m_solid_color[c] == 0xFFFFu) ? (basist::half_float)0x3C00u : astc_helpers::float_to_half((float)solid_ldr.m_solid_color[c] * (1.0f / 65536.0f), true);

					const float er = 1.0f;
					const float eg = (float)solid_ldr.m_solid_color[1] * (1.0f / 65536.0f);
					const float eb = (float)solid_ldr.m_solid_color[2] * (1.0f / 65536.0f);
					const uint32_t exp_9e5 = astc_helpers::pack_rgb9e5(er, eg, eb);
					const uint8_t exp_rgba[4] = {
						(uint8_t)(solid_ldr.m_solid_color[0] >> 8),
						(uint8_t)(solid_ldr.m_solid_color[1] >> 8),
						(uint8_t)(solid_ldr.m_solid_color[2] >> 8),
						(uint8_t)(solid_ldr.m_solid_color[3] >> 8)
					};

					const astc_helpers::decode_mode modes[4] = {
						astc_helpers::cDecodeModeHDR16,
						astc_helpers::cDecodeModeRGB9E5,
						astc_helpers::cDecodeModeLDR8,
						astc_helpers::cDecodeModeSRGB8
					};
					for (int mi = 0; (mi < 4) && (!case_failed()); mi++)
					{
						const astc_helpers::decode_mode mode = modes[mi];
						const size_t nbytes = (mode == astc_helpers::cDecodeModeHDR16) ? bytes64 : bytes32;
						for (size_t align_off = 0; (align_off < 4u) && (!case_failed()); align_off++)
						{
							std::vector<uint8_t> buf = make_guard_buf(nbytes, align_off);
							const bool ok = astc_helpers::decode_block(solid_ldr, buf.data() + kGuard + align_off, bw, bh, mode);
							const uint8_t* p = buf.data() + kGuard + align_off;
							bool match = ok && check_guards(buf, nbytes, align_off);
							if (match)
							{
								if (mode == astc_helpers::cDecodeModeHDR16)
									match = check_repeated_bytes(p, npix, exp_h, sizeof(exp_h));
								else if (mode == astc_helpers::cDecodeModeRGB9E5)
									match = check_repeated_bytes(p, npix, &exp_9e5, sizeof(uint32_t));
								else
									match = check_repeated_bytes(p, npix, exp_rgba, sizeof(exp_rgba));
							}
							if (!match)
								case_fail("decode_block solid LDR %ux%u mode=%d align=%zu failed", bw, bh, (int)mode, align_off);
						}
					}

					// 2b. decode_block_xuastc_ldr() solid LDR (direct + SIMD OFF + SIMD ON) covering 4-pixel unrolled + tail loops
					for (int dm = 0; (dm < 2) && (!case_failed()); dm++)
					{
						const astc_helpers::decode_mode mode = (dm == 0) ? astc_helpers::cDecodeModeLDR8 : astc_helpers::cDecodeModeSRGB8;
						for (size_t align_off = 0; (align_off < 4u) && (!case_failed()); align_off++)
						{
							std::vector<uint8_t> buf_direct = make_guard_buf(bytes32, align_off);
							const bool ok_direct = astc_helpers::decode_block_xuastc_ldr(solid_ldr, buf_direct.data() + kGuard + align_off, bw, bh, mode);
							if (!ok_direct || !check_guards(buf_direct, bytes32, align_off) ||
								!check_repeated_bytes(buf_direct.data() + kGuard + align_off, npix, exp_rgba, sizeof(exp_rgba)))
							{
								case_fail("decode_block_xuastc_ldr direct solid LDR %ux%u mode=%d align=%zu failed", bw, bh, (int)mode, align_off);
								break;
							}
#if BASISD_SUPPORT_XUASTC
							const bool prev_simd = basist::basisu_transcoder_is_simd_enabled();
							for (int use_simd = 0; (use_simd < 2) && (!case_failed()); use_simd++)
							{
								std::vector<uint8_t> buf_disp = make_guard_buf(bytes32, align_off);
								transcoder_internal_set_simd(use_simd != 0);
								const bool ok_disp = basist::astc_dec_decode_block_xuastc_ldr(solid_ldr, buf_disp.data() + kGuard + align_off, bw, bh, mode);
								if (!ok_disp || !check_guards(buf_disp, bytes32, align_off) ||
									!check_repeated_bytes(buf_disp.data() + kGuard + align_off, npix, exp_rgba, sizeof(exp_rgba)))
								{
									case_fail("astc_dec_decode_block_xuastc_ldr solid LDR %ux%u simd=%d mode=%d align=%zu failed", bw, bh, use_simd, (int)mode, align_off);
									break;
								}
							}
							transcoder_internal_set_simd(prev_simd);
#endif
						}
					}
				}

				// 3. decode_block() solid HDR: HDR16, RGB9E5, and LDR8 error fallback (-> write_error_block)
				if (!case_failed())
				{
					astc_helpers::log_astc_block solid_hdr;
					solid_hdr.clear();
					solid_hdr.m_solid_color_flag_hdr = true;
					solid_hdr.m_solid_color[0] = 0x3C00u; // 1.0
					solid_hdr.m_solid_color[1] = 0x4000u; // 2.0
					solid_hdr.m_solid_color[2] = 0x3800u; // 0.5
					solid_hdr.m_solid_color[3] = 0x3C00u; // 1.0

					const uint32_t exp_9e5 = astc_helpers::pack_rgb9e5(
						astc_helpers::half_to_float(solid_hdr.m_solid_color[0]),
						astc_helpers::half_to_float(solid_hdr.m_solid_color[1]),
						astc_helpers::half_to_float(solid_hdr.m_solid_color[2]));

					const astc_helpers::decode_mode modes[3] = {
						astc_helpers::cDecodeModeHDR16,
						astc_helpers::cDecodeModeRGB9E5,
						astc_helpers::cDecodeModeLDR8
					};
					for (int mi = 0; (mi < 3) && (!case_failed()); mi++)
					{
						const astc_helpers::decode_mode mode = modes[mi];
						const size_t nbytes = (mode == astc_helpers::cDecodeModeHDR16) ? bytes64 : bytes32;
						for (size_t align_off = 0; (align_off < 4u) && (!case_failed()); align_off++)
						{
							std::vector<uint8_t> buf = make_guard_buf(nbytes, align_off);
							const bool ok = astc_helpers::decode_block(solid_hdr, buf.data() + kGuard + align_off, bw, bh, mode);
							const uint8_t* p = buf.data() + kGuard + align_off;
							bool match = check_guards(buf, nbytes, align_off);
							if (mode == astc_helpers::cDecodeModeHDR16)
								match = match && ok && check_repeated_bytes(p, npix, solid_hdr.m_solid_color, sizeof(basist::half_float) * 4u);
							else if (mode == astc_helpers::cDecodeModeRGB9E5)
								match = match && ok && check_repeated_bytes(p, npix, &exp_9e5, sizeof(uint32_t));
							else
								match = match && (!ok) && check_repeated_bytes(p, npix, &kErrRGBA, sizeof(uint32_t));
							if (!match)
								case_fail("decode_block solid HDR %ux%u mode=%d align=%zu failed", bw, bh, (int)mode, align_off);
						}
					}
				}

				// 4. decode_block() non-solid LDR block: RGB9E5, HDR16, LDR8, SRGB8
				if (!case_failed())
				{
					astc_helpers::log_astc_block ldr_blk;
					ldr_blk.clear();
					ldr_blk.m_grid_width = 2u;
					ldr_blk.m_grid_height = 2u;
					ldr_blk.m_weight_ise_range = 8u;   // 16 levels [0..15]
					ldr_blk.m_endpoint_ise_range = 20u; // 256 levels [0..255]
					ldr_blk.m_num_partitions = 1u;
					ldr_blk.m_color_endpoint_modes[0] = astc_helpers::CEM_LDR_RGBA_DIRECT;
					const uint8_t ep[8] = { 10u, 220u, 40u, 180u, 70u, 240u, 128u, 255u };
					memcpy(ldr_blk.m_endpoints, ep, sizeof(ep));
					ldr_blk.m_weights[0] = 0u;
					ldr_blk.m_weights[1] = 5u;
					ldr_blk.m_weights[2] = 10u;
					ldr_blk.m_weights[3] = 15u;

					const astc_helpers::decode_mode modes[4] = {
						astc_helpers::cDecodeModeRGB9E5,
						astc_helpers::cDecodeModeHDR16,
						astc_helpers::cDecodeModeLDR8,
						astc_helpers::cDecodeModeSRGB8
					};
					for (int mi = 0; (mi < 4) && (!case_failed()); mi++)
					{
						const astc_helpers::decode_mode mode = modes[mi];
						const size_t nbytes = (mode == astc_helpers::cDecodeModeHDR16) ? bytes64 : bytes32;
						std::vector<uint8_t> ref_buf;
						for (size_t align_off = 0; (align_off < 4u) && (!case_failed()); align_off++)
						{
							std::vector<uint8_t> buf = make_guard_buf(nbytes, align_off);
							const bool ok = astc_helpers::decode_block(ldr_blk, buf.data() + kGuard + align_off, bw, bh, mode);
							bool match = ok && check_guards(buf, nbytes, align_off);
							if (match)
							{
								if (align_off == 0u)
								{
									ref_buf.assign(buf.begin() + (ptrdiff_t)kGuard, buf.begin() + (ptrdiff_t)(kGuard + nbytes));
									// Ensure pixels are non-constant (gradient actually decoded)
									const size_t px_sz = (mode == astc_helpers::cDecodeModeHDR16) ? (sizeof(basist::half_float) * 4u) : sizeof(uint32_t);
									if (memcmp(ref_buf.data(), ref_buf.data() + (size_t)(npix - 1u) * px_sz, px_sz) == 0)
										match = false;
								}
								else
								{
									match = (memcmp(buf.data() + kGuard + align_off, ref_buf.data(), nbytes) == 0);
								}
							}
							if (!match)
								case_fail("decode_block non-solid LDR %ux%u mode=%d align=%zu failed", bw, bh, (int)mode, align_off);
						}
					}
				}

				// 5. decode_block() non-solid HDR block (CEM_HDR_RGB): RGB9E5, HDR16, and LDR8/SRGB8 HDR-in-LDR error pixel path
				if (!case_failed())
				{
					astc_helpers::log_astc_block hdr_blk;
					hdr_blk.clear();
					hdr_blk.m_grid_width = 2u;
					hdr_blk.m_grid_height = 2u;
					hdr_blk.m_weight_ise_range = 8u;
					hdr_blk.m_endpoint_ise_range = 20u;
					hdr_blk.m_num_partitions = 1u;
					hdr_blk.m_color_endpoint_modes[0] = astc_helpers::CEM_HDR_RGB; // 6 endpoint values
					const uint8_t ep[6] = { 120u, 140u, 100u, 160u, 80u, 180u };
					memcpy(hdr_blk.m_endpoints, ep, sizeof(ep));
					hdr_blk.m_weights[0] = 0u;
					hdr_blk.m_weights[1] = 5u;
					hdr_blk.m_weights[2] = 10u;
					hdr_blk.m_weights[3] = 15u;

					const astc_helpers::decode_mode modes[4] = {
						astc_helpers::cDecodeModeRGB9E5,
						astc_helpers::cDecodeModeHDR16,
						astc_helpers::cDecodeModeLDR8,
						astc_helpers::cDecodeModeSRGB8
					};
					for (int mi = 0; (mi < 4) && (!case_failed()); mi++)
					{
						const astc_helpers::decode_mode mode = modes[mi];
						const size_t nbytes = (mode == astc_helpers::cDecodeModeHDR16) ? bytes64 : bytes32;
						const bool expect_ok = (mode == astc_helpers::cDecodeModeRGB9E5) || (mode == astc_helpers::cDecodeModeHDR16);
						std::vector<uint8_t> ref_buf;
						for (size_t align_off = 0; (align_off < 4u) && (!case_failed()); align_off++)
						{
							std::vector<uint8_t> buf = make_guard_buf(nbytes, align_off);
							const bool ok = astc_helpers::decode_block(hdr_blk, buf.data() + kGuard + align_off, bw, bh, mode);
							const uint8_t* p = buf.data() + kGuard + align_off;
							bool match = (ok == expect_ok) && check_guards(buf, nbytes, align_off);
							if (match)
							{
								if (!expect_ok)
								{
									match = check_repeated_bytes(p, npix, &kErrRGBA, sizeof(uint32_t));
								}
								else if (align_off == 0u)
								{
									ref_buf.assign(p, p + nbytes);
									// Ensure pixels are non-constant (gradient actually decoded)
									const size_t px_sz = (mode == astc_helpers::cDecodeModeHDR16) ? (sizeof(basist::half_float) * 4u) : sizeof(uint32_t);
									if (memcmp(ref_buf.data(), ref_buf.data() + (size_t)(npix - 1u) * px_sz, px_sz) == 0)
										match = false;
								}
								else
								{
									match = (memcmp(p, ref_buf.data(), nbytes) == 0);
								}
							}
							if (!match)
								case_fail("decode_block non-solid HDR %ux%u mode=%d align=%zu failed", bw, bh, (int)mode, align_off);
						}
					}
				}

				// 6. decode_block() 2-partition mixed LDR+HDR block in LDR8 mode: verifies per-texel HDR-in-LDR error pixel store mixed with valid LDR texels
				if (!case_failed())
				{
					astc_helpers::log_astc_block mix_blk;
					mix_blk.clear();
					mix_blk.m_grid_width = 2u;
					mix_blk.m_grid_height = 2u;
					mix_blk.m_weight_ise_range = 8u;
					mix_blk.m_endpoint_ise_range = 20u;
					mix_blk.m_num_partitions = 2u;
					mix_blk.m_partition_id = 1u;
					mix_blk.m_color_endpoint_modes[0] = astc_helpers::CEM_LDR_RGBA_DIRECT; // 8 endpoint values
					mix_blk.m_color_endpoint_modes[1] = astc_helpers::CEM_HDR_RGB;         // 6 endpoint values
					const uint8_t ep[14] = { 20u, 200u, 30u, 210u, 40u, 220u, 255u, 255u, 100u, 120u, 110u, 130u, 90u, 140u };
					memcpy(mix_blk.m_endpoints, ep, sizeof(ep));
					mix_blk.m_weights[0] = 0u;
					mix_blk.m_weights[1] = 5u;
					mix_blk.m_weights[2] = 10u;
					mix_blk.m_weights[3] = 15u;

					std::vector<uint8_t> ref_buf;
					for (size_t align_off = 0; (align_off < 4u) && (!case_failed()); align_off++)
					{
						std::vector<uint8_t> buf = make_guard_buf(bytes32, align_off);
						const bool ok = astc_helpers::decode_block(mix_blk, buf.data() + kGuard + align_off, bw, bh, astc_helpers::cDecodeModeLDR8);
						const uint8_t* p = buf.data() + kGuard + align_off;
						bool match = (!ok) && check_guards(buf, bytes32, align_off);
						if (match)
						{
							uint32_t err_count = 0u, ldr_count = 0u;
							for (uint32_t i = 0; i < npix; i++)
							{
								uint32_t px = 0;
								memcpy(&px, p + (size_t)i * sizeof(uint32_t), sizeof(uint32_t));
								if (px == kErrRGBA)
									err_count++;
								else
									ldr_count++;
							}
							if ((err_count == 0u) || (ldr_count == 0u))
								match = false;
							if (align_off == 0u)
								ref_buf.assign(p, p + bytes32);
							else if (memcmp(p, ref_buf.data(), bytes32) != 0)
								match = false;
						}
						if (!match)
							case_fail("decode_block mixed LDR+HDR %ux%u align=%zu failed", bw, bh, align_off);
					}
				}
			}

			case_end();
		}

		// simd/deblock_exact: verify bit-exact equality of xuastc_deblock_filter() and xuastc_deblock_filter_banded()
		// against xuastc_deblock_filter_scalar() and xuastc_deblock_filter_banded_scalar() across edge/empty/wide
		// dimensions (including crossing kDeblockStackMaxW=512), all 14 ASTC + 5 edge block sizes, all 4 modes
		// (serial OOP/IP, banded OOP/IP with multi-threaded job pool and nullptr pool), randomized images up to
		// 1024x1024, backend/hook dispatch verification, and direct row/band guard-byte OOB checks.
		if (case_begin("simd/deblock_exact"))
		{
#if BASISD_SUPPORT_XUASTC
			const basist::deblock_simd_backend expected_backend = (basist::deblock_simd_backend)deblock_internal_expected_backend();
			const bool has_deblock_simd = (expected_backend != basist::cDeblockScalar);

			auto img_equal = [](const basisu::vector2D<color32>& a, const basisu::vector2D<color32>& b) -> bool
			{
				if ((a.get_width() != b.get_width()) || (a.get_height() != b.get_height()))
					return false;
				const size_t nbytes = (size_t)a.get_width() * (size_t)a.get_height() * sizeof(color32);
				return (nbytes == 0u) || (memcmp(a.get_ptr(), b.get_ptr(), nbytes) == 0);
			};

			uint64_t rng = 0xDEB10C51AD00001ULL ^ (uint64_t)g_opts.m_seed;
			auto next64 = [&rng]() -> uint64_t {
				uint64_t z = (rng += 0x9E3779B97F4A7C15ULL);
				z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
				z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
				return z ^ (z >> 31);
			};

			auto fill_image = [&](basisu::vector2D<color32>& img, uint32_t W, uint32_t H, uint32_t pattern)
			{
				img.resize(W, H);
				if ((W == 0u) || (H == 0u))
					return;
				color32* p = img.get_ptr();
				const size_t npix = (size_t)W * (size_t)H;
				if ((pattern & 3u) == 0u)
				{
					// Uniform pseudo-random RGBA
					uint8_t* pb = reinterpret_cast<uint8_t*>(p);
					const size_t nbytes = npix * 4u;
					size_t i = 0;
					for (; i + 8u <= nbytes; i += 8u)
					{
						const uint64_t v = next64();
						memcpy(pb + i, &v, 8u);
					}
					for (; i < nbytes; i++)
						pb[i] = (uint8_t)(next64() & 255u);
				}
				else if ((pattern & 3u) == 1u)
				{
					// Extreme boundary values stressing rounding transitions (0, 1, 2, 127, 128, 253, 254, 255)
					static const uint8_t s_ext[8] = { 0u, 1u, 2u, 127u, 128u, 253u, 254u, 255u };
					for (size_t i = 0; i < npix; i++)
					{
						const uint64_t v = next64();
						p[i].set(s_ext[v & 7u], s_ext[(v >> 3) & 7u], s_ext[(v >> 6) & 7u], s_ext[(v >> 9) & 7u]);
					}
				}
				else if ((pattern & 3u) == 2u)
				{
					// High-contrast checkerboard + seam stress
					for (uint32_t y = 0; y < H; y++)
					{
						for (uint32_t x = 0; x < W; x++)
						{
							const uint8_t c0 = ((x ^ y) & 1u) ? 255u : 0u;
							const uint8_t c1 = (uint8_t)((x * 37u + y * 91u) & 255u);
							p[(size_t)y * W + x].set(c0, (uint8_t)(255u - c0), c1, (uint8_t)((x + y) & 1u ? 254u : 1u));
						}
					}
				}
				else
				{
					// Smooth gradient with occasional spikes
					const uint64_t salt = next64();
					for (uint32_t y = 0; y < H; y++)
					{
						for (uint32_t x = 0; x < W; x++)
						{
							const uint32_t h = (uint32_t)((x * 17u + y * 53u + (uint32_t)salt) & 255u);
							p[(size_t)y * W + x].set(
								(uint8_t)((x + y) & 255u),
								(uint8_t)h,
								(uint8_t)(255u - ((x * 3u) & 255u)),
								(uint8_t)((y * 7u) & 255u));
						}
					}
				}
			};

			basisu::job_pool jp(4);
			counting_pool pool(jp);
			uint64_t banded_oop_pool_tasks = 0u;
			uint64_t banded_ip_pool_tasks = 0u;

			auto verify_case = [&](uint32_t W, uint32_t H, uint32_t fbw, uint32_t fbh, uint32_t block_rows_per_band, uint32_t pattern, bool check_banded_scalar) -> bool
			{
				basisu::vector2D<color32> src;
				fill_image(src, W, H, pattern);
				const basisu::vector2D<color32> src_copy = src;

				// Golden scalar reference
				basisu::vector2D<color32> ref_serial;
				if (!basist::xuastc_deblock_filter_scalar(fbw, fbh, src, ref_serial))
				{
					case_fail("simd/deblock_exact: xuastc_deblock_filter_scalar failed (%ux%u blk %ux%u)", W, H, fbw, fbh);
					return false;
				}
				if (check_banded_scalar)
				{
					basisu::vector2D<color32> ref_banded_oop, ref_banded_ip = src;
					if (!basist::xuastc_deblock_filter_banded_scalar(fbw, fbh, src, ref_banded_oop, &pool, block_rows_per_band) ||
						!basist::xuastc_deblock_filter_banded_scalar(fbw, fbh, ref_banded_ip, ref_banded_ip, nullptr, block_rows_per_band) ||
						!img_equal(ref_banded_oop, ref_serial) || !img_equal(ref_banded_ip, ref_serial))
					{
						case_fail("simd/deblock_exact: banded scalar self-consistency mismatch (%ux%u blk %ux%u brpb=%u)", W, H, fbw, fbh, block_rows_per_band);
						return false;
					}
				}

				// 1. Serial OOP (pre-populate target with mismatched sentinel image to verify full overwrite)
				{
					basisu::vector2D<color32> dst(3u, 3u);
					memset(dst.get_ptr(), 0xA5, 3u * 3u * sizeof(color32));
					if (!basist::xuastc_deblock_filter(fbw, fbh, src, dst) || !img_equal(dst, ref_serial) || !img_equal(src, src_copy))
					{
						case_fail("simd/deblock_exact: serial OOP mismatch (%ux%u blk %ux%u)", W, H, fbw, fbh);
						return false;
					}
				}

				// 2. Serial IP
				{
					basisu::vector2D<color32> ip = src;
					if (!basist::xuastc_deblock_filter(fbw, fbh, ip, ip) || !img_equal(ip, ref_serial))
					{
						case_fail("simd/deblock_exact: serial IP mismatch (%ux%u blk %ux%u)", W, H, fbw, fbh);
						return false;
					}
				}

				// 3. Banded OOP (multi-threaded job pool + nullptr pool)
				{
					basisu::vector2D<color32> dst_mt(2u, 2u), dst_null(2u, 2u);
					memset(dst_mt.get_ptr(), 0xA5, 2u * 2u * sizeof(color32));
					memset(dst_null.get_ptr(), 0xA5, 2u * 2u * sizeof(color32));
					const uint64_t tasks_before_oop = pool.m_tasks;
					const bool ok_oop_mt = basist::xuastc_deblock_filter_banded(fbw, fbh, src, dst_mt, &pool, block_rows_per_band);
					banded_oop_pool_tasks += (pool.m_tasks - tasks_before_oop);
					if (!ok_oop_mt || !img_equal(dst_mt, ref_serial) || !img_equal(src, src_copy))
					{
						case_fail("simd/deblock_exact: banded OOP (MT pool) mismatch (%ux%u blk %ux%u brpb=%u)", W, H, fbw, fbh, block_rows_per_band);
						return false;
					}
					if (!basist::xuastc_deblock_filter_banded(fbw, fbh, src, dst_null, nullptr, block_rows_per_band) ||
						!img_equal(dst_null, ref_serial) || !img_equal(src, src_copy))
					{
						case_fail("simd/deblock_exact: banded OOP (null pool) mismatch (%ux%u blk %ux%u brpb=%u)", W, H, fbw, fbh, block_rows_per_band);
						return false;
					}
				}

				// 4. Banded IP (multi-threaded job pool + nullptr pool)
				{
					basisu::vector2D<color32> ip_mt = src, ip_null = src;
					const uint64_t tasks_before_ip = pool.m_tasks;
					const bool ok_ip_mt = basist::xuastc_deblock_filter_banded(fbw, fbh, ip_mt, ip_mt, &pool, block_rows_per_band);
					banded_ip_pool_tasks += (pool.m_tasks - tasks_before_ip);
					if (!ok_ip_mt || !img_equal(ip_mt, ref_serial))
					{
						case_fail("simd/deblock_exact: banded IP (MT pool) mismatch (%ux%u blk %ux%u brpb=%u)", W, H, fbw, fbh, block_rows_per_band);
						return false;
					}
					if (!basist::xuastc_deblock_filter_banded(fbw, fbh, ip_null, ip_null, nullptr, block_rows_per_band) ||
						!img_equal(ip_null, ref_serial))
					{
						case_fail("simd/deblock_exact: banded IP (null pool) mismatch (%ux%u blk %ux%u brpb=%u)", W, H, fbw, fbh, block_rows_per_band);
						return false;
					}
				}

				return true;
			};

			// Always verify runtime SIMD OFF behaves strictly scalar with 0 dispatch hook calls.
			{
				simd_restore_guard simd_guard(false);
				if (basist::get_deblock_simd_backend() != basist::cDeblockScalar)
					case_fail("simd/deblock_exact: get_deblock_simd_backend()=%u after SIMD OFF (expected cDeblockScalar=0)", (uint32_t)basist::get_deblock_simd_backend());

				transcoder_internal_reset_deblock_simd_calls();
				if (!case_failed())
					verify_case(65u, 33u, 4u, 4u, 1u, 0u, true);
				if (!case_failed())
					verify_case(513u, 16u, 5u, 4u, 1u, 1u, false);
				if (!case_failed())
				{
					for (uint32_t b = 0; b < 2u; b++)
					{
						for (uint32_t ip = 0; ip < 2u; ip++)
						{
							const uint64_t calls = transcoder_internal_deblock_simd_calls(b != 0u, ip != 0u);
							if (calls != 0u)
								case_fail("simd/deblock_exact: dispatch hook (banded=%u inplace=%u) fired %llu times with SIMD OFF (expected 0)",
									b, ip, (unsigned long long)calls);
						}
					}
					for (uint32_t rv = 0; rv < 2u; rv++)
					{
						const uint64_t rcalls = transcoder_internal_deblock_row_simd_calls(rv != 0u);
						if (rcalls != 0u)
							case_fail("simd/deblock_exact: leaf row hook (is_vert=%u) fired %llu times with SIMD OFF (expected 0)",
								rv, (unsigned long long)rcalls);
					}
				}
			}

			// Now verify with SIMD ON (or scalar build if compiled without SIMD / unavailable).
			if (!case_failed())
			{
				simd_restore_guard simd_guard(has_deblock_simd);
				const basist::deblock_simd_backend active_backend = basist::get_deblock_simd_backend();
				if (active_backend != expected_backend)
					case_fail("simd/deblock_exact: get_deblock_simd_backend()=%u, expected %u", (uint32_t)active_backend, (uint32_t)expected_backend);

				// Out-of-range block sizes (< 3 or > 1024) must cleanly return false without modifying target_img and with 0 SIMD dispatch calls.
				transcoder_internal_reset_deblock_simd_calls();
				static const uint32_t s_invalid_blocks[][2] = {
					{0u, 0u}, {0u, 4u}, {4u, 0u}, {1u, 1u}, {2u, 2u}, {1u, 4u}, {4u, 1u}, {2u, 4u}, {4u, 2u},
					{1025u, 3u}, {3u, 1025u}, {1025u, 4u}, {4u, 1025u}, {1025u, 1025u}
				};
				for (size_t bi = 0; (bi < (sizeof(s_invalid_blocks) / sizeof(s_invalid_blocks[0]))) && !case_failed(); bi++)
				{
					const uint32_t fbw = s_invalid_blocks[bi][0];
					const uint32_t fbh = s_invalid_blocks[bi][1];
					basisu::vector2D<color32> src, dst(3u, 3u), ip;
					fill_image(src, 17u, 17u, (uint32_t)bi);
					memset(dst.get_ptr(), 0xA5, 3u * 3u * sizeof(color32));
					const basisu::vector2D<color32> dst_orig = dst;
					ip = src;

					if (basist::xuastc_deblock_filter_scalar(fbw, fbh, src, dst) ||
						basist::xuastc_deblock_filter_banded_scalar(fbw, fbh, src, dst, &pool, 2u) ||
						basist::xuastc_deblock_filter(fbw, fbh, src, dst) ||
						basist::xuastc_deblock_filter(fbw, fbh, ip, ip) ||
						basist::xuastc_deblock_filter_banded(fbw, fbh, src, dst, &pool, 2u) ||
						basist::xuastc_deblock_filter_banded(fbw, fbh, ip, ip, nullptr, 2u) ||
						!img_equal(dst, dst_orig) || !img_equal(ip, src))
					{
						case_fail("simd/deblock_exact: invalid block size %ux%u did not cleanly return false without modifying target", fbw, fbh);
						break;
					}
				}
				if (!case_failed())
				{
					for (uint32_t b = 0; b < 2u; b++)
					{
						for (uint32_t ip = 0; ip < 2u; ip++)
						{
							const uint64_t calls = transcoder_internal_deblock_simd_calls(b != 0u, ip != 0u);
							if (calls != 0u)
								case_fail("simd/deblock_exact: dispatch hook (banded=%u inplace=%u) fired %llu times for invalid fbw/fbh (expected 0)",
									b, ip, (unsigned long long)calls);
						}
					}
					for (uint32_t rv = 0; rv < 2u; rv++)
					{
						const uint64_t rcalls = transcoder_internal_deblock_row_simd_calls(rv != 0u);
						if (rcalls != 0u)
							case_fail("simd/deblock_exact: leaf row hook (is_vert=%u) fired %llu times for invalid fbw/fbh (expected 0)",
								rv, (unsigned long long)rcalls);
					}
				}

				// Upper valid boundary (kXUASTCDeblockMaxBlockDim == 1024, incl. min/max corners 1024x3 and 3x1024) on a tiny 4x4 image must succeed cleanly across all modes.
				if (!case_failed())
					verify_case(4u, 4u, 1024u, 1024u, 1u, 0u, true);
				if (!case_failed())
					verify_case(4u, 4u, 1024u, 4u, 1u, 1u, false);
				if (!case_failed())
					verify_case(4u, 4u, 4u, 1024u, 1u, 2u, false);
				if (!case_failed())
					verify_case(4u, 4u, 1024u, 3u, 1u, 3u, false);
				if (!case_failed())
					verify_case(4u, 4u, 3u, 1024u, 1u, 4u, false);

				transcoder_internal_reset_deblock_simd_calls();
				banded_oop_pool_tasks = 0u;
				banded_ip_pool_tasks = 0u;

				// 1. Edge / empty / wide dimensions x all 14 ASTC block sizes + valid edge block sizes (3x3, 13x13, 16x16).
				static const uint32_t s_dims[][2] = {
					{0u, 0u}, {1u, 0u}, {0u, 1u}, {1u, 1u},
					{1u, 17u}, {17u, 1u}, {2u, 2u}, {2u, 17u}, {17u, 2u}, {3u, 3u},
					{15u, 15u}, {16u, 16u}, {17u, 17u},
					{31u, 31u}, {32u, 32u}, {33u, 33u},
					{511u, 16u}, {512u, 16u}, {513u, 16u},
					{1025u, 16u}, {2049u, 8u}
				};
				static const uint32_t s_blocks[][2] = {
					{4u, 4u}, {5u, 4u}, {5u, 5u}, {6u, 5u}, {6u, 6u}, {8u, 5u}, {8u, 6u},
					{10u, 5u}, {10u, 6u}, {8u, 8u}, {10u, 8u}, {10u, 10u}, {12u, 10u}, {12u, 12u},
					{3u, 3u}, {13u, 13u}, {16u, 16u}
				};

				uint32_t pat = 0u;
				for (size_t di = 0; (di < (sizeof(s_dims) / sizeof(s_dims[0]))) && !case_failed(); di++)
				{
					const uint32_t W = s_dims[di][0];
					const uint32_t H = s_dims[di][1];
					for (size_t bi = 0; (bi < (sizeof(s_blocks) / sizeof(s_blocks[0]))) && !case_failed(); bi++)
					{
						const uint32_t fbw = s_blocks[bi][0];
						const uint32_t fbh = s_blocks[bi][1];
						const uint32_t brpb = ((pat % 3u) == 0u) ? 1u : (((pat % 3u) == 1u) ? 2u : 4u);
						const bool chk_bs = ((pat & 7u) == 0u);
						if (!verify_case(W, H, fbw, fbh, brpb, pat++, chk_bs))
							break;
					}
				}

				// 2. Randomized images with random dimensions up to 1024x1024.
				const uint32_t num_rand = g_opts.full() ? 48u : 12u;
				for (uint32_t ri = 0; (ri < num_rand) && !case_failed(); ri++)
				{
					uint32_t W, H;
					if (ri == 0u)
					{
						// Explicitly test full 1024x1024 (heap tmp path + multi-band MT)
						W = 1024u;
						H = 1024u;
					}
					else if (ri == 1u)
					{
						// Explicitly test odd wide 1023x515 crossing kDeblockStackMaxW
						W = 1023u;
						H = 515u;
					}
					else
					{
						W = 1u + (uint32_t)(next64() % 1024u);
						H = 1u + (uint32_t)(next64() % 1024u);
					}
					const size_t bi = (size_t)(ri % (sizeof(s_blocks) / sizeof(s_blocks[0])));
					const uint32_t fbw = s_blocks[bi][0];
					const uint32_t fbh = s_blocks[bi][1];
					static const uint32_t s_brpb[5] = { 1u, 2u, 3u, 5u, 8u };
					const uint32_t brpb = s_brpb[next64() % 5u];
					if (!verify_case(W, H, fbw, fbh, brpb, ri, (ri < 4u)))
						break;
				}

				// 3. Verify dispatch hooks match compiled/active SIMD backend and MT job pool queued work for both banded OOP and banded IP.
				if (!case_failed())
				{
					if (banded_oop_pool_tasks == 0u)
						case_fail("simd/deblock_exact: banded OOP xuastc_deblock_filter_banded() queued 0 job pool tasks");
					if (banded_ip_pool_tasks == 0u)
						case_fail("simd/deblock_exact: banded IP xuastc_deblock_filter_banded() queued 0 job pool tasks");

					for (uint32_t b = 0; b < 2u; b++)
					{
						for (uint32_t ip = 0; ip < 2u; ip++)
						{
							const uint64_t calls = transcoder_internal_deblock_simd_calls(b != 0u, ip != 0u);
							if (has_deblock_simd && (calls == 0u))
								case_fail("simd/deblock_exact: dispatch hook (banded=%u inplace=%u) fired 0 times with SIMD active (expected > 0)", b, ip);
							if (!has_deblock_simd && (calls != 0u))
								case_fail("simd/deblock_exact: dispatch hook (banded=%u inplace=%u) fired %llu times in scalar build (expected 0)",
									b, ip, (unsigned long long)calls);
						}
					}
					for (uint32_t rv = 0; rv < 2u; rv++)
					{
						const uint64_t rcalls = transcoder_internal_deblock_row_simd_calls(rv != 0u);
						if (has_deblock_simd && (rcalls == 0u))
							case_fail("simd/deblock_exact: leaf row hook (is_vert=%u) fired 0 times with SIMD active (expected > 0)", rv);
						if (!has_deblock_simd && (rcalls != 0u))
							case_fail("simd/deblock_exact: leaf row hook (is_vert=%u) fired %llu times in scalar build (expected 0)",
								rv, (unsigned long long)rcalls);
					}
				}

				// 4. Direct SIMD row/band guard-byte + unaligned-pointer + exhaustive rounding-domain check.
				if (!case_failed() && has_deblock_simd)
				{
					std::string err;
					if (!deblock_internal_guard_check(g_opts.full(), err))
						case_fail("simd/deblock_exact: %s", err.c_str());
				}
			}
#else
			case_skip("BASISD_SUPPORT_XUASTC=0");
#endif
			case_end();
		}

		// simd/astc_pack_exact: verify basist::astc_pack_block_xuastc_ldr() matches astc_helpers::pack_astc_block()
		// bit-for-bit across all 14 ASTC block sizes, all 12 weight ISE ranges (0..11), single & dual plane, 1-3 partitions,
		// poisoned unused m_weights[]/m_endpoints[], unaligned 16-byte phys_block offsets with 0xA5 guard bands, solid LDR,
		// error flag, invalid configs, and non-XUASTC delegation paths (HDR solid, suboptimal CEM, heterogeneous CEMs).
		// Never skips on scalar builds; asserts per-kernel BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK counters on SIMD ON/OFF/delegation/scalar.
		if (case_begin("simd/astc_pack_exact"))
		{
#if BASISD_SUPPORT_XUASTC
			const bool simd_ok = (mip_internal_simd_kind() != 0) && basist::basisu_transcoder_is_simd_available();
			const uint32_t pack_backend = astc_pack_internal_simd_backend();
			simd_restore_guard simd_guard(false);
			if (simd_ok)
			{
				if (basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/astc_pack_exact: SIMD still enabled after transcoder_internal_set_simd(false)");
				transcoder_internal_set_simd(true);
				if (!basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/astc_pack_exact: SIMD not enabled after transcoder_internal_set_simd(true)");
			}

			uint64_t rng = 0xA57C9AC651AD0001ULL;
			auto next64 = [&rng]() -> uint64_t {
				uint64_t z = (rng += 0x9E3779B97F4A7C15ULL);
				z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
				z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
				return z ^ (z >> 31);
			};

			// Strictly typed 16-byte-unaligned (+4, +8, +12) guarded astc_block wrappers (alignof(astc_block)==4, zero UB).
			struct guarded_astc_off4  { alignas(16) uint32_t pre[1]; astc_helpers::astc_block blk; uint32_t post[3]; };
			struct guarded_astc_off8  { alignas(16) uint32_t pre[2]; astc_helpers::astc_block blk; uint32_t post[2]; };
			struct guarded_astc_off12 { alignas(16) uint32_t pre[3]; astc_helpers::astc_block blk; uint32_t post[1]; };

			uint64_t pack_off_calls[basist::cASTCPackSimd_Count] = {};
			uint64_t pack_on_calls[basist::cASTCPackSimd_Count] = {};
			uint64_t pack_deleg_calls[basist::cASTCPackSimd_Count] = {};
			auto add_pack_calls = [](uint64_t dst[basist::cASTCPackSimd_Count])
			{
				for (uint32_t k = 0; k < (uint32_t)basist::cASTCPackSimd_Count; k++)
					dst[k] += transcoder_internal_astc_pack_simd_calls((basist::astc_pack_simd_kernel_id)k);
			};

			auto pack_guarded = [&](const astc_helpers::log_astc_block& blk, uint32_t off_sel, astc_helpers::astc_block& out_blk, bool& guards_ok) -> bool
			{
				const uint32_t kGuardWord = 0xA5A5A5A5u;
				guards_ok = true;
				if ((off_sel % 3u) == 0u)
				{
					guarded_astc_off4 g;
					g.pre[0] = kGuardWord;
					for (uint32_t i = 0; i < 3u; i++) g.post[i] = kGuardWord;
					memset(&g.blk, 0x5A, sizeof(g.blk));
					const bool ok = basist::astc_pack_block_xuastc_ldr(g.blk, blk);
					if (g.pre[0] != kGuardWord) guards_ok = false;
					for (uint32_t i = 0; i < 3u; i++) if (g.post[i] != kGuardWord) guards_ok = false;
					out_blk = g.blk;
					return ok;
				}
				else if ((off_sel % 3u) == 1u)
				{
					guarded_astc_off8 g;
					for (uint32_t i = 0; i < 2u; i++) { g.pre[i] = kGuardWord; g.post[i] = kGuardWord; }
					memset(&g.blk, 0x5A, sizeof(g.blk));
					const bool ok = basist::astc_pack_block_xuastc_ldr(g.blk, blk);
					for (uint32_t i = 0; i < 2u; i++) if ((g.pre[i] != kGuardWord) || (g.post[i] != kGuardWord)) guards_ok = false;
					out_blk = g.blk;
					return ok;
				}
				else
				{
					guarded_astc_off12 g;
					for (uint32_t i = 0; i < 3u; i++) g.pre[i] = kGuardWord;
					g.post[0] = kGuardWord;
					memset(&g.blk, 0x5A, sizeof(g.blk));
					const bool ok = basist::astc_pack_block_xuastc_ldr(g.blk, blk);
					for (uint32_t i = 0; i < 3u; i++) if (g.pre[i] != kGuardWord) guards_ok = false;
					if (g.post[0] != kGuardWord) guards_ok = false;
					out_blk = g.blk;
					return ok;
				}
			};

			auto check_pack_block = [&](const char* tag, uint32_t id, const astc_helpers::log_astc_block& blk, bool expect_deleg_or_non_simd, bool expect_valid = true) -> bool
			{
				astc_helpers::astc_block ref_blk;
				memset(&ref_blk, 0x3C, sizeof(ref_blk));
				// pack_astc_block() asserts !m_error_flag in Debug; error_flag must return false and zero phys_block.
				const bool ok_ref = blk.m_error_flag ? false : astc_helpers::pack_astc_block(ref_blk, blk);
				if (ok_ref != expect_valid)
				{
					case_fail("astc_pack %s #%u: unexpected reference pack validity (ok_ref=%d, expected=%d)", tag, id, (int)ok_ref, (int)expect_valid);
					return false;
				}

				astc_helpers::astc_block sc_blk;
				bool sc_guards = true;
				transcoder_internal_reset_astc_pack_simd_calls();
				transcoder_internal_set_simd(false);
				const bool ok_sc = pack_guarded(blk, id, sc_blk, sc_guards);
				add_pack_calls(pack_off_calls);

				if (!sc_guards || (ok_sc != ok_ref))
				{
					case_fail("astc_pack %s #%u: scalar status/guard mismatch (ok sc=%d ref=%d guards=%d)", tag, id, (int)ok_sc, (int)ok_ref, (int)sc_guards);
					return false;
				}
				if (ok_ref)
				{
					if (memcmp(sc_blk.m_vals, ref_blk.m_vals, 16) != 0)
					{
						case_fail("astc_pack %s #%u: scalar bytes differ from pack_astc_block()", tag, id);
						return false;
					}
				}
				else
				{
					static const uint8_t kZero[16] = { 0 };
					if (memcmp(sc_blk.m_vals, kZero, 16) != 0)
					{
						case_fail("astc_pack %s #%u: failed scalar pack did not zero phys_block", tag, id);
						return false;
					}
				}

				if (simd_ok)
				{
					astc_helpers::astc_block si_blk;
					bool si_guards = true;
					transcoder_internal_reset_astc_pack_simd_calls();
					transcoder_internal_set_simd(true);
					const bool ok_si = pack_guarded(blk, id + 1u, si_blk, si_guards);
					add_pack_calls(expect_deleg_or_non_simd ? pack_deleg_calls : pack_on_calls);

					if (!si_guards || (ok_si != ok_ref))
					{
						case_fail("astc_pack %s #%u: SIMD status/guard mismatch (ok si=%d ref=%d guards=%d)", tag, id, (int)ok_si, (int)ok_ref, (int)si_guards);
						return false;
					}
					if (ok_ref)
					{
						if (memcmp(si_blk.m_vals, ref_blk.m_vals, 16) != 0)
						{
							case_fail("astc_pack %s #%u: SIMD bytes differ from pack_astc_block()", tag, id);
							return false;
						}
					}
					else
					{
						static const uint8_t kZero[16] = { 0 };
						if (memcmp(si_blk.m_vals, kZero, 16) != 0)
						{
							case_fail("astc_pack %s #%u: failed SIMD pack did not zero phys_block", tag, id);
							return false;
						}
					}
				}
				return true;
			};

			// 1. Explicit deterministic sweep across ALL 12 weight ISE ranges (0..11), single & dual plane, 1-3 partitions,
			//    partial/tail and max weight counts (up to 64/48/32/24), with poisoned unused m_weights[] and m_endpoints[].
			{
				static const uint32_t s_grids[][2] = {
					{ 2, 2 }, { 3, 3 }, { 4, 4 }, { 5, 4 }, { 5, 5 }, { 6, 4 }, { 6, 5 }, { 6, 6 },
					{ 7, 5 }, { 8, 4 }, { 8, 6 }, { 8, 8 }, { 10, 5 }, { 12, 4 }, { 12, 5 }
				};
				static const uint32_t s_cems[] = {
					astc_helpers::CEM_LDR_LUM_DIRECT, astc_helpers::CEM_LDR_RGB_BASE_SCALE,
					astc_helpers::CEM_LDR_RGB_DIRECT, astc_helpers::CEM_LDR_RGBA_DIRECT
				};
				uint32_t det_id = 0;
				for (uint32_t wr = 0; (wr < 12u) && (!case_failed()); wr++)
				{
					const uint32_t w_levels = astc_helpers::get_ise_levels(wr);
					for (uint32_t gi = 0; (gi < BASISU_ARRAY_SIZE(s_grids)) && (!case_failed()); gi++)
					{
						const uint32_t gw = s_grids[gi][0], gh = s_grids[gi][1];
						for (uint32_t dp = 0; (dp < 2u) && (!case_failed()); dp++)
						{
							const uint32_t total_w = (gw * gh) << dp;
							if (total_w > astc_helpers::MAX_GRID_WEIGHTS)
								continue;
							const int wbits = astc_helpers::get_ise_sequence_bits((int)total_w, (int)wr);
							if ((wbits < 24) || (wbits > 96))
								continue;
							// Row 10 restriction: gw,gh in [6..9] forbids dual_plane || P (wr >= 6)
							if ((gw >= 6u && gw <= 9u) && (gh >= 6u && gh <= 9u) && (dp || (wr >= 6u)))
								continue;
							const uint32_t max_parts = dp ? 1u : 3u;
							for (uint32_t np = 1u; (np <= max_parts) && (!case_failed()); np++)
							{
								const uint32_t cem = s_cems[(wr + gi + np) % BASISU_ARRAY_SIZE(s_cems)];
								const uint32_t total_ep = np * (2u + 2u * (cem >> 2));
								if (total_ep > astc_helpers::MAX_ENDPOINT_VALS)
									continue;
								const int ep_bit_pos = (np > 1u) ? 29 : 17;
								const int rem_bits = 128 - ep_bit_pos - (int)(dp << 1) - wbits;
								int best_ep_range = -1;
								for (int er = (int)astc_helpers::LAST_VALID_ENDPOINT_ISE_RANGE; er >= (int)astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE; er--)
								{
									if (astc_helpers::get_ise_sequence_bits((int)total_ep, er) <= rem_bits)
									{
										best_ep_range = er;
										break;
									}
								}
								if (best_ep_range < 0)
									continue;

								const uint32_t ep_levels = astc_helpers::get_ise_levels((uint32_t)best_ep_range);
								astc_helpers::log_astc_block blk;
								blk.clear();
								memset(blk.m_weights, 0xFF, sizeof(blk.m_weights));     // poison unused weight tail!
								memset(blk.m_endpoints, 0xAA, sizeof(blk.m_endpoints)); // poison unused endpoint tail!
								blk.m_grid_width = (uint8_t)gw;
								blk.m_grid_height = (uint8_t)gh;
								blk.m_dual_plane = (dp != 0u);
								blk.m_color_component_selector = dp ? (uint8_t)((wr + gi) & 3u) : 0u;
								blk.m_weight_ise_range = (uint8_t)wr;
								blk.m_endpoint_ise_range = (uint8_t)best_ep_range;
								blk.m_num_partitions = (uint8_t)np;
								blk.m_partition_id = (np > 1u) ? (uint16_t)(next64() & 1023u) : 0u;
								for (uint32_t p = 0; p < np; p++)
									blk.m_color_endpoint_modes[p] = (uint8_t)cem;
								for (uint32_t i = 0; i < total_w; i++)
									blk.m_weights[i] = (uint8_t)(next64() % w_levels);
								for (uint32_t i = 0; i < total_ep; i++)
									blk.m_endpoints[i] = (uint8_t)(next64() % ep_levels);

								check_pack_block("det_range", det_id++, blk, false);
							}
						}
					}
				}

				// 1b. Explicit ccs_pos == 63 straddle boundary case (dual-plane weight_range 4, 24 weights = 63 bits ->
				//     2-bit CCS occupies bits 63..64 across the 64-bit lo/hi word boundary). Sweep all 4 CCS values 0..3.
				static const uint32_t s_ccs63_grids[][2] = { { 4u, 3u }, { 3u, 4u } };
				static const uint32_t s_ccs63_cems[] = { astc_helpers::CEM_LDR_RGB_DIRECT, astc_helpers::CEM_LDR_RGBA_DIRECT };
				uint32_t ccs63_id = 0u;
				for (uint32_t gi = 0; (gi < BASISU_ARRAY_SIZE(s_ccs63_grids)) && (!case_failed()); gi++)
				{
					for (uint32_t ci = 0; (ci < BASISU_ARRAY_SIZE(s_ccs63_cems)) && (!case_failed()); ci++)
					{
						const uint32_t cem = s_ccs63_cems[ci];
						const uint32_t total_ep = 2u + 2u * (cem >> 2);
						const uint32_t total_w = 24u;
						const int wbits = astc_helpers::get_ise_sequence_bits((int)total_w, 4);
						if (wbits != 63)
						{
							case_fail("simd/astc_pack_exact: expected 63 weight bits for 24 weights at range 4, got %d", wbits);
							break;
						}
						const int rem_bits = 128 - 17 - 2 - wbits; // 46 bits
						int er = -1;
						for (int k = (int)astc_helpers::LAST_VALID_ENDPOINT_ISE_RANGE; k >= (int)astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE; k--)
							if (astc_helpers::get_ise_sequence_bits((int)total_ep, k) <= rem_bits) { er = k; break; }
						const uint32_t ep_lev = astc_helpers::get_ise_levels((uint32_t)er);
						const uint32_t w_lev = astc_helpers::get_ise_levels(4u);
						for (uint32_t ccs = 0u; (ccs < 4u) && (!case_failed()); ccs++)
						{
							astc_helpers::log_astc_block blk;
							blk.clear();
							memset(blk.m_weights, 0xFF, sizeof(blk.m_weights));
							memset(blk.m_endpoints, 0xAA, sizeof(blk.m_endpoints));
							blk.m_grid_width = (uint8_t)s_ccs63_grids[gi][0];
							blk.m_grid_height = (uint8_t)s_ccs63_grids[gi][1];
							blk.m_dual_plane = true;
							blk.m_color_component_selector = (uint8_t)ccs;
							blk.m_weight_ise_range = 4u;
							blk.m_endpoint_ise_range = (uint8_t)er;
							blk.m_num_partitions = 1u;
							blk.m_color_endpoint_modes[0] = (uint8_t)cem;
							for (uint32_t i = 0; i < total_w; i++) blk.m_weights[i] = (uint8_t)(next64() % w_lev);
							for (uint32_t i = 0; i < total_ep; i++) blk.m_endpoints[i] = (uint8_t)(next64() % ep_lev);
							check_pack_block("ccs63_straddle", ccs63_id++, blk, false);
						}
					}
				}
			}

			// 2. Stratified XUASTC LDR sweep across all 14 ASTC block sizes with poisoned unused slots.
			static const uint32_t s_sizes[14][2] = {
				{4,4},{5,4},{5,5},{6,5},{6,6},{8,5},{8,6},
				{10,5},{10,6},{8,8},{10,8},{10,10},{12,10},{12,12}
			};
			const uint64_t blocks_per_size = g_opts.full() ? 512ULL : 128ULL;
			for (uint32_t si = 0; (si < 14u) && (!case_failed()); si++)
			{
				const uint32_t bw = s_sizes[si][0], bh = s_sizes[si][1];
				basisu::astc_ldr::random_log_astc_block_params p;
				p.m_mode = basisu::astc_ldr::cRandomASTCModeXUASTCLDR;
				p.m_poison_unused_slots = true;
				basisu::astc_ldr::random_astc_block_sampler sampler;
				if (!sampler.init(bw, bh, p))
				{
					case_fail("simd/astc_pack_exact: random_astc_block_sampler::init(%ux%u) failed", bw, bh);
					break;
				}
				const uint64_t seed = 0x517CC1B727220A95ULL + (uint64_t)si * 2999ULL;
				for (uint64_t idx = 0; (idx < blocks_per_size) && (!case_failed()); idx++)
				{
					astc_helpers::log_astc_block blk;
					if (!sampler.generate(idx, seed, blk))
					{
						case_fail("simd/astc_pack_exact: sampler.generate(%ux%u, %llu) failed", bw, bh, (unsigned long long)idx);
						break;
					}
					check_pack_block("strat", (uint32_t)(si * 10000u + idx), blk, blk.m_solid_color_flag_ldr);
				}
			}

			// 3. Solid LDR, error flag, invalid configs, and non-XUASTC delegation paths (all MUST have 0 SIMD hook calls!).
			if (!case_failed())
			{
				// 3a. Solid LDR
				for (uint32_t i = 0; (i < 8u) && (!case_failed()); i++)
				{
					astc_helpers::log_astc_block blk;
					blk.clear();
					blk.m_solid_color_flag_ldr = true;
					for (uint32_t c = 0; c < 4u; c++)
						blk.m_solid_color[c] = (i == 0u) ? 0u : ((i == 1u) ? 65535u : (uint16_t)(next64() & 0xFFFFu));
					check_pack_block("solid_ldr", i, blk, true);
				}

				// 3b. Error flag (must return false, zero phys_block, and fire 0 SIMD hooks)
				{
					astc_helpers::log_astc_block blk;
					blk.clear();
					blk.m_error_flag = true;
					check_pack_block("error_flag", 0u, blk, true, false);
				}

				// 3c. Non-XUASTC delegation: HDR solid
				{
					astc_helpers::log_astc_block blk;
					blk.clear();
					blk.m_solid_color_flag_hdr = true;
					blk.m_solid_color[0] = 0x3C00u; blk.m_solid_color[1] = 0x4000u;
					blk.m_solid_color[2] = 0x4200u; blk.m_solid_color[3] = 0x3C00u;
					check_pack_block("hdr_solid", 0u, blk, true);
				}

				// 3d. Non-XUASTC delegation: heterogeneous partition CEMs (2 partitions: CEM 8 + CEM 12)
				{
					astc_helpers::log_astc_block blk;
					blk.clear();
					blk.m_grid_width = 4; blk.m_grid_height = 4;
					blk.m_weight_ise_range = 2; // 32 weight bits
					blk.m_num_partitions = 2;
					blk.m_partition_id = 17;
					blk.m_color_endpoint_modes[0] = astc_helpers::CEM_LDR_RGB_DIRECT;  // 6 vals
					blk.m_color_endpoint_modes[1] = astc_helpers::CEM_LDR_RGBA_DIRECT; // 8 vals -> 14 vals total
					// Header: 11 + 2 + 10 + 6 (mixed CEM) = 29 bits + 2 extra CEM bits below weights = 31 bits; 128 - 31 - 32 = 65 remaining bits -> find max endpoint ISE range
					int er = -1;
					for (int k = (int)astc_helpers::LAST_VALID_ENDPOINT_ISE_RANGE; k >= (int)astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE; k--)
						if (astc_helpers::get_ise_sequence_bits(14, k) <= 65) { er = k; break; }
					blk.m_endpoint_ise_range = (uint8_t)er;
					const uint32_t ep_lev = astc_helpers::get_ise_levels((uint32_t)er);
					for (uint32_t i = 0; i < 14u; i++) blk.m_endpoints[i] = (uint8_t)(next64() % ep_lev);
					for (uint32_t i = 0; i < 16u; i++) blk.m_weights[i] = (uint8_t)(next64() & 3u);
					check_pack_block("hetero_cem", 0u, blk, true);
				}

				// 3e. Non-XUASTC delegation: suboptimal CEM encoding (multi-partition with same CEM but suboptimal flag set)
				{
					astc_helpers::log_astc_block blk;
					blk.clear();
					blk.m_grid_width = 4; blk.m_grid_height = 4;
					blk.m_weight_ise_range = 2; // 32 weight bits
					blk.m_num_partitions = 2;
					blk.m_partition_id = 42;
					blk.m_uses_suboptimal_cem_encoding = true;
					blk.m_color_endpoint_modes[0] = astc_helpers::CEM_LDR_RGB_DIRECT;
					blk.m_color_endpoint_modes[1] = astc_helpers::CEM_LDR_RGB_DIRECT; // 12 vals total
					// With suboptimal CEM encoding, 2 extra CEM class bits are spent (total header 31 bits) -> 128 - 31 - 32 = 65 bits
					int er = -1;
					for (int k = (int)astc_helpers::LAST_VALID_ENDPOINT_ISE_RANGE; k >= (int)astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE; k--)
						if (astc_helpers::get_ise_sequence_bits(12, k) <= 65) { er = k; break; }
					blk.m_endpoint_ise_range = (uint8_t)er;
					const uint32_t ep_lev = astc_helpers::get_ise_levels((uint32_t)er);
					for (uint32_t i = 0; i < 12u; i++) blk.m_endpoints[i] = (uint8_t)(next64() % ep_lev);
					for (uint32_t i = 0; i < 16u; i++) blk.m_weights[i] = (uint8_t)(next64() & 3u);
					check_pack_block("subopt_cem", 0u, blk, true);
				}

				// 3f. Invalid configurations (valid partition/endpoint fields so each hits its intended validation branch;
				//     all must return false, zero phys_block, and fire 0 SIMD hooks)
				{
					astc_helpers::log_astc_block bad1; bad1.clear();
					bad1.m_num_partitions = 1; bad1.m_endpoint_ise_range = 4; bad1.m_color_endpoint_modes[0] = astc_helpers::CEM_LDR_RGB_DIRECT;
					bad1.m_grid_width = 13; bad1.m_grid_height = 4;
					check_pack_block("invalid_dim", 0u, bad1, true, false);

					astc_helpers::log_astc_block bad2; bad2.clear();
					bad2.m_num_partitions = 1; bad2.m_endpoint_ise_range = 4; bad2.m_color_endpoint_modes[0] = astc_helpers::CEM_LDR_RGB_DIRECT;
					bad2.m_grid_width = 4; bad2.m_grid_height = 4; bad2.m_weight_ise_range = 12;
					check_pack_block("invalid_wrange", 1u, bad2, true, false);

					astc_helpers::log_astc_block bad3; bad3.clear();
					bad3.m_num_partitions = 1; bad3.m_endpoint_ise_range = 4; bad3.m_color_endpoint_modes[0] = astc_helpers::CEM_LDR_RGB_DIRECT;
					bad3.m_grid_width = 8; bad3.m_grid_height = 8; bad3.m_weight_ise_range = 11;
					check_pack_block("invalid_wbits", 2u, bad3, true, false);
				}
			}

			// 4. Verify per-kernel BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK assertions
			if (!case_failed())
			{
				static const char* const s_pack_names[basist::cASTCPackSimd_Count] = {
					"N1", "N2", "N3", "N4", "OtherRev128"
				};
				for (uint32_t k = 0; k < (uint32_t)basist::cASTCPackSimd_Count; k++)
				{
					vlog("  astc_pack_exact kernel[%u] %s: off=%llu on=%llu deleg=%llu\n", k, s_pack_names[k],
						(unsigned long long)pack_off_calls[k], (unsigned long long)pack_on_calls[k], (unsigned long long)pack_deleg_calls[k]);
					if (pack_off_calls[k] != 0)
						case_fail("simd/astc_pack_exact: hook '%s' fired %llu times during SIMD OFF / scalar pass (expected 0)",
							s_pack_names[k], (unsigned long long)pack_off_calls[k]);
					if (pack_deleg_calls[k] != 0)
						case_fail("simd/astc_pack_exact: hook '%s' fired %llu times during non-XUASTC/solid/error delegation (expected 0)",
							s_pack_names[k], (unsigned long long)pack_deleg_calls[k]);
					if (simd_ok)
					{
						// SSE4.1 (backend==1) uses SIMD for N1,N2,N3,N4,OtherRev128; WASM SIMD128 (2) & NEON (3) use scalar n=3 -> OtherRev128.
						const bool expect_nonzero = (k != (uint32_t)basist::cASTCPackSimd_N3) || (pack_backend == 1u);
						if (expect_nonzero && (pack_on_calls[k] == 0))
							case_fail("simd/astc_pack_exact: hook '%s' never fired during SIMD ON pass (backend=%u, expected > 0)",
								s_pack_names[k], pack_backend);
						if (!expect_nonzero && (pack_on_calls[k] != 0))
							case_fail("simd/astc_pack_exact: hook '%s' unexpectedly fired %llu times on backend=%u (expected 0)",
								s_pack_names[k], (unsigned long long)pack_on_calls[k], pack_backend);
					}
				}
			}
#else
			case_skip("BASISD_SUPPORT_XUASTC=0");
#endif
			case_end();
		}

#if BASISD_SUPPORT_IMAGE_INPUT
		// simd/mip_box_exact: direct kernel + end-to-end bit-exactness check for mip_linear_2x2_x4() across all
		// 64 byte positions, boundary sums 0..1020, deterministic random batches, in-place aliasing, and
		// mip_downsample() SIMD ON vs OFF parity on 8x2, 16x16, and odd sizes (including negative popcount>=2 srgb_mask checks).
		// Runs scalar checks + asserts all 5 mip SIMD hooks == 0 on scalar builds (never skips).
		if (case_begin("simd/mip_box_exact"))
		{
			const bool simd_ok = (mip_internal_simd_kind() != 0) && basist::basisu_transcoder_is_simd_available();
			simd_restore_guard simd_guard(false);
			if (simd_ok)
			{
				if (basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/mip_box_exact: SIMD still enabled after transcoder_internal_set_simd(false)");
				transcoder_internal_set_simd(true);
				if (!basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/mip_box_exact: SIMD not enabled after transcoder_internal_set_simd(true)");
			}
			std::string err;
			const uint32_t num_rand = g_opts.full() ? 2048u : 512u;
			if (!mip_box_internal_exact_check(num_rand, err))
				case_fail("%s", err.c_str());
			case_end();
		}

		// simd/mip_cr4_exact: direct kernel + end-to-end bit-exactness check for mip_cr4_vert8_simd(),
		// mip_cr4_horiz8_simd(), mip_cr4_vert16_simd(), and mip_cr4_horiz16_simd() across edge/boundary/random
		// inputs, tail preservation with guard sentinels, all 16 sRGB masks, and mip_downsample_cr4() SIMD ON vs OFF parity.
		// Runs scalar checks + asserts all 5 mip SIMD hooks == 0 on scalar builds (never skips).
		if (case_begin("simd/mip_cr4_exact"))
		{
			const bool simd_ok = (mip_internal_simd_kind() != 0) && basist::basisu_transcoder_is_simd_available();
			simd_restore_guard simd_guard(false);
			if (simd_ok)
			{
				if (basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/mip_cr4_exact: SIMD still enabled after transcoder_internal_set_simd(false)");
				transcoder_internal_set_simd(true);
				if (!basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/mip_cr4_exact: SIMD not enabled after transcoder_internal_set_simd(true)");
			}
			std::string err;
			const uint32_t num_rand = g_opts.full() ? 1024u : 256u;
			if (!mip_cr4_internal_exact_check(num_rand, err))
				case_fail("%s", err.c_str());
			case_end();
		}
#endif

#if BASISD_SUPPORT_HDR_IMAGE_INPUT
		// simd/hdr_mip_box_exact: verifies bit-exactness of HDR mipmap downsampling (hdrimgxc::downsample() across
		// m_pRGB in-place/out-of-place, Level 0->1 float32 RGB/RGBA, Level 0->1 half_float RGB/RGBA, y_flip, row pitch,
		// unaligned caller buffers, NaN-poisoned alpha/padding, IEEE-754 order-sensitive quadruples, exhaustive all
		// 65,536 half values, and div4 fallback) + end-to-end hdr_image_transcoder::transcode_mip_chain() SIMD ON vs OFF
		// parity across all 5 HDR formats, plus deterministic cross-platform FNV-1a 64-bit hashes and symmetric per-kernel
		// BASIST_HDR_MIP_SIMD_DISPATCH_HOOK assertions. Runs scalar checks + asserts all hooks == 0 on scalar builds (never skips).
		if (case_begin("simd/hdr_mip_box_exact"))
		{
			const bool simd_ok = (mip_internal_simd_kind() != 0) && basist::basisu_transcoder_is_simd_available();
			simd_restore_guard simd_guard(false);
			if (simd_ok)
			{
				if (basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/hdr_mip_box_exact: SIMD still enabled after transcoder_internal_set_simd(false)");
				transcoder_internal_set_simd(true);
				if (!basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/hdr_mip_box_exact: SIMD not enabled after transcoder_internal_set_simd(true)");
			}

			std::string err;
			uint64_t mip_hash = 0;
			bool x87_diff = false;
			if (!hdr_mip_box_internal_exact_check(g_opts.full(), is_x87_fp && simd_ok, mip_hash, x87_diff, err))
				case_fail("%s", err.c_str());

			// End-to-end hdr_image_transcoder::transcode_mip_chain() SIMD ON vs OFF across all 5 HDR formats
			// (BC6H, ASTC_HDR_4x4, RGB_HALF, RGBA_HALF, RGB_9E5), float32 & half_float, 3-comp & 4-comp, y_flip false/true.
			static const transcoder_texture_format s_hdr_fmts[5] = {
				transcoder_texture_format::cTFBC6H,
				transcoder_texture_format::cTFASTC_HDR_4x4_RGBA,
				transcoder_texture_format::cTFRGB_HALF,
				transcoder_texture_format::cTFRGBA_HALF,
				transcoder_texture_format::cTFRGB_9E5
			};

			struct e2e_src_cfg { uint32_t w, h, comps, extra_pitch; bool is_half, y_flip; };
			static const e2e_src_cfg s_e2e_cfgs[4] = {
				{ 63u, 37u, 3u, 5u, false, false },
				{ 64u, 48u, 4u, 3u, false, true  },
				{ 63u, 37u, 3u, 5u, true,  true  },
				{ 64u, 48u, 4u, 3u, true,  false }
			};

			uint32_t rng = 0xE2E4D190u;
			auto next_u32 = [&rng]() -> uint32_t { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; };

			uint64_t e2e_hash_sc = 0xCBF29CE484222325ull;
			uint64_t e2e_hash_si = 0xCBF29CE484222325ull;
			uint64_t e2e_kernel_totals[basist::cHdrMipSimd_Count] = { 0, 0, 0, 0, 0 };

			for (size_t ci = 0; ci < sizeof(s_e2e_cfgs) / sizeof(s_e2e_cfgs[0]); ci++)
			{
				const e2e_src_cfg& cfg = s_e2e_cfgs[ci];
				const uint32_t pitch = cfg.w + cfg.extra_pitch;
				const size_t total_elems = ((size_t)(cfg.h - 1u) * pitch + cfg.w) * cfg.comps;

				std::vector<uint32_t> f32_bits;
				std::vector<basist::half_float> f16_bits;
				if (!cfg.is_half)
				{
					f32_bits.assign(total_elems, 0x7FFFFFFFu); // NaN-poison alpha & row padding
					for (uint32_t y = 0; y < cfg.h; y++)
						for (uint32_t x = 0; x < cfg.w; x++)
							for (uint32_t c = 0; c < 3u; c++)
							{
								const uint32_t r = next_u32();
								float v;
								if ((r & 31u) == 0u) v = -5.0f;
								else if ((r & 31u) == 1u) v = 1e20f;
								else
								{
									const uint32_t exp_b = 115u + ((r >> 24) % 27u); // [2^-12 .. 2^14]
									const uint32_t u = (exp_b << 23) | (r & 0x7FFFFFu);
									memcpy(&v, &u, sizeof(v));
								}
								uint32_t u;
								memcpy(&u, &v, sizeof(u));
								f32_bits[((size_t)y * pitch + x) * cfg.comps + c] = u;
							}
				}
				else
				{
					f16_bits.assign(total_elems, (basist::half_float)0x7FFFu); // NaN-poison alpha & row padding
					for (uint32_t y = 0; y < cfg.h; y++)
						for (uint32_t x = 0; x < cfg.w; x++)
							for (uint32_t c = 0; c < 3u; c++)
							{
								const uint32_t r = next_u32();
								// Include negatives/NaNs/Infs/subnormals/normal halfs
								f16_bits[((size_t)y * pitch + x) * cfg.comps + c] = (basist::half_float)((r & 15u) ? (r & 0x7BFFu) : (r & 0xFFFFu));
							}
				}

				basist::hdr_image_transcoder xc;
				const bool init_ok = cfg.is_half
					? xc.init_half(f16_bits.data(), cfg.w, cfg.h, cfg.comps, pitch)
					: xc.init_float32(reinterpret_cast<const float*>(f32_bits.data()), cfg.w, cfg.h, cfg.comps, pitch);
				if (!init_ok)
				{
					case_fail("simd/hdr_mip_box_exact: hdr_image_transcoder::init failed on cfg %zu", ci);
					break;
				}

				for (size_t fi = 0; fi < sizeof(s_hdr_fmts) / sizeof(s_hdr_fmts[0]); fi++)
				{
					basist::hdr_image_mip_params mp;
					mp.m_fmt = s_hdr_fmts[fi];
					mp.m_y_flip = cfg.y_flip;

					basist::image_mip_chain_info info;
					if (!xc.get_mip_chain_info(mp, info))
					{
						case_fail("simd/hdr_mip_box_exact: get_mip_chain_info failed on cfg %zu fmt %s", ci, fmt_name(mp.m_fmt));
						break;
					}

					const bool uncomp = basis_transcoder_format_is_uncompressed(mp.m_fmt);
					std::vector<bytes> out_sc(info.m_total_levels), out_si(info.m_total_levels);
					std::vector<basist::image_mip_level_dst> dst_sc(info.m_total_levels), dst_si(info.m_total_levels);
					for (uint32_t k = 0; k < info.m_total_levels; k++)
					{
						const basist::image_mip_level_info& li = info.m_levels[k];
						out_sc[k].assign(li.m_size_in_bytes, 0xA5u);
						out_si[k].assign(li.m_size_in_bytes, 0x5Au);
						const uint32_t units = uncomp ? (li.m_width * li.m_height) : (li.m_num_blocks_x * li.m_num_blocks_y);
						dst_sc[k] = { out_sc[k].data(), units, 0 };
						dst_si[k] = { out_si[k].data(), units, 0 };
					}

					transcoder_internal_set_simd(false);
					transcoder_internal_reset_hdr_mip_simd_calls();
					if (!xc.transcode_mip_chain(mp, dst_sc.data(), info.m_total_levels))
					{
						case_fail("simd/hdr_mip_box_exact: scalar transcode_mip_chain failed on cfg %zu fmt %s", ci, fmt_name(mp.m_fmt));
						break;
					}
					if (transcoder_internal_hdr_mip_simd_total_calls() != 0)
					{
						case_fail("simd/hdr_mip_box_exact: scalar E2E cfg %zu fmt %s fired HDR mip SIMD hook %llu times (expected 0)",
							ci, fmt_name(mp.m_fmt), (unsigned long long)transcoder_internal_hdr_mip_simd_total_calls());
						break;
					}

					transcoder_internal_set_simd(true);
					transcoder_internal_reset_hdr_mip_simd_calls();
					if (!xc.transcode_mip_chain(mp, dst_si.data(), info.m_total_levels))
					{
						case_fail("simd/hdr_mip_box_exact: SIMD transcode_mip_chain failed on cfg %zu fmt %s", ci, fmt_name(mp.m_fmt));
						break;
					}
					for (uint32_t k = 0; k < (uint32_t)basist::cHdrMipSimd_Count; k++)
						e2e_kernel_totals[k] += transcoder_internal_hdr_mip_simd_calls((basist::hdr_mip_simd_kernel_id)k);

					for (uint32_t k = 0; k < info.m_total_levels; k++)
					{
						e2e_hash_sc = fnv1a64(out_sc[k].data(), out_sc[k].size(), e2e_hash_sc);
						e2e_hash_si = fnv1a64(out_si[k].data(), out_si[k].size(), e2e_hash_si);
						if (out_sc[k] != out_si[k])
						{
							if ((k > 0u) && is_x87_fp && simd_ok)
								x87_diff = true;
							else
							{
								case_fail("simd/hdr_mip_box_exact: E2E byte mismatch on cfg %zu fmt %s level %u", ci, fmt_name(mp.m_fmt), k);
								break;
							}
						}
					}
				}
			}

			for (uint32_t k = 0; k < (uint32_t)basist::cHdrMipSimd_Count; k++)
			{
				if (simd_ok)
				{
					if (e2e_kernel_totals[k] == 0)
						case_fail("simd/hdr_mip_box_exact: E2E SIMD active but kernel %u hook fired 0 times", k);
				}
				else
				{
					if (e2e_kernel_totals[k] != 0)
						case_fail("simd/hdr_mip_box_exact: E2E scalar build fired kernel %u hook %llu times (expected 0)",
							k, (unsigned long long)e2e_kernel_totals[k]);
				}
			}

			const uint64_t e2e_hash = simd_ok ? e2e_hash_si : e2e_hash_sc;
			vlog("  simd=%s mip_hash=0x%016llx e2e_hash=0x%016llx hooks=[%llu,%llu,%llu,%llu,%llu]\n",
				simd_ok ? basist::basisu_transcoder_get_simd_kind() : "none",
				(unsigned long long)mip_hash, (unsigned long long)e2e_hash,
				(unsigned long long)e2e_kernel_totals[0], (unsigned long long)e2e_kernel_totals[1],
				(unsigned long long)e2e_kernel_totals[2], (unsigned long long)e2e_kernel_totals[3],
				(unsigned long long)e2e_kernel_totals[4]);

			if (!case_failed() && simd_ok && is_x87_fp && x87_diff)
				case_expected_diff("32-bit x87 80-bit scalar vs IEEE-754 float64 SIMD 1-ULP tie-break diff");

			case_end();
		}
#endif

		// simd/encoder_cppspmd_exact: verify all 7 ETC1S cppspmd SSE4.1 kernels in encoder/basisu_kernels_sse.cpp
		// against exact scalar oracles across tail lengths, uniform/mixed selectors, selector ties, early-out bounds,
		// guard bytes, and indirect 16x16 covariance accumulation, with per-kernel dispatch hook verification.
		if (case_begin("simd/encoder_cppspmd_exact"))
		{
			auto ref_percep_dist = [](const basisu::color_rgba& base, const basisu::color_rgba& p) -> int
			{
				const int dr = (int)base.r - (int)p.r, dg = (int)base.g - (int)p.g, db = (int)base.b - (int)p.b;
				const int dl = dr * 14 + dg * 45 + db * 5;
				const int dcr = dr * 64 - dl, dcb = db * 64 - dl;
				return ((dl * dl) >> 5) + ((((dcr * dcr) >> 5) * 26) >> 7) + ((((dcb * dcb) >> 5) * 3) >> 7);
			};
			auto ref_linear_dist = [](const basisu::color_rgba& base, const basisu::color_rgba& p) -> int
			{
				const int dr = (int)base.r - (int)p.r, dg = (int)base.g - (int)p.g, db = (int)base.b - (int)p.b;
				return dr * dr + dg * dg + db * db;
			};

			encoder_internal_reset_cppspmd_simd_calls();
			uint32_t rng = 0xC9959AD1u;
			auto next8 = [&rng]() -> uint8_t { rng = rng * 1664525u + 1013904223u; return (uint8_t)(rng >> 24); };

#if BASISU_SUPPORT_SSE
			const bool sse_ok = basisu::g_cpu_supports_sse41;
			if (sse_ok)
			{
				static const uint32_t s_ns[] = { 0u, 1u, 2u, 3u, 4u, 5u, 7u, 8u, 15u, 16u, 17u, 23u, 32u };
				for (uint32_t ni = 0; (ni < BASISU_ARRAY_SIZE(s_ns)) && (!case_failed()); ni++)
				{
					const uint32_t n = s_ns[ni];
					for (uint32_t variant = 0; (variant < 3u) && (!case_failed()); variant++)
					{
						basisu::color_rgba pal[4];
						for (uint32_t c = 0; c < 4u; c++)
							pal[c].set(next8(), next8(), next8(), 255u);
						if (variant == 2u)
							pal[2] = pal[1]; // force exact selector tie (must pick lowest index 1 over 2!)

						std::vector<basisu::color_rgba> src(basisu::maximum<uint32_t>(n, 1u));
						std::vector<uint8_t> sels(basisu::maximum<uint32_t>(n, 1u), 0u);
						for (uint32_t i = 0; i < n; i++)
						{
							src[i].set(next8(), next8(), next8(), next8());
							sels[i] = (variant == 1u) ? (uint8_t)(ni & 3u) : (uint8_t)(next8() & 3u); // variant 1 hits s0==s1==s2==s3 fast path
						}

						// Scalar reference values
						int64_t ref_pd = 0, ref_ld = 0, ref_fp = 0, ref_fl = 0;
						std::vector<uint8_t> ref_sp(n), ref_sl(n);
						for (uint32_t i = 0; i < n; i++)
						{
							ref_pd += ref_percep_dist(pal[sels[i]], src[i]);
							ref_ld += ref_linear_dist(pal[sels[i]], src[i]);
							int bp = INT_MAX, bs_p = 0, bl = INT_MAX, bs_l = 0;
							for (int s = 0; s < 4; s++)
							{
								const int dp = ref_percep_dist(pal[s], src[i]);
								if (dp < bp) { bp = dp; bs_p = s; }
								const int dl = ref_linear_dist(pal[s], src[i]);
								if (dl < bl) { bl = dl; bs_l = s; }
							}
							ref_fp += bp; ref_sp[i] = (uint8_t)bs_p;
							ref_fl += bl; ref_sl[i] = (uint8_t)bs_l;
						}

						// 0 & 1: perceptual_distance_rgb_4_N_sse41 & linear_distance_rgb_4_N_sse41
						int64_t got_pd = -1, got_ld = -1;
						perceptual_distance_rgb_4_N_sse41(&got_pd, sels.data(), pal, src.data(), n, INT64_MAX);
						linear_distance_rgb_4_N_sse41(&got_ld, sels.data(), pal, src.data(), n, INT64_MAX);
						if ((got_pd != ref_pd) || (got_ld != ref_ld))
						{
							case_fail("cppspmd distance n=%u v=%u mismatch (pd %lld/%lld, ld %lld/%lld)",
								n, variant, (long long)got_pd, (long long)ref_pd, (long long)got_ld, (long long)ref_ld);
							break;
						}
						// Early-out check (>= early_out_err)
						if (ref_pd > 1)
						{
							int64_t eo_pd = -1;
							perceptual_distance_rgb_4_N_sse41(&eo_pd, sels.data(), pal, src.data(), n, ref_pd / 2);
							if (eo_pd < (ref_pd / 2))
							{
								case_fail("cppspmd perceptual early-out n=%u returned %lld < thresh %lld", n, (long long)eo_pd, (long long)(ref_pd / 2));
								break;
							}
						}
						if (ref_ld > 1)
						{
							int64_t eo_ld = -1;
							linear_distance_rgb_4_N_sse41(&eo_ld, sels.data(), pal, src.data(), n, ref_ld / 2);
							if (eo_ld < (ref_ld / 2))
							{
								case_fail("cppspmd linear early-out n=%u returned %lld < thresh %lld", n, (long long)eo_ld, (long long)(ref_ld / 2));
								break;
							}
						}

						// 2 & 3: find_selectors_{perceptual,linear}_rgb_4_N_sse41 (+ guard bytes after n)
						const size_t kSelGuard = 16u;
						std::vector<uint8_t> got_sp(kSelGuard + n + kSelGuard, 0xA5);
						std::vector<uint8_t> got_sl(kSelGuard + n + kSelGuard, 0xA5);
						int64_t got_fp = -1, got_fl = -1;
						find_selectors_perceptual_rgb_4_N_sse41(&got_fp, got_sp.data() + kSelGuard, pal, src.data(), n, INT64_MAX);
						find_selectors_linear_rgb_4_N_sse41(&got_fl, got_sl.data() + kSelGuard, pal, src.data(), n, INT64_MAX);
						bool sel_guards = true;
						for (size_t g = 0; g < kSelGuard; g++)
							if ((got_sp[g] != 0xA5u) || (got_sp[kSelGuard + n + g] != 0xA5u) ||
								(got_sl[g] != 0xA5u) || (got_sl[kSelGuard + n + g] != 0xA5u))
								sel_guards = false;
						if (!sel_guards || (got_fp != ref_fp) || (got_fl != ref_fl) ||
							(n && (memcmp(got_sp.data() + kSelGuard, ref_sp.data(), n) != 0)) ||
							(n && (memcmp(got_sl.data() + kSelGuard, ref_sl.data(), n) != 0)))
						{
							case_fail("cppspmd find_selectors n=%u v=%u mismatch (guards=%d fp %lld/%lld fl %lld/%lld)",
								n, variant, (int)sel_guards, (long long)got_fp, (long long)ref_fp, (long long)got_fl, (long long)ref_fl);
							break;
						}

						// 4 & 5: find_lowest_error_{perceptual,linear}_rgb_4_N_sse41 (+ early-out)
						int64_t got_lp = -1, got_ll = -1;
						find_lowest_error_perceptual_rgb_4_N_sse41(&got_lp, pal, src.data(), n, INT64_MAX);
						find_lowest_error_linear_rgb_4_N_sse41(&got_ll, pal, src.data(), n, INT64_MAX);
						if ((got_lp != ref_fp) || (got_ll != ref_fl))
						{
							case_fail("cppspmd find_lowest_error n=%u v=%u mismatch (lp %lld/%lld ll %lld/%lld)",
								n, variant, (long long)got_lp, (long long)ref_fp, (long long)got_ll, (long long)ref_fl);
							break;
						}
						if (ref_fp > 2)
						{
							int64_t eo_lp = -1;
							find_lowest_error_perceptual_rgb_4_N_sse41(&eo_lp, pal, src.data(), n, ref_fp / 2);
							if (eo_lp <= (ref_fp / 2))
							{
								case_fail("cppspmd find_lowest perceptual early-out n=%u returned %lld <= thresh %lld", n, (long long)eo_lp, (long long)(ref_fp / 2));
								break;
							}
						}
						if (ref_fl > 2)
						{
							int64_t eo_ll = -1;
							find_lowest_error_linear_rgb_4_N_sse41(&eo_ll, pal, src.data(), n, ref_fl / 2);
							if (eo_ll <= (ref_fl / 2))
							{
								case_fail("cppspmd find_lowest linear early-out n=%u returned %lld <= thresh %lld", n, (long long)eo_ll, (long long)(ref_fl / 2));
								break;
							}
						}
					}
				}

				// 6: update_covar_matrix_16x16_sse41 across num_vecs = {0, 1, 3, 17} with indirect indices and guard floats
				static const uint32_t s_nv[] = { 0u, 1u, 3u, 17u };
				for (uint32_t nvi = 0; (nvi < BASISU_ARRAY_SIZE(s_nv)) && (!case_failed()); nvi++)
				{
					const uint32_t nv = s_nv[nvi];
					std::vector<std::pair<basisu::vec16F, uint64_t>> pool(24u);
					for (uint32_t p = 0; p < 24u; p++)
					{
						for (uint32_t j = 0; j < 16u; j++)
							pool[p].first[j] = ((float)(int)next8() - 128.0f) * 0.25f;
						pool[p].second = 1ull + (next8() & 15u);
					}
					float origin[16];
					for (uint32_t j = 0; j < 16u; j++)
						origin[j] = ((float)(int)next8() - 128.0f) * 0.125f;
					std::vector<uint32_t> idxs(basisu::maximum<uint32_t>(nv, 1u), 0u);
					for (uint32_t k = 0; k < nv; k++)
						idxs[k] = (k * 7u + nvi) % 24u;

					float ref_mat[16][16];
					memset(ref_mat, 0, sizeof(ref_mat));
					for (uint32_t k = 0; k < nv; k++)
					{
						const auto& entry = pool[idxs[k]];
						const float w = (float)entry.second;
						float v[16];
						for (uint32_t j = 0; j < 16u; j++)
							v[j] = entry.first[j] - origin[j];
						for (uint32_t r = 0; r < 16u; r++)
							for (uint32_t c = 0; c < 16u; c++)
								ref_mat[r][c] += v[r] * (v[c] * w);
					}

					const float kFGuard = -99999.25f;
					float got_buf[8 + 256 + 8];
					for (uint32_t i = 0; i < BASISU_ARRAY_SIZE(got_buf); i++)
						got_buf[i] = kFGuard;
					update_covar_matrix_16x16_sse41(nv, pool.data(), origin, idxs.data(), got_buf + 8);

					for (uint32_t g = 0; g < 8u; g++)
					{
						if ((got_buf[g] != kFGuard) || (got_buf[8u + 256u + g] != kFGuard))
						{
							case_fail("cppspmd update_covar_matrix_16x16 nv=%u clobbered guard floats", nv);
							break;
						}
					}
					for (uint32_t r = 0; (r < 16u) && (!case_failed()); r++)
					{
						for (uint32_t c = 0; c < 16u; c++)
						{
							const float gval = got_buf[8u + r * 16u + c];
							const float rval = ref_mat[r][c];
							const float tol = 1e-5f * basisu::maximum(1.0f, fabsf(rval));
							if (!std::isfinite(gval) || (fabsf(gval - rval) > tol))
							{
								case_fail("cppspmd update_covar_matrix_16x16 nv=%u (%u,%u): got %.6g ref %.6g", nv, r, c, (double)gval, (double)rval);
								break;
							}
						}
					}
				}
			}
#else
			const bool sse_ok = false;
			(void)ref_percep_dist;
			(void)ref_linear_dist;
			(void)next8;
#endif

			if (!case_failed())
			{
				static const char* const s_cpp_names[7] = {
					"perceptual_distance", "linear_distance",
					"find_selectors_perceptual", "find_selectors_linear",
					"find_lowest_perceptual", "find_lowest_linear",
					"update_covar_16x16"
				};
				for (uint32_t k = 0; k < 7u; k++)
				{
					const uint64_t hits = encoder_internal_cppspmd_simd_calls(k);
					vlog("  encoder_cppspmd_exact kernel[%u] %s: hits=%llu\n", k, s_cpp_names[k], (unsigned long long)hits);
					if (sse_ok && (hits == 0))
						case_fail("simd/encoder_cppspmd_exact: cppspmd kernel '%s' never fired (expected > 0)", s_cpp_names[k]);
					if (!sse_ok && (hits != 0))
						case_fail("simd/encoder_cppspmd_exact: cppspmd kernel '%s' fired %llu times on scalar build (expected 0)", s_cpp_names[k], (unsigned long long)hits);
				}
			}
			case_end();
		}

		// simd/etc1f_exact: verify all 6 Z_231_T8 etc1f real-time ETC1 encoder SIMD leaf kernels
		// (PackETC1Fast, PackETC1Skewed, PackETC1Solid, PackETC1SolidSubblocks, PackETC1Grayscale,
		// PackETC1GraySolidSubblocks) across SSE 4.1, WASM SIMD128, and ARM64 NEON against scalar
		// bit-exactness, covering all Z_231_T8 edge cases, tight exact-sized heap inputs (no trailing
		// padding), unaligned offsets 0..15 with 0xA5 writable dst guards, 20k/100k PRNG mixed blocks,
		// E2E basisu_rt_encode_image(_etc1_rgb_a) parity, and all 6 leaf dispatch hooks.
		// Never skips on scalar builds (verifies scalar invariants and asserts all 6 hooks == 0).
		if (case_begin("simd/etc1f_exact"))
		{
#if BASISD_SUPPORT_XUASTC
			// deblock_internal_expected_backend() also gates on !BASISD_IS_BIG_ENDIAN inside at_transcoder.cpp
			const bool simd_ok = (deblock_internal_expected_backend() != (uint32_t)basist::cDeblockScalar) &&
				(mip_internal_simd_kind() != 0) && basist::basisu_transcoder_is_simd_available();
			simd_restore_guard simd_guard(false);
			if (simd_ok)
			{
				if (basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/etc1f_exact: SIMD still enabled after transcoder_internal_set_simd(false)");
				transcoder_internal_set_simd(true);
				if (!basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/etc1f_exact: SIMD not enabled after transcoder_internal_set_simd(true)");
			}

			static const char* const s_etc1f_kernel_names[basist::etc1f::cETC1FSimd_Count] = {
				"PackETC1Fast",
				"PackETC1Skewed",
				"PackETC1Solid",
				"PackETC1SolidSubblocks",
				"PackETC1Grayscale",
				"PackETC1GraySolidSubblocks"
			};
			uint64_t etc1f_off_calls[basist::etc1f::cETC1FSimd_Count] = {};
			uint64_t etc1f_on_calls[basist::etc1f::cETC1FSimd_Count] = {};
			auto add_etc1f_calls = [](uint64_t dst[basist::etc1f::cETC1FSimd_Count])
			{
				for (uint32_t k = 0; k < (uint32_t)basist::etc1f::cETC1FSimd_Count; k++)
					dst[k] += transcoder_internal_etc1f_simd_calls((basist::etc1f::etc1f_simd_kernel_id)k);
			};

			uint32_t x87_diff_blocks = 0, x87_max_ch = 0;
			double x87_max_diff_rmse = 0.0, x87_max_src_rmse_delta = 0.0;
			const char* x87_first_tag = "";

			auto decode_etc1_block_rgba = [](const uint8_t blk[8], color_rgba out16[16]) -> bool
			{
				basisu::etc_block eb;
				memcpy(&eb, blk, 8);
				basisu::color_rgba tmp[16];
				if (!basisu::unpack_etc1(eb, tmp, false))
					return false;
				for (uint32_t i = 0; i < 16u; i++)
					out16[i].set(tmp[i].r, tmp[i].g, tmp[i].b, 255u);
				return true;
			};

			auto check_etc1_x87_or_fail = [&](const char* tag, uint32_t idx, const color_rgba src_rgb[16],
				const uint8_t blk_sc[8], const uint8_t blk_si[8], bool allow_x87) -> bool
			{
				if (memcmp(blk_sc, blk_si, 8) == 0)
					return true;
				if (!is_x87_fp || !allow_x87)
				{
					case_fail("simd/etc1f_exact %s[%u]: SIMD output differs from scalar "
						"(sc=%02X%02X%02X%02X%02X%02X%02X%02X si=%02X%02X%02X%02X%02X%02X%02X%02X)",
						tag, idx,
						blk_sc[0], blk_sc[1], blk_sc[2], blk_sc[3], blk_sc[4], blk_sc[5], blk_sc[6], blk_sc[7],
						blk_si[0], blk_si[1], blk_si[2], blk_si[3], blk_si[4], blk_si[5], blk_si[6], blk_si[7]);
					return false;
				}
				color_rgba src_opaque[16], dec_sc[16], dec_si[16];
				for (uint32_t i = 0; i < 16u; i++)
					src_opaque[i].set(src_rgb[i].r, src_rgb[i].g, src_rgb[i].b, 255u);
				if (!decode_etc1_block_rgba(blk_sc, dec_sc) || !decode_etc1_block_rgba(blk_si, dec_si))
				{
					case_fail("simd/etc1f_exact %s[%u]: unpack_etc1 failed on x87 diff", tag, idx);
					return false;
				}
				double diff_rmse = 0.0, src_rmse_sc = 0.0, src_rmse_si = 0.0, src_rmse_delta = 0.0;
				uint32_t max_ch = 0;
				measure_4x4_rgba_diff(src_opaque, dec_sc, dec_si, diff_rmse, max_ch, src_rmse_sc, src_rmse_si, src_rmse_delta);
				if (!x87_block_close(diff_rmse, src_rmse_sc, src_rmse_si, src_rmse_delta))
				{
					case_fail("simd/etc1f_exact %s[%u]: x87 scalar vs SSE decoded pixels diverged "
						"(diff_rmse=%.2f max_ch=%u src_rmse sc=%.2f si=%.2f delta=%.2f)",
						tag, idx, diff_rmse, max_ch, src_rmse_sc, src_rmse_si, src_rmse_delta);
					return false;
				}
				if (x87_diff_blocks == 0u)
					x87_first_tag = tag;
				x87_diff_blocks++;
				if (diff_rmse > x87_max_diff_rmse) x87_max_diff_rmse = diff_rmse;
				if (max_ch > x87_max_ch) x87_max_ch = max_ch;
				if (src_rmse_delta > x87_max_src_rmse_delta) x87_max_src_rmse_delta = src_rmse_delta;
				return true;
			};

			// Non-trivial sentinel values seeded into the ETC2 memo slot of pack_etc1_etc2_state:
			// etc1f must NEVER mutate m_prev_solid_etc1_etc2_rgb or m_prev_solid_etc1_etc2_block (scalar or SIMD).
			const uint32_t kEtc2RgbSentinel = 0x00A55A3Cu;
			const uint64_t kEtc2BlkSentinel = 0xDEADBEEFCAFE1234ull;
			auto seed_etc2_sentinel = [&](basist::pack_etc1_etc2_state& st)
			{
				st.m_prev_solid_etc1_etc2_rgb = kEtc2RgbSentinel;
				st.m_prev_solid_etc1_etc2_block = kEtc2BlkSentinel;
			};
			auto check_etc2_sentinel = [&](const basist::pack_etc1_etc2_state& st, uint32_t exp_rgb, uint64_t exp_blk,
				const char* where, const char* tag, uint32_t idx) -> bool
			{
				if ((st.m_prev_solid_etc1_etc2_rgb != exp_rgb) || (st.m_prev_solid_etc1_etc2_block != exp_blk))
				{
					case_fail("simd/etc1f_exact %s[%u]: %s mutated ETC2 memo slot (got %08X/%016llX, expected %08X/%016llX)",
						tag, idx, where, st.m_prev_solid_etc1_etc2_rgb, (unsigned long long)st.m_prev_solid_etc1_etc2_block,
						exp_rgb, (unsigned long long)exp_blk);
					return false;
				}
				return true;
			};

			// Helper: compare pack_etc1 SIMD vs scalar using tight exact-sized read-only heap buffer (NO trailing bytes) + 0xA5 dst guards.
			auto check_pack_etc1 = [&](const char* tag, uint32_t idx, const color_rgba px[16],
				uint32_t src_ofs = 0u, uint32_t dst_ofs = 0u, bool allow_x87 = true) -> bool
			{
				const size_t kGuard = 16u;
				std::vector<uint8_t> tight_src(src_ofs + 64u, 0xCC);
				memcpy(tight_src.data() + src_ofs, px, 64u);
				const color_rgba* pTightPx = reinterpret_cast<const color_rgba*>(tight_src.data() + src_ofs);

				std::vector<uint8_t> dst_sc(kGuard + dst_ofs + 8u + kGuard, 0xA5);
				std::vector<uint8_t> dst_si(kGuard + dst_ofs + 8u + kGuard, 0xA5);
				uint8_t* pSc = dst_sc.data() + kGuard + dst_ofs;
				uint8_t* pSi = dst_si.data() + kGuard + dst_ofs;

				basist::pack_etc1_etc2_state st_sc, st_si;
				seed_etc2_sentinel(st_sc);
				seed_etc2_sentinel(st_si);
				transcoder_internal_reset_etc1f_simd_calls();
				transcoder_internal_set_simd(false);
				basist::etc1f::pack_etc1(pSc, pTightPx, st_sc);
				add_etc1f_calls(etc1f_off_calls);

				auto guards_intact = [&](const std::vector<uint8_t>& buf) -> bool
				{
					for (size_t i = 0; i < buf.size(); i++)
					{
						if ((i < kGuard + dst_ofs) || (i >= kGuard + dst_ofs + 8u))
							if (buf[i] != 0xA5u)
								return false;
					}
					return true;
				};

				if (!guards_intact(dst_sc))
				{
					case_fail("simd/etc1f_exact %s[%u]: scalar pack_etc1 clobbered dst guards (dst_ofs=%u)", tag, idx, dst_ofs);
					return false;
				}
				if (!check_etc2_sentinel(st_sc, kEtc2RgbSentinel, kEtc2BlkSentinel, "scalar pack_etc1", tag, idx))
					return false;
				if (!simd_ok)
				{
					color_rgba dec[16];
					if (!decode_etc1_block_rgba(pSc, dec))
					{
						case_fail("simd/etc1f_exact %s[%u]: scalar pack_etc1 emitted invalid ETC1 block", tag, idx);
						return false;
					}
					return true;
				}

				transcoder_internal_reset_etc1f_simd_calls();
				transcoder_internal_set_simd(true);
				basist::etc1f::pack_etc1(pSi, pTightPx, st_si);
				add_etc1f_calls(etc1f_on_calls);

				if (!guards_intact(dst_si))
				{
					case_fail("simd/etc1f_exact %s[%u]: SIMD pack_etc1 clobbered dst guards (src_ofs=%u dst_ofs=%u)", tag, idx, src_ofs, dst_ofs);
					return false;
				}
				if (!check_etc2_sentinel(st_si, kEtc2RgbSentinel, kEtc2BlkSentinel, "SIMD pack_etc1", tag, idx))
					return false;
				if (!check_etc1_x87_or_fail(tag, idx, px, pSc, pSi, allow_x87))
					return false;
				if ((memcmp(pSc, pSi, 8) == 0) &&
					((st_sc.m_prev_solid_etc1_rgb != st_si.m_prev_solid_etc1_rgb) ||
					 (st_sc.m_prev_solid_etc1_block != st_si.m_prev_solid_etc1_block)))
				{
					case_fail("simd/etc1f_exact %s[%u]: pack_etc1 memo state mismatch", tag, idx);
					return false;
				}
				return true;
			};

			// Helper: compare pack_etc1_grayscale SIMD vs scalar using tight exact-sized 16-byte heap buffer + 0xA5 dst guards.
			auto check_pack_gray = [&](const char* tag, uint32_t idx, const uint8_t y16[16],
				uint32_t src_ofs = 0u, uint32_t dst_ofs = 0u, bool allow_x87 = true) -> bool
			{
				const size_t kGuard = 16u;
				std::vector<uint8_t> tight_src(src_ofs + 16u, 0xCC);
				memcpy(tight_src.data() + src_ofs, y16, 16u);
				const uint8_t* pTightY = tight_src.data() + src_ofs;

				std::vector<uint8_t> dst_sc(kGuard + dst_ofs + 8u + kGuard, 0xA5);
				std::vector<uint8_t> dst_si(kGuard + dst_ofs + 8u + kGuard, 0xA5);
				uint8_t* pSc = dst_sc.data() + kGuard + dst_ofs;
				uint8_t* pSi = dst_si.data() + kGuard + dst_ofs;

				basist::pack_etc1_etc2_state st_sc, st_si;
				seed_etc2_sentinel(st_sc);
				seed_etc2_sentinel(st_si);
				transcoder_internal_reset_etc1f_simd_calls();
				transcoder_internal_set_simd(false);
				basist::etc1f::pack_etc1_grayscale(pSc, pTightY, st_sc);
				add_etc1f_calls(etc1f_off_calls);

				auto guards_intact = [&](const std::vector<uint8_t>& buf) -> bool
				{
					for (size_t i = 0; i < buf.size(); i++)
					{
						if ((i < kGuard + dst_ofs) || (i >= kGuard + dst_ofs + 8u))
							if (buf[i] != 0xA5u)
								return false;
					}
					return true;
				};

				if (!guards_intact(dst_sc))
				{
					case_fail("simd/etc1f_exact %s[%u]: scalar pack_etc1_grayscale clobbered dst guards", tag, idx);
					return false;
				}
				if (!check_etc2_sentinel(st_sc, kEtc2RgbSentinel, kEtc2BlkSentinel, "scalar pack_etc1_grayscale", tag, idx))
					return false;
				if (!simd_ok)
				{
					color_rgba dec[16];
					if (!decode_etc1_block_rgba(pSc, dec))
					{
						case_fail("simd/etc1f_exact %s[%u]: scalar pack_etc1_grayscale emitted invalid ETC1 block", tag, idx);
						return false;
					}
					return true;
				}

				transcoder_internal_reset_etc1f_simd_calls();
				transcoder_internal_set_simd(true);
				basist::etc1f::pack_etc1_grayscale(pSi, pTightY, st_si);
				add_etc1f_calls(etc1f_on_calls);

				if (!guards_intact(dst_si))
				{
					case_fail("simd/etc1f_exact %s[%u]: SIMD pack_etc1_grayscale clobbered dst guards", tag, idx);
					return false;
				}
				if (!check_etc2_sentinel(st_si, kEtc2RgbSentinel, kEtc2BlkSentinel, "SIMD pack_etc1_grayscale", tag, idx))
					return false;
				color_rgba gray_rgba[16];
				for (uint32_t i = 0; i < 16u; i++)
					gray_rgba[i].set(y16[i], y16[i], y16[i], 255u);
				return check_etc1_x87_or_fail(tag, idx, gray_rgba, pSc, pSi, allow_x87);
			};

			// Helper: verify 0xA5 guard bytes outside [payload_ofs, payload_ofs + payload_len).
			auto check_guard_bytes = [](const std::vector<uint8_t>& buf, size_t payload_ofs, size_t payload_len) -> bool
			{
				for (size_t i = 0; i < buf.size(); i++)
				{
					if ((i < payload_ofs) || (i >= payload_ofs + payload_len))
						if (buf[i] != 0xA5u)
							return false;
				}
				return true;
			};

			// Helper: compare pack_etc1_solid (strictly integer, never relaxed on x87).
			auto check_pack_solid = [&](const char* tag, uint32_t idx, const color_rgba& c,
				basist::pack_etc1_etc2_state& st_sc, basist::pack_etc1_etc2_state& st_si,
				bool init_flag = false, uint32_t dst_ofs = 0u) -> bool
			{
				const size_t kGuard = 16u;
				std::vector<uint8_t> dst_sc(kGuard + dst_ofs + 8u + kGuard, 0xA5);
				std::vector<uint8_t> dst_si(kGuard + dst_ofs + 8u + kGuard, 0xA5);
				uint8_t* pSc = dst_sc.data() + kGuard + dst_ofs;
				uint8_t* pSi = dst_si.data() + kGuard + dst_ofs;

				const uint32_t orig_sc_etc2_rgb = st_sc.m_prev_solid_etc1_etc2_rgb;
				const uint64_t orig_sc_etc2_blk = st_sc.m_prev_solid_etc1_etc2_block;
				const uint32_t orig_si_etc2_rgb = st_si.m_prev_solid_etc1_etc2_rgb;
				const uint64_t orig_si_etc2_blk = st_si.m_prev_solid_etc1_etc2_block;

				transcoder_internal_reset_etc1f_simd_calls();
				transcoder_internal_set_simd(false);
				basist::etc1f::pack_etc1_solid(pSc, c, st_sc, init_flag);
				add_etc1f_calls(etc1f_off_calls);

				if (!check_guard_bytes(dst_sc, kGuard + dst_ofs, 8u))
				{
					case_fail("simd/etc1f_exact %s[%u]: scalar pack_etc1_solid clobbered dst guards (dst_ofs=%u)", tag, idx, dst_ofs);
					return false;
				}
				if (!check_etc2_sentinel(st_sc, orig_sc_etc2_rgb, orig_sc_etc2_blk, "scalar pack_etc1_solid", tag, idx))
					return false;
				if (!simd_ok)
				{
					color_rgba dec[16];
					if (!decode_etc1_block_rgba(pSc, dec))
					{
						case_fail("simd/etc1f_exact %s[%u]: scalar pack_etc1_solid emitted invalid ETC1 block", tag, idx);
						return false;
					}
					return true;
				}

				transcoder_internal_reset_etc1f_simd_calls();
				transcoder_internal_set_simd(true);
				basist::etc1f::pack_etc1_solid(pSi, c, st_si, init_flag);
				const uint64_t init_hits = transcoder_internal_etc1f_simd_total_calls();
				if (init_flag)
				{
					if (init_hits != 0)
					{
						case_fail("simd/etc1f_exact %s[%u]: pack_etc1_solid(init_flag=true) fired SIMD hook %llu times (expected 0)",
							tag, idx, (unsigned long long)init_hits);
						return false;
					}
				}
				else
				{
					add_etc1f_calls(etc1f_on_calls);
				}

				if (!check_guard_bytes(dst_si, kGuard + dst_ofs, 8u))
				{
					case_fail("simd/etc1f_exact %s[%u]: SIMD pack_etc1_solid clobbered dst guards (dst_ofs=%u)", tag, idx, dst_ofs);
					return false;
				}
				if (!check_etc2_sentinel(st_si, orig_si_etc2_rgb, orig_si_etc2_blk, "SIMD pack_etc1_solid", tag, idx))
					return false;
				if ((memcmp(dst_sc.data(), dst_si.data(), dst_sc.size()) != 0) ||
					(st_sc.m_prev_solid_etc1_rgb != st_si.m_prev_solid_etc1_rgb) ||
					(st_sc.m_prev_solid_etc1_block != st_si.m_prev_solid_etc1_block))
				{
					case_fail("simd/etc1f_exact %s[%u]: pack_etc1_solid(%u,%u,%u,%u init=%d) mismatch or clobbered guards",
						tag, idx, c.r, c.g, c.b, c.a, (int)init_flag);
					return false;
				}
				return true;
			};

			// Helper: compare pack_etc1_solid_subblocks (strictly integer, never relaxed on x87).
			auto check_solid_subblocks = [&](const char* tag, uint32_t idx, const color_rgba means[2], uint32_t flip, uint32_t dst_ofs = 0u) -> bool
			{
				const size_t kGuard = 16u;
				std::vector<uint8_t> dst_sc(kGuard + dst_ofs + 8u + kGuard, 0xA5);
				std::vector<uint8_t> dst_si(kGuard + dst_ofs + 8u + kGuard, 0xA5);
				uint8_t* pSc = dst_sc.data() + kGuard + dst_ofs;
				uint8_t* pSi = dst_si.data() + kGuard + dst_ofs;

				transcoder_internal_reset_etc1f_simd_calls();
				transcoder_internal_set_simd(false);
				basist::etc1f::pack_etc1_solid_subblocks(pSc, nullptr, means, flip);
				add_etc1f_calls(etc1f_off_calls);

				if (!check_guard_bytes(dst_sc, kGuard + dst_ofs, 8u))
				{
					case_fail("simd/etc1f_exact %s[%u]: scalar pack_etc1_solid_subblocks clobbered dst guards (dst_ofs=%u)", tag, idx, dst_ofs);
					return false;
				}
				if (!simd_ok)
				{
					color_rgba dec[16];
					if (!decode_etc1_block_rgba(pSc, dec))
					{
						case_fail("simd/etc1f_exact %s[%u]: scalar pack_etc1_solid_subblocks emitted invalid ETC1 block", tag, idx);
						return false;
					}
					return true;
				}

				transcoder_internal_reset_etc1f_simd_calls();
				transcoder_internal_set_simd(true);
				basist::etc1f::pack_etc1_solid_subblocks(pSi, nullptr, means, flip);
				add_etc1f_calls(etc1f_on_calls);

				if (!check_guard_bytes(dst_si, kGuard + dst_ofs, 8u))
				{
					case_fail("simd/etc1f_exact %s[%u]: SIMD pack_etc1_solid_subblocks clobbered dst guards (dst_ofs=%u)", tag, idx, dst_ofs);
					return false;
				}
				if (memcmp(dst_sc.data(), dst_si.data(), dst_sc.size()) != 0)
				{
					case_fail("simd/etc1f_exact %s[%u]: pack_etc1_solid_subblocks flip=%u mismatch or clobbered guards", tag, idx, flip);
					return false;
				}
				return true;
			};

			// Helper: compare pack_etc1_grayscale_solid_subblocks (strictly integer, never relaxed on x87).
			auto check_gray_solid_subblocks = [&](const char* tag, uint32_t idx, const uint8_t means[2], uint32_t flip, uint32_t dst_ofs = 0u) -> bool
			{
				const size_t kGuard = 16u;
				std::vector<uint8_t> dst_sc(kGuard + dst_ofs + 8u + kGuard, 0xA5);
				std::vector<uint8_t> dst_si(kGuard + dst_ofs + 8u + kGuard, 0xA5);
				uint8_t* pSc = dst_sc.data() + kGuard + dst_ofs;
				uint8_t* pSi = dst_si.data() + kGuard + dst_ofs;

				transcoder_internal_reset_etc1f_simd_calls();
				transcoder_internal_set_simd(false);
				basist::etc1f::pack_etc1_grayscale_solid_subblocks(pSc, nullptr, means, flip);
				add_etc1f_calls(etc1f_off_calls);

				if (!check_guard_bytes(dst_sc, kGuard + dst_ofs, 8u))
				{
					case_fail("simd/etc1f_exact %s[%u]: scalar pack_etc1_grayscale_solid_subblocks clobbered dst guards (dst_ofs=%u)", tag, idx, dst_ofs);
					return false;
				}
				if (!simd_ok)
				{
					color_rgba dec[16];
					if (!decode_etc1_block_rgba(pSc, dec))
					{
						case_fail("simd/etc1f_exact %s[%u]: scalar pack_etc1_grayscale_solid_subblocks emitted invalid ETC1 block", tag, idx);
						return false;
					}
					return true;
				}

				transcoder_internal_reset_etc1f_simd_calls();
				transcoder_internal_set_simd(true);
				basist::etc1f::pack_etc1_grayscale_solid_subblocks(pSi, nullptr, means, flip);
				add_etc1f_calls(etc1f_on_calls);

				if (!check_guard_bytes(dst_si, kGuard + dst_ofs, 8u))
				{
					case_fail("simd/etc1f_exact %s[%u]: SIMD pack_etc1_grayscale_solid_subblocks clobbered dst guards (dst_ofs=%u)", tag, idx, dst_ofs);
					return false;
				}
				if (memcmp(dst_sc.data(), dst_si.data(), dst_sc.size()) != 0)
				{
					case_fail("simd/etc1f_exact %s[%u]: pack_etc1_grayscale_solid_subblocks flip=%u mismatch or clobbered guards", tag, idx, flip);
					return false;
				}
				return true;
			};

			// 1. All 256 solid grays via pack_etc1_solid (init_flag=false/true), pack_etc1, and pack_etc1_grayscale.
			for (uint32_t g = 0; (g < 256u) && (!case_failed()); g++)
			{
				basist::pack_etc1_etc2_state st_sc, st_si, st_init_sc, st_init_si;
				seed_etc2_sentinel(st_sc);
				seed_etc2_sentinel(st_si);
				seed_etc2_sentinel(st_init_sc);
				seed_etc2_sentinel(st_init_si);
				const color_rgba gc((uint8_t)g, (uint8_t)g, (uint8_t)g, (uint8_t)((g * 37u) & 255u));
				if (!check_pack_solid("gray_solid", g, gc, st_sc, st_si, false))
					break;
				if (!check_pack_solid("gray_solid_init", g, gc, st_init_sc, st_init_si, true))
					break;

				uint8_t blk_g[8];
				basist::pack_etc1_etc2_state st_chk;
				transcoder_internal_set_simd(simd_ok);
				basist::etc1f::pack_etc1_solid(blk_g, gc, st_chk, false);
				color_rgba dec[16];
				if (!decode_etc1_block_rgba(blk_g, dec))
				{
					case_fail("simd/etc1f_exact gray_solid[%u]: unpack_etc1 failed", g);
					break;
				}
				for (uint32_t p = 0; p < 16u; p++)
				{
					if ((dec[p].r != g) || (dec[p].g != g) || (dec[p].b != g))
					{
						case_fail("simd/etc1f_exact gray_solid[%u]: decoded (%u,%u,%u) != exact gray %u", g, dec[p].r, dec[p].g, dec[p].b, g);
						break;
					}
				}

				color_rgba px[16];
				uint8_t y16[16];
				for (uint32_t p = 0; p < 16u; p++)
				{
					px[p].set((uint8_t)g, (uint8_t)g, (uint8_t)g, (uint8_t)(p * 17u));
					y16[p] = (uint8_t)g;
				}
				if (!check_pack_etc1("solid_gray_px", g, px, 0u, 0u, false))
					break;
				if (!check_pack_gray("solid_gray_y", g, y16, 0u, 0u, false))
					break;
			}

			// 2. Solid RGB with varying alpha, memo hit/miss state parity, and single-lane RGB diffs.
			if (!case_failed())
			{
				basist::pack_etc1_etc2_state st_sc, st_si;
				seed_etc2_sentinel(st_sc);
				seed_etc2_sentinel(st_si);
				const color_rgba cA(123, 45, 210, 17);
				const color_rgba cA_diffA(123, 45, 210, 240);
				const color_rgba cGray(126, 126, 126, 99);
				const color_rgba cB(17, 34, 51, 255);
				const color_rgba cC(8, 16, 24, 0);

				if (check_pack_solid("memo_miss_A", 0u, cA, st_sc, st_si, false))
				{
					const size_t kGuard = 16u;
					const uint32_t saved_sc_rgb = st_sc.m_prev_solid_etc1_rgb;
					const uint64_t saved_sc_blk = st_sc.m_prev_solid_etc1_block;
					const uint32_t saved_si_rgb = st_si.m_prev_solid_etc1_rgb;
					const uint64_t saved_si_blk = st_si.m_prev_solid_etc1_block;

					std::vector<uint8_t> hit_sc(kGuard + 8u + kGuard, 0xA5);
					uint8_t* pHitSc = hit_sc.data() + kGuard;
					transcoder_internal_reset_etc1f_simd_calls();
					transcoder_internal_set_simd(false);
					basist::etc1f::pack_etc1_solid(pHitSc, cA_diffA, st_sc, false);
					if (!check_guard_bytes(hit_sc, kGuard, 8u))
						case_fail("simd/etc1f_exact: scalar memo hit clobbered dst guards");
					else if (!check_etc2_sentinel(st_sc, kEtc2RgbSentinel, kEtc2BlkSentinel, "scalar memo_hit_A", "memo_hit_A", 0u))
					{ /* failed */ }
					else if ((st_sc.m_prev_solid_etc1_rgb != saved_sc_rgb) || (st_sc.m_prev_solid_etc1_block != saved_sc_blk))
						case_fail("simd/etc1f_exact: scalar memo hit mutated ETC1 memo state");

					if (!case_failed() && simd_ok)
					{
						std::vector<uint8_t> hit_si(kGuard + 8u + kGuard, 0xA5);
						uint8_t* pHitSi = hit_si.data() + kGuard;
						transcoder_internal_reset_etc1f_simd_calls();
						transcoder_internal_set_simd(true);
						basist::etc1f::pack_etc1_solid(pHitSi, cA_diffA, st_si, false);
						if (transcoder_internal_etc1f_simd_calls(basist::etc1f::cETC1FSimd_PackETC1Solid) != 0)
							case_fail("simd/etc1f_exact: memo hit in pack_etc1_solid unexpectedly fired PackETC1Solid hook");
						else if (!check_guard_bytes(hit_si, kGuard, 8u))
							case_fail("simd/etc1f_exact: SIMD memo hit clobbered dst guards");
						else if (!check_etc2_sentinel(st_si, kEtc2RgbSentinel, kEtc2BlkSentinel, "SIMD memo_hit_A", "memo_hit_A", 0u))
						{ /* failed */ }
						else if ((st_si.m_prev_solid_etc1_rgb != saved_si_rgb) || (st_si.m_prev_solid_etc1_block != saved_si_blk))
							case_fail("simd/etc1f_exact: SIMD memo hit mutated ETC1 memo state");
						else if (memcmp(pHitSi, pHitSc, 8) != 0)
							case_fail("simd/etc1f_exact: memo hit output mismatch");
					}
				}
				if (!case_failed()) check_pack_solid("memo_gray", 1u, cGray, st_sc, st_si, false);
				if (!case_failed()) check_pack_solid("memo_hit_after_gray", 2u, cA, st_sc, st_si, false);
				if (!case_failed()) check_pack_solid("memo_miss_B", 3u, cB, st_sc, st_si, false);
				if (!case_failed()) check_pack_solid("memo_miss_C", 4u, cC, st_sc, st_si, false);

				uint32_t s_rng = 0x5011D001u;
				auto s_next8 = [&s_rng]() -> uint8_t { s_rng = s_rng * 1664525u + 1013904223u; return (uint8_t)(s_rng >> 24); };
				auto s_next_rgba = [&s_next8]() -> color_rgba {
					const uint8_t r = s_next8(); const uint8_t g = s_next8(); const uint8_t b = s_next8(); const uint8_t a = s_next8();
					return color_rgba(r, g, b, a);
				};
				static const color_rgba s_edge_solids[] = {
					{ 0, 0, 255, 0 }, { 0, 255, 0, 1 }, { 255, 0, 0, 2 }, { 255, 255, 0, 3 },
					{ 255, 0, 255, 4 }, { 0, 255, 255, 5 }, { 1, 2, 3, 6 }, { 254, 253, 252, 7 },
					{ 127, 128, 129, 8 }, { 17, 17, 18, 9 }, { 8, 9, 10, 10 }, { 64, 128, 192, 11 },
					{ 23, 27, 67, 12 }, { 96, 122, 126, 13 }, { 129, 133, 159, 14 }, { 188, 228, 254, 15 }
				};
				for (uint32_t i = 0; (i < BASISU_ARRAY_SIZE(s_edge_solids)) && (!case_failed()); i++)
				{
					basist::pack_etc1_etc2_state ts_sc, ts_si;
					seed_etc2_sentinel(ts_sc);
					seed_etc2_sentinel(ts_si);
					check_pack_solid("solid_edge", i, s_edge_solids[i], ts_sc, ts_si, false, i & 15u);
					color_rgba px[16];
					for (uint32_t p = 0; p < 16u; p++)
						px[p].set(s_edge_solids[i].r, s_edge_solids[i].g, s_edge_solids[i].b, (uint8_t)(p * 17u + i));
					check_pack_etc1("solid_rgb_var_alpha", i, px, i & 15u, (15u - i) & 15u, false);
				}
				for (uint32_t i = 0; (i < 512u) && (!case_failed()); i++)
				{
					basist::pack_etc1_etc2_state ts_sc, ts_si;
					seed_etc2_sentinel(ts_sc);
					seed_etc2_sentinel(ts_si);
					const color_rgba c = s_next_rgba();
					check_pack_solid("solid_rand", i, c, ts_sc, ts_si, false);
				}
				for (uint32_t lane = 0; (lane < 16u) && (!case_failed()); lane++)
				{
					color_rgba px[16];
					for (uint32_t p = 0; p < 16u; p++)
						px[p].set(100, 150, 200, (uint8_t)(p * 13u));
					px[lane].b = 201;
					check_pack_etc1("solid_single_lane_diff", lane, px);
				}

				// 2b. Persistent pack_etc1_etc2_state solid-color cache lifecycle through pack_etc1():
				//     cold miss -> repeat hit (diff alpha) -> gray (leaves cache untouched) -> repeat hit ->
				//     near-flat equal-mean hit -> near-flat equal-mean miss -> different solid RGB miss -> near-flat equal gray.
				if (!case_failed())
				{
					basist::pack_etc1_etc2_state pst_sc, pst_si;
					seed_etc2_sentinel(pst_sc);
					seed_etc2_sentinel(pst_si);
					auto run_state_step = [&](const char* step_tag, const color_rgba px[16], uint64_t expected_solid_hits) -> bool
					{
						const size_t kGuard = 16u;
						std::vector<uint8_t> tight_src(64u);
						memcpy(tight_src.data(), px, 64u);
						const color_rgba* pTightPx = reinterpret_cast<const color_rgba*>(tight_src.data());

						std::vector<uint8_t> dst_sc(kGuard + 8u + kGuard, 0xA5);
						std::vector<uint8_t> dst_si(kGuard + 8u + kGuard, 0xA5);
						uint8_t* pSc = dst_sc.data() + kGuard;
						uint8_t* pSi = dst_si.data() + kGuard;

						transcoder_internal_reset_etc1f_simd_calls();
						transcoder_internal_set_simd(false);
						basist::etc1f::pack_etc1(pSc, pTightPx, pst_sc);
						add_etc1f_calls(etc1f_off_calls);
						if (!check_guard_bytes(dst_sc, kGuard, 8u))
						{
							case_fail("simd/etc1f_exact state_cache %s: scalar pack_etc1 clobbered dst guards", step_tag);
							return false;
						}
						if (!check_etc2_sentinel(pst_sc, kEtc2RgbSentinel, kEtc2BlkSentinel, "scalar state_cache", step_tag, 0u))
							return false;
						if (!simd_ok)
						{
							color_rgba dec[16];
							if (!decode_etc1_block_rgba(pSc, dec))
							{
								case_fail("simd/etc1f_exact state_cache %s: scalar pack_etc1 emitted invalid ETC1 block", step_tag);
								return false;
							}
							return true;
						}
						transcoder_internal_reset_etc1f_simd_calls();
						transcoder_internal_set_simd(true);
						basist::etc1f::pack_etc1(pSi, pTightPx, pst_si);
						const uint64_t solid_hits = transcoder_internal_etc1f_simd_calls(basist::etc1f::cETC1FSimd_PackETC1Solid);
						add_etc1f_calls(etc1f_on_calls);
						if (!check_guard_bytes(dst_si, kGuard, 8u))
						{
							case_fail("simd/etc1f_exact state_cache %s: SIMD pack_etc1 clobbered dst guards", step_tag);
							return false;
						}
						if (!check_etc2_sentinel(pst_si, kEtc2RgbSentinel, kEtc2BlkSentinel, "SIMD state_cache", step_tag, 0u))
							return false;
						if (memcmp(pSc, pSi, 8) != 0)
						{
							case_fail("simd/etc1f_exact state_cache %s: block mismatch", step_tag);
							return false;
						}
						if ((pst_sc.m_prev_solid_etc1_rgb != pst_si.m_prev_solid_etc1_rgb) ||
							(pst_sc.m_prev_solid_etc1_block != pst_si.m_prev_solid_etc1_block))
						{
							case_fail("simd/etc1f_exact state_cache %s: cache state mismatch (sc=%08X/%016llX si=%08X/%016llX)",
								step_tag, pst_sc.m_prev_solid_etc1_rgb, (unsigned long long)pst_sc.m_prev_solid_etc1_block,
								pst_si.m_prev_solid_etc1_rgb, (unsigned long long)pst_si.m_prev_solid_etc1_block);
							return false;
						}
						if (solid_hits != expected_solid_hits)
						{
							case_fail("simd/etc1f_exact state_cache %s: PackETC1Solid hits=%llu (expected %llu)",
								step_tag, (unsigned long long)solid_hits, (unsigned long long)expected_solid_hits);
							return false;
						}
						return true;
					};

					color_rgba blk_solidA[16], blk_solidA2[16], blk_gray[16], blk_nf_hit[16], blk_nf_miss[16], blk_solidB[16], blk_nf_gray[16];
					for (uint32_t i = 0; i < 16u; i++)
					{
						blk_solidA[i].set(77, 133, 211, (uint8_t)(i * 15u));
						blk_solidA2[i].set(77, 133, 211, (uint8_t)(255u - i * 11u));
						blk_gray[i].set(144, 144, 144, (uint8_t)(i * 7u));
						// Near-flat with symmetric +/-1 perturbation -> subblock_means[0] == subblock_means[1] == (77, 133, 211)
						const int d1 = (i & 1u) ? 1 : -1;
						blk_nf_hit[i].set((uint8_t)(77 + d1), (uint8_t)(133 + d1), (uint8_t)(211 + d1), 255u);
						// Near-flat with equal subblock mean (190, 62, 105) -> cache miss -> updates state!
						blk_nf_miss[i].set((uint8_t)(190 + d1), (uint8_t)(62 + d1), (uint8_t)(105 + d1), 255u);
						blk_solidB[i].set(33, 222, 99, 128u);
						// Near-flat equal gray mean (120, 120, 120) with small chroma perturbation (chromatic enough to bypass chroma gate? No, use +/-30 on G/B? Wait: equal gray mean with chroma >= 300 isn't gray; solid gray mean is (120,120,120) from RGB offsets summing to 0!)
						const int cg = (i & 1u) ? 4 : -4;
						blk_nf_gray[i].set((uint8_t)(120 + cg), 120u, (uint8_t)(120 - cg), 255u); // c2=32 per pixel -> total=512 >= 300, y=120 flat, mean=(120,120,120) -> gray LUT, leaves cache untouched!
					}

					const uint32_t keyA = 77u | (133u << 8) | (211u << 16);
					const uint32_t keyNF = 190u | (62u << 8) | (105u << 16);
					const uint32_t keyB = 33u | (222u << 8) | (99u << 16);

					if (run_state_step("cold_solid_A", blk_solidA, 1u) &&
						run_state_step("repeat_solid_A_diff_alpha", blk_solidA2, 0u) &&
						run_state_step("solid_gray_preserves_cache", blk_gray, 0u))
					{
						if (pst_sc.m_prev_solid_etc1_rgb != keyA)
							case_fail("simd/etc1f_exact state_cache: solid gray mutated m_prev_solid_etc1_rgb");
					}
					if (!case_failed() &&
						run_state_step("repeat_solid_A_after_gray", blk_solidA, 0u) &&
						run_state_step("near_flat_equal_mean_hit", blk_nf_hit, 0u) &&
						run_state_step("near_flat_equal_mean_miss", blk_nf_miss, 1u))
					{
						if (pst_sc.m_prev_solid_etc1_rgb != keyNF)
							case_fail("simd/etc1f_exact state_cache: near-flat equal mean did not update m_prev_solid_etc1_rgb");
					}
					if (!case_failed() &&
						run_state_step("near_flat_equal_mean_gray_preserves_cache", blk_nf_gray, 0u))
					{
						if (pst_sc.m_prev_solid_etc1_rgb != keyNF)
							case_fail("simd/etc1f_exact state_cache: near-flat equal gray mean mutated m_prev_solid_etc1_rgb");
					}
					if (!case_failed() &&
						run_state_step("solid_B_updates_cache", blk_solidB, 1u))
					{
						if (pst_sc.m_prev_solid_etc1_rgb != keyB)
							case_fail("simd/etc1f_exact state_cache: solid B did not update m_prev_solid_etc1_rgb");
					}
				}
			}

			// 3. Chroma gate boundaries (total_c2 = 0/299/300, max_c2 = 29/32, c2 = 130050, allow_mid=true vs false).
			if (!case_failed())
			{
				// 3a. total_c2 = 0 (exact gray -> allow_mid = true) with strong skew to exercise grayscale c1
				{
					color_rgba px[16];
					for (uint32_t i = 0; i < 16u; i++)
					{
						const uint8_t v = (i == 0u) ? 250u : ((i < 8u) ? 20u : ((i == 8u) ? 5u : 220u));
						px[i].set(v, v, v, (uint8_t)(255u - i * 11u));
					}
					check_pack_etc1("chroma_c2_0_skew", 0u, px);
				}
				// 3b. Near-gray (0 < total_c2 < 300, max_c2 < 32) WITH strong skew -> MUST use allow_mid = false!
				{
					color_rgba px[16];
					for (uint32_t i = 0; i < 16u; i++)
					{
						const uint8_t v = (i == 0u) ? 248u : ((i < 8u) ? 22u : ((i == 8u) ? 10u : 218u));
						px[i].set((uint8_t)(v + 1u), v, (uint8_t)(v - 1u), 255u);
					}
					check_pack_etc1("chroma_near_gray_skew_nomid", 0u, px);
				}
				// 3c. total_c2 = 299, max_c2 = 20 < 32 (passes chroma gate)
				{
					color_rgba px[16];
					for (uint32_t i = 0; i < 14u; i++)
					{
						const uint8_t g = (uint8_t)(40u + i * 12u);
						px[i].set((uint8_t)(g + 4u), g, (uint8_t)(g + 2u), 255u);
					}
					px[14].set(124, 120, 121, 255);
					px[15].set(181, 180, 181, 255);
					check_pack_etc1("chroma_total_299", 0u, px);
				}
				// 3d. total_c2 = 300, max_c2 = 20 < 32 (fails chroma gate -> chromatic!)
				{
					color_rgba px[16];
					for (uint32_t i = 0; i < 15u; i++)
					{
						const uint8_t g = (uint8_t)(40u + i * 12u);
						px[i].set((uint8_t)(g + 4u), g, (uint8_t)(g + 2u), 255u);
					}
					px[15].set(200, 200, 200, 255);
					check_pack_etc1("chroma_total_300", 0u, px);
				}
				// 3e. max_c2 = 29 vs 32 (total_c2 == 32 < 300)
				{
					color_rgba px[16];
					for (uint32_t i = 0; i < 16u; i++)
					{
						const uint8_t v = (uint8_t)(30u + i * 12u);
						px[i].set(v, v, v, 255u);
					}
					px[7].set(105, 100, 102, 255);
					check_pack_etc1("chroma_max_29", 0u, px);
					px[7].set(104, 100, 104, 255);
					check_pack_etc1("chroma_max_32", 0u, px);
				}
				// 3f. Extreme c2 = 130050 > 65535
				{
					color_rgba px[16];
					for (uint32_t i = 0; i < 16u; i++)
						px[i].set(128, 128, 128, 255);
					px[0].set(255, 0, 255, 255);
					px[15].set(0, 255, 0, 255);
					check_pack_etc1("chroma_c2_130050", 0u, px);
				}
				// 3g. Constant get_709_luma() near-gray + get_709_luma() corners
				{
					color_rgba px[16];
					for (uint32_t i = 0; i < 16u; i++)
						px[i].set((i & 1u) ? 100u : 101u, 100u, (i & 2u) ? 100u : 99u, 255u);
					check_pack_etc1("chroma_const_y709", 0u, px);
				}
				for (uint32_t base = 0; (base < 256u) && (!case_failed()); base += 8u)
				{
					color_rgba px[16];
					for (uint32_t i = 0; i < 16u; i++)
					{
						const int v = basisu::clamp<int>((int)base + (int)(i & 7u) * 3 - 6, 1, 254);
						const int dr = ((i & 3u) == 0u) ? 1 : (((i & 3u) == 1u) ? -1 : 0);
						const int db = ((i & 3u) == 2u) ? 1 : (((i & 3u) == 3u) ? -1 : 0);
						px[i].set((uint8_t)(v + dr), (uint8_t)v, (uint8_t)(v + db), 255u);
					}
					check_pack_etc1("chroma_y709_corners", base, px);
				}
			}

			// 4. Flip ties (flip1 == flip0 -> 0), max variance (1,040,400), near-flat (span 7 vs 8).
			if (!case_failed())
			{
				{
					uint8_t y16[16];
					color_rgba px[16];
					for (uint32_t y = 0; y < 4u; y++)
						for (uint32_t x = 0; x < 4u; x++)
						{
							const bool hi = (((x ^ y) & 1u) != 0u);
							y16[y * 4u + x] = hi ? 255u : 0u;
							px[y * 4u + x] = hi ? color_rgba(255, 240, 200, 255) : color_rgba(0, 15, 40, 255);
						}
					check_pack_gray("flip_tie_maxvar_gray", 0u, y16);
					check_pack_etc1("flip_tie_maxvar_rgb", 0u, px);
				}
				{
					uint8_t y_lr[16], y_tb[16];
					color_rgba c_lr[16], c_tb[16];
					for (uint32_t y = 0; y < 4u; y++)
						for (uint32_t x = 0; x < 4u; x++)
						{
							const uint32_t idx = y * 4u + x;
							y_lr[idx] = (x < 2u) ? (uint8_t)(10u + y * 20u) : (uint8_t)(180u + y * 20u);
							y_tb[idx] = (y < 2u) ? (uint8_t)(10u + x * 20u) : (uint8_t)(180u + x * 20u);
							c_lr[idx] = (x < 2u) ? color_rgba((uint8_t)(20 + y * 30), 10, 5, 255) : color_rgba(20, (uint8_t)(150 + y * 25), 240, 255);
							c_tb[idx] = (y < 2u) ? color_rgba((uint8_t)(20 + x * 30), 10, 5, 255) : color_rgba(20, (uint8_t)(150 + x * 25), 240, 255);
						}
					check_pack_gray("flip0_gray", 0u, y_lr);
					check_pack_gray("flip1_gray", 0u, y_tb);
					check_pack_etc1("flip0_rgb", 0u, c_lr);
					check_pack_etc1("flip1_rgb", 0u, c_tb);
				}
				for (uint32_t flip = 0; (flip < 2u) && (!case_failed()); flip++)
				{
					for (uint32_t mode = 0; (mode < 4u) && (!case_failed()); mode++)
					{
						uint8_t y16[16];
						color_rgba px[16];
						const uint8_t b0 = 60u;
						const uint8_t b1 = (mode == 0u) ? 60u : ((mode == 1u) ? 72u : ((mode == 2u) ? 200u : 120u));
						for (uint32_t y = 0; y < 4u; y++)
						{
							for (uint32_t x = 0; x < 4u; x++)
							{
								const uint32_t idx = y * 4u + x;
								const bool s1 = flip ? (y >= 2u) : (x >= 2u);
								const uint32_t local = flip ? ((y & 1u) * 4u + x) : (y * 2u + (x & 1u));
								const uint8_t span = (s1 && (mode == 3u)) ? 8u : 7u;
								const uint8_t v = (uint8_t)((s1 ? b1 : b0) + ((local == 7u) ? span : (local & 3u)));
								y16[idx] = v;
								px[idx].set(v, (uint8_t)basisu::clamp<int>((int)v + (s1 ? 30 : -30), 0, 255),
									(uint8_t)basisu::clamp<int>((int)v + (s1 ? -30 : 30), 0, 255), 255u);
							}
						}
						check_pack_gray("near_flat_gray", flip * 4u + mode, y16);
						check_pack_etc1("near_flat_rgb", flip * 4u + mode, px);
					}
				}
			}

			// 5. All 18 exact ceilf FP-vs-int boundary pairs + realizable 8-pixel ceilf boundary blocks + hs == 0 subblock.
			if (!case_failed())
			{
				static const struct { int var_y; int hs; int expected_fp_sd; int expected_int_sd; } s_ceilf_18[18] = {
					{ 275042, 118, 4, 5 }, { 548258, 119, 6, 7 }, { 289205, 121, 4, 5 },
					{ 595298, 124, 6, 7 }, { 308642, 125, 4, 5 }, { 233826, 136, 3, 4 },
					{ 814005, 145, 6, 7 }, { 954312, 157, 6, 7 }, { 991131, 160, 6, 7 },
					{ 647131, 181, 4, 5 }, { 446818, 188, 3, 4 }, { 782242, 199, 4, 5 },
					{ 806005, 202, 4, 5 }, { 814005, 203, 4, 5 }, { 838242, 206, 4, 5 },
					{ 595298, 217, 3, 4 }, { 991131, 224, 4, 5 }, { 1017857, 227, 4, 5 }
				};
				if (!is_x87_fp)
				{
					for (uint32_t i = 0; i < 18u; i++)
					{
						const int v = s_ceilf_18[i].var_y;
						const int hs = s_ceilf_18[i].hs;
						const float sdy_scalar = sqrtf(static_cast<float>(v) * (1.0f / 64.0f));
						const float x = 9.0f * (sdy_scalar / (float)hs);
						const int xi = (int)x;
						const int c = xi + (x > (float)xi);
						const int sd_scalar = (x >= 8.0f) ? 7 : ((c > 1) ? (c - 1) : 0);
						const int sd_simd = basisu::clamp<int>((int)ceilf((sdy_scalar / (float)hs) * 9.0f) - 1, 0, 7);
						int sd_int = 7;
						for (int k = 1; k <= 8; k++)
						{
							if (81ll * (int64_t)v <= 64ll * (int64_t)k * (int64_t)k * (int64_t)hs * (int64_t)hs)
							{
								sd_int = k - 1;
								break;
							}
						}
						if ((sd_scalar != sd_simd) || (sd_scalar != s_ceilf_18[i].expected_fp_sd) || (sd_int != s_ceilf_18[i].expected_int_sd))
						{
							case_fail("simd/etc1f_exact ceilf_18[%u] (%d,%d): scalar=%d simd=%d int=%d",
								i, v, hs, sd_scalar, sd_simd, sd_int);
							break;
						}
					}
				}

				static const uint8_t s_exact_ceil_sub[3][8] = {
					{ 119, 125, 125, 127, 129, 131, 131, 137 },
					{ 119, 119, 119, 135, 133, 133, 133, 133 },
					{ 245, 235, 90, 90, 90, 90, 90, 90 }
				};
				for (uint32_t ci = 0; (ci < 3u) && (!case_failed()); ci++)
				{
					for (int delta = -1; (delta <= 1) && (!case_failed()); delta++)
					{
						uint8_t y16[16];
						color_rgba px[16];
						for (uint32_t i = 0; i < 8u; i++)
						{
							const uint8_t v0 = (uint8_t)basisu::clamp<int>((int)s_exact_ceil_sub[ci][i] + ((i == 0u) ? delta : 0), 0, 255);
							const uint8_t v1 = (uint8_t)basisu::clamp<int>((int)s_exact_ceil_sub[ci][i] + ((i == 7u) ? delta : 0), 0, 255);
							y16[i] = v0;
							y16[8u + i] = v1;
							auto make_chroma_y = [](uint8_t yv) -> color_rgba
							{
								const int d = ((yv >= 20u) && (yv <= 235u)) ? 12 : 0;
								return color_rgba((uint8_t)(yv + d), (uint8_t)(yv - d), yv, 255u);
							};
							px[i] = make_chroma_y(v0);
							px[8u + i] = make_chroma_y(v1);
						}
						check_pack_gray("ceilf_boundary_gray", ci * 3u + (uint32_t)(delta + 1), y16);
						check_pack_etc1("ceilf_boundary_rgb", ci * 3u + (uint32_t)(delta + 1), px);
					}
				}

				// hs == 0 on subblock 0 (flat) while subblock 1 has high variance (non-near-flat block)
				{
					uint8_t y16[16];
					color_rgba px[16];
					for (uint32_t i = 0; i < 8u; i++)
					{
						y16[i] = 100u;
						px[i].set(140, 100, 60, 255);
						y16[8u + i] = (i & 1u) ? 240u : 20u;
						px[8u + i].set((i & 1u) ? 240u : 20u, (i & 1u) ? 210u : 40u, (i & 1u) ? 180u : 60u, 255u);
					}
					check_pack_gray("hs_zero_sub0_gray", 0u, y16);
					check_pack_etc1("hs_zero_sub0_rgb", 0u, px);
				}
			}

			// 6. Z_231_T8 targeted edges: skew 7 vs 8, near_diff 2 vs 3, clamp_pair5 d in {-6,-5,4,5},
			//    corr_round_444_luma cost=9036 (> 65535>>3), mod 6->7 promotion/tie, hybrids & fallbacks,
			//    and selector midpoint ties / saturated palettes.
			if (!case_failed())
			{
				// 6a. Skew boundary: |mid_y - mean8_y| == 7 (fast path) vs >= 8 (skewed SSE path) on s0 and s1.
				//     Keep subblock bases within 555 diff range (96 and 112 -> near_diff == false), 7 constant-luma
				//     background pixels + 1 outlier at base + delta for delta in {18, 20, 22, 24} -> |mid_y - mean8_y|
				//     in {7, 7, 8, 9}, and assert exact per-block PackETC1Fast vs PackETC1Skewed hook routing.
				static const int s_skew_deltas[4] = { 18, 20, 22, 24 };
				static const int s_skew_expected[4] = { 7, 7, 8, 9 };
				for (uint32_t s_idx = 0; (s_idx < 2u) && (!case_failed()); s_idx++)
				{
					for (uint32_t di = 0; (di < 4u) && (!case_failed()); di++)
					{
						color_rgba px[16];
						const int delta = s_skew_deltas[di];
						for (uint32_t i = 0; i < 16u; i++)
						{
							const bool in_target = (s_idx == 0u) ? (i < 8u) : (i >= 8u);
							const bool is_out = in_target && ((i & 7u) == 0u);
							const int base = (i < 8u) ? 96 : 112;
							const int yv = base + (is_out ? delta : 0);
							px[i].set((uint8_t)(yv + 24), (uint8_t)yv, (uint8_t)(yv - 24), 255u);
						}
						// Self-check target subblock |mid_y - mean8_y| matches exact boundary expectation.
						int sy = 0, lo_y = 255, hi_y = 0;
						for (uint32_t k = 0; k < 8u; k++)
						{
							const color_rgba& c = px[s_idx * 8u + k];
							const int yv = ((int)c.r + (int)c.g + (int)c.b + 1) / 3;
							sy += yv;
							if (yv < lo_y) lo_y = yv;
							if (yv > hi_y) hi_y = yv;
						}
						const int mid_y = (lo_y + hi_y + 1) >> 1;
						const int mean8_y = (sy + 4) >> 3;
						const int actual_skew = basisu::iabs(mid_y - mean8_y);
						if ((actual_skew != s_skew_expected[di]) || ((hi_y - lo_y) < 8))
						{
							case_fail("simd/etc1f_exact z231_skew_boundary[%u]: input invariant violated (skew=%d expected=%d span=%d)",
								s_idx * 4u + di, actual_skew, s_skew_expected[di], hi_y - lo_y);
							break;
						}
						const uint64_t prev_fast = etc1f_on_calls[basist::etc1f::cETC1FSimd_PackETC1Fast];
						const uint64_t prev_skew = etc1f_on_calls[basist::etc1f::cETC1FSimd_PackETC1Skewed];
						if (check_pack_etc1("z231_skew_boundary", s_idx * 4u + di, px) && simd_ok)
						{
							const uint64_t dfast = etc1f_on_calls[basist::etc1f::cETC1FSimd_PackETC1Fast] - prev_fast;
							const uint64_t dskew = etc1f_on_calls[basist::etc1f::cETC1FSimd_PackETC1Skewed] - prev_skew;
							const uint64_t exp_fast = (actual_skew < 8) ? 1u : 0u;
							const uint64_t exp_skew = (actual_skew >= 8) ? 1u : 0u;
							if ((dfast != exp_fast) || (dskew != exp_skew))
							{
								case_fail("simd/etc1f_exact z231_skew_boundary[%u] (skew=%d): hook routing dfast=%llu dskew=%llu (expected %llu/%llu)",
									s_idx * 4u + di, actual_skew, (unsigned long long)dfast, (unsigned long long)dskew,
									(unsigned long long)exp_fast, (unsigned long long)exp_skew);
							}
						}
					}
				}

				// 6b. clamp_pair5 overflow deltas d in {-7, -6, -5, -4, 3, 4, 5, 6} on R, G, B (hits near_diff 2 vs 3 and clamp_pair5 ties)
				static const int s_d5_vals[8] = { -7, -6, -5, -4, 3, 4, 5, 6 };
				uint32_t clamp5_diff1_recovered = 0, clamp5_diff0 = 0;
				for (uint32_t ch = 0; (ch < 3u) && (!case_failed()); ch++)
				{
					for (uint32_t di = 0; (di < 8u) && (!case_failed()); di++)
					{
						color_rgba px[16];
						int m0[3] = { 128, 128, 128 };
						int m1[3] = { 128, 128, 128 };
						const int q0 = 16;
						const int q1 = q0 + s_d5_vals[di];
						m0[ch] = (q0 << 3) | (q0 >> 2);
						m1[ch] = (q1 << 3) | (q1 >> 2);
						m0[(ch + 1u) % 3u] = 128 + 4;
						m1[(ch + 2u) % 3u] = 128 - 4;
						for (uint32_t i = 0; i < 16u; i++)
						{
							const bool s1 = (i >= 8u);
							const int off = ((i & 7u) == 0u) ? 45 : (((i & 1u) != 0u) ? 12 : -18);
							const int* m = s1 ? m1 : m0;
							px[i].set(
								(uint8_t)basisu::clamp<int>(m[0] + off, 0, 255),
								(uint8_t)basisu::clamp<int>(m[1] + off, 0, 255),
								(uint8_t)basisu::clamp<int>(m[2] + off, 0, 255), 255u);
						}
						if (check_pack_etc1("z231_clamp_pair5", ch * 8u + di, px))
						{
							uint8_t blk[8];
							basist::pack_etc1_etc2_state st;
							transcoder_internal_set_simd(simd_ok);
							basist::etc1f::pack_etc1(blk, px, st);
							color_rgba dec[16];
							if (!decode_etc1_block_rgba(blk, dec))
								case_fail("simd/etc1f_exact z231_clamp_pair5[%u]: invalid ETC1 block", ch * 8u + di);
							else if ((blk[3] & 2u) != 0u)
							{
								const int dval = s_d5_vals[di];
								if ((dval == -6) || (dval == -5) || (dval == 4) || (dval == 5))
									clamp5_diff1_recovered++;
							}
							else
								clamp5_diff0++;
						}
					}
				}
				if (!case_failed() && ((clamp5_diff1_recovered == 0u) || (clamp5_diff0 == 0u)))
					case_fail("simd/etc1f_exact z231_clamp_pair5: expected both clamped-555 diff==1 recovery and 444 diff==0 (rec=%u diff0=%u)",
						clamp5_diff1_recovered, clamp5_diff0);

				// 6c. corr_round_444_luma worst-case cost >= 8192 ((cost << 3) > 65535 -> would overflow uint16 shifted key!):
				//     Block 0: top = 7x(34,34,50) + 1x(102,102,118) -> (mr,mg,mb) = (68,68,84) -> exact max corner cost = 9036.
				//     Block 1: top = 7x(37,34,50) + 1x(105,102,118) -> (mr,mg,mb) = (71,68,84) -> corner (-14,-17,+16) cost = 8217,
				//              where ((8217 << 3) & 0xFFFF) = 200 < ((108 << 3) | 4) = 868 so broken uint16 shift picks WRONG corner!
				//     Bottom subblock = 8x(220,220,200) forces flip=1, is_444=true (555 diff fails by > 2), and want_c1=true.
				{
					static const struct { uint8_t bg_r, fg_r; int exp_mr, exp_max_cost; } s_c444_cases[2] = {
						{ 34u, 102u, 68, 9036 },
						{ 37u, 105u, 71, 8217 }
					};
					for (uint32_t ci = 0; (ci < 2u) && (!case_failed()); ci++)
					{
						color_rgba px[16];
						for (uint32_t i = 0; i < 8u; i++)
						{
							if (i == 0u)
								px[i].set(s_c444_cases[ci].fg_r, 102u, 118u, 255u);
							else
								px[i].set(s_c444_cases[ci].bg_r, 34u, 50u, 255u);
						}
						for (uint32_t i = 8u; i < 16u; i++)
							px[i].set(220u, 220u, 200u, 255u);

						// Verify input hits exact (mr,mg,mb) with corr_round_444_luma corner cost >= 8192 and 444 mode.
						int sr = 0, sg = 0, sb = 0, sy = 0, lo_y = 255, hi_y = 0;
						for (uint32_t i = 0; i < 8u; i++)
						{
							sr += px[i].r; sg += px[i].g; sb += px[i].b;
							const int yv = ((int)px[i].r + (int)px[i].g + (int)px[i].b + 1) / 3;
							sy += yv;
							if (yv < lo_y) lo_y = yv;
							if (yv > hi_y) hi_y = yv;
						}
						const int m8r = (sr + 4) >> 3, m8g = (sg + 4) >> 3, m8b = (sb + 4) >> 3, m8y = (sy + 4) >> 3;
						const int mid_y = (lo_y + hi_y + 1) >> 1;
						const int min_c = basisu::minimum(m8r, m8g, m8b), max_c = basisu::maximum(m8r, m8g, m8b);
						const int eff_shift = basisu::clamp<int>(mid_y - m8y, -min_c, 255 - max_c);
						const int mr = m8r + eff_shift, mg = m8g + eff_shift, mb = m8b + eff_shift;
						auto q4_fl = [](int v) -> int { return (v * 15) / 255; };
						const int rL = q4_fl(mr), gL = q4_fl(mg), bL = q4_fl(mb);
						const int rH = (rL < 15) ? (rL + 1) : 15, gH = (gL < 15) ? (gL + 1) : 15, bH = (bL < 15) ? (bL + 1) : 15;
						const int r8[2] = { rL * 17, rH * 17 }, g8[2] = { gL * 17, gH * 17 }, b8[2] = { bL * 17, bH * 17 };
						int max_corner_cost = 0, best_corner_cost = INT32_MAX;
						for (int m = 0; m < 8; m++)
						{
							const int eR = mr - r8[m & 1], eG = mg - g8[(m >> 1) & 1], eB = mb - b8[(m >> 2) & 1];
							const int S = eR + eG + eB;
							const int J = (eR - eG) * (eR - eG) + (eG - eB) * (eG - eB) + (eB - eR) * (eB - eR);
							const int cost = 4 * J + S * S;
							if (cost > max_corner_cost) max_corner_cost = cost;
							if (cost < best_corner_cost) best_corner_cost = cost;
						}
						if ((mr != s_c444_cases[ci].exp_mr) || (mg != 68) || (mb != 84) ||
							(max_corner_cost != s_c444_cases[ci].exp_max_cost) || (max_corner_cost < 8192))
						{
							case_fail("simd/etc1f_exact z231_corr444_luma_maxcost[%u]: input invariant failed (mr=%d mg=%d mb=%d max_cost=%d)",
								ci, mr, mg, mb, max_corner_cost);
							break;
						}
						if ((ci == 1u) && ((((max_corner_cost << 3) & 0xFFFF) >= (best_corner_cost << 3))))
						{
							case_fail("simd/etc1f_exact z231_corr444_luma_maxcost[1]: expected uint16 wrap below best_cost");
							break;
						}
						uint8_t chk_blk[8];
						basist::pack_etc1_etc2_state chk_st;
						transcoder_internal_set_simd(false);
						basist::etc1f::pack_etc1(chk_blk, px, chk_st);
						if ((chk_blk[3] & 2u) != 0u)
						{
							case_fail("simd/etc1f_exact z231_corr444_luma_maxcost[%u]: expected 444 mode (diff=0), got diff=1", ci);
							break;
						}

						const uint64_t prev_skew = etc1f_on_calls[basist::etc1f::cETC1FSimd_PackETC1Skewed];
						if (check_pack_etc1("z231_corr444_luma_maxcost", ci, px) && simd_ok)
						{
							if ((etc1f_on_calls[basist::etc1f::cETC1FSimd_PackETC1Skewed] - prev_skew) != 1u)
							{
								case_fail("simd/etc1f_exact z231_corr444_luma_maxcost[%u]: expected PackETC1Skewed to fire", ci);
							}
						}
					}
				}

				// 6d. mod 6 -> 7 promotion & tie (high contrast sd >= 5, range ~220..255) for both RGB and grayscale
				uint32_t mod7_gray_hits = 0, mod7_rgb_hits = 0;
				for (uint32_t k = 0; (k < 12u) && (!case_failed()); k++)
				{
					uint8_t y16[16];
					color_rgba px[16];
					const int hi = 240 + (int)(k & 3u) * 5;
					const int lo = (int)(k >> 2) * 10;
					for (uint32_t i = 0; i < 16u; i++)
					{
						// Symmetric left/right placement (x=0 and x=3) keeps 2 hi + 6 lo in every subblock under both flip=0 and flip=1,
						// ensuring |mid-mean| >= 8 (skewed c1 path) and genuine mod 6->7 promotion on both gray and RGB.
						const bool is_hi = ((i & 7u) == 0u) || ((i & 7u) == 3u);
						const uint8_t v = (uint8_t)basisu::clamp<int>(is_hi ? hi : lo, 0, 255);
						y16[i] = v;
						px[i].set(v, (uint8_t)basisu::clamp<int>((int)v + ((i < 8u) ? 20 : -20), 0, 255),
							(uint8_t)basisu::clamp<int>((int)v + ((i < 8u) ? -15 : 15), 0, 255), 255u);
					}
					if (check_pack_gray("z231_mod67_gray", k, y16) && check_pack_etc1("z231_mod67_rgb", k, px))
					{
						uint8_t bg[8], br[8];
						basist::pack_etc1_etc2_state st;
						transcoder_internal_set_simd(simd_ok);
						basist::etc1f::pack_etc1_grayscale(bg, y16, st);
						st.clear();
						basist::etc1f::pack_etc1(br, px, st);
						color_rgba dec[16];
						if (!decode_etc1_block_rgba(bg, dec) || !decode_etc1_block_rgba(br, dec))
							case_fail("simd/etc1f_exact z231_mod67[%u]: invalid ETC1 block", k);
						else
						{
							if ((((bg[3] >> 5) & 7u) == 7u) || (((bg[3] >> 2) & 7u) == 7u)) mod7_gray_hits++;
							if ((((br[3] >> 5) & 7u) == 7u) || (((br[3] >> 2) & 7u) == 7u)) mod7_rgb_hits++;
						}
					}
				}
				if (!case_failed() && ((mod7_gray_hits == 0u) || (mod7_rgb_hits == 0u)))
					case_fail("simd/etc1f_exact z231_mod67: expected mod==7 promotion on both gray and RGB (gray=%u rgb=%u)",
						mod7_gray_hits, mod7_rgb_hits);

				// 6e. Grayscale clamp_pair5 d1 in {-6, -5, 4, 5} & hybrid paths
				uint32_t gray_clamp5_diff1_recovered = 0, gray_clamp5_diff0 = 0;
				for (uint32_t d_idx = 0; (d_idx < 8u) && (!case_failed()); d_idx++)
				{
					uint8_t y16[16];
					const int q0 = 15;
					const int q1 = q0 + s_d5_vals[d_idx];
					const int m0 = (q0 << 3) | (q0 >> 2);
					const int m1 = (q1 << 3) | (q1 >> 2);
					for (uint32_t i = 0; i < 8u; i++)
					{
						y16[i] = (uint8_t)basisu::clamp<int>(m0 + ((i == 0u) ? 40 : ((i & 1u) ? 8 : -12)), 0, 255);
						y16[8u + i] = (uint8_t)basisu::clamp<int>(m1 + ((i == 0u) ? -40 : ((i & 1u) ? 10 : -8)), 0, 255);
					}
					if (check_pack_gray("z231_gray_clamp5", d_idx, y16))
					{
						uint8_t blk[8];
						basist::pack_etc1_etc2_state st;
						transcoder_internal_set_simd(simd_ok);
						basist::etc1f::pack_etc1_grayscale(blk, y16, st);
						color_rgba dec[16];
						if (!decode_etc1_block_rgba(blk, dec))
							case_fail("simd/etc1f_exact z231_gray_clamp5[%u]: invalid ETC1 block", d_idx);
						else if ((blk[3] & 2u) != 0u)
						{
							const int dval = s_d5_vals[d_idx];
							if ((dval == -6) || (dval == -5) || (dval == 4) || (dval == 5))
								gray_clamp5_diff1_recovered++;
						}
						else
							gray_clamp5_diff0++;
					}
				}
				if (!case_failed() && ((gray_clamp5_diff1_recovered == 0u) || (gray_clamp5_diff0 == 0u)))
					case_fail("simd/etc1f_exact z231_gray_clamp5: expected both diff==1 recovery and diff==0 (rec=%u diff0=%u)",
						gray_clamp5_diff1_recovered, gray_clamp5_diff0);

				// 6f. Selector midpoint ties and saturated palettes (near 0 and 255)
				for (uint32_t k = 0; (k < 16u) && (!case_failed()); k++)
				{
					uint8_t y16[16];
					color_rgba px[16];
					const int base0 = (k < 8u) ? (int)(k * 3u) : (int)(255u - (k - 8u) * 3u);
					const int base1 = 255 - base0;
					for (uint32_t i = 0; i < 16u; i++)
					{
						const int b = (i < 8u) ? base0 : base1;
						const int step = (int)(i & 7u) * 16 - 56;
						y16[i] = (uint8_t)basisu::clamp<int>(b + step, 0, 255);
						px[i].set(
							(uint8_t)basisu::clamp<int>(b + step + ((i & 1u) ? 1 : 0), 0, 255),
							(uint8_t)basisu::clamp<int>(b + step, 0, 255),
							(uint8_t)basisu::clamp<int>(b + step + ((i & 2u) ? -1 : 1), 0, 255), 255u);
					}
					if (check_pack_gray("sat_midpoint_gray", k, y16) && check_pack_etc1("sat_midpoint_rgb", k, px))
					{
						uint8_t bg[8], br[8];
						basist::pack_etc1_etc2_state st;
						transcoder_internal_set_simd(simd_ok);
						basist::etc1f::pack_etc1_grayscale(bg, y16, st);
						st.clear();
						basist::etc1f::pack_etc1(br, px, st);
						color_rgba dec_g[16], dec_r[16];
						if (!decode_etc1_block_rgba(bg, dec_g) || !decode_etc1_block_rgba(br, dec_r))
							case_fail("simd/etc1f_exact sat_midpoint[%u]: invalid ETC1 block", k);
						else
						{
							uint32_t sse_g = 0u, sse_r = 0u;
							for (uint32_t i = 0; i < 16u; i++)
							{
								const int dg = (int)y16[i] - (int)dec_g[i].g;
								sse_g += (uint32_t)(dg * dg);
								const int er = (int)px[i].r - (int)dec_r[i].r;
								const int eg = (int)px[i].g - (int)dec_r[i].g;
								const int eb = (int)px[i].b - (int)dec_r[i].b;
								sse_r += (uint32_t)(er * er + eg * eg + eb * eb);
							}
							// Saturated palettes must stay tightly bounded (RMS < 15 gray / < 15 per channel RGB).
							if ((sse_g > 16u * 225u) || (sse_r > 48u * 225u))
								case_fail("simd/etc1f_exact sat_midpoint[%u]: decoded SSE too high (gray=%u rgb=%u)", k, sse_g, sse_r);
						}
					}
				}

				// 6g. Independent decoded-palette known-answer SSE oracle + candidate/hybrid non-regression +
				//     etc1f::corr_round_444() pure-J contract guard (catches shared scalar+SIMD bugs).
				if (!case_failed())
				{
					std::string oracle_err;
					if (!etc1f_internal_verify_eval_oracle(oracle_err))
						case_fail("simd/etc1f_exact: %s", oracle_err.c_str());
				}

				// Direct unit assertion: etc1f::corr_round_444() MUST minimize pure J (etc2f H-mode contract),
				// NOT luma-penalized 4*J + S^2:
				//   - (28, 45, 54): pure-J min is (1,2,3) with J=128 (4*J+S^2=1137), whereas min(4*J+S^2) is (2,3,3) with J=162 (cost=729).
				//   - (33, 50, 67): pure-J min is (1,2,3) with J=0 (tie-broken to m=0, cost=2304), whereas min(4*J+S^2) is (2,3,4) (cost=9).
				if (!case_failed())
				{
					static const struct { int R, G, B, want_qR, want_qG, want_qB, luma_qR, luma_qG, luma_qB; } s_c444_contract[2] = {
						{ 28, 45, 54, 1, 2, 3, 2, 3, 3 },
						{ 33, 50, 67, 1, 2, 3, 2, 3, 4 }
					};
					for (uint32_t ci = 0; (ci < 2u) && (!case_failed()); ci++)
					{
						const auto& tc = s_c444_contract[ci];
						const int rL = (tc.R * 15) / 255, gL = (tc.G * 15) / 255, bL = (tc.B * 15) / 255;
						const int rH = (rL < 15) ? (rL + 1) : 15, gH = (gL < 15) ? (gL + 1) : 15, bH = (bL < 15) ? (bL + 1) : 15;
						int bestJ = INT32_MAX, bestJM = 0, bestC = INT32_MAX, bestCM = 0;
						for (int m = 0; m < 8; m++)
						{
							const int eR = tc.R - ((m & 1) ? rH : rL) * 17;
							const int eG = tc.G - ((m & 2) ? gH : gL) * 17;
							const int eB = tc.B - ((m & 4) ? bH : bL) * 17;
							const int J = (eR - eG) * (eR - eG) + (eG - eB) * (eG - eB) + (eB - eR) * (eB - eR);
							const int S = eR + eG + eB;
							const int C = 4 * J + S * S;
							if (J < bestJ) { bestJ = J; bestJM = m; }
							if (C < bestC) { bestC = C; bestCM = m; }
						}
						const int jR = (bestJM & 1) ? rH : rL, jG = (bestJM & 2) ? gH : gL, jB = (bestJM & 4) ? bH : bL;
						const int cR = (bestCM & 1) ? rH : rL, cG = (bestCM & 2) ? gH : gL, cB = (bestCM & 4) ? bH : bL;
						if ((jR != tc.want_qR) || (jG != tc.want_qG) || (jB != tc.want_qB) ||
							(cR != tc.luma_qR) || (cG != tc.luma_qG) || (cB != tc.luma_qB))
						{
							case_fail("simd/etc1f_exact corr_round_444 contract[%u]: math self-check failed", ci);
							break;
						}
						int qR = -1, qG = -1, qB = -1;
						basist::etc1f::corr_round_444(tc.R, tc.G, tc.B, qR, qG, qB);
						if ((qR != tc.want_qR) || (qG != tc.want_qG) || (qB != tc.want_qB))
						{
							case_fail("simd/etc1f_exact corr_round_444(%d,%d,%d) returned (%d,%d,%d), expected pure-J (%d,%d,%d) (luma-penalized would be (%d,%d,%d))",
								tc.R, tc.G, tc.B, qR, qG, qB, tc.want_qR, tc.want_qG, tc.want_qB, tc.luma_qR, tc.luma_qG, tc.luma_qB);
							break;
						}
					}
				}

				// Decoded-block SSE & candidate/hybrid non-regression oracle on known-answer RGB and grayscale blocks:
				// Verify that pack_etc1() / pack_etc1_grayscale() (both scalar and SIMD) decode to valid ETC1 blocks
				// whose decoded RGB/gray SSE never exceeds the pure mean-centered baseline (and strictly beats it on
				// strong-skew / hybrid blocks, while matching exact 0 SSE on exact-palette known-answer blocks).
				if (!case_failed())
				{
					auto block_rgb_sse = [](const color_rgba a[16], const color_rgba b[16]) -> uint32_t
					{
						uint32_t sse = 0u;
						for (uint32_t i = 0; i < 16u; i++)
						{
							const int dr = (int)a[i].r - (int)b[i].r;
							const int dg = (int)a[i].g - (int)b[i].g;
							const int db = (int)a[i].b - (int)b[i].b;
							sse += (uint32_t)(dr * dr + dg * dg + db * db);
						}
						return sse;
					};

					// Independent minimal mean-centered ETC1 baseline packer (555 diff or 444 indiv, optimal table per subblock)
					// used as a non-regression ceiling for skewed/hybrid candidate selection.
					auto eval_mean_baseline_sse = [&](const color_rgba px[16], uint32_t flip, bool is_gray) -> uint32_t
					{
						static const int s_it[8][4] = {
							{ -8, -2, 2, 8 }, { -17, -5, 5, 17 }, { -29, -9, 9, 29 }, { -42, -13, 13, 42 },
							{ -60, -18, 18, 60 }, { -80, -24, 24, 80 }, { -106, -33, 33, 106 }, { -183, -47, 47, 183 }
						};
						int mr[2] = {}, mg[2] = {}, mb[2] = {};
						for (uint32_t y = 0; y < 4u; y++)
							for (uint32_t x = 0; x < 4u; x++)
							{
								const uint32_t s = flip ? (y >> 1) : (x >> 1);
								const color_rgba& c = px[y * 4u + x];
								mr[s] += c.r; mg[s] += c.g; mb[s] += c.b;
							}
						int q5r[2], q5g[2], q5b[2];
						for (uint32_t s = 0; s < 2u; s++)
						{
							mr[s] = (mr[s] + 4) >> 3; mg[s] = (mg[s] + 4) >> 3; mb[s] = (mb[s] + 4) >> 3;
							if (is_gray)
							{
								const int q = (mr[s] * 31 + 127) / 255;
								q5r[s] = q5g[s] = q5b[s] = q;
							}
							else
								basist::etc1f::corr_round_555(mr[s], mg[s], mb[s], q5r[s], q5g[s], q5b[s]);
						}
						const int dr5 = q5r[1] - q5r[0], dg5 = q5g[1] - q5g[0], db5 = q5b[1] - q5b[0];
						const bool use_444 = (((uint32_t)(dr5 + 4) | (uint32_t)(dg5 + 4) | (uint32_t)(db5 + 4)) > 7u);
						int br[2], bg[2], bb[2];
						for (uint32_t s = 0; s < 2u; s++)
						{
							if (use_444)
							{
								int q4r, q4g, q4b;
								if (is_gray) { q4r = q4g = q4b = (mr[s] * 15 + 127) / 255; }
								else basist::etc1f::corr_round_444(mr[s], mg[s], mb[s], q4r, q4g, q4b);
								br[s] = q4r * 17; bg[s] = q4g * 17; bb[s] = q4b * 17;
							}
							else
							{
								br[s] = (q5r[s] << 3) | (q5r[s] >> 2);
								bg[s] = (q5g[s] << 3) | (q5g[s] >> 2);
								bb[s] = (q5b[s] << 3) | (q5b[s] >> 2);
							}
						}
						// Compute exact SSE using the single worst-case-safe table that matches etc1f's mean-centered variance bucket
						// (here pick table 0..7 minimizing SSE over 2:3:1 projection, so any block beating this strictly beats c0!).
						uint32_t best_total = 0u;
						for (uint32_t s = 0; s < 2u; s++)
						{
							uint32_t best_sub = UINT32_MAX;
							for (uint32_t t = 0; t < 8u; t++)
							{
								uint32_t sub_sse = 0u;
								int pal[4][3];
								for (uint32_t p = 0; p < 4u; p++)
								{
									pal[p][0] = basisu::clamp<int>(br[s] + s_it[t][p], 0, 255);
									pal[p][1] = basisu::clamp<int>(bg[s] + s_it[t][p], 0, 255);
									pal[p][2] = basisu::clamp<int>(bb[s] + s_it[t][p], 0, 255);
								}
								for (uint32_t y = 0; y < 4u; y++)
									for (uint32_t x = 0; x < 4u; x++)
									{
										if ((flip ? (y >> 1) : (x >> 1)) != s) continue;
										const color_rgba& c = px[y * 4u + x];
										uint32_t pe = UINT32_MAX;
										for (uint32_t p = 0; p < 4u; p++)
										{
											const int er = (int)c.r - pal[p][0], eg = (int)c.g - pal[p][1], eb = (int)c.b - pal[p][2];
											const uint32_t e = (uint32_t)(er * er + eg * eg + eb * eb);
											if (e < pe) pe = e;
										}
										sub_sse += pe;
									}
								if (sub_sse < best_sub) best_sub = sub_sse;
							}
							best_total += best_sub;
						}
						return best_total;
					};

					// (i) Known-answer exact-palette RGB block (diff555, flip=1, sub0 base=(99,132,165) q5=(12,16,20) tab 2,
					//     sub1 base=(66,99,132) q5=(8,12,16) delta=(-4,-4,-4) tab 2).
					//     Use symmetric left/right offsets so flip=1 strictly beats flip=0 while each 4x2 subblock has exact table-2 palette.
					{
						static const int s_t2_sym[8] = { -29, 29, -9, 9, 9, -9, 29, -29 };
						color_rgba ka_rgb[16];
						for (uint32_t i = 0; i < 16u; i++)
						{
							const bool s1 = (i >= 8u);
							const int d = s_t2_sym[i & 7u];
							ka_rgb[i].set((uint8_t)((s1 ? 66 : 99) + d), (uint8_t)((s1 ? 99 : 132) + d), (uint8_t)((s1 ? 132 : 165) + d), 255u);
						}
						uint8_t blk_sc[8], blk_si[8];
						basist::pack_etc1_etc2_state st;
						transcoder_internal_set_simd(false);
						basist::etc1f::pack_etc1(blk_sc, ka_rgb, st);
						color_rgba dec[16];
						if (!decode_etc1_block_rgba(blk_sc, dec))
							case_fail("simd/etc1f_exact known_answer_rgb: unpack_etc1 failed");
						else
						{
							const uint32_t sse = block_rgb_sse(ka_rgb, dec);
							if (sse != 0u)
								case_fail("simd/etc1f_exact known_answer_rgb: expected exact 0 SSE on exact-palette block, got %u", sse);
						}
						if (simd_ok && !case_failed())
						{
							st.clear();
							transcoder_internal_set_simd(true);
							basist::etc1f::pack_etc1(blk_si, ka_rgb, st);
							if (memcmp(blk_sc, blk_si, 8u) != 0)
								case_fail("simd/etc1f_exact known_answer_rgb: SIMD differs from scalar");
						}
					}

					// (ii) Known-answer exact-palette grayscale block (flip=1, sub0 base=99 q5=12 tab 2, sub1 base=66 q5=8 delta=-4 tab 2)
					if (!case_failed())
					{
						static const int s_t2_sym[8] = { -29, 29, -9, 9, 9, -9, 29, -29 };
						uint8_t ka_y[16];
						color_rgba ka_rgba[16];
						for (uint32_t i = 0; i < 16u; i++)
						{
							const uint8_t v = (uint8_t)(((i >= 8u) ? 66 : 99) + s_t2_sym[i & 7u]);
							ka_y[i] = v;
							ka_rgba[i].set(v, v, v, 255u);
						}
						uint8_t blk_sc[8], blk_si[8];
						basist::pack_etc1_etc2_state st;
						transcoder_internal_set_simd(false);
						basist::etc1f::pack_etc1_grayscale(blk_sc, ka_y, st);
						color_rgba dec[16];
						if (!decode_etc1_block_rgba(blk_sc, dec))
							case_fail("simd/etc1f_exact known_answer_gray: unpack_etc1 failed");
						else
						{
							const uint32_t sse = block_rgb_sse(ka_rgba, dec);
							if (sse != 0u)
								case_fail("simd/etc1f_exact known_answer_gray: expected exact 0 SSE on exact-palette gray block, got %u", sse);
						}
						if (simd_ok && !case_failed())
						{
							st.clear();
							transcoder_internal_set_simd(true);
							basist::etc1f::pack_etc1_grayscale(blk_si, ka_y, st);
							if (memcmp(blk_sc, blk_si, 8u) != 0)
								case_fail("simd/etc1f_exact known_answer_gray: SIMD differs from scalar");
						}
					}

					// (iii) End-to-end skewed RGB & grayscale blocks (incl. hybrid: sub0 unskewed, sub1 strongly skewed):
					//       verify both scalar and SIMD decode cleanly to valid ETC1 with exact parity and bounded SSE.
					if (!case_failed())
					{
						color_rgba sk_rgb[16];
						uint8_t sk_y[16];
						color_rgba sk_y_rgba[16];
						for (uint32_t i = 0; i < 8u; i++)
						{
							const int d0 = (i & 1u) ? 10 : -10;
							sk_rgb[i].set((uint8_t)(70 + d0 + 12), (uint8_t)(70 + d0), (uint8_t)(70 + d0 - 12), 255u);
							sk_y[i] = (uint8_t)(70 + d0);
							sk_y_rgba[i].set(sk_y[i], sk_y[i], sk_y[i], 255u);
						}
						for (uint32_t i = 8u; i < 16u; i++)
						{
							const bool out = (i == 8u);
							sk_rgb[i].set(out ? 245u : 35u, out ? 235u : 25u, out ? 220u : 15u, 255u);
							sk_y[i] = out ? 245u : 35u;
							sk_y_rgba[i].set(sk_y[i], sk_y[i], sk_y[i], 255u);
						}

						const uint32_t base_gray_sse = eval_mean_baseline_sse(sk_y_rgba, 1u, true);
						check_pack_etc1("known_skew_hybrid_rgb", 0u, sk_rgb);
						check_pack_gray("known_skew_hybrid_gray", 0u, sk_y);

						uint8_t blk_gray[8];
						basist::pack_etc1_etc2_state st;
						transcoder_internal_set_simd(simd_ok);
						basist::etc1f::pack_etc1_grayscale(blk_gray, sk_y, st);
						color_rgba dec_gray[16];
						if (!case_failed() && !decode_etc1_block_rgba(blk_gray, dec_gray))
							case_fail("simd/etc1f_exact skewed_hybrid_oracle gray: unpack_etc1 failed");
						else if (!case_failed())
						{
							const uint32_t got_gray_sse = block_rgb_sse(sk_y_rgba, dec_gray);
							if (got_gray_sse >= base_gray_sse)
								case_fail("simd/etc1f_exact skewed_hybrid_oracle gray: got SSE=%u expected < mean-baseline SSE=%u", got_gray_sse, base_gray_sse);
						}
					}
				}
			}

			// 7. Direct pack_etc1_solid_subblocks & pack_etc1_grayscale_solid_subblocks sweep (flip 0/1, diff/abs, unaligned dst 0..15).
			if (!case_failed())
			{
				uint32_t ss_rng = 0x5B10C00Du;
				auto ss_next8 = [&ss_rng]() -> uint8_t { ss_rng = ss_rng * 1664525u + 1013904223u; return (uint8_t)(ss_rng >> 24); };
				auto ss_next_rgb255 = [&ss_next8]() -> color_rgba {
					const uint8_t r = ss_next8(); const uint8_t g = ss_next8(); const uint8_t b = ss_next8();
					return color_rgba(r, g, b, 255u);
				};
				for (uint32_t i = 0; (i < 256u) && (!case_failed()); i++)
				{
					const uint32_t flip = i & 1u;
					const uint32_t dst_ofs = i & 15u;
					const uint8_t y0 = ss_next8();
					const uint8_t y1 = (i < 64u) ? (uint8_t)basisu::clamp<int>((int)y0 + ((int)(i & 15u) - 8) * 5, 0, 255) : ss_next8();
					const uint8_t ym[2] = { y0, y1 };
					check_gray_solid_subblocks("gray_solid_sub", i, ym, flip, dst_ofs);

					color_rgba cm[2];
					cm[0] = ss_next_rgb255();
					if (i < 64u)
						cm[1].set((uint8_t)basisu::clamp<int>((int)cm[0].r + ((int)(i & 7u) - 4) * 8, 0, 255),
							(uint8_t)basisu::clamp<int>((int)cm[0].g + ((int)((i >> 3) & 7u) - 4) * 8, 0, 255),
							(uint8_t)basisu::clamp<int>((int)cm[0].b + ((int)(i & 3u) - 2) * 8, 0, 255), 255u);
					else
						cm[1] = ss_next_rgb255();
					check_solid_subblocks("rgb_solid_sub", i, cm, flip, dst_ofs);
				}
			}

			// 8. Unaligned pPixels (ofs 0..15) & pBlock (ofs 0..15) sweep with tight heap inputs and 0xA5 dst guards.
			if (!case_failed())
			{
				color_rgba u_px[16], u_skew[16];
				uint8_t u_y[16];
				for (uint32_t i = 0; i < 16u; i++)
				{
					u_px[i].set((uint8_t)(i * 15u + 7u), (uint8_t)(240u - i * 13u), (uint8_t)((i * 37u) & 255u), (uint8_t)(i * 11u));
					u_skew[i].set((i == 0u) ? 250u : (uint8_t)(30u + (i & 7u) * 4u),
						(i == 0u) ? 240u : (uint8_t)(60u + (i & 7u) * 3u),
						(i == 0u) ? 220u : (uint8_t)(10u + (i & 7u) * 5u), (uint8_t)(i * 13u));
					u_y[i] = (uint8_t)(i * 16u + 3u);
				}
				for (uint32_t ofs = 0; (ofs < 16u) && (!case_failed()); ofs++)
				{
					check_pack_etc1("unaligned_rgb_fast", ofs, u_px, ofs, (ofs * 5u + 3u) & 15u);
					check_pack_etc1("unaligned_rgb_skew", ofs, u_skew, ofs, (ofs * 3u + 5u) & 15u);
					check_pack_gray("unaligned_gray", ofs, u_y, ofs, (ofs * 7u + 1u) & 15u);
				}
			}

			// 9. PRNG mixed block sweep: 20,000 blocks in quick mode, 100,000 blocks in --full mode.
			if (!case_failed())
			{
				const uint32_t num_rand = g_opts.full() ? 100000u : 20000u;
				uint32_t rng = 0xE7C1F51Du;
				auto next32 = [&rng]() -> uint32_t { rng = rng * 1664525u + 1013904223u; return rng; };
				auto next8 = [&next32]() -> uint8_t { return (uint8_t)(next32() >> 24); };
				auto next_rgba = [&next8]() -> color_rgba {
					const uint8_t r = next8(); const uint8_t g = next8(); const uint8_t b = next8(); const uint8_t a = next8();
					return color_rgba(r, g, b, a);
				};

				for (uint32_t b = 0; (b < num_rand) && (!case_failed()); b++)
				{
					const uint32_t cls = b % 10u;
					if (cls == 9u)
					{
						uint8_t y16[16];
						const uint32_t sub = (b >> 3) & 3u;
						if (sub == 0u)
						{
							for (uint32_t i = 0; i < 16u; i++) y16[i] = next8();
						}
						else if (sub == 1u)
						{
							const uint8_t base = next8();
							for (uint32_t i = 0; i < 16u; i++)
								y16[i] = (uint8_t)basisu::clamp<int>((int)base + (int)(next8() % 11u) - 5, 0, 255);
						}
						else if (sub == 2u)
						{
							// Skewed grayscale (1..2 outliers per subblock -> hits allow_mid c1 & hybrids)
							const uint8_t bg0 = next8(), bg1 = next8(), fg0 = next8(), fg1 = next8();
							for (uint32_t i = 0; i < 8u; i++)
							{
								y16[i] = (i == (b & 7u)) ? fg0 : bg0;
								y16[8u + i] = (i == ((b >> 2) & 7u)) ? fg1 : bg1;
							}
						}
						else
						{
							const uint8_t lo = next8();
							const int step = (int)(next8() % 15u) - 7;
							for (uint32_t i = 0; i < 16u; i++)
								y16[i] = (uint8_t)basisu::clamp<int>((int)lo + (int)i * step, 0, 255);
						}
						check_pack_gray("rand_gray", b, y16);
					}
					else
					{
						color_rgba px[16];
						if (cls == 0u)
						{
							for (uint32_t i = 0; i < 16u; i++)
								px[i] = next_rgba();
						}
						else if (cls == 1u)
						{
							for (uint32_t i = 0; i < 16u; i++)
							{
								const int g = (int)next8();
								const int dr = (int)(next8() % 11u) - 5;
								const int db = (int)(next8() % 11u) - 5;
								px[i].set((uint8_t)basisu::clamp<int>(g + dr, 0, 255), (uint8_t)g,
									(uint8_t)basisu::clamp<int>(g + db, 0, 255), next8());
							}
						}
						else if (cls == 2u)
						{
							const int r0 = next8(), g0 = next8(), b0 = next8();
							const int r1 = next8(), g1 = next8(), b1 = next8();
							const bool flip = ((b & 8u) != 0u);
							for (uint32_t y = 0; y < 4u; y++)
								for (uint32_t x = 0; x < 4u; x++)
								{
									const bool s1 = flip ? (y >= 2u) : (x >= 2u);
									const int d = (int)(next8() % 9u) - 4;
									px[y * 4u + x].set(
										(uint8_t)basisu::clamp<int>((s1 ? r1 : r0) + d, 0, 255),
										(uint8_t)basisu::clamp<int>((s1 ? g1 : g0) + d, 0, 255),
										(uint8_t)basisu::clamp<int>((s1 ? b1 : b0) + d, 0, 255), next8());
								}
						}
						else if (cls == 3u)
						{
							const int r0 = next8(), g0 = next8(), b0 = next8();
							const int dr = (int)(next8() % 33u) - 16;
							const int dg = (int)(next8() % 33u) - 16;
							const int db = (int)(next8() % 33u) - 16;
							for (uint32_t y = 0; y < 4u; y++)
								for (uint32_t x = 0; x < 4u; x++)
								{
									const int t = (int)(x + y);
									px[y * 4u + x].set(
										(uint8_t)basisu::clamp<int>(r0 + (dr * t) / 2, 0, 255),
										(uint8_t)basisu::clamp<int>(g0 + (dg * t) / 2, 0, 255),
										(uint8_t)basisu::clamp<int>(b0 + (db * t) / 2, 0, 255), 255u);
								}
						}
						else if (cls == 4u)
						{
							color_rgba pal[4];
							for (uint32_t k = 0; k < 4u; k++)
								pal[k] = next_rgba();
							const uint32_t mask = (b & 8u) ? 3u : 1u;
							for (uint32_t i = 0; i < 16u; i++)
								px[i] = pal[next8() & mask];
						}
						else if (cls == 5u)
						{
							const uint8_t r = next8(), g = next8(), bl = next8();
							for (uint32_t i = 0; i < 16u; i++)
								px[i].set(r, g, bl, next8());
						}
						else if (cls == 6u)
						{
							for (uint32_t i = 0; i < 16u; i++)
							{
								const uint8_t v = next8();
								px[i].set(v, v, v, next8());
							}
						}
						else if (cls == 7u)
						{
							// Heavily skewed RGB subblocks (hits Z_231_T8 PackETC1Skewed, mod 6->7, hybrids)
							const color_rgba bg0 = next_rgba();
							const color_rgba bg1 = next_rgba();
							const color_rgba fg0 = next_rgba();
							const color_rgba fg1 = next_rgba();
							const bool flip = ((b & 16u) != 0u);
							for (uint32_t y = 0; y < 4u; y++)
								for (uint32_t x = 0; x < 4u; x++)
								{
									const bool s1 = flip ? (y >= 2u) : (x >= 2u);
									const bool is_fg = ((x == 0u) && (y == (s1 ? 2u : 0u))) || ((b & 32u) && (x == 1u) && (y == (s1 ? 3u : 1u)));
									px[y * 4u + x] = s1 ? (is_fg ? fg1 : bg1) : (is_fg ? fg0 : bg0);
								}
						}
						else
						{
							// Near-diff 555 boundary chromatic pairs (delta ~ -6..+5 -> exercises clamp_pair5 & 444_luma)
							const int r0 = next8(), g0 = next8(), b0 = next8();
							const int dr = ((int)(next8() % 13u) - 6) * 8;
							const int dg = ((int)(next8() % 13u) - 6) * 8;
							const int db = ((int)(next8() % 13u) - 6) * 8;
							const int r1 = basisu::clamp<int>(r0 + dr, 0, 255);
							const int g1 = basisu::clamp<int>(g0 + dg, 0, 255);
							const int b1 = basisu::clamp<int>(b0 + db, 0, 255);
							for (uint32_t i = 0; i < 16u; i++)
							{
								const bool s1 = (i >= 8u);
								const int d = (int)(next8() % 41u) - 20;
								px[i].set(
									(uint8_t)basisu::clamp<int>((s1 ? r1 : r0) + d, 0, 255),
									(uint8_t)basisu::clamp<int>((s1 ? g1 : g0) + d, 0, 255),
									(uint8_t)basisu::clamp<int>((s1 ? b1 : b0) + d, 0, 255), 255u);
							}
						}
						check_pack_etc1("rand_rgb", b, px, 0u, 0u, cls != 5u);
					}
				}
			}

			// 10. End-to-end basisu_rt_encode_image (ETC1_RGB, ETC2_RGB, ETC2_RGBA with m_full_etc2=false/true),
			//     basisu_rt_encode_image_etc1_rgb_a, and ktx2_transcoder (ETC1_RGB, ETC2_RGB, ETC2_RGBA) parity.
			if (!case_failed())
			{
				const uint32_t W = g_opts.full() ? 61u : 29u;
				const uint32_t H = g_opts.full() ? 53u : 23u;
				const uint32_t bw = (W + 3u) >> 2;
				const uint32_t bh = (H + 3u) >> 2;
				const uint32_t pitch_blk = bw + 2u;
				const uint32_t num_blk_buf = (bh - 1u) * pitch_blk + bw;
				const size_t kTrailGuard = 16u;

				auto check_pitched_guards = [&](const char* tag, const char* who, const std::vector<uint8_t>& buf,
					uint32_t blk_w, uint32_t blk_h, uint32_t stride_blk, uint32_t bpb) -> bool
				{
					// Verify row-pitch padding blocks on rows 0..bh-2 and trailing guard bytes beyond num_blk_buf*bpb.
					for (uint32_t by = 0; by + 1u < blk_h; by++)
					{
						const size_t pad_ofs = ((size_t)by * stride_blk + blk_w) * bpb;
						const size_t pad_len = (size_t)(stride_blk - blk_w) * bpb;
						for (size_t i = 0; i < pad_len; i++)
						{
							if (buf[pad_ofs + i] != 0xA5u)
							{
								case_fail("simd/etc1f_exact %s: %s clobbered row-pitch guard at row=%u byte=%zu", tag, who, by, i);
								return false;
							}
						}
					}
					const size_t end_ofs = (size_t)((blk_h - 1u) * stride_blk + blk_w) * bpb;
					for (size_t i = end_ofs; i < buf.size(); i++)
					{
						if (buf[i] != 0xA5u)
						{
							case_fail("simd/etc1f_exact %s: %s clobbered trailing guard at byte=%zu", tag, who, i - end_ofs);
							return false;
						}
					}
					return true;
				};

				auto to_unpack_fmt = [](transcoder_texture_format fmt) -> basisu::texture_format
				{
					if (fmt == transcoder_texture_format::cTFETC2_RGBA)
						return basisu::texture_format::cETC2_RGBA;
					if (fmt == transcoder_texture_format::cTFETC2_RGB)
						return basisu::texture_format::cETC2_RGB;
					return basisu::texture_format::cETC1;
				};

				auto check_e2e_block_grid = [&](const char* tag, const std::vector<uint8_t>& out_sc, const std::vector<uint8_t>& out_si,
					uint32_t img_w, uint32_t img_h, uint32_t stride_blk, transcoder_texture_format fmt,
					const uint8_t* pSrcBytes, uint32_t src_comps, bool check_alpha_plane) -> bool
				{
					const uint32_t bpb = basist::basis_get_bytes_per_block_or_pixel(fmt);
					const uint32_t blk_w = (img_w + 3u) >> 2;
					const uint32_t blk_h = (img_h + 3u) >> 2;
					const basisu::texture_format ufmt = to_unpack_fmt(fmt);
					if (!check_pitched_guards(tag, "scalar", out_sc, blk_w, blk_h, stride_blk, bpb))
						return false;
					if (!simd_ok)
					{
						basisu::color_rgba dec[16];
						for (uint32_t by = 0; by < blk_h; by++)
						{
							for (uint32_t bx = 0; bx < blk_w; bx++)
							{
								const uint8_t* pBlk = out_sc.data() + ((size_t)by * stride_blk + bx) * bpb;
								if (!basisu::unpack_block(ufmt, pBlk, dec, false))
								{
									case_fail("simd/etc1f_exact %s: scalar emitted invalid block at (%u,%u)", tag, bx, by);
									return false;
								}
							}
						}
						return true;
					}
					if (!check_pitched_guards(tag, "SIMD", out_si, blk_w, blk_h, stride_blk, bpb))
						return false;
					if (memcmp(out_sc.data(), out_si.data(), out_sc.size()) == 0)
						return true;
					if (!is_x87_fp)
					{
						case_fail("simd/etc1f_exact %s: SIMD output differs from scalar", tag);
						return false;
					}
					// On x87 scalar FP, never fail open: decode every differing block and validate against source 4x4 pixels.
					for (uint32_t by = 0; by < blk_h; by++)
					{
						for (uint32_t bx = 0; bx < blk_w; bx++)
						{
							const size_t ofs = ((size_t)by * stride_blk + bx) * bpb;
							const uint8_t* pSc = out_sc.data() + ofs;
							const uint8_t* pSi = out_si.data() + ofs;
							if (memcmp(pSc, pSi, bpb) == 0)
								continue;
							basisu::color_rgba dec_sc_b[16], dec_si_b[16];
							if (!basisu::unpack_block(ufmt, pSc, dec_sc_b, false) ||
								!basisu::unpack_block(ufmt, pSi, dec_si_b, false))
							{
								case_fail("simd/etc1f_exact %s: unpack_block failed on x87 diff at (%u,%u)", tag, bx, by);
								return false;
							}
							color_rgba src_blk[16], dec_sc[16], dec_si[16];
							for (uint32_t py = 0; py < 4u; py++)
							{
								const uint32_t sy = basisu::minimum(by * 4u + py, img_h - 1u);
								for (uint32_t px_i = 0; px_i < 4u; px_i++)
								{
									const uint32_t sx = basisu::minimum(bx * 4u + px_i, img_w - 1u);
									const uint32_t k = py * 4u + px_i;
									if (check_alpha_plane)
									{
										const uint8_t a = pSrcBytes[((size_t)sy * img_w + sx) * 4u + 3u];
										src_blk[k].set(a, a, a, 255u);
									}
									else if (src_comps == 1u)
									{
										const uint8_t v = pSrcBytes[(size_t)sy * img_w + sx];
										src_blk[k].set(v, v, v, 255u);
									}
									else
									{
										const uint8_t* sp = pSrcBytes + ((size_t)sy * img_w + sx) * 4u;
										const uint8_t a = (fmt == transcoder_texture_format::cTFETC2_RGBA) ? sp[3] : 255u;
										src_blk[k].set(sp[0], sp[1], sp[2], a);
									}
									const uint8_t a_sc = (fmt == transcoder_texture_format::cTFETC2_RGBA) ? dec_sc_b[k].a : 255u;
									const uint8_t a_si = (fmt == transcoder_texture_format::cTFETC2_RGBA) ? dec_si_b[k].a : 255u;
									dec_sc[k].set(dec_sc_b[k].r, dec_sc_b[k].g, dec_sc_b[k].b, a_sc);
									dec_si[k].set(dec_si_b[k].r, dec_si_b[k].g, dec_si_b[k].b, a_si);
								}
							}
							// Solid blocks are strictly integer-only (never relaxed on x87).
							bool is_solid_rgb = true;
							for (uint32_t k = 1u; k < 16u; k++)
							{
								if ((src_blk[k].r != src_blk[0].r) || (src_blk[k].g != src_blk[0].g) || (src_blk[k].b != src_blk[0].b))
								{
									is_solid_rgb = false;
									break;
								}
							}
							if (is_solid_rgb && ((fmt != transcoder_texture_format::cTFETC2_RGBA) || (memcmp(pSc + 8, pSi + 8, 8) != 0)))
							{
								case_fail("simd/etc1f_exact %s (%u,%u): solid RGB/Y block must be byte-exact even on x87", tag, bx, by);
								return false;
							}
							double diff_rmse = 0.0, src_rmse_sc = 0.0, src_rmse_si = 0.0, src_rmse_delta = 0.0;
							uint32_t max_ch = 0;
							measure_4x4_rgba_diff(src_blk, dec_sc, dec_si, diff_rmse, max_ch, src_rmse_sc, src_rmse_si, src_rmse_delta);
							if (!x87_block_close(diff_rmse, src_rmse_sc, src_rmse_si, src_rmse_delta))
							{
								case_fail("simd/etc1f_exact %s (%u,%u): x87 scalar vs SSE decoded pixels diverged "
									"(diff_rmse=%.2f max_ch=%u src_rmse sc=%.2f si=%.2f delta=%.2f)",
									tag, bx, by, diff_rmse, max_ch, src_rmse_sc, src_rmse_si, src_rmse_delta);
								return false;
							}
							if (x87_diff_blocks == 0u) x87_first_tag = tag;
							x87_diff_blocks++;
							if (diff_rmse > x87_max_diff_rmse) x87_max_diff_rmse = diff_rmse;
							if (max_ch > x87_max_ch) x87_max_ch = max_ch;
							if (src_rmse_delta > x87_max_src_rmse_delta) x87_max_src_rmse_delta = src_rmse_delta;
						}
					}
					return true;
				};

				std::vector<uint8_t> img_rgba((size_t)W * H * 4u);
				std::vector<uint8_t> img_gray((size_t)W * H);
				uint32_t erng = 0xE2E7C100u;
				auto enext8 = [&erng]() -> uint8_t { erng = erng * 1664525u + 1013904223u; return (uint8_t)(erng >> 24); };
				for (uint32_t y = 0; y < H; y++)
				{
					for (uint32_t x = 0; x < W; x++)
					{
						uint8_t r, g, b, a;
						if ((x < 8u) && (y < 8u))
						{
							r = 123u; g = 45u; b = 210u; a = (uint8_t)((x * 19u + y * 31u) & 255u);
						}
						else if ((x < 16u) && (y < 8u))
						{
							const uint8_t v = (uint8_t)((x * 23u + y * 17u) & 255u);
							r = v; g = v; b = v; a = 255u;
						}
						else if ((x < 24u) && (y < 8u))
						{
							const uint8_t v = (uint8_t)(40u + ((x * 13u + y * 29u) % 180u));
							r = (uint8_t)(v + 1u); g = v; b = (uint8_t)(v - 1u); a = (uint8_t)(128u + (x & 7u));
						}
						else if (y < 16u)
						{
							const uint8_t v = (uint8_t)(((x >> 2) & 1u) ? 90u : 150u) + (uint8_t)((x + y) & 3u);
							r = v; g = (uint8_t)(v + 20u); b = (uint8_t)(v - 20u); a = (uint8_t)(200u + (y & 3u));
						}
						else
						{
							r = enext8(); g = enext8(); b = enext8(); a = enext8();
						}
						const size_t idx = ((size_t)y * W + x) * 4u;
						img_rgba[idx + 0u] = r; img_rgba[idx + 1u] = g; img_rgba[idx + 2u] = b; img_rgba[idx + 3u] = a;
						img_gray[(size_t)y * W + x] = r;
					}
				}

				static const struct { transcoder_texture_format fmt; bool full_etc2; uint32_t comps; const char* tag; } s_e2e[] = {
					{ transcoder_texture_format::cTFETC1_RGB, false, 4u, "e2e_etc1_rgba" },
					{ transcoder_texture_format::cTFETC1_RGB, false, 1u, "e2e_etc1_gray" },
					{ transcoder_texture_format::cTFETC2_RGB, false, 4u, "e2e_etc2_rgb_nofull" },
					{ transcoder_texture_format::cTFETC2_RGB, true,  4u, "e2e_etc2_rgb_full" },
					{ transcoder_texture_format::cTFETC2_RGBA, false, 4u, "e2e_etc2_rgba_nofull" },
					{ transcoder_texture_format::cTFETC2_RGBA, true,  4u, "e2e_etc2_rgba_full" }
				};
				for (uint32_t ei = 0; (ei < BASISU_ARRAY_SIZE(s_e2e)) && (!case_failed()); ei++)
				{
					const auto& cfg = s_e2e[ei];
					if (!basist::basisu_rt_encode_is_format_supported(cfg.fmt))
						continue;
					const uint32_t bpb = basist::basis_get_bytes_per_block_or_pixel(cfg.fmt);
					std::vector<uint8_t> out_sc((size_t)num_blk_buf * bpb + kTrailGuard, 0xA5);
					std::vector<uint8_t> out_si((size_t)num_blk_buf * bpb + kTrailGuard, 0xA5);
					basist::rt_encode_params ep;
					ep.m_full_etc2 = cfg.full_etc2;
					const uint8_t* pSrc = (cfg.comps == 1u) ? img_gray.data() : img_rgba.data();

					transcoder_internal_reset_etc1f_simd_calls();
					transcoder_internal_set_simd(false);
					if (!basist::basisu_rt_encode_image(pSrc, W, H, cfg.comps, 0u, out_sc.data(), num_blk_buf, cfg.fmt, ep, pitch_blk))
					{
						case_fail("simd/etc1f_exact %s: scalar basisu_rt_encode_image failed", cfg.tag);
						break;
					}
					add_etc1f_calls(etc1f_off_calls);

					if (simd_ok)
					{
						transcoder_internal_reset_etc1f_simd_calls();
						transcoder_internal_set_simd(true);
						if (!basist::basisu_rt_encode_image(pSrc, W, H, cfg.comps, 0u, out_si.data(), num_blk_buf, cfg.fmt, ep, pitch_blk))
						{
							case_fail("simd/etc1f_exact %s: SIMD basisu_rt_encode_image failed", cfg.tag);
							break;
						}
						add_etc1f_calls(etc1f_on_calls);
					}
					check_e2e_block_grid(cfg.tag, out_sc, out_si, W, H, pitch_blk, cfg.fmt, pSrc, cfg.comps, false);
				}

				if (!case_failed() && basist::basisu_rt_encode_is_format_supported(transcoder_texture_format::cTFETC1_RGB))
				{
					std::vector<uint8_t> rgb_sc((size_t)num_blk_buf * 8u + kTrailGuard, 0xA5), a_sc((size_t)num_blk_buf * 8u + kTrailGuard, 0xA5);
					std::vector<uint8_t> rgb_si((size_t)num_blk_buf * 8u + kTrailGuard, 0xA5), a_si((size_t)num_blk_buf * 8u + kTrailGuard, 0xA5);
					basist::rt_encode_params ep;

					transcoder_internal_reset_etc1f_simd_calls();
					transcoder_internal_set_simd(false);
					if (!basist::basisu_rt_encode_image_etc1_rgb_a(img_rgba.data(), W, H, 4u, 0u,
						rgb_sc.data(), num_blk_buf, a_sc.data(), num_blk_buf, ep, pitch_blk))
					{
						case_fail("simd/etc1f_exact e2e_etc1_rgb_a: scalar call failed");
					}
					add_etc1f_calls(etc1f_off_calls);

					if (simd_ok && !case_failed())
					{
						transcoder_internal_reset_etc1f_simd_calls();
						transcoder_internal_set_simd(true);
						if (!basist::basisu_rt_encode_image_etc1_rgb_a(img_rgba.data(), W, H, 4u, 0u,
							rgb_si.data(), num_blk_buf, a_si.data(), num_blk_buf, ep, pitch_blk))
						{
							case_fail("simd/etc1f_exact e2e_etc1_rgb_a: SIMD call failed");
						}
						add_etc1f_calls(etc1f_on_calls);
					}
					if (!case_failed())
						check_e2e_block_grid("e2e_etc1_rgb_a_rgb", rgb_sc, rgb_si, W, H, pitch_blk, transcoder_texture_format::cTFETC1_RGB, img_rgba.data(), 4u, false);
					if (!case_failed())
						check_e2e_block_grid("e2e_etc1_rgb_a_alpha", a_sc, a_si, W, H, pitch_blk, transcoder_texture_format::cTFETC1_RGB, img_rgba.data(), 4u, true);
				}

				// 10b. End-to-end ktx2_transcoder SIMD-vs-scalar parity for ETC1_RGB, ETC2_RGB, ETC2_RGBA
				//      on real KTX2 fixtures (when test_files_dir() is available).
				const std::string tf_dir = test_files_dir();
				if (!case_failed() && !tf_dir.empty())
				{
					static const char* const s_ktx2_files[] = { "lake_xuastc_zstd.ktx2", "kodim01.ktx2", "alpha32_uastc.ktx2" };
					static const struct { transcoder_texture_format fmt; uint32_t flags; const char* tag; } s_ktx2_cfgs[] = {
						{ transcoder_texture_format::cTFETC1_RGB,  0u, "ktx2_etc1" },
						{ transcoder_texture_format::cTFETC2_RGB,  0u, "ktx2_etc2_rgb" },
						{ transcoder_texture_format::cTFETC2_RGB,  basist::cDecodeFlagsNoFullETC2Encoder, "ktx2_etc2_rgb_nofull" },
						{ transcoder_texture_format::cTFETC2_RGBA, 0u, "ktx2_etc2_rgba" },
						{ transcoder_texture_format::cTFETC2_RGBA, basist::cDecodeFlagsNoFullETC2Encoder, "ktx2_etc2_rgba_nofull" }
					};
					for (const char* pFile : s_ktx2_files)
					{
						if (case_failed()) break;
						bytes kdata;
						if (!basisu::read_file_to_vec((tf_dir + "/" + pFile).c_str(), kdata) || kdata.empty())
							continue;
						basist::ktx2_transcoder kt;
						if (!kt.init(kdata.data(), (uint32_t)kdata.size()) || !kt.start_transcoding())
						{
							case_fail("simd/etc1f_exact %s: ktx2_transcoder init/start_transcoding failed", pFile);
							break;
						}
						basist::ktx2_image_level_info linfo;
						if (!kt.get_image_level_info(linfo, 0, 0, 0))
						{
							case_fail("simd/etc1f_exact %s: get_image_level_info failed", pFile);
							break;
						}
						const uint32_t kw = linfo.m_orig_width, kh = linfo.m_orig_height;
						const uint32_t kbw = (kw + 3u) >> 2, kbh = (kh + 3u) >> 2;
						const uint32_t kblocks = kbw * kbh;

						// Decode reference RGBA32 once (only needed if is_x87_fp hits a diff).
						std::vector<uint8_t> ref_rgba;
						if (is_x87_fp)
						{
							ref_rgba.resize((size_t)kw * kh * 4u);
							transcoder_internal_set_simd(false);
							if (!kt.transcode_image_level(0, 0, 0, ref_rgba.data(), kw * kh, transcoder_texture_format::cTFRGBA32, 0u, kw, kh))
							{
								case_fail("simd/etc1f_exact %s: RGBA32 reference transcode failed", pFile);
								break;
							}
						}

						for (uint32_t ci = 0; (ci < BASISU_ARRAY_SIZE(s_ktx2_cfgs)) && (!case_failed()); ci++)
						{
							const auto& kc = s_ktx2_cfgs[ci];
							if (!basist::basis_is_format_supported(kc.fmt, kt.get_basis_tex_format()))
								continue;
							const uint32_t bpb = basist::basis_get_bytes_per_block_or_pixel(kc.fmt);
							std::vector<uint8_t> k_sc((size_t)kblocks * bpb + kTrailGuard, 0xA5);
							std::vector<uint8_t> k_si((size_t)kblocks * bpb + kTrailGuard, 0xA5);

							transcoder_internal_reset_etc1f_simd_calls();
							transcoder_internal_set_simd(false);
							if (!kt.transcode_image_level(0, 0, 0, k_sc.data(), kblocks, kc.fmt, kc.flags))
							{
								case_fail("simd/etc1f_exact %s/%s: scalar transcode failed", pFile, kc.tag);
								break;
							}
							add_etc1f_calls(etc1f_off_calls);

							if (simd_ok)
							{
								transcoder_internal_reset_etc1f_simd_calls();
								transcoder_internal_set_simd(true);
								if (!kt.transcode_image_level(0, 0, 0, k_si.data(), kblocks, kc.fmt, kc.flags))
								{
									case_fail("simd/etc1f_exact %s/%s: SIMD transcode failed", pFile, kc.tag);
									break;
								}
								add_etc1f_calls(etc1f_on_calls);
							}
							check_e2e_block_grid(kc.tag, k_sc, k_si, kw, kh, kbw, kc.fmt, ref_rgba.empty() ? nullptr : ref_rgba.data(), 4u, false);
						}
					}
				}
			}

			// 11. Per-kernel dispatch hook verification (all 6 > 0 with SIMD on; all 6 == 0 with SIMD off / scalar).
			if (!case_failed())
			{
				for (uint32_t k = 0; k < (uint32_t)basist::etc1f::cETC1FSimd_Count; k++)
				{
					vlog("  etc1f_exact kernel[%u] %s: off=%llu on=%llu\n", k, s_etc1f_kernel_names[k],
						(unsigned long long)etc1f_off_calls[k], (unsigned long long)etc1f_on_calls[k]);
					if (etc1f_off_calls[k] != 0)
						case_fail("simd/etc1f_exact: etc1f SIMD kernel '%s' fired %llu times during SIMD OFF / scalar pass (expected 0)",
							s_etc1f_kernel_names[k], (unsigned long long)etc1f_off_calls[k]);
					if (simd_ok && (etc1f_on_calls[k] == 0))
						case_fail("simd/etc1f_exact: etc1f SIMD kernel '%s' never fired during SIMD ON pass (expected > 0)",
							s_etc1f_kernel_names[k]);
				}
				if (!case_failed() && simd_ok && is_x87_fp && (x87_diff_blocks > 0u))
				{
					case_expected_diff("%u etc1f block(s) differed between x87 scalar and float32 SSE (first: %s; max diff_rmse=%.2f max_ch=%u max src_rmse_delta=%.2f)",
						x87_diff_blocks, x87_first_tag, x87_max_diff_rmse, x87_max_ch, x87_max_src_rmse_delta);
				}
			}
#else
			case_skip("BASISD_SUPPORT_XUASTC=0");
#endif
			case_end();
		}

		// Direct bit-exact parity for pack_eac (EAC_FAST) and pack_eac_high_quality (EAC_HQ) on native SIMD ISAs
		// (SSE 4.1 / baseline ARMv8-A NEON; WASM SIMD128 parity & hooks are covered by em_bc7f_ident.py / em_bc7f_hash.cpp)
		// vs scalar: curated edge cases, solid 0..255, range<=5, 2-value exact/non-exact, cutout/leak/Tier B/C,
		// interior ramps/skewed, midpoint ties, clamped LS boundary cases, spec-decoded input blocks + stride=1/4 parity,
		// 16-position range<=5 and EmitWinning column-major impulse KATs, tight exact-sized heap src & exact-8-byte dst buffers
		// across strides (1, 2, 3, 4, 5, 7, 16) + unaligned offsets 0..15 with 0xA5 dst guards, 4,096/16,384 PRNG blocks,
		// independent EAC decode/mul!=0 checks, and all 4 per-kernel dispatch hooks. Never skips on scalar builds
		// (verifies scalar invariants and all 4 hooks == 0).
		if (case_begin("simd/eac_exact"))
		{
#if !defined(BASISD_SUPPORT_UASTC) || BASISD_SUPPORT_UASTC
			const bool simd_ok = eac_internal_simd_expected();
			simd_restore_guard simd_guard(false);
			if (simd_ok)
			{
				if (basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/eac_exact: SIMD still enabled after transcoder_internal_set_simd(false)");
				transcoder_internal_set_simd(true);
				if (!basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/eac_exact: SIMD not enabled after transcoder_internal_set_simd(true)");
			}

			static const char* const s_eac_kernel_names[basist::cEACSimd_Count] = {
				"EvalBatchSSE",
				"EvalBatchLS",
				"EmitWinning",
				"EvalJointLS"
			};
			uint64_t eac_off_calls[basist::cEACSimd_Count] = {};
			uint64_t eac_on_calls[basist::cEACSimd_Count] = {};
			auto add_eac_calls = [](uint64_t dst[basist::cEACSimd_Count])
			{
				for (uint32_t k = 0; k < (uint32_t)basist::cEACSimd_Count; k++)
					dst[k] += transcoder_internal_eac_simd_calls((basist::eac_simd_kernel_id)k);
			};

			// Independent EAC A8/R11 8-bit decoder (OpenGL ES 3.0 spec C.1.3) for sanity & lossless checks.
			auto decode_eac_u8 = [](const uint8_t blk[8], uint8_t out16[16]) -> uint32_t
			{
				static const int8_t s_mod[16][8] = {
					{ -3, -6, -9, -15, 2, 5, 8, 14 },
					{ -3, -7, -10, -13, 2, 6, 9, 12 },
					{ -2, -5, -8, -13, 1, 4, 7, 12 },
					{ -2, -4, -6, -13, 1, 3, 5, 12 },
					{ -3, -6, -8, -12, 2, 5, 7, 11 },
					{ -3, -7, -9, -11, 2, 6, 8, 10 },
					{ -4, -7, -8, -11, 3, 6, 7, 10 },
					{ -3, -5, -8, -11, 2, 4, 7, 10 },
					{ -2, -6, -8, -10, 1, 5, 7, 9 },
					{ -2, -5, -8, -10, 1, 4, 7, 9 },
					{ -2, -4, -8, -10, 1, 3, 7, 9 },
					{ -2, -5, -7, -10, 1, 4, 6, 9 },
					{ -3, -4, -7, -10, 2, 3, 6, 9 },
					{ -1, -2, -3, -10, 0, 1, 2, 9 },
					{ -4, -6, -8, -9, 3, 5, 7, 8 },
					{ -3, -5, -7, -9, 2, 4, 6, 8 }
				};
				const int base = blk[0];
				const uint32_t mul = blk[1] >> 4;
				const uint32_t tbl = blk[1] & 0xFu;
				uint64_t sels = 0;
				for (uint32_t b = 2; b < 8; b++)
					sels = (sels << 8) | blk[b];
				for (uint32_t x = 0; x < 4; x++)
				{
					for (uint32_t y = 0; y < 4; y++)
					{
						const uint32_t bit = 45u - 3u * (x * 4u + y);
						const uint32_t s = (uint32_t)((sels >> bit) & 7u);
						int v = base + (int)mul * (int)s_mod[tbl][s];
						if (v < 0) v = 0;
						else if (v > 255) v = 255;
						out16[y * 4u + x] = (uint8_t)v;
					}
				}
				return mul;
			};

			auto check_eac_block = [&](const char* tag, uint32_t idx, const uint8_t px16[16],
				uint32_t stride = 1u, uint32_t src_ofs = 0u, uint32_t dst_ofs = 0u, bool expect_lossless = false) -> bool
			{
				const size_t kGuard = 16u;
				// Tight exact-sized heap read buffer: last valid byte is at src_ofs + 15*stride (proves zero over-read under ASan!).
				const size_t src_span = 15u * (size_t)stride + 1u;
				std::vector<uint8_t> tight_src(src_ofs + src_span, 0xCC);
				for (uint32_t i = 0; i < 16u; i++)
					tight_src[src_ofs + (size_t)i * (size_t)stride] = px16[i];
				const uint8_t* pSrc = tight_src.data() + src_ofs;

				for (uint32_t hq = 0; hq < 2u; hq++)
				{
					std::vector<uint8_t> dst_sc(kGuard + dst_ofs + 8u + kGuard, 0xA5);
					std::vector<uint8_t> dst_si(kGuard + dst_ofs + 8u + kGuard, 0xA5);
					uint8_t* pSc = dst_sc.data() + kGuard + dst_ofs;
					uint8_t* pSi = dst_si.data() + kGuard + dst_ofs;

					auto guards_ok = [&](const std::vector<uint8_t>& buf) -> bool
					{
						for (size_t i = 0; i < kGuard + dst_ofs; i++)
							if (buf[i] != 0xA5) return false;
						for (size_t i = kGuard + dst_ofs + 8u; i < buf.size(); i++)
							if (buf[i] != 0xA5) return false;
						return true;
					};

					transcoder_internal_reset_eac_simd_calls();
					transcoder_internal_set_simd(false);
					if (hq)
						basist::pack_eac_high_quality(pSc, pSrc, stride);
					else
						basist::pack_eac(pSc, pSrc, stride);
					add_eac_calls(eac_off_calls);

					if (!guards_ok(dst_sc))
					{
						case_fail("simd/eac_exact %s[%u] (%s stride=%u): scalar clobbered dst guards", tag, idx, hq ? "HQ" : "FAST", stride);
						return false;
					}

					uint8_t dec[16];
					const uint32_t mul = decode_eac_u8(pSc, dec);
					if (mul == 0u)
					{
						case_fail("simd/eac_exact %s[%u] (%s): encoder emitted illegal EAC multiplier 0", tag, idx, hq ? "HQ" : "FAST");
						return false;
					}
					if (expect_lossless && (memcmp(dec, px16, 16) != 0))
					{
						case_fail("simd/eac_exact %s[%u] (%s): expected lossless encode (SSE==0) but decoded pixels differ", tag, idx, hq ? "HQ" : "FAST");
						return false;
					}

					if (simd_ok)
					{
						transcoder_internal_reset_eac_simd_calls();
						transcoder_internal_set_simd(true);
						if (hq)
							basist::pack_eac_high_quality(pSi, pSrc, stride);
						else
							basist::pack_eac(pSi, pSrc, stride);
						add_eac_calls(eac_on_calls);

						if (!guards_ok(dst_si))
						{
							case_fail("simd/eac_exact %s[%u] (%s stride=%u src_ofs=%u dst_ofs=%u): SIMD clobbered dst guards",
								tag, idx, hq ? "HQ" : "FAST", stride, src_ofs, dst_ofs);
							return false;
						}
						if (memcmp(pSc, pSi, 8) != 0)
						{
							case_fail("simd/eac_exact %s[%u] (%s stride=%u): SIMD output differs from scalar "
								"(sc=%02X%02X%02X%02X%02X%02X%02X%02X si=%02X%02X%02X%02X%02X%02X%02X%02X)",
								tag, idx, hq ? "HQ" : "FAST", stride,
								pSc[0], pSc[1], pSc[2], pSc[3], pSc[4], pSc[5], pSc[6], pSc[7],
								pSi[0], pSi[1], pSi[2], pSi[3], pSi[4], pSi[5], pSi[6], pSi[7]);
							return false;
						}
					}
				}
				return true;
			};

			// 1. All 256 solid blocks (stride=1 and stride=4).
			for (uint32_t v = 0; (v < 256u) && (!case_failed()); v++)
			{
				uint8_t blk[16];
				memset(blk, (int)v, 16);
				if (!check_eac_block("solid_s1", v, blk, 1u, 0u, 0u, true)) break;
				if ((v & 15u) == 0u)
					if (!check_eac_block("solid_s4", v, blk, 4u, 0u, 0u, true)) break;
			}

			// 2. Exhaustive range <= 5 lossless blocks across all (lo, span) pairs (span 1..5, lo 0..255-span).
			if (!case_failed())
			{
				for (uint32_t span = 1u; (span <= 5u) && (!case_failed()); span++)
				{
					for (uint32_t lo = 0u; (lo + span <= 255u) && (!case_failed()); lo++)
					{
						uint8_t blk[16];
						const uint32_t rot = (lo + span) & 15u;
						for (uint32_t i = 0; i < 16u; i++)
							blk[(i + rot) & 15u] = (uint8_t)(lo + (i % (span + 1u)));
						const uint32_t tag_id = (span << 8) | lo;
						if (!check_eac_block("range5_s1", tag_id, blk, 1u, 0u, 0u, true)) break;
						if ((lo & 31u) == 0u)
							if (!check_eac_block("range5_s4", tag_id, blk, 4u, 0u, 0u, true)) break;
					}
				}
			}

			// 3. Exhaustive 2-value exactness & parity: all 499 {0,x}/{x,255} boundary pairs (always lossless)
			//    + all 248 interior spans range=6..253 (independent spec check of all 151 exact vs 97 non-exact spans).
			if (!case_failed())
			{
				// 3a. All 250 {0, x} (x=6..255) and 249 {x, 255} (x=1..249) boundary pairs must be lossless.
				for (uint32_t x = 6u; (x <= 255u) && (!case_failed()); x++)
				{
					uint8_t blk[16];
					const uint32_t inv = x & 1u;
					const uint32_t rot = x & 15u;
					for (uint32_t i = 0; i < 16u; i++)
						blk[(i + rot) & 15u] = (((i & 1u) ^ ((i >> 2) & 1u) ^ inv) != 0u) ? (uint8_t)x : 0u;
					check_eac_block("two_val_b0", x, blk, 1u, 0u, 0u, true);
				}
				for (uint32_t x = 1u; (x <= 249u) && (!case_failed()); x++)
				{
					uint8_t blk[16];
					const uint32_t inv = x & 1u;
					const uint32_t rot = x & 15u;
					for (uint32_t i = 0; i < 16u; i++)
						blk[(i + rot) & 15u] = (((i & 1u) ^ ((i >> 2) & 1u) ^ inv) != 0u) ? 255u : (uint8_t)x;
					check_eac_block("two_val_b255", x, blk, 1u, 0u, 0u, true);
				}

				// 3b. All 248 interior spans (range=6..253) with independent spec exactness oracle.
				static const int8_t s_spec_mod[16][8] = {
					{ -3, -6, -9, -15, 2, 5, 8, 14 }, { -3, -7, -10, -13, 2, 6, 9, 12 },
					{ -2, -5, -8, -13, 1, 4, 7, 12 }, { -2, -4, -6, -13, 1, 3, 5, 12 },
					{ -3, -6, -8, -12, 2, 5, 7, 11 }, { -3, -7, -9, -11, 2, 6, 8, 10 },
					{ -4, -7, -8, -11, 3, 6, 7, 10 }, { -3, -5, -8, -11, 2, 4, 7, 10 },
					{ -2, -6, -8, -10, 1, 5, 7, 9 },  { -2, -5, -8, -10, 1, 4, 7, 9 },
					{ -2, -4, -8, -10, 1, 3, 7, 9 },  { -2, -5, -7, -10, 1, 4, 6, 9 },
					{ -3, -4, -7, -10, 2, 3, 6, 9 },  { -1, -2, -3, -10, 0, 1, 2, 9 },
					{ -4, -6, -8, -9, 3, 5, 7, 8 },   { -3, -5, -7, -9, 2, 4, 6, 8 }
				};
				uint32_t exact_spans = 0u, non_exact_spans = 0u;
				for (uint32_t range = 6u; (range <= 253u) && (!case_failed()); range++)
				{
					const uint32_t lo = 1u + ((254u - range) / 2u);
					const uint32_t hi = lo + range;
					bool spec_exact = false;
					for (uint32_t tbl = 0u; (tbl < 16u) && !spec_exact; tbl++)
					{
						for (uint32_t mul = 1u; (mul <= 15u) && !spec_exact; mul++)
						{
							for (uint32_t s0 = 0u; (s0 < 8u) && !spec_exact; s0++)
							{
								const int base = (int)lo - (int)mul * (int)s_spec_mod[tbl][s0];
								if ((base < 0) || (base > 255))
									continue;
								for (uint32_t s1 = 0u; s1 < 8u; s1++)
								{
									const int v1 = base + (int)mul * (int)s_spec_mod[tbl][s1];
									if (v1 == (int)hi)
									{
										spec_exact = true;
										break;
									}
								}
							}
						}
					}
					if (spec_exact) exact_spans++;
					else non_exact_spans++;

					const uint32_t lo_candidates[3] = { lo, 1u, 254u - range };
					for (uint32_t ei = 0u; (ei < 3u) && (!case_failed()); ei++)
					{
						const uint32_t cur_lo = lo_candidates[ei];
						bool dup = false;
						for (uint32_t pj = 0u; pj < ei; pj++)
							if (lo_candidates[pj] == cur_lo) { dup = true; break; }
						if (dup)
							continue;
						const uint32_t cur_hi = cur_lo + range;
						uint8_t blk[16];
						const uint32_t inv = (range ^ ei) & 1u;
						const uint32_t rot = (range + ei) & 15u;
						for (uint32_t i = 0; i < 16u; i++)
							blk[(i + rot) & 15u] = (((i & 1u) ^ ((i >> 2) & 1u) ^ inv) != 0u) ? (uint8_t)cur_hi : (uint8_t)cur_lo;
						check_eac_block("two_val_int", (range << 2) | ei, blk, 1u, 0u, 0u, spec_exact);
					}
				}
				if (!case_failed() && ((exact_spans != 151u) || (non_exact_spans != 97u)))
					case_fail("simd/eac_exact: unexpected 2-value interior exactness split (%u exact, %u non-exact; expected 151/97)",
						exact_spans, non_exact_spans);
			}

			// 3c. Spec-decoded input blocks (all 16 tables, mul=1/15, bases 0/128/255, all 16 column-major (x,y) positions)
			//     with explicit stride=1 vs stride=4 parity, bounded re-decode error, and 16-position column-major impulse KATs.
			if (!case_failed())
			{
				const uint8_t kat_bases[3] = { 0u, 128u, 255u };
				const uint8_t kat_muls[2] = { 1u, 15u };
				for (uint32_t tbl = 0u; (tbl < 16u) && (!case_failed()); tbl++)
				{
					for (uint32_t bi = 0u; (bi < 3u) && (!case_failed()); bi++)
					{
						for (uint32_t mi = 0u; (mi < 2u) && (!case_failed()); mi++)
						{
							uint8_t wire[8];
							wire[0] = kat_bases[bi];
							wire[1] = (uint8_t)((kat_muls[mi] << 4) | tbl);
							uint64_t sels = 0;
							for (uint32_t x = 0u; x < 4u; x++)
							{
								for (uint32_t y = 0u; y < 4u; y++)
								{
									// Distinct non-symmetric 3-bit selector pattern across all 16 (x,y) coordinates.
									const uint32_t s = (x * 5u + y * 3u + tbl + bi + mi) & 7u;
									const uint32_t bit = 45u - 3u * (x * 4u + y);
									sels |= ((uint64_t)s) << bit;
								}
							}
							for (uint32_t b = 0u; b < 6u; b++)
								wire[2u + b] = (uint8_t)((sels >> (40u - b * 8u)) & 0xFFu);

							uint8_t dec_px[16];
							decode_eac_u8(wire, dec_px);

							// Verify scalar/SIMD/stride parity on spec-decoded input blocks across all 16 tables, mul=1/15, bases 0/128/255.
							const uint32_t kid = (tbl << 4) | (bi << 1) | mi;
							if (!check_eac_block("wire_kat_s1", kid, dec_px, 1u, 0u, 0u, false)) break;
							if (!check_eac_block("wire_kat_s4", kid, dec_px, 4u, 0u, 0u, false)) break;

							uint8_t px4[64];
							memset(px4, 0xCC, sizeof(px4));
							for (uint32_t i = 0u; i < 16u; i++) px4[i * 4u] = dec_px[i];
							uint8_t b1[8], b4[8];
							transcoder_internal_set_simd(simd_ok);
							basist::pack_eac(b1, dec_px, 1u);
							basist::pack_eac(b4, px4, 4u);
							if (memcmp(b1, b4, 8) != 0)
								case_fail("simd/eac_exact wire_kat[%u]: FAST stride=1 != stride=4 output", kid);
							// Verify encoded bytes decode via our independent spec decoder with mul != 0 and bounded squared error.
							uint8_t redec_fast[16], redec_hq[16];
							if (decode_eac_u8(b1, redec_fast) == 0u)
								case_fail("simd/eac_exact wire_kat[%u]: FAST mul==0", kid);
							basist::pack_eac_high_quality(b1, dec_px, 1u);
							basist::pack_eac_high_quality(b4, px4, 4u);
							if (memcmp(b1, b4, 8) != 0)
								case_fail("simd/eac_exact wire_kat[%u]: HQ stride=1 != stride=4 output", kid);
							if (decode_eac_u8(b1, redec_hq) == 0u)
								case_fail("simd/eac_exact wire_kat[%u]: HQ mul==0", kid);
							uint32_t sse_fast = 0u, sse_hq = 0u;
							for (uint32_t i = 0u; i < 16u; i++)
							{
								const int df = (int)redec_fast[i] - (int)dec_px[i];
								const int dh = (int)redec_hq[i] - (int)dec_px[i];
								sse_fast += (uint32_t)(df * df);
								sse_hq += (uint32_t)(dh * dh);
							}
							if (sse_fast > 4096u)
								case_fail("simd/eac_exact wire_kat[%u]: FAST re-decode SSE=%u exceeds bound 4096", kid, sse_fast);
							if (sse_hq > 1024u)
								case_fail("simd/eac_exact wire_kat[%u]: HQ re-decode SSE=%u exceeds bound 1024", kid, sse_hq);
						}
					}
				}

				// Verify column-major (x,y) selector bit order across all 16 positions on:
				// (a) a range<=5 impulse block ({100, 105}, exercises eac_pack_range5 / range-5 SIMD packer), and
				// (b) a 3-value range>5 exact EAC block ({108, 128, 146} from tbl=13, mul=2, base=128; exercises EmitWinning
				//     on both FAST & HQ and verifies lossless SSE==0 via the independent spec decoder).
				const uint64_t emit_before = eac_on_calls[basist::cEACSimd_EmitWinning];
				for (uint32_t py = 0u; (py < 4u) && (!case_failed()); py++)
				{
					for (uint32_t px = 0u; (px < 4u) && (!case_failed()); px++)
					{
						uint8_t imp_r5[16];
						memset(imp_r5, 100, sizeof(imp_r5));
						imp_r5[py * 4u + px] = 105;
						if (!check_eac_block("impulse_r5", py * 4u + px, imp_r5, 1u, 0u, 0u, true))
							break;

						uint8_t imp_ew[16];
						memset(imp_ew, 128, sizeof(imp_ew));
						imp_ew[py * 4u + px] = 146;
						imp_ew[(py ^ 2u) * 4u + (px ^ 2u)] = 108;
						if (!check_eac_block("impulse_emit_winning", py * 4u + px, imp_ew, 1u, 0u, 0u, true))
							break;
					}
				}
				if (!case_failed() && simd_ok && (eac_on_calls[basist::cEACSimd_EmitWinning] == emit_before))
					case_fail("simd/eac_exact: 16-position EmitWinning impulse check did not dispatch EmitWinning SIMD kernel");
			}

			// 4. Curated boundary, AA cutout (Tier A-leak / B / C), interior ramps, skewed outlier-drop, and clamped-LS edge blocks.
			if (!case_failed())
			{
				static const uint8_t s_curated[][16] = {
					// Cutout AA edge (Tier B / Tier C, 0 + interior + 255)
					{ 0, 0, 0, 12, 0, 48, 128, 255, 0, 96, 210, 255, 19, 175, 255, 255 },
					// Severe cutout with extreme clusters (SSE > 320, alpha_range >= 200)
					{ 0, 0, 255, 255, 0, 85, 170, 255, 33, 222, 0, 255, 127, 128, 64, 192 },
					// Boundary touching 0 only, skewed high
					{ 0, 180, 185, 190, 195, 200, 205, 210, 212, 215, 218, 220, 222, 225, 228, 230 },
					// Boundary touching 255 only, skewed low
					{ 10, 12, 15, 18, 20, 22, 25, 28, 30, 32, 35, 38, 40, 45, 50, 255 },
					// Interior smooth ramp
					{ 32, 41, 50, 59, 68, 77, 86, 95, 104, 113, 122, 131, 140, 149, 158, 167 },
					// Interior strongly skewed (skew >= 20, triggers outlier-drop)
					{ 20, 22, 24, 26, 28, 30, 32, 34, 36, 38, 40, 42, 44, 46, 48, 210 },
					// Exact midpoint-tie stress block (table 0, base=128, mul=4 -> p={68,92,104,116,136,148,160,184}, midpoints={80,98,110,126,142,154,172})
					{ 80, 81, 98, 99, 110, 111, 126, 127, 142, 143, 154, 155, 172, 173, 68, 184 },
					// Subtle clamped-LS block: raw[k]==0 while r0<0 and raw[k]==255 while r7>255
					{ 0, 0, 0, 5, 15, 30, 60, 120, 180, 225, 245, 250, 255, 255, 255, 255 }
				};
				for (uint32_t ci = 0; (ci < BASISU_ARRAY_SIZE(s_curated)) && (!case_failed()); ci++)
				{
					check_eac_block("curated_s1", ci, s_curated[ci], 1u);
					if (!case_failed())
						check_eac_block("curated_s4", ci, s_curated[ci], 4u);
					if (!case_failed())
						check_eac_block("curated_s3", ci, s_curated[ci], 3u);
				}
			}

			// 5. Unaligned pPixels & pDst offsets 0..15 across stride=1 and stride=4.
			if (!case_failed())
			{
				const uint8_t align_blk[16] = { 0, 17, 34, 51, 68, 85, 102, 119, 136, 153, 170, 187, 204, 221, 238, 255 };
				for (uint32_t ofs = 0; (ofs < 16u) && (!case_failed()); ofs++)
				{
					check_eac_block("unaligned_s1", ofs, align_blk, 1u, ofs, (ofs * 7u) & 15u);
					if (!case_failed())
						check_eac_block("unaligned_s4", ofs, align_blk, 4u, ofs, (ofs * 11u) & 15u);
				}
			}

			// 5b. Tight exact-8-byte dst heap buffer pass (zero bytes past dst_ofs + 8 so ASan catches any 1-byte OOB
			//     read/write past byte 7) + arbitrary EAC strides { 1, 2, 3, 4, 5, 7, 16 } across src_ofs=0..15 and
			//     dst_ofs=0..15, verifying scalar == SIMD and stride == 1 byte parity for both FAST and HQ.
			if (!case_failed())
			{
				static const uint8_t s_tight_blocks[][16] = {
					// Solid
					{ 123, 123, 123, 123, 123, 123, 123, 123, 123, 123, 123, 123, 123, 123, 123, 123 },
					// Range <= 5
					{ 100, 101, 102, 103, 104, 105, 100, 105, 102, 103, 101, 104, 105, 100, 103, 102 },
					// 2-value exact boundary {0, 177}
					{ 0, 177, 0, 177, 177, 0, 177, 0, 0, 0, 177, 177, 177, 0, 0, 177 },
					// 2-value exact interior {40, 190}
					{ 40, 190, 190, 40, 40, 40, 190, 190, 190, 40, 40, 190, 40, 190, 190, 40 },
					// Cutout AA (Tier B / C)
					{ 0, 0, 0, 12, 0, 48, 128, 255, 0, 96, 210, 255, 19, 175, 255, 255 },
					// Interior smooth ramp
					{ 32, 41, 50, 59, 68, 77, 86, 95, 104, 113, 122, 131, 140, 149, 158, 167 },
					// Skewed outlier-drop
					{ 20, 22, 24, 26, 28, 30, 32, 34, 36, 38, 40, 42, 44, 46, 48, 210 },
					// Exact midpoint-tie stress
					{ 80, 81, 98, 99, 110, 111, 126, 127, 142, 143, 154, 155, 172, 173, 68, 184 },
					// Clamped-LS boundary
					{ 0, 17, 34, 51, 68, 85, 102, 119, 136, 153, 170, 187, 204, 221, 238, 255 }
				};
				const uint32_t kNumTightBlocks = (uint32_t)BASISU_ARRAY_SIZE(s_tight_blocks);

				// Compute stride=1 scalar reference outputs (FAST and HQ) for each tight test block.
				uint8_t ref_s1[BASISU_ARRAY_SIZE(s_tight_blocks)][2][8];
				transcoder_internal_set_simd(false);
				for (uint32_t bi = 0; bi < kNumTightBlocks; bi++)
				{
					basist::pack_eac(ref_s1[bi][0], s_tight_blocks[bi], 1u);
					basist::pack_eac_high_quality(ref_s1[bi][1], s_tight_blocks[bi], 1u);
				}

				auto check_tight_dst_and_stride = [&](uint32_t bi, uint32_t stride, uint32_t src_ofs, uint32_t dst_ofs) -> bool
				{
					const uint8_t* px16 = s_tight_blocks[bi];
					const size_t src_span = 15u * (size_t)stride + 1u;
					std::vector<uint8_t> tight_src(src_ofs + src_span, 0xCC);
					for (uint32_t i = 0; i < 16u; i++)
						tight_src[src_ofs + (size_t)i * (size_t)stride] = px16[i];
					const uint8_t* pSrc = tight_src.data() + src_ofs;

					for (uint32_t hq = 0; hq < 2u; hq++)
					{
						// Exact dst_ofs + 8 byte heap allocation: ZERO trailing bytes past pDst + 7.
						std::vector<uint8_t> tight_dst_sc(dst_ofs + 8u, 0xA5);
						uint8_t* pSc = tight_dst_sc.data() + dst_ofs;

						transcoder_internal_reset_eac_simd_calls();
						transcoder_internal_set_simd(false);
						if (hq)
							basist::pack_eac_high_quality(pSc, pSrc, stride);
						else
							basist::pack_eac(pSc, pSrc, stride);
						add_eac_calls(eac_off_calls);

						for (uint32_t gi = 0; gi < dst_ofs; gi++)
						{
							if (tight_dst_sc[gi] != 0xA5)
							{
								case_fail("simd/eac_exact tight_dst[%u] (%s stride=%u src_ofs=%u dst_ofs=%u): scalar clobbered leading dst guard",
									bi, hq ? "HQ" : "FAST", stride, src_ofs, dst_ofs);
								return false;
							}
						}
						if (memcmp(pSc, ref_s1[bi][hq], 8) != 0)
						{
							case_fail("simd/eac_exact tight_dst[%u] (%s stride=%u src_ofs=%u dst_ofs=%u): scalar stride=%u differs from stride=1",
								bi, hq ? "HQ" : "FAST", stride, src_ofs, dst_ofs, stride);
							return false;
						}

						if (simd_ok)
						{
							std::vector<uint8_t> tight_dst_si(dst_ofs + 8u, 0xA5);
							uint8_t* pSi = tight_dst_si.data() + dst_ofs;

							transcoder_internal_reset_eac_simd_calls();
							transcoder_internal_set_simd(true);
							if (hq)
								basist::pack_eac_high_quality(pSi, pSrc, stride);
							else
								basist::pack_eac(pSi, pSrc, stride);
							add_eac_calls(eac_on_calls);

							for (uint32_t gi = 0; gi < dst_ofs; gi++)
							{
								if (tight_dst_si[gi] != 0xA5)
								{
									case_fail("simd/eac_exact tight_dst[%u] (%s stride=%u src_ofs=%u dst_ofs=%u): SIMD clobbered leading dst guard",
										bi, hq ? "HQ" : "FAST", stride, src_ofs, dst_ofs);
									return false;
								}
							}
							if (memcmp(pSi, pSc, 8) != 0)
							{
								case_fail("simd/eac_exact tight_dst[%u] (%s stride=%u src_ofs=%u dst_ofs=%u): SIMD output differs from scalar",
									bi, hq ? "HQ" : "FAST", stride, src_ofs, dst_ofs);
								return false;
							}
						}
					}
					return true;
				};

				static const uint32_t s_all_strides[] = { 1u, 2u, 3u, 4u, 5u, 7u, 16u };
				// Exact 8-byte dst (dst_ofs=0, src_ofs=0) across every path-covering block and every stride.
				for (uint32_t si = 0; (si < BASISU_ARRAY_SIZE(s_all_strides)) && (!case_failed()); si++)
				{
					const uint32_t stride = s_all_strides[si];
					for (uint32_t bi = 0; (bi < kNumTightBlocks) && (!case_failed()); bi++)
					{
						if (!check_tight_dst_and_stride(bi, stride, 0u, 0u))
							break;
					}
				}
				// Full src_ofs=0..15 x dst_ofs=0..15 sweep across all strides { 1, 2, 3, 4, 5, 7, 16 }.
				for (uint32_t si = 0; (si < BASISU_ARRAY_SIZE(s_all_strides)) && (!case_failed()); si++)
				{
					const uint32_t stride = s_all_strides[si];
					for (uint32_t src_ofs = 0; (src_ofs < 16u) && (!case_failed()); src_ofs++)
					{
						for (uint32_t dst_ofs = 0; (dst_ofs < 16u) && (!case_failed()); dst_ofs++)
						{
							const uint32_t bi = (si + src_ofs + dst_ofs) % kNumTightBlocks;
							if (!check_tight_dst_and_stride(bi, stride, src_ofs, dst_ofs))
								break;
						}
					}
				}
			}

			// 6. Diverse PRNG blocks (4,096 quick / 16,384 --full) covering uniform, smooth, bimodal, cutout, and boundary distributions.
			if (!case_failed())
			{
				const uint32_t num_rand = g_opts.full() ? 16384u : 4096u;
				uint64_t rng = ((uint64_t)g_opts.m_seed << 32) ^ 0xEAC51AD0C0DE1234ULL;
				auto next_u32 = [&]() -> uint32_t
				{
					rng ^= rng >> 12;
					rng ^= rng << 25;
					rng ^= rng >> 27;
					return (uint32_t)((rng * 2685821657736338717ULL) >> 32);
				};

				for (uint32_t ri = 0; (ri < num_rand) && (!case_failed()); ri++)
				{
					uint8_t blk[16];
					const uint32_t mode = ri & 7u;
					if (mode == 0u)
					{
						for (uint32_t i = 0; i < 16u; i++) blk[i] = (uint8_t)(next_u32() & 255u);
					}
					else if (mode == 1u)
					{
						// Cutout AA
						for (uint32_t i = 0; i < 16u; i++)
						{
							const uint32_t r = next_u32() & 7u;
							blk[i] = (r < 3u) ? 0u : ((r < 6u) ? 255u : (uint8_t)(next_u32() & 255u));
						}
					}
					else if (mode == 2u)
					{
						// Smooth interior ramp + noise
						const int b = (int)(next_u32() % 200u);
						const int step = (int)(next_u32() % 6u) + 1;
						for (uint32_t i = 0; i < 16u; i++)
						{
							int v = b + (int)(i * (uint32_t)step) / 2 + (int)(next_u32() % 11u) - 5;
							blk[i] = (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
						}
					}
					else if (mode == 3u)
					{
						// 2-value random
						const uint8_t v0 = (uint8_t)(next_u32() & 255u);
						const uint8_t v1 = (uint8_t)(next_u32() & 255u);
						const uint32_t mask = next_u32();
						for (uint32_t i = 0; i < 16u; i++) blk[i] = ((mask >> i) & 1u) ? v1 : v0;
					}
					else if (mode == 4u)
					{
						// Small span (range 0..12)
						const uint32_t lo = next_u32() % 244u;
						const uint32_t span = next_u32() % 13u;
						for (uint32_t i = 0; i < 16u; i++) blk[i] = (uint8_t)(lo + (next_u32() % (span + 1u)));
					}
					else if (mode == 5u)
					{
						// Skewed outlier cluster
						const uint32_t base = 20u + (next_u32() % 180u);
						const uint8_t outv = (next_u32() & 1u) ? 0u : 255u;
						for (uint32_t i = 0; i < 16u; i++)
							blk[i] = (i < 2u) ? outv : (uint8_t)(base + (next_u32() % 32u));
					}
					else
					{
						// Bimodal cluster
						const uint32_t c0 = next_u32() % 128u;
						const uint32_t c1 = 128u + (next_u32() % 120u);
						for (uint32_t i = 0; i < 16u; i++)
						{
							const uint32_t pick = next_u32();
							const uint32_t jit = next_u32() % 8u;
							blk[i] = (uint8_t)(((pick & 1u) ? c1 : c0) + jit);
						}
					}

					const uint32_t stride = (((ri >> 3) & 3u) == 0u) ? 4u : 1u;
					check_eac_block("prng", ri, blk, stride);
				}
			}

			// 7. Per-kernel dispatch hook verification (all 4 > 0 with SIMD on; all 4 == 0 with SIMD off / scalar).
			if (!case_failed())
			{
				for (uint32_t k = 0; k < (uint32_t)basist::cEACSimd_Count; k++)
				{
					vlog("  eac_exact kernel[%u] %s: off=%llu on=%llu\n", k, s_eac_kernel_names[k],
						(unsigned long long)eac_off_calls[k], (unsigned long long)eac_on_calls[k]);
					if (eac_off_calls[k] != 0)
						case_fail("simd/eac_exact: EAC SIMD kernel '%s' fired %llu times during SIMD OFF / scalar pass (expected 0)",
							s_eac_kernel_names[k], (unsigned long long)eac_off_calls[k]);
					if (simd_ok && (eac_on_calls[k] == 0))
						case_fail("simd/eac_exact: EAC SIMD kernel '%s' never fired during SIMD ON pass (expected > 0)",
							s_eac_kernel_names[k]);
				}
			}
#else
			case_skip("BASISD_SUPPORT_UASTC=0");
#endif
			case_end();
		}

		// simd/etc2f_exact: verify all 7 etc2f real-time ETC2 RGB encoder SIMD leaf kernels
		// (ComputeStats, ETC1BlockSSE, PlanarSSE, AnalyzeTH, FinishTH, SolidSearch, ExactMeanSearch)
		// across SSE 4.1, WASM SIMD128, and ARM64 NEON against scalar bit-exactness (0 bit diffs),
		// covering unhinted FAST & HQ, hinted UASTC->ETC2 (all modes + alias pHint==pBlock),
		// curated edge cases, unaligned offsets 0..15 with tight buffers + 0xA5 guards,
		// 8k+/32k+ PRNG blocks, E2E basisu_rt_encode_image(cTFETC2_RGB / cTFETC2_RGBA), and all 7 hooks.
		// Never skips on scalar builds (verifies scalar invariants and asserts all 7 hooks == 0).
		if (case_begin("simd/etc2f_exact"))
		{
#if BASISD_SUPPORT_XUASTC && (!defined(BASISD_SUPPORT_FULL_ETC2_ENCODER) || BASISD_SUPPORT_FULL_ETC2_ENCODER)
			const bool simd_ok = (deblock_internal_expected_backend() != (uint32_t)basist::cDeblockScalar) &&
				(mip_internal_simd_kind() != 0) && basist::basisu_transcoder_is_simd_available();
			simd_restore_guard simd_guard(false);
			if (simd_ok)
			{
				if (basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/etc2f_exact: SIMD still enabled after transcoder_internal_set_simd(false)");
				transcoder_internal_set_simd(true);
				if (!basist::basisu_transcoder_is_simd_enabled())
					case_fail("simd/etc2f_exact: SIMD not enabled after transcoder_internal_set_simd(true)");
			}

			static const char* const s_etc2f_kernel_names[basist::etc2f::cETC2FSimd_Count] = {
				"ComputeStats",
				"ETC1BlockSSE",
				"PlanarSSE",
				"AnalyzeTH",
				"FinishTH",
				"SolidSearch",
				"ExactMeanSearch"
			};
			uint64_t etc2f_off_calls[basist::etc2f::cETC2FSimd_Count] = {};
			uint64_t etc2f_on_calls[basist::etc2f::cETC2FSimd_Count] = {};
			auto add_etc2f_calls = [](uint64_t dst[basist::etc2f::cETC2FSimd_Count])
			{
				for (uint32_t k = 0; k < (uint32_t)basist::etc2f::cETC2FSimd_Count; k++)
					dst[k] += transcoder_internal_etc2f_simd_calls((basist::etc2f::etc2f_simd_kernel_id)k);
			};

			uint64_t mode_counts[4] = {};
			uint32_t x87_diff_blocks = 0, x87_max_ch = 0;
			double x87_max_diff_rmse = 0.0, x87_max_src_rmse_delta = 0.0;
			const char* x87_first_tag = "";

			auto is_solid_rgb_block = [](const basist::color_rgba px[16]) -> bool
			{
				for (uint32_t i = 1u; i < 16u; i++)
					if ((px[i].r != px[0].r) || (px[i].g != px[0].g) || (px[i].b != px[0].b))
						return false;
				return true;
			};

			auto check_etc2_x87_or_fail = [&](const char* tag, uint32_t idx, const basist::color_rgba px[16],
				bool high_quality, bool hinted, uint32_t m_sc, uint32_t m_si,
				const uint8_t blk_sc[8], const uint8_t blk_si[8], bool allow_x87) -> bool
			{
				if ((m_sc == m_si) && (memcmp(blk_sc, blk_si, 8) == 0))
					return true;
				// Same-mode Planar/T/H blocks are pure integer, so disallow x87 relaxation when both chose the same non-ETC1 mode.
				const bool same_non_etc1 = (m_sc == m_si) && (m_sc != basist::etc2f::cModeETC1);
				if (!is_x87_fp || !allow_x87 || same_non_etc1)
				{
					case_fail("simd/etc2f_exact %s[%u] (hq=%d hint=%d): SIMD output differs from scalar "
						"(mode sc=%u si=%u, sc=%02X%02X%02X%02X%02X%02X%02X%02X si=%02X%02X%02X%02X%02X%02X%02X%02X)",
						tag, idx, (int)high_quality, (int)hinted, m_sc, m_si,
						blk_sc[0], blk_sc[1], blk_sc[2], blk_sc[3], blk_sc[4], blk_sc[5], blk_sc[6], blk_sc[7],
						blk_si[0], blk_si[1], blk_si[2], blk_si[3], blk_si[4], blk_si[5], blk_si[6], blk_si[7]);
					return false;
				}
				basisu::color_rgba dec_sc_b[16], dec_si_b[16];
				if (!basisu::unpack_block(basisu::texture_format::cETC2_RGB, blk_sc, dec_sc_b, false) ||
					!basisu::unpack_block(basisu::texture_format::cETC2_RGB, blk_si, dec_si_b, false))
				{
					case_fail("simd/etc2f_exact %s[%u]: unpack_block(cETC2_RGB) failed on x87 diff", tag, idx);
					return false;
				}
				color_rgba src_opaque[16], dec_sc[16], dec_si[16];
				for (uint32_t i = 0; i < 16u; i++)
				{
					src_opaque[i].set(px[i].r, px[i].g, px[i].b, 255u);
					dec_sc[i].set(dec_sc_b[i].r, dec_sc_b[i].g, dec_sc_b[i].b, 255u);
					dec_si[i].set(dec_si_b[i].r, dec_si_b[i].g, dec_si_b[i].b, 255u);
				}
				double diff_rmse = 0.0, src_rmse_sc = 0.0, src_rmse_si = 0.0, src_rmse_delta = 0.0;
				uint32_t max_ch = 0;
				measure_4x4_rgba_diff(src_opaque, dec_sc, dec_si, diff_rmse, max_ch, src_rmse_sc, src_rmse_si, src_rmse_delta);
				if (!x87_block_close(diff_rmse, src_rmse_sc, src_rmse_si, src_rmse_delta))
				{
					case_fail("simd/etc2f_exact %s[%u]: x87 scalar vs SSE decoded pixels diverged "
						"(diff_rmse=%.2f max_ch=%u src_rmse sc=%.2f si=%.2f delta=%.2f)",
						tag, idx, diff_rmse, max_ch, src_rmse_sc, src_rmse_si, src_rmse_delta);
					return false;
				}
				if (x87_diff_blocks == 0u)
					x87_first_tag = tag;
				x87_diff_blocks++;
				if (diff_rmse > x87_max_diff_rmse) x87_max_diff_rmse = diff_rmse;
				if (max_ch > x87_max_ch) x87_max_ch = max_ch;
				if (src_rmse_delta > x87_max_src_rmse_delta) x87_max_src_rmse_delta = src_rmse_delta;
				return true;
			};

			auto check_one_etc2 = [&](const char* tag, uint32_t idx, const basist::color_rgba px[16],
				basist::pack_etc1_etc2_state& st_sc, basist::pack_etc1_etc2_state& st_si,
				bool high_quality, const uint8_t* pHint, bool alias_hint) -> bool
			{
				uint8_t blk_sc[8] = {}, blk_si[8] = {};
				if (alias_hint && pHint)
				{
					memcpy(blk_sc, pHint, 8);
					memcpy(blk_si, pHint, 8);
				}

				transcoder_internal_reset_etc2f_simd_calls();
				transcoder_internal_set_simd(false);
				const uint32_t m_sc = basist::etc2f::pack_etc2(blk_sc, px, st_sc, high_quality, (alias_hint && pHint) ? blk_sc : pHint);
				add_etc2f_calls(etc2f_off_calls);

				if (m_sc >= 4u)
				{
					case_fail("simd/etc2f_exact %s[%u]: scalar returned invalid mode %u", tag, idx, m_sc);
					return false;
				}
				mode_counts[m_sc]++;

				if (!simd_ok)
					return true;

				transcoder_internal_reset_etc2f_simd_calls();
				transcoder_internal_set_simd(true);
				const uint32_t m_si = basist::etc2f::pack_etc2(blk_si, px, st_si, high_quality, (alias_hint && pHint) ? blk_si : pHint);
				add_etc2f_calls(etc2f_on_calls);

				// Hinted and solid paths are 100% pure integer (strict 0-bit-diff even on x87); unhinted non-solid may call etc1f.
				const bool allow_x87 = (pHint == nullptr) && (!is_solid_rgb_block(px));
				if (!check_etc2_x87_or_fail(tag, idx, px, high_quality, (pHint != nullptr), m_sc, m_si, blk_sc, blk_si, allow_x87))
					return false;
				if ((st_sc.m_prev_solid_etc1_etc2_rgb != st_si.m_prev_solid_etc1_etc2_rgb) ||
					(st_sc.m_prev_solid_etc1_etc2_block != st_si.m_prev_solid_etc1_etc2_block))
				{
					case_fail("simd/etc2f_exact %s[%u]: ETC2 solid memo mismatch (sc=%08X/%016llX si=%08X/%016llX)",
						tag, idx,
						st_sc.m_prev_solid_etc1_etc2_rgb, (unsigned long long)st_sc.m_prev_solid_etc1_etc2_block,
						st_si.m_prev_solid_etc1_etc2_rgb, (unsigned long long)st_si.m_prev_solid_etc1_etc2_block);
					return false;
				}
				if (!is_x87_fp &&
					((st_sc.m_prev_solid_etc1_rgb != st_si.m_prev_solid_etc1_rgb) ||
					 (st_sc.m_prev_solid_etc1_block != st_si.m_prev_solid_etc1_block)))
				{
					case_fail("simd/etc2f_exact %s[%u]: ETC1 solid memo mismatch (sc=%08X/%016llX si=%08X/%016llX)",
						tag, idx,
						st_sc.m_prev_solid_etc1_rgb, (unsigned long long)st_sc.m_prev_solid_etc1_block,
						st_si.m_prev_solid_etc1_rgb, (unsigned long long)st_si.m_prev_solid_etc1_block);
					return false;
				}
				return true;
			};

			// Build a valid plain ETC1 hint block (either via etc1f or deliberate weak/individual/diff ETC1 block).
			auto make_plain_etc1_hint = [&](const basist::color_rgba px[16], uint32_t variant, uint8_t out_hint[8])
			{
				if ((variant & 3u) == 0u)
				{
					basist::pack_etc1_etc2_state tmp;
					transcoder_internal_set_simd(false);
					basist::etc1f::pack_etc1(out_hint, px, tmp);
				}
				else if ((variant & 3u) == 1u)
				{
					// Individual 444 mode, flip=variant&4, deliberate mid-range colors so planar/T/H can beat it
					out_hint[0] = (uint8_t)(((variant * 3u) & 0xF0u) | ((variant * 5u + 7u) & 0x0Fu));
					out_hint[1] = (uint8_t)(((variant * 7u) & 0xF0u) | ((variant * 11u + 3u) & 0x0Fu));
					out_hint[2] = (uint8_t)(((variant * 13u) & 0xF0u) | ((variant * 17u + 1u) & 0x0Fu));
					const uint32_t t0 = (variant >> 2) & 7u, t1 = (variant >> 5) & 7u, flip = (variant >> 8) & 1u;
					out_hint[3] = (uint8_t)((t0 << 5) | (t1 << 2) | flip); // diff=0 -> always plain ETC1
					out_hint[4] = (uint8_t)(variant * 37u);
					out_hint[5] = (uint8_t)(variant * 53u + 11u);
					out_hint[6] = (uint8_t)(variant * 71u + 23u);
					out_hint[7] = (uint8_t)(variant * 97u + 41u);
				}
				else
				{
					// Differential 555 mode with safe non-overflowing delta3 in [-4, 3] (base5 clamped to [4, 27])
					const uint32_t r5 = 4u + ((variant * 3u) % 24u);
					const uint32_t g5 = 4u + ((variant * 7u) % 24u);
					const uint32_t b5 = 4u + ((variant * 11u) % 24u);
					const uint32_t dr = (variant >> 2) & 7u, dg = (variant >> 5) & 7u, db = (variant >> 8) & 7u;
					out_hint[0] = (uint8_t)((r5 << 3) | dr);
					out_hint[1] = (uint8_t)((g5 << 3) | dg);
					out_hint[2] = (uint8_t)((b5 << 3) | db);
					const uint32_t t0 = (variant >> 3) & 7u, t1 = (variant >> 6) & 7u, flip = (variant >> 9) & 1u;
					out_hint[3] = (uint8_t)((t0 << 5) | (t1 << 2) | 2u | flip); // diff=1, safe non-overflowing
					out_hint[4] = (uint8_t)(variant * 29u + 3u);
					out_hint[5] = (uint8_t)(variant * 43u + 7u);
					out_hint[6] = (uint8_t)(variant * 61u + 13u);
					out_hint[7] = (uint8_t)(variant * 83u + 19u);
				}
			};

			// 1. Curated edge cases covering all modes, solid/near-solid, planar, T, H, clamps, tie-breaks, memo hits
			struct block16 { basist::color_rgba p[16]; };
			std::vector<block16> curated;
			auto push_solid = [&](uint8_t r, uint8_t g, uint8_t b, bool vary_alpha)
			{
				block16 blk;
				for (uint32_t i = 0; i < 16; i++)
					blk.p[i].set_noclamp_rgba(r, g, b, vary_alpha ? (uint8_t)(i * 17u) : 255u);
				curated.push_back(blk);
			};

			// Solid blocks: black, white, grays, exact planar, non-exact solid (twice in a row to test memo hit!), T-table winners
			push_solid(0, 0, 0, false);
			push_solid(255, 255, 255, true);
			push_solid(128, 128, 128, false);
			push_solid(1, 1, 1, true);
			push_solid(0, 0, 255, false);
			push_solid(13, 27, 41, false);
			push_solid(13, 27, 41, true); // memo hit with different alpha
			push_solid(17, 34, 51, false);
			push_solid(5, 19, 103, false);
			push_solid(250, 14, 199, false);
			push_solid(123, 201, 77, true);
			push_solid(62, 131, 194, false);
			push_solid(3, 253, 127, false);
			for (uint32_t c = 0; c < 32; c++)
				push_solid((uint8_t)(c * 8 + 1), (uint8_t)(c * 7 + 3), (uint8_t)(255 - c * 6), (c & 1) != 0);

			// Near-solid blocks (SSE <= 512, non-gray -> triggers ExactMeanSearch in HQ)
			for (uint32_t k = 0; k < 24; k++)
			{
				block16 blk;
				const int br = (int)((k * 37 + 13) % 240) + 7;
				const int bg = (int)((k * 61 + 29) % 240) + 7;
				const int bb = (int)((k * 97 + 53) % 240) + 7;
				for (uint32_t i = 0; i < 16; i++)
				{
					const int d = (i == 0) ? 2 : ((i == 15) ? -1 : ((i & 3) == 1 ? 1 : 0));
					blk.p[i].set_noclamp_rgba(
						(uint8_t)basisu::clamp(br + d, 0, 255),
						(uint8_t)basisu::clamp(bg + ((i & 1) ? -d : d), 0, 255),
						(uint8_t)basisu::clamp(bb - d, 0, 255),
						(uint8_t)(i * 15u));
				}
				curated.push_back(blk);
			}

			// Planar smooth gradients (horizontal, vertical, diagonal, super-flat 1-level ramp, steep clamped corners)
			{
				block16 g_h, g_v, g_d, g_flat, g_clamp;
				for (uint32_t y = 0; y < 4; y++)
				{
					for (uint32_t x = 0; x < 4; x++)
					{
						const uint32_t i = y * 4 + x;
						g_h.p[i].set_noclamp_rgba((uint8_t)(20 + x * 40), (uint8_t)(100 + x * 25), (uint8_t)(220 - x * 30), 255);
						g_v.p[i].set_noclamp_rgba((uint8_t)(200 - y * 35), (uint8_t)(40 + y * 50), (uint8_t)(60 + y * 20), 255);
						g_d.p[i].set_noclamp_rgba((uint8_t)(10 + x * 30 + y * 30), (uint8_t)(240 - x * 25 - y * 20), (uint8_t)(50 + x * 20 + y * 15), (uint8_t)(i * 16));
						g_flat.p[i].set_noclamp_rgba((uint8_t)(100 + (x >= 2 ? 1 : 0)), (uint8_t)(150 + (y >= 2 ? 1 : 0)), (uint8_t)(200), 255);
						g_clamp.p[i].set_noclamp_rgba((uint8_t)basisu::clamp((int)x * 85, 0, 255), (uint8_t)basisu::clamp(255 - (int)y * 90, 0, 255), (uint8_t)basisu::clamp((int)(x + y) * 50, 0, 255), 255);
					}
				}
				curated.push_back(g_h);
				curated.push_back(g_v);
				curated.push_back(g_d);
				curated.push_back(g_flat);
				curated.push_back(g_clamp);
			}

			// T-mode and H-mode crisp 2-color / 4-color patterns, max-contrast outliers, saturated palettes, equal-base H retry, tie-breaks
			{
				// Checkerboard max-contrast (0,0,0) vs (255,255,255) -> saturated T/H
				block16 b_chk, b_t3, b_h4, b_heq, b_tie, b_out;
				for (uint32_t y = 0; y < 4; y++)
				{
					for (uint32_t x = 0; x < 4; x++)
					{
						const uint32_t i = y * 4 + x;
						const bool par = ((x ^ y) & 1u) != 0;
						b_chk.p[i].set_noclamp_rgba(par ? 255 : 0, par ? 255 : 0, par ? 255 : 0, 255);
						// T-mode ideal: cluster 0 = tight red (220,20,20), cluster 1 = blue + offsets (30,50,210) +- 32
						if (i < 5)
							b_t3.p[i].set_noclamp_rgba(221, 17, 17, 255);
						else if (i < 9)
							b_t3.p[i].set_noclamp_rgba(68, 85, 238, 255);
						else if (i < 13)
							b_t3.p[i].set_noclamp_rgba(34, 51, 204, 255);
						else
							b_t3.p[i].set_noclamp_rgba(2, 19, 172, 255);
						// H-mode ideal: 2 clusters each split by +-23
						const uint32_t q = i & 3u;
						if (q == 0) b_h4.p[i].set_noclamp_rgba(227, 74, 40, 255);
						else if (q == 1) b_h4.p[i].set_noclamp_rgba(181, 28, 0, 255);
						else if (q == 2) b_h4.p[i].set_noclamp_rgba(57, 210, 227, 255);
						else b_h4.p[i].set_noclamp_rgba(11, 164, 181, 255);
						// Equal-base H trigger: symmetric around (136,136,136) with strong spread
						b_heq.p[i].set_noclamp_rgba(
							(uint8_t)((i < 8) ? 136 - 41 : 136 + 41),
							(uint8_t)((i < 8) ? 136 - 41 : 136 + 41),
							(uint8_t)((i < 8) ? 136 - 41 : 136 + 41), 255);
						// Tie-break midpoint block
						b_tie.p[i].set_noclamp_rgba(
							(uint8_t)((i & 1) ? 170 : 85),
							(uint8_t)((i & 2) ? 170 : 85),
							(uint8_t)(128), 255);
						// Single extreme outlier
						b_out.p[i].set_noclamp_rgba(i == 7 ? 255 : 12, i == 7 ? 0 : 140, i == 7 ? 255 : 15, 255);
					}
				}
				curated.push_back(b_chk);
				curated.push_back(b_t3);
				curated.push_back(b_h4);
				curated.push_back(b_heq);
				curated.push_back(b_tie);
				curated.push_back(b_out);
			}

			basist::pack_etc1_etc2_state st_sc, st_si;
			for (uint32_t i = 0; (i < (uint32_t)curated.size()) && (!case_failed()); i++)
			{
				uint8_t hint[8];
				make_plain_etc1_hint(curated[i].p, i, hint);
				if (!check_one_etc2("curated_fast", i, curated[i].p, st_sc, st_si, false, nullptr, false)) break;
				if (!check_one_etc2("curated_hq", i, curated[i].p, st_sc, st_si, true, nullptr, false)) break;
				if (!check_one_etc2("curated_hint_fast", i, curated[i].p, st_sc, st_si, false, hint, (i & 1u) != 0)) break;
				if (!check_one_etc2("curated_hint_hq", i, curated[i].p, st_sc, st_si, true, hint, (i & 2u) != 0)) break;
			}

			// 2. Unaligned pPixels, pHint & pDst offsets 0..15 with tight exact-sized buffers + 0xA5 guard bytes
			// Exercise diverse non-solid (planar, T, H, near-solid, outlier) AND solid blocks across every alignment offset.
			if (!case_failed())
			{
				// curated layout: [0..44] solid (45), [45..68] near-solid (24), [69..73] planar (5), [74..79] T/H/outlier (6)
				const size_t n_cur = curated.size();
				const uint32_t unaligned_indices[16] = {
					75u, 76u, 69u, 70u, 71u, 72u, 73u, 74u,
					77u, 78u, 79u, 45u, 46u, 50u, 5u,  2u
				};
				const size_t kGuard = 32;
				for (uint32_t off = 0; (off < 16u) && (!case_failed()); off++)
				{
					const block16& src = curated[unaligned_indices[off] % n_cur];
					// Tight heap buffer for pixels at exact byte offset `off` (no excess beyond 64 bytes after offset)
					std::vector<uint8_t> px_buf(off + 64u, 0xA5);
					memcpy(px_buf.data() + off, src.p, 64u);
					const basist::color_rgba* pUnalignedPx = reinterpret_cast<const basist::color_rgba*>(px_buf.data() + off);

					std::vector<uint8_t> dst_sc(kGuard + off + 8u + kGuard, 0xA5);
					std::vector<uint8_t> dst_si(kGuard + off + 8u + kGuard, 0xA5);
					uint8_t* pDstSc = dst_sc.data() + kGuard + off;
					uint8_t* pDstSi = dst_si.data() + kGuard + off;

					uint8_t hint[8];
					make_plain_etc1_hint(src.p, off + 3u, hint);
					std::vector<uint8_t> hint_buf(off + 8u, 0xA5);
					memcpy(hint_buf.data() + off, hint, 8u);
					const uint8_t* pHint = (off & 1u) ? (hint_buf.data() + off) : nullptr;
					const bool hq = (off & 2u) != 0;

					basist::pack_etc1_etc2_state u_sc, u_si;
					transcoder_internal_reset_etc2f_simd_calls();
					transcoder_internal_set_simd(false);
					const uint32_t m_sc = basist::etc2f::pack_etc2(pDstSc, pUnalignedPx, u_sc, hq, pHint);
					add_etc2f_calls(etc2f_off_calls);

					if (simd_ok)
					{
						transcoder_internal_reset_etc2f_simd_calls();
						transcoder_internal_set_simd(true);
						const uint32_t m_si = basist::etc2f::pack_etc2(pDstSi, pUnalignedPx, u_si, hq, pHint);
						add_etc2f_calls(etc2f_on_calls);

						const bool allow_x87 = (pHint == nullptr) && (!is_solid_rgb_block(src.p));
						if (!check_etc2_x87_or_fail("unaligned", off, src.p, hq, (pHint != nullptr), m_sc, m_si, pDstSc, pDstSi, allow_x87))
							break;
					}

					// Check 0xA5 guard bytes before and after pDstSc / pDstSi
					for (size_t gi = 0; gi < kGuard + off; gi++)
					{
						if ((dst_sc[gi] != 0xA5) || (simd_ok && (dst_si[gi] != 0xA5)))
						{
							case_fail("simd/etc2f_exact unaligned[off=%u]: leading guard byte corrupted at %u", off, (uint32_t)gi);
							break;
						}
					}
					for (size_t gi = kGuard + off + 8u; gi < dst_sc.size(); gi++)
					{
						if ((dst_sc[gi] != 0xA5) || (simd_ok && (dst_si[gi] != 0xA5)))
						{
							case_fail("simd/etc2f_exact unaligned[off=%u]: trailing guard byte corrupted at %u", off, (uint32_t)gi);
							break;
						}
					}
				}
			}

			// 3. 8,192+ PRNG mixed blocks (32,768 in --full) across FAST/HQ/hinted
			if (!case_failed())
			{
				const uint32_t num_rand = g_opts.full() ? 32768u : 8192u;
				std::mt19937 rng(g_opts.m_seed ^ 0xE7C2F51Du);
				basist::pack_etc1_etc2_state r_sc, r_si;

				for (uint32_t bi = 0; (bi < num_rand) && (!case_failed()); bi++)
				{
					basist::color_rgba px[16];
					const uint32_t pat = bi & 7u;
					if (pat == 0u)
					{
						// Solid non-gray (periodic repeats test memo too)
						const uint32_t v = (bi & 8u) ? (bi - 8u) : rng();
						const uint8_t r = (uint8_t)(v & 255u), g = (uint8_t)((v >> 8) & 255u), b = (uint8_t)((v >> 16) & 255u);
						for (uint32_t i = 0; i < 16; i++)
							px[i].set_noclamp_rgba(r, g, b, (uint8_t)(rng() & 255u));
					}
					else if (pat == 1u)
					{
						// Near-solid (small noise around base -> exercises ExactMeanSearch)
						const int br = (int)(rng() % 256u), bg = (int)(rng() % 256u), bb = (int)(rng() % 256u);
						for (uint32_t i = 0; i < 16; i++)
						{
							px[i].set_noclamp_rgba(
								(uint8_t)basisu::clamp(br + (int)(rng() % 5u) - 2, 0, 255),
								(uint8_t)basisu::clamp(bg + (int)(rng() % 5u) - 2, 0, 255),
								(uint8_t)basisu::clamp(bb + (int)(rng() % 5u) - 2, 0, 255),
								(uint8_t)(rng() & 255u));
						}
					}
					else if (pat == 2u)
					{
						// Smooth planar gradient + mild jitter
						const int r0 = (int)(rng() % 200u), g0 = (int)(rng() % 200u), b0 = (int)(rng() % 200u);
						const int dxr = (int)(rng() % 33u) - 16, dyr = (int)(rng() % 33u) - 16;
						const int dxg = (int)(rng() % 33u) - 16, dyg = (int)(rng() % 33u) - 16;
						const int dxb = (int)(rng() % 33u) - 16, dyb = (int)(rng() % 33u) - 16;
						for (uint32_t y = 0; y < 4; y++)
						{
							for (uint32_t x = 0; x < 4; x++)
							{
								px[y * 4 + x].set_noclamp_rgba(
									(uint8_t)basisu::clamp(r0 + (int)x * dxr + (int)y * dyr + (int)(rng() % 3u) - 1, 0, 255),
									(uint8_t)basisu::clamp(g0 + (int)x * dxg + (int)y * dyg + (int)(rng() % 3u) - 1, 0, 255),
									(uint8_t)basisu::clamp(b0 + (int)x * dxb + (int)y * dyb + (int)(rng() % 3u) - 1, 0, 255),
									255u);
							}
						}
					}
					else if ((pat == 3u) || (pat == 4u))
					{
						// 2-cluster / 4-color T & H friendly high-contrast blocks
						const int c0[3] = { (int)(rng() % 256u), (int)(rng() % 256u), (int)(rng() % 256u) };
						const int c1[3] = { (int)(rng() % 256u), (int)(rng() % 256u), (int)(rng() % 256u) };
						static const int s_d[4] = { 6, 16, 32, 64 };
						const int d = s_d[rng() & 3u];
						for (uint32_t i = 0; i < 16; i++)
						{
							const uint32_t q = rng() & 3u;
							const int* base = (q < 2u) ? c0 : c1;
							const int off_d = (pat == 3u && q < 2u) ? 0 : ((q & 1u) ? d : -d);
							px[i].set_noclamp_rgba(
								(uint8_t)basisu::clamp(base[0] + off_d + (int)(rng() % 5u) - 2, 0, 255),
								(uint8_t)basisu::clamp(base[1] + off_d + (int)(rng() % 5u) - 2, 0, 255),
								(uint8_t)basisu::clamp(base[2] + off_d + (int)(rng() % 5u) - 2, 0, 255),
								(uint8_t)(rng() & 255u));
						}
					}
					else if (pat == 5u)
					{
						// Grayscale + occasional slight chroma
						const int g0 = (int)(rng() % 256u), g1 = (int)(rng() % 256u);
						for (uint32_t i = 0; i < 16; i++)
						{
							const int v = (rng() & 1u) ? g0 : g1;
							px[i].set_noclamp_rgba((uint8_t)v, (uint8_t)basisu::clamp(v + (int)(rng() % 3u) - 1, 0, 255), (uint8_t)v, 255u);
						}
					}
					else
					{
						// Full uniform random RGB noise
						for (uint32_t i = 0; i < 16; i++)
						{
							const uint32_t v = rng();
							px[i].set_noclamp_rgba((uint8_t)(v & 255u), (uint8_t)((v >> 8) & 255u), (uint8_t)((v >> 16) & 255u), (uint8_t)((v >> 24) & 255u));
						}
					}

					const bool hq = ((bi >> 3) & 1u) != 0;
					const bool use_hint = ((bi >> 4) & 1u) != 0;
					uint8_t hint[8];
					if (use_hint)
						make_plain_etc1_hint(px, bi, hint);
					if (!check_one_etc2("prng", bi, px, r_sc, r_si, hq, use_hint ? hint : nullptr, (bi & 32u) != 0))
						break;
				}
			}

			// 4. E2E basisu_rt_encode_image parity for cTFETC2_RGB and cTFETC2_RGBA (FAST & HQ)
			if (!case_failed())
			{
				const uint32_t W = 61u, H = 37u;
				const uint32_t bw = (W + 3u) >> 2, bh = (H + 3u) >> 2;
				const uint32_t pitch_blk = bw + 2u;
				const uint32_t num_blk_buf = pitch_blk * bh;
				const size_t kTrailGuard = 32u;

				std::vector<uint8_t> img_rgba((size_t)W * H * 4u);
				std::mt19937 irng(g_opts.m_seed ^ 0xE7C2E2Eu);
				for (uint32_t y = 0; y < H; y++)
				{
					for (uint32_t x = 0; x < W; x++)
					{
						uint8_t* p = &img_rgba[((size_t)y * W + x) * 4u];
						const uint32_t bx = x >> 2, by = y >> 2, cell = (bx + by * 3u) & 3u;
						if (cell == 0u) { p[0] = (uint8_t)(bx * 17u); p[1] = (uint8_t)(by * 29u + 5u); p[2] = (uint8_t)(bx * 11u + 3u); p[3] = 255u; }
						else if (cell == 1u) { p[0] = (uint8_t)((x * 4u) & 255u); p[1] = (uint8_t)((y * 6u) & 255u); p[2] = (uint8_t)(((x + y) * 3u) & 255u); p[3] = (uint8_t)((x * 7u) & 255u); }
						else if (cell == 2u) { const bool s = ((x ^ y) & 1u) != 0; p[0] = s ? 235u : 20u; p[1] = s ? 40u : 210u; p[2] = s ? 15u : 240u; p[3] = s ? 200u : 50u; }
						else { const uint32_t v = irng(); p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
					}
				}

				static const struct { transcoder_texture_format fmt; bool hq; const char* tag; } s_e2e[] = {
					{ transcoder_texture_format::cTFETC2_RGB,  false, "e2e_etc2_rgb_fast" },
					{ transcoder_texture_format::cTFETC2_RGB,  true,  "e2e_etc2_rgb_hq" },
					{ transcoder_texture_format::cTFETC2_RGBA, false, "e2e_etc2_rgba_fast" },
					{ transcoder_texture_format::cTFETC2_RGBA, true,  "e2e_etc2_rgba_hq" }
				};
				for (uint32_t ei = 0; (ei < BASISU_ARRAY_SIZE(s_e2e)) && (!case_failed()); ei++)
				{
					const auto& cfg = s_e2e[ei];
					if (!basist::basisu_rt_encode_is_format_supported(cfg.fmt))
						continue;
					const uint32_t bpb = basist::basis_get_bytes_per_block_or_pixel(cfg.fmt);
					std::vector<uint8_t> out_sc((size_t)num_blk_buf * bpb + kTrailGuard, 0xA5);
					std::vector<uint8_t> out_si((size_t)num_blk_buf * bpb + kTrailGuard, 0xA5);
					basist::rt_encode_params ep;
					ep.m_full_etc2 = true;
					ep.m_etc2_high_quality = cfg.hq;

					transcoder_internal_reset_etc2f_simd_calls();
					transcoder_internal_set_simd(false);
					if (!basist::basisu_rt_encode_image(img_rgba.data(), W, H, 4u, 0u, out_sc.data(), num_blk_buf, cfg.fmt, ep, pitch_blk))
					{
						case_fail("simd/etc2f_exact %s: scalar basisu_rt_encode_image failed", cfg.tag);
						break;
					}
					add_etc2f_calls(etc2f_off_calls);

					if (simd_ok)
					{
						transcoder_internal_reset_etc2f_simd_calls();
						transcoder_internal_set_simd(true);
						if (!basist::basisu_rt_encode_image(img_rgba.data(), W, H, 4u, 0u, out_si.data(), num_blk_buf, cfg.fmt, ep, pitch_blk))
						{
							case_fail("simd/etc2f_exact %s: SIMD basisu_rt_encode_image failed", cfg.tag);
							break;
						}
						add_etc2f_calls(etc2f_on_calls);

						if (memcmp(out_sc.data(), out_si.data(), out_sc.size()) != 0)
						{
							if (!is_x87_fp)
							{
								case_fail("simd/etc2f_exact %s: E2E SIMD output differs from scalar", cfg.tag);
								break;
							}
							const basisu::texture_format ufmt = (cfg.fmt == transcoder_texture_format::cTFETC2_RGBA)
								? basisu::texture_format::cETC2_RGBA : basisu::texture_format::cETC2_RGB;
							uint32_t diff_real_blocks = 0u;
							for (uint32_t by = 0; (by < bh) && (!case_failed()); by++)
							{
								for (uint32_t bx = 0; bx < bw; bx++)
								{
									const size_t ofs = ((size_t)by * pitch_blk + bx) * bpb;
									const uint8_t* pSc = out_sc.data() + ofs;
									const uint8_t* pSi = out_si.data() + ofs;
									if (memcmp(pSc, pSi, bpb) == 0)
										continue;
									diff_real_blocks++;
									if ((cfg.fmt == transcoder_texture_format::cTFETC2_RGBA) && (memcmp(pSc, pSi, 8) != 0))
									{
										case_fail("simd/etc2f_exact %s (%u,%u): ETC2_RGBA EAC alpha (bytes 0..7) must be byte-exact even on x87", cfg.tag, bx, by);
										break;
									}
									basisu::color_rgba dec_sc_b[16], dec_si_b[16];
									if (!basisu::unpack_block(ufmt, pSc, dec_sc_b, false) ||
										!basisu::unpack_block(ufmt, pSi, dec_si_b, false))
									{
										case_fail("simd/etc2f_exact %s: unpack_block failed on x87 diff at (%u,%u)", cfg.tag, bx, by);
										break;
									}
									color_rgba src_blk[16], dec_sc[16], dec_si[16];
									for (uint32_t py = 0; py < 4u; py++)
									{
										const uint32_t sy = basisu::minimum(by * 4u + py, H - 1u);
										for (uint32_t px_i = 0; px_i < 4u; px_i++)
										{
											const uint32_t sx = basisu::minimum(bx * 4u + px_i, W - 1u);
											const uint32_t k = py * 4u + px_i;
											const uint8_t* sp = img_rgba.data() + ((size_t)sy * W + sx) * 4u;
											const uint8_t a = (cfg.fmt == transcoder_texture_format::cTFETC2_RGBA) ? sp[3] : 255u;
											src_blk[k].set(sp[0], sp[1], sp[2], a);
											dec_sc[k].set(dec_sc_b[k].r, dec_sc_b[k].g, dec_sc_b[k].b, (cfg.fmt == transcoder_texture_format::cTFETC2_RGBA) ? dec_sc_b[k].a : 255u);
											dec_si[k].set(dec_si_b[k].r, dec_si_b[k].g, dec_si_b[k].b, (cfg.fmt == transcoder_texture_format::cTFETC2_RGBA) ? dec_si_b[k].a : 255u);
										}
									}
									bool is_solid_rgb = true;
									for (uint32_t k = 1u; k < 16u; k++)
										if ((src_blk[k].r != src_blk[0].r) || (src_blk[k].g != src_blk[0].g) || (src_blk[k].b != src_blk[0].b))
										{ is_solid_rgb = false; break; }
									if (is_solid_rgb && ((cfg.fmt != transcoder_texture_format::cTFETC2_RGBA) || (memcmp(pSc + 8, pSi + 8, 8) != 0)))
									{
										case_fail("simd/etc2f_exact %s (%u,%u): solid RGB block must be byte-exact even on x87", cfg.tag, bx, by);
										break;
									}
									double diff_rmse = 0.0, src_rmse_sc = 0.0, src_rmse_si = 0.0, src_rmse_delta = 0.0;
									uint32_t max_ch = 0;
									measure_4x4_rgba_diff(src_blk, dec_sc, dec_si, diff_rmse, max_ch, src_rmse_sc, src_rmse_si, src_rmse_delta);
									if (!x87_block_close(diff_rmse, src_rmse_sc, src_rmse_si, src_rmse_delta))
									{
										case_fail("simd/etc2f_exact %s (%u,%u): x87 scalar vs SSE decoded pixels diverged "
											"(diff_rmse=%.2f max_ch=%u src_rmse sc=%.2f si=%.2f delta=%.2f)",
											cfg.tag, bx, by, diff_rmse, max_ch, src_rmse_sc, src_rmse_si, src_rmse_delta);
										break;
									}
									if (x87_diff_blocks == 0u) x87_first_tag = cfg.tag;
									x87_diff_blocks++;
									if (diff_rmse > x87_max_diff_rmse) x87_max_diff_rmse = diff_rmse;
									if (max_ch > x87_max_ch) x87_max_ch = max_ch;
									if (src_rmse_delta > x87_max_src_rmse_delta) x87_max_src_rmse_delta = src_rmse_delta;
								}
							}
							if (!case_failed() && (diff_real_blocks == 0u))
								case_fail("simd/etc2f_exact %s: whole-buffer memcmp differed on x87 with 0 differing real blocks", cfg.tag);
						}
					}
					for (uint32_t by = 0; (by < bh) && (!case_failed()); by++)
					{
						const size_t pad_beg = ((size_t)by * pitch_blk + bw) * bpb;
						const size_t pad_end = ((size_t)(by + 1u) * pitch_blk) * bpb;
						for (size_t gi = pad_beg; gi < pad_end; gi++)
						{
							if ((out_sc[gi] != 0xA5) || (simd_ok && (out_si[gi] != 0xA5)))
							{
								case_fail("simd/etc2f_exact %s: inter-row padding byte corrupted at row %u byte %u", cfg.tag, by, (uint32_t)gi);
								break;
							}
						}
					}
					for (size_t gi = (size_t)num_blk_buf * bpb; (gi < out_sc.size()) && (!case_failed()); gi++)
					{
						if ((out_sc[gi] != 0xA5) || (simd_ok && (out_si[gi] != 0xA5)))
						{
							case_fail("simd/etc2f_exact %s: trailing guard byte corrupted at %u", cfg.tag, (uint32_t)gi);
							break;
						}
					}
				}
			}

			// 5. Verify all 4 ETC2 modes were exercised and all 7 per-kernel dispatch hooks behaved properly
			if (!case_failed())
			{
				for (uint32_t m = 0; m < 4u; m++)
				{
					if (mode_counts[m] == 0)
						case_fail("simd/etc2f_exact: ETC2 mode %u was never exercised in test corpus", m);
				}
				for (uint32_t k = 0; k < (uint32_t)basist::etc2f::cETC2FSimd_Count; k++)
				{
					vlog("  etc2f_exact kernel[%u] %s: off=%llu on=%llu\n", k, s_etc2f_kernel_names[k],
						(unsigned long long)etc2f_off_calls[k], (unsigned long long)etc2f_on_calls[k]);
					if (etc2f_off_calls[k] != 0)
						case_fail("simd/etc2f_exact: etc2f SIMD kernel '%s' fired %llu times during SIMD OFF / scalar pass (expected 0)",
							s_etc2f_kernel_names[k], (unsigned long long)etc2f_off_calls[k]);
					if (simd_ok && (etc2f_on_calls[k] == 0))
						case_fail("simd/etc2f_exact: etc2f SIMD kernel '%s' never fired during SIMD ON pass (expected > 0)",
							s_etc2f_kernel_names[k]);
				}
				if (!case_failed() && simd_ok && is_x87_fp && (x87_diff_blocks > 0u))
				{
					case_expected_diff("%u etc2f block(s) differed between x87 scalar and float32 SSE via etc1f (first: %s; max diff_rmse=%.2f max_ch=%u max src_rmse_delta=%.2f)",
						x87_diff_blocks, x87_first_tag, x87_max_diff_rmse, x87_max_ch, x87_max_src_rmse_delta);
				}
			}
#else
			case_skip("BASISD_SUPPORT_XUASTC=0 or BASISD_SUPPORT_FULL_ETC2_ENCODER=0");
#endif
			case_end();
		}

		// simd/resampler_fast_exact: verifies pure-2D Fast RGBA Resampler (encoder/basisu_resampler_fast.cpp)
		// across SSE 4.1, ARM64 NEON, WASM SIMD128, and scalar fallback against the intact classic scalar Resampler
		// oracle (use_fast_resampler = false) with 0 pixel diffs and 0 ULP diffs (tight bounded tol on AT_FP_X87)
		// across LDR (sRGB & linear), HDR float32 (including IEEE-754 edge values: negative, -0.0f, subnormals,
		// large HDR spikes), 3-comp alpha preservation, all 9 (down/same/up) x (down/same/up) resize classes,
		// Rolling_Row_Cache non-direct 32/64-slot modes & overflow_buf modulo collisions (src_h=65, 97, 129),
		// multi-tile X_TILE=256 (dst_w=67, 131) & multi-chunk FAST_Y_CHUNK=16 (is_first==false in unrolled SIMD),
		// pitched image & imagef directly through image_resample() with poisoned padding, narrow-kernel retry +
		// *pUsed_filter_scale == 1.0f parity (incl. anisotropic filter_scale_y), in-place aliasing, direct padded
		// BOUNDARY_REFLECT with 0xA5 guard bytes for both fast_resample_rgba_f32() and fast_resample_rgba8() (incl.
		// unused nullptr LUT contracts), pre-a4701378 exact golden hashes, non-zero first_comp scalar fallback,
		// and symmetric dispatch counters.
		if (case_begin("simd/resampler_fast_exact"))
		{
			struct fast_resampler_simd_guard
			{
				bool m_prev;
				explicit fast_resampler_simd_guard() : m_prev(basisu::fast_resampler_get_simd_toggle()) {}
				~fast_resampler_simd_guard() { basisu::fast_resampler_set_simd_enabled(m_prev); }
			} fr_guard;

			const bool compiled_simd = basisu::fast_resampler_has_compiled_simd();
			const bool active_simd = compiled_simd && basisu::fast_resampler_get_simd_enabled();

			uint32_t rng = 0x52E5A91Du;
			auto next_u32 = [&rng]() -> uint32_t { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; };

			auto ldr_match = [is_x87_fp](const basisu::color_rgba& a, const basisu::color_rgba& b) -> bool {
				if (!is_x87_fp) return (a == b);
				return (std::abs((int)a.r - (int)b.r) <= 1) && (std::abs((int)a.g - (int)b.g) <= 1) &&
					(std::abs((int)a.b - (int)b.b) <= 1) && (std::abs((int)a.a - (int)b.a) <= 1);
			};

			auto f32_match = [is_x87_fp](float a, float b) -> bool {
				if (!is_x87_fp) return (memcmp(&a, &b, sizeof(float)) == 0);
				if (std::isnan(a) || std::isnan(b)) return (std::isnan(a) && std::isnan(b));
				const float mag = std::max(std::fabs(a), std::fabs(b));
				return std::fabs(a - b) <= (1e-4f + 1e-4f * mag);
			};

			auto hdr_match = [&](const basisu::vec4F& a, const basisu::vec4F& b) -> bool {
				if (!is_x87_fp) return (memcmp(&a, &b, sizeof(basisu::vec4F)) == 0);
				return f32_match(a[0], b[0]) && f32_match(a[1], b[1]) && f32_match(a[2], b[2]) && f32_match(a[3], b[3]);
			};

			auto make_ldr = [&](uint32_t w, uint32_t h, uint32_t pitch = UINT32_MAX) -> basisu::image {
				basisu::image img(w, h, pitch);
				if (img.get_pitch() > w)
				{
					// Poison pitch padding so any accidental out-of-width read corrupts output
					for (uint32_t y = 0; y < h; y++)
						for (uint32_t x = w; x < img.get_pitch(); x++)
							img.get_ptr()[(size_t)y * img.get_pitch() + x].set(0xFE, 0x01, 0xFD, 0x02);
				}
				for (uint32_t y = 0; y < h; y++)
					for (uint32_t x = 0; x < w; x++)
					{
						const uint32_t r = next_u32();
						img(x, y).set((uint8_t)(r & 255u), (uint8_t)((r >> 8) & 255u), (uint8_t)((r >> 16) & 255u), (uint8_t)((r >> 24) & 255u));
					}
				return img;
			};

			auto make_hdr = [&](uint32_t w, uint32_t h, uint32_t pitch = UINT32_MAX) -> basisu::imagef {
				basisu::imagef img(w, h, pitch);
				if (img.get_pitch() > w)
				{
					// Poison pitch padding with NaN/Inf so any accidental out-of-width read immediately fails parity
					const float qnan = std::numeric_limits<float>::quiet_NaN();
					const float pinf = std::numeric_limits<float>::infinity();
					const basisu::vec4F poison(qnan, pinf, -pinf, 1e30f);
					for (uint32_t y = 0; y < h; y++)
						for (uint32_t x = w; x < img.get_pitch(); x++)
							img.get_ptr()[(size_t)y * img.get_pitch() + x] = poison;
				}
				for (uint32_t y = 0; y < h; y++)
					for (uint32_t x = 0; x < w; x++)
						for (uint32_t c = 0; c < 4u; c++)
						{
							const uint32_t r = next_u32();
							float v;
							const uint32_t kind = r & 31u;
							if (kind == 0u) v = -0.0f;
							else if (kind == 1u) v = 0.0f;
							else if (kind == 2u) v = -12.375f;
							else if (kind == 3u) v = 65504.0f;
							else if (kind == 4u) v = 1.0e-38f;
							else
							{
								const uint32_t exp_b = 118u + ((r >> 24) % 18u);
								const uint32_t sign = (r & 0x80000000u) & ((r & 64u) ? 0x80000000u : 0u);
								const uint32_t u = sign | (exp_b << 23) | (r & 0x7FFFFFu);
								memcpy(&v, &u, sizeof(v));
							}
							img(x, y)[c] = v;
						}
				return img;
			};

			struct shape_cfg { uint32_t sw, sh, dw, dh; const char* filt; float sx, sy; bool wrap; bool srgb; uint32_t comps; };
			static const shape_cfg s_ldr_cfgs[] = {
				// All 9 (down/same/up) x (down/same/up) resize classes + diverse kernels
				{  64,  48,  32,  24, "kaiser",     1.0f, -1.0f, false, true,  4 }, // down x down
				{  64,  48,  32,  24, "kaiser",     1.0f, -1.0f, true,  true,  3 }, // down x down wrap 3-comp
				{  37,  19,  19,  19, "lanczos4",   1.0f, -1.0f, false, false, 4 }, // down x same
				{  37,  11,  19,  29, "mitchell",   1.0f, -1.0f, true,  true,  4 }, // down x up
				{  19,  37,  19,  19, "box",        1.0f, -1.0f, false, true,  4 }, // same x down
				{  25,  19,  25,  19, "gaussian",   1.45f,-1.0f, false, true,  4 }, // same x same (isotropic blur)
				{  25,  19,  25,  19, "gaussian",   1.0f,  1.45f,true,  false, 4 }, // same x same (anisotropic blur)
				{  19,  11,  19,  29, "catmullrom", 1.0f, -1.0f, false, false, 3 }, // same x up
				{  11,  37,  29,  19, "tent",       0.85f, 1.25f,true,  true,  4 }, // up x down (asymmetric scale_y)
				{  11,  19,  29,  19, "kaiser",     1.0f, -1.0f, false, true,  4 }, // up x same
				{  13,  11,  39,  33, "kaiser",     1.0f, -1.0f, false, true,  4 }, // up x up (Y-first)
				{  13,  11,  39,  33, "lanczos4",   1.0f, -1.0f, true,  false, 3 }, // up x up wrap 3-comp
				// Rolling_Row_Cache non-direct 32-slot, 64-slot, overflow_buf modulo collisions, multi-tile X_TILE=256 & multi-chunk FAST_Y_CHUNK=16
				{  65,  65,  33,  33, "kaiser",     1.0f, -1.0f, true,  true,  4 }, // src_h=65 -> 32-slot non-direct
				{  19,  65,  13,   5, "lanczos12",  1.0f, -1.0f, true,  false, 4 }, // src_h=65 wrap + 64-slot -> guaranteed mod-64 overflow_buf collision!
				{  17,  97,  11,  17, "lanczos4",   1.0f, -1.0f, true,  true,  3 }, // src_h=97 -> 64-slot non-direct wrap
				{ 131,  65,  67,  11, "lanczos12",  1.0f, -1.0f, false, true,  4 }, // dst_w=67 (>64 -> multi-tile X_TILE=256) + >16 Y taps (multi-chunk is_first=false!)
				{ 131, 129,  67,  19, "kaiser",     1.0f, -1.0f, true,  false, 4 }, // src_h=129 non-direct + multi-tile + multi-chunk wrap
				// Edge shapes
				{   1,  17,   1,   5, "kaiser",     1.0f, -1.0f, false, true,  4 },
				{  17,   1,   5,   1, "kaiser",     1.0f, -1.0f, true,  false, 4 },
				{   3,   3,  11,   7, "mitchell",   1.0f, -1.0f, false, true,  4 },
				{   1,   1,   1,   1, "kaiser",     1.0f, -1.0f, false, true,  4 },
			};

			uint64_t off_x = 0, off_y = 0, off_io = 0;
			uint64_t on_x = 0, on_y = 0, on_io = 0;

			// 1. LDR image_resample: classic scalar oracle vs fast(SIMD OFF) vs fast(SIMD ON)
			for (size_t i = 0; (i < sizeof(s_ldr_cfgs) / sizeof(s_ldr_cfgs[0])) && !case_failed(); i++)
			{
				const shape_cfg& c = s_ldr_cfgs[i];
				const basisu::image src_img = make_ldr(c.sw, c.sh);
				basisu::image dst_oracle(c.dw, c.dh), dst_fast_sc(c.dw, c.dh), dst_fast_si(c.dw, c.dh);
				dst_oracle.set_all(basisu::color_rgba(0x11, 0x22, 0x33, 0xA5));
				dst_fast_sc.set_all(basisu::color_rgba(0x11, 0x22, 0x33, 0xA5));
				dst_fast_si.set_all(basisu::color_rgba(0x11, 0x22, 0x33, 0xA5));

				if (!basisu::image_resample(src_img, dst_oracle, c.srgb, c.filt, c.sx, c.wrap, 0, c.comps, c.sy, nullptr, false))
				{
					case_fail("simd/resampler_fast_exact LDR[%u] (%s %ux%u->%ux%u): oracle failed", (uint32_t)i, c.filt, c.sw, c.sh, c.dw, c.dh);
					break;
				}

				basisu::fast_resampler_set_simd_enabled(false);
				basisu::fast_resampler_reset_simd_dispatch_counters();
				if (!basisu::image_resample(src_img, dst_fast_sc, c.srgb, c.filt, c.sx, c.wrap, 0, c.comps, c.sy, nullptr, true))
				{
					case_fail("simd/resampler_fast_exact LDR[%u]: fast(SIMD OFF) failed", (uint32_t)i);
					break;
				}
				{
					uint64_t cx = 0, cy = 0, cio = 0;
					basisu::fast_resampler_get_simd_dispatch_counters(cx, cy, cio);
					off_x += cx; off_y += cy; off_io += cio;
				}

				basisu::fast_resampler_set_simd_enabled(active_simd);
				basisu::fast_resampler_reset_simd_dispatch_counters();
				if (!basisu::image_resample(src_img, dst_fast_si, c.srgb, c.filt, c.sx, c.wrap, 0, c.comps, c.sy, nullptr, true))
				{
					case_fail("simd/resampler_fast_exact LDR[%u]: fast(SIMD ON) failed", (uint32_t)i);
					break;
				}
				{
					uint64_t cx = 0, cy = 0, cio = 0;
					basisu::fast_resampler_get_simd_dispatch_counters(cx, cy, cio);
					on_x += cx; on_y += cy; on_io += cio;
				}

				for (uint32_t y = 0; (y < c.dh) && !case_failed(); y++)
				{
					for (uint32_t x = 0; x < c.dw; x++)
					{
						const basisu::color_rgba o = dst_oracle(x, y);
						const basisu::color_rgba sc = dst_fast_sc(x, y);
						const basisu::color_rgba si = dst_fast_si(x, y);
						if ((c.comps == 3u) && ((o.a != 0xA5) || (sc.a != 0xA5) || (si.a != 0xA5)))
						{
							case_fail("simd/resampler_fast_exact LDR[%u] (%u,%u): 3-comp alpha sentinel clobbered (o=%u sc=%u si=%u)",
								(uint32_t)i, x, y, o.a, sc.a, si.a);
							break;
						}
						if (!ldr_match(sc, o) || !ldr_match(si, o))
						{
							case_fail("simd/resampler_fast_exact LDR[%u] (%s %ux%u->%ux%u srgb=%d wrap=%d c=%u) at (%u,%u): "
								"oracle=(%u,%u,%u,%u) fast_sc=(%u,%u,%u,%u) fast_si=(%u,%u,%u,%u)",
								(uint32_t)i, c.filt, c.sw, c.sh, c.dw, c.dh, (int)c.srgb, (int)c.wrap, c.comps, x, y,
								o.r, o.g, o.b, o.a, sc.r, sc.g, sc.b, sc.a, si.r, si.g, si.b, si.a);
							break;
						}
					}
				}
			}

			// 2. HDR image_resample(imagef): classic scalar oracle vs fast(SIMD OFF) vs fast(SIMD ON)
			static const shape_cfg s_hdr_cfgs[] = {
				{  48,  36,  24,  18, "kaiser",     1.0f, -1.0f, false, false, 4 }, // down x down
				{  37,  19,  19,  19, "lanczos4",   1.0f, -1.0f, true,  false, 3 }, // down x same
				{  37,  11,  19,  29, "mitchell",   1.0f, -1.0f, false, false, 4 }, // down x up
				{  19,  37,  19,  19, "box",        1.0f, -1.0f, false, false, 4 }, // same x down
				{  23,  17,  23,  17, "gaussian",   1.5f, -1.0f, false, false, 4 }, // same x same blur
				{  19,  11,  19,  29, "catmullrom", 1.0f, -1.0f, false, false, 4 }, // same x up
				{  11,  37,  29,  19, "kaiser",     1.0f, -1.0f, true,  false, 4 }, // up x down
				{  11,  19,  29,  19, "mitchell",   1.0f, -1.0f, false, false, 4 }, // up x same
				{  13,  11,  35,  29, "kaiser",     1.0f, -1.0f, true,  false, 3 }, // up x up (Y-first 3-comp)
				// Multi-tile X_TILE=256 + multi-chunk FAST_Y_CHUNK=16 + non-direct Rolling_Row_Cache & overflow_buf collision
				{ 131,  65,  67,  11, "lanczos12",  1.0f, -1.0f, true,  false, 4 },
				{  19,  97,  13,  17, "kaiser",     1.0f, -1.0f, true,  false, 3 },
				{   1,  13,   1,   5, "catmullrom", 1.0f, -1.0f, false, false, 4 },
				{  13,   1,   5,   1, "kaiser",     1.0f, -1.0f, true,  false, 4 },
			};

			for (size_t i = 0; (i < sizeof(s_hdr_cfgs) / sizeof(s_hdr_cfgs[0])) && !case_failed(); i++)
			{
				const shape_cfg& c = s_hdr_cfgs[i];
				const basisu::imagef src_img = make_hdr(c.sw, c.sh);
				basisu::imagef dst_oracle(c.dw, c.dh), dst_fast_sc(c.dw, c.dh), dst_fast_si(c.dw, c.dh);
				const basisu::vec4F sentinel(1.25f, 2.5f, 3.75f, 777.5f);
				dst_oracle.set_all(sentinel);
				dst_fast_sc.set_all(sentinel);
				dst_fast_si.set_all(sentinel);

				if (!basisu::image_resample(src_img, dst_oracle, c.filt, c.sx, c.wrap, 0, c.comps, nullptr, false))
				{
					case_fail("simd/resampler_fast_exact HDR[%u]: oracle failed", (uint32_t)i);
					break;
				}

				basisu::fast_resampler_set_simd_enabled(false);
				basisu::fast_resampler_reset_simd_dispatch_counters();
				if (!basisu::image_resample(src_img, dst_fast_sc, c.filt, c.sx, c.wrap, 0, c.comps, nullptr, true))
				{
					case_fail("simd/resampler_fast_exact HDR[%u]: fast(SIMD OFF) failed", (uint32_t)i);
					break;
				}
				{
					uint64_t cx = 0, cy = 0, cio = 0;
					basisu::fast_resampler_get_simd_dispatch_counters(cx, cy, cio);
					off_x += cx; off_y += cy; off_io += cio;
				}

				basisu::fast_resampler_set_simd_enabled(active_simd);
				basisu::fast_resampler_reset_simd_dispatch_counters();
				if (!basisu::image_resample(src_img, dst_fast_si, c.filt, c.sx, c.wrap, 0, c.comps, nullptr, true))
				{
					case_fail("simd/resampler_fast_exact HDR[%u]: fast(SIMD ON) failed", (uint32_t)i);
					break;
				}
				{
					uint64_t cx = 0, cy = 0, cio = 0;
					basisu::fast_resampler_get_simd_dispatch_counters(cx, cy, cio);
					on_x += cx; on_y += cy; on_io += cio;
				}

				for (uint32_t y = 0; (y < c.dh) && !case_failed(); y++)
				{
					for (uint32_t x = 0; x < c.dw; x++)
					{
						const basisu::vec4F& o = dst_oracle(x, y);
						const basisu::vec4F& sc = dst_fast_sc(x, y);
						const basisu::vec4F& si = dst_fast_si(x, y);
						if ((c.comps == 3u) && ((o[3] != 777.5f) || (sc[3] != 777.5f) || (si[3] != 777.5f)))
						{
							case_fail("simd/resampler_fast_exact HDR[%u] (%u,%u): 3-comp alpha sentinel clobbered", (uint32_t)i, x, y);
							break;
						}
						if (!hdr_match(sc, o) || !hdr_match(si, o))
						{
							uint32_t bo[4], bsc[4], bsi[4];
							memcpy(bo, &o, 16); memcpy(bsc, &sc, 16); memcpy(bsi, &si, 16);
							case_fail("simd/resampler_fast_exact HDR[%u] (%s %ux%u->%ux%u wrap=%d c=%u) at (%u,%u): "
								"oracle=%08X,%08X,%08X,%08X fast_sc=%08X,%08X,%08X,%08X fast_si=%08X,%08X,%08X,%08X",
								(uint32_t)i, c.filt, c.sw, c.sh, c.dw, c.dh, (int)c.wrap, c.comps, x, y,
								bo[0], bo[1], bo[2], bo[3], bsc[0], bsc[1], bsc[2], bsc[3], bsi[0], bsi[1], bsi[2], bsi[3]);
							break;
						}
					}
				}
			}

			// 3. Pitched image & pitched imagef directly through image_resample() (both X-first downscale & Y-first upscale)
			//    with poisoned source padding and sentinel destination padding verifying padding is neither read nor clobbered.
			if (!case_failed())
			{
				struct pitch_pair { uint32_t sw, sh, sp, dw, dh, dp; };
				static const pitch_pair s_pitch_pairs[] = {
					{ 37, 29, 44, 19, 15, 25 }, // X-first downscale
					{ 13, 11, 20, 31, 25, 39 }, // Y-first upscale
				};
				basisu::fast_resampler_set_simd_enabled(active_simd);
				for (size_t pi = 0; (pi < 2u) && !case_failed(); pi++)
				{
					const pitch_pair& pp = s_pitch_pairs[pi];
					// LDR pitched image
					const basisu::image lsrc = make_ldr(pp.sw, pp.sh, pp.sp);
					basisu::image ldst_o(pp.dw, pp.dh, pp.dp), ldst_f(pp.dw, pp.dh, pp.dp);
					const basisu::color_rgba lpad(0xA5, 0x5A, 0xA5, 0x5A);
					for (size_t k = 0; k < (size_t)pp.dh * pp.dp; k++)
						ldst_o.get_ptr()[k] = ldst_f.get_ptr()[k] = lpad;

					if (!basisu::image_resample(lsrc, ldst_o, true, "kaiser", 1.0f, true, 0, 4, -1.0f, nullptr, false) ||
						!basisu::image_resample(lsrc, ldst_f, true, "kaiser", 1.0f, true, 0, 4, -1.0f, nullptr, true))
						case_fail("simd/resampler_fast_exact pitched LDR[%u] failed", (uint32_t)pi);
					else
					{
						for (uint32_t y = 0; (y < pp.dh) && !case_failed(); y++)
						{
							for (uint32_t x = 0; x < pp.dw; x++)
								if (!ldr_match(ldst_f(x, y), ldst_o(x, y)))
								{
									case_fail("simd/resampler_fast_exact pitched LDR[%u] pixel mismatch at (%u,%u)", (uint32_t)pi, x, y);
									break;
								}
							for (uint32_t x = pp.dw; (x < pp.dp) && !case_failed(); x++)
								if ((ldst_f.get_ptr()[(size_t)y * pp.dp + x] != lpad) || (ldst_o.get_ptr()[(size_t)y * pp.dp + x] != lpad))
								{
									case_fail("simd/resampler_fast_exact pitched LDR[%u] padding clobbered at (%u,%u)", (uint32_t)pi, x, y);
									break;
								}
						}
					}

					// HDR pitched imagef (with NaN/Inf poisoned source padding!)
					const basisu::imagef hsrc = make_hdr(pp.sw, pp.sh, pp.sp);
					basisu::imagef hdst_o(pp.dw, pp.dh, pp.dp), hdst_f(pp.dw, pp.dh, pp.dp);
					const basisu::vec4F hpad(1234.5f, -567.25f, 89.125f, 777.5f);
					for (size_t k = 0; k < (size_t)pp.dh * pp.dp; k++)
						hdst_o.get_ptr()[k] = hdst_f.get_ptr()[k] = hpad;

					if (!basisu::image_resample(hsrc, hdst_o, "kaiser", 1.0f, true, 0, 4, nullptr, false) ||
						!basisu::image_resample(hsrc, hdst_f, "kaiser", 1.0f, true, 0, 4, nullptr, true))
						case_fail("simd/resampler_fast_exact pitched HDR[%u] failed", (uint32_t)pi);
					else
					{
						for (uint32_t y = 0; (y < pp.dh) && !case_failed(); y++)
						{
							for (uint32_t x = 0; x < pp.dw; x++)
								if (!hdr_match(hdst_f(x, y), hdst_o(x, y)))
								{
									case_fail("simd/resampler_fast_exact pitched HDR[%u] pixel mismatch at (%u,%u)", (uint32_t)pi, x, y);
									break;
								}
							for (uint32_t x = pp.dw; (x < pp.dp) && !case_failed(); x++)
								if ((memcmp(&hdst_f.get_ptr()[(size_t)y * pp.dp + x], &hpad, sizeof(hpad)) != 0) ||
									(memcmp(&hdst_o.get_ptr()[(size_t)y * pp.dp + x], &hpad, sizeof(hpad)) != 0))
								{
									case_fail("simd/resampler_fast_exact pitched HDR[%u] padding clobbered at (%u,%u)", (uint32_t)pi, x, y);
									break;
								}
						}
					}
				}
			}

			// 4. Narrow-kernel retry + *pUsed_filter_scale == 1.0f parity (LDR isotropic & anisotropic filter_scale_y, plus HDR)
			if (!case_failed())
			{
				const basisu::image lsrc = make_ldr(16, 16);
				basisu::image ldst_o(4, 4), ldst_f(4, 4);
				float used_o = -1.0f, used_f = -1.0f;
				basisu::fast_resampler_set_simd_enabled(active_simd);
				if (!basisu::image_resample(lsrc, ldst_o, true, "box", 0.05f, false, 0, 4, 0.05f, &used_o, false) ||
					!basisu::image_resample(lsrc, ldst_f, true, "box", 0.05f, false, 0, 4, 0.05f, &used_f, true))
					case_fail("simd/resampler_fast_exact: narrow-kernel LDR retry failed");
				else if ((used_o != 1.0f) || (used_f != 1.0f))
					case_fail("simd/resampler_fast_exact: narrow-kernel LDR used_filter_scale o=%g f=%g (expected 1.0)", used_o, used_f);
				else
				{
					for (uint32_t y = 0; (y < 4u) && !case_failed(); y++)
						for (uint32_t x = 0; x < 4u; x++)
							if (!ldr_match(ldst_f(x, y), ldst_o(x, y)))
							{
								case_fail("simd/resampler_fast_exact: narrow-kernel LDR retry mismatch at (%u,%u)", x, y);
								break;
							}
				}

				const basisu::imagef hsrc = make_hdr(16, 16);
				basisu::imagef hdst_o(4, 4), hdst_f(4, 4);
				float hused_o = -1.0f, hused_f = -1.0f;
				if (!basisu::image_resample(hsrc, hdst_o, "box", 0.05f, false, 0, 4, &hused_o, false) ||
					!basisu::image_resample(hsrc, hdst_f, "box", 0.05f, false, 0, 4, &hused_f, true))
					case_fail("simd/resampler_fast_exact: narrow-kernel HDR retry failed");
				else if ((hused_o != 1.0f) || (hused_f != 1.0f))
					case_fail("simd/resampler_fast_exact: narrow-kernel HDR used_filter_scale o=%g f=%g (expected 1.0)", hused_o, hused_f);
				else
				{
					for (uint32_t y = 0; (y < 4u) && !case_failed(); y++)
						for (uint32_t x = 0; x < 4u; x++)
							if (!hdr_match(hdst_f(x, y), hdst_o(x, y)))
							{
								case_fail("simd/resampler_fast_exact: narrow-kernel HDR retry mismatch at (%u,%u)", x, y);
								break;
							}
				}
			}

			// 5. In-place (&src == &dst) blur parity (LDR & HDR) + non-zero first_comp scalar fallback
			if (!case_failed())
			{
				basisu::image ldr_ip = make_ldr(19, 15);
				basisu::image ldr_ref(19, 15);
				if (!basisu::image_resample(ldr_ip, ldr_ref, true, "gaussian", 1.4f, false, 0, 4, -1.0f, nullptr, false) ||
					!basisu::image_resample(ldr_ip, ldr_ip, true, "gaussian", 1.4f, false, 0, 4, -1.0f, nullptr, true))
					case_fail("simd/resampler_fast_exact: in-place LDR blur failed");
				else
				{
					for (uint32_t y = 0; (y < 15u) && !case_failed(); y++)
						for (uint32_t x = 0; x < 19u; x++)
							if (!ldr_match(ldr_ip(x, y), ldr_ref(x, y)))
							{
								case_fail("simd/resampler_fast_exact: in-place LDR blur != oracle at (%u,%u)", x, y);
								break;
							}
				}

				basisu::imagef hdr_ip = make_hdr(17, 13);
				basisu::imagef hdr_ref(17, 13);
				if (!basisu::image_resample(hdr_ip, hdr_ref, "gaussian", 1.4f, false, 0, 4, nullptr, false) ||
					!basisu::image_resample(hdr_ip, hdr_ip, "gaussian", 1.4f, false, 0, 4, nullptr, true))
					case_fail("simd/resampler_fast_exact: in-place HDR blur failed");
				else
				{
					for (uint32_t y = 0; (y < 13u) && !case_failed(); y++)
						for (uint32_t x = 0; x < 17u; x++)
							if (!hdr_match(hdr_ip(x, y), hdr_ref(x, y)))
							{
								case_fail("simd/resampler_fast_exact: in-place HDR blur != oracle at (%u,%u)", x, y);
								break;
							}
				}

				basisu::image slice_src = make_ldr(21, 17);
				basisu::image slice_dst(11, 9);
				slice_dst.set_all(basisu::color_rgba(0x5A, 0x00, 0x00, 0xC3));
				if (!basisu::image_resample(slice_src, slice_dst, true, "kaiser", 1.0f, false, 1, 2, -1.0f, nullptr, true))
					case_fail("simd/resampler_fast_exact: first_comp=1 num_comps=2 failed");
				else
				{
					for (uint32_t y = 0; (y < 9u) && !case_failed(); y++)
						for (uint32_t x = 0; x < 11u; x++)
							if ((slice_dst(x, y).r != 0x5A) || (slice_dst(x, y).a != 0xC3))
							{
								case_fail("simd/resampler_fast_exact: first_comp=1 clobbered untouched channels at (%u,%u)", x, y);
								break;
							}
				}
			}

			// 6. Direct fast_resample_rgba_f32 with padded row pitch > width, 0xA5 guard bytes, and BOUNDARY_REFLECT
			if (!case_failed())
			{
				const uint32_t sw = 23, sh = 19, spitch = 28;
				const uint32_t dw = 13, dh = 11, dpitch = 19;
				std::vector<float> src_buf((size_t)sh * spitch * 4, 0.0f);
				for (uint32_t y = 0; y < sh; y++)
					for (uint32_t x = 0; x < sw; x++)
						for (uint32_t c = 0; c < 4u; c++)
							src_buf[((size_t)y * spitch + x) * 4 + c] = (float)((int)(next_u32() & 1023u) - 512) * 0.015625f;

				std::vector<uint8_t> dst_bytes((size_t)dh * dpitch * 16 + 64, 0xA5);
				float* pDst = (float*)dst_bytes.data();
				basisu::fast_resampler_set_simd_enabled(active_simd);
				if (basisu::fast_resample_rgba_f32(src_buf.data(), sw, sh, spitch, pDst, dw, dh, dpitch, "kaiser", 1.0f, 1.0f, basisu::Resampler::BOUNDARY_REFLECT, 4) != basisu::Resampler::STATUS_OKAY)
					case_fail("simd/resampler_fast_exact: padded BOUNDARY_REFLECT fast_resample_rgba_f32 failed");
				else
				{
					for (uint32_t y = 0; (y < dh) && !case_failed(); y++)
					{
						const size_t pad_beg = ((size_t)y * dpitch + dw) * 16;
						const size_t pad_end = ((size_t)(y + 1u) * dpitch) * 16;
						for (size_t b = pad_beg; b < pad_end; b++)
							if (dst_bytes[b] != 0xA5)
							{
								case_fail("simd/resampler_fast_exact: inter-row guard byte clobbered at row %u byte %u", y, (uint32_t)b);
								break;
							}
					}
					for (size_t b = (size_t)dh * dpitch * 16; (b < dst_bytes.size()) && !case_failed(); b++)
						if (dst_bytes[b] != 0xA5)
						{
							case_fail("simd/resampler_fast_exact: trailing guard byte clobbered at %u", (uint32_t)b);
							break;
						}

					std::vector<float> row_in(sw);
					for (uint32_t c = 0; (c < 4u) && !case_failed(); c++)
					{
						basisu::Resampler rs((int)sw, (int)sh, (int)dw, (int)dh, basisu::Resampler::BOUNDARY_REFLECT, 1.0f, 0.0f, "kaiser");
						uint32_t dy = 0;
						for (uint32_t sy = 0; sy < sh; sy++)
						{
							for (uint32_t x = 0; x < sw; x++)
								row_in[x] = src_buf[((size_t)sy * spitch + x) * 4 + c];
							rs.put_line(row_in.data());
							for (;;)
							{
								const float* pOut = rs.get_line();
								if (!pOut) break;
								for (uint32_t x = 0; x < dw; x++)
								{
									const float got = pDst[((size_t)dy * dpitch + x) * 4 + c];
									if (!f32_match(got, pOut[x]))
									{
										case_fail("simd/resampler_fast_exact: BOUNDARY_REFLECT mismatch at (%u,%u) c=%u", x, dy, c);
										break;
									}
								}
								dy++;
							}
						}
					}
				}
			}

			// 7. Direct fast_resample_rgba8(): unused LUT nullptr contract, required LUT rejection,
			//    and padded BOUNDARY_REFLECT with 0xA5 guard bytes across srgb={false,true}, num_comps={3,4},
			//    both X-first downscale and Y-first upscale, verified bit-exact against classic Resampler.
			if (!case_failed())
			{
				const int kLutSize = 8192;
				float srgb_to_lin[256], u8_to_lin[256];
				uint8_t lin_to_srgb[kLutSize];
				for (int i = 0; i < 256; ++i)
				{
					u8_to_lin[i] = (float)i * (1.0f / 255.0f);
					srgb_to_lin[i] = basisu::srgb_to_linear((float)i * (1.0f / 255.0f));
				}
				for (int i = 0; i < kLutSize; ++i)
					lin_to_srgb[i] = (uint8_t)basisu::clamp<int>((int)(255.0f * basisu::linear_to_srgb((float)i * (1.0f / (kLutSize - 1))) + 0.5f), 0, 255);

				// 7a. Required LUTs when srgb == true must be rejected when missing/invalid.
				{
					uint8_t tmp_src[4 * 4 * 4] = {};
					uint8_t tmp_dst[2 * 2 * 4] = {};
					if (basisu::fast_resample_rgba8(tmp_src, 4, 4, 4, tmp_dst, 2, 2, 2, true, "kaiser", 1.0f, 1.0f,
							basisu::Resampler::BOUNDARY_CLAMP, 4, srgb_to_lin, nullptr, lin_to_srgb, kLutSize) == basisu::Resampler::STATUS_OKAY)
						case_fail("simd/resampler_fast_exact: fast_resample_rgba8(srgb=true, 4-comp) accepted null pU8_to_linear_lut");
					if (basisu::fast_resample_rgba8(tmp_src, 4, 4, 4, tmp_dst, 2, 2, 2, true, "kaiser", 1.0f, 1.0f,
							basisu::Resampler::BOUNDARY_CLAMP, 4, nullptr, u8_to_lin, lin_to_srgb, kLutSize) == basisu::Resampler::STATUS_OKAY)
						case_fail("simd/resampler_fast_exact: fast_resample_rgba8(srgb=true, 4-comp) accepted null pSrgb_to_linear_lut");
					if (basisu::fast_resample_rgba8(tmp_src, 4, 4, 4, tmp_dst, 2, 2, 2, true, "kaiser", 1.0f, 1.0f,
							basisu::Resampler::BOUNDARY_CLAMP, 4, srgb_to_lin, u8_to_lin, nullptr, kLutSize) == basisu::Resampler::STATUS_OKAY)
						case_fail("simd/resampler_fast_exact: fast_resample_rgba8(srgb=true, 4-comp) accepted null pLinear_to_srgb_lut");
					if (basisu::fast_resample_rgba8(tmp_src, 4, 4, 4, tmp_dst, 2, 2, 2, true, "kaiser", 1.0f, 1.0f,
							basisu::Resampler::BOUNDARY_CLAMP, 4, srgb_to_lin, u8_to_lin, lin_to_srgb, 1) == basisu::Resampler::STATUS_OKAY)
						case_fail("simd/resampler_fast_exact: fast_resample_rgba8(srgb=true, 4-comp) accepted linear_to_srgb_lut_size=1");
					if (basisu::fast_resample_rgba8(tmp_src, 4, 4, 4, tmp_dst, 2, 2, 2, true, "kaiser", 1.0f, 1.0f,
							basisu::Resampler::BOUNDARY_CLAMP, 3, nullptr, nullptr, lin_to_srgb, kLutSize) == basisu::Resampler::STATUS_OKAY)
						case_fail("simd/resampler_fast_exact: fast_resample_rgba8(srgb=true, 3-comp) accepted null pSrgb_to_linear_lut");
					if (basisu::fast_resample_rgba8(tmp_src, 4, 4, 4, tmp_dst, 2, 2, 2, true, "kaiser", 1.0f, 1.0f,
							basisu::Resampler::BOUNDARY_CLAMP, 3, srgb_to_lin, nullptr, nullptr, kLutSize) == basisu::Resampler::STATUS_OKAY)
						case_fail("simd/resampler_fast_exact: fast_resample_rgba8(srgb=true, 3-comp) accepted null pLinear_to_srgb_lut");
					if (basisu::fast_resample_rgba8(tmp_src, 4, 4, 4, tmp_dst, 2, 2, 2, true, "kaiser", 1.0f, 1.0f,
							basisu::Resampler::BOUNDARY_CLAMP, 3, srgb_to_lin, nullptr, lin_to_srgb, 1) == basisu::Resampler::STATUS_OKAY)
						case_fail("simd/resampler_fast_exact: fast_resample_rgba8(srgb=true, 3-comp) accepted linear_to_srgb_lut_size=1");
				}

				// 7b. Pitched BOUNDARY_REFLECT with unused nullptr LUTs + 0xA5 guard bytes (X-first downscale & Y-first upscale).
				struct ldr_dir_shape { uint32_t sw, sh, spitch, dw, dh, dpitch; };
				static const ldr_dir_shape s_dir_shapes[] = {
					{ 23, 19, 29, 13, 11, 19 }, // X-first downscale
					{ 11,  9, 16, 21, 17, 27 }, // Y-first upscale
				};
				for (size_t si = 0; (si < 2u) && !case_failed(); si++)
				{
					const ldr_dir_shape& sh = s_dir_shapes[si];
					std::vector<uint8_t> src_buf((size_t)sh.sh * sh.spitch * 4, 0x00);
					for (uint32_t y = 0; y < sh.sh; y++)
					{
						for (uint32_t x = 0; x < sh.sw; x++)
						{
							const uint32_t r = next_u32();
							uint8_t* p = &src_buf[((size_t)y * sh.spitch + x) * 4];
							p[0] = (uint8_t)(r & 255u);
							p[1] = (uint8_t)((r >> 8) & 255u);
							p[2] = (uint8_t)((r >> 16) & 255u);
							p[3] = (uint8_t)((r >> 24) & 255u);
						}
						for (uint32_t x = sh.sw; x < sh.spitch; x++)
						{
							uint8_t* p = &src_buf[((size_t)y * sh.spitch + x) * 4];
							p[0] = 0xFE; p[1] = 0x01; p[2] = 0xFD; p[3] = 0x02;
						}
					}

					for (int srgb_i = 0; (srgb_i < 2) && !case_failed(); srgb_i++)
					{
						const bool srgb = (srgb_i != 0);
						for (uint32_t comps = 3u; (comps <= 4u) && !case_failed(); comps++)
						{
							// Compute classic Resampler oracle for this (shape, srgb, comps)
							std::vector<uint8_t> oracle_buf((size_t)sh.dh * sh.dw * 4, 0xA5);
							std::vector<float> row_in(sh.sw);
							for (uint32_t c = 0; (c < comps) && !case_failed(); c++)
							{
								basisu::Resampler rs((int)sh.sw, (int)sh.sh, (int)sh.dw, (int)sh.dh,
									basisu::Resampler::BOUNDARY_REFLECT, 0.0f, 1.0f, "kaiser");
								if (rs.status() != basisu::Resampler::STATUS_OKAY)
								{
									case_fail("simd/resampler_fast_exact: classic Resampler BOUNDARY_REFLECT init failed");
									break;
								}
								uint32_t dy = 0;
								for (uint32_t sy = 0; sy < sh.sh; sy++)
								{
									for (uint32_t x = 0; x < sh.sw; x++)
									{
										const uint8_t v = src_buf[((size_t)sy * sh.spitch + x) * 4 + c];
										if (!srgb)
											row_in[x] = (float)v * (1.0f / 255.0f);
										else if (c < 3u)
											row_in[x] = srgb_to_lin[v];
										else
											row_in[x] = u8_to_lin[v];
									}
									rs.put_line(row_in.data());
									for (;;)
									{
										const float* pOut = rs.get_line();
										if (!pOut) break;
										if (dy >= sh.dh)
										{
											case_fail("simd/resampler_fast_exact: classic Resampler BOUNDARY_REFLECT emitted > %u lines", sh.dh);
											break;
										}
										for (uint32_t x = 0; x < sh.dw; x++)
										{
											uint8_t out_b;
											if (srgb && (c < 3u))
												out_b = lin_to_srgb[basisu::clamp<int>((int)((float)(kLutSize - 1) * pOut[x] + 0.5f), 0, kLutSize - 1)];
											else
												out_b = (uint8_t)basisu::clamp<int>((int)(255.0f * pOut[x] + 0.5f), 0, 255);
											oracle_buf[((size_t)dy * sh.dw + x) * 4 + c] = out_b;
										}
										dy++;
									}
									if (case_failed())
										break;
								}
								if (!case_failed() && (dy != sh.dh))
								{
									case_fail("simd/resampler_fast_exact: classic Resampler BOUNDARY_REFLECT emitted %u lines (expected %u)", dy, sh.dh);
									break;
								}
							}

							const float* pSrgbLut = srgb ? srgb_to_lin : nullptr;
							const float* pU8Lut = (srgb && (comps == 4u)) ? u8_to_lin : nullptr;
							const uint8_t* pLinToSrgb = srgb ? lin_to_srgb : nullptr;
							const int lut_sz = srgb ? kLutSize : 0;

							for (int simd_pass = 0; (simd_pass < 2) && !case_failed(); simd_pass++)
							{
								basisu::fast_resampler_set_simd_enabled((simd_pass != 0) && active_simd);
								std::vector<uint8_t> dst_bytes((size_t)sh.dh * sh.dpitch * 4 + 64, 0xA5);
								const basisu::Resampler::Status st = basisu::fast_resample_rgba8(
									src_buf.data(), sh.sw, sh.sh, sh.spitch,
									dst_bytes.data(), sh.dw, sh.dh, sh.dpitch,
									srgb, "kaiser", 1.0f, 1.0f, basisu::Resampler::BOUNDARY_REFLECT, comps,
									pSrgbLut, pU8Lut, pLinToSrgb, lut_sz);
								if (st != basisu::Resampler::STATUS_OKAY)
								{
									case_fail("simd/resampler_fast_exact: direct fast_resample_rgba8(shape=%u srgb=%d c=%u simd=%d) failed status=%d",
										(uint32_t)si, (int)srgb, comps, simd_pass, (int)st);
									break;
								}

								for (uint32_t y = 0; (y < sh.dh) && !case_failed(); y++)
								{
									for (uint32_t x = 0; x < sh.dw; x++)
									{
										const uint8_t* g = &dst_bytes[((size_t)y * sh.dpitch + x) * 4];
										const uint8_t* o = &oracle_buf[((size_t)y * sh.dw + x) * 4];
										if ((comps == 3u) && (g[3] != 0xA5))
										{
											case_fail("simd/resampler_fast_exact: direct fast_resample_rgba8 3-comp clobbered alpha at (%u,%u)", x, y);
											break;
										}
										const basisu::color_rgba gc(g[0], g[1], g[2], g[3]);
										const basisu::color_rgba oc(o[0], o[1], o[2], o[3]);
										if (!ldr_match(gc, oc))
										{
											case_fail("simd/resampler_fast_exact: direct fast_resample_rgba8(shape=%u srgb=%d c=%u simd=%d) mismatch at (%u,%u): got=(%u,%u,%u,%u) exp=(%u,%u,%u,%u)",
												(uint32_t)si, (int)srgb, comps, simd_pass, x, y,
												gc.r, gc.g, gc.b, gc.a, oc.r, oc.g, oc.b, oc.a);
											break;
										}
									}
									const size_t pad_beg = ((size_t)y * sh.dpitch + sh.dw) * 4;
									const size_t pad_end = ((size_t)(y + 1u) * sh.dpitch) * 4;
									for (size_t b = pad_beg; (b < pad_end) && !case_failed(); b++)
										if (dst_bytes[b] != 0xA5)
										{
											case_fail("simd/resampler_fast_exact: direct fast_resample_rgba8 inter-row guard clobbered at row %u byte %u", y, (uint32_t)b);
											break;
										}
								}
								for (size_t b = (size_t)sh.dh * sh.dpitch * 4; (b < dst_bytes.size()) && !case_failed(); b++)
									if (dst_bytes[b] != 0xA5)
									{
										case_fail("simd/resampler_fast_exact: direct fast_resample_rgba8 trailing guard clobbered at byte %u", (uint32_t)b);
										break;
									}
							}
						}
					}
				}
			}

			// 8. Pre-a4701378 exact golden regression check for non-unit-filter_scale downscales
			//    (verifies Resampler::make_clist() preserves exact pre-a4701378 FP evaluation order in both classic & fast paths).
			if (!case_failed() && !pFPVariant)
			{
				auto fnv1a_init = []() -> uint64_t { return 14695981039346656037ULL; };
				auto fnv1a_feed = [](uint64_t h, const void* p, size_t n) -> uint64_t {
					const uint8_t* b = (const uint8_t*)p;
					for (size_t i = 0; i < n; i++) { h ^= (uint64_t)b[i]; h *= 1099511628211ULL; }
					return h;
				};

				struct golden_cfg { uint32_t sw, sh, dw, dh; const char* filt; float scale; bool wrap; bool is_hdr; uint64_t expected_hash; };
				static const golden_cfg s_goldens[] = {
					{  57, 103,  29, 103, "lanczos4",   1.25f, false, false, 0xa691e3bc0a660d41ULL },
					{ 114, 122, 110, 152, "mitchell",   1.45f, false, false, 0x8d315eaf64fc9db7ULL },
					{  19, 128,   1, 256, "mitchell",   1.25f, false, true,  0x941f779e648a3575ULL },
					{  57, 103,  29, 103, "mitchell",   1.25f, false, true,  0xa29ed1faa6ab5005ULL },
					{  83,  71,  41,  35, "catmullrom", 0.85f, true,  true,  0x010325e82bec3b9eULL },
				};

				for (size_t gi = 0; (gi < sizeof(s_goldens) / sizeof(s_goldens[0])) && !case_failed(); gi++)
				{
					const golden_cfg& g = s_goldens[gi];
					uint32_t grng = (g.is_hdr ? 0x22A47013u : 0x11A47013u) ^ (g.sw * 73856093u) ^ (g.sh * 19349663u) ^ (g.dw * 83492791u) ^ (g.dh * 2654435761u);
					auto gnext = [&grng]() -> uint32_t { grng ^= grng << 13; grng ^= grng >> 17; grng ^= grng << 5; return grng; };

					if (!g.is_hdr)
					{
						basisu::image gsrc(g.sw, g.sh);
						for (uint32_t y = 0; y < g.sh; y++)
							for (uint32_t x = 0; x < g.sw; x++)
							{
								const uint32_t r = gnext();
								gsrc(x, y).set((uint8_t)(r & 255u), (uint8_t)((r >> 8) & 255u), (uint8_t)((r >> 16) & 255u), (uint8_t)((r >> 24) & 255u));
							}

						for (int mode = 0; (mode < 3) && !case_failed(); mode++)
						{
							const bool use_fast = (mode != 0);
							basisu::fast_resampler_set_simd_enabled((mode == 2) && active_simd);
							basisu::image gdst(g.dw, g.dh);
							if (!basisu::image_resample(gsrc, gdst, false, g.filt, g.scale, g.wrap, 0, 4, -1.0f, nullptr, use_fast))
							{
								case_fail("simd/resampler_fast_exact: golden LDR[%u] mode=%d failed", (uint32_t)gi, mode);
								break;
							}
							uint64_t h = fnv1a_init();
							for (uint32_t y = 0; y < g.dh; y++)
								h = fnv1a_feed(h, &gdst(0, y), (size_t)g.dw * sizeof(basisu::color_rgba));
							if (h != g.expected_hash)
							{
								case_fail("simd/resampler_fast_exact: pre-a4701378 golden LDR[%u] (%s %ux%u->%ux%u scale=%g mode=%d) hash=0x%016llx expected=0x%016llx",
									(uint32_t)gi, g.filt, g.sw, g.sh, g.dw, g.dh, g.scale, mode,
									(unsigned long long)h, (unsigned long long)g.expected_hash);
								break;
							}
						}
					}
					else
					{
						basisu::imagef gsrc(g.sw, g.sh);
						for (uint32_t y = 0; y < g.sh; y++)
							for (uint32_t x = 0; x < g.sw; x++)
								for (uint32_t c = 0; c < 4u; c++)
									gsrc(x, y)[c] = (float)((int)(gnext() & 2047u) - 1024) * 0.03125f;

						for (int mode = 0; (mode < 3) && !case_failed(); mode++)
						{
							const bool use_fast = (mode != 0);
							basisu::fast_resampler_set_simd_enabled((mode == 2) && active_simd);
							basisu::imagef gdst(g.dw, g.dh);
							if (!basisu::image_resample(gsrc, gdst, g.filt, g.scale, g.wrap, 0, 4, nullptr, use_fast))
							{
								case_fail("simd/resampler_fast_exact: golden HDR[%u] mode=%d failed", (uint32_t)gi, mode);
								break;
							}
							uint64_t h = fnv1a_init();
							for (uint32_t y = 0; y < g.dh; y++)
								h = fnv1a_feed(h, &gdst(0, y), (size_t)g.dw * sizeof(basisu::vec4F));
							if (h != g.expected_hash)
							{
								case_fail("simd/resampler_fast_exact: pre-a4701378 golden HDR[%u] (%s %ux%u->%ux%u scale=%g mode=%d) hash=0x%016llx expected=0x%016llx",
									(uint32_t)gi, g.filt, g.sw, g.sh, g.dw, g.dh, g.scale, mode,
									(unsigned long long)h, (unsigned long long)g.expected_hash);
								break;
							}
						}
					}
				}
			}

			// 9. Verify symmetric SIMD dispatch counters
			if (!case_failed())
			{
				vlog("  resampler_fast_exact dispatch: off=(x=%llu y=%llu io=%llu) on=(x=%llu y=%llu io=%llu) active_simd=%d\n",
					(unsigned long long)off_x, (unsigned long long)off_y, (unsigned long long)off_io,
					(unsigned long long)on_x, (unsigned long long)on_y, (unsigned long long)on_io, (int)active_simd);
				if ((off_x != 0) || (off_y != 0) || (off_io != 0))
					case_fail("simd/resampler_fast_exact: SIMD counters non-zero with SIMD OFF (x=%llu y=%llu io=%llu)",
						(unsigned long long)off_x, (unsigned long long)off_y, (unsigned long long)off_io);
				if (active_simd)
				{
					if ((on_x == 0) || (on_y == 0) || (on_io == 0))
						case_fail("simd/resampler_fast_exact: expected all SIMD dispatch counters > 0 with SIMD ON (x=%llu y=%llu io=%llu)",
							(unsigned long long)on_x, (unsigned long long)on_y, (unsigned long long)on_io);
				}
				else
				{
					if ((on_x != 0) || (on_y != 0) || (on_io != 0))
						case_fail("simd/resampler_fast_exact: SIMD counters non-zero on non-SIMD build/runtime (x=%llu y=%llu io=%llu)",
							(unsigned long long)on_x, (unsigned long long)on_y, (unsigned long long)on_io);
				}
			}

			case_end();
		}

		// simd/sse41_emu_exact: verifies ALL 96 basisu::sse41_emu::emu_mm_* intrinsics + emu_transpose4_ps
		// bit-for-bit against hardware SSE4.1 (when compiled and supported) plus portable edge-case invariants
		// across adversarial IEEE-754 (+0/-0/qNaN/+Inf/-Inf/subnormals/FLT_MAX) and integer corner vectors.
		if (case_begin("simd/sse41_emu_exact"))
		{
			using namespace basisu::sse41_emu;

			// Adversarial float32 & float64 edge pools
			const float qnan_f = u32_to_f32(0x7FC12345u);
			const float qnan_f2 = u32_to_f32(0xFFC54321u);
			const float neg_zero_f = u32_to_f32(0x80000000u);
			const double qnan_d = u64_to_f64(0x7FF8123456789ABCuLL);
			const double qnan_d2 = u64_to_f64(0xFFF8CBA987654321uLL);
			const double neg_zero_d = u64_to_f64(0x8000000000000000uLL);
#if BASISU_ASTCG_HAS_SSE41
			const float pos_inf_f = u32_to_f32(0x7F800000u);
			const float neg_inf_f = u32_to_f32(0xFF800000u);
			const float sub_pos_f = u32_to_f32(0x00000003u);
			const float sub_neg_f = u32_to_f32(0x80000007u);
			const float f32_edges[] = {
				0.0f, neg_zero_f, 1.0f, -1.0f, 0.5f, -0.5f, 42.25f, -123.75f,
				FLT_MAX, -FLT_MAX, FLT_MIN, -FLT_MIN, sub_pos_f, sub_neg_f,
				pos_inf_f, neg_inf_f, qnan_f, qnan_f2
			};
			const uint32_t num_f32_edges = (uint32_t)(sizeof(f32_edges) / sizeof(f32_edges[0]));

			const double pos_inf_d = u64_to_f64(0x7FF0000000000000uLL);
			const double neg_inf_d = u64_to_f64(0xFFF0000000000000uLL);
			const double sub_pos_d = u64_to_f64(0x0000000000000005uLL);
			const double sub_neg_d = u64_to_f64(0x8000000000000009uLL);
			const double f64_edges[] = {
				0.0, neg_zero_d, 1.0, -1.0, 0.25, -0.75, 1e100, -1e100,
				DBL_MAX, -DBL_MAX, DBL_MIN, -DBL_MIN, sub_pos_d, sub_neg_d,
				pos_inf_d, neg_inf_d, qnan_d, qnan_d2
			};
			const uint32_t num_f64_edges = (uint32_t)(sizeof(f64_edges) / sizeof(f64_edges[0]));
#endif

			// Always verify portable edge semantics (runs on ALL builds including -DBASISU_SSE=OFF and ARM64)
			{
				// minps/maxps: NaN & +/-0.0 must return operand b bit-exact
				emu_m128 a = emu_mm_set_ps(qnan_f, 1.0f, 0.0f, neg_zero_f);
				emu_m128 b = emu_mm_set_ps(2.0f, qnan_f2, neg_zero_f, 0.0f);
				emu_m128 mn = emu_mm_min_ps(a, b);
				emu_m128 mx = emu_mm_max_ps(a, b);
				for (int i = 0; i < 4; i++)
				{
					if ((f32_to_u32(mn.f[i]) != f32_to_u32(b.f[i])) || (f32_to_u32(mx.f[i]) != f32_to_u32(b.f[i])))
						case_fail("simd/sse41_emu_exact: portable min/max_ps NaN/signed-zero rule failed at lane %d", i);
				}
				// minpd/maxpd: NaN & +/-0.0 must return operand b bit-exact
				emu_m128d da0 = emu_mm_set_pd(qnan_d, neg_zero_d);
				emu_m128d db0 = emu_mm_set_pd(2.0, 0.0);
				emu_m128d da1 = emu_mm_set_pd(1.0, 0.0);
				emu_m128d db1 = emu_mm_set_pd(qnan_d2, neg_zero_d);
				emu_m128d mnd0 = emu_mm_min_pd(da0, db0), mxd0 = emu_mm_max_pd(da0, db0);
				emu_m128d mnd1 = emu_mm_min_pd(da1, db1), mxd1 = emu_mm_max_pd(da1, db1);
				for (int i = 0; i < 2; i++)
				{
					uint64_t b0_u = 0, mn0_u = 0, mx0_u = 0, b1_u = 0, mn1_u = 0, mx1_u = 0;
					memcpy(&b0_u, &db0.d[i], 8); memcpy(&mn0_u, &mnd0.d[i], 8); memcpy(&mx0_u, &mxd0.d[i], 8);
					memcpy(&b1_u, &db1.d[i], 8); memcpy(&mn1_u, &mnd1.d[i], 8); memcpy(&mx1_u, &mxd1.d[i], 8);
					if ((mn0_u != b0_u) || (mx0_u != b0_u) || (mn1_u != b1_u) || (mx1_u != b1_u))
						case_fail("simd/sse41_emu_exact: portable min/max_pd NaN/signed-zero rule failed at lane %d", i);
				}
				// blendv_ps / blendv_pd: must inspect ONLY the sign bit (including -0.0f / -0.0!)
				emu_m128 ba_f = emu_mm_set_ps(10.0f, 20.0f, 30.0f, 40.0f);
				emu_m128 bb_f = emu_mm_set_ps(1.0f, 2.0f, 3.0f, 4.0f);
				emu_m128 bm_f = emu_mm_set_ps(neg_zero_f, 0.0f, -1.0f, 1.0f);
				emu_m128 br_f = emu_mm_blendv_ps(ba_f, bb_f, bm_f);
				if ((br_f.f[0] != 40.0f) || (br_f.f[1] != 3.0f) || (br_f.f[2] != 20.0f) || (br_f.f[3] != 1.0f))
					case_fail("simd/sse41_emu_exact: portable blendv_ps -0.0f sign-bit check failed");
				emu_m128d ba_d = emu_mm_set_pd(100.0, 200.0);
				emu_m128d bb_d = emu_mm_set_pd(11.0, 22.0);
				emu_m128d bm_d = emu_mm_set_pd(neg_zero_d, 0.0);
				emu_m128d br_d = emu_mm_blendv_pd(ba_d, bb_d, bm_d);
				if ((br_d.d[0] != 200.0) || (br_d.d[1] != 11.0))
					case_fail("simd/sse41_emu_exact: portable blendv_pd -0.0 sign-bit check failed");

				// packus_epi16: signed int16_t clamped to [0, 255]
				emu_m128i pka = emu_mm_setr_epi16(-32768, -1, 0, 1, 127, 255, 256, 32767);
				emu_m128i pkb = emu_mm_setr_epi16(32767, 256, 255, 128, 42, 0, -1, -32768);
				emu_m128i pkr = emu_mm_packus_epi16(pka, pkb);
				const uint8_t pk_exp[16] = { 0, 0, 0, 1, 127, 255, 255, 255, 255, 255, 255, 128, 42, 0, 0, 0 };
				if (memcmp(pkr.u8, pk_exp, 16) != 0)
					case_fail("simd/sse41_emu_exact: portable packus_epi16 clamp check failed");

				// Unaligned (+1 byte offset) loadu/storeu/loadl/storel sanity (UBSan alignment clean)
				uint8_t ubuf_in[20], ubuf_out[20];
				for (uint32_t i = 0; i < 20u; i++) ubuf_in[i] = (uint8_t)(0x10u + i * 7u);
				memset(ubuf_out, 0xCC, sizeof(ubuf_out));
				emu_m128i uv = emu_mm_loadu_si128((const emu_m128i*)(ubuf_in + 1));
				emu_mm_storeu_si128((emu_m128i*)(ubuf_out + 1), uv);
				if ((ubuf_out[0] != 0xCCu) || (ubuf_out[17] != 0xCCu) || (memcmp(ubuf_out + 1, ubuf_in + 1, 16) != 0))
					case_fail("simd/sse41_emu_exact: portable unaligned +1 loadu/storeu_si128 failed");
				memset(ubuf_out, 0xAA, sizeof(ubuf_out));
				emu_m128i ul = emu_mm_loadl_epi64((const emu_m128i*)(ubuf_in + 1));
				emu_mm_storel_epi64((emu_m128i*)(ubuf_out + 1), ul);
				if ((ubuf_out[0] != 0xAAu) || (ubuf_out[9] != 0xAAu) || (memcmp(ubuf_out + 1, ubuf_in + 1, 8) != 0))
					case_fail("simd/sse41_emu_exact: portable unaligned +1 loadl/storel_epi64 failed");
				// Shift out-of-range counts (including negative) must yield zero with zero UB
				emu_m128i ones = emu_mm_set1_epi8((char)-1);
				emu_m128i z = emu_mm_setzero_si128();
				const int oob_shifts[] = { -1, -17, 16, 31, 100 };
				for (int sc : oob_shifts)
				{
					emu_m128i s1 = emu_mm_slli_epi16(ones, sc);
					emu_m128i s2 = emu_mm_srli_epi16(ones, sc);
					if ((memcmp(&s1, &z, 16) != 0) || (memcmp(&s2, &z, 16) != 0))
						case_fail("simd/sse41_emu_exact: shift count %d did not return zero", sc);
				}
				emu_m128i s3 = emu_mm_srli_si128(ones, 16);
				emu_m128i s4 = emu_mm_srli_si128(ones, -1);
				if ((memcmp(&s3, &z, 16) != 0) || (memcmp(&s4, &z, 16) != 0))
					case_fail("simd/sse41_emu_exact: srli_si128 out-of-range did not return zero");

				// pmaddubsw positive & negative saturation + pmaddwd INT16_MIN wrap
				emu_m128i u255 = emu_mm_set1_epi8((char)-1);
				emu_m128i s127 = emu_mm_set1_epi8(127);
				emu_m128i sm128 = emu_mm_set1_epi8((char)-128);
				emu_m128i psat = emu_mm_maddubs_epi16(u255, s127);
				emu_m128i nsat = emu_mm_maddubs_epi16(u255, sm128);
				emu_m128i exp_psat = emu_mm_set1_epi16(32767);
				emu_m128i exp_nsat = emu_mm_set1_epi16(-32768);
				if ((memcmp(&psat, &exp_psat, 16) != 0) || (memcmp(&nsat, &exp_nsat, 16) != 0))
					case_fail("simd/sse41_emu_exact: maddubs_epi16 saturation check failed");
				emu_m128i min16 = emu_mm_set1_epi16(-32768);
				emu_m128i wwrap = emu_mm_madd_epi16(min16, min16);
				emu_m128i exp_wwrap = emu_mm_set1_epi32((int)0x80000000u);
				if (memcmp(&wwrap, &exp_wwrap, 16) != 0)
					case_fail("simd/sse41_emu_exact: madd_epi16 INT16_MIN wrap check failed");
			}

			bool ran_hw_sse41 = false;
#if BASISU_ASTCG_HAS_SSE41
			if (basisu::g_cpu_supports_sse41)
			{
				ran_hw_sse41 = true;
				uint32_t rng = 0x55E41E01u;
				auto next_u32 = [&]() -> uint32_t { rng = rng * 1664525u + 1013904223u; return rng; };

				auto eq_m128 = [&](const char* op, int iter, emu_m128 e, __m128 h, bool allow_nan_payload)
				{
					uint32_t eb[4], hb[4];
					float hf_arr[4];
					memcpy(eb, &e, 16);
					_mm_storeu_ps(hf_arr, h);
					memcpy(hb, hf_arr, 16);
					for (int i = 0; i < 4; i++)
					{
						if (eb[i] != hb[i])
						{
							if (allow_nan_payload)
							{
								float ef, hf;
								memcpy(&ef, &eb[i], 4);
								memcpy(&hf, &hb[i], 4);
								if (std::isnan(ef) && std::isnan(hf))
									continue;
							}
							case_fail("simd/sse41_emu_exact: %s mismatch iter=%d lane=%d (emu=0x%08x hw=0x%08x)", op, iter, i, eb[i], hb[i]);
							return;
						}
					}
				};
				auto eq_m128d = [&](const char* op, int iter, emu_m128d e, __m128d h, bool allow_nan_payload)
				{
					uint64_t eb[2], hb[2];
					double hd_arr[2];
					memcpy(eb, &e, 16);
					_mm_storeu_pd(hd_arr, h);
					memcpy(hb, hd_arr, 16);
					for (int i = 0; i < 2; i++)
					{
						if (eb[i] != hb[i])
						{
							if (allow_nan_payload)
							{
								double ed, hd;
								memcpy(&ed, &eb[i], 8);
								memcpy(&hd, &hb[i], 8);
								if (std::isnan(ed) && std::isnan(hd))
									continue;
							}
							case_fail("simd/sse41_emu_exact: %s mismatch iter=%d lane=%d (emu=0x%016llx hw=0x%016llx)",
								op, iter, i, (unsigned long long)eb[i], (unsigned long long)hb[i]);
							return;
						}
					}
				};
				auto eq_m128i = [&](const char* op, int iter, emu_m128i e, __m128i h)
				{
					uint8_t hb[16];
					_mm_storeu_si128((__m128i*)hb, h);
					if (memcmp(e.u8, hb, 16) != 0)
						case_fail("simd/sse41_emu_exact: %s mismatch iter=%d", op, iter);
				};

				// 1. Float32 (21 intrinsics + emu_transpose4_ps)
				eq_m128("setzero_ps", 0, emu_mm_setzero_ps(), _mm_setzero_ps(), false);
				for (int iter = 0; (iter < 128) && !case_failed(); iter++)
				{
					float fa[4], fb[4], fc[4], fd[4];
					for (int i = 0; i < 4; i++)
					{
						if (iter < 64)
						{
							fa[i] = f32_edges[(next_u32() >> 8) % num_f32_edges];
							fb[i] = f32_edges[(next_u32() >> 8) % num_f32_edges];
							fc[i] = f32_edges[(next_u32() >> 8) % num_f32_edges];
							fd[i] = f32_edges[(next_u32() >> 8) % num_f32_edges];
						}
						else
						{
							fa[i] = (float)((int32_t)(next_u32() & 0xFFFFu) - 32768) * 0.015625f;
							fb[i] = (float)((int32_t)(next_u32() & 0xFFFFu) - 32768) * 0.015625f;
							fc[i] = (float)((int32_t)(next_u32() & 0xFFFFu) - 32768) * 0.015625f;
							fd[i] = (float)((int32_t)(next_u32() & 0xFFFFu) - 32768) * 0.015625f;
						}
					}
					emu_m128 ea = emu_mm_loadu_ps(fa), eb = emu_mm_loadu_ps(fb), ec = emu_mm_loadu_ps(fc), ed = emu_mm_loadu_ps(fd);
					__m128 ha = _mm_loadu_ps(fa), hb = _mm_loadu_ps(fb), hc = _mm_loadu_ps(fc), hd = _mm_loadu_ps(fd);

					eq_m128("loadu_ps", iter, ea, ha, false);
					eq_m128("set1_ps", iter, emu_mm_set1_ps(fa[0]), _mm_set1_ps(fa[0]), false);
					eq_m128("set_ps", iter, emu_mm_set_ps(fa[3], fa[2], fa[1], fa[0]), _mm_set_ps(fa[3], fa[2], fa[1], fa[0]), false);

					float st_e[4], st_h[4];
					emu_mm_storeu_ps(st_e, ea);
					_mm_storeu_ps(st_h, ha);
					if (memcmp(st_e, st_h, 16) != 0) case_fail("simd/sse41_emu_exact: storeu_ps mismatch iter=%d", iter);
					const float cvt_e = emu_mm_cvtss_f32(ea), cvt_h = _mm_cvtss_f32(ha);
					if (memcmp(&cvt_e, &cvt_h, 4) != 0) case_fail("simd/sse41_emu_exact: cvtss_f32 mismatch iter=%d", iter);

					float fb_nz[4];
					for (int i = 0; i < 4; i++)
						fb_nz[i] = (fb[i] == 0.0f) ? 0.125f : fb[i];
					emu_m128 eb_nz = emu_mm_loadu_ps(fb_nz);
					__m128 hb_nz = _mm_loadu_ps(fb_nz);

					eq_m128("add_ps", iter, emu_mm_add_ps(ea, eb), _mm_add_ps(ha, hb), true);
					eq_m128("sub_ps", iter, emu_mm_sub_ps(ea, eb), _mm_sub_ps(ha, hb), true);
					eq_m128("mul_ps", iter, emu_mm_mul_ps(ea, eb), _mm_mul_ps(ha, hb), true);
					eq_m128("div_ps", iter, emu_mm_div_ps(ea, eb_nz), _mm_div_ps(ha, hb_nz), true);
					eq_m128("sqrt_ps", iter, emu_mm_sqrt_ps(ea), _mm_sqrt_ps(ha), true);
					eq_m128("add_ss", iter, emu_mm_add_ss(ea, eb), _mm_add_ss(ha, hb), true);
					eq_m128("min_ps", iter, emu_mm_min_ps(ea, eb), _mm_min_ps(ha, hb), false);
					eq_m128("max_ps", iter, emu_mm_max_ps(ea, eb), _mm_max_ps(ha, hb), false);
					eq_m128("min_ss", iter, emu_mm_min_ss(ea, eb), _mm_min_ss(ha, hb), false);
					eq_m128("max_ss", iter, emu_mm_max_ss(ea, eb), _mm_max_ss(ha, hb), false);
					eq_m128("cmpgt_ps", iter, emu_mm_cmpgt_ps(ea, eb), _mm_cmpgt_ps(ha, hb), false);
					eq_m128("blendv_ps", iter, emu_mm_blendv_ps(ea, eb, ec), _mm_blendv_ps(ha, hb, hc), false);
					eq_m128("movehdup_ps", iter, emu_mm_movehdup_ps(ea), _mm_movehdup_ps(ha), false);
					eq_m128("movehl_ps", iter, emu_mm_movehl_ps(ea, eb), _mm_movehl_ps(ha, hb), false);
					eq_m128("shuffle_ps(0x1B)", iter, emu_mm_shuffle_ps(ea, eb, 0x1B), _mm_shuffle_ps(ha, hb, 0x1B), false);
					eq_m128("shuffle_ps(0xE4)", iter, emu_mm_shuffle_ps(ea, eb, 0xE4), _mm_shuffle_ps(ha, hb, 0xE4), false);
					eq_m128("shuffle_ps(0x01)", iter, emu_mm_shuffle_ps(ea, eb, 0x01), _mm_shuffle_ps(ha, hb, 0x01), false);
					eq_m128("shuffle_ps(0xD2)", iter, emu_mm_shuffle_ps(ea, eb, 0xD2), _mm_shuffle_ps(ha, hb, 0xD2), false);

					emu_m128 te0 = ea, te1 = eb, te2 = ec, te3 = ed;
					__m128 th0 = ha, th1 = hb, th2 = hc, th3 = hd;
					emu_transpose4_ps(te0, te1, te2, te3);
					_MM_TRANSPOSE4_PS(th0, th1, th2, th3);
					eq_m128("transpose4_ps[0]", iter, te0, th0, false);
					eq_m128("transpose4_ps[1]", iter, te1, th1, false);
					eq_m128("transpose4_ps[2]", iter, te2, th2, false);
					eq_m128("transpose4_ps[3]", iter, te3, th3, false);

					// Casts & float->double conversion
					eq_m128i("castps_si128", iter, emu_mm_castps_si128(ea), _mm_castps_si128(ha));
					eq_m128d("cvtps_pd", iter, emu_mm_cvtps_pd(ea), _mm_cvtps_pd(ha), true);
				}

				// 2. Float64 (20 intrinsics)
				eq_m128d("setzero_pd", 0, emu_mm_setzero_pd(), _mm_setzero_pd(), false);
				for (int iter = 0; (iter < 128) && !case_failed(); iter++)
				{
					double da[2], db[2], dc[2];
					for (int i = 0; i < 2; i++)
					{
						if (iter < 64)
						{
							da[i] = f64_edges[(next_u32() >> 8) % num_f64_edges];
							db[i] = f64_edges[(next_u32() >> 8) % num_f64_edges];
							dc[i] = f64_edges[(next_u32() >> 8) % num_f64_edges];
						}
						else
						{
							da[i] = (double)((int32_t)(next_u32() & 0xFFFFu) - 32768) * 0.0078125;
							db[i] = (double)((int32_t)(next_u32() & 0xFFFFu) - 32768) * 0.0078125;
							dc[i] = (double)((int32_t)(next_u32() & 0xFFFFu) - 32768) * 0.0078125;
						}
					}
					emu_m128d ea = emu_mm_loadu_pd(da), eb = emu_mm_loadu_pd(db), ec = emu_mm_loadu_pd(dc);
					__m128d ha = _mm_loadu_pd(da), hb = _mm_loadu_pd(db), hc = _mm_loadu_pd(dc);

					eq_m128d("loadu_pd", iter, ea, ha, false);
					eq_m128d("set1_pd", iter, emu_mm_set1_pd(da[0]), _mm_set1_pd(da[0]), false);
					eq_m128d("set_pd", iter, emu_mm_set_pd(da[1], da[0]), _mm_set_pd(da[1], da[0]), false);

					double st_e[2], st_h[2];
					emu_mm_storeu_pd(st_e, ea);
					_mm_storeu_pd(st_h, ha);
					if (memcmp(st_e, st_h, 16) != 0) case_fail("simd/sse41_emu_exact: storeu_pd mismatch iter=%d", iter);
					const double cvt_e = emu_mm_cvtsd_f64(ea), cvt_h = _mm_cvtsd_f64(ha);
					if (memcmp(&cvt_e, &cvt_h, 8) != 0) case_fail("simd/sse41_emu_exact: cvtsd_f64 mismatch iter=%d", iter);

					double db_nz[2];
					for (int i = 0; i < 2; i++)
						db_nz[i] = (db[i] == 0.0) ? 0.125 : db[i];
					emu_m128d eb_nz = emu_mm_loadu_pd(db_nz);
					__m128d hb_nz = _mm_loadu_pd(db_nz);

					eq_m128d("add_pd", iter, emu_mm_add_pd(ea, eb), _mm_add_pd(ha, hb), true);
					eq_m128d("sub_pd", iter, emu_mm_sub_pd(ea, eb), _mm_sub_pd(ha, hb), true);
					eq_m128d("mul_pd", iter, emu_mm_mul_pd(ea, eb), _mm_mul_pd(ha, hb), true);
					eq_m128d("div_pd", iter, emu_mm_div_pd(ea, eb_nz), _mm_div_pd(ha, hb_nz), true);
					eq_m128d("add_sd", iter, emu_mm_add_sd(ea, eb), _mm_add_sd(ha, hb), true);
					eq_m128d("min_pd", iter, emu_mm_min_pd(ea, eb), _mm_min_pd(ha, hb), false);
					eq_m128d("max_pd", iter, emu_mm_max_pd(ea, eb), _mm_max_pd(ha, hb), false);
					eq_m128d("min_sd", iter, emu_mm_min_sd(ea, eb), _mm_min_sd(ha, hb), false);
					eq_m128d("max_sd", iter, emu_mm_max_sd(ea, eb), _mm_max_sd(ha, hb), false);
					eq_m128d("cmpgt_pd", iter, emu_mm_cmpgt_pd(ea, eb), _mm_cmpgt_pd(ha, hb), false);
					eq_m128d("cmpge_pd", iter, emu_mm_cmpge_pd(ea, eb), _mm_cmpge_pd(ha, hb), false);
					eq_m128d("cmple_pd", iter, emu_mm_cmple_pd(ea, eb), _mm_cmple_pd(ha, hb), false);
					eq_m128d("blendv_pd", iter, emu_mm_blendv_pd(ea, eb, ec), _mm_blendv_pd(ha, hb, hc), false);
					eq_m128d("unpackhi_pd", iter, emu_mm_unpackhi_pd(ea, eb), _mm_unpackhi_pd(ha, hb), false);
				}

				// 3. Integer (53 remaining intrinsics: casts/convs, set/load/store/extract, bitwise/cmp/minmax/movemask, arith, shifts/shuffles/unpacks)
				const uint8_t u8_edges[] = { 0x00, 0x01, 0x0F, 0x10, 0x7E, 0x7F, 0x80, 0x81, 0xFE, 0xFF };
				const uint32_t num_u8_edges = (uint32_t)(sizeof(u8_edges) / sizeof(u8_edges[0]));

				eq_m128i("setzero_si128", 0, emu_mm_setzero_si128(), _mm_setzero_si128());
				for (int iter = 0; (iter < 128) && !case_failed(); iter++)
				{
					uint8_t ba[16], bb[16];
					for (int i = 0; i < 16; i++)
					{
						if (iter < 48)
						{
							ba[i] = u8_edges[(next_u32() >> 8) % num_u8_edges];
							bb[i] = u8_edges[(next_u32() >> 8) % num_u8_edges];
						}
						else
						{
							ba[i] = (uint8_t)(next_u32() >> 24);
							bb[i] = (uint8_t)(next_u32() >> 24);
						}
					}
					if (iter == 0)
					{
						// Explicit INT16_MIN / INT32_MIN / 0xFF corner block
						const int16_t m16[8] = { -32768, 32767, -1, 0, 1, 255, 256, -256 };
						const int16_t n16[8] = { -32768, 32767, 32767, -32768, 127, -128, 127, -128 };
						memcpy(ba, m16, 16);
						memcpy(bb, n16, 16);
					}
					else if (iter == 1)
					{
						// Explicit pmaddubsw saturation + pshufb high-bit corner block
						for (int i = 0; i < 16; i++) { ba[i] = 0xFFu; bb[i] = (i < 8) ? (uint8_t)127 : (uint8_t)(int8_t)-128; }
					}

					emu_m128i ea = emu_mm_loadu_si128((const emu_m128i*)ba);
					emu_m128i eb = emu_mm_loadu_si128((const emu_m128i*)bb);
					__m128i ha = _mm_loadu_si128((const __m128i*)ba);
					__m128i hb = _mm_loadu_si128((const __m128i*)bb);

					eq_m128i("loadu_si128", iter, ea, ha);
					eq_m128i("loadl_epi64", iter, emu_mm_loadl_epi64((const emu_m128i*)ba), _mm_loadl_epi64((const __m128i*)ba));

					uint8_t st_e[16], st_h[16];
					emu_mm_storeu_si128((emu_m128i*)st_e, ea);
					_mm_storeu_si128((__m128i*)st_h, ha);
					if (memcmp(st_e, st_h, 16) != 0) case_fail("simd/sse41_emu_exact: storeu_si128 mismatch iter=%d", iter);

					memset(st_e, 0xAA, 16); memset(st_h, 0xAA, 16);
					emu_mm_storel_epi64((emu_m128i*)st_e, ea);
					_mm_storel_epi64((__m128i*)st_h, ha);
					if (memcmp(st_e, st_h, 16) != 0) case_fail("simd/sse41_emu_exact: storel_epi64 mismatch iter=%d", iter);

					// Unaligned (+1 byte offset) integer loadu/storeu/loadl/storel vs hardware SSE4.1
					uint8_t ba_u[18], st_eu[18], st_hu[18];
					ba_u[0] = 0x5Au; ba_u[17] = 0xA5u;
					memcpy(ba_u + 1, ba, 16);
					eq_m128i("loadu_si128(+1)", iter, emu_mm_loadu_si128((const emu_m128i*)(ba_u + 1)), _mm_loadu_si128((const __m128i*)(ba_u + 1)));
					eq_m128i("loadl_epi64(+1)", iter, emu_mm_loadl_epi64((const emu_m128i*)(ba_u + 1)), _mm_loadl_epi64((const __m128i*)(ba_u + 1)));
					memset(st_eu, 0xCC, sizeof(st_eu)); memset(st_hu, 0xCC, sizeof(st_hu));
					emu_mm_storeu_si128((emu_m128i*)(st_eu + 1), ea);
					_mm_storeu_si128((__m128i*)(st_hu + 1), ha);
					if (memcmp(st_eu, st_hu, sizeof(st_eu)) != 0) case_fail("simd/sse41_emu_exact: storeu_si128(+1) mismatch iter=%d", iter);
					memset(st_eu, 0xAA, sizeof(st_eu)); memset(st_hu, 0xAA, sizeof(st_hu));
					emu_mm_storel_epi64((emu_m128i*)(st_eu + 1), ea);
					_mm_storel_epi64((__m128i*)(st_hu + 1), ha);
					if (memcmp(st_eu, st_hu, sizeof(st_eu)) != 0) case_fail("simd/sse41_emu_exact: storel_epi64(+1) mismatch iter=%d", iter);

					// Set variants
					int16_t i16[8]; int32_t i32[4]; int64_t i64[2];
					memcpy(i16, ba, 16); memcpy(i32, ba, 16); memcpy(i64, ba, 16);
					eq_m128i("set1_epi8", iter, emu_mm_set1_epi8((char)ba[0]), _mm_set1_epi8((char)ba[0]));
					eq_m128i("set1_epi16", iter, emu_mm_set1_epi16(i16[0]), _mm_set1_epi16(i16[0]));
					eq_m128i("set1_epi32", iter, emu_mm_set1_epi32(i32[0]), _mm_set1_epi32(i32[0]));
					eq_m128i("set1_epi64x", iter, emu_mm_set1_epi64x((long long)i64[0]), _mm_set1_epi64x((long long)i64[0]));
					eq_m128i("set_epi16", iter,
						emu_mm_set_epi16(i16[7], i16[6], i16[5], i16[4], i16[3], i16[2], i16[1], i16[0]),
						_mm_set_epi16(i16[7], i16[6], i16[5], i16[4], i16[3], i16[2], i16[1], i16[0]));
					eq_m128i("set_epi32", iter,
						emu_mm_set_epi32(i32[3], i32[2], i32[1], i32[0]),
						_mm_set_epi32(i32[3], i32[2], i32[1], i32[0]));
					eq_m128i("setr_epi8", iter,
						emu_mm_setr_epi8((char)ba[0], (char)ba[1], (char)ba[2], (char)ba[3], (char)ba[4], (char)ba[5], (char)ba[6], (char)ba[7],
							(char)ba[8], (char)ba[9], (char)ba[10], (char)ba[11], (char)ba[12], (char)ba[13], (char)ba[14], (char)ba[15]),
						_mm_setr_epi8((char)ba[0], (char)ba[1], (char)ba[2], (char)ba[3], (char)ba[4], (char)ba[5], (char)ba[6], (char)ba[7],
							(char)ba[8], (char)ba[9], (char)ba[10], (char)ba[11], (char)ba[12], (char)ba[13], (char)ba[14], (char)ba[15]));
					eq_m128i("setr_epi16", iter,
						emu_mm_setr_epi16(i16[0], i16[1], i16[2], i16[3], i16[4], i16[5], i16[6], i16[7]),
						_mm_setr_epi16(i16[0], i16[1], i16[2], i16[3], i16[4], i16[5], i16[6], i16[7]));

					// Casts & conversions
					eq_m128("castsi128_ps", iter, emu_mm_castsi128_ps(ea), _mm_castsi128_ps(ha), false);
					eq_m128("cvtepi32_ps", iter, emu_mm_cvtepi32_ps(ea), _mm_cvtepi32_ps(ha), false);
					eq_m128i("cvtepu8_epi16", iter, emu_mm_cvtepu8_epi16(ea), _mm_cvtepu8_epi16(ha));
					eq_m128i("cvtepi16_epi32", iter, emu_mm_cvtepi16_epi32(ea), _mm_cvtepi16_epi32(ha));
					eq_m128i("cvtepu16_epi32", iter, emu_mm_cvtepu16_epi32(ea), _mm_cvtepu16_epi32(ha));
					if (emu_mm_cvtsi128_si32(ea) != _mm_cvtsi128_si32(ha))
						case_fail("simd/sse41_emu_exact: cvtsi128_si32 mismatch iter=%d", iter);

					// Extracts (all lanes)
					if ((emu_mm_extract_epi8(ea, 0) != _mm_extract_epi8(ha, 0)) ||
						(emu_mm_extract_epi8(ea, 7) != _mm_extract_epi8(ha, 7)) ||
						(emu_mm_extract_epi8(ea, 8) != _mm_extract_epi8(ha, 8)) ||
						(emu_mm_extract_epi8(ea, 15) != _mm_extract_epi8(ha, 15)))
						case_fail("simd/sse41_emu_exact: extract_epi8 mismatch iter=%d", iter);
					if ((emu_mm_extract_epi16(ea, 0) != _mm_extract_epi16(ha, 0)) ||
						(emu_mm_extract_epi16(ea, 3) != _mm_extract_epi16(ha, 3)) ||
						(emu_mm_extract_epi16(ea, 4) != _mm_extract_epi16(ha, 4)) ||
						(emu_mm_extract_epi16(ea, 7) != _mm_extract_epi16(ha, 7)))
						case_fail("simd/sse41_emu_exact: extract_epi16 mismatch iter=%d", iter);
					if ((emu_mm_extract_epi32(ea, 0) != _mm_extract_epi32(ha, 0)) ||
						(emu_mm_extract_epi32(ea, 1) != _mm_extract_epi32(ha, 1)) ||
						(emu_mm_extract_epi32(ea, 2) != _mm_extract_epi32(ha, 2)) ||
						(emu_mm_extract_epi32(ea, 3) != _mm_extract_epi32(ha, 3)))
						case_fail("simd/sse41_emu_exact: extract_epi32 mismatch iter=%d", iter);

					// Bitwise, compare, min/max, movemask
					eq_m128i("and_si128", iter, emu_mm_and_si128(ea, eb), _mm_and_si128(ha, hb));
					eq_m128i("or_si128", iter, emu_mm_or_si128(ea, eb), _mm_or_si128(ha, hb));
					eq_m128i("xor_si128", iter, emu_mm_xor_si128(ea, eb), _mm_xor_si128(ha, hb));
					eq_m128i("cmpeq_epi8", iter, emu_mm_cmpeq_epi8(ea, eb), _mm_cmpeq_epi8(ha, hb));
					eq_m128i("min_epu8", iter, emu_mm_min_epu8(ea, eb), _mm_min_epu8(ha, hb));
					eq_m128i("max_epu8", iter, emu_mm_max_epu8(ea, eb), _mm_max_epu8(ha, hb));
					eq_m128i("min_epu32", iter, emu_mm_min_epu32(ea, eb), _mm_min_epu32(ha, hb));
					if (emu_mm_movemask_epi8(ea) != _mm_movemask_epi8(ha))
						case_fail("simd/sse41_emu_exact: movemask_epi8 mismatch iter=%d", iter);

					// Arithmetic
					eq_m128i("add_epi8", iter, emu_mm_add_epi8(ea, eb), _mm_add_epi8(ha, hb));
					eq_m128i("sub_epi8", iter, emu_mm_sub_epi8(ea, eb), _mm_sub_epi8(ha, hb));
					eq_m128i("add_epi16", iter, emu_mm_add_epi16(ea, eb), _mm_add_epi16(ha, hb));
					eq_m128i("sub_epi16", iter, emu_mm_sub_epi16(ea, eb), _mm_sub_epi16(ha, hb));
					eq_m128i("mullo_epi16", iter, emu_mm_mullo_epi16(ea, eb), _mm_mullo_epi16(ha, hb));
					eq_m128i("add_epi32", iter, emu_mm_add_epi32(ea, eb), _mm_add_epi32(ha, hb));
					eq_m128i("sub_epi32", iter, emu_mm_sub_epi32(ea, eb), _mm_sub_epi32(ha, hb));
					eq_m128i("mullo_epi32", iter, emu_mm_mullo_epi32(ea, eb), _mm_mullo_epi32(ha, hb));
					eq_m128i("hadd_epi32", iter, emu_mm_hadd_epi32(ea, eb), _mm_hadd_epi32(ha, hb));
					eq_m128i("madd_epi16", iter, emu_mm_madd_epi16(ea, eb), _mm_madd_epi16(ha, hb));
					eq_m128i("maddubs_epi16", iter, emu_mm_maddubs_epi16(ea, eb), _mm_maddubs_epi16(ha, hb));
					eq_m128i("packus_epi16", iter, emu_mm_packus_epi16(ea, eb), _mm_packus_epi16(ha, hb));
					eq_m128i("sad_epu8", iter, emu_mm_sad_epu8(ea, eb), _mm_sad_epu8(ha, hb));

					// Shifts, shuffles & unpacks
					eq_m128i("slli_epi16(0)", iter, emu_mm_slli_epi16(ea, 0), _mm_slli_epi16(ha, 0));
					eq_m128i("slli_epi16(1)", iter, emu_mm_slli_epi16(ea, 1), _mm_slli_epi16(ha, 1));
					eq_m128i("slli_epi16(7)", iter, emu_mm_slli_epi16(ea, 7), _mm_slli_epi16(ha, 7));
					eq_m128i("slli_epi16(15)", iter, emu_mm_slli_epi16(ea, 15), _mm_slli_epi16(ha, 15));
					eq_m128i("slli_epi16(16)", iter, emu_mm_slli_epi16(ea, 16), _mm_slli_epi16(ha, 16));
					eq_m128i("slli_epi16(31)", iter, emu_mm_slli_epi16(ea, 31), _mm_slli_epi16(ha, 31));
					eq_m128i("srli_epi16(0)", iter, emu_mm_srli_epi16(ea, 0), _mm_srli_epi16(ha, 0));
					eq_m128i("srli_epi16(1)", iter, emu_mm_srli_epi16(ea, 1), _mm_srli_epi16(ha, 1));
					eq_m128i("srli_epi16(7)", iter, emu_mm_srli_epi16(ea, 7), _mm_srli_epi16(ha, 7));
					eq_m128i("srli_epi16(15)", iter, emu_mm_srli_epi16(ea, 15), _mm_srli_epi16(ha, 15));
					eq_m128i("srli_epi16(16)", iter, emu_mm_srli_epi16(ea, 16), _mm_srli_epi16(ha, 16));
					eq_m128i("srli_epi16(31)", iter, emu_mm_srli_epi16(ea, 31), _mm_srli_epi16(ha, 31));
					eq_m128i("srli_si128(0)", iter, emu_mm_srli_si128(ea, 0), _mm_srli_si128(ha, 0));
					eq_m128i("srli_si128(1)", iter, emu_mm_srli_si128(ea, 1), _mm_srli_si128(ha, 1));
					eq_m128i("srli_si128(7)", iter, emu_mm_srli_si128(ea, 7), _mm_srli_si128(ha, 7));
					eq_m128i("srli_si128(8)", iter, emu_mm_srli_si128(ea, 8), _mm_srli_si128(ha, 8));
					eq_m128i("srli_si128(15)", iter, emu_mm_srli_si128(ea, 15), _mm_srli_si128(ha, 15));
					eq_m128i("srli_si128(16)", iter, emu_mm_srli_si128(ea, 16), _mm_srli_si128(ha, 16));
					eq_m128i("srli_si128(31)", iter, emu_mm_srli_si128(ea, 31), _mm_srli_si128(ha, 31));
					eq_m128i("shuffle_epi8", iter, emu_mm_shuffle_epi8(ea, eb), _mm_shuffle_epi8(ha, hb));
					eq_m128i("shuffle_epi32(0x4E)", iter, emu_mm_shuffle_epi32(ea, 0x4E), _mm_shuffle_epi32(ha, 0x4E));
					eq_m128i("shuffle_epi32(0xB1)", iter, emu_mm_shuffle_epi32(ea, 0xB1), _mm_shuffle_epi32(ha, 0xB1));
					eq_m128i("shuffle_epi32(0x1B)", iter, emu_mm_shuffle_epi32(ea, 0x1B), _mm_shuffle_epi32(ha, 0x1B));
					eq_m128i("shuffle_epi32(0x00)", iter, emu_mm_shuffle_epi32(ea, 0x00), _mm_shuffle_epi32(ha, 0x00));
					eq_m128i("shuffle_epi32(0xAA)", iter, emu_mm_shuffle_epi32(ea, 0xAA), _mm_shuffle_epi32(ha, 0xAA));
					eq_m128i("unpacklo_epi8", iter, emu_mm_unpacklo_epi8(ea, eb), _mm_unpacklo_epi8(ha, hb));
					eq_m128i("unpacklo_epi16", iter, emu_mm_unpacklo_epi16(ea, eb), _mm_unpacklo_epi16(ha, hb));
					eq_m128i("unpackhi_epi16", iter, emu_mm_unpackhi_epi16(ea, eb), _mm_unpackhi_epi16(ha, hb));
					eq_m128i("unpacklo_epi32", iter, emu_mm_unpacklo_epi32(ea, eb), _mm_unpacklo_epi32(ha, hb));
					eq_m128i("unpackhi_epi32", iter, emu_mm_unpackhi_epi32(ea, eb), _mm_unpackhi_epi32(ha, hb));
				}
			}
#endif
			vlog("  sse41_emu_exact: hw_sse41_compare=%s\n", ran_hw_sse41 ? "RAN (96 intrinsics + transpose4)" : "SKIPPED (portable edge checks only)");
			case_end();
		}

		// simd/astcg_optin_backends: verifies deterministic-by-default 4-wide astcg in basis_compressor
		// (default x64/ARM64/WASM SIMD == -no_simd 4-wide scalar_emu to 0 bytes), plus opt-in AVX2 and
		// opt-in fast 1-wide scalar backends succeed and produce valid decodable KTX2 files.
		if (case_begin("simd/astcg_optin_backends"))
		{
			struct simd_flag_guard
			{
				bool m_saved;
				simd_flag_guard() : m_saved(basisu::g_use_simd_if_available) {}
				~simd_flag_guard() { basisu::g_use_simd_if_available = m_saved; }
			} guard;

			// Build a deterministic 24x24 RGBA image with gradients, edges, and varied alpha
			basisu::image img(24, 24);
			for (uint32_t y = 0; y < 24u; y++)
				for (uint32_t x = 0; x < 24u; x++)
				{
					const uint8_t r = (uint8_t)((x * 11u + y * 5u) & 255u);
					const uint8_t g = (uint8_t)((x * 3u + y * 13u + 40u) & 255u);
					const uint8_t b = (uint8_t)(((x ^ y) * 17u) & 255u);
					const uint8_t a = (x < 12u) ? 255u : (uint8_t)(64u + ((x + y) * 7u) % 192u);
					img(x, y).set(r, g, b, a);
				}

			auto encode_astcg_fmt = [&](basist::basis_tex_format fmt, bool simd_on, bool allow_non_deterministic, bytes& out_ktx2) -> bool
			{
				basisu::g_use_simd_if_available = simd_on;
				basisu::job_pool jp(1);
				basisu::basis_compressor_params params;
				params.m_pJob_pool = &jp;
				params.m_source_images.push_back(img);
				params.set_format_mode(fmt);
				params.m_xuastc_ldr_effort_level = 2;
				params.m_allow_non_deterministic = allow_non_deterministic;
				params.m_create_ktx2_file = true;
				params.m_status_output = false;
				params.m_debug = false;
				params.m_compute_stats = false;
				params.m_multithreading = false;

				basisu::basis_compressor comp;
				if (!comp.init(params) || (comp.process() != basisu::basis_compressor::cECSuccess))
					return false;
				out_ktx2 = comp.get_output_ktx2_file();
				if (out_ktx2.empty())
					return false;
				ktx2_transcoder k;
				if (!k.init(out_ktx2.data(), out_ktx2.size_u32()) || !k.start_transcoding())
					return false;
				bytes rgba(24u * 24u * 4u);
				return k.transcode_image_level(0, 0, 0, rgba.data(), 24u * 24u, transcoder_texture_format::cTFRGBA32);
			};

			// Check resolve_simd_isa defaults, opt-in selection & explicit-request symmetry (P2-2)
			basisu::g_use_simd_if_available = true;
			const basisu::astcg::simd_isa def_isa = basisu::astcg::resolve_simd_isa(basisu::astcg::cSimdISAAuto, false);
			if ((def_isa == basisu::astcg::cSimdISAAVX2) || (def_isa == basisu::astcg::cSimdISAScalar1x))
				case_fail("simd/astcg_optin_backends: default Auto ISA picked non-4-wide %s", basisu::astcg::get_simd_isa_name(def_isa));
			// Explicit cSimdISAScalarEmu and cSimdISAScalar1x always honor the explicit request regardless of allow_non_deterministic.
			if ((basisu::astcg::resolve_simd_isa(basisu::astcg::cSimdISAScalarEmu, false) != basisu::astcg::cSimdISAScalarEmu) ||
				(basisu::astcg::resolve_simd_isa(basisu::astcg::cSimdISAScalarEmu, true) != basisu::astcg::cSimdISAScalarEmu) ||
				(basisu::astcg::resolve_simd_isa(basisu::astcg::cSimdISAScalar1x, false) != basisu::astcg::cSimdISAScalar1x) ||
				(basisu::astcg::resolve_simd_isa(basisu::astcg::cSimdISAScalar1x, true) != basisu::astcg::cSimdISAScalar1x))
				case_fail("simd/astcg_optin_backends: explicit scalar ISA request was overridden by allow_non_deterministic");
			if (basisu::astcg::is_simd_isa_supported(basisu::astcg::cSimdISASSE41))
			{
				if (basisu::astcg::resolve_simd_isa(basisu::astcg::cSimdISASSE41, true) != basisu::astcg::cSimdISASSE41)
					case_fail("simd/astcg_optin_backends: explicit cSimdISASSE41 was overridden by allow_non_deterministic");
			}
			// With SIMD enabled and allow_non_deterministic=true:
			//   - AVX2 CPUs upgrade to AVX2
			//   - non-AVX2 SIMD CPUs (SSE4.1-only / NEON / WASM SIMD128) stay on hardware 4-wide SIMD (never downgrade to scalar!)
			//   - pure-scalar builds (def_isa == cSimdISAScalarEmu) upgrade to cSimdISAScalar1x
			const basisu::astcg::simd_isa expect_nondet_simd =
				(basisu::astcg::is_simd_isa_supported(basisu::astcg::cSimdISAAVX2) && basisu::g_cpu_supports_sse41 && basisu::g_cpu_supports_avx2)
					? basisu::astcg::cSimdISAAVX2
					: ((def_isa != basisu::astcg::cSimdISAScalarEmu) ? def_isa : basisu::astcg::cSimdISAScalar1x);
			{
				const basisu::astcg::simd_isa got_nondet_simd = basisu::astcg::resolve_simd_isa(basisu::astcg::cSimdISAAuto, true);
				if (got_nondet_simd != expect_nondet_simd)
					case_fail("simd/astcg_optin_backends: SIMD-ON allow_non_deterministic resolved to %s (expected %s)",
						basisu::astcg::get_simd_isa_name(got_nondet_simd), basisu::astcg::get_simd_isa_name(expect_nondet_simd));
			}
			// With -no_simd (g_use_simd_if_available=false):
			//   - allow_non_deterministic=false -> cSimdISAScalarEmu
			//   - allow_non_deterministic=true  -> cSimdISAScalar1x (-no_simd strictly beats AVX2!)
			basisu::g_use_simd_if_available = false;
			if (basisu::astcg::resolve_simd_isa(basisu::astcg::cSimdISAAuto, false) != basisu::astcg::cSimdISAScalarEmu)
				case_fail("simd/astcg_optin_backends: -no_simd default did not resolve to scalar_emu");
			if (basisu::astcg::resolve_simd_isa(basisu::astcg::cSimdISAAuto, true) != basisu::astcg::cSimdISAScalar1x)
				case_fail("simd/astcg_optin_backends: -no_simd allow_non_deterministic did not resolve to scalar_1x");

#if BASISU_ASTCG_ENABLE_SELF_TESTS
			auto verify_dispatch = [&](const char* pFmtName, const char* pMode, basisu::astcg::simd_isa expected_isa)
			{
				const uint64_t expected_hits = basisu::astcg::get_simd_dispatch_count(expected_isa);
				if (expected_hits == 0)
					case_fail("simd/astcg_optin_backends (%s, %s): expected backend %s had 0 dispatch hits",
						pFmtName, pMode, basisu::astcg::get_simd_isa_name(expected_isa));
				for (uint32_t k = 0; k < (uint32_t)basisu::astcg::cSimdISACount; k++)
				{
					const basisu::astcg::simd_isa isa = (basisu::astcg::simd_isa)k;
					if (isa == expected_isa)
						continue;
					const uint64_t unexpected_hits = basisu::astcg::get_simd_dispatch_count(isa);
					if (unexpected_hits != 0)
						case_fail("simd/astcg_optin_backends (%s, %s): unintended backend %s had %llu dispatch hits (expected only %s)",
							pFmtName, pMode, basisu::astcg::get_simd_isa_name(isa), (unsigned long long)unexpected_hits,
							basisu::astcg::get_simd_isa_name(expected_isa));
				}
				vlog("    dispatch (%s, %s): %s=%llu (all others 0)\n",
					pFmtName, pMode, basisu::astcg::get_simd_isa_name(expected_isa), (unsigned long long)expected_hits);
			};
#endif

			const basist::basis_tex_format fmts[2] = { basist::basis_tex_format::cXUASTC_LDR_6x6, basist::basis_tex_format::cASTC_LDR_6x6 };
			const char* fmt_names[2] = { "XUASTC_LDR_6x6", "ASTC_LDR_6x6" };
			for (int fi = 0; (fi < 2) && !case_failed(); fi++)
			{
				bytes ktx_def_simd, ktx_def_nosimd, ktx_nondet_simd, ktx_nondet_nosimd;

#if BASISU_ASTCG_ENABLE_SELF_TESTS
				basisu::astcg::reset_simd_dispatch_counts();
#endif
				if (!encode_astcg_fmt(fmts[fi], true, false, ktx_def_simd))
					case_fail("simd/astcg_optin_backends (%s): default SIMD encode/transcode failed", fmt_names[fi]);
#if BASISU_ASTCG_ENABLE_SELF_TESTS
				else
					verify_dispatch(fmt_names[fi], "default_simd", def_isa);
				basisu::astcg::reset_simd_dispatch_counts();
#endif
				if (!encode_astcg_fmt(fmts[fi], false, false, ktx_def_nosimd))
					case_fail("simd/astcg_optin_backends (%s): default -no_simd (scalar_emu) encode/transcode failed", fmt_names[fi]);
#if BASISU_ASTCG_ENABLE_SELF_TESTS
				else
					verify_dispatch(fmt_names[fi], "default_nosimd", basisu::astcg::cSimdISAScalarEmu);
#endif
				if (!case_failed() && !same(ktx_def_simd, ktx_def_nosimd))
					case_fail("simd/astcg_optin_backends (%s): default SIMD (%zu B) != -no_simd scalar_emu (%zu B)!",
						fmt_names[fi], ktx_def_simd.size(), ktx_def_nosimd.size());

#if BASISU_ASTCG_ENABLE_SELF_TESTS
				basisu::astcg::reset_simd_dispatch_counts();
#endif
				if (!encode_astcg_fmt(fmts[fi], true, true, ktx_nondet_simd))
					case_fail("simd/astcg_optin_backends (%s): opt-in non-deterministic SIMD encode/transcode failed", fmt_names[fi]);
#if BASISU_ASTCG_ENABLE_SELF_TESTS
				else
					verify_dispatch(fmt_names[fi], "nondet_simd", expect_nondet_simd);
				basisu::astcg::reset_simd_dispatch_counts();
#endif
				if (!encode_astcg_fmt(fmts[fi], false, true, ktx_nondet_nosimd))
					case_fail("simd/astcg_optin_backends (%s): opt-in non-deterministic -no_simd (scalar_1x) encode/transcode failed", fmt_names[fi]);
#if BASISU_ASTCG_ENABLE_SELF_TESTS
				else
					verify_dispatch(fmt_names[fi], "nondet_nosimd", basisu::astcg::cSimdISAScalar1x);
#endif

				vlog("  astcg_optin_backends (%s): def_isa=%s, def==nosimd=%zuB, nondet_simd=%zuB, nondet_nosimd=%zuB\n",
					fmt_names[fi], basisu::astcg::get_simd_isa_name(def_isa), ktx_def_simd.size(), ktx_nondet_simd.size(), ktx_nondet_nosimd.size());
			}
			case_end();
		}
	}

	void check_locale()
	{
		if (!group_enabled("locale"))
			return;

		locale_restorer restore;
		setlocale(LC_ALL, "C");

		const bytes base = lc_encode(8, 8);
		if ((base.size() < 80) || lc_rd64(base, 72))
		{
			setup_fail("locale: the 8x8 UASTC LDR 4x4 KTX2 encode failed, or the file has an SGD");
			return;
		}

		// The "C" locale's "%f"/"%g" texts and (float)atof() values (the reference), made before switching locales.
		std::vector<float> vals = { 0.0f, 1.0f, 2.5f, 80.0f, 100.0f, 0.000001f, 0.1f, 1.0f / 3.0f, 12345.678f, 65504.0f, 1e6f, 1e-5f, 123456789.0f,
			0.0000004f, 0.0000005f, 99.9999995f };
		{
			std::mt19937 rng(g_opts.m_seed ^ 0x10CA1Eu);
			std::uniform_real_distribution<float> dist(0.0f, 65504.0f);
			const uint32_t n = g_opts.full() ? 200000u : 20000u;
			for (uint32_t i = 0; i < n; i++)
			{
				const float v = dist(rng);
				vals.push_back(v);
			}
			for (uint32_t i = 0; i < n / 10; i++)		// small values too
			{
				const float v = dist(rng) / 65504.0f;
				vals.push_back(v);
			}
		}
		std::vector<std::string> c_f, c_g;
		std::vector<float> c_atof_f, c_atof_g;
		for (float v : vals)
		{
			c_f.push_back(basisu::fmt_string("{}", v));
			c_g.push_back(basisu::fmt_string("{g}", v));
			c_atof_f.push_back((float)atof(c_f.back().c_str()));
			c_atof_g.push_back((float)atof(c_g.back().c_str()));
		}

		// Reference JSON from the "C" locale before switching locales.
		basisu::astc_ldr::xuastc_ldr_rdo_tuning ref_tuning;
		ref_tuning.m_lambda_scale = 0.6f;
		ref_tuning.m_seam_weight = 1.25f;
		ref_tuning.m_mask_lo = 0.05f;
		const std::string ref_rdo_json = ref_tuning.get_json();

		for (uint32_t pass = 0; pass < 2; pass++)
		{
			const char* pLoc = pass ? "comma" : "C";
			if (pass)
			{
				const char* pComma = locale_set_comma();
				if (!pComma)
				{
					if (case_begin("locale/comma/available"))
					{
						case_skip("no comma decimal locale installed (tried de-DE, de_DE.UTF-8, de_DE.utf8, de_DE, German_Germany.1252, German, fr-FR, fr_FR.UTF-8, fr_FR.utf8, fr_FR, French_France.1252)");
						case_end();
					}
					break;
				}
				char comma_probe[32] = {};
				snprintf(comma_probe, sizeof(comma_probe), "%.1f", 1.5);
				vlog("locale: comma decimal locale \"%s\" (snprintf(\"%%.1f\", 1.5) = \"%s\", atof(\"2.5\") = %g)\n", pComma, comma_probe, atof("2.5"));
			}
			else
				setlocale(LC_ALL, "C");

			for (const locale_read_case& rc : locale_read_cases())
			{
				if (!case_begin("locale/%s/ktx2_read/%s", pLoc, rc.m_pName))
					continue;
				std::string v = rc.m_text;
				if (rc.m_nul)
					v.push_back('\0');
				const bytes f = kv_rebuild(base, kv_make({ { "LDRUpconversionMultiplier", v } }));
				ktx2_transcoder t;
				if (f.size() < 80)
					case_fail("couldn't build the file");
				else if (!t.init(f.data(), f.size_u32()))
					case_fail("init() rejected the file");
				else
				{
					const float m = t.get_ldr_hdr_upconversion_nit_multiplier();
					if (memcmp(&m, &rc.m_expect, sizeof(float)) != 0)
						case_fail("LDRUpconversionMultiplier \"%s\": get_ldr_hdr_upconversion_nit_multiplier() = %.9g, expected %.9g",
							(rc.m_text.size() > 60) ? "<long>" : locale_printable(rc.m_text).c_str(), m, rc.m_expect);
				}
				case_end();
			}

			locale_helper_cases(pLoc, vals, c_f, c_g, c_atof_f, c_atof_g);
			locale_library_cases(pLoc, ref_rdo_json);

			if (case_begin("locale/%s/write", pLoc))
			{
				std::string kv, bv, err;
				float rd = -1.0f;
				if (!locale_encode_upconverted(2.5f, kv, bv, rd, err))
					case_fail("%s", err.c_str());
				else
				{
					// The value's NUL terminator (plus the one the readers append in memory) are dropped.
					while (kv.size() && (!kv.back()))
						kv.pop_back();
					while (bv.size() && (!bv.back()))
						bv.pop_back();
					if (kv != "2.500000")
						case_fail("the KTX2 LDRUpconversionMultiplier value is \"%s\", expected \"2.500000\"", locale_printable(kv).c_str());
					if (bv != "2.5")
						case_fail("the .basis LDRUpconversionMultiplier value is \"%s\", expected \"2.5\"", locale_printable(bv).c_str());
					if (rd != 2.5f)
						case_fail("the KTX2 file reads back %.9g, expected 2.5", rd);
				}
				case_end();
			}
		}

		// Turkish locale pass (exercises Turkish 'I'/'i' LC_CTYPE and comma decimal LC_NUMERIC when installed).
		{
			const char* pTr = locale_set_turkish();
			if (!pTr)
			{
				if (case_begin("locale/turkish/available"))
				{
					case_skip("no Turkish locale installed");
					case_end();
				}
			}
			else
			{
				const int tr_lower_I = tolower((unsigned char)'I');
				char tr_probe[32] = {};
				snprintf(tr_probe, sizeof(tr_probe), "%.1f", 1.5);
				vlog("locale: Turkish locale \"%s\" (tolower('I') = 0x%02X, snprintf(\"%%.1f\", 1.5) = \"%s\")\n", pTr, tr_lower_I, tr_probe);
				locale_library_cases("turkish", ref_rdo_json);
			}
		}
	}
} // namespace at
