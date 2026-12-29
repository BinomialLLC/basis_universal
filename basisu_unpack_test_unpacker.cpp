// basisu_unpack_test_unpacker.cpp
// Copyright (C) 2019-2026 Binomial LLC. All Rights Reserved.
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
// Self test: texture_unpacker: routing (transcoder vs fallback), the ASTC LDR rewrap, .basis / Basis KTX2 (video, non-uniform arrays, key/values),
// map range, hardening.
#include "basisu_unpack_test.h"

// Exact comparison of two decoded images (kind, size, every value; NaNs equal). The number of differing values (1 for a shape mismatch).
uint32_t diff_images(const unpacked_image& a, const unpacked_image& b)
{
	if ((a.m_kind != b.m_kind) || (a.m_width != b.m_width) || (a.m_height != b.m_height))
		return 1;
	uint32_t bad = 0;
	for (uint32_t y = 0; y < a.m_height; y++)
		for (uint32_t x = 0; x < a.m_width; x++)
			for (uint32_t c = 0; c < 4; c++)
			{
				bool same;
				if (a.m_kind == unpacked_kind::cLDR8)
					same = a.m_ldr(x, y)[c] == b.m_ldr(x, y)[c];
				else if (a.m_kind == unpacked_kind::cUNorm16)
					same = a.get_u16_ptr(x, y)[c] == b.get_u16_ptr(x, y)[c];
				else
					same = same_float(a.m_float(x, y)[c], b.m_float(x, y)[c]);
				if (!same)
					bad++;
			}
	return bad;
}

// Every image of an in-memory file through texture_unpacker.
bool unpacker_decode(const uint8_vec& d, const unpack_params& p, basisu::vector<unpacked_subresource>& out, unpack_route* pRoute, std::string& err)
{
	texture_unpacker u;
	if (!u.init(d.data(), d.size(), p, err))
		return false;
	if (pRoute)
		*pRoute = u.get_info().m_route;
	return u.unpack_all(out, err);
}

unpack_params unpack_params_with_flags(uint32_t flags, bool use_transcoder)
{
	unpack_params p;
	p.m_decode_flags = flags;
	p.m_use_transcoder = use_transcoder;
	return p;
}

// KTX2 3.7: if f is a KTX2 whose levelCount is exactly the full mip chain, the same file with levelCount + 1 must fail texture_unpacker::init()
// with texture_file_reader's full chain error, for Basis Universal textures too (not "read it with the transcoder"); so must its 80-byte header
// alone (79 bytes: too small). Headers with another, more specific problem keep that error with an oversized levelCount (30): 1D, 3D, 0x0,
// faceCount 2, and vkFormat 41 (standard files) or typeSize 0 (Basis files) give the same error as with the file's own levelCount, never the
// full chain one. Returns true if f was tested.
static bool check_ktx2_levelcount_over(const uint8_vec& f, const char* pName)
{
	if ((f.size() < 80) || (detect_texture_container(f.data(), f.size()) != texture_container::cKTX2))
		return false;
	const uint32_t vk = read_le_dword(&f[12]), w = read_le_dword(&f[20]), h = read_le_dword(&f[24]), d = read_le_dword(&f[28]), levels = read_le_dword(&f[40]);
	// The reader's own Basis-family test (read_ktx2()): vkFormat 0, or a Basis supercompression scheme (1 = BasisLZ, >= 4).
	const uint32_t scheme = read_le_dword(&f[44]);
	const bool basis_family = !vk || (scheme == 1) || (scheme >= 4);
	const uint32_t max_levels = get_max_mip_levels(w, h, d);
	if (d || (levels != max_levels))
		return false;
	const std::string want = string_format("KTX2: %u mip levels, more than the full chain (%u) for %ux%u", max_levels + 1, max_levels, w, h);
	uint8_vec over(f);
	write_le_dword(&over[40], max_levels + 1);
	for (uint32_t k = 0; k < 3; k++)
	{
		uint8_vec t(over);
		if (k)
			t.resize((k == 1) ? 80 : 79);
		const std::string& expect = (k == 2) ? std::string("KTX2: file too small for the header (80 bytes)") : want;
		texture_unpacker u;
		std::string err;
		check(!u.init(t.data(), t.size(), unpack_params(), err) && (err == expect), "%s with levelCount %u (the full chain + 1)%s: expected \"%s\", got \"%s\"",
			pName, max_levels + 1, k ? ((k == 1) ? ", 80-byte header only" : ", 79 bytes") : "", expect.c_str(), err.c_str());
	}

	struct variant { const char* m_pName; uint32_t m_ofs[2], m_val[2]; };
	static const variant s_variants[] =
	{
		{ "1D (pixelHeight 0)", { 24, 24 }, { 0, 0 } },
		{ "3D (pixelDepth 4)", { 28, 28 }, { 4, 4 } },
		{ "0x0", { 20, 24 }, { 0, 0 } },
		{ "faceCount 2", { 36, 36 }, { 2, 2 } },
		{ "vkFormat 41", { 12, 12 }, { 41, 41 } },
		{ "typeSize 0", { 16, 16 }, { 0, 0 } },
	};
	for (const variant& v : s_variants)
	{
		if ((v.m_ofs[0] == 12) && basis_family)
			continue;	// vkFormat 41: standard files only (a Basis file with vkFormat 41 is still a Basis texture when its scheme is a Basis one)
		if ((v.m_ofs[0] == 16) && !basis_family)
			continue;	// typeSize 0: Basis files only (the reader accepts other typeSizes on standard block formats)
		uint8_vec base(f);
		for (uint32_t i = 0; i < 2; i++)
			write_le_dword(&base[v.m_ofs[i]], v.m_val[i]);
		uint8_vec big(base);
		write_le_dword(&big[40], 30);
		texture_unpacker ub, ug;
		std::string err_base, err_big;
		const bool base_ok = ub.init(base.data(), base.size(), unpack_params(), err_base), big_ok = ug.init(big.data(), big.size(), unpack_params(), err_big);
		check(!base_ok && !big_ok && (err_big == err_base) && (err_big.find("full chain") == std::string::npos) && (err_big.find("read it with the transcoder") == std::string::npos),
			"%s, %s with levelCount 30: expected its own specific error \"%s\", got \"%s\" (opened %d/%d)", pName, v.m_pName, err_base.c_str(), err_big.c_str(),
			base_ok, big_ok);
	}
	return true;
}

// Routing of the reader corpus (every basisu_pack format x container x shape) by the transcoders' own verdicts, transcoder vs fallback equality
// (deblocking off) and both vs unpack_packed_subresource().
void test_unpacker_routing(basisu::rand& rng)
{
	test_begin_group("unpacker routing, vs fallback");

	basisu::vector<packed_texture> texs;
	basisu::vector<reader_test_file> files;
	build_reader_corpus(rng, texs, files);

	uint32_t route_counts[8] = { 0 }, images = 0;
	uint32_t lc_tested = 0, lc_bc = 0, lc_astc = 0, lc_1x1 = 0;
	for (const reader_test_file& f : files)
	{
		const packed_texture& tex = texs[f.m_tex_index];
		// Each full-chain KTX2 with levelCount + 1: the reader's full chain error, and its variants' specific errors (the file itself opens below).
		if (check_ktx2_levelcount_over(f.m_data, f.m_name.c_str()))
		{
			const unpack_format lf = packed_to_unpack_format(tex.m_format);
			lc_tested++;
			lc_bc += (lf == unpack_format::cBC7) ? 1 : 0;
			lc_astc += unpack_format_is_astc(lf) ? 1 : 0;
			lc_1x1 += ((tex.m_width == 1) && (tex.m_height == 1)) ? 1 : 0;
		}
		const texture_container c = detect_texture_container(f.m_data.data(), f.m_data.size());
		bool ktx2_ok = false, dds_ok = false;
		if (c == texture_container::cKTX2)
		{
			basist::ktx2_transcoder t;
			ktx2_ok = t.init(f.m_data.data(), f.m_data.size_u32()) && t.start_transcoding();
		}
		else if (c == texture_container::cDDS)
		{
			basist::dds_transcoder t;
			dds_ok = t.init(f.m_data.data(), f.m_data.size_u32()) && t.start_transcoding();
		}
		const unpack_format uf = packed_to_unpack_format(tex.m_format);
		const bool astc_ldr = unpack_format_is_astc(uf) && !dds_output_format_is_astc_hdr(tex.m_format);
		unpack_route want = unpack_route::cReader;
		if (ktx2_ok)
			want = unpack_route::cKTX2Transcoder;
		else if (dds_ok)
			want = unpack_route::cDDSTranscoder;
		else if (astc_ldr)
			want = unpack_route::cASTCRewrap;

		std::string err;
		texture_unpacker u, uf_;
		if (!u.init(f.m_data.data(), f.m_data.size(), unpack_params_with_flags(basist::cDecodeFlagsNoDeblockFiltering), err) ||
			!uf_.init(f.m_data.data(), f.m_data.size(), unpack_params_with_flags(basist::cDecodeFlagsNoDeblockFiltering, false), err))
		{
			check(false, "%s: init failed: %s", f.m_name.c_str(), err.c_str());
			continue;
		}
		route_counts[(uint32_t)u.get_info().m_route]++;
		check(u.get_info().m_route == want, "%s: route %s, expected %s", f.m_name.c_str(), get_unpack_route_name(u.get_info().m_route), get_unpack_route_name(want));
		check(uf_.get_info().m_route == unpack_route::cReader, "%s: -no_transcoder route %s", f.m_name.c_str(), get_unpack_route_name(uf_.get_info().m_route));
		// (Container aliases: BC1 in KTX1/KTX2 RGB enums is BC1 RGB, ETC1 in KTX2 is ETC2 RGB, PVRTC1 RGB in KTX2 is the RGBA vkFormat.)
		const unpack_format got = u.get_format();
		check((got == uf) || ((uf == unpack_format::cBC1) && (got == unpack_format::cBC1_RGB)) || ((uf == unpack_format::cETC1) && (got == unpack_format::cETC2_RGB)) ||
			((uf == unpack_format::cPVRTC1_4_RGB) && (got == unpack_format::cPVRTC1_4_RGBA)) || (uf == unpack_format::cUncompressed),
			"%s: format %s, expected %s", f.m_name.c_str(), get_unpack_format_name(u.get_format()), get_unpack_format_name(uf));
		check(u.get_num_images() == uf_.get_num_images(), "%s: image counts", f.m_name.c_str());

		for (uint32_t i = 0; i < u.get_num_images(); i++)
		{
			uint32_t layer = 0, face = 0, level = 0;
			u.get_image_coords(i, layer, face, level);
			unpacked_image a, b;
			if (!u.unpack(layer, face, level, a, err) || !uf_.unpack(layer, face, level, b, err))
			{
				check(false, "%s image %u: %s", f.m_name.c_str(), i, err.c_str());
				continue;
			}
			const uint32_t d = diff_images(a, b);
			check(!d, "%s layer %u face %u level %u: transcoder (%s) vs fallback: %u values differ", f.m_name.c_str(), layer, face, level,
				get_unpack_route_name(u.get_info().m_route), d);
			const uint32_t pl = f.m_astc_single ? f.m_layer : layer, pf = f.m_astc_single ? f.m_face : face, pv = f.m_astc_single ? f.m_level : level;
			const uint32_t bad = compare_with_packed(a, tex, pl, pf, pv, u.get_info().m_astc_srgb, err);
			check(!bad, "%s layer %u face %u level %u: %u values differ from unpack_packed_subresource() %s", f.m_name.c_str(), layer, face, level, bad, err.c_str());

			// Raw data: the same bytes on both paths.
			texture_image_data da, db;
			check(u.get_image_data(layer, face, level, da, err) && uf_.get_image_data(layer, face, level, db, err) && (da.m_size == db.m_size) &&
				(da.m_format == db.m_format) && !memcmp(da.m_pData, db.m_pData, da.m_size), "%s image %u: raw data differs", f.m_name.c_str(), i);
			images++;
		}

		// unpack_all() matches unpack(), also threaded on the reader path.
		const bool use_transcoder = (rng.urand32() & 1) != 0;
		unpack_params pt = unpack_params_with_flags(basist::cDecodeFlagsNoDeblockFiltering, use_transcoder);
		pt.m_max_threads = 3;
		basisu::vector<unpacked_subresource> all;
		if (unpacker_decode(f.m_data, pt, all, nullptr, err))
		{
			for (const unpacked_subresource& s : all)
			{
				unpacked_image b;
				uf_.unpack(s.m_layer, s.m_face, s.m_level, b, err);
				check(!diff_images(s.m_image, b), "%s: unpack_all() differs (layer %u face %u level %u)", f.m_name.c_str(), s.m_layer, s.m_face, s.m_level);
			}
		}
		else
			check(false, "%s: unpack_all failed: %s", f.m_name.c_str(), err.c_str());
	}

	check(lc_bc && lc_astc && lc_1x1, "KTX2 levelCount + 1: %u files tested (BC7 %u, ASTC %u, 1x1 %u), expected each kind", lc_tested, lc_bc, lc_astc, lc_1x1);

	char note[200];
	snprintf(note, sizeof(note), "(%u files, %u images; routes: reader %u, ktx2 %u, dds %u, rewrap %u)", files.size_u32(), images,
		route_counts[(int)unpack_route::cReader], route_counts[(int)unpack_route::cKTX2Transcoder], route_counts[(int)unpack_route::cDDSTranscoder],
		route_counts[(int)unpack_route::cASTCRewrap]);
	test_end_group(note);
}

// ASTC LDR (plan sections 2.7, 11.3): KTX1, KTX2 and .astc twins decode identically with an explicit deblocking flag; the defaults follow each
// file's DeblockFilterID; a profile override rewraps a KTX2; -no_transcoder equals deblocking off.
void test_unpacker_rewrap(basisu::rand& rng)
{
	test_begin_group("unpacker ASTC LDR rewrap");
	astc_block_pool pool;
	build_astc_pools(rng, pool);

	uint32_t force_differs = 0, sizes = 0;
	for (int fi = cDDSFmtASTC_4x4; fi <= cDDSFmtASTC_12x12; fi++)
	{
		const dds_output_format fmt = (dds_output_format)fi;
		packed_texture tex;
		make_random_packed(rng, pool, fmt, 45, 27, 2, 2, 1, false, tex);
		uint32_t bw = 0, bh = 0;
		dds_output_format_block_dims(fmt, bw, bh);
		const char* pName = get_dds_output_format_string(fmt);
		std::string err;

		uint8_vec ktx1, ktx2_key, ktx2_nokey, ktx2_zstd, astc_file;
		check(write_ktx1_from_packed(ktx1, tex, err), "%s: KTX1 %s", pName, err.c_str());
		ktx2_write_params kp;
		kp.m_zstd = false;
		check(write_ktx2_from_packed(ktx2_nokey, tex, kp, err), "%s: KTX2 %s", pName, err.c_str());
		packed_texture keyed = tex;
		keyed.m_deblock_filter_id.push_back('1');
		keyed.m_deblock_filter_id.push_back(0);
		check(write_ktx2_from_packed(ktx2_key, keyed, kp, err), "%s: KTX2 %s", pName, err.c_str());
#if BASISD_SUPPORT_KTX2_ZSTD
		kp.m_zstd = true;
		check(write_ktx2_from_packed(ktx2_zstd, keyed, kp, err), "%s: KTX2 Zstd %s", pName, err.c_str());
#else
		ktx2_zstd = ktx2_key;
#endif
		{
			// .astc of layer 1, level 1.
			const uint32_t lw = tex.get_level_width(1), lh = tex.get_level_height(1);
			const uint8_t hdr[16] = { 0x13, 0xAB, 0xA1, 0x5C, (uint8_t)bw, (uint8_t)bh, 1, (uint8_t)lw, (uint8_t)(lw >> 8), (uint8_t)(lw >> 16),
				(uint8_t)lh, (uint8_t)(lh >> 8), (uint8_t)(lh >> 16), 1, 0, 0 };
			astc_file.append(hdr, 16);
			astc_file.append(tex.m_subresources[tex.get_index(1, 0, 1)]);
		}

		basisu::vector<unpacked_subresource> res[2];		// [0] no deblocking, [1] forced; from KTX1
		for (uint32_t force = 0; force < 2; force++)
		{
			const uint32_t flags = force ? basist::cDecodeFlagsForceDeblockFiltering : basist::cDecodeFlagsNoDeblockFiltering;
			unpack_route r1 = unpack_route::cNone, r2 = unpack_route::cNone;
			basisu::vector<unpacked_subresource> k2, k2z, a;
			if (!unpacker_decode(ktx1, unpack_params_with_flags(flags), res[force], &r1, err) || !unpacker_decode(ktx2_key, unpack_params_with_flags(flags), k2, &r2, err) ||
				!unpacker_decode(ktx2_zstd, unpack_params_with_flags(flags), k2z, nullptr, err) || !unpacker_decode(astc_file, unpack_params_with_flags(flags), a, nullptr, err))
			{
				check(false, "%s: decode failed: %s", pName, err.c_str());
				continue;
			}
			check(r1 == unpack_route::cASTCRewrap, "%s: KTX1 route %s", pName, get_unpack_route_name(r1));
			check(r2 == unpack_route::cKTX2Transcoder, "%s: KTX2 route %s", pName, get_unpack_route_name(r2));
			check((res[force].size() == k2.size()) && (k2.size() == k2z.size()) && (a.size() == 1), "%s: image counts", pName);
			for (uint32_t i = 0; (i < res[force].size()) && (i < k2.size()) && (i < k2z.size()); i++)
			{
				check(!diff_images(res[force][i].m_image, k2[i].m_image) && !diff_images(k2[i].m_image, k2z[i].m_image), "%s %s: KTX1/KTX2 twins differ (image %u)",
					pName, force ? "forced" : "off", i);
				const unpacked_subresource& s = res[force][i];
				if ((s.m_layer == 1) && (s.m_level == 1) && a.size())
					check(!diff_images(s.m_image, a[0].m_image), "%s %s: .astc twin differs", pName, force ? "forced" : "off");
			}
		}
		sizes++;
		for (uint32_t i = 0; i < res[0].size() && (i < res[1].size()); i++)
			if (diff_images(res[0][i].m_image, res[1][i].m_image))
			{
				force_differs++;
				break;
			}

		// Defaults: each file's own key.
		basisu::vector<unpacked_subresource> d_key, d_nokey, d_ktx1, fb;
		if (unpacker_decode(ktx2_key, unpack_params_with_flags(0), d_key, nullptr, err) && unpacker_decode(ktx2_nokey, unpack_params_with_flags(0), d_nokey, nullptr, err) &&
			unpacker_decode(ktx1, unpack_params_with_flags(0), d_ktx1, nullptr, err) && unpacker_decode(ktx1, unpack_params_with_flags(0, false), fb, nullptr, err))
		{
			for (uint32_t i = 0; (i < res[0].size()) && (i < d_key.size()); i++)
			{
				check(!diff_images(d_key[i].m_image, res[1][i].m_image), "%s: KTX2 with DeblockFilterID should decode deblocked by default (image %u)", pName, i);
				check(!diff_images(d_nokey[i].m_image, res[0][i].m_image), "%s: KTX2 without the key should decode undeblocked by default (image %u)", pName, i);
				check(!diff_images(d_ktx1[i].m_image, res[0][i].m_image), "%s: KTX1 (no key) should decode undeblocked by default (image %u)", pName, i);
				check(!diff_images(fb[i].m_image, res[0][i].m_image), "%s: -no_transcoder should equal deblocking off (image %u)", pName, i);
			}
		}
		else
			check(false, "%s: default decode failed: %s", pName, err.c_str());

		// Profile override: a KTX2 is rewrapped with the other profile, and equals the KTX1 with the same override.
		unpack_params ps = unpack_params_with_flags(basist::cDecodeFlagsForceDeblockFiltering);
		ps.m_astc_srgb_profile = 1;
		basisu::vector<unpacked_subresource> s_k2, s_k1;
		unpack_route rs = unpack_route::cNone;
		if (unpacker_decode(ktx2_key, ps, s_k2, &rs, err) && unpacker_decode(ktx1, ps, s_k1, nullptr, err))
		{
			check(rs == unpack_route::cASTCRewrap, "%s: KTX2 with a profile override: route %s", pName, get_unpack_route_name(rs));
			uint32_t differs_from_linear = 0;
			for (uint32_t i = 0; (i < s_k2.size()) && (i < s_k1.size()) && (i < res[1].size()); i++)
			{
				check(!diff_images(s_k2[i].m_image, s_k1[i].m_image), "%s: sRGB override twins differ (image %u)", pName, i);
				differs_from_linear += diff_images(s_k2[i].m_image, res[1][i].m_image) ? 1 : 0;
			}
			check(differs_from_linear > 0, "%s: the sRGB profile override changed nothing", pName);
		}
		else
			check(false, "%s: override decode failed: %s", pName, err.c_str());
	}
	check(force_differs == sizes, "forced deblocking changed only %u of %u block sizes", force_differs, sizes);

	// Review S1: a rewrap failure is an error, never a silent per-block fallback.
	{
		packed_texture tex;
		make_random_packed(rng, pool, cDDSFmtASTC_6x6, 30, 18, 1, 1, 1, false, tex);
		uint8_vec ktx1;
		std::string err;
		write_ktx1_from_packed(ktx1, tex, err);
		unpack_params p;
		p.m_test_fail_rewrap = true;
		texture_unpacker u;
		check(!u.init(ktx1.data(), ktx1.size(), p, err) && (err.find("rewrap") != std::string::npos), "a failed rewrap didn't fail init (%s)", err.c_str());
	}
	// The documented per-block case: beyond ktx2_transcoder's limits (wider than 16384 pixels), with a note.
	{
		const uint32_t w = basist::BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION + 4, h = 4;
		uint8_vec astc_file;
		uint8_t hdr[16] = { 0x13, 0xAB, 0xA1, 0x5C, 4, 4, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0 };
		for (uint32_t i = 0; i < 3; i++)
		{
			hdr[7 + i] = (uint8_t)((w >> (8 * i)) & 0xFF);
			hdr[10 + i] = (uint8_t)((h >> (8 * i)) & 0xFF);
		}
		astc_file.append(hdr, 16);
		const uint8_vec& ldr = pool.m_ldr[0];		// 4x4 LDR blocks
		for (uint32_t b = 0; b < w / 4; b++)
			astc_file.append(&ldr[(b % (ldr.size_u32() / 16)) * 16], 16);
		texture_unpacker u;
		std::string err;
		unpacked_image img;
		const bool ok = u.init(astc_file.data(), astc_file.size(), unpack_params(), err) && u.unpack(0, 0, 0, img, err);
		check(ok && (u.get_info().m_route == unpack_route::cReader) && !img.m_num_invalid_blocks, "a %ux%u .astc beyond the rewrap limits: route %s, %s", w, h,
			get_unpack_route_name(u.get_info().m_route), err.c_str());
		bool noted = false;
		for (const std::string& n : u.get_notes())
			noted = noted || (n.find("beyond ktx2_transcoder's limits") != std::string::npos);
		check(noted, "no note for the rewrap limit");
		// unpack_all() over the budget: fails cleanly before decoding.
		unpack_params p;
		p.m_max_decoded_bytes = (uint64_t)w * h * 4 / 2;
		texture_unpacker u2;
		basisu::vector<unpacked_subresource> all;
		check(u2.init(astc_file.data(), astc_file.size(), p, err) && !u2.unpack_all(all, err) && !all.size(), "unpack_all() over the memory budget didn't fail");
	}
	test_end_group();
}

bool make_basis_file(basist::basis_tex_format mode, basist::basis_texture_type tt, const basisu::vector<image>& ldr, const basisu::vector<imagef>& hdr, bool mips,
	uint8_vec* pBasis, uint8_vec* pKTX2, job_pool& jp, std::string& err, int quality, int deblocking_mode, bool ktx2_zstd)
{
	basis_compressor_params p;
	// ETC1S needs a quality level (no default codebook size); the other modes use their defaults unless given.
	if (!p.set_format_mode_and_quality_effort(mode, (mode == basist::basis_tex_format::cETC1S) ? 50 : quality))
	{
		err = "set_format_mode_and_quality_effort failed";
		return false;
	}
	p.m_source_images = ldr;
	p.m_source_images_hdr = hdr;
	p.m_tex_type = tt;
	p.m_mip_gen = mips;
	p.m_status_output = false;
	p.m_print_stats = false;
	p.m_pJob_pool = &jp;
	p.m_multithreading = jp.get_total_threads() > 1;
	p.m_create_ktx2_file = (pKTX2 != nullptr);
	if (deblocking_mode >= 0)
		p.m_xuastc_ldr_deblocking_mode = deblocking_mode;
#if BASISD_SUPPORT_KTX2_ZSTD
	p.m_ktx2_uastc_supercompression = ktx2_zstd ? basist::KTX2_SS_ZSTANDARD : basist::KTX2_SS_NONE;
#else
	(void)ktx2_zstd;
	p.m_ktx2_uastc_supercompression = basist::KTX2_SS_NONE;
#endif
	basis_compressor c;
	stdout_silencer quiet;
	if (!c.init(p))
	{
		err = "basis_compressor::init failed";
		return false;
	}
	const basis_compressor::error_code ec = c.process();
	if (ec != basis_compressor::cECSuccess)
	{
		err = string_format("basis_compressor::process failed (%u) for %s", (uint32_t)ec, basist::basis_get_tex_format_name(mode));
		return false;
	}
	if (pBasis)
		*pBasis = c.get_output_basis_file();
	if (pKTX2)
		*pKTX2 = c.get_output_ktx2_file();
	return true;
}

// A small test image: a gradient plus noise, varied by seed (frames of a "video" differ a little).
image make_test_image(basisu::rand& rng, uint32_t w, uint32_t h, uint32_t seed, bool alpha)
{
	image img(w, h);
	for (uint32_t y = 0; y < h; y++)
		for (uint32_t x = 0; x < w; x++)
		{
			const uint32_t n = rng.urand32() & 15;
			const uint32_t r = (x * 255 / maximum<uint32_t>(w - 1, 1) + seed * 7 + n) & 255;
			const uint32_t g = (y * 255 / maximum<uint32_t>(h - 1, 1) + seed * 3) & 255;
			const uint32_t b = ((x + y) * 4 + seed * 11) & 255;
			const uint32_t a = alpha ? ((x * y + seed) & 255) : 255;
			img(x, y).set(r, g, b, a);
		}
	return img;
}

imagef make_test_image_hdr(basisu::rand& rng, uint32_t w, uint32_t h, float peak)
{
	imagef img(w, h);
	for (uint32_t y = 0; y < h; y++)
		for (uint32_t x = 0; x < w; x++)
		{
			const float n = (float)(rng.urand32() & 255) / 255.0f;
			img(x, y).set(peak * (float)x / (float)w + n, peak * (float)y / (float)h, n * 4.0f, 1.0f);
		}
	return img;
}

void build_basis_test_files(basisu::rand& rng, basis_test_files& t)
{
	job_pool jp(1);
	basisu::vector<image> none;
	basisu::vector<imagef> none_hdr;
	std::string& err = t.m_err;
	t.m_ok = false;

	basisu::vector<image> frames;
	for (uint32_t i = 0; i < 5; i++)
		frames.push_back(make_test_image(rng, 48, 32, i, false));
	if (!make_basis_file(basist::basis_tex_format::cETC1S, basist::cBASISTexTypeVideoFrames, frames, none_hdr, true, &t.m_video_basis, &t.m_video_ktx2, jp, err))
		return;

	basisu::vector<image> nonuni;
	nonuni.push_back(make_test_image(rng, 40, 24, 1, true));
	nonuni.push_back(make_test_image(rng, 17, 9, 2, false));
	nonuni.push_back(make_test_image(rng, 64, 64, 3, true));
	if (!make_basis_file(basist::basis_tex_format::cUASTC_LDR_4x4, basist::cBASISTexType2D, nonuni, none_hdr, true, &t.m_nonuni_uastc, nullptr, jp, err))
		return;

	basisu::vector<imagef> nonuni_hdr;
	nonuni_hdr.push_back(make_test_image_hdr(rng, 24, 16, 8.0f));
	nonuni_hdr.push_back(make_test_image_hdr(rng, 9, 13, 2.0f));
	if (!make_basis_file(basist::basis_tex_format::cUASTC_HDR_4x4, basist::cBASISTexType2D, none, nonuni_hdr, true, &t.m_nonuni_hdr, nullptr, jp, err))
		return;

	basisu::vector<image> faces;
	for (uint32_t i = 0; i < 6; i++)
		faces.push_back(make_test_image(rng, 32, 32, 10 + i, true));
	if (!make_basis_file(basist::basis_tex_format::cETC1S, basist::cBASISTexTypeCubemapArray, faces, none_hdr, true, &t.m_cube_basis, nullptr, jp, err))
		return;

	basisu::vector<image> xu;
	xu.push_back(make_test_image(rng, 60, 36, 20, false));
	if (!make_basis_file(basist::basis_tex_format::cXUASTC_LDR_12x12, basist::cBASISTexType2D, xu, none_hdr, true, &t.m_xu_basis, &t.m_xu_ktx2, jp, err))
		return;

	if (!make_basis_file(basist::basis_tex_format::cXUASTC_LDR_8x6, basist::cBASISTexType2D, xu, none_hdr, true, &t.m_xu8x6_q40_basis, nullptr, jp, err, 40))
		return;
	if (!make_basis_file(basist::basis_tex_format::cXUASTC_LDR_12x12, basist::cBASISTexType2D, xu, none_hdr, true, &t.m_xu12_nodeblock_basis, nullptr, jp, err, -1,
		(int)xuastc_ldr_deblocking_mode::cDisabled))
		return;
	basisu::vector<imagef> one_hdr;
	one_hdr.push_back(nonuni_hdr[0]);
	if (!make_basis_file(basist::basis_tex_format::cUASTC_HDR_4x4, basist::cBASISTexType2D, none, one_hdr, false, nullptr, &t.m_uastc_hdr_ktx2_raw, jp, err, -1, -1,
		false))
		return;

	basisu::vector<imagef> big;
	big.push_back(make_test_image_hdr(rng, 20, 12, 200000.0f));
	if (!make_basis_file(basist::basis_tex_format::cUASTC_HDR_4x4, basist::cBASISTexType2D, none, big, false, &t.m_hdr_scaled_basis, &t.m_hdr_scaled_ktx2, jp, err))
		return;
	t.m_ok = true;
}

void build_unpacker_corpus(basisu::rand& rng, basisu::vector<uint8_vec>& files)
{
	basis_test_files t;
	build_basis_test_files(rng, t);
	if (!t.m_ok)
	{
		warning_printf("building the .basis fuzz corpus failed: %s\n", t.m_err.c_str());
		return;
	}
	files.push_back(t.m_video_basis);
	files.push_back(t.m_video_ktx2);
	files.push_back(t.m_nonuni_uastc);
	files.push_back(t.m_nonuni_hdr);
	files.push_back(t.m_cube_basis);
	files.push_back(t.m_xu_basis);
	files.push_back(t.m_xu_ktx2);
	files.push_back(t.m_hdr_scaled_basis);
	files.push_back(t.m_hdr_scaled_ktx2);
	files.push_back(t.m_xu8x6_q40_basis);
	files.push_back(t.m_xu12_nodeblock_basis);
	files.push_back(t.m_uastc_hdr_ktx2_raw);
	// Standard ASTC HDR 4x4 (the transcoder's cASTC_HDR_4x4): the DFD-flip twins of the UASTC HDR 4x4 KTX2 files (NONE, and Zstd from the scaled one).
	for (const uint8_vec* pSrc : { &t.m_uastc_hdr_ktx2_raw, &t.m_hdr_scaled_ktx2 })
	{
		uint8_vec twin = *pSrc;
		if (ktx2_astc_hdr4x4_dfd_flip(twin))
			files.push_back(twin);
		else
			warning_printf("the ASTC HDR 4x4 DFD flip of a corpus file failed\n");
	}
}

// The corpus's standard ASTC HDR 4x4 twins (vkFormat ASTC_4x4_SFLOAT, DFD model ASTC): build_unpacker_corpus() adds 2.
static uint32_t count_astc_hdr4x4_twins(const basisu::vector<uint8_vec>& corpus)
{
	uint32_t n = 0;
	for (const uint8_vec& f : corpus)
		if ((f.size() >= 80) && (detect_texture_container(f.data(), f.size()) == texture_container::cKTX2) && (rd_le32(&f[12]) == 1000066000u) &&
			((uint64_t)rd_le32(&f[48]) + 13 <= f.size()) && (f[rd_le32(&f[48]) + 12] == basist::KTX2_KDF_DF_MODEL_ASTC))
			n++;
	return n;
}

// Video (plan section 11.8): any request order gives the in-order decode; .basis structure, non-uniform arrays, cubemap mapping, raw data,
// key/values, DeblockFilterID resolution for .basis.
void test_unpacker_basis(basisu::rand& rng)
{
	test_begin_group("unpacker .basis / Basis KTX2");
	basis_test_files t;
	build_basis_test_files(rng, t);
	if (!t.m_ok)
	{
		check(false, "building the test files failed: %s", t.m_err.c_str());
		test_end_group();
		return;
	}
	std::string err;

	// ---- Video: in order (a direct basisu_transcoder decode), reversed and shuffled requests.
	for (uint32_t k = 0; k < 2; k++)
	{
		const uint8_vec& file = k ? t.m_video_ktx2 : t.m_video_basis;
		const char* pName = k ? "video.ktx2" : "video.basis";
		texture_unpacker u;
		if (!u.init(file.data(), file.size(), unpack_params(), err))
		{
			check(false, "%s: init: %s", pName, err.c_str());
			continue;
		}
		check(u.is_video() && (u.get_num_layers() == 5) && (u.get_num_levels(0) == 6) && (u.get_info().m_route == (k ? unpack_route::cKTX2Transcoder :
			unpack_route::cBasisTranscoder)), "%s: structure (video %d, layers %u, levels %u)", pName, u.is_video(), u.get_num_layers(), u.get_num_levels(0));
		basisu::vector<unpacked_subresource> ref;
		if (!u.unpack_all(ref, err))
		{
			check(false, "%s: unpack_all: %s", pName, err.c_str());
			continue;
		}
		if (!k)
		{
			// The reference order: a direct basisu_transcoder, one state per level, frames in order.
			basist::basisu_transcoder bt;
			bt.start_transcoding(file.data(), file.size_u32());
			basisu::vector<basist::basisu_transcoder_state> states(16);
			for (const unpacked_subresource& s : ref)
			{
				if (!s.m_layer)
					states[s.m_level].clear();
				image direct(s.m_image.m_width, s.m_image.m_height);
				const bool ok = bt.transcode_image_level(file.data(), file.size_u32(), s.m_layer, s.m_level, direct.get_ptr(), direct.get_total_pixels(),
					basist::transcoder_texture_format::cTFRGBA32, 0, 0, &states[s.m_level]);
				uint32_t bad = ok ? 0 : 1;
				for (uint32_t y = 0; ok && (y < direct.get_height()); y++)
					for (uint32_t x = 0; x < direct.get_width(); x++)
						bad += (direct(x, y) != s.m_image.m_ldr(x, y)) ? 1 : 0;
				check(!bad, "%s: frame %u level %u differs from an in-order basisu_transcoder decode", pName, s.m_layer, s.m_level);
			}
		}
		// Requests in reverse and in random order, each through a fresh unpacker and the one above.
		for (uint32_t order = 0; order < 2; order++)
		{
			basisu::vector<uint32_t> idx(ref.size_u32());
			for (uint32_t i = 0; i < idx.size(); i++)
				idx[i] = order ? i : (idx.size_u32() - 1 - i);
			if (order)
				for (uint32_t i = idx.size_u32() - 1; i > 0; i--)
				{
					const uint32_t j = rng.urand32() % (i + 1);
					std::swap(idx[i], idx[j]);
				}
			texture_unpacker u2;
			u2.init(file.data(), file.size(), unpack_params(), err);
			for (uint32_t i : idx)
			{
				const unpacked_subresource& s = ref[i];
				unpacked_image a, b;
				const bool ok = u2.unpack(s.m_layer, s.m_face, s.m_level, a, err) && u.unpack(s.m_layer, s.m_face, s.m_level, b, err);
				check(ok && !diff_images(a, s.m_image) && !diff_images(b, s.m_image), "%s: %s request of frame %u level %u differs: %s", pName,
					order ? "random" : "reversed", s.m_layer, s.m_level, err.c_str());
			}
		}
	}

	// ---- Non-uniform .basis arrays: per-layer sizes and levels; raw data (plain UASTC / ASTC HDR blocks) decoded by unpack_image_data() equals the
	// transcoder's decode.
	for (uint32_t k = 0; k < 2; k++)
	{
		const uint8_vec& file = k ? t.m_nonuni_hdr : t.m_nonuni_uastc;
		const char* pName = k ? "non-uniform UASTC HDR .basis" : "non-uniform UASTC LDR .basis";
		static const uint32_t s_dims[2][3][2] = { { { 40, 24 }, { 17, 9 }, { 64, 64 } }, { { 24, 16 }, { 9, 13 }, { 0, 0 } } };
		texture_unpacker u;
		if (!u.init(file.data(), file.size(), unpack_params(), err))
		{
			check(false, "%s: init: %s", pName, err.c_str());
			continue;
		}
		const uint32_t layers = k ? 2 : 3;
		check((u.get_num_layers() == layers) && !u.get_info().m_uniform && (u.get_num_faces() == 1), "%s: structure", pName);
		uint32_t total = 0;
		for (uint32_t layer = 0; layer < minimum<uint32_t>(layers, u.get_num_layers()); layer++)
		{
			const uint32_t w0 = s_dims[k][layer][0], h0 = s_dims[k][layer][1];
			uint32_t want_levels = 1;
			while ((maximum(w0, h0) >> want_levels) > 0)
				want_levels++;
			check(u.get_num_levels(layer) == want_levels, "%s: layer %u has %u levels, expected %u", pName, layer, u.get_num_levels(layer), want_levels);
			for (uint32_t level = 0; level < u.get_num_levels(layer); level++)
			{
				uint32_t w = 0, h = 0;
				u.get_image_size(layer, level, w, h);
				check((w == maximum<uint32_t>(w0 >> level, 1)) && (h == maximum<uint32_t>(h0 >> level, 1)), "%s: layer %u level %u is %ux%u", pName, layer, level, w, h);
				unpacked_image a, b;
				texture_image_data d;
				if (!u.unpack(layer, 0, level, a, err) || !u.get_image_data(layer, 0, level, d, err))
				{
					check(false, "%s: layer %u level %u: %s", pName, layer, level, err.c_str());
					continue;
				}
				check((a.m_width == w) && (a.m_height == h), "%s: decoded size", pName);
				check(d.m_format == (k ? unpack_format::cASTC_4x4 : unpack_format::cUASTC_4x4), "%s: raw data format %s", pName, get_unpack_format_name(d.m_format));
				unpack_decode_options o;
				o.m_astc_hdr = k ? 1 : 0;
				if (unpack_image_data(d.m_format, nullptr, d.m_pData, d.m_size, d.m_width, d.m_height, d.m_row_pitch, o, b, err))
				{
					// UASTC LDR -> RGBA32: alpha is the stored alpha in both. HDR: alpha 1.0 in both.
					check(!diff_images(a, b), "%s: layer %u level %u: the transcoder and unpack_image_data() of the raw blocks differ (%u values)", pName, layer, level,
						diff_images(a, b));
				}
				else
					check(false, "%s: raw decode: %s", pName, err.c_str());
				total++;
			}
		}
		check(u.get_num_images() == total, "%s: %u images, enumerated %u", pName, u.get_num_images(), total);
		for (uint32_t i = 0; i < u.get_num_images(); i++)
		{
			uint32_t layer, face, level;
			u.get_image_coords(i, layer, face, level);
			uint32_t first_layer = 0, first_face = 0, first_level = 0;
			if (i)
				u.get_image_coords(i - 1, first_layer, first_face, first_level);
			check(!i || (layer > first_layer) || ((layer == first_layer) && (level == first_level + 1)), "%s: image %u coords out of order", pName, i);
		}
		check(u.find_key_value("BasisULibVers") >= 0 || !u.get_num_key_values(), "%s: key/values", pName);
	}

	// ---- Cubemap: image layer * 6 + face.
	{
		texture_unpacker u;
		if (u.init(t.m_cube_basis.data(), t.m_cube_basis.size(), unpack_params(), err))
		{
			check(u.is_cubemap() && (u.get_num_faces() == 6) && (u.get_num_layers() == 1) && u.get_info().m_alpha, "cube.basis: structure");
			basist::basisu_transcoder bt;
			bt.start_transcoding(t.m_cube_basis.data(), t.m_cube_basis.size_u32());
			for (uint32_t face = 0; face < 6; face++)
				for (uint32_t level = 0; level < u.get_num_levels(0); level++)
				{
					unpacked_image a;
					if (!u.unpack(0, face, level, a, err))
					{
						check(false, "cube.basis: %s", err.c_str());
						continue;
					}
					image direct(a.m_width, a.m_height);
					bt.transcode_image_level(t.m_cube_basis.data(), t.m_cube_basis.size_u32(), face, level, direct.get_ptr(), direct.get_total_pixels(),
						basist::transcoder_texture_format::cTFRGBA32);
					uint32_t bad = 0;
					for (uint32_t y = 0; y < a.m_height; y++)
						for (uint32_t x = 0; x < a.m_width; x++)
							bad += (direct(x, y) != a.m_ldr(x, y)) ? 1 : 0;
					check(!bad, "cube.basis: face %u level %u isn't image %u", face, level, face);
				}
		}
		else
			check(false, "cube.basis: %s", err.c_str());
	}

	// ---- XUASTC LDR 12x12: explicit flags give the same result for .basis and KTX2; by default .basis follows basisu_transcoder's own policy (12x12:
	// deblock) and KTX2 its DeblockFilterID key (basisu writes "1" here).
	{
		basisu::vector<unpacked_subresource> b[3], k2[3];		// default, off, forced
		const uint32_t flags[3] = { 0, basist::cDecodeFlagsNoDeblockFiltering, basist::cDecodeFlagsForceDeblockFiltering };
		bool ok = true;
		for (uint32_t i = 0; i < 3; i++)
			ok = ok && unpacker_decode(t.m_xu_basis, unpack_params_with_flags(flags[i]), b[i], nullptr, err) &&
				unpacker_decode(t.m_xu_ktx2, unpack_params_with_flags(flags[i]), k2[i], nullptr, err);
		check(ok, "XUASTC 12x12: %s", err.c_str());
		texture_unpacker u;
		u.init(t.m_xu_basis.data(), t.m_xu_basis.size(), unpack_params(), err);
		const bool key = u.get_color_info().m_has_deblock_filter_id;
		for (uint32_t i = 0; ok && (i < 3); i++)
			for (uint32_t j = 0; (j < b[i].size()) && (j < k2[i].size()); j++)
				check(!diff_images(b[i][j].m_image, k2[i][j].m_image), "XUASTC 12x12: .basis vs KTX2 differ (flags %u, image %u)", flags[i], j);
		for (uint32_t j = 0; ok && (j < b[0].size()); j++)
			check(!diff_images(b[0][j].m_image, b[2][j].m_image), "XUASTC 12x12 .basis: the default should deblock (basisu_transcoder's policy)");
		uint32_t differs = 0;
		for (uint32_t j = 0; ok && (j < b[1].size()); j++)
			differs += diff_images(b[1][j].m_image, b[2][j].m_image) ? 1 : 0;
		check(!ok || differs, "XUASTC 12x12: forced deblocking changed nothing");
		check(key, "XUASTC 12x12 .basis: expected a DeblockFilterID key from basisu");
		check(u.find_key_value("DeblockFilterID") >= 0, "XUASTC 12x12 .basis: DeblockFilterID not in the key/values");
	}

	// ---- A malformed .basis key/value (extended) section is a malformed file (an init() error naming the section, never a warning); no section
	// at all is fine. The XUASTC 12x12 file with its KV CRC-16 broken, or one entry too many, every other CRC-16 fixed up.
	{
		const uint8_vec& src = t.m_xu_basis;
		const basist::basis_file_header* pSrcHdr = reinterpret_cast<const basist::basis_file_header*>(src.data());
		const uint32_t ext_ofs = pSrcHdr->m_extended_file_ofs, ext_size = pSrcHdr->m_extended_file_size;
		check(ext_size >= sizeof(basist::basis_key_value_data_header), "XUASTC 12x12 .basis: no key/value section");
		for (uint32_t m = 0; (m < 3) && (ext_size >= sizeof(basist::basis_key_value_data_header)); m++)
		{
			uint8_vec d(src);
			basist::basis_file_header* pHdr = reinterpret_cast<basist::basis_file_header*>(d.data());
			basist::basis_key_value_data_header* pKV = reinterpret_cast<basist::basis_key_value_data_header*>(d.data() + ext_ofs);
			if (m == 0)
				pKV->m_crc16 = (uint16_t)(pKV->m_crc16 ^ 0x5A5A);					// bad CRC-16
			else if (m == 1)
				pKV->m_num = (uint32_t)pKV->m_num + 1;							// an entry the section doesn't hold (m_num isn't CRC'd)
			else
			{
				pHdr->m_extended_file_ofs = 0;									// no section: valid
				pHdr->m_extended_file_size = 0;
			}
			pHdr->m_data_crc16 = basist::crc16(d.data() + sizeof(basist::basis_file_header), pHdr->m_data_size, 0);
			pHdr->m_header_crc16 = basist::crc16(&pHdr->m_data_size, sizeof(basist::basis_file_header) - BASISU_OFFSETOF(basist::basis_file_header, m_data_size), 0);
			texture_unpacker u;
			std::string e;
			const bool ok = u.init(d.data(), d.size(), unpack_params(), e);
			if (m < 2)
				check(!ok && (e.find("key/value (extended) section is malformed") != std::string::npos),
					"XUASTC 12x12 .basis, malformed key/value section %u: init() %s (%s)", m, ok ? "succeeded" : "failed with another error", e.c_str());
			else
				check(ok && !u.get_num_key_values() && !u.get_color_info().m_has_deblock_filter_id, "XUASTC 12x12 .basis without a key/value section: %s", e.c_str());
		}
	}

	// ---- Plan section 0.6 / review B1: .basis default deblocking is basisu's, whatever the DeblockFilterID key says: an 8x6 encode at quality 40
	// carries the key (not deblocked by basisu), a 12x12 encode without deblocking has none (deblocked by basisu).
	for (uint32_t k = 0; k < 2; k++)
	{
		const uint8_vec& file = k ? t.m_xu12_nodeblock_basis : t.m_xu8x6_q40_basis;
		const char* pName = k ? "XUASTC 12x12 no-deblocking .basis" : "XUASTC 8x6 quality 40 .basis";
		texture_unpacker u;
		basisu::vector<unpacked_subresource> all;
		if (!u.init(file.data(), file.size(), unpack_params(), err) || !u.unpack_all(all, err))
		{
			check(false, "%s: %s", pName, err.c_str());
			continue;
		}
		check(u.get_color_info().m_has_deblock_filter_id == (k == 0), "%s: DeblockFilterID %s, expected %s", pName,
			u.get_color_info().m_has_deblock_filter_id ? "present" : "absent", k ? "absent" : "present");
		basist::basisu_transcoder bt;
		bt.start_transcoding(file.data(), file.size_u32());
		for (const unpacked_subresource& s : all)
		{
			image direct(s.m_image.m_width, s.m_image.m_height);
			const bool ok = bt.transcode_image_level(file.data(), file.size_u32(), s.m_layer, s.m_level, direct.get_ptr(), direct.get_total_pixels(),
				basist::transcoder_texture_format::cTFRGBA32);
			uint32_t bad = ok ? 0 : 1;
			for (uint32_t y = 0; ok && (y < direct.get_height()); y++)
				for (uint32_t x = 0; x < direct.get_width(); x++)
					bad += (direct(x, y) != s.m_image.m_ldr(x, y)) ? 1 : 0;
			check(!bad, "%s level %u: the default decode differs from basisu_transcoder's (basisu -unpack's) default", pName, s.m_level);
		}
	}

	// ---- Review S2: ASTC in a KTX2 only ktx2_transcoder reads (UASTC HDR 4x4 DFD) with an invalid block: per block from its raw blocks, magenta
	// counted, never a transcode failure.
	{
		uint8_vec f = t.m_uastc_hdr_ktx2_raw;
		texture_unpacker u0;
		texture_image_data d;
		if (u0.init(f.data(), f.size(), unpack_params(), err) && u0.get_image_data(0, 0, 0, d, err) && (d.m_size >= 16))
		{
			check(u0.get_info().m_route == unpack_route::cKTX2Transcoder, "UASTC HDR KTX2: route %s", get_unpack_route_name(u0.get_info().m_route));
			const size_t ofs = (size_t)(d.m_pData - f.data());		// (no supercompression: a view into the file)
			memset(&f[ofs], 0, 16);		// block mode 0 is reserved: an invalid ASTC block
			texture_unpacker u;
			unpacked_image img;
			const bool ok = u.init(f.data(), f.size(), unpack_params(), err) && u.unpack(0, 0, 0, img, err);
			check(ok && (u.get_info().m_route == unpack_route::cRawBlocks) && (img.m_num_invalid_blocks == 1) && (u.get_info().m_astc_invalid_blocks == 1),
				"UASTC HDR KTX2 with an invalid block: route %s, %u invalid blocks: %s", get_unpack_route_name(u.get_info().m_route), img.m_num_invalid_blocks, err.c_str());
			const metadata_list img_meta = u.get_image_metadata(0, 0, 0);
			check((img_meta.get_count() > 0) && (img_meta.find("ktx2.image.level_byte_offset") >= 0),
				"UASTC HDR KTX2 on cRawBlocks route: get_image_metadata() returned %u item(s)", img_meta.get_count());
		}
		else
			check(false, "UASTC HDR KTX2: %s", err.c_str());
	}

	// ---- .basis / KTX2 KTXmapRange: applied by default, alpha untouched; off with m_apply_map_range = false.
	for (uint32_t k = 0; k < 2; k++)
	{
		const uint8_vec& file = k ? t.m_hdr_scaled_ktx2 : t.m_hdr_scaled_basis;
		const char* pName = k ? "scaled HDR .ktx2" : "scaled HDR .basis";
		texture_unpacker u;
		if (!u.init(file.data(), file.size(), unpack_params(), err))
		{
			check(false, "%s: %s", pName, err.c_str());
			continue;
		}
		const texture_color_info& c = u.get_color_info();
		check(c.m_has_map_range && (c.m_map_range_scale != 1.0f), "%s: expected KTXmapRange with scale != 1 (has %d, scale %g)", pName, c.m_has_map_range, c.m_map_range_scale);
		unpack_params off;
		off.m_apply_map_range = false;
		basisu::vector<unpacked_subresource> on_all, off_all;
		if (!u.unpack_all(on_all, err) || !unpacker_decode(file, off, off_all, nullptr, err) || !on_all.size() || (on_all.size() != off_all.size()))
		{
			check(false, "%s: decode: %s", pName, err.c_str());
			continue;
		}
		uint32_t bad = 0;
		float peak = 0.0f;
		const unpacked_image& a = on_all[0].m_image;
		const unpacked_image& b = off_all[0].m_image;
		for (uint32_t y = 0; y < a.m_height; y++)
			for (uint32_t x = 0; x < a.m_width; x++)
			{
				for (uint32_t ch = 0; ch < 3; ch++)
				{
					bad += !near_float(a.m_float(x, y)[ch], b.m_float(x, y)[ch] * c.m_map_range_scale + c.m_map_range_offset) ? 1 : 0;
					peak = maximum(peak, a.m_float(x, y)[ch]);
				}
				bad += !same_float(a.m_float(x, y)[3], b.m_float(x, y)[3]) ? 1 : 0;
			}
		check(!bad, "%s: %u values aren't stored * scale + offset (alpha unchanged)", pName, bad);
		check(peak > 65504.0f, "%s: the decoded peak %g should exceed the half range", pName, peak);
	}

	// ---- KTX2 3.7: a Basis Universal KTX2 (8x8 UASTC LDR 4x4 without Zstd, and the ETC1S video) with levelCount = the full chain + 1 fails with
	// the reader's full chain error, and its malformed-header variants with their specific errors, not "a Basis Universal texture ...: read it
	// with the transcoder" (check_ktx2_levelcount_over()). (Its own rng: the shared one's sequence is unchanged.) Control: the unmodified 8x8
	// file, levelCount 4, opens.
	{
		basisu::rand lrng;
		lrng.seed(3707);
		basisu::vector<image> ldr;
		ldr.push_back(make_test_image(lrng, 8, 8, 5, false));
		basisu::vector<imagef> no_hdr;
		job_pool jp(1);
		uint8_vec u8;
		if (!make_basis_file(basist::basis_tex_format::cUASTC_LDR_4x4, basist::cBASISTexType2D, ldr, no_hdr, true, nullptr, &u8, jp, err, -1, -1, false))
			check(false, "8x8 UASTC LDR 4x4 KTX2: %s", err.c_str());
		else
		{
			texture_unpacker u;
			check((u8.size() >= 80) && (read_le_dword(&u8[40]) == 4) && (read_le_dword(&u8[44]) == 0) && u.init(u8.data(), u8.size(), unpack_params(), err),
				"8x8 UASTC LDR 4x4 KTX2: expected levelCount 4, no supercompression, and to open: %s", err.c_str());
			check(check_ktx2_levelcount_over(u8, "8x8 UASTC LDR 4x4 KTX2"), "8x8 UASTC LDR 4x4 KTX2: not tested");
		}
		check(check_ktx2_levelcount_over(t.m_video_ktx2, "video.ktx2"), "video.ktx2: not a full chain, not tested");
	}
	test_end_group();
}

// KTXmapRange on the native paths (plan section 6.4): an uncompressed half KTX2 (reader) and a BC6H KTX2 (ktx2_transcoder) with scale != 1.
// Overwrites the 8 value bytes of a KTX2's KTXmapRange key (written by write_ktx2_from_packed() for HDR textures).
bool patch_ktx2_map_range(uint8_vec& f, float scale, float offset)
{
	static const char s_key[] = "KTXmapRange";
	for (size_t i = 0; i + sizeof(s_key) + 8 <= f.size(); i++)
		if (!memcmp(&f[i], s_key, sizeof(s_key)))
		{
			memcpy(&f[i + sizeof(s_key)], &scale, 4);
			memcpy(&f[i + sizeof(s_key) + 4], &offset, 4);
			return true;
		}
	return false;
}

void test_unpacker_map_range(basisu::rand& rng)
{
	test_begin_group("unpacker map range");
	g_near_float_count = 0;
	// A hand-written scale and negative offset on RGBA16F with alpha != 1: RGB = stored * scale + offset, alpha unchanged.
	{
		astc_block_pool none;
		packed_texture tex;
		make_random_packed(rng, none, cDDSFmtRGBA16F, 7, 5, 1, 1, 1, false, tex);
		for (uint8_vec& d : tex.m_subresources)
			for (size_t i = 0; i + 1 < d.size(); i += 2)
				d[i + 1] &= 0x3B;		// finite halfs in [0, 1)
		tex.m_hdr = true;
		tex.m_hdr_image_scale = 2.0f;
		uint8_vec file;
		ktx2_write_params kp;
		kp.m_zstd = false;
		std::string err;
		const bool made = write_ktx2_from_packed(file, tex, kp, err) && patch_ktx2_map_range(file, 5.25f, -1.5f);
		basisu::vector<unpacked_subresource> on, off;
		unpack_params po;
		po.m_apply_map_range = false;
		if (made && unpacker_decode(file, unpack_params(), on, nullptr, err) && unpacker_decode(file, po, off, nullptr, err) && on.size() && (on.size() == off.size()))
		{
			uint32_t bad = 0, alpha_not_one = 0;
			const unpacked_image& a = on[0].m_image;
			const unpacked_image& b = off[0].m_image;
			for (uint32_t y = 0; y < a.m_height; y++)
				for (uint32_t x = 0; x < a.m_width; x++)
				{
					for (uint32_t c = 0; c < 3; c++)
						bad += !near_float(a.m_float(x, y)[c], b.m_float(x, y)[c] * 5.25f + -1.5f) ? 1 : 0;
					bad += !same_float(a.m_float(x, y)[3], b.m_float(x, y)[3]) ? 1 : 0;
					alpha_not_one += (b.m_float(x, y)[3] != 1.0f) ? 1 : 0;
				}
			check(!bad && alpha_not_one, "hand-written KTXmapRange (scale 5.25, offset -1.5): %u values wrong, %u alphas != 1", bad, alpha_not_one);
		}
		else
			check(false, "hand-written KTXmapRange: %s", err.c_str());
	}
	const dds_output_format fmts[2] = { cDDSFmtRGBA16F, cDDSFmtBC6H };
	astc_block_pool pool;
	for (uint32_t k = 0; k < 2; k++)
	{
		packed_texture tex;
		make_random_packed(rng, pool, fmts[k], 13, 9, 2, 1, 1, false, tex);
		if (fmts[k] == cDDSFmtRGBA16F)
		{
			// Finite, non-negative halfs (random bits would include NaNs/Infs).
			for (uint8_vec& d : tex.m_subresources)
				for (size_t i = 0; i + 1 < d.size(); i += 2)
					d[i + 1] &= 0x7B;
		}
		tex.m_hdr = true;
		tex.m_hdr_image_scale = 3.5f;
		uint8_vec file;
		ktx2_write_params kp;
		kp.m_zstd = false;
		std::string err;
		if (!write_ktx2_from_packed(file, tex, kp, err))
		{
			check(false, "%s: %s", get_dds_output_format_string(fmts[k]), err.c_str());
			continue;
		}
		unpack_params off;
		off.m_apply_map_range = false;
		basisu::vector<unpacked_subresource> on_all, off_all;
		unpack_route r = unpack_route::cNone;
		if (!unpacker_decode(file, unpack_params(), on_all, &r, err) || !unpacker_decode(file, off, off_all, nullptr, err) || (on_all.size() != off_all.size()))
		{
			check(false, "%s: %s", get_dds_output_format_string(fmts[k]), err.c_str());
			continue;
		}
		check(r == (k ? unpack_route::cKTX2Transcoder : unpack_route::cReader), "%s: route %s", get_dds_output_format_string(fmts[k]), get_unpack_route_name(r));
		uint32_t bad = 0;
		for (uint32_t i = 0; i < on_all.size(); i++)
		{
			const unpacked_image& a = on_all[i].m_image;
			const unpacked_image& b = off_all[i].m_image;
			for (uint32_t y = 0; y < a.m_height; y++)
				for (uint32_t x = 0; x < a.m_width; x++)
				{
					for (uint32_t ch = 0; ch < 3; ch++)
						bad += !near_float(a.m_float(x, y)[ch], b.m_float(x, y)[ch] * 3.5f) ? 1 : 0;
					bad += !same_float(a.m_float(x, y)[3], b.m_float(x, y)[3]) ? 1 : 0;
				}
		}
		check(!bad, "%s: %u values aren't stored * 3.5 (alpha unchanged)", get_dds_output_format_string(fmts[k]), bad);
	}
	// x87 (-m32) and FMA-contracting builds compute v * scale + offset with different rounding than the reference expression: reported, not failed.
	const std::string note = g_near_float_count ? string_format("(%u values within 4 ULP of the reference: expected x87/FMA output differences)", g_near_float_count) :
		std::string();
	test_end_group(note.size() ? note.c_str() : nullptr);
}

// Corrupt and truncated files through texture_unpacker: init fails or every image decodes or fails cleanly (sanitizer/Debug builds check the rest).
void test_unpacker_hardening(basisu::rand& rng)
{
	test_begin_group("unpacker hardening");
	basisu::vector<uint8_vec> corpus;
	build_unpacker_corpus(rng, corpus);
	uint64_t parsed = 0, rejected = 0, decoded = 0, failed = 0, saved = 0;
	for (const uint8_vec& f : corpus)
	{
		for (uint32_t cut = 0; cut < 16; cut++)
		{
			uint8_vec d(f);
			d.resize((size_t)((uint64_t)f.size() * cut / 16));
			fuzz_one_unpacker(d, true, 0, parsed, rejected, decoded, failed, saved);
		}
		for (uint32_t it = 0; it < 24; it++)
		{
			uint8_vec d(f);
			const uint32_t pos = rng.urand32() % d.size_u32();
			const uint32_t bit = rng.urand32() & 7;
			d[pos] ^= (uint8_t)(1u << bit);
			fuzz_one_unpacker(d, (it & 1) != 0, 0, parsed, rejected, decoded, failed, saved);
		}
	}
	check(corpus.size() > 0, "no corpus");
	check(count_astc_hdr4x4_twins(corpus) == 2, "the corpus has %u standard ASTC HDR 4x4 twins, expected 2", count_astc_hdr4x4_twins(corpus));
	// Caller errors with no file: return cleanly (asserts are compiled out in Release; Debug runs skip these).
#ifdef NDEBUG
	{
		texture_unpacker u;
		unpacked_image img;
		std::string err;
		check(!u.unpack(0, 0, 0, img, err) && !u.get_num_images(), "an empty unpacker decodes nothing");
	}
#endif
	char note[160];
	snprintf(note, sizeof(note), "(%llu parsed, %llu rejected; %llu decoded, %llu failed cleanly)", (unsigned long long)parsed, (unsigned long long)rejected,
		(unsigned long long)decoded, (unsigned long long)failed);
	test_end_group(note);
}

// ---- Plan section 30: non-standard ETC/EAC/ATC DDS (Compressonator FourCCs, etcpak's FourCC-0 header) ------------------------------------------
