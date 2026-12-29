// File: at_orient.cpp - basisu_api_test group "orient": Y flipped KTX2 files record KTXorientation "ru" (basis_compressor_params::m_y_flip, CLI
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

// -y_flip, cFlagYFlip / BU_COMP_FLAGS_Y_FLIP). Cases:
// - orient/<format>: every encodable format, 37x29 with mips: without Y flip there's no KTXorientation key; with it the key is exactly "ru\0",
//   the keys are sorted by their bytes with no duplicates, and the file is otherwise identical (header, DFD, SGD, every level's data, the other
//   keys) to the no-flip encode of the source flipped by hand; the transcoder accepts it, texture_unpacker reports "ru", and the .basis output
//   sets its Y flipped flag.
// - orient/types: a 2D array and video frames get "ru"; a cubemap gets no key (KTX2 spec section 3.6: cubemap faces must be "rd") and the
//   one warning line.
// - orient/user_key: a KTXorientation in the C++ params' m_key_values is replaced by "ru" with Y flip (one entry) and kept without it; the
//   reserved key is rejected by basis_compress_internal() and bu_comp_params_add_key_value().
// - orient/capi: basis_compress_internal() with cFlagYFlip and bu_compress_texture() with BU_COMP_FLAGS_Y_FLIP write "ru".
// - orient/pack/<shape>: the basisu_pack path (stage 1 as basisu_pack runs it, pack_texture() / pack_texture_from_comp_ktx2(), then
//   write_ktx2_from_packed() with ktx2_write_params::m_y_flipped), raw and Zstd: BC7 2D / array / cubemap / cube array, A8B8G8R8, BC6H
//   2D / array / cubemap (also with the LDR upconversion keys), ASTC 10x8 (DeblockFilterID) and an ASTC 4x4 cubemap. The Y flipped source
//   packs to the same data as the source flipped by hand; m_y_flipped writes exactly "ru<NUL>" for non-cubemaps and no key for cubemaps
//   (byte-identical to m_y_flipped false); m_y_flipped false writes no key; the exact key list in byte order; ktx2_transcoder reads the KVD
//   and the key, texture_unpacker reports the orientation; stage 1 prints nothing except create_ktx2_file()'s cubemap warning for the ASTC
//   LDR encode.
#include "api_test.h"
#include "../encoder/basisu_wasm_api.h"
#include "../encoder/basisu_tex_unpack.h"
#include "../encoder/basisu_tex_pack.h"
#include "../encoder/basisu_tex_pack_containers.h"
#include "at_stdout_capture.h"
#include <map>
#include <string>
#include <vector>
#include <string.h>

using namespace basist;

namespace at
{
	static const char* const s_orient_warning = "Warning: Y flip: KTX2 cubemap faces must have a top-left origin (KTXorientation \"rd\"), so no KTXorientation key was written\n";

	static basisu::image orient_ldr_image(uint32_t w, uint32_t h, uint32_t seed)
	{
		basisu::image img(w, h);
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++)
				img(x, y).set((int)((x * 255) / (w - 1)) & 255, (int)((y * 255) / (h - 1)) & 255, (int)((x ^ y) * 9 + seed * 40) & 255, 255);
		return img;
	}

	static basisu::imagef orient_hdr_image(uint32_t w, uint32_t h, uint32_t seed)
	{
		basisu::imagef img(w, h);
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++)
				img(x, y).set(0.01f + 4.0f * (float)x / (float)(w - 1), 0.5f + 0.25f * (float)y / (float)(h - 1), 0.1f + 0.05f * (float)((x ^ y ^ seed) & 7), 1.0f);
		return img;
	}

	static bool orient_is_hdr(basis_tex_format f)
	{
		return (f == basis_tex_format::cUASTC_HDR_4x4) || (f == basis_tex_format::cASTC_HDR_6x6) || (f == basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE);
	}

	struct orient_result
	{
		basisu::basis_compressor::error_code m_ec = basisu::basis_compressor::cECFailedInitializing;
		bytes m_basis, m_ktx2;
		std::string m_out;
	};

	// Encodes the images (LDR or HDR) as KTX2 + .basis with mips.
	static orient_result orient_encode(basis_tex_format fmt, basist::basis_texture_type type, const std::vector<basisu::image>& ldr, const std::vector<basisu::imagef>& hdr,
		bool y_flip, const basist::key_value_vec* pKeys = nullptr)
	{
		orient_result r;
		basisu::job_pool jpool(2);
		basisu::basis_compressor_params params;
		const bool no_quality = basis_tex_format_is_astc_ldr(fmt) || (fmt == basis_tex_format::cUASTC_HDR_4x4);
		params.set_format_mode_and_quality_effort(fmt, (fmt == basis_tex_format::cETC1S) ? 100 : (no_quality ? -1 : 75), 1);
		params.set_srgb_options(false);
		params.m_status_output = false;
		params.m_create_ktx2_file = true;
		params.m_tex_type = type;
		params.m_multithreading = true;
		params.m_pJob_pool = &jpool;
		params.m_mip_gen = true;
		params.m_y_flip = y_flip;
		for (const basisu::image& img : ldr)
			params.m_source_images.push_back(img);
		for (const basisu::imagef& img : hdr)
			params.m_source_images_hdr.push_back(img);
		if (pKeys)
			params.m_key_values = *pKeys;
		basisu::basis_compressor comp;
		stdout_capture cap;
		if (comp.init(params))
		{
			r.m_ec = comp.process();
			if (r.m_ec == basisu::basis_compressor::cECSuccess)
			{
				r.m_basis = comp.get_output_basis_file();
				r.m_ktx2 = comp.get_output_ktx2_file();
			}
		}
		r.m_out = cap.finish();
		return r;
	}

	static uint32_t orient_rd32(const bytes& f, size_t ofs)
	{
		return (f.size() >= ofs + 4) ? (f[ofs] | (f[ofs + 1] << 8) | (f[ofs + 2] << 16) | ((uint32_t)f[ofs + 3] << 24)) : 0;
	}

	static uint64_t orient_rd64(const bytes& f, size_t ofs)
	{
		return orient_rd32(f, ofs) | ((uint64_t)orient_rd32(f, ofs + 4) << 32);
	}

	static bytes orient_range(const bytes& f, uint64_t ofs, uint64_t len)
	{
		bytes r;
		if ((ofs <= f.size()) && (len <= f.size() - ofs))
			r.append(f.data() + ofs, (size_t)len);
		return r;
	}

	// The KVD entries straight from the file (KTX 2.0 section 3.11): key (without its NUL) -> raw value bytes, in file order. Returns false if the
	// section is malformed, a key repeats, or the keys aren't in strictly increasing byte order.
	static bool orient_parse_kvd(const bytes& f, std::vector<std::pair<std::string, bytes>>& kvs, std::string& why)
	{
		kvs.clear();
		const uint32_t ofs = orient_rd32(f, 56), len = orient_rd32(f, 60);
		if ((ofs > f.size()) || (len > f.size() - ofs))
		{
			why = "KVD out of bounds";
			return false;
		}
		const size_t end = (size_t)ofs + len;
		size_t p = ofs;
		while (p < end)
		{
			if (p + 4 > end)
			{
				why = "truncated entry length";
				return false;
			}
			const uint32_t kv_len = orient_rd32(f, p);
			p += 4;
			if (kv_len > end - p)
			{
				why = "entry past the KVD";
				return false;
			}
			const uint8_t* pKV = f.data() + p;
			const uint8_t* pNul = (const uint8_t*)memchr(pKV, 0, kv_len);
			if (!pNul)
			{
				why = "key without a NUL";
				return false;
			}
			const std::string key((const char*)pKV, pNul - pKV);
			bytes val;
			val.append(pNul + 1, (size_t)(kv_len - (pNul + 1 - pKV)));
			if (kvs.size() && (memcmp(kvs.back().first.c_str(), key.c_str(), basisu::minimum(kvs.back().first.size(), key.size()) + 1) >= 0))
			{
				why = "keys not sorted, or a duplicate: \"" + kvs.back().first + "\" then \"" + key + "\"";
				return false;
			}
			kvs.push_back(std::make_pair(key, val));
			const size_t pad = (4u - (kv_len & 3u)) & 3u;
			if ((size_t)kv_len + pad > end - p)
			{
				why = "entry padding past the KVD";
				return false;
			}
			for (size_t i = kv_len; i < (size_t)kv_len + pad; i++)
			{
				if (f[p + i] != 0)
				{
					why = "non-zero KVD padding byte";
					return false;
				}
			}
			p += (size_t)kv_len + pad;
		}
		if (p > end)
		{
			why = "KVD overrun";
			return false;
		}
		return true;
	}

	static const bytes* orient_find(const std::vector<std::pair<std::string, bytes>>& kvs, const char* pKey)
	{
		for (const auto& kv : kvs)
			if (kv.first == pKey)
				return &kv.second;
		return nullptr;
	}

	// The keys other than KTXorientation and the encoder's alignment padding key (all 0x7F bytes).
	static std::map<std::string, bytes> orient_other_keys(const std::vector<std::pair<std::string, bytes>>& kvs)
	{
		std::map<std::string, bytes> m;
		for (const auto& kv : kvs)
			if ((kv.first != "KTXorientation") && !(kv.first.size() && ((uint8_t)kv.first[0] == 0x7F)))
				m[kv.first] = kv.second;
		return m;
	}

	// The KTX2 file's KTXorientation value ("" if there's no key, "?" if the KVD is malformed or unsorted, which also fails the case).
	static std::string orient_key(const bytes& f, const char* pWhat)
	{
		std::vector<std::pair<std::string, bytes>> kvs;
		std::string why;
		if (!orient_parse_kvd(f, kvs, why))
		{
			case_fail("%s: bad KVD: %s", pWhat, why.c_str());
			return "?";
		}
		const bytes* pV = orient_find(kvs, "KTXorientation");
		return pV ? std::string((const char*)pV->data(), pV->size()) : std::string();
	}

	static const std::string s_ru("ru\0", 3);

	// with_flip (Y flip) vs no_flip (the source flipped by hand, no Y flip): identical apart from the KVD (KTXorientation, padding) and offsets.
	static void orient_compare(const bytes& a, const bytes& b, const char* pWhat)
	{
		if ((a.size() < 80) || (b.size() < 80) || memcmp(a.data(), b.data(), 48))
		{
			case_fail("%s: the KTX2 headers differ (identifier through dfdByteOffset)", pWhat);
			return;
		}
		if (orient_range(a, orient_rd32(a, 48), orient_rd32(a, 52)) != orient_range(b, orient_rd32(b, 48), orient_rd32(b, 52)))
			case_fail("%s: the DFDs differ", pWhat);
		if (orient_range(a, orient_rd64(a, 64), orient_rd64(a, 72)) != orient_range(b, orient_rd64(b, 64), orient_rd64(b, 72)))
			case_fail("%s: the supercompression global data differs", pWhat);
		const uint32_t levels = basisu::maximum<uint32_t>(1, orient_rd32(a, 40));
		for (uint32_t l = 0; l < levels; l++)
		{
			const size_t li = 80 + (size_t)l * 24;
			const bytes da = orient_range(a, orient_rd64(a, li), orient_rd64(a, li + 8)), db = orient_range(b, orient_rd64(b, li), orient_rd64(b, li + 8));
			if ((!da.size()) || (da != db) || (orient_rd64(a, li + 16) != orient_rd64(b, li + 16)))
				case_fail("%s: level %u's data differs", pWhat, l);
		}
		std::vector<std::pair<std::string, bytes>> ka, kb;
		std::string why;
		if (orient_parse_kvd(a, ka, why) && orient_parse_kvd(b, kb, why) && (orient_other_keys(ka) != orient_other_keys(kb)))
			case_fail("%s: the other keys differ", pWhat);
	}

	// The transcoder accepts the file and transcodes level 0; texture_unpacker reports the orientation.
	static void orient_check_readers(const bytes& f, const char* pExpect, const char* pWhat)
	{
		ktx2_transcoder t;
		ktx2_image_level_info info;
		if ((!t.init(f.data(), f.size_u32())) || (!t.start_transcoding()) || (!t.get_image_level_info(info, 0, 0, 0)))
		{
			case_fail("%s: ktx2_transcoder rejected the file", pWhat);
			return;
		}
		const transcoder_texture_format tf = t.is_hdr() ? transcoder_texture_format::cTFRGBA_HALF : transcoder_texture_format::cTFRGBA32;
		std::vector<uint8_t> buf((size_t)info.m_orig_width * info.m_orig_height * basis_get_bytes_per_block_or_pixel(tf));
		if (!t.transcode_image_level(0, 0, 0, buf.data(), info.m_orig_width * info.m_orig_height, tf))
			case_fail("%s: level 0 didn't transcode", pWhat);
		basisu::texture_unpacker u;
		basisu::unpack_params up;
		std::string err;
		if (!u.init(f.data(), f.size(), up, err))
			case_fail("%s: texture_unpacker::init() failed: %s", pWhat, err.c_str());
		else if (u.get_color_info().m_orientation != pExpect)
			case_fail("%s: texture_unpacker reports orientation \"%s\", expected \"%s\"", pWhat, u.get_color_info().m_orientation.c_str(), pExpect);
	}

	static std::string orient_fmt_id(basis_tex_format fmt)
	{
		std::string s(basis_get_tex_format_name(fmt));
		for (char& c : s)
			if (c == ' ')
				c = '_';
		return s;
	}

	static bytes orient_copy_out(void* p, size_t size)
	{
		bytes r;
		if (p)
		{
			r.resize(size);
			memcpy(r.data(), p, size);
			basisu::basis_free_data(p);
		}
		return r;
	}

	// ---- orient/pack/<shape>: the basisu_pack path. Stage 1 as basisu_pack runs it (basis_compressor process_source_images() with the XUBC7 /
	// UASTC HDR 4x4 prep mode, or process() for basis_compressor's ASTC LDR encoder), then pack_texture() / pack_texture_from_comp_ktx2() and
	// write_ktx2_from_packed() with ktx2_write_params::m_y_flipped.
	struct orient_pack_shape
	{
		const char* m_pName;
		basist::basis_texture_type m_type;
		basisu::dds_output_format m_fmt;
		uint32_t m_images;		// source images (cubemaps: 6 per cube)
		uint32_t m_size;		// 0 = 37x29, else square
		uint32_t m_src;			// 0 = LDR, 1 = HDR
	};

	struct orient_pack_result
	{
		bool m_ok = false;
		std::string m_err, m_out;
		basisu::packed_texture m_tex;
	};

	static orient_pack_result orient_pack(const orient_pack_shape& s, bool y_flip, bool flip_by_hand)
	{
		orient_pack_result r;
		const bool hdr_out = basisu::dds_output_format_is_hdr(s.m_fmt);
		const bool astc_encode = basisu::dds_output_format_is_astc(s.m_fmt) && !hdr_out;
		basisu::job_pool jpool(2);
		basisu::basis_compressor_params p;
		if (astc_encode)
		{
			p.set_format_mode((basist::basis_tex_format)basisu::dds_output_format_to_astc_ldr_mode(s.m_fmt));
			p.m_ktx2_uastc_supercompression = basist::KTX2_SS_NONE;
		}
		else
			p.set_format_mode(hdr_out ? basis_tex_format::cUASTC_HDR_4x4 : basis_tex_format::cXUBC7);
		p.set_srgb_options(true);
		p.m_tex_type = s.m_type;
		p.m_mip_gen = true;
		p.m_create_ktx2_file = true;
		p.m_write_output_basis_or_ktx2_files = false;
		p.m_compute_stats = false;
		p.m_status_output = false;
		p.m_multithreading = true;
		p.m_pJob_pool = &jpool;
		p.m_y_flip = y_flip;
		const uint32_t w = s.m_size ? s.m_size : 37, h = s.m_size ? s.m_size : 29;
		for (uint32_t i = 0; i < s.m_images; i++)
		{
			if (s.m_src == 1)
			{
				basisu::imagef img = orient_hdr_image(w, h, i);
				if (flip_by_hand)
					img.flip_y();
				p.m_source_images_hdr.push_back(img);
			}
			else
			{
				basisu::image img = orient_ldr_image(w, h, i);
				if (flip_by_hand)
					img.flip_y();
				p.m_source_images.push_back(img);
			}
		}
		basisu::basis_compressor comp;
		stdout_capture cap;
		if (!comp.init(p))
			r.m_err = "init() failed";
		else
		{
			const basisu::basis_compressor::error_code ec = astc_encode ? comp.process() : comp.process_source_images();
			if (ec != basisu::basis_compressor::cECSuccess)
				r.m_err = basisu::string_format("stage 1 failed (%u)", (uint32_t)ec);
			else
			{
				basisu::dds_export_params dp(s.m_fmt);
				r.m_ok = astc_encode ? basisu::pack_texture_from_comp_ktx2(r.m_tex, comp, dp, r.m_err) : basisu::pack_texture(r.m_tex, comp, dp, r.m_err, "KTX2");
			}
		}
		r.m_out = cap.finish();
		return r;
	}

	static bytes orient_write_packed(const basisu::packed_texture& tex, bool y_flipped, bool zstd, const char* pWhat)
	{
		basisu::ktx2_write_params kp;
		kp.m_zstd = zstd;
		kp.m_writer = "basisu_api_test";
		kp.m_y_flipped = y_flipped;
		basisu::uint8_vec v;
		std::string err;
		if (!basisu::write_ktx2_from_packed(v, tex, kp, err))
		{
			case_fail("%s: write_ktx2_from_packed() failed: %s", pWhat, err.c_str());
			return bytes();
		}
		bytes b;
		b.append(v.data(), v.size());
		return b;
	}

	// Strips only Tier-2-only [astcg-watchdog] note/warning lines (tier1_invalid=0). Tier-1 failures or any other stray output remain intact so orient still fails on them.
	static std::string orient_strip_tier2_watchdog(const std::string& out)
	{
		if (out.find("[astcg-watchdog]") == std::string::npos)
			return out;
		std::string res;
		size_t pos = 0;
		while (pos < out.size())
		{
			size_t nl = out.find('\n', pos);
			const size_t end = (nl == std::string::npos) ? out.size() : (nl + 1);
			const std::string line = out.substr(pos, end - pos);
			const bool is_t2_only = ((line.find("Note: [astcg-watchdog]") == 0) || (line.find("Warning: [astcg-watchdog]") == 0)) && (line.find("tier1_invalid=0,") != std::string::npos);
			if (!is_t2_only)
				res += line;
			pos = end;
		}
		return res;
	}

	static void check_orient_pack()
	{
		const orient_pack_shape shapes[] =
		{
			{ "2d_bc7", cBASISTexType2D, basisu::cDDSFmtBC7, 1, 0, 0 },
			{ "array_bc7", cBASISTexType2DArray, basisu::cDDSFmtBC7, 3, 0, 0 },
			{ "cubemap_bc7", cBASISTexTypeCubemapArray, basisu::cDDSFmtBC7, 6, 32, 0 },
			{ "cubearray_bc7", cBASISTexTypeCubemapArray, basisu::cDDSFmtBC7, 12, 32, 0 },
			{ "2d_a8b8g8r8", cBASISTexType2D, basisu::cDDSFmtA8B8G8R8, 1, 0, 0 },
			{ "2d_bc6h", cBASISTexType2D, basisu::cDDSFmtBC6H, 1, 0, 1 },
			{ "array_bc6h", cBASISTexType2DArray, basisu::cDDSFmtBC6H, 2, 0, 1 },
			{ "cubemap_bc6h", cBASISTexTypeCubemapArray, basisu::cDDSFmtBC6H, 6, 32, 1 },
			{ "2d_astc_10x8", cBASISTexType2D, basisu::cDDSFmtASTC_10x8, 1, 0, 0 },
			{ "cubemap_astc_4x4", cBASISTexTypeCubemapArray, basisu::cDDSFmtASTC_4x4, 6, 32, 0 },
		};
		for (const orient_pack_shape& s : shapes)
		{
			if (!case_begin("orient/pack/%s", s.m_pName))
				continue;
			const bool cube = (s.m_type == cBASISTexTypeCubemapArray);
			const bool astc_encode = basisu::dds_output_format_is_astc(s.m_fmt) && !basisu::dds_output_format_is_hdr(s.m_fmt);
			// The source Y flipped by the compressor (basisu_pack -y_flip), and flipped by hand with no Y flip.
			const orient_pack_result flip = orient_pack(s, true, false), plain = orient_pack(s, false, true);
			if ((!flip.m_ok) || (!plain.m_ok))
			{
				case_fail("packing failed: \"%s\" / \"%s\"", flip.m_err.c_str(), plain.m_err.c_str());
				case_end();
				continue;
			}
			// -y_flip really flips the pixels: the packed data equals the hand flipped source's.
			if ((flip.m_tex.m_subresources != plain.m_tex.m_subresources) || (flip.m_tex.m_faces != plain.m_tex.m_faces) || (flip.m_tex.m_layers != plain.m_tex.m_layers))
				case_fail("the Y flipped source's packed data differs from the source flipped by hand");
			if (flip.m_tex.is_cubemap() != cube)
				case_fail("is_cubemap() is %u for a %s", (uint32_t)flip.m_tex.is_cubemap(), cube ? "cubemap" : "non-cubemap");
			// Stage 1 prints nothing, except the ASTC LDR encode's create_ktx2_file() cubemap warning (basisu_pack then doesn't print its own).
			const std::string expect_out = (astc_encode && cube) ? s_orient_warning : "";
			const std::string flip_out = orient_strip_tier2_watchdog(flip.m_out);
			const std::string plain_out = orient_strip_tier2_watchdog(plain.m_out);
			if ((flip_out != expect_out) || plain_out.size())
				case_fail("stage 1 printed \"%s\" / \"%s\", expected \"%s\" / \"\"", flip_out.c_str(), plain_out.c_str(), expect_out.c_str());

			// Raw and Zstd; HDR also with the LDR upconversion keys set on the packed texture (as pack_texture() sets them for upconverted LDR
			// inputs, which come from files: they sort after KTXwriter).
			for (uint32_t variant = 0; variant < (flip.m_tex.m_hdr ? 4u : 2u); variant++)
			{
				const uint32_t zstd = variant & 1;
				basisu::packed_texture ftex(flip.m_tex), ptex(plain.m_tex);
				if (variant >= 2)
				{
					ftex.m_upconverted_ldr = ptex.m_upconverted_ldr = true;
					ftex.m_ldr_upconversion_nit_multiplier = ptex.m_ldr_upconversion_nit_multiplier = 80.0f;
					ftex.m_ldr_upconversion_srgb_to_linear = ptex.m_ldr_upconversion_srgb_to_linear = (variant == 3);
				}
				const std::string what = basisu::string_format("%s%s%s", s.m_pName, zstd ? " zstd" : "", (variant >= 2) ? " upconv keys" : "");
				const char* pWhat = what.c_str();
				const bytes kf = orient_write_packed(ftex, true, zstd != 0, pWhat);
				const bytes kn = orient_write_packed(ftex, false, zstd != 0, pWhat);
				const bytes kp = orient_write_packed(ptex, false, zstd != 0, pWhat);
				if ((!kf.size()) || (!kn.size()) || (!kp.size()))
					continue;

				// m_y_flipped false (the default every other caller uses) writes exactly what it wrote before: no key.
				if (kn != kp)
					case_fail("%s: m_y_flipped false: the files differ for identical packed data", pWhat);
				if (orient_key(kp, pWhat).size())
					case_fail("%s: m_y_flipped false wrote a KTXorientation key", pWhat);

				const std::string k = orient_key(kf, pWhat);	// also fails an unsorted or duplicated key
				if (k != (cube ? std::string() : s_ru))
					case_fail("%s: m_y_flipped true: KTXorientation is \"%s\" (%u bytes), expected %s", pWhat, k.c_str(), (uint32_t)k.size(), cube ? "no key" : "\"ru\\0\"");
				if (cube && (kf != kp))
					case_fail("%s: a Y flipped cubemap's file isn't identical to the unflipped one", pWhat);
				orient_compare(kf, kp, pWhat);

				// The exact key list, in byte order.
				std::vector<std::string> expect_keys;
				if (ftex.m_deblock_filter_id.size())
					expect_keys.push_back(BASISU_DEBLOCK_FILTER_ID_NAME);
				if (ftex.m_hdr)
					expect_keys.push_back("KTXmapRange");
				if (!cube)
					expect_keys.push_back("KTXorientation");
				expect_keys.push_back("KTXwriter");
				if (ftex.m_upconverted_ldr)
				{
					expect_keys.push_back("LDRUpconversionMultiplier");
					if (ftex.m_ldr_upconversion_srgb_to_linear)
						expect_keys.push_back("LDRUpconversionSRGBToLinear");
				}
				std::vector<std::pair<std::string, bytes>> kvs;
				std::string why;
				std::vector<std::string> got_keys;
				if (orient_parse_kvd(kf, kvs, why))
					for (const auto& kv : kvs)
						got_keys.push_back(kv.first);
				if (got_keys != expect_keys)
				{
					std::string g, e;
					for (const std::string& x : got_keys) g += x + " ";
					for (const std::string& x : expect_keys) e += x + " ";
					case_fail("%s: keys [%s], expected [%s]", pWhat, g.c_str(), e.c_str());
				}
				if ((s.m_fmt == basisu::cDDSFmtASTC_10x8) && !ftex.m_deblock_filter_id.size())
					case_fail("%s: no DeblockFilterID key (ASTC 10x8 deblocks by default)", pWhat);

				// basisu's KTX2 readers: ktx2_transcoder (its own KVD parse and key lookup) for the formats it reads, and texture_unpacker for all.
				ktx2_transcoder t;
				const bool transcoder_reads = (s.m_fmt != basisu::cDDSFmtA8B8G8R8);
				if (transcoder_reads)
				{
					if (!t.init(kf.data(), kf.size_u32()))
						case_fail("%s: ktx2_transcoder::init() rejected the file", pWhat);
					else
					{
						const basisu::uint8_vec* pV = t.find_key("KTXorientation");
						const std::string tv = pV ? std::string((const char*)pV->data(), pV->size()) : std::string();
						// (the transcoder adds a NUL to every value it reads)
						if (tv != (k.size() ? k + std::string(1, '\0') : std::string()))
							case_fail("%s: ktx2_transcoder::find_key(\"KTXorientation\") is \"%s\" (%u bytes), the file's KVD has \"%s\" (%u bytes)", pWhat, tv.c_str(), (uint32_t)tv.size(), k.c_str(), (uint32_t)k.size());
						if (t.get_key_values().size() != expect_keys.size())
							case_fail("%s: ktx2_transcoder read %u keys, expected %u", pWhat, t.get_key_values().size_u32(), (uint32_t)expect_keys.size());
					}
					orient_check_readers(kf, cube ? "" : "ru", pWhat);
				}
				else
				{
					basisu::texture_unpacker u;
					basisu::unpack_params up;
					std::string err;
					if (!u.init(kf.data(), kf.size(), up, err))
						case_fail("%s: texture_unpacker::init() failed: %s", pWhat, err.c_str());
					else if (u.get_color_info().m_orientation != (cube ? "" : "ru"))
						case_fail("%s: texture_unpacker reports orientation \"%s\"", pWhat, u.get_color_info().m_orientation.c_str());
				}
			}
			case_end();
		}
	}

	void check_orient()
	{
		if (!group_enabled("orient"))
			return;

		check_orient_pack();

		// ---- orient/<format>
		for (uint32_t f = 0; f <= (uint32_t)basis_tex_format::cXUBC7; f++)
		{
			const basis_tex_format fmt = (basis_tex_format)f;
			if (!case_begin("orient/%s", orient_fmt_id(fmt).c_str()))
				continue;
			const char* pName = basis_get_tex_format_name(fmt);
			std::vector<basisu::image> ldr, ldr_flipped;
			std::vector<basisu::imagef> hdr, hdr_flipped;
			if (orient_is_hdr(fmt))
			{
				hdr.push_back(orient_hdr_image(37, 29, 1));
				hdr_flipped = hdr;
				hdr_flipped[0].flip_y();
			}
			else
			{
				ldr.push_back(orient_ldr_image(37, 29, 1));
				ldr_flipped = ldr;
				ldr_flipped[0].flip_y();
			}
			const orient_result flip = orient_encode(fmt, cBASISTexType2D, ldr, hdr, true);
			const orient_result plain = orient_encode(fmt, cBASISTexType2D, ldr_flipped, hdr_flipped, false);
			if ((flip.m_ec != basisu::basis_compressor::cECSuccess) || (plain.m_ec != basisu::basis_compressor::cECSuccess))
				case_fail("%s: encode failed (%u, %u)", pName, (uint32_t)flip.m_ec, (uint32_t)plain.m_ec);
			else
			{
				const std::string kf = orient_key(flip.m_ktx2, pName), kp = orient_key(plain.m_ktx2, pName);
				if (kf != s_ru)
					case_fail("%s: Y flipped KTXorientation is \"%s\" (%u bytes), expected \"ru\\0\"", pName, kf.c_str(), (uint32_t)kf.size());
				if (kp.size())
					case_fail("%s: the no-flip file has a KTXorientation key \"%s\"", pName, kp.c_str());
				orient_compare(flip.m_ktx2, plain.m_ktx2, pName);
				orient_check_readers(flip.m_ktx2, "ru", pName);
				orient_check_readers(plain.m_ktx2, "", pName);
				basisu_transcoder bt;
				basisu_file_info fa, fb;
				if ((!bt.get_file_info(flip.m_basis.data(), flip.m_basis.size_u32(), fa)) || (!bt.get_file_info(plain.m_basis.data(), plain.m_basis.size_u32(), fb)) ||
					(!fa.m_y_flipped) || fb.m_y_flipped)
					case_fail("%s: the .basis Y flipped flags are %u (Y flip) and %u (none)", pName, (uint32_t)fa.m_y_flipped, (uint32_t)fb.m_y_flipped);
				const std::string flip_out = orient_strip_tier2_watchdog(flip.m_out);
				const std::string plain_out = orient_strip_tier2_watchdog(plain.m_out);
				if (flip_out.size() || plain_out.size())
					case_fail("%s: the encodes printed \"%s\" / \"%s\"", pName, flip_out.c_str(), plain_out.c_str());
			}
			case_end();
		}

		// ---- orient/types
		if (case_begin("orient/types"))
		{
			struct type_case { const char* m_pName; basist::basis_texture_type m_type; basis_tex_format m_fmt; uint32_t m_images; uint32_t m_size; bool m_key; };
			const type_case cases[] =
			{
				{ "array", cBASISTexType2DArray, basis_tex_format::cXUASTC_LDR_6x6, 2, 37, true },
				{ "video", cBASISTexTypeVideoFrames, basis_tex_format::cETC1S, 2, 37, true },
				{ "cubemap", cBASISTexTypeCubemapArray, basis_tex_format::cUASTC_LDR_4x4, 6, 32, false },
				{ "cubemap_hdr", cBASISTexTypeCubemapArray, basis_tex_format::cUASTC_HDR_4x4, 6, 32, false },
			};
			for (const type_case& tc : cases)
			{
				for (uint32_t y_flip = 0; y_flip < 2; y_flip++)
				{
					std::vector<basisu::image> ldr;
					std::vector<basisu::imagef> hdr;
					for (uint32_t i = 0; i < tc.m_images; i++)
					{
						if (orient_is_hdr(tc.m_fmt))
							hdr.push_back(orient_hdr_image(tc.m_size, tc.m_size, i));
						else
							ldr.push_back(orient_ldr_image(tc.m_size, tc.m_size, i));
					}
					const orient_result r = orient_encode(tc.m_fmt, tc.m_type, ldr, hdr, y_flip != 0);
					if (r.m_ec != basisu::basis_compressor::cECSuccess)
					{
						case_fail("%s: encode failed (%u)", tc.m_pName, (uint32_t)r.m_ec);
						continue;
					}
					const std::string k = orient_key(r.m_ktx2, tc.m_pName);
					const std::string expect = (y_flip && tc.m_key) ? s_ru : std::string();
					if (k != expect)
						case_fail("%s%s: KTXorientation is \"%s\" (%u bytes), expected \"%s\"", tc.m_pName, y_flip ? " Y flipped" : "", k.c_str(), (uint32_t)k.size(), expect.c_str());
					const std::string expect_out = (y_flip && !tc.m_key) ? s_orient_warning : "";
					const std::string r_out = orient_strip_tier2_watchdog(r.m_out);
					if (r_out != expect_out)
						case_fail("%s%s: printed \"%s\", expected \"%s\"", tc.m_pName, y_flip ? " Y flipped" : "", r_out.c_str(), expect_out.c_str());
					orient_check_readers(r.m_ktx2, (y_flip && tc.m_key) ? "ru" : "", tc.m_pName);
				}
			}
			case_end();
		}

		// ---- orient/user_key
		if (case_begin("orient/user_key"))
		{
			std::vector<basisu::image> ldr(1, orient_ldr_image(37, 29, 2));
			basist::key_value_vec keys;
			basist::add_key_value(keys, "KTXorientation", "rd");
			basist::add_key_value(keys, "ApiTestKey", "x");
			for (uint32_t y_flip = 0; y_flip < 2; y_flip++)
			{
				const orient_result r = orient_encode(basis_tex_format::cUASTC_LDR_4x4, cBASISTexType2D, ldr, std::vector<basisu::imagef>(), y_flip != 0, &keys);
				if (r.m_ec != basisu::basis_compressor::cECSuccess)
				{
					case_fail("encode failed (%u)", (uint32_t)r.m_ec);
					continue;
				}
				// orient_key() also fails a duplicate key.
				const std::string k = orient_key(r.m_ktx2, "user_key");
				const std::string expect = y_flip ? s_ru : std::string("rd\0", 3);
				if (k != expect)
					case_fail("Y flip %u with a user KTXorientation \"rd\": the key is \"%s\" (%u bytes)", y_flip, k.c_str(), (uint32_t)k.size());
				std::vector<std::pair<std::string, bytes>> kvs;
				std::string why;
				if (!orient_parse_kvd(r.m_ktx2, kvs, why))
					case_fail("Y flip %u: bad KVD: %s", y_flip, why.c_str());
				else
				{
					const bytes* pApi = orient_find(kvs, "ApiTestKey");
					const std::string api_val = pApi ? std::string((const char*)pApi->data(), pApi->size()) : std::string();
					if (api_val != std::string("x\0", 2))
						case_fail("Y flip %u: ApiTestKey is \"%s\" (%u bytes), expected \"x\\0\"", y_flip, api_val.c_str(), (uint32_t)api_val.size());
				}
			}

			// The C/C++ flat APIs reject the reserved key.
			basisu::vector<basisu::image> src;
			src.push_back(ldr[0]);
			basisu::basis_compress_extra_params extra;
			basist::add_key_value(extra.m_key_values, "KTXorientation", "ru");
			size_t size = 0;
			stdout_capture cap;
			void* p = basisu::basis_compress_internal(basis_tex_format::cUASTC_LDR_4x4, &src, nullptr, basisu::cFlagKTX2 | basisu::cFlagYFlip, 0.0f, &size, nullptr, -1, 0, nullptr, &extra);
			cap.finish();
			if (p)
			{
				basisu::basis_free_data(p);
				case_fail("basis_compress_internal() accepted a user KTXorientation key");
			}
			const uint64_t params = bu_new_comp_params();
			const char key[] = "KTXorientation", val[] = "ru";
			const uint64_t ko = bu_alloc(sizeof(key)), vo = bu_alloc(sizeof(val));
			memcpy((void*)(uintptr_t)ko, key, sizeof(key));
			memcpy((void*)(uintptr_t)vo, val, sizeof(val));
			if (bu_comp_params_add_key_value(params, ko, (uint32_t)strlen(key), vo, sizeof(val)))
				case_fail("bu_comp_params_add_key_value() accepted KTXorientation");
			bu_free(ko);
			bu_free(vo);
			bu_delete_comp_params(params);
			case_end();
		}

		// ---- orient/capi
		if (case_begin("orient/capi"))
		{
			const basisu::image img = orient_ldr_image(37, 29, 3);
			basisu::image img_flipped = img;
			img_flipped.flip_y();
			basisu::vector<basisu::image> src, src_flipped;
			src.push_back(img);
			src_flipped.push_back(img_flipped);

			// Reference unflipped encodes of the hand-flipped image, so we verify actual pixel flipping as well as metadata.
			size_t ref_a_size = 0;
			void* pRefA = basisu::basis_compress_internal(basis_tex_format::cUASTC_LDR_4x4, &src_flipped, nullptr,
				basisu::cFlagKTX2 | basisu::cFlagThreaded, 0.0f, &ref_a_size, nullptr, -1, 0);
			const bytes ref_a = orient_copy_out(pRefA, ref_a_size);
			bytes ref_b;
			{
				const uint64_t params = bu_new_comp_params();
				const uint64_t ofs = bu_alloc((uint64_t)img_flipped.get_total_pixels() * 4);
				memcpy((void*)(uintptr_t)ofs, img_flipped.get_ptr(), (size_t)img_flipped.get_total_pixels() * 4);
				if (bu_comp_params_set_image_rgba32(params, 0, ofs, img_flipped.get_width(), img_flipped.get_height(), img_flipped.get_width() * 4) &&
					bu_compress_texture(params, (uint32_t)basis_tex_format::cETC1S, 75, 1, (uint64_t)BU_COMP_FLAGS_KTX2_OUTPUT | BU_COMP_FLAGS_THREADED, 0.0f))
				{
					ref_b.resize((size_t)bu_comp_params_get_comp_data_size(params));
					memcpy(ref_b.data(), (const void*)(uintptr_t)bu_comp_params_get_comp_data_ofs(params), ref_b.size());
				}
				bu_free(ofs);
				bu_delete_comp_params(params);
			}
			if ((!ref_a.size()) || (!ref_b.size()))
				case_fail("hand-flipped reference encode failed");

			// Verifies decoded top vs bottom row green gradient (row 0 = 0, row H-1 = 255 in unflipped; reversed when flipped).
			auto check_pixels_orientation = [](const bytes& f, bool flipped, const char* pWhat)
			{
				ktx2_transcoder t;
				ktx2_image_level_info info;
				if ((!t.init(f.data(), f.size_u32())) || (!t.start_transcoding()) || (!t.get_image_level_info(info, 0, 0, 0)))
				{
					case_fail("%s: failed to decode for pixel orientation check", pWhat);
					return;
				}
				std::vector<uint8_t> rgba((size_t)info.m_orig_width * info.m_orig_height * 4);
				if (!t.transcode_image_level(0, 0, 0, rgba.data(), info.m_orig_width * info.m_orig_height, transcoder_texture_format::cTFRGBA32))
				{
					case_fail("%s: RGBA32 transcode failed for pixel orientation check", pWhat);
					return;
				}
				uint32_t top_g = 0, bot_g = 0;
				for (uint32_t x = 0; x < info.m_orig_width; x++)
				{
					top_g += rgba[(size_t)x * 4 + 1];
					bot_g += rgba[((size_t)(info.m_orig_height - 1) * info.m_orig_width + x) * 4 + 1];
				}
				top_g /= info.m_orig_width;
				bot_g /= info.m_orig_width;
				const bool ok = flipped ? ((top_g > 220) && (bot_g < 35)) : ((top_g < 35) && (bot_g > 220));
				if (!ok)
					case_fail("%s (y_flip %u): decoded rows aren't %s (mean G top=%u, bottom=%u)", pWhat, (uint32_t)flipped, flipped ? "flipped" : "unflipped", top_g, bot_g);
			};

			for (uint32_t y_flip = 0; y_flip < 2; y_flip++)
			{
				size_t size = 0;
				// (size is read after the call returns: not in the same argument list, whose evaluation order is unspecified)
				void* pComp = basisu::basis_compress_internal(basis_tex_format::cUASTC_LDR_4x4, &src, nullptr,
					basisu::cFlagKTX2 | basisu::cFlagThreaded | (y_flip ? (uint32_t)basisu::cFlagYFlip : 0u), 0.0f, &size, nullptr, -1, 0);
				const bytes a = orient_copy_out(pComp, size);
				if (!a.size())
					case_fail("basis_compress_internal() failed (Y flip %u)", y_flip);
				else
				{
					if (orient_key(a, "basis_compress_internal") != (y_flip ? s_ru : std::string()))
						case_fail("basis_compress_internal(), Y flip %u: wrong KTXorientation", y_flip);
					orient_check_readers(a, y_flip ? "ru" : "", "basis_compress_internal");
					check_pixels_orientation(a, y_flip != 0, "basis_compress_internal");
					if (y_flip && ref_a.size())
						orient_compare(a, ref_a, "basis_compress_internal");
				}

				const uint64_t params = bu_new_comp_params();
				const uint64_t ofs = bu_alloc((uint64_t)img.get_total_pixels() * 4);
				memcpy((void*)(uintptr_t)ofs, img.get_ptr(), (size_t)img.get_total_pixels() * 4);
				bytes b;
				if (bu_comp_params_set_image_rgba32(params, 0, ofs, img.get_width(), img.get_height(), img.get_width() * 4) &&
					bu_compress_texture(params, (uint32_t)basis_tex_format::cETC1S, 75, 1, (uint64_t)BU_COMP_FLAGS_KTX2_OUTPUT | BU_COMP_FLAGS_THREADED | (y_flip ? BU_COMP_FLAGS_Y_FLIP : 0), 0.0f))
				{
					b.resize((size_t)bu_comp_params_get_comp_data_size(params));
					memcpy(b.data(), (const void*)(uintptr_t)bu_comp_params_get_comp_data_ofs(params), b.size());
				}
				if (!b.size())
					case_fail("bu_compress_texture() failed (Y flip %u)", y_flip);
				else
				{
					if (orient_key(b, "bu_compress_texture") != (y_flip ? s_ru : std::string()))
						case_fail("bu_compress_texture(), Y flip %u: wrong KTXorientation", y_flip);
					orient_check_readers(b, y_flip ? "ru" : "", "bu_compress_texture");
					check_pixels_orientation(b, y_flip != 0, "bu_compress_texture");
					if (y_flip && ref_b.size())
						orient_compare(b, ref_b, "bu_compress_texture");
				}
				bu_free(ofs);
				bu_delete_comp_params(params);
			}
			case_end();
		}
	}
} // namespace at
