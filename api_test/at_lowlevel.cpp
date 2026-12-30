// File: at_lowlevel.cpp - basisu_api_test: the low-level transcoder classes (basisu_lowlevel_*_transcoder::transcode_image()), driven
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

// directly with a .basis file's slice descs (and, for ETC1S, its codebooks), like basisu_transcoder::transcode_image_level() does. Their
// output must equal basisu_transcoder's byte for byte, with the guard bytes intact.
#include "api_test.h"
#include <memory>

using namespace basist;

namespace at
{
	static const transcoder_texture_format RGBA32 = transcoder_texture_format::cTFRGBA32;

	enum { cETC1S, cUASTC_LDR, cXUASTC_ASTC_LDR, cXUBC7, cUASTC_HDR_4x4, cASTC_HDR_6x6, cUASTC_HDR_6x6i, cTotalClasses };

	static uint32_t ll_class(basis_tex_format fmt)
	{
		switch (fmt)
		{
		case basis_tex_format::cETC1S: return cETC1S;
		case basis_tex_format::cUASTC_LDR_4x4: return cUASTC_LDR;
		case basis_tex_format::cXUBC7: return cXUBC7;
		case basis_tex_format::cUASTC_HDR_4x4: return cUASTC_HDR_4x4;
		case basis_tex_format::cASTC_HDR_6x6: return cASTC_HDR_6x6;
		case basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE: return cUASTC_HDR_6x6i;
		default: return cXUASTC_ASTC_LDR;
		}
	}

	// One object of each class, and a .basis file's level 0 slice (and its alpha slice). ETC1S: decode_palettes()/decode_tables() first.
	struct lowlevel
	{
		basisu_lowlevel_etc1s_transcoder m_etc1s;
		basisu_lowlevel_uastc_ldr_4x4_transcoder m_uastc;
		basisu_lowlevel_xuastc_ldr_transcoder m_xuastc;
		basisu_lowlevel_xubc7_transcoder m_xubc7;
		basisu_lowlevel_uastc_hdr_4x4_transcoder m_hdr4x4;
		basisu_lowlevel_astc_hdr_6x6_transcoder m_hdr6x6;
		basisu_lowlevel_uastc_hdr_6x6_intermediate_transcoder m_hdr6x6i;

		const input* m_pIn = nullptr;
		const basis_file_header* m_pHdr = nullptr;
		basis_slice_desc m_slice, m_alpha;
		bool m_has_alpha = false;

		bool init(const input& in)
		{
			m_pIn = &in;
			const uint8_t* p = in.m_data.data();
			m_pHdr = reinterpret_cast<const basis_file_header*>(p);
			const basis_file_header& h = *m_pHdr;
			m_has_alpha = (h.m_flags & cBASISHeaderFlagHasAlphaSlices) != 0;
			const bool alpha_slice = m_has_alpha && (in.m_fmt == basis_tex_format::cETC1S);	// only ETC1S has separate alpha slices
			const basis_slice_desc* pSlices = reinterpret_cast<const basis_slice_desc*>(p + h.m_slice_desc_file_ofs);
			uint32_t i = 0;
			while ((i < h.m_total_slices) && ((pSlices[i].m_image_index != 0) || (pSlices[i].m_level_index != 0) || ((alpha_slice) && (pSlices[i].m_flags & cSliceDescFlagsHasAlpha))))
				i++;
			if ((i >= h.m_total_slices) || ((alpha_slice) && (i + 1 >= h.m_total_slices)))
				return false;
			m_slice = pSlices[i];
			if (alpha_slice)
				m_alpha = pSlices[i + 1];
			if (in.m_fmt != basis_tex_format::cETC1S)
				return true;
			return m_etc1s.decode_palettes(h.m_total_endpoints, p + h.m_endpoint_cb_file_ofs, h.m_endpoint_cb_file_size,
				h.m_total_selectors, p + h.m_selector_cb_file_ofs, h.m_selector_cb_file_size) && m_etc1s.decode_tables(p + h.m_tables_file_ofs, h.m_tables_file_size);
		}

		// transcode_image() of level 0 / image 0, with the arguments basisu_transcoder passes (num_blocks_x can be offset for a misuse case).
		bool transcode(transcoder_texture_format fmt, void* pOut, uint32_t units, uint32_t pitch = 0, uint32_t rows = 0, uint32_t extra_blocks_x = 0, uint32_t flags = 0)
		{
			const uint8_t* p = m_pIn->m_data.data();
			const uint32_t size = m_pIn->m_data.size_u32();
			const basis_slice_desc& s = m_slice;
			const uint32_t nbx = s.m_num_blocks_x + extra_blocks_x, nby = s.m_num_blocks_y, w = s.m_orig_width, h = s.m_orig_height, level = s.m_level_index;
			const bool video = (m_pHdr->m_tex_type == cBASISTexTypeVideoFrames);
			const basis_tex_format bfmt = m_pIn->m_fmt;
			switch (ll_class(bfmt))
			{
			case cETC1S:
				return m_etc1s.transcode_image(fmt, pOut, units, p, size, nbx, nby, w, h, level, s.m_file_ofs, s.m_file_size,
					m_has_alpha ? (uint32_t)m_alpha.m_file_ofs : 0, m_has_alpha ? (uint32_t)m_alpha.m_file_size : 0, flags, m_has_alpha, video, pitch, nullptr, rows);
			case cUASTC_LDR:
				return m_uastc.transcode_image(fmt, pOut, units, p, size, nbx, nby, w, h, level, s.m_file_ofs, s.m_file_size, flags, m_has_alpha, video, pitch, nullptr, rows);
			case cXUASTC_ASTC_LDR:
				return m_xuastc.transcode_image(bfmt, (m_pHdr->m_flags & cBASISHeaderFlagSRGB) != 0, fmt, pOut, units, p, size, nbx, nby, w, h, level,
					s.m_file_ofs, s.m_file_size, flags, m_has_alpha, video, pitch, nullptr, rows);
			case cXUBC7:
				return m_xubc7.transcode_image(bfmt, fmt, pOut, units, p, size, nbx, nby, w, h, level, s.m_file_ofs, s.m_file_size, flags, m_has_alpha, video, pitch, nullptr, rows);
			case cUASTC_HDR_4x4:
				return m_hdr4x4.transcode_image(fmt, pOut, units, p, size, nbx, nby, w, h, level, s.m_file_ofs, s.m_file_size, flags, m_has_alpha, video, pitch, nullptr, rows);
			case cASTC_HDR_6x6:
				return m_hdr6x6.transcode_image(fmt, pOut, units, p, size, nbx, nby, w, h, level, s.m_file_ofs, s.m_file_size, flags, m_has_alpha, video, pitch, nullptr, rows);
			default:
				return m_hdr6x6i.transcode_image(fmt, pOut, units, p, size, nbx, nby, w, h, level, s.m_file_ofs, s.m_file_size, flags, m_has_alpha, video, pitch, nullptr, rows);
			}
		}
	};

	// XUASTC / ASTC LDR: the low level has no container and so no DeblockFilterID key. With neither deblocking flag, the low level gets the flag
	// basisu_transcoder resolves from the .basis file's key (the key deblocks every target but a 4x4 file's native ASTC LDR 4x4 passthrough).
	static uint32_t keyed_flags(const input& in, transcoder_texture_format fmt, uint32_t flags)
	{
		if ((ll_class(in.m_fmt) != cXUASTC_ASTC_LDR) || (flags & (cDecodeFlagsForceDeblockFiltering | cDecodeFlagsNoDeblockFiltering)))
			return flags;
		const bool native_4x4 = (basis_tex_format_get_block_width(in.m_fmt) == 4) && (basis_tex_format_get_block_height(in.m_fmt) == 4) &&
			(fmt == transcoder_texture_format::cTFASTC_LDR_4x4_RGBA);
		return flags | (((in.m_deblock_key) && (!native_4x4)) ? (uint32_t)cDecodeFlagsForceDeblockFiltering : (uint32_t)cDecodeFlagsNoDeblockFiltering);
	}

	// The low-level output (and result) must equal the .basis output (see keyed_flags()). PVRTC1: both fill the GL-sized 2x2 block minimum for levels smaller
	// than 8x8 texels (pvrtc1_4_tile_small_level()), so with the GL-sized buffer out_units() gives, every byte is written either way.
	static void compare(opened& o, lowlevel& ll, transcoder_texture_format fmt, uint32_t w, uint32_t h, uint32_t flags = 0)
	{
		const uint8_t fill = 0xCD;
		const uint32_t units = out_units(fmt, w, h);
		xcode x;
		x.m_fmt = fmt;
		x.m_flags = flags;
		bytes ref;
		const bool ok_ref = run(o, api::cBasis, x, units, ref, fill);
		flags = keyed_flags(o.m_in, fmt, flags);
		guarded g;
		g.init((size_t)units * unit_bytes(fmt), fill);
		const bool ok = ll.transcode(fmt, g.data(), units, 0, 0, 0, flags);
		if (!g.guard_ok())
			case_fail("transcode_image() wrote past the end of its %u unit output buffer", units);
		else if (ok != ok_ref)
			case_fail("transcode_image() returned %d, basisu_transcoder returned %d", ok, ok_ref);
		else if (!same(g.payload(), ref))
			case_fail("transcode_image() output differs from basisu_transcoder's");
		else if (ok)
		{
			// Every byte must be written.
			guarded g2;
			g2.init((size_t)units * unit_bytes(fmt), 0x32);
			if (!ll.transcode(fmt, g2.data(), units, 0, 0, 0, flags))
				case_fail("transcode_image() into a second buffer failed");
			else if (!g2.guard_ok())
				case_fail("transcode_image() wrote past the end of its second output buffer");
			else
				expect_all_written("transcode_image()", g.payload(), g2.payload(), g.payload().size());
			expect_bc3_four_color("transcode_image()", fmt, g.payload());
			expect_etc1_valid({ o.m_in.m_name, "ll_transcode_image", etc1_source_name(o.m_in), flags, 0, 0, 0 }, fmt, g.data(), g.m_size, w, h);
		}
	}

	// Misuse (like the misuse group: misuse/<input>/<rule>/ll): invalid layouts must return false, write nothing, make one caller-error record
	// in basisu_transcoder.cpp (Debug), and the objects must still work afterwards. --quick: null_output and small_pitch.
	static void misuse(opened& o, lowlevel& ll, uint32_t w, uint32_t h)
	{
		const transcoder_texture_format fmt = o.m_in.m_hdr ? transcoder_texture_format::cTFRGBA_HALF : RGBA32;
		const uint32_t units = out_units(fmt, w, h);
		bytes ref;
		level0(o, fmt, ref, api::cBasis);

		static const char* s_rules[] = { "null_output", "small_pitch", "too_small_buffer", "small_rows", "block_grid_mismatch" };
		for (uint32_t r = 0; r < (g_opts.full() ? 5u : 2u); r++)
		{
			if (!case_begin("misuse/%s/%s/ll", o.m_in.m_name.c_str(), s_rules[r]))
				continue;
			guarded g;
			g.init((size_t)units * unit_bytes(fmt), 0xA5);
			bool ok = false;
			switch (r)
			{
			case 0: ok = ll.transcode(fmt, nullptr, units); break;
			case 1: ok = ll.transcode(fmt, g.data(), units, w - 1); break;
			case 2: ok = ll.transcode(fmt, g.data(), units - 1); break;
			case 3: ok = ll.transcode(fmt, g.data(), units, 0, h - 1); break;
			default: ok = ll.transcode(fmt, g.data(), units, 0, 0, 1); break;
			}
			// The layout rules are checked in validate_lowlevel_output_layout(), or (some classes) in their own transcode_slice().
			expect_caller_error("basisu_transcoder.cpp", ((r == 0) || (r == 2)) ? "transcode_image" : "validate_lowlevel_output_layout|transcode_slice");
			if (ok)
				case_fail("transcode_image() returned true");
			if (!g.untouched())
				case_fail("transcode_image() wrote to the output buffer");
			guarded good;
			good.init((size_t)units * unit_bytes(fmt), 0xCD);
			if ((!ll.transcode(fmt, good.data(), units, 0, 0, 0, keyed_flags(o.m_in, fmt, 0))) || (!same(good.payload(), ref)))
				case_fail("a valid transcode_image() after the misuse failed or gave different output");
			case_end();
		}
	}

	// The lower level transcode_slice() (ETC1S and UASTC LDR, which transcode_image() calls per block format) must give transcode_image()'s
	// output: RGBA32 (ETC1S: RGB only, transcode_image() adds the alpha slice), ETC1 / BC7, and ETC2 RGB (block_format::cETC2_RGB: for ETC1S an alias
	// of cETC1, which equals transcode_image(cTFETC2_RGB) without cDecodeFlagsETC1SHighQualityChromaFiltering; UASTC also with cDecodeFlagsHighQuality). A pitch
	// below the width must return false (one caller-error record) and write nothing. ETC1S with cDecodeFlagsETC1SHighQualityChromaFiltering: RGBA32 is
	// chroma filtered by transcode_slice() too (its color
	// slice; an alpha slice is never filtered).
	static bool slice(lowlevel& ll, block_format bf, uint32_t stride, void* pOut, uint32_t pitch, uint32_t flags = 0, bool alpha_slice = false, uint32_t rows = 0)
	{
		const basis_slice_desc& s = alpha_slice ? ll.m_alpha : ll.m_slice;
		const uint8_t* pData = ll.m_pIn->m_data.data() + s.m_file_ofs;
		if (ll.m_pIn->m_fmt == basis_tex_format::cETC1S)
			return ll.m_etc1s.transcode_slice(pOut, s.m_num_blocks_x, s.m_num_blocks_y, pData, s.m_file_size, bf, stride, false, *ll.m_pHdr, s, pitch, nullptr, false, nullptr, rows, flags);
		return ll.m_uastc.transcode_slice(pOut, s.m_num_blocks_x, s.m_num_blocks_y, pData, s.m_file_size, bf, stride, false, *ll.m_pHdr, s, pitch, nullptr, rows, -1, -1, flags);
	}

	static void slices(opened& o, lowlevel& ll, uint32_t w, uint32_t h)
	{
		const bool etc1s = (o.m_in.m_fmt == basis_tex_format::cETC1S);
		const transcoder_texture_format block_fmt = etc1s ? transcoder_texture_format::cTFETC1_RGB : transcoder_texture_format::cTFBC7_RGBA;
		for (uint32_t pass = 0; pass < 4u; pass++)
		{
			// Pass 2: ETC1S RGBA32 with cDecodeFlagsETC1SHighQualityChromaFiltering (UASTC: ETC2 RGB with cDecodeFlagsHighQuality). Pass 3: ETC2 RGB
			// (block_format::cETC2_RGB).
			const transcoder_texture_format fmt = (pass == 3) ? transcoder_texture_format::cTFETC2_RGB : ((pass == 1) ? block_fmt : ((etc1s || (pass == 0)) ? RGBA32 : transcoder_texture_format::cTFETC2_RGB));
			const uint32_t flags = (pass == 2) ? (etc1s ? (uint32_t)cDecodeFlagsETC1SHighQualityChromaFiltering : (uint32_t)cDecodeFlagsHighQuality) : 0;
			if (!case_begin("ll/%s/transcode_slice/%s%s", o.m_in.m_name.c_str(), fmt_name(fmt), flags ? "/hq" : ""))
				continue;
			const uint32_t units = out_units(fmt, w, h);
			guarded ref, g;
			ref.init((size_t)units * unit_bytes(fmt), 0xCD);
			g.init((size_t)units * unit_bytes(fmt), 0xCD);
			const block_format bf = (fmt == RGBA32) ? block_format::cRGBA32 : ((fmt == transcoder_texture_format::cTFETC2_RGB) ? block_format::cETC2_RGB : (etc1s ? block_format::cETC1 : block_format::cBC7));
			if ((!ll.transcode(fmt, ref.data(), units, 0, 0, 0, flags)) || (!slice(ll, bf, unit_bytes(fmt), g.data(), 0, flags)))
				case_fail("transcode_image() or transcode_slice() failed");
			else if (!g.guard_ok())
				case_fail("transcode_slice() wrote past the end of its output buffer");
			else
			{
				bytes a = g.payload(), b = ref.payload();
				for (size_t i = 3; (etc1s) && (fmt == RGBA32) && (i < a.size()); i += 4)
					a[i] = b[i];
				if (!same(a, b))
					case_fail("transcode_slice() output differs from transcode_image()'s");
				expect_etc1_valid({ o.m_in.m_name, "ll_transcode_slice", etc1_source_name(o.m_in), flags, 0, 0, 0 }, fmt, a.data(), a.size(), w, h);
				if ((flags) && (fmt == RGBA32))
				{
					// Filtered: differs from the unfiltered slice (these inputs have chroma edges).
					guarded d;
					d.init((size_t)units * unit_bytes(fmt), 0xCD);
					if ((!slice(ll, bf, unit_bytes(fmt), d.data(), 0)) || (same(d.payload(), g.payload())))
						case_fail("transcode_slice() RGBA32 with cDecodeFlagsETC1SHighQualityChromaFiltering isn't chroma filtered");
				}
			}
			case_end();
		}

		// An ETC1S alpha slice to cRGBA32 (header overload: cSliceDescFlagsHasAlpha) is never chroma filtered.
		if ((etc1s) && (ll.m_has_alpha) && (case_begin("ll/%s/transcode_slice/RGBA32/hq_alpha_slice", o.m_in.m_name.c_str())))
		{
			guarded a, b;
			a.init((size_t)w * h * 4, 0xCD);
			b.init((size_t)w * h * 4, 0xCD);
			if ((!slice(ll, block_format::cRGBA32, 4, a.data(), 0, 0, true)) || (!slice(ll, block_format::cRGBA32, 4, b.data(), 0, cDecodeFlagsETC1SHighQualityChromaFiltering, true)))
				case_fail("transcode_slice() of the alpha slice failed");
			else if (!same(a.payload(), b.payload()))
				case_fail("cDecodeFlagsETC1SHighQualityChromaFiltering changed the alpha slice's cRGBA32 output");
			case_end();
		}

		if (case_begin("misuse/%s/small_pitch/ll_transcode_slice", o.m_in.m_name.c_str()))
		{
			guarded g;
			g.init((size_t)w * h * 4, 0xA5);
			const bool ok = slice(ll, block_format::cRGBA32, 4, g.data(), w - 1);
			expect_caller_error("basisu_transcoder.cpp", "validate_lowlevel_output_layout|transcode_slice");
			if (ok)
				case_fail("transcode_slice() with a row pitch below the width returned true");
			else if (!g.untouched())
				case_fail("transcode_slice() with a row pitch below the width wrote to the output buffer");
			case_end();
		}
	}

	// ETC1S cDecodeFlagsETC1SHighQualityChromaFiltering chroma filter threading through the low-level API (level 0 / image 0 of the m_thread_input ETC1S .basis inputs,
	// except video, which needs in-order frames: the thread group covers it): transcode_slice() to the block formats the filter applies to (cBC7, cBC1,
	// cASTC_LDR_4x4 - transcode_alpha is false, so it's filtered even with alpha slices -, cRGBA32 and cRGB32, which only the low-level API reaches directly:
	// transcode_image() uses it for the color pass of files with alpha slices), in the tight layout and a padded one, and transcode_image() to every chroma
	// target. The output with cDecodeFlagsAllowJobPool and job pools of 1, 2, 3, 4, 8 and 16 threads must equal the serial output (no global pool) byte
	// for byte, and queue exactly chroma_filter_bands() tasks (counting_pool; api_test.h) if the filter applies (not transcode_image() to ASTC LDR 4x4
	// with alpha slices, nor a re-encoder compiled out: none), so with the default band size 2 or more threads must queue tasks and 1 thread none.
	// Case ids: ll/<input>/etc1s_hq_chroma_threads/<slice block format or target>.
	struct ll_chroma_case
	{
		const char* m_pName;
		bool m_slice;				// transcode_slice() with m_bf, else transcode_image() with m_fmt
		block_format m_bf;
		uint32_t m_stride;
		transcoder_texture_format m_fmt;
	};

	static void chroma_threads(lowlevel& ll, counting_pool* const* ppPools)
	{
		const input& in = *ll.m_pIn;
		const basis_slice_desc& s = ll.m_slice;
		const uint32_t w = s.m_orig_width, h = s.m_orig_height, nbx = s.m_num_blocks_x, nby = s.m_num_blocks_y;
		static const ll_chroma_case s_cases[] =
		{
			{ "slice_BC7", true, block_format::cBC7, 16, transcoder_texture_format::cTFBC7_RGBA },
			{ "slice_BC1", true, block_format::cBC1, 8, transcoder_texture_format::cTFBC1_RGB },
			{ "slice_BC1_stride16", true, block_format::cBC1, 16, transcoder_texture_format::cTFBC1_RGB },
			{ "slice_ASTC_LDR_4x4", true, block_format::cASTC_LDR_4x4, 16, transcoder_texture_format::cTFASTC_LDR_4x4_RGBA },
			{ "slice_RGBA32", true, block_format::cRGBA32, 4, RGBA32 },
			{ "slice_RGB32", true, block_format::cRGB32, 4, RGBA32 },
			{ "BC7_RGBA", false, block_format::cBC7, 0, transcoder_texture_format::cTFBC7_RGBA },
			{ "BC1_RGB", false, block_format::cBC1, 0, transcoder_texture_format::cTFBC1_RGB },
			{ "BC3_RGBA", false, block_format::cBC1, 0, transcoder_texture_format::cTFBC3_RGBA },
			{ "ASTC_LDR_4x4_RGBA", false, block_format::cASTC_LDR_4x4, 0, transcoder_texture_format::cTFASTC_LDR_4x4_RGBA },
			{ "ETC2_RGBA", false, block_format::cETC1, 0, transcoder_texture_format::cTFETC2_RGBA },
			{ "ETC2_RGB", false, block_format::cETC1, 0, transcoder_texture_format::cTFETC2_RGB },
			{ "RGBA32", false, block_format::cRGBA32, 0, RGBA32 },
		};

		for (const ll_chroma_case& c : s_cases)
		{
			// (A slice case's m_fmt is the target of its block format, so a format compiled out of the build is skipped too.)
			if (!basis_is_format_supported(c.m_fmt, basis_tex_format::cETC1S))
				continue;
			if (!case_begin("ll/%s/etc1s_hq_chroma_threads/%s", in.m_name.c_str(), c.m_pName))
				continue;
			const bool uncompressed = c.m_slice ? ((c.m_bf == block_format::cRGBA32) || (c.m_bf == block_format::cRGB32)) : basis_transcoder_format_is_uncompressed(c.m_fmt);
			// transcode_slice() passes transcode_alpha = false, so its ASTC output is filtered even with alpha slices.
			const bool filtered = chroma_target_filtered(c.m_fmt, (!c.m_slice) && ll.m_has_alpha);

			for (uint32_t pad : { 0u, 5u })
			{
				// The layout: pitch in blocks or pixels (0 = default), rows (uncompressed), and the buffer size in bytes.
				const uint32_t pitch = pad ? ((uncompressed ? w : nbx) + pad) : 0, rows = (pad && uncompressed) ? (h + 3) : 0;
				const uint32_t eff_pitch = pitch ? pitch : (uncompressed ? w : nbx), eff_rows = rows ? rows : (uncompressed ? h : nby);
				const uint32_t unit = c.m_slice ? c.m_stride : unit_bytes(c.m_fmt);
				const size_t size = (size_t)eff_pitch * eff_rows * unit;
				const uint32_t units = (uint32_t)(size / unit_bytes(c.m_fmt));

				auto xcode_once = [&](uint32_t flags, guarded& g) -> bool
				{
					g.init(size, 0x5A);
					const bool ok = c.m_slice ? slice(ll, c.m_bf, c.m_stride, g.data(), pitch, flags, false, rows) : ll.transcode(c.m_fmt, g.data(), units, pitch, rows, 0, flags);
					if (!g.guard_ok())
						case_fail("pad %u: wrote past the end of the output buffer", pad);
					return ok;
				};

				guarded ref;
				if (!xcode_once(cDecodeFlagsETC1SHighQualityChromaFiltering, ref))
				{
					case_fail("pad %u: the serial cDecodeFlagsETC1SHighQualityChromaFiltering transcode failed", pad);
					continue;
				}
				for (uint32_t t = 0; t < NUM_CHROMA_THREAD_COUNTS; t++)
				{
					const uint32_t threads = g_chroma_thread_counts[t];
					counting_pool& pool = *ppPools[t];
					const uint64_t before = pool.m_tasks;
					guarded g;
					bool ok;
					{
						basisu::transcoder_job_pool_scope scope(&pool);
						ok = xcode_once(cDecodeFlagsETC1SHighQualityChromaFiltering | cDecodeFlagsAllowJobPool, g);
					}
					const uint64_t tasks = pool.m_tasks - before;
					const uint32_t expected = filtered ? chroma_filter_bands(nbx, nby, threads) : 0;
					vlog("  pad %u %u threads: %u tasks (expected %u)\n", pad, threads, (uint32_t)tasks, expected);
					if (!ok)
						case_fail("pad %u, %u threads: the threaded transcode failed", pad, threads);
					else if (!same(g.payload(), ref.payload()))
						case_fail("pad %u, %u threads: threaded cDecodeFlagsETC1SHighQualityChromaFiltering output differs from serial output", pad, threads);
					if (tasks != expected)
						case_fail("pad %u, %u threads: queued %u tasks, expected %u (the chroma filter bands)", pad, threads, (uint32_t)tasks, expected);
					else if ((threads > 1) && (filtered) && (g_chroma_default_banding) && (!tasks))
						case_fail("pad %u, %u threads: queued no tasks (the chroma filter pass wasn't threaded)", pad, threads);
				}
			}
			case_end();
		}
	}

	static void check_lowlevel_chroma_threads()
	{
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
			if ((in.m_kind != container::cBasis) || (in.m_fmt != basis_tex_format::cETC1S) || (in.m_video) || (!in.m_thread_input))
				continue;
			lowlevel ll;
			if (!ll.init(in))
			{
				setup_fail("%s: the low-level init (slice descs, ETC1S codebooks) failed", in.m_name.c_str());
				continue;
			}
			chroma_threads(ll, pool_ptrs);
		}
	}

	// UASTC HDR 4x4 and ASTC HDR 6x6 opt-in threading through the low-level API (level 0 / image 0 of the m_thread_input HDR .basis inputs): transcode_slice()
	// to BC6H (block stride 16 and 32), RGB_9E5, RGBA_HALF, RGB_HALF and the ASTC HDR copy, in the tight layout and a padded one (pitch + 5, uncompressed
	// rows + 3), BC6H also with cDecodeFlagsHighQuality. With cDecodeFlagsAllowJobPool and job pools of 1, 2, 3, 4, 8 and 16 threads the output must equal the
	// serial output (no global pool) byte for byte, and queue exactly hdr_bands() tasks (counting_pool; api_test.h) for the threaded targets, none for the
	// copy. BC6H from 6x6 with a block stride of 32 is a caller error (the serial code writes 16 byte blocks): it must fail with one caller-error record and
	// queue no tasks, threaded or not. Then invalid data in the LAST band (so the threaded transcode only finds it in a later band): a block replaced by a
	// solid block BC6H can't represent (4x4: an LDR void-extent block, which astc_hdr_transcode_to_bc6h() rejects; 6x6: a negative HDR void-extent color),
	// which must fail BC6H, threaded and serial alike, while RGBA_HALF still succeeds with the same output threaded and serial.
	// Case ids: ll/<input>/hdr_threads/<target>, ll/<input>/hdr_threads_bad_block.
	struct ll_hdr_case
	{
		const char* m_pName;
		block_format m_bf;
		uint32_t m_stride;		// block stride (block formats) or the pixel size (uncompressed)
		uint32_t m_flags;
		bool m_threaded;		// a threaded target
		bool m_uncompressed;
	};

	static bool hdr_slice(lowlevel& ll, const uint8_t* pData, block_format bf, uint32_t stride, void* pOut, uint32_t pitch, uint32_t rows, uint32_t flags)
	{
		const basis_slice_desc& s = ll.m_slice;
		const uint32_t w = s.m_orig_width, h = s.m_orig_height;
		if (ll.m_pIn->m_fmt == basis_tex_format::cUASTC_HDR_4x4)
			return ll.m_hdr4x4.transcode_slice(pOut, s.m_num_blocks_x, s.m_num_blocks_y, pData, s.m_file_size, bf, stride, false, false, w, h, pitch, nullptr, rows, -1, -1, flags);
		return ll.m_hdr6x6.transcode_slice(pOut, s.m_num_blocks_x, s.m_num_blocks_y, pData, s.m_file_size, bf, stride, false, false, w, h, pitch, nullptr, rows, -1, -1, flags);
	}

	static void hdr_threads(lowlevel& ll, counting_pool* const* ppPools)
	{
		const input& in = *ll.m_pIn;
		const basis_slice_desc& s = ll.m_slice;
		const bool is6x6 = (in.m_fmt == basis_tex_format::cASTC_HDR_6x6);
		const uint32_t d = is6x6 ? 6 : 4;
		const uint32_t w = s.m_orig_width, h = s.m_orig_height, nbx = s.m_num_blocks_x, nby = s.m_num_blocks_y;
		const uint8_t* pData = in.m_data.data() + s.m_file_ofs;
		const block_format astc_copy = is6x6 ? block_format::cASTC_HDR_6x6 : block_format::cASTC_HDR_4x4;
		const ll_hdr_case cases[] =
		{
			{ "BC6H", block_format::cBC6H, 16, 0, true, false },
			{ "BC6H_HQ", block_format::cBC6H, 16, cDecodeFlagsHighQuality, true, false },
			{ "BC6H_stride32", block_format::cBC6H, 32, 0, true, false },
			{ "RGB_9E5", block_format::cRGB_9E5, 4, 0, true, true },
			{ "RGBA_HALF", block_format::cRGBA_HALF, 8, 0, true, true },
			{ "RGB_HALF", block_format::cRGB_HALF, 6, 0, true, true },
			{ "ASTC_HDR_copy", astc_copy, 16, 0, false, false },
		};

		for (const ll_hdr_case& c : cases)
		{
			if (!case_begin("ll/%s/hdr_threads/%s", in.m_name.c_str(), c.m_pName))
				continue;
			const bool bc6h = (c.m_bf == block_format::cBC6H);
			// BC6H from 6x6 writes 16 byte blocks through bc6h_block pointers: any other stride is a caller error.
			const bool caller_error = bc6h && is6x6 && (c.m_stride != 16);
			// The destination block grid: BC6H is 4x4 blocks, the copy the source grid.
			const uint32_t dbx = bc6h ? ((w + 3) / 4) : nbx, dby = bc6h ? ((h + 3) / 4) : nby;

			for (uint32_t pad : { 0u, 5u })
			{
				const uint32_t pitch = pad ? ((c.m_uncompressed ? w : dbx) + pad) : 0, rows = (pad && c.m_uncompressed) ? (h + 3) : 0;
				const uint32_t eff_pitch = pitch ? pitch : (c.m_uncompressed ? w : dbx), eff_rows = rows ? rows : (c.m_uncompressed ? h : dby);
				const size_t size = (size_t)eff_pitch * eff_rows * c.m_stride;

				auto xcode_once = [&](uint32_t flags, guarded& g) -> bool
				{
					g.init(size, 0x5A);
					const bool ok = hdr_slice(ll, pData, c.m_bf, c.m_stride, g.data(), pitch, rows, flags);
					if (!g.guard_ok())
						case_fail("pad %u: wrote past the end of the output buffer", pad);
					return ok;
				};

				guarded ref;
				const bool ref_ok = xcode_once(c.m_flags, ref);
				if (caller_error)
				{
					expect_caller_error("basisu_transcoder.cpp", "transcode_slice");
					if (ref_ok)
						case_fail("pad %u: BC6H from 6x6 with a block stride of %u returned true", pad, c.m_stride);
				}
				else if (!ref_ok)
				{
					case_fail("pad %u: the serial transcode failed", pad);
					continue;
				}

				for (uint32_t t = 0; t < NUM_CHROMA_THREAD_COUNTS; t++)
				{
					const uint32_t threads = g_chroma_thread_counts[t];
					counting_pool& pool = *ppPools[t];
					const uint64_t before = pool.m_tasks;
					guarded g;
					bool ok;
					{
						basisu::transcoder_job_pool_scope scope(&pool);
						ok = xcode_once(c.m_flags | cDecodeFlagsAllowJobPool, g);
					}
					const uint64_t tasks = pool.m_tasks - before;
					const uint32_t expected = (c.m_threaded && !caller_error) ? hdr_bands(is6x6 ? cHDRBand6x6 : cHDRBandUASTC4x4, d, d, nbx, nby, threads, bc6h) : 0;
					vlog("  pad %u %u threads: %u tasks (expected %u)\n", pad, threads, (uint32_t)tasks, expected);
					if (caller_error)
					{
						expect_caller_error("basisu_transcoder.cpp", "transcode_slice");
						if (ok)
							case_fail("pad %u, %u threads: BC6H from 6x6 with a block stride of %u returned true", pad, threads, c.m_stride);
					}
					else if (!ok)
						case_fail("pad %u, %u threads: the threaded transcode failed", pad, threads);
					else if (!same(g.payload(), ref.payload()))
						case_fail("pad %u, %u threads: threaded output differs from serial output", pad, threads);
					if (tasks != expected)
						case_fail("pad %u, %u threads: queued %u tasks, expected %u (hdr_bands())", pad, threads, (uint32_t)tasks, expected);
					else if ((threads > 1) && (expected == 0) && (c.m_threaded) && (!caller_error) && (g_hdr_default_banding))
						case_fail("pad %u, %u threads: the input is too small to be threaded (fix its size)", pad, threads);
				}
			}
			case_end();
		}

		// Invalid data in the last band: replace the last source block with a solid block BC6H can't represent.
		if (case_begin("ll/%s/hdr_threads_bad_block", in.m_name.c_str()))
		{
			bytes data(s.m_file_size);
			memcpy(data.data(), pData, s.m_file_size);
			uint8_t* pBlk = data.data() + ((size_t)nbx * nby - 1) * 16;
			// A void-extent block with no extent (bits 0-8 0x1FC, bit 9 the HDR flag, bits 10-11 set, extents all 1s), then 4 16-bit colors.
			static const uint8_t s_ldr_solid[16] = { 0xFC, 0xFD, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x80, 0x00, 0x40, 0x00, 0xC0, 0xFF, 0xFF };
			static const uint8_t s_hdr_negative[16] = { 0xFC, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0xBC, 0x00, 0x3C, 0x00, 0x3C, 0x00, 0x3C };	// R = -1.0
			memcpy(pBlk, is6x6 ? s_hdr_negative : s_ldr_solid, 16);

			for (uint32_t t = 0; t < NUM_CHROMA_THREAD_COUNTS; t++)
			{
				const uint32_t threads = g_chroma_thread_counts[t];
				counting_pool& pool = *ppPools[t];
				for (int target = 0; target < 2; target++)
				{
					const bool bc6h = (target == 0);
					const block_format bf = bc6h ? block_format::cBC6H : block_format::cRGBA_HALF;
					const uint32_t unit = bc6h ? 16 : 8;
					const size_t size = bc6h ? ((size_t)((w + 3) / 4) * ((h + 3) / 4) * 16) : ((size_t)w * h * 8);
					guarded ref, g;
					ref.init(size, 0x5A);
					g.init(size, 0x5A);
					const bool ok_serial = hdr_slice(ll, data.data(), bf, unit, ref.data(), 0, 0, 0);
					const uint64_t before = pool.m_tasks;
					bool ok_threaded;
					{
						basisu::transcoder_job_pool_scope scope(&pool);
						ok_threaded = hdr_slice(ll, data.data(), bf, unit, g.data(), 0, 0, cDecodeFlagsAllowJobPool);
					}
					const uint64_t tasks = pool.m_tasks - before;
					const uint32_t expected = hdr_bands(is6x6 ? cHDRBand6x6 : cHDRBandUASTC4x4, d, d, nbx, nby, threads, bc6h);
					if (bc6h && (ok_serial || ok_threaded))
						case_fail("%u threads: BC6H of a block it can't represent succeeded (serial %d, threaded %d)", threads, ok_serial, ok_threaded);
					else if ((!bc6h) && ((!ok_serial) || (!ok_threaded) || (!same(g.payload(), ref.payload()))))
						case_fail("%u threads: RGBA_HALF failed or threaded differs from serial (serial %d, threaded %d)", threads, ok_serial, ok_threaded);
					if (tasks != expected)
						case_fail("%u threads, %s: queued %u tasks, expected %u", threads, bc6h ? "BC6H" : "RGBA_HALF", (uint32_t)tasks, expected);
					if (!g.guard_ok() || !ref.guard_ok())
						case_fail("%u threads: wrote past the end of the output buffer", threads);
				}
			}
			case_end();
		}
	}

	static void check_lowlevel_hdr_threads()
	{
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
			if ((in.m_kind != container::cBasis) || ((in.m_fmt != basis_tex_format::cUASTC_HDR_4x4) && (in.m_fmt != basis_tex_format::cASTC_HDR_6x6)) ||
				(!in.m_thread_input))
				continue;
			lowlevel ll;
			if (!ll.init(in))
			{
				setup_fail("%s: the low-level init (slice descs) failed", in.m_name.c_str());
				continue;
			}
			hdr_threads(ll, pool_ptrs);
		}
	}

	// ETC1S transcode_slice() PVRTC1_4_RGBA / PVRTC2_4_RGBA caller-error guards, 2-pass parity vs transcode_image_level(), and non-ETC1S
	// (UASTC LDR 4x4) regression check. Uses power-of-2 inputs present in both --quick and --full.
	static void check_lowlevel_pvrtc_slice_guards()
	{
		if (const input* pEtc1s = find_input("etc1s_mips_64x64.basis"))
		{
			opened o(*pEtc1s);
			lowlevel ll;
			uint32_t w = 0, h = 0;
			if ((!o.ok()) || (!o.dims(0, 0, 0, w, h)) || (!ll.init(*pEtc1s)) || (!ll.m_has_alpha))
			{
				setup_fail("%s: open or low-level init failed for PVRTC slice guard tests", pEtc1s->m_name.c_str());
			}
			else
			{
				const uint8_t* p = pEtc1s->m_data.data();
				const uint32_t sz = pEtc1s->m_data.size_u32();
				const int color_slice = o.m_basis.find_slice(p, sz, 0, 0, false);
				const int alpha_slice = o.m_basis.find_slice(p, sz, 0, 0, true);
				const uint32_t nbx = ll.m_slice.m_num_blocks_x, nby = ll.m_slice.m_num_blocks_y;
				const uint32_t total_blocks = nbx * nby;
				const uint8_t* pColor = p + ll.m_slice.m_file_ofs;
				const uint8_t* pAlpha = p + ll.m_alpha.m_file_ofs;

				if ((color_slice < 0) || (alpha_slice < 0))
				{
					setup_fail("%s: failed to locate level 0 color/alpha slices", pEtc1s->m_name.c_str());
				}
				else
				{
					if (o.supported(transcoder_texture_format::cTFPVRTC1_4_RGBA))
					{
						bytes ref;
						const bool have_ref = level0(o, transcoder_texture_format::cTFPVRTC1_4_RGBA, ref, api::cBasis);

						if (case_begin("misuse/%s/pvrtc1_rgba_null_alpha/ll_transcode_slice", pEtc1s->m_name.c_str()))
						{
							guarded g;
							g.init((size_t)total_blocks * 8u, 0xA5);
							const bool ok = ll.m_etc1s.transcode_slice(g.data(), nbx, nby, pColor, ll.m_slice.m_file_size,
								block_format::cPVRTC1_4_RGBA, 8, false, *ll.m_pHdr, ll.m_slice, 0, nullptr, false, nullptr, 0, 0);
							expect_caller_error("basisu_transcoder.cpp", "transcode_slice");
							if (ok)
								case_fail("transcode_slice(cPVRTC1_4_RGBA, pAlpha_blocks=nullptr) returned true");
							if (!g.untouched())
								case_fail("transcode_slice(cPVRTC1_4_RGBA, pAlpha_blocks=nullptr) wrote to the output buffer");

							std::vector<uint32_t> alpha_idx(total_blocks, 0x5A5A5A5Au);
							guarded good;
							good.init((size_t)total_blocks * 8u, 0xCD);
							const bool ok1 = ll.m_etc1s.transcode_slice(alpha_idx.data(), nbx, nby, pAlpha, ll.m_alpha.m_file_size,
								block_format::cIndices, sizeof(uint32_t), false, *ll.m_pHdr, ll.m_alpha, nbx, nullptr, false, nullptr, 0, 0);
							const bool ok2 = ok1 && ll.m_etc1s.transcode_slice(good.data(), nbx, nby, pColor, ll.m_slice.m_file_size,
								block_format::cPVRTC1_4_RGBA, 8, false, *ll.m_pHdr, ll.m_slice, 0, nullptr, false, alpha_idx.data(), 0, 0);
							if ((!have_ref) || (!ok2) || (!good.guard_ok()) || (!same(good.payload(), ref)))
								case_fail("valid 2-pass transcode_slice(cPVRTC1_4_RGBA) after misuse failed or differed from transcode_image_level()");
							case_end();
						}

						if (case_begin("misuse/%s/pvrtc1_rgba_null_alpha/basis_transcode_slice", pEtc1s->m_name.c_str()))
						{
							guarded g;
							g.init((size_t)total_blocks * 8u, 0xA5);
							const bool ok = o.m_basis.transcode_slice(p, sz, (uint32_t)color_slice, g.data(), total_blocks,
								block_format::cPVRTC1_4_RGBA, 8, 0, 0, nullptr, nullptr);
							expect_caller_error("basisu_transcoder.cpp", "transcode_slice");
							if (ok)
								case_fail("basisu_transcoder::transcode_slice(cPVRTC1_4_RGBA, pAlpha_blocks=nullptr) returned true");
							if (!g.untouched())
								case_fail("basisu_transcoder::transcode_slice(cPVRTC1_4_RGBA, pAlpha_blocks=nullptr) wrote to the output buffer");

							std::vector<uint32_t> alpha_idx(total_blocks, 0x5A5A5A5Au);
							guarded good;
							good.init((size_t)total_blocks * 8u, 0xCD);
							const bool ok1 = o.m_basis.transcode_slice(p, sz, (uint32_t)alpha_slice, alpha_idx.data(), total_blocks,
								block_format::cIndices, sizeof(uint32_t), 0, nbx);
							const bool ok2 = ok1 && o.m_basis.transcode_slice(p, sz, (uint32_t)color_slice, good.data(), total_blocks,
								block_format::cPVRTC1_4_RGBA, 8, 0, 0, nullptr, alpha_idx.data());
							if ((!have_ref) || (!ok2) || (!good.guard_ok()) || (!same(good.payload(), ref)))
								case_fail("valid 2-pass basisu_transcoder::transcode_slice(cPVRTC1_4_RGBA) after misuse failed or differed from transcode_image_level()");
							case_end();
						}

						if (case_begin("ll/%s/transcode_slice/PVRTC1_4_RGBA_2pass", pEtc1s->m_name.c_str()))
						{
							std::vector<uint32_t> alpha_ll(total_blocks, 0x5A5A5A5Au), alpha_hl(total_blocks, 0x5A5A5A5Au);
							guarded g_ll, g_hl;
							g_ll.init((size_t)total_blocks * 8u, 0xCD);
							g_hl.init((size_t)total_blocks * 8u, 0x32);
							const bool ok_ll = ll.m_etc1s.transcode_slice(alpha_ll.data(), nbx, nby, pAlpha, ll.m_alpha.m_file_size,
								block_format::cIndices, sizeof(uint32_t), false, *ll.m_pHdr, ll.m_alpha, nbx, nullptr, false, nullptr, 0, 0) &&
								ll.m_etc1s.transcode_slice(g_ll.data(), nbx, nby, pColor, ll.m_slice.m_file_size,
								block_format::cPVRTC1_4_RGBA, 8, false, *ll.m_pHdr, ll.m_slice, 0, nullptr, false, alpha_ll.data(), 0, 0);
							const bool ok_hl = o.m_basis.transcode_slice(p, sz, (uint32_t)alpha_slice, alpha_hl.data(), total_blocks,
								block_format::cIndices, sizeof(uint32_t), 0, nbx) &&
								o.m_basis.transcode_slice(p, sz, (uint32_t)color_slice, g_hl.data(), total_blocks,
								block_format::cPVRTC1_4_RGBA, 8, 0, 0, nullptr, alpha_hl.data());
							if ((!have_ref) || (!ok_ll) || (!ok_hl))
								case_fail("2-pass PVRTC1_4_RGBA transcode_slice() failed (ref=%d ll=%d hl=%d)", have_ref, ok_ll, ok_hl);
							else if ((!g_ll.guard_ok()) || (!g_hl.guard_ok()))
								case_fail("2-pass PVRTC1_4_RGBA transcode_slice() wrote past guard bytes");
							else if ((!same(g_ll.payload(), ref)) || (!same(g_hl.payload(), ref)))
								case_fail("2-pass PVRTC1_4_RGBA transcode_slice() output differs from transcode_image_level()");
							case_end();
						}
					}

					if (o.supported(transcoder_texture_format::cTFPVRTC2_4_RGBA))
					{
						bytes ref;
						const bool have_ref = level0(o, transcoder_texture_format::cTFPVRTC2_4_RGBA, ref, api::cBasis);

						if (case_begin("misuse/%s/pvrtc2_rgba_no_alpha_flag/ll_transcode_slice", pEtc1s->m_name.c_str()))
						{
							guarded g;
							g.init((size_t)total_blocks * 8u, 0xFF);
							const bool ok = ll.m_etc1s.transcode_slice(g.data(), nbx, nby, pColor, ll.m_slice.m_file_size,
								block_format::cPVRTC2_4_RGBA, 8, false, *ll.m_pHdr, ll.m_slice, 0, nullptr, false, nullptr, 0, 0);
							expect_caller_error("basisu_transcoder.cpp", "transcode_slice");
							if (ok)
								case_fail("transcode_slice(cPVRTC2_4_RGBA, transcode_alpha=false) returned true");
							if (!g.untouched())
								case_fail("transcode_slice(cPVRTC2_4_RGBA, transcode_alpha=false) wrote to the output buffer");

							guarded good;
							good.init((size_t)total_blocks * 8u, 0xCD);
							const bool ok1 = ll.m_etc1s.transcode_slice(good.data(), nbx, nby, pAlpha, ll.m_alpha.m_file_size,
								block_format::cIndices, 8, false, *ll.m_pHdr, ll.m_alpha, 0, nullptr, false, nullptr, 0, 0);
							const bool ok2 = ok1 && ll.m_etc1s.transcode_slice(good.data(), nbx, nby, pColor, ll.m_slice.m_file_size,
								block_format::cPVRTC2_4_RGBA, 8, false, *ll.m_pHdr, ll.m_slice, 0, nullptr, true, nullptr, 0, 0);
							if ((!have_ref) || (!ok2) || (!good.guard_ok()) || (!same(good.payload(), ref)))
								case_fail("valid 2-pass transcode_slice(cPVRTC2_4_RGBA) after misuse failed or differed from transcode_image_level()");
							case_end();
						}

						if (case_begin("misuse/%s/pvrtc2_rgba_no_alpha_flag/basis_transcode_slice", pEtc1s->m_name.c_str()))
						{
							guarded g;
							g.init((size_t)total_blocks * 8u, 0xFF);
							const bool ok = o.m_basis.transcode_slice(p, sz, (uint32_t)color_slice, g.data(), total_blocks,
								block_format::cPVRTC2_4_RGBA, 8, 0);
							expect_caller_error("basisu_transcoder.cpp", "transcode_slice");
							if (ok)
								case_fail("basisu_transcoder::transcode_slice(cPVRTC2_4_RGBA, decode_flags=0) returned true");
							if (!g.untouched())
								case_fail("basisu_transcoder::transcode_slice(cPVRTC2_4_RGBA, decode_flags=0) wrote to the output buffer");

							guarded good;
							good.init((size_t)total_blocks * 8u, 0xCD);
							const bool ok1 = o.m_basis.transcode_slice(p, sz, (uint32_t)alpha_slice, good.data(), total_blocks,
								block_format::cIndices, 8, 0);
							const bool ok2 = ok1 && o.m_basis.transcode_slice(p, sz, (uint32_t)color_slice, good.data(), total_blocks,
								block_format::cPVRTC2_4_RGBA, 8, cDecodeFlagsOutputHasAlphaIndices);
							if ((!have_ref) || (!ok2) || (!good.guard_ok()) || (!same(good.payload(), ref)))
								case_fail("valid 2-pass basisu_transcoder::transcode_slice(cPVRTC2_4_RGBA) after misuse failed or differed from transcode_image_level()");
							case_end();
						}

						if (case_begin("ll/%s/transcode_slice/PVRTC2_4_RGBA_2pass", pEtc1s->m_name.c_str()))
						{
							guarded g_ll, g_hl;
							g_ll.init((size_t)total_blocks * 8u, 0xCD);
							g_hl.init((size_t)total_blocks * 8u, 0x32);
							const bool ok_ll = ll.m_etc1s.transcode_slice(g_ll.data(), nbx, nby, pAlpha, ll.m_alpha.m_file_size,
								block_format::cIndices, 8, false, *ll.m_pHdr, ll.m_alpha, 0, nullptr, false, nullptr, 0, 0) &&
								ll.m_etc1s.transcode_slice(g_ll.data(), nbx, nby, pColor, ll.m_slice.m_file_size,
								block_format::cPVRTC2_4_RGBA, 8, false, *ll.m_pHdr, ll.m_slice, 0, nullptr, true, nullptr, 0, 0);
							const bool ok_hl = o.m_basis.transcode_slice(p, sz, (uint32_t)alpha_slice, g_hl.data(), total_blocks,
								block_format::cIndices, 8, 0) &&
								o.m_basis.transcode_slice(p, sz, (uint32_t)color_slice, g_hl.data(), total_blocks,
								block_format::cPVRTC2_4_RGBA, 8, cDecodeFlagsOutputHasAlphaIndices);
							if ((!have_ref) || (!ok_ll) || (!ok_hl))
								case_fail("2-pass PVRTC2_4_RGBA transcode_slice() failed (ref=%d ll=%d hl=%d)", have_ref, ok_ll, ok_hl);
							else if ((!g_ll.guard_ok()) || (!g_hl.guard_ok()))
								case_fail("2-pass PVRTC2_4_RGBA transcode_slice() wrote past guard bytes");
							else if ((!same(g_ll.payload(), ref)) || (!same(g_hl.payload(), ref)))
								case_fail("2-pass PVRTC2_4_RGBA transcode_slice() output differs from transcode_image_level()");
							case_end();
						}
					}
				}
			}
		}

		// Non-ETC1S regression: UASTC LDR 4x4 transcode_slice(cPVRTC1_4_RGBA) with pAlpha_blocks == nullptr must still succeed.
		if (const input* pUastc = find_input("uastc_zstd_64x64.basis"))
		{
			opened o(*pUastc);
			uint32_t w = 0, h = 0;
			if ((!o.ok()) || (!o.dims(0, 0, 0, w, h)))
			{
				setup_fail("%s: open failed for UASTC PVRTC1 transcode_slice regression test", pUastc->m_name.c_str());
			}
			else if (o.supported(transcoder_texture_format::cTFPVRTC1_4_RGBA) &&
				case_begin("ll/%s/transcode_slice/PVRTC1_4_RGBA_null_alpha", pUastc->m_name.c_str()))
			{
				const uint8_t* p = pUastc->m_data.data();
				const uint32_t sz = pUastc->m_data.size_u32();
				const int slice_idx = o.m_basis.find_slice(p, sz, 0, 0, false);
				const uint32_t total_blocks = out_units(transcoder_texture_format::cTFPVRTC1_4_RGBA, w, h);
				bytes ref;
				const bool have_ref = level0(o, transcoder_texture_format::cTFPVRTC1_4_RGBA, ref, api::cBasis);
				guarded g;
				g.init((size_t)total_blocks * 8u, 0xCD);
				const bool ok = (slice_idx >= 0) && o.m_basis.transcode_slice(p, sz, (uint32_t)slice_idx, g.data(), total_blocks,
					block_format::cPVRTC1_4_RGBA, 8, 0, 0, nullptr, nullptr);
				if ((!have_ref) || (!ok))
					case_fail("UASTC transcode_slice(cPVRTC1_4_RGBA, pAlpha_blocks=nullptr) failed (ref=%d ok=%d)", have_ref, ok);
				else if (!g.guard_ok())
					case_fail("UASTC transcode_slice(cPVRTC1_4_RGBA) wrote past guard bytes");
				else if (!same(g.payload(), ref))
					case_fail("UASTC transcode_slice(cPVRTC1_4_RGBA) output differs from transcode_image_level()");
				case_end();
			}
		}
	}

	// --quick: the first .basis input of each class, to 2 targets (RGBA32 or RGBA_HALF, and BC7 or BC6H). --full: every .basis input (except
	// video, which needs in-order frames) to every supported target. Then the ETC1S HQ chroma filter threading checks (check_lowlevel_chroma_threads()).
	void check_lowlevel()
	{
		if ((!group_enabled("ll")) && (!group_enabled("misuse")))
			return;
		check_lowlevel_pvrtc_slice_guards();
		bool seen[cTotalClasses] = {};
		for (const std::vector<input>* pList : { &g_inputs, &g_ll_inputs })
		{
			for (const input& in : *pList)
			{
				const uint32_t c = ll_class(in.m_fmt);
				if ((in.m_kind != container::cBasis) || (in.m_video) || ((!g_opts.full()) && (seen[c])))
					continue;
				const bool first_of_class = !seen[c];
				seen[c] = true;

				opened o(in);
				lowlevel ll;
				uint32_t w = 0, h = 0;
				if ((!o.ok()) || (!o.dims(0, 0, 0, w, h)) || (!ll.init(in)))
				{
					setup_fail("%s: open or the low-level init (slice descs, ETC1S codebooks) failed", in.m_name.c_str());
					continue;
				}

				std::vector<transcoder_texture_format> fmts;
				if (g_opts.full())
				{
					for (uint32_t f = 0; f < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats; f++)
						if (o.supported((transcoder_texture_format)f))
							fmts.push_back((transcoder_texture_format)f);
				}
				else if (in.m_hdr)
					fmts = { transcoder_texture_format::cTFRGBA_HALF, transcoder_texture_format::cTFBC6H };
				else if ((c == cXUBC7) && (o.supported(transcoder_texture_format::cTFASTC_LDR_4x4_RGBA)))
					fmts = { RGBA32, transcoder_texture_format::cTFBC7_RGBA, transcoder_texture_format::cTFASTC_LDR_4x4_RGBA };
				else
					fmts = { RGBA32, transcoder_texture_format::cTFBC7_RGBA };

				for (transcoder_texture_format fmt : fmts)
				{
					if (case_begin("ll/%s/%s", in.m_name.c_str(), fmt_name(fmt)))
					{
						compare(o, ll, fmt, w, h);
						case_end();
					}

					// XUBC7 -> ASTC 4x4 (quick and --full): verify cDecodeFlagsHighQuality between basisu_transcoder and
					// basisu_lowlevel_xubc7_transcoder, AND compare ktx2_transcoder vs basisu_lowlevel_xubc7_transcoder for
					// both flags = 0 and cDecodeFlagsHighQuality (validating every unpacked ASTC 4x4 block).
					if ((c == cXUBC7) && (fmt == transcoder_texture_format::cTFASTC_LDR_4x4_RGBA) &&
						(case_begin("ll/%s/%s/hq", in.m_name.c_str(), fmt_name(fmt))))
					{
						compare(o, ll, fmt, w, h, cDecodeFlagsHighQuality);

						auto check_ktx2_vs_ll = [&](const bytes& ktx2_data, lowlevel& ll_ref, uint32_t iw, uint32_t ih, const char* pTag) {
							ktx2_transcoder kt;
							if ((!kt.init(ktx2_data.data(), ktx2_data.size_u32())) || (!kt.start_transcoding()))
							{
								case_fail("%s: ktx2_transcoder init/start_transcoding failed", pTag);
								return;
							}
							const uint32_t units = out_units(fmt, iw, ih);
							for (uint32_t fl : { 0u, (uint32_t)cDecodeFlagsHighQuality })
							{
								guarded gk, gl;
								gk.init((size_t)units * 16u, 0xCD);
								gl.init((size_t)units * 16u, 0xCD);
								if ((!kt.transcode_image_level(0, 0, 0, gk.data(), units, fmt, fl)) ||
									(!ll_ref.transcode(fmt, gl.data(), units, 0, 0, 0, fl)))
								{
									case_fail("%s (flags %u): ktx2_transcoder or lowlevel transcode failed", pTag, fl);
									continue;
								}
								if ((!gk.guard_ok()) || (!gl.guard_ok()))
									case_fail("%s (flags %u): wrote past guard bytes", pTag, fl);
								else if (!same(gk.payload(), gl.payload()))
									case_fail("%s (flags %u): ktx2_transcoder output differs from basisu_lowlevel_xubc7_transcoder", pTag, fl);
								else
								{
									for (uint32_t bi = 0; bi < units; bi++)
									{
										astc_helpers::log_astc_block lb;
										if (!astc_helpers::unpack_block(gk.data() + (size_t)bi * 16u, lb, 4, 4) || lb.m_error_flag || !astc_helpers::is_block_xuastc_ldr(lb))
										{
											case_fail("%s (flags %u): ASTC block %u failed unpack/is_block_xuastc_ldr", pTag, fl, bi);
											break;
										}
									}
								}
							}
						};

						if (const input* pKtx2 = find_input((in.m_content + ".ktx2").c_str()))
						{
							check_ktx2_vs_ll(pKtx2->m_data, ll, w, h, "ktx2_vs_ll");
						}
						else if (in.m_source >= 0)
						{
							// Quick tier keeps only .basis in g_ll_inputs: encode a compact XUBC7 .basis+.ktx2 pair to compare
							// ktx2_transcoder vs basisu_lowlevel_xubc7_transcoder in quick tier too.
							basisu::job_pool jp(2);
							basisu::basis_compressor_params cp;
							cp.set_format_mode_and_quality_effort(basis_tex_format::cXUBC7, 100, 0);
							cp.set_srgb_options(false);
							cp.m_status_output = false;
							cp.m_create_ktx2_file = true;
							cp.m_multithreading = true;
							cp.m_pJob_pool = &jp;
							cp.m_source_images.push_back(g_sources[in.m_source].m_ldr);
							basisu::basis_compressor comp;
							if ((!comp.init(cp)) || (comp.process() != basisu::basis_compressor::cECSuccess))
								case_fail("quick ktx2_vs_ll: XUBC7 encode failed");
							else
							{
								input tmp_basis;
								tmp_basis.m_name = in.m_name;
								tmp_basis.m_content = in.m_content;
								tmp_basis.m_kind = container::cBasis;
								tmp_basis.m_fmt = basis_tex_format::cXUBC7;
								tmp_basis.m_data = comp.get_output_basis_file();
								lowlevel tmp_ll;
								if (!tmp_ll.init(tmp_basis))
									case_fail("quick ktx2_vs_ll: lowlevel init failed");
								else
									check_ktx2_vs_ll(comp.get_output_ktx2_file(), tmp_ll, w, h, "quick_ktx2_vs_ll");
							}
						}
						case_end();
					}

					// ETC1S with cDecodeFlagsETC1SHighQualityChromaFiltering (the chroma filter): --quick RGBA32 only.
					if ((c == cETC1S) && ((g_opts.full()) || (fmt == RGBA32)) && (case_begin("ll/%s/%s/hq", in.m_name.c_str(), fmt_name(fmt))))
					{
						compare(o, ll, fmt, w, h, cDecodeFlagsETC1SHighQualityChromaFiltering);
						case_end();
					}

					// XUASTC/ASTC LDR and XUBC7 to ETC2 RGB with cDecodeFlagsNoFullETC2Encoder (--full): transcode_image() must get the decode flags too.
					// With etc2f, on a level of >= 64 blocks the flag must change the low-level output (else this compare couldn't tell); if default-quality
					// etc2f picks plain ETC1 for every block on a smooth gradient (e.g. astc6x6_200x200), verify with cDecodeFlagsHighQuality too.
					if (((c == cXUASTC_ASTC_LDR) || (c == cXUBC7)) && (fmt == transcoder_texture_format::cTFETC2_RGB) &&
						(case_begin("ll/%s/%s/nofull", in.m_name.c_str(), fmt_name(fmt))))
					{
						compare(o, ll, fmt, w, h, cDecodeFlagsNoFullETC2Encoder);
#if AT_HQ_ETC2
						const uint32_t units = out_units(fmt, w, h);
						guarded d, n;
						d.init((size_t)units * unit_bytes(fmt), 0xCD);
						n.init((size_t)units * unit_bytes(fmt), 0xCD);
						if ((units >= 64) && (ll.transcode(fmt, d.data(), units)) && (ll.transcode(fmt, n.data(), units, 0, 0, 0, cDecodeFlagsNoFullETC2Encoder)) &&
							(same(d.payload(), n.payload())))
						{
							compare(o, ll, fmt, w, h, cDecodeFlagsHighQuality | cDecodeFlagsNoFullETC2Encoder);
							if ((!ll.transcode(fmt, d.data(), units, 0, 0, 0, cDecodeFlagsHighQuality)) ||
								(!ll.transcode(fmt, n.data(), units, 0, 0, 0, cDecodeFlagsHighQuality | cDecodeFlagsNoFullETC2Encoder)))
								case_fail("transcode_image() to ETC2_RGB HQ failed during nofull check");
							else if (same(d.payload(), n.payload()))
								case_fail("transcode_image() to ETC2_RGB: cDecodeFlagsNoFullETC2Encoder changed nothing (default or HQ; the compare proves nothing)");
						}
#endif
						case_end();
					}
				}

				if (first_of_class)
				{
					// 64-bit default-pitch boundary for XUASTC/ASTC LDR and XUBC7 uncompressed targets:
					// pitch=0, rows=0, units = w*h - 1 must return false without modifying the output buffer;
					// pitch=0, rows=0, units = w*h must succeed and match basisu_transcoder.
					if (((c == cXUASTC_ASTC_LDR) || (c == cXUBC7)) && (case_begin("ll/%s/default_pitch_bounds", in.m_name.c_str())))
					{
						static const transcoder_texture_format s_uncomp_fmts[] = {
							transcoder_texture_format::cTFRGBA32,
							transcoder_texture_format::cTFRGB565,
							transcoder_texture_format::cTFBGR565,
							transcoder_texture_format::cTFRGBA4444
						};
						for (transcoder_texture_format ufmt : s_uncomp_fmts)
						{
							if (!o.supported(ufmt))
								continue;
							const uint32_t exact_units = w * h;
							const uint32_t ubytes = unit_bytes(ufmt);
							bytes ref;
							if (!level0(o, ufmt, ref, api::cBasis))
							{
								case_fail("%s: reference level0() failed", fmt_name(ufmt));
								break;
							}
							guarded g_short;
							g_short.init((size_t)exact_units * ubytes, 0xA5);
							const bool ok_short = ll.transcode(ufmt, g_short.data(), exact_units - 1u, 0u, 0u, 0u, keyed_flags(in, ufmt, 0u));
							expect_caller_error("basisu_transcoder.cpp", "transcode_image");
							if (ok_short)
							{
								case_fail("%s: pitch=0 rows=0 units=%u (w*h-1) unexpectedly returned true", fmt_name(ufmt), exact_units - 1u);
								break;
							}
							if (!g_short.untouched())
							{
								case_fail("%s: pitch=0 rows=0 units=%u (w*h-1) modified output buffer", fmt_name(ufmt), exact_units - 1u);
								break;
							}
							guarded g_exact;
							g_exact.init((size_t)exact_units * ubytes, 0xCD);
							const bool ok_exact = ll.transcode(ufmt, g_exact.data(), exact_units, 0u, 0u, 0u, keyed_flags(in, ufmt, 0u));
							if (!ok_exact)
							{
								case_fail("%s: pitch=0 rows=0 units=%u (w*h) unexpectedly failed", fmt_name(ufmt), exact_units);
								break;
							}
							if (!g_exact.guard_ok())
							{
								case_fail("%s: pitch=0 rows=0 units=%u (w*h) wrote past guard bytes", fmt_name(ufmt), exact_units);
								break;
							}
							if (!same(g_exact.payload(), ref))
							{
								case_fail("%s: pitch=0 rows=0 units=%u (w*h) output differs from reference", fmt_name(ufmt), exact_units);
								break;
							}
						}
						case_end();
					}

					misuse(o, ll, w, h);
					if ((c == cETC1S) || (c == cUASTC_LDR))
						slices(o, ll, w, h);
				}
			}
		}

		if (group_enabled("ll"))
		{
			check_lowlevel_chroma_threads();
			check_lowlevel_hdr_threads();
		}
	}
} // namespace at
