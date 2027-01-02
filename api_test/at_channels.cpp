// File: at_channels.cpp - basisu_api_test group "channels": channel0/channel1 (the source channel of each output channel of BC4, BC5, EAC R11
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

// and EAC RG11) for the Basis-family .basis/.ktx2 codecs (ETC1S, UASTC LDR 4x4, XUASTC LDR, ASTC LDR, XUBC7), basisu v3.0 rules:
// - defaults (-1): BC4/R11 R (A for a file with alpha with cDecodeFlagsTranscodeAlphaDataToOpaqueFormats); BC5/RG11 R,A if the FILE has
//   alpha (KTX2 DFD / .basis header / ETC1S alpha slices), else R,G. Defaults never fail.
// - explicit 0-3 win (also over the flag), for every codec incl. ETC1S (0-2: its color slice, 3: its alpha slice);
// - channel 3 from ETC1S without alpha slices: a quiet false (no caller error, nothing written);
// - values outside -1..3 for those 4 targets: a caller error (other targets ignore the values).
// DDS and standard BC KTX2 sources aren't covered here (their channel rules are unchanged).
#include "api_test.h"
#include "../encoder/basisu_tex_pack_containers.h"
#include <math.h>

using namespace basist;

namespace at
{
	static const transcoder_texture_format BC4 = transcoder_texture_format::cTFBC4_R, BC5 = transcoder_texture_format::cTFBC5_RG;
	static const transcoder_texture_format R11 = transcoder_texture_format::cTFETC2_EAC_R11, RG11 = transcoder_texture_format::cTFETC2_EAC_RG11;
	static const transcoder_texture_format RGBA32 = transcoder_texture_format::cTFRGBA32;
	static const transcoder_texture_format g_chan_fmts[4] = { BC4, R11, BC5, RG11 };

	static bool two_chan(transcoder_texture_format fmt) { return (fmt == BC5) || (fmt == RG11); }
	static bool basis_family_ldr(const input& in) { return (in.m_kind != container::cDDS) && (!in.m_hdr) && (!basis_tex_format_is_bc(in.m_fmt)); }

	// The FILE-level has-alpha flag the transcoders resolve the BC5/RG11 default with: KTX2 DFD, or the .basis header.
	static bool file_has_alpha(const input& in)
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

	// The resolved source channel of output channel i (0, 1) of fmt with the explicit value c (-1 = auto (the default)) and the flag set.
	static int resolve(transcoder_texture_format fmt, int i, int c, bool alpha, bool flag)
	{
		if (c >= 0)
			return c;
		if (i == 0)
			return ((!two_chan(fmt)) && (alpha) && (flag)) ? 3 : 0;
		return alpha ? 3 : 1;
	}

	static double chan_psnr(const basisu::image& a, uint32_t ca, const basisu::image& b, uint32_t cb)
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

	static bool decode(transcoder_texture_format fmt, const bytes& out, uint32_t w, uint32_t h, basisu::image& img)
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

	// The caller-error records of one out of range channel value through API a (Debug builds; Release: none): the C API checks it itself;
	// .basis/KTX2: the ETC1S transcode_image() or the other codecs' low-level transcode_slice().
	static void expect_range_misuse(api a)
	{
		if ((a == api::cCAPI) || (a == api::cCAPIState))
			expect_caller_error("basisu_wasm_transcoder_api.cpp", "bt_ktx2_transcode_image_level");
		else
			expect_caller_error("basisu_transcoder.cpp", "transcode_image|transcode_slice");
	}

	// ---- The channel files: encoded here, opaque, with alpha and -force_alpha with all-255 alpha (plus, --full, an rrrg
	// swizzle with all-255 G), so every codec has both kinds. 40x24 with mips (1x1 included).
	enum class chan_kind { cOpaque, cAlpha, cForceAlpha, cRRRG255 };
	static const char* kind_name(chan_kind k)
	{
		switch (k) { case chan_kind::cOpaque: return "opaque"; case chan_kind::cAlpha: return "alpha"; case chan_kind::cForceAlpha: return "force_alpha"; default: return "rrrg255"; }
	}

	static bool encode_chan_file(basis_tex_format fmt, chan_kind kind, bytes& basis_file, bytes& ktx2_file)
	{
		const uint32_t w = 40, h = 24;
		basisu::image img(w, h);
		uint32_t s = 0x2545F491u ^ ((uint32_t)fmt * 0x9E3779B9u);
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++)
			{
				s ^= s << 13; s ^= s >> 17; s ^= s << 5;
				const int n = (int)(s % 17) - 8;
				const int r = (int)((x * 255) / (w - 1)), g = (int)((y * 255) / (h - 1)), b = (int)(((x + y) * 255) / (w + h - 2));
				const int a = (int)(40 + ((x * 3 + y * 5) % 200));
				auto c255 = [](int v) { return (v < 0) ? 0 : ((v > 255) ? 255 : v); };
				img(x, y).set(c255(r + n), (kind == chan_kind::cRRRG255) ? 255 : c255(255 - g + n), c255(b - n), (kind == chan_kind::cAlpha) ? c255(a + n) : 255);
			}

		basisu::basis_compressor_params params;
		params.set_format_mode_and_quality_effort(fmt, (fmt == basis_tex_format::cETC1S) ? 75 : -1, 2);
		params.set_srgb_options(false);
		params.m_status_output = false;
		params.m_create_ktx2_file = true;
		params.m_mip_gen = true;
		params.m_tex_type = cBASISTexType2D;
		params.m_force_alpha = (kind == chan_kind::cForceAlpha);
		if (kind == chan_kind::cRRRG255)
		{
			params.m_swizzle[0] = 0; params.m_swizzle[1] = 0; params.m_swizzle[2] = 0; params.m_swizzle[3] = 1;
		}
		basisu::job_pool jp(1);
		params.m_pJob_pool = &jp;
		params.m_multithreading = false;
		params.m_source_images.push_back(img);

		basisu::basis_compressor comp;
		if ((!comp.init(params)) || (comp.process() != basisu::basis_compressor::cECSuccess))
			return false;
		basis_file = comp.get_output_basis_file();
		ktx2_file = comp.get_output_ktx2_file();
		return basis_file.size() && ktx2_file.size();
	}

	struct chan_file
	{
		input m_basis, m_ktx2;
		chan_kind m_kind;
	};

	static void make_chan_files(std::vector<chan_file>& files)
	{
		static const basis_tex_format s_fmts[] = { basis_tex_format::cETC1S, basis_tex_format::cUASTC_LDR_4x4, basis_tex_format::cXUASTC_LDR_4x4,
			basis_tex_format::cXUASTC_LDR_10x8, basis_tex_format::cASTC_LDR_4x4, basis_tex_format::cXUBC7 };
		static const chan_kind s_kinds[] = { chan_kind::cOpaque, chan_kind::cAlpha, chan_kind::cForceAlpha, chan_kind::cRRRG255 };
		for (basis_tex_format fmt : s_fmts)
			for (chan_kind kind : s_kinds)
			{
				if ((!g_opts.full()) && (kind == chan_kind::cRRRG255))
					continue;
				chan_file f;
				f.m_kind = kind;
				if ((!g_opts.m_list) && (!encode_chan_file(fmt, kind, f.m_basis.m_data, f.m_ktx2.m_data)))
				{
					setup_fail("channels: encoding %s %s failed", basis_get_tex_format_name(fmt), kind_name(kind));
					continue;
				}
				const std::string base = std::string("chan_") + basis_get_tex_format_name(fmt) + "_" + kind_name(kind);
				for (input* pIn : { &f.m_basis, &f.m_ktx2 })
				{
					pIn->m_kind = (pIn == &f.m_basis) ? container::cBasis : container::cKTX2;
					pIn->m_name = base + ((pIn == &f.m_basis) ? ".basis" : ".ktx2");
					pIn->m_content = base;
					pIn->m_fmt = fmt;
				}
				files.push_back(std::move(f));
			}
	}

	// One level (layer 0, face 0) of the 4 channel targets through every API of the file, every pair, flags 0 and (BC4/R11) the flag.
	// Returns false only when the case was filtered out by --case/--filter (leaving *pOutputs untouched).
	static bool check_chan_matrix(const input& in, chan_kind kind, std::vector<bytes>* pOutputs)
	{
		if (!case_begin("channels/%s/matrix", in.m_name.c_str()))
			return false;
		opened o(in);
		if (!o.ok())
		{
			case_fail("open failed");
			case_end();
			return true;
		}
		const bool etc1s = (in.m_fmt == basis_tex_format::cETC1S);
		const bool alpha = file_has_alpha(in);
		const bool expect_alpha = (kind != chan_kind::cOpaque);
		if (alpha != expect_alpha)
			case_fail("the file's has-alpha flag is %d, expected %d (step 0: .basis and KTX2 record has-alpha from the same source)", alpha, expect_alpha);

		for (uint32_t level = 0; level < o.levels(); level++)
		{
			uint32_t w = 0, h = 0;
			o.dims(level, 0, 0, w, h);
			xcode rx;
			rx.m_level = level;
			bytes ref_bytes;
			basisu::image ref;
			if ((!run(o, o.apis()[0], rx, out_units(RGBA32, w, h), ref_bytes)) || (!decode(RGBA32, ref_bytes, w, h, ref)))
			{
				case_fail("level %u: RGBA32 reference failed", level);
				continue;
			}

			for (transcoder_texture_format fmt : g_chan_fmts)
			{
				if (!o.supported(fmt))
					continue;
				const bool two = two_chan(fmt);
				for (uint32_t flag_iter = 0; flag_iter < (two ? 1U : 2U); flag_iter++)
				{
					const bool flag = (flag_iter != 0);
					for (int c0 = -1; c0 <= 3; c0++)
						for (int c1 = -1; c1 <= (two ? 3 : -1); c1++)
						{
							const int e0 = resolve(fmt, 0, c0, alpha, flag), e1 = two ? resolve(fmt, 1, c1, alpha, flag) : -1;
							const bool expect_ok = !((etc1s) && (!alpha) && ((e0 == 3) || (e1 == 3)));
							if ((c0 < 0) && (c1 < 0) && (!expect_ok))
								case_fail("internal: a default resolved to an unavailable channel");	// defaults never fail
							bytes first;
							for (api a : o.apis())
							{
								xcode x;
								x.m_level = level;
								x.m_fmt = fmt;
								x.m_flags = flag ? (uint32_t)cDecodeFlagsTranscodeAlphaDataToOpaqueFormats : 0U;
								x.m_c0 = c0;
								x.m_c1 = c1;
								guarded g;
								const uint32_t units = out_units(fmt, w, h);
								g.init((size_t)units * unit_bytes(fmt), 0xCD);
								const bool ok = o.transcode(a, x, g.data(), units);
								if (ok != expect_ok)
								{
									case_fail("level %u %s flag %d (%d,%d) via %s: returned %d, expected %d", level, fmt_name(fmt), flag, c0, c1, api_name(a), ok, expect_ok);
									continue;
								}
								if (!ok)
								{
									// ETC1S channel 3 without alpha slices: a quiet false, checked before anything is written.
									if (!g.untouched())
										case_fail("level %u %s (%d,%d) via %s: the failed transcode wrote to the output", level, fmt_name(fmt), c0, c1, api_name(a));
									continue;
								}
								if (!g.guard_ok())
									case_fail("level %u %s (%d,%d) via %s: transcode wrote past the output buffer", level, fmt_name(fmt), c0, c1, api_name(a));
								const bytes out = g.payload();
								if (!first.size())
								{
									first = out;
									basisu::image img;
									if (!decode(fmt, out, w, h, img))
										case_fail("level %u %s (%d,%d): decode failed", level, fmt_name(fmt), c0, c1);
									else if ((w >= 10) && (h >= 6))	// tiny mips: too few texels for a stable PSNR (their bytes are still checked)
									{
										const double p0 = chan_psnr(img, 0, ref, e0), p1 = two ? chan_psnr(img, 1, ref, e1) : 99.0;
										if ((p0 < 28.0) || (p1 < 28.0))
											case_fail("level %u %s flag %d (%d,%d): the output doesn't hold source channels %d,%d (PSNR %.2f / %.2f dB vs the RGBA32 decode, floor 28 dB on levels of at least 10x6)",
												level, fmt_name(fmt), flag, c0, c1, e0, e1, p0, p1);
									}
									if (pOutputs)
										pOutputs->push_back(out);
								}
								else if (!same(first, out))
									case_fail("level %u %s flag %d (%d,%d): %s output differs from %s's", level, fmt_name(fmt), flag, c0, c1, api_name(a), api_name(o.apis()[0]));
							}

							// The default is exactly the resolved explicit pair (same call, same bytes).
							if ((expect_ok) && (first.size()) && ((c0 < 0) || (two && (c1 < 0))))
							{
								xcode x;
								x.m_level = level;
								x.m_fmt = fmt;
								x.m_flags = flag ? (uint32_t)cDecodeFlagsTranscodeAlphaDataToOpaqueFormats : 0U;
								x.m_c0 = e0;
								x.m_c1 = two ? e1 : -1;
								bytes ex;
								if ((!run(o, o.apis()[0], x, out_units(fmt, w, h), ex)) || (!same(ex, first)))
									case_fail("level %u %s flag %d: default (%d,%d) isn't the explicit pair (%d,%d)", level, fmt_name(fmt), flag, c0, c1, e0, e1);
							}

							// BC5/RG11 don't read cDecodeFlagsTranscodeAlphaDataToOpaqueFormats: the same bytes with it set.
							if ((two) && (expect_ok) && (first.size()))
							{
								xcode x;
								x.m_level = level;
								x.m_fmt = fmt;
								x.m_flags = cDecodeFlagsTranscodeAlphaDataToOpaqueFormats;
								x.m_c0 = c0;
								x.m_c1 = c1;
								bytes fl;
								if ((!run(o, o.apis()[0], x, out_units(fmt, w, h), fl)) || (!same(fl, first)))
									case_fail("level %u %s (%d,%d): cDecodeFlagsTranscodeAlphaDataToOpaqueFormats changed the output", level, fmt_name(fmt), c0, c1);
							}
						}
				}
			}
		}
		case_end();
		return true;
	}

	// Collects the first-API matrix outputs directly when check_chan_matrix() was skipped by --case/--filter.
	static void collect_chan_matrix(const input& in, std::vector<bytes>& outputs)
	{
		opened o(in);
		if (!o.ok())
		{
			case_fail("%s: open failed", in.m_name.c_str());
			return;
		}
		const bool etc1s = (in.m_fmt == basis_tex_format::cETC1S);
		const bool alpha = file_has_alpha(in);
		for (uint32_t level = 0; level < o.levels(); level++)
		{
			uint32_t w = 0, h = 0;
			o.dims(level, 0, 0, w, h);
			for (transcoder_texture_format fmt : g_chan_fmts)
			{
				if (!o.supported(fmt))
					continue;
				const bool two = two_chan(fmt);
				for (uint32_t flag_iter = 0; flag_iter < (two ? 1U : 2U); flag_iter++)
				{
					const bool flag = (flag_iter != 0);
					for (int c0 = -1; c0 <= 3; c0++)
						for (int c1 = -1; c1 <= (two ? 3 : -1); c1++)
						{
							const int e0 = resolve(fmt, 0, c0, alpha, flag), e1 = two ? resolve(fmt, 1, c1, alpha, flag) : -1;
							const bool expect_ok = !((etc1s) && (!alpha) && ((e0 == 3) || (e1 == 3)));
							xcode x;
							x.m_level = level;
							x.m_fmt = fmt;
							x.m_flags = flag ? (uint32_t)cDecodeFlagsTranscodeAlphaDataToOpaqueFormats : 0U;
							x.m_c0 = c0;
							x.m_c1 = c1;
							guarded g;
							const uint32_t units = out_units(fmt, w, h);
							g.init((size_t)units * unit_bytes(fmt), 0xCD);
							const bool ok = o.transcode(o.apis()[0], x, g.data(), units);
							if (ok != expect_ok)
							{
								case_fail("%s level %u %s flag %d (%d,%d): returned %d, expected %d", in.m_name.c_str(), level, fmt_name(fmt), flag, c0, c1, ok, expect_ok);
								continue;
							}
							if (ok)
							{
								if (!g.guard_ok())
									case_fail("%s level %u %s (%d,%d): transcode wrote past the output buffer", in.m_name.c_str(), level, fmt_name(fmt), c0, c1);
								outputs.push_back(g.payload());
							}
							else if (!g.untouched())
								case_fail("%s level %u %s (%d,%d): the failed transcode wrote to the output", in.m_name.c_str(), level, fmt_name(fmt), c0, c1);
						}
				}
			}
		}
	}

	// Values outside -1..3 for the 4 targets: a caller error, through every API. Other targets ignore them.
	static void check_chan_range(const input& in)
	{
		if (!case_begin("channels/%s/range", in.m_name.c_str()))
			return;
		opened o(in);
		uint32_t w = 0, h = 0;
		if ((!o.ok()) || (!o.dims(0, 0, 0, w, h)))
		{
			case_fail("open failed");
			case_end();
			return;
		}
		static const int s_bad[][2] = { { -2, -1 }, { 4, -1 }, { 0, -2 }, { 0, 4 } };
		for (api a : o.apis())
			for (transcoder_texture_format fmt : g_chan_fmts)
			{
				if (!o.supported(fmt))
					continue;
				for (const auto& p : s_bad)
				{
					if ((!two_chan(fmt)) && (p[1] != -1))
						continue;
					xcode x;
					x.m_fmt = fmt;
					x.m_c0 = p[0];
					x.m_c1 = p[1];
					guarded g;
					const uint32_t units = out_units(fmt, w, h);
					g.init((size_t)units * unit_bytes(fmt), 0xCD);
					const bool ok = o.transcode(a, x, g.data(), units);
					expect_range_misuse(a);
					if (ok)
						case_fail("%s (%d,%d) via %s succeeded", fmt_name(fmt), p[0], p[1], api_name(a));
					else if (!g.untouched())
						case_fail("%s (%d,%d) via %s: the rejected call wrote to the output", fmt_name(fmt), p[0], p[1], api_name(a));
				}
			}
		// BC4/R11 ignore channel1, every other target both.
		for (api a : o.apis())
			for (transcoder_texture_format fmt : { BC4, R11, transcoder_texture_format::cTFBC7_RGBA, RGBA32 })
			{
				if (!o.supported(fmt))
					continue;
				xcode x;
				x.m_fmt = fmt;
				x.m_c0 = ((fmt == BC4) || (fmt == R11)) ? -1 : -7;
				x.m_c1 = 9;
				bytes def, odd;
				xcode d;
				d.m_fmt = fmt;
				if ((!run(o, a, d, out_units(fmt, w, h), def)) || (!run(o, a, x, out_units(fmt, w, h), odd)) || (!same(def, odd)))
					case_fail("%s via %s: the unused channel values weren't ignored", fmt_name(fmt), api_name(a));
			}
		case_end();
	}

	// .basis == KTX2 of one encode: every LDR target, flags 0 and cDecodeFlagsTranscodeAlphaDataToOpaqueFormats, every level, plus the level alpha flag
	// (step 0: both containers record has-alpha from the same source).
	static void check_chan_basis_ktx2(const chan_file& f)
	{
		if (!case_begin("channels/%s/basis_eq_ktx2", f.m_ktx2.m_content.c_str()))
			return;
		opened ob(f.m_basis), ok2(f.m_ktx2);
		if ((!ob.ok()) || (!ok2.ok()) || (ob.levels() != ok2.levels()))
		{
			case_fail("open failed");
			case_end();
			return;
		}
		basisu_file_info fi;
		if (!ob.m_basis.get_file_info(f.m_basis.m_data.data(), f.m_basis.m_data.size_u32(), fi))
			case_fail(".basis get_file_info() failed");
		else if (fi.m_has_alpha_slices != (ok2.m_ktx2.get_has_alpha() != 0))
			case_fail(".basis has_alpha_slices (%d) differs from KTX2 get_has_alpha() (%d)", (int)fi.m_has_alpha_slices, (int)(ok2.m_ktx2.get_has_alpha() != 0));
		for (uint32_t level = 0; level < ob.levels(); level++)
		{
			basisu_image_level_info bli;
			ktx2_image_level_info kli;
			if ((!ob.m_basis.get_image_level_info(f.m_basis.m_data.data(), f.m_basis.m_data.size_u32(), bli, 0, level)) || (!ok2.m_ktx2.get_image_level_info(kli, level, 0, 0)))
				case_fail("level %u: level info failed", level);
			else if (bli.m_alpha_flag != kli.m_alpha_flag)
				case_fail("level %u: .basis level alpha flag %d, KTX2 %d", level, bli.m_alpha_flag, kli.m_alpha_flag);
			uint32_t w = 0, h = 0;
			ob.dims(level, 0, 0, w, h);
			for (uint32_t t = 0; t < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats; t++)
			{
				const transcoder_texture_format fmt = (transcoder_texture_format)t;
				if ((basis_transcoder_format_is_hdr(fmt)) || (!ob.supported(fmt)) || (pvrtc1_npot(fmt, f.m_basis.m_fmt, w, h)))
					continue;
				for (uint32_t flags : { 0U, (uint32_t)cDecodeFlagsTranscodeAlphaDataToOpaqueFormats })
				{
					xcode x;
					x.m_level = level;
					x.m_fmt = fmt;
					x.m_flags = flags;
					bytes a, b;
					const bool oa = run(ob, api::cBasis, x, out_units(fmt, w, h), a), obk = run(ok2, api::cKTX2, x, out_units(fmt, w, h), b);
					if ((oa != obk) || (!same(a, b)))
						case_fail("level %u %s flags %u: .basis (%d) and KTX2 (%d) outputs differ", level, fmt_name(fmt), flags, oa, obk);
				}
			}
		}
		case_end();
	}

	// Every image (level, layer, face; frames in order) of an input to fmt with (c0, c1) through API a, concatenated.
	static bool all_images(opened& o, api a, transcoder_texture_format fmt, uint32_t flags, int c0, int c1, bytes& out)
	{
		out.clear();
		for (uint32_t level = 0; level < o.levels(); level++)
			for (uint32_t layer = 0; layer < o.layers(); layer++)
				for (uint32_t face = 0; face < o.faces(); face++)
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
					x.m_c0 = c0;
					x.m_c1 = c1;
					bytes one;
					if (!run(o, a, x, out_units(fmt, w, h), one))
						return false;
					out.append(one);
				}
		return true;
	}

	// The shared inputs (every shape: mips, cubemaps, arrays, video, the threading and striped XUASTC inputs): explicit channels through every API
	// give the same output, opt-in threaded (cDecodeFlagsAllowJobPool) == serial, and the .basis low-level slice API (transcode_slice()) matches.
	static void check_chan_inputs()
	{
		basisu::job_pool jp(4);
		counting_pool pool(jp);
		basisu::transcoder_job_pool_scope scope(&pool);

		for (const input& in : g_inputs)
		{
			if (!basis_family_ldr(in))
				continue;
			if (!case_begin("channels/%s/apis", in.m_name.c_str()))
				continue;
			opened o(in);
			if (!o.ok())
			{
				case_fail("open failed");
				case_end();
				continue;
			}
			const bool alpha = file_has_alpha(in);
			const bool etc1s = (in.m_fmt == basis_tex_format::cETC1S);
			static const int s_pairs[][2] = { { -1, -1 }, { 2, 0 }, { 1, -1 }, { 3, 2 } };
			for (transcoder_texture_format fmt : g_chan_fmts)
			{
				if (!o.supported(fmt))
					continue;
				for (const auto& p : s_pairs)
				{
					const int c1 = two_chan(fmt) ? p[1] : -1;
					const bool expect_ok = !((etc1s) && (!alpha) && ((p[0] == 3) || (c1 == 3)));
					bytes first;
					for (api a : o.apis())
					{
						bytes serial, threaded;
						const bool ok_s = all_images(o, a, fmt, 0, p[0], c1, serial);
						const uint64_t tasks_before = pool.m_tasks;
						const bool ok_t = all_images(o, a, fmt, cDecodeFlagsAllowJobPool, p[0], c1, threaded);
						const uint64_t tasks_delta = pool.m_tasks - tasks_before;
						if ((ok_s != expect_ok) || (ok_t != expect_ok))
							case_fail("%s (%d,%d) via %s: serial %d, threaded %d, expected %d", fmt_name(fmt), p[0], c1, api_name(a), ok_s, ok_t, expect_ok);
						else if (ok_s && !same(serial, threaded))
							case_fail("%s (%d,%d) via %s: threaded output differs from serial", fmt_name(fmt), p[0], c1, api_name(a));
						else if (ok_s && first.size() && !same(first, serial))
							case_fail("%s (%d,%d) via %s: output differs from %s's", fmt_name(fmt), p[0], c1, api_name(a), api_name(o.apis()[0]));
						if (ok_t && in.m_thread_input && (!etc1s) && (tasks_delta == 0))
							case_fail("%s (%d,%d) via %s: threaded transcode queued 0 tasks", fmt_name(fmt), p[0], c1, api_name(a));
						if (ok_s && !first.size())
							first = serial;
					}
				}
			}

			// .basis: the low-level slice API (basisu_transcoder::transcode_slice()) of level 0 / image 0: ETC1S BC4 and EAC R11 per channel (color
			// slice: -1 and 0-2; alpha slice: -1 and 3; anything else on a slice fails quietly), the other codecs BC4/BC5/R11/RG11 with channel pairs.
			if (in.m_kind == container::cBasis)
			{
				basisu_file_info fi;
				if (!o.m_basis.get_file_info(in.m_data.data(), in.m_data.size_u32(), fi))
					case_fail(".basis get_file_info() failed");
				for (uint32_t si = 0; si < fi.m_slice_info.size(); si++)
				{
					const basisu_slice_info& sl = fi.m_slice_info[si];
					if ((sl.m_image_index != 0) || (sl.m_level_index != 0))
						continue;
					// The output is in the target's 4x4 blocks (the source blocks of XUASTC/ASTC LDR may be larger).
					const uint32_t sw = sl.m_orig_width, sh = sl.m_orig_height;
					for (block_format bf : { block_format::cBC4, block_format::cETC2_EAC_R11, block_format::cBC5, block_format::cETC2_EAC_RG11 })
					{
						const bool two = (bf == block_format::cBC5) || (bf == block_format::cETC2_EAC_RG11);
						if ((etc1s) && (two))
							continue;	// ETC1S: BC5/RG11 are two slice calls (transcode_image())
						const transcoder_texture_format tf = (bf == block_format::cBC4) ? BC4 : ((bf == block_format::cBC5) ? BC5 : ((bf == block_format::cETC2_EAC_R11) ? R11 : RG11));
						if (!o.supported(tf))
							continue;
						const uint32_t bpb = two ? 16 : 8, nb = out_units(tf, sw, sh);
						for (int c0 = -1; c0 <= 3; c0++)
						{
							const int c1 = two ? ((c0 < 0) ? -1 : (3 - c0)) : -1;
							const bool slice_ok = (!etc1s) || (sl.m_alpha_flag ? ((c0 == -1) || (c0 == 3)) : (c0 != 3));
							guarded g;
							g.init((size_t)nb * bpb, 0xCD);
							const bool ok = o.m_basis.transcode_slice(in.m_data.data(), in.m_data.size_u32(), si, g.data(), nb, bf, bpb, 0, 0, nullptr, nullptr, 0, c0, c1);
							if (ok != slice_ok)
							{
								case_fail("slice %u (%s) %s channel0 %d: returned %d, expected %d", si, sl.m_alpha_flag ? "alpha" : "color", fmt_name(tf), c0, ok, slice_ok);
								continue;
							}
							if (!ok)
							{
								if (!g.untouched())
									case_fail("slice %u %s channel0 %d: the failed call wrote to the output", si, fmt_name(tf), c0);
								continue;
							}
							if (!g.guard_ok())
								case_fail("slice %u %s (%d,%d): transcode_slice wrote past the output buffer", si, fmt_name(tf), c0, c1);
							// The same channels through transcode_image_level() (an ETC1S alpha slice is the level's channel 3).
							uint32_t w = 0, h = 0;
							o.dims(0, 0, 0, w, h);
							xcode x;
							x.m_fmt = tf;
							x.m_c0 = ((etc1s) && (sl.m_alpha_flag)) ? 3 : c0;
							x.m_c1 = c1;
							bytes lvl;
							if ((!run(o, api::cBasis, x, out_units(tf, w, h), lvl)) || (!same(lvl, g.payload())))
								case_fail("slice %u %s (%d,%d): differs from transcode_image_level()", si, fmt_name(tf), c0, c1);
						}
					}
				}
			}
			case_end();
		}
	}

	// Verifies ktx2_transcoder::get_transcode_channels() across Basis-family LDR codecs (opaque & alpha), standard BC KTX2
	// (BC3 & BC7 with alpha), HDR KTX2, invalid/uninitialized/out-of-range callers, and pixel parity vs transcode_image_level().
	static void check_ktx2_get_transcode_channels(const std::vector<chan_file>& files)
	{
		if (!case_begin("channels/ktx2_get_transcode_channels"))
			return;

		// 1. Uninitialized ktx2_transcoder: caller error, returns false, always resets out_channel0/1 to -1.
		{
			ktx2_transcoder uninit;
			int c0 = 7, c1 = 9;
			if (uninit.get_transcode_channels(BC4, 0, c0, c1))
				case_fail("uninitialized get_transcode_channels(BC4) returned true");
			if ((c0 != -1) || (c1 != -1))
				case_fail("uninitialized get_transcode_channels(BC4) did not reset outputs (%d, %d)", c0, c1);
			expect_caller_error("basisu_transcoder.cpp", "get_transcode_channels");
		}

		// Helper to check a single KTX2 buffer for channel resolution, edge cases, and transcoded pixel agreement.
		auto verify_ktx2_buf = [&](const char* pTag, const bytes& ktx2_data, bool is_bc, bool expect_etc1s_no_alpha)
		{
			ktx2_transcoder dec;
			if (!dec.init(ktx2_data.data(), ktx2_data.size_u32()) || !dec.start_transcoding())
			{
				case_fail("%s: ktx2_transcoder init/start_transcoding failed", pTag);
				return;
			}

			const bool alpha = (dec.get_has_alpha() != 0);
			const uint32_t w = dec.get_width(), h = dec.get_height();

			// Non-1/2-channel target returns false quietly and resets out_channel0/1 to -1.
			{
				int c0 = 2, c1 = 3;
				if (dec.get_transcode_channels(transcoder_texture_format::cTFBC7_RGBA, 0, c0, c1))
					case_fail("%s: get_transcode_channels(BC7_RGBA) returned true", pTag);
				if ((c0 != -1) || (c1 != -1))
					case_fail("%s: get_transcode_channels(BC7_RGBA) did not reset outputs (%d, %d)", pTag, c0, c1);
			}

			// Transcode RGBA32 reference once for pixel verification.
			basisu::image ref(w, h);
			if (!dec.transcode_image_level(0, 0, 0, ref.get_ptr(), w * h, RGBA32, 0))
			{
				case_fail("%s: transcode RGBA32 failed", pTag);
				return;
			}

			// Out-of-range channel0/channel1: caller error, returns false, resets out_channel0/1 to -1.
			for (transcoder_texture_format fmt : g_chan_fmts)
			{
				if (!dec.is_transcode_format_supported(fmt))
					continue;
				for (int bad : { -2, 4 })
				{
					int c0 = 5, c1 = 6;
					if (dec.get_transcode_channels(fmt, 0, c0, c1, bad, -1))
						case_fail("%s %s: bad channel0=%d returned true", pTag, fmt_name(fmt), bad);
					if ((c0 != -1) || (c1 != -1))
						case_fail("%s %s: bad channel0=%d left outputs (%d,%d)", pTag, fmt_name(fmt), bad, c0, c1);
					expect_caller_error("basisu_transcoder.cpp", "get_transcode_channels");

					if (two_chan(fmt))
					{
						c0 = 5; c1 = 6;
						if (dec.get_transcode_channels(fmt, 0, c0, c1, 0, bad))
							case_fail("%s %s: bad channel1=%d returned true", pTag, fmt_name(fmt), bad);
						if ((c0 != -1) || (c1 != -1))
							case_fail("%s %s: bad channel1=%d left outputs (%d,%d)", pTag, fmt_name(fmt), bad, c0, c1);
						expect_caller_error("basisu_transcoder.cpp", "get_transcode_channels");
					}
					else
					{
						// 1-channel targets ignore channel1 and always output out_channel1 = -1.
						c0 = 5; c1 = 6;
						if (!dec.get_transcode_channels(fmt, 0, c0, c1, 0, bad))
							case_fail("%s %s: 1-ch target rejected ignored channel1=%d", pTag, fmt_name(fmt), bad);
						else if ((c0 != 0) || (c1 != -1))
							case_fail("%s %s: 1-ch target with ignored channel1=%d gave (%d,%d), expected (0,-1)", pTag, fmt_name(fmt), bad, c0, c1);
					}
				}
			}

			// Exhaustive default, alpha_to_opaque flag, and explicit override checks + pixel verification.
			struct query_case { uint32_t m_flags; int m_in0; int m_in1; bool m_check_pixels; };
			static const query_case s_cases[] =
			{
				{ 0, -1, -1, true },
				{ cDecodeFlagsTranscodeAlphaDataToOpaqueFormats, -1, -1, true },
				{ 0, 0, 1, false },
				{ 0, 2, 0, true },
				{ 0, 1, 2, false },
				{ 0, 3, -1, true },
				{ 0, -1, 3, true },
				{ cDecodeFlagsTranscodeAlphaDataToOpaqueFormats, 1, 2, false }
			};

			for (transcoder_texture_format fmt : g_chan_fmts)
			{
				if (!dec.is_transcode_format_supported(fmt))
					continue;
				const bool two = two_chan(fmt);
				for (const query_case& qc : s_cases)
				{
					const bool flag_a2o = (qc.m_flags & cDecodeFlagsTranscodeAlphaDataToOpaqueFormats) != 0;
					const int exp0 = (qc.m_in0 >= 0) ? qc.m_in0 : ((!two && !is_bc && alpha && flag_a2o) ? 3 : 0);
					const int exp1 = two ? ((qc.m_in1 >= 0) ? qc.m_in1 : (is_bc ? 1 : (alpha ? 3 : 1))) : -1;
					const bool exp_ok = !(expect_etc1s_no_alpha && ((exp0 == 3) || (exp1 == 3)));

					int out0 = 99, out1 = 99;
					const bool ok = dec.get_transcode_channels(fmt, qc.m_flags, out0, out1, qc.m_in0, qc.m_in1);
					if (ok != exp_ok)
					{
						case_fail("%s %s flags=0x%X (%d,%d): returned %d, expected %d", pTag, fmt_name(fmt), qc.m_flags, qc.m_in0, qc.m_in1, ok, exp_ok);
						continue;
					}
					if (!ok)
					{
						if ((out0 != -1) || (out1 != -1))
							case_fail("%s %s flags=0x%X (%d,%d): failed call left outputs (%d,%d)", pTag, fmt_name(fmt), qc.m_flags, qc.m_in0, qc.m_in1, out0, out1);
						continue;
					}
					if ((out0 != exp0) || (out1 != exp1))
					{
						case_fail("%s %s flags=0x%X (%d,%d): got (%d,%d), expected (%d,%d)", pTag, fmt_name(fmt), qc.m_flags, qc.m_in0, qc.m_in1, out0, out1, exp0, exp1);
						continue;
					}

					if (qc.m_check_pixels)
					{
						const uint32_t nb = out_units(fmt, w, h);
						bytes blocks((size_t)nb * (two ? 16u : 8u));
						if (!dec.transcode_image_level(0, 0, 0, blocks.data(), nb, fmt, qc.m_flags, 0, 0, qc.m_in0, qc.m_in1))
						{
							case_fail("%s %s flags=0x%X (%d,%d): transcode failed when get_transcode_channels returned true", pTag, fmt_name(fmt), qc.m_flags, qc.m_in0, qc.m_in1);
							continue;
						}
						basisu::image dec_img;
						if (!decode(fmt, blocks, w, h, dec_img))
						{
							case_fail("%s %s: unpack failed", pTag, fmt_name(fmt));
							continue;
						}
						const double p0 = chan_psnr(dec_img, 0, ref, (uint32_t)out0);
						if (p0 < 30.0)
							case_fail("%s %s flags=0x%X (%d,%d): decoded R vs ref[%d] PSNR=%.2f dB (too low)", pTag, fmt_name(fmt), qc.m_flags, qc.m_in0, qc.m_in1, out0, p0);
						if (two)
						{
							const double p1 = chan_psnr(dec_img, 1, ref, (uint32_t)out1);
							if (p1 < 30.0)
								case_fail("%s %s flags=0x%X (%d,%d): decoded G vs ref[%d] PSNR=%.2f dB (too low)", pTag, fmt_name(fmt), qc.m_flags, qc.m_in0, qc.m_in1, out1, p1);
						}
					}
				}
			}
		};

		// 2. Basis-family LDR KTX2 files (opaque & alpha across ETC1S, UASTC LDR 4x4, XUASTC LDR, ASTC LDR, XUBC7).
		const chan_file* pAlphaUastc = nullptr;
		for (const chan_file& f : files)
		{
			if ((f.m_kind != chan_kind::cOpaque) && (f.m_kind != chan_kind::cAlpha))
				continue;
			if ((f.m_ktx2.m_fmt == basis_tex_format::cUASTC_LDR_4x4) && (f.m_kind == chan_kind::cAlpha))
				pAlphaUastc = &f;
			const bool etc1s_no_alpha = (f.m_ktx2.m_fmt == basis_tex_format::cETC1S) && (f.m_kind == chan_kind::cOpaque);
			verify_ktx2_buf(f.m_ktx2.m_name.c_str(), f.m_ktx2.m_data, false, etc1s_no_alpha);
		}

		// 3. Standard BC3 and BC7 KTX2 files with alpha (has_alpha == true): BC5/RG11 MUST default to (0, 1) = (R, G),
		//    and BC4/R11 with cDecodeFlagsTranscodeAlphaDataToOpaqueFormats MUST still default to 0 = R!
		if (pAlphaUastc)
		{
			ktx2_transcoder src_dec;
			if (src_dec.init(pAlphaUastc->m_ktx2.m_data.data(), pAlphaUastc->m_ktx2.m_data.size_u32()) && src_dec.start_transcoding())
			{
				const uint32_t w = src_dec.get_width(), h = src_dec.get_height();
				const uint32_t nb = ((w + 3u) / 4u) * ((h + 3u) / 4u);
				struct bc_case { const char* m_name; transcoder_texture_format m_tf; basisu::dds_output_format m_df; };
				static const bc_case s_bc_cases[] =
				{
					{ "std_bc3_alpha.ktx2", transcoder_texture_format::cTFBC3_RGBA, basisu::cDDSFmtBC3 },
					{ "std_bc7_alpha.ktx2", transcoder_texture_format::cTFBC7_RGBA, basisu::cDDSFmtBC7 }
				};
				for (const bc_case& bc : s_bc_cases)
				{
					basisu::packed_texture tex;
					tex.m_format = bc.m_df;
					tex.m_width = w;
					tex.m_height = h;
					tex.m_levels = 1;
					tex.m_layers = 1;
					tex.m_faces = 1;
					tex.m_hdr = false;
					tex.m_srgb = false;
					tex.m_subresources.resize(1);
					tex.m_subresources[0].resize((size_t)nb * 16u);
					if (!src_dec.transcode_image_level(0, 0, 0, tex.m_subresources[0].data(), nb, bc.m_tf, 0))
					{
						case_fail("%s: failed transcoding source blocks", bc.m_name);
						continue;
					}
					bytes bc_ktx2;
					basisu::ktx2_write_params kp;
					kp.m_writer = "basisu_api_test";
					kp.m_zstd = false;
					std::string err;
					if (!basisu::write_ktx2_from_packed(bc_ktx2, tex, kp, err))
					{
						case_fail("%s: write_ktx2_from_packed failed: %s", bc.m_name, err.c_str());
						continue;
					}
					verify_ktx2_buf(bc.m_name, bc_ktx2, true, false);
				}
			}
		}

		// 4. HDR KTX2 input: all 4 LDR 1/2-channel formats are unsupported -> returns false quietly with (-1, -1).
		bool checked_hdr = false;
		for (const input& in : g_inputs)
		{
			if ((in.m_kind != container::cKTX2) || (!in.m_hdr))
				continue;
			ktx2_transcoder hdr_dec;
			if (!hdr_dec.init(in.m_data.data(), in.m_data.size_u32()))
			{
				case_fail("%s: HDR KTX2 init failed", in.m_name.c_str());
				break;
			}
			for (transcoder_texture_format fmt : g_chan_fmts)
			{
				int c0 = 1, c1 = 2;
				if (hdr_dec.get_transcode_channels(fmt, 0, c0, c1))
					case_fail("%s: HDR get_transcode_channels(%s) returned true", in.m_name.c_str(), fmt_name(fmt));
				if ((c0 != -1) || (c1 != -1))
					case_fail("%s: HDR get_transcode_channels(%s) did not reset outputs (%d,%d)", in.m_name.c_str(), fmt_name(fmt), c0, c1);
			}
			checked_hdr = true;
			break;
		}
		if (!checked_hdr)
			case_fail("no HDR KTX2 input found in g_inputs");

		case_end();
	}

	void check_channels()
	{
		if (!group_enabled("channels"))
			return;

		std::vector<chan_file> files;
		make_chan_files(files);

		for (const chan_file& f : files)
		{
			std::vector<bytes> ob, ok;
			const bool basis_ran = check_chan_matrix(f.m_basis, f.m_kind, &ob);
			const bool ktx2_ran = check_chan_matrix(f.m_ktx2, f.m_kind, &ok);
			if (case_begin("channels/%s/matrix_basis_eq_ktx2", f.m_ktx2.m_content.c_str()))
			{
				if (!basis_ran)
					collect_chan_matrix(f.m_basis, ob);
				if (!ktx2_ran)
					collect_chan_matrix(f.m_ktx2, ok);
				if ((ob.size() != ok.size()) || (!ob.size()))
					case_fail(".basis gave %u outputs, KTX2 %u", (uint32_t)ob.size(), (uint32_t)ok.size());
				for (size_t i = 0; (i < ob.size()) && (i < ok.size()); i++)
					if (!same(ob[i], ok[i]))
					{
						case_fail("output %u differs between .basis and KTX2", (uint32_t)i);
						break;
					}
				case_end();
			}
			check_chan_range(f.m_basis);
			check_chan_range(f.m_ktx2);
			check_chan_basis_ktx2(f);
		}
		check_ktx2_get_transcode_channels(files);
		check_chan_inputs();
	}
} // namespace at
