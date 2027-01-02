// basisu_unpack_test_astc_hdr.cpp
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
// Self test: standard ASTC HDR 4x4 KTX2 (vkFormat VK_FORMAT_ASTC_4x4_SFLOAT_BLOCK, DFD color model ASTC 162; the transcoder's cASTC_HDR_4x4) through
// texture_unpacker (BASISU_UNPACK_CLI_TEST_PLAN.md section 2.4, owner decision D6):
// - In-memory DFD-flip twins of UASTC HDR 4x4 KTX2 files (model 167 -> 162, the same blocks; NONE and Zstd, mips): the route is the KTX2 transcoder,
//   the format ASTC 4x4 (HDR profile), not a Basis family; every image's decoded floats equal unpack_image_data() (via test_decode(): the library's
//   plain-block decode path, astc_helpers underneath) on the reader's raw blocks (deblocking off), the reader fallback (-no_transcoder) and the UASTC
//   HDR 4x4 original's decode (the same blocks).
// - Rejections: a twin with DFD texel block dims 6x6 isn't taken by the transcoder (the readers decide: decode the blocks or fail cleanly); a truncated
//   twin fails cleanly. (The ZLIB case is the tracked NEG_desk_64x64_zlib.ktx2, not an in-memory twin.)
// - The tracked third-party files (BASISU_KTX2_TEST_FILES/astc_hdr_4x4: astcenc + ktx create, PVRTexToolCLI, KTX-Software UASTC HDR 4x4; see its
//   README.txt) when the variable is set: the same checks; NEG_* aren't taken by the transcoder; without it the group prints a SKIPPED note.
// - astc_hdr_allsizes/10x8_desk_64x64_badblock.ktx2 (HDR) and 10x8_ldr_kodim03_64x64_badblock.ktx2 (LDR sRGB): valid files with one block zeroed; they decode per block
//   with exactly that block magenta (check_astc_badblock_file()).
// - test_unpacker_astc_hdr_wxh(): the per-size route check for BASISU_KTX2_TEST_FILES/astc_hdr_allsizes (ASTC HDR 5x4-12x12, basis_tex_format 42-53).
#include "basisu_unpack_test.h"
#include <algorithm>
#ifdef _WIN32
#include <io.h>
#else
#include <dirent.h>
#endif

// A UASTC HDR 4x4 KTX2 (vkFormat ASTC_4x4_SFLOAT, DFD model 167, qualifiers 0x80) -> its standard ASTC HDR 4x4 twin (model 162, qualifiers SIGNED|FLOAT
// 0xC0, sampleLower -1.0f, sampleUpper 1.0f: KTX-Software's DFD for the vkFormat), the same blocks. False if f isn't one.
bool ktx2_astc_hdr4x4_dfd_flip(uint8_vec& f)
{
	if ((f.size() < 80) || (rd_le32(&f[12]) != 1000066000u))
		return false;
	const uint32_t dfd_ofs = rd_le32(&f[48]), dfd_len = rd_le32(&f[52]);
	if ((dfd_len != 44) || ((uint64_t)dfd_ofs + 44 > f.size()) || (rd_le32(&f[dfd_ofs]) != 44))
		return false;
	uint8_t* pD = &f[dfd_ofs];
	if ((pD[12] != basist::KTX2_KDF_DF_MODEL_UASTC_HDR_4X4) || ((pD[31] & 0xF0) != 0x80))
		return false;
	pD[12] = (uint8_t)basist::KTX2_KDF_DF_MODEL_ASTC;
	pD[31] = (uint8_t)((pD[31] & 0x0F) | 0xC0);
	const uint32_t lower = 0xBF800000, upper = 0x3F800000;
	for (uint32_t i = 0; i < 4; i++)
	{
		pD[36 + i] = (uint8_t)(lower >> (8 * i));
		pD[40 + i] = (uint8_t)(upper >> (8 * i));
	}
	return true;
}

// Every image of f through texture_unpacker (deblocking off): the transcoder route vs basisu_unpack's own ASTC decoder on the raw blocks (block_w x
// block_h, HDR profile) vs the reader fallback. pRef: the decoded images to equal (another file with the same blocks), or empty to fill.
// expect_tex_fmt: the basis_tex_format the KTX2 transcoder route must report (cASTC_HDR_4x4, or cASTC_HDR_5x4-cASTC_HDR_12x12).
static void check_astc_hdr_file(const char* pName, const uint8_vec& f, bool expect_transcoder, uint32_t block_w, uint32_t block_h,
	basisu::vector<unpacked_image>* pRef, uint32_t& images, basist::basis_tex_format expect_tex_fmt = basist::basis_tex_format::cASTC_HDR_4x4)
{
	std::string err;
	texture_unpacker u, uf;
	if ((!u.init(f.data(), f.size(), unpack_params_with_flags(basist::cDecodeFlagsNoDeblockFiltering), err)) ||
		(!uf.init(f.data(), f.size(), unpack_params_with_flags(basist::cDecodeFlagsNoDeblockFiltering, false), err)))
	{
		check(false, "%s: init failed: %s", pName, err.c_str());
		return;
	}
	const texture_unpack_info& info = u.get_info();
	if (expect_transcoder)
		check((info.m_route == unpack_route::cKTX2Transcoder) && info.m_has_basis_tex_format && (info.m_basis_tex_format == expect_tex_fmt) &&
			(!info.m_basis_family), "%s: route %s, basis_tex_format %u (has %d), Basis family %d: expected the KTX2 transcoder, basis_tex_format %u, not a Basis "
			"family", pName, get_unpack_route_name(info.m_route), (uint32_t)info.m_basis_tex_format, info.m_has_basis_tex_format, info.m_basis_family,
			(uint32_t)expect_tex_fmt);
	else
		check(info.m_route != unpack_route::cKTX2Transcoder, "%s: the KTX2 transcoder took a file it must reject", pName);
	const unpack_format want_fmt = get_astc_unpack_format(block_w, block_h);
	check((u.get_format() == want_fmt) && info.m_hdr && (info.m_astc_hdr == 1), "%s: format %s, hdr %d, astc profile %d", pName, get_unpack_format_name(u.get_format()),
		info.m_hdr, info.m_astc_hdr);

	const bool fill = pRef && pRef->empty();
	if (pRef && (!fill))
		check(pRef->size() == u.get_num_images(), "%s: %u images, the reference has %u", pName, u.get_num_images(), pRef->size_u32());
	for (uint32_t i = 0; i < u.get_num_images(); i++)
	{
		uint32_t layer = 0, face = 0, level = 0;
		u.get_image_coords(i, layer, face, level);
		unpacked_image a, b, c;
		texture_image_data d;
		if ((!u.unpack(layer, face, level, a, err)) || (!uf.unpack(layer, face, level, b, err)) || (!uf.get_image_data(layer, face, level, d, err)))
		{
			check(false, "%s image %u: %s", pName, i, err.c_str());
			continue;
		}
		images++;
		check(a.m_hdr && (a.m_kind == unpacked_kind::cFloat), "%s image %u: not decoded as HDR float", pName, i);
		check(!diff_images(a, b), "%s layer %u face %u level %u: the transcoder route and the reader fallback differ", pName, layer, face, level);
		if (!test_decode(want_fmt, d.m_pData, d.m_size, d.m_width, d.m_height, c, 1))
			check(false, "%s image %u: the raw blocks don't decode", pName, i);
		else
			check(!diff_images(a, c), "%s layer %u face %u level %u: %u values differ from the ASTC HDR decoder's on the raw blocks", pName, layer, face, level,
				diff_images(a, c));
		if (fill)
			pRef->push_back(a);
		else if (pRef && (i < pRef->size()))
			check(!diff_images(a, (*pRef)[i]), "%s image %u: differs from the reference file's decode (the same blocks)", pName, i);
	}
}

static std::string ktx2_test_files_dir()
{
	const char* pEnv = getenv("BASISU_KTX2_TEST_FILES");
	std::string d = pEnv ? pEnv : "";
	while ((d.size() > 1) && ((d.back() == '/') || (d.back() == '\\')))
		d.pop_back();
	return d;
}

static void list_ktx2(const std::string& dir, basisu::vector<std::string>& names)
{
#ifdef _WIN32
	_finddata_t fd;
	const intptr_t h = _findfirst((dir + "/*.ktx2").c_str(), &fd);
	if (h == -1)
		return;
	do
		if (!(fd.attrib & _A_SUBDIR))
			names.push_back(fd.name);
	while (_findnext(h, &fd) == 0);
	_findclose(h);
#else
	DIR* pDir = opendir(dir.c_str());
	if (!pDir)
		return;
	while (const dirent* pEnt = readdir(pDir))
	{
		const std::string n = pEnt->d_name;
		if ((n.size() > 5) && (n.compare(n.size() - 5, 5, ".ktx2") == 0))
			names.push_back(n);
	}
	closedir(pDir);
#endif
	basisu::sort(names.begin(), names.end());
}

// A tracked KTX2 with one ASTC block zeroed (an invalid block: reserved block mode), ktx2_test_files/astc_hdr_allsizes/10x8_*_badblock.ktx2
// (see README_badblock.txt there). It must decode (no assert, Debug or Release) through the per-block route with exactly that block the error color
// (magenta) and every other texel equal to the original file's decode (the original block bytes, restored here in memory).
static void check_astc_badblock_file(const std::string& dir, const char* pName, const uint8_t orig_block[16], bool hdr, uint32_t& checked)
{
	const uint32_t bw = 10, bh = 8, bad_bx = 3, bad_by = 4, blocks_x = 7;
	uint8_vec f;
	const std::string path = dir + "/astc_hdr_allsizes/" + pName;
	if (!read_file_to_vec(path.c_str(), f) || (f.size() < 104))
	{
		check(false, "can't read %s", path.c_str());
		return;
	}
	const uint64_t level_ofs = (uint64_t)rd_le32(&f[80]) | ((uint64_t)rd_le32(&f[84]) << 32);
	const uint64_t blk_ofs = level_ofs + (uint64_t)(bad_by * blocks_x + bad_bx) * 16;
	if ((blk_ofs + 16) > f.size())
	{
		check(false, "%s: bad level offset", pName);
		return;
	}
	static const uint8_t s_zero[16] = { 0 };
	check(memcmp(&f[(size_t)blk_ofs], s_zero, 16) == 0, "%s: block (%u, %u) isn't the zeroed block", pName, bad_bx, bad_by);
	uint8_vec orig = f;
	memcpy(&orig[(size_t)blk_ofs], orig_block, 16);

	std::string err;
	texture_unpacker u, uo;
	if (!u.init(f.data(), f.size(), unpack_params_with_flags(basist::cDecodeFlagsNoDeblockFiltering), err) ||
		!uo.init(orig.data(), orig.size(), unpack_params_with_flags(basist::cDecodeFlagsNoDeblockFiltering, false), err))
	{
		check(false, "%s: init failed: %s", pName, err.c_str());
		return;
	}
	const texture_unpack_info& info = u.get_info();
	check((info.m_route != unpack_route::cKTX2Transcoder) && (info.m_astc_invalid_blocks == 1) && (u.get_format() == get_astc_unpack_format(bw, bh)) &&
		(info.m_hdr == hdr), "%s: route %s, %llu invalid blocks, format %s, hdr %d", pName, get_unpack_route_name(info.m_route),
		(unsigned long long)info.m_astc_invalid_blocks, get_unpack_format_name(u.get_format()), info.m_hdr);
	check(uo.get_info().m_astc_invalid_blocks == 0, "%s: the restored original has invalid blocks", pName);

	unpacked_image a, b;
	if (!u.unpack(0, 0, 0, a, err) || !uo.unpack(0, 0, 0, b, err))
	{
		check(false, "%s: unpack failed: %s", pName, err.c_str());
		return;
	}
	check((a.m_num_invalid_blocks == 1) && (b.m_num_invalid_blocks == 0) && (a.m_width == b.m_width) && (a.m_height == b.m_height) &&
		(a.m_kind == (hdr ? unpacked_kind::cFloat : unpacked_kind::cLDR8)), "%s: %u / %u invalid blocks, %ux%u vs %ux%u", pName, a.m_num_invalid_blocks,
		b.m_num_invalid_blocks, a.m_width, a.m_height, b.m_width, b.m_height);
	if ((a.m_width != b.m_width) || (a.m_height != b.m_height) || (a.m_kind != b.m_kind))
		return;
	uint32_t bad_in = 0, bad_out = 0, magenta_orig = 0;
	for (uint32_t y = 0; y < a.m_height; y++)
		for (uint32_t x = 0; x < a.m_width; x++)
		{
			const bool in_blk = ((x / bw) == bad_bx) && ((y / bh) == bad_by);
			bool is_magenta, same;
			if (hdr)
			{
				const vec4F& p = a.m_float(x, y), & q = b.m_float(x, y);
				is_magenta = (p[0] == 1.0f) && (p[1] == 0.0f) && (p[2] == 1.0f) && (p[3] == 1.0f);
				same = same_float(p[0], q[0]) && same_float(p[1], q[1]) && same_float(p[2], q[2]) && same_float(p[3], q[3]);
				magenta_orig += in_blk && (q[0] == 1.0f) && (q[1] == 0.0f) && (q[2] == 1.0f);
			}
			else
			{
				is_magenta = (a.m_ldr(x, y) == color_rgba(255, 0, 255, 255));
				same = (a.m_ldr(x, y) == b.m_ldr(x, y));
				magenta_orig += in_blk && (b.m_ldr(x, y) == color_rgba(255, 0, 255, 255));
			}
			if (in_blk)
				bad_in += !is_magenta;
			else
				bad_out += !same;
			checked++;
		}
	check(!bad_in && !bad_out && !magenta_orig, "%s: %u texels of the bad block aren't magenta, %u other texels differ from the original, %u original texels "
		"are magenta", pName, bad_in, bad_out, magenta_orig);
}

void test_unpacker_astc_hdr_4x4()
{
	test_begin_group("unpacker ASTC HDR 4x4 KTX2");
	// Own generator: the groups before this one keep their random sequences.
	basisu::rand rng(0xA57C4D4);
	uint32_t images = 0, files = 0;
	std::string err;

	// UASTC HDR 4x4 KTX2 originals (NONE with mips, Zstd without) and their twins.
	job_pool jp(1);
	basisu::vector<image> none;
	basisu::vector<imagef> hdr;
	hdr.push_back(make_test_image_hdr(rng, 37, 21, 12.0f));
	uint8_vec orig[2];
	const bool made = make_basis_file(basist::basis_tex_format::cUASTC_HDR_4x4, basist::cBASISTexType2D, none, hdr, true, nullptr, &orig[0], jp, err, -1, -1, false) &&
		make_basis_file(basist::basis_tex_format::cUASTC_HDR_4x4, basist::cBASISTexType2D, none, hdr, false, nullptr, &orig[1], jp, err, -1, -1, true);
	check(made, "making the UASTC HDR 4x4 KTX2 files failed: %s", err.c_str());
	for (uint32_t k = 0; made && (k < 2); k++)
	{
		const char* pName = k ? "twin_37x21_zstd" : "twin_mips_37x21";
		// The UASTC HDR 4x4 original: the KTX2 transcoder's UASTC HDR 4x4 path.
		texture_unpacker uo;
		check(uo.init(orig[k].data(), orig[k].size(), unpack_params_with_flags(basist::cDecodeFlagsNoDeblockFiltering), err) &&
			(uo.get_info().m_route == unpack_route::cKTX2Transcoder) && (uo.get_info().m_basis_tex_format == basist::basis_tex_format::cUASTC_HDR_4x4),
			"%s: the UASTC HDR 4x4 original isn't on the KTX2 transcoder's UASTC HDR 4x4 path", pName);
		basisu::vector<unpacked_image> ref;
		for (uint32_t i = 0; i < uo.get_num_images(); i++)
		{
			uint32_t layer = 0, face = 0, level = 0;
			uo.get_image_coords(i, layer, face, level);
			unpacked_image a;
			check(uo.unpack(layer, face, level, a, err), "%s: the original's image %u: %s", pName, i, err.c_str());
			ref.push_back(a);
		}
		uint8_vec twin = orig[k];
		if (!ktx2_astc_hdr4x4_dfd_flip(twin))
		{
			check(false, "%s: the DFD flip failed", pName);
			continue;
		}
		check_astc_hdr_file(pName, twin, true, 4, 4, &ref, images);
		files++;

		// Rejections built from the twin: the transcoder must not take them; the readers decode the blocks or fail cleanly.
		const uint32_t dfd = rd_le32(&twin[48]);
		uint8_vec dims6 = twin;
		dims6[dfd + 16] = 5;
		dims6[dfd + 17] = 5;
		texture_unpacker ur;
		if (ur.init(dims6.data(), dims6.size(), unpack_params_with_flags(basist::cDecodeFlagsNoDeblockFiltering), err))
		{
			check(ur.get_info().m_route != unpack_route::cKTX2Transcoder, "%s: DFD dims 6x6: the KTX2 transcoder took it", pName);
			basisu::vector<unpacked_subresource> all;
			std::string e2;
			if (!ur.unpack_all(all, e2))
				check(e2.size() > 0, "%s: DFD dims 6x6: unpack failed without a message", pName);
		}
		else
			check(err.size() > 0, "%s: DFD dims 6x6: init failed without a message", pName);

		uint8_vec cut = twin;
		cut.resize(cut.size() - 40);
		texture_unpacker ut;
		basisu::vector<unpacked_subresource> all;
		err.clear();
		const bool cut_ok = ut.init(cut.data(), cut.size(), unpack_params(), err) && ut.unpack_all(all, err);
		check((!cut_ok) && err.size(), "%s: a truncated file decoded, or failed without a message", pName);
	}

	// The tracked third-party files.
	const std::string dir = ktx2_test_files_dir();
	basisu::vector<std::string> names;
	if (dir.size())
		list_ktx2(dir + "/astc_hdr_4x4", names);
	else
		test_not_run("the tracked ASTC HDR 4x4 and bad-block files (BASISU_KTX2_TEST_FILES not set)");
	uint32_t tracked = 0, tracked_neg = 0;
	for (const std::string& n : names)
	{
		uint8_vec f;
		const std::string path = dir + "/astc_hdr_4x4/" + n;
		if (!read_file_to_vec(path.c_str(), f))
		{
			check(false, "can't read %s", path.c_str());
			continue;
		}
		if (n.compare(0, 4, "NEG_") == 0)
		{
			// The transcoder rejects these (ZLIB supercompression); the readers decode their blocks. (The former ASTC 5x5 SFLOAT negative is now a
			// valid standard ASTC HDR 5x5 file in astc_hdr_allsizes/.)
			check_astc_hdr_file(n.c_str(), f, false, 4, 4, nullptr, images);
			tracked_neg++;
		}
		else if (n.compare(0, 13, "uastc_hdr_4x4") == 0)
		{
			// KTX-Software's UASTC HDR 4x4 (model 167): the UASTC HDR 4x4 path; its twin decodes the same.
			texture_unpacker uo;
			check(uo.init(f.data(), f.size(), unpack_params_with_flags(basist::cDecodeFlagsNoDeblockFiltering), err) &&
				(uo.get_info().m_route == unpack_route::cKTX2Transcoder) && (uo.get_info().m_basis_tex_format == basist::basis_tex_format::cUASTC_HDR_4x4),
				"%s: not on the KTX2 transcoder's UASTC HDR 4x4 path", n.c_str());
			basisu::vector<unpacked_image> ref;
			for (uint32_t i = 0; i < uo.get_num_images(); i++)
			{
				uint32_t layer = 0, face = 0, level = 0;
				uo.get_image_coords(i, layer, face, level);
				unpacked_image a;
				check(uo.unpack(layer, face, level, a, err), "%s image %u: %s", n.c_str(), i, err.c_str());
				ref.push_back(a);
			}
			uint8_vec twin = f;
			check(ktx2_astc_hdr4x4_dfd_flip(twin), "%s: the DFD flip failed", n.c_str());
			check_astc_hdr_file((n + " (twin)").c_str(), twin, true, 4, 4, &ref, images);
			tracked++;
		}
		else
		{
			check_astc_hdr_file(n.c_str(), f, true, 4, 4, nullptr, images);
			tracked++;
		}
	}
	if (dir.size())
		check((tracked >= 9) && (tracked_neg >= 1), "%s/astc_hdr_4x4: %u files, %u NEG_ files: expected 9+ and 1+", dir.c_str(), tracked, tracked_neg);

	// One zeroed block in a valid ASTC 10x8 KTX2: HDR (10x8_desk_64x64.ktx2) and LDR sRGB (basisu -astc_ldr_10x8 of kodim03 resampled to 64x64).
	uint32_t badblock_texels = 0;
	if (dir.size())
	{
		static const uint8_t s_hdr_orig[16] = { 0xc2, 0xe4, 0xf8, 0x22, 0xcb, 0x8d, 0x00, 0xf0, 0xef, 0x06, 0xff, 0x66, 0xf0, 0xdf, 0x0e, 0xff };
		static const uint8_t s_ldr_orig[16] = { 0x91, 0x06, 0x7b, 0xea, 0x86, 0x3a, 0x01, 0x08, 0xe6, 0xc1, 0xe3, 0xa2, 0x2a, 0x60, 0x38, 0x2a };
		check_astc_badblock_file(dir, "10x8_desk_64x64_badblock.ktx2", s_hdr_orig, true, badblock_texels);
		check_astc_badblock_file(dir, "10x8_ldr_kodim03_64x64_badblock.ktx2", s_ldr_orig, false, badblock_texels);
	}

	char note[260];
	snprintf(note, sizeof(note), "(%u in-memory twins, %u tracked files, %u NEG_, %u images, %u bad-block texels%s)", files, tracked, tracked_neg, images,
		badblock_texels,
		dir.size() ? "" : "; SKIPPED the tracked files: BASISU_KTX2_TEST_FILES not set");
	test_end_group(note);
}

// The standard ASTC HDR KTX2 files at the 12 other 2D block sizes (BASISU_KTX2_TEST_FILES/astc_hdr_allsizes, vkFormat ASTC_WxH_SFLOAT_BLOCK, DFD model
// 162; see its README.txt). Per size: the route is the KTX2 transcoder, the format basis_tex_format::cASTC_HDR_WxH (42-53), unpack_format::cASTC_WxH,
// not a Basis family; every image's floats equal the reader fallback and the HDR-profile decode of the raw blocks; WxH_desk_64x64_zstd decodes the same
// as WxH_desk_64x64 (the same blocks). desk_64x64_5x5_legacy.ktx2 (formerly astc_hdr_4x4/NEG_desk_64x64_astc5x5.ktx2) is a valid 5x5 file: the same
// checks. NEG_*: the transcoder doesn't take them; the readers decode the blocks or fail cleanly. *_badblock.ktx2 are test_unpacker_astc_hdr_4x4()'s.
void test_unpacker_astc_hdr_wxh()
{
	test_begin_group("unpacker ASTC HDR WxH KTX2");
	const std::string dir = ktx2_test_files_dir();
	if (!dir.size())
	{
		test_not_run("unpacker ASTC HDR WxH KTX2 (BASISU_KTX2_TEST_FILES not set)");
		test_end_group("(SKIPPED: BASISU_KTX2_TEST_FILES not set)");
		return;
	}
	const std::string sub = dir + "/astc_hdr_allsizes";
	basisu::vector<std::string> names;
	list_ktx2(sub, names);

	const uint32_t first_fmt = (uint32_t)basist::basis_tex_format::cASTC_HDR_5x4, last_fmt = (uint32_t)basist::basis_tex_format::cASTC_HDR_12x12;
	uint32_t per_size[64] = { 0 };
	uint32_t images = 0, files = 0, neg = 0, legacy = 0, zstd_pairs = 0;
	std::string err;
	for (const std::string& n : names)
	{
		if (n.find("_badblock") != std::string::npos)
			continue;
		uint8_vec f;
		const std::string path = sub + "/" + n;
		if (!read_file_to_vec(path.c_str(), f))
		{
			check(false, "can't read %s", path.c_str());
			continue;
		}
		if (n.compare(0, 4, "NEG_") == 0)
		{
			texture_unpacker u;
			err.clear();
			if (u.init(f.data(), f.size(), unpack_params_with_flags(basist::cDecodeFlagsNoDeblockFiltering), err))
			{
				check(u.get_info().m_route != unpack_route::cKTX2Transcoder, "%s: the KTX2 transcoder took a file it must reject", n.c_str());
				basisu::vector<unpacked_subresource> all;
				std::string e2;
				if (!u.unpack_all(all, e2))
					check(e2.size() > 0, "%s: unpack failed without a message", n.c_str());
			}
			else
				check(err.size() > 0, "%s: init failed without a message", n.c_str());
			neg++;
			continue;
		}

		uint32_t bw = 0, bh = 0;
		if (n == "desk_64x64_5x5_legacy.ktx2")
		{
			bw = 5;
			bh = 5;
			legacy++;
		}
		else if (sscanf(n.c_str(), "%ux%u_", &bw, &bh) != 2)
		{
			check(false, "%s: unexpected name (no WxH_ prefix)", n.c_str());
			continue;
		}
		uint32_t fmt = 0;
		for (uint32_t i = first_fmt; i <= last_fmt; i++)
			if ((basist::basis_tex_format_get_block_width((basist::basis_tex_format)i) == bw) &&
				(basist::basis_tex_format_get_block_height((basist::basis_tex_format)i) == bh))
				fmt = i;
		if (!fmt)
		{
			check(false, "%s: %ux%u isn't one of the 12 ASTC HDR WxH sizes", n.c_str(), bw, bh);
			continue;
		}
		check(get_astc_unpack_format(bw, bh) != unpack_format::cInvalid, "%s: no unpack_format for %ux%u", n.c_str(), bw, bh);

		// WxH_desk_64x64_zstd: the same blocks as WxH_desk_64x64 (NONE).
		basisu::vector<unpacked_image> ref;
		const size_t zp = n.find("_desk_64x64_zstd.ktx2");
		if ((zp != std::string::npos) && ((zp + 21) == n.size()))
		{
			uint8_vec g;
			const std::string gpath = sub + "/" + n.substr(0, zp) + "_desk_64x64.ktx2";
			uint32_t dummy = 0;
			if (read_file_to_vec(gpath.c_str(), g))
			{
				check_astc_hdr_file((n + " (ref)").c_str(), g, true, bw, bh, &ref, dummy, (basist::basis_tex_format)fmt);
				zstd_pairs++;
			}
			else
				check(false, "can't read %s", gpath.c_str());
		}
		check_astc_hdr_file(n.c_str(), f, true, bw, bh, ref.size() ? &ref : nullptr, images, (basist::basis_tex_format)fmt);
		per_size[fmt]++;
		files++;
	}

	uint32_t sizes_seen = 0;
	for (uint32_t i = first_fmt; i <= last_fmt; i++)
	{
		// Per size: desk_64x64, _zstd, atrium mips, 1x1, array2, cube, cubearray2, yucca const, 2 PVRTexTool files (+ the edge file, -ch, legacy).
		check(per_size[i] >= 10, "%s: %u files of ASTC HDR %ux%u: expected 10+", sub.c_str(), per_size[i],
			basist::basis_tex_format_get_block_width((basist::basis_tex_format)i), basist::basis_tex_format_get_block_height((basist::basis_tex_format)i));
		sizes_seen += (per_size[i] != 0);
	}
	check((sizes_seen == 12) && (neg >= 8) && (legacy == 1) && (zstd_pairs == 12), "%s: %u sizes, %u NEG_, %u legacy, %u zstd pairs: expected 12, 8+, 1, 12",
		sub.c_str(), sizes_seen, neg, legacy, zstd_pairs);

	char note[200];
	snprintf(note, sizeof(note), "(%u files over %u sizes, %u NEG_, %u images)", files, sizes_seen, neg, images);
	test_end_group(note);
}

// ---- ASTC HDR with real alpha (basisu_unpack writes the decoder's alpha) ----------------------------------------------------------------------------

// An 8x8 ASTC HDR 4x4 image with real alpha, as a .astc file and a standard ASTC HDR 4x4 KTX2 (no supercompression), the same blocks:
// block 0 CEM 14 (HDR RGB + LDR alpha), block 1 CEM 15 (HDR RGB + HDR alpha), block 2 an HDR void-extent (4.0, 2.0, 1.0, alpha 0.5),
// block 3 CEM 11 (HDR RGB, alpha 1.0). Endpoints and weights are random (rng). pBlocks: the 64 block bytes.
bool make_astc_hdr_alpha_files(basisu::rand& rng, uint8_vec& astc_file, uint8_vec& ktx2_file, uint8_vec* pBlocks, std::string& err)
{
	uint8_vec blocks(64);
	const uint8_t cems[4] = { 14, 15, 0, 11 };
	for (uint32_t b = 0; b < 4; b++)
	{
		if (b == 2)
		{
			make_astc_void_extent(&blocks[32], true, 0x4400, 0x4000, 0x3C00, 0x3800);
			continue;
		}
		astc_helpers::log_astc_block lb;
		lb.clear();
		lb.m_grid_width = 4;
		lb.m_grid_height = 4;
		lb.m_weight_ise_range = 2;	// 4 levels
		lb.m_num_partitions = 1;
		lb.m_color_endpoint_modes[0] = cems[b];
		for (uint32_t i = 0; i < 16; i++)
			lb.m_weights[i] = (uint8_t)rng.irand(0, 3);
		// The endpoint range follows from the configuration: ask pack_astc_block() for it, then fill in endpoints in that range.
		int expected = -1;
		astc_helpers::astc_block phys;
		lb.m_endpoint_ise_range = 20;
		if (astc_helpers::pack_astc_block(phys, lb, &expected))
			expected = 20;
		if ((expected < 4) || (expected > 20))
		{
			err = string_format("block %u: no endpoint range for CEM %u", b, cems[b]);
			return false;
		}
		lb.m_endpoint_ise_range = (uint8_t)expected;
		const uint32_t levels = astc_helpers::get_ise_levels(expected);
		for (uint32_t i = 0; i < astc_helpers::get_num_cem_values(cems[b]); i++)
			lb.m_endpoints[i] = (uint8_t)rng.irand(0, levels - 1);
		if (!astc_helpers::pack_astc_block(phys, lb))
		{
			err = string_format("block %u: pack_astc_block failed (CEM %u)", b, cems[b]);
			return false;
		}
		memcpy(&blocks[b * 16], &phys, 16);
	}

	// .astc: magic, block 4x4x1, 8x8x1.
	const uint8_t hdr[16] = { 0x13, 0xAB, 0xA1, 0x5C, 4, 4, 1, 8, 0, 0, 8, 0, 0, 1, 0, 0 };
	astc_file.resize(0);
	astc_file.append(hdr, 16);
	astc_file.append(blocks.data(), 64);

	// KTX2: a UASTC HDR 4x4 file of the same size (8x8, one level, no supercompression), DFD-flipped to standard ASTC HDR 4x4, its blocks replaced.
	job_pool jp(1);
	basisu::vector<image> none;
	basisu::vector<imagef> hdr_imgs;
	hdr_imgs.push_back(make_test_image_hdr(rng, 8, 8, 4.0f));
	if (!make_basis_file(basist::basis_tex_format::cUASTC_HDR_4x4, basist::cBASISTexType2D, none, hdr_imgs, false, nullptr, &ktx2_file, jp, err, -1, -1, false))
		return false;
	if (!ktx2_astc_hdr4x4_dfd_flip(ktx2_file) || (rd_le32(&ktx2_file[44]) != 0) || (rd_le32(&ktx2_file[40]) != 1))
	{
		err = "the UASTC HDR 4x4 KTX2 isn't a one-level, unsupercompressed file";
		return false;
	}
	const uint64_t ofs = rd_le32(&ktx2_file[80]) | ((uint64_t)rd_le32(&ktx2_file[84]) << 32), len = rd_le32(&ktx2_file[88]);
	if ((len != 64) || (ofs + 64 > ktx2_file.size()))
	{
		err = "the UASTC HDR 4x4 KTX2's level 0 isn't 64 bytes";
		return false;
	}
	memcpy(&ktx2_file[(size_t)ofs], blocks.data(), 64);
	if (pBlocks)
		*pBlocks = blocks;
	return true;
}

// ASTC HDR with real alpha (endpoint modes 14 and 15, an HDR void-extent with alpha 0.5) through texture_unpacker on every route (KTX2 transcoder,
// the KTX2 reader fallback, .astc): the decoded alpha stays in the image, equal on every route and to unpack_image_data()'s decode of the blocks;
// labelled as able to store alpha (as ASTC LDR); the writer outputs it by default (it isn't 1.0) and with m_alpha 1, never with m_alpha 0.
void test_unpacker_astc_hdr_alpha()
{
	test_begin_group("unpacker ASTC HDR alpha");
	basisu::rand rng(0xA1FA14);
	uint32_t images = 0;
	for (uint32_t iter = 0; iter < 8; iter++)
	{
		uint8_vec astc_file, ktx2_file, blocks;
		std::string err;
		if (!make_astc_hdr_alpha_files(rng, astc_file, ktx2_file, &blocks, err))
		{
			check(false, "making the ASTC HDR alpha files: %s", err.c_str());
			break;
		}
		unpacked_image ref;
		if (!test_decode(unpack_format::cASTC_4x4, blocks.data(), blocks.size(), 8, 8, ref, 1))
		{
			check(false, "iter %u: the reference decode failed", iter);
			continue;
		}
		// The blocks really carry alpha: CEM 14 and 15 blocks have some alpha other than 1.0, the void-extent 0.5, CEM 11 1.0.
		uint32_t non1[4] = { 0, 0, 0, 0 };
		for (uint32_t y = 0; y < 8; y++)
			for (uint32_t x = 0; x < 8; x++)
				non1[(x >> 2) + (y >> 2) * 2] += (ref.m_float(x, y)[3] != 1.0f);
		check(non1[0] && non1[1] && (non1[2] == 16) && !non1[3] && (ref.m_float(0, 4)[3] == 0.5f) && !ref.m_num_invalid_blocks,
			"iter %u: reference alpha non-1.0 per block %u %u %u %u, void-extent alpha %f, %u invalid", iter, non1[0], non1[1], non1[2], non1[3],
			ref.m_float(0, 4)[3], ref.m_num_invalid_blocks);
		const uint32_t total_non1 = non1[0] + non1[1] + non1[2] + non1[3];

		struct route_case { const char* m_pName; const uint8_vec* m_pFile; bool m_use_transcoder; bool m_expect_transcoder; };
		const route_case cases[3] = { { "KTX2 transcoder", &ktx2_file, true, true }, { "KTX2 -no_transcoder", &ktx2_file, false, false }, { ".astc", &astc_file, true, false } };
		for (const route_case& rc : cases)
		{
			texture_unpacker u;
			unpacked_image img;
			if (!u.init(rc.m_pFile->data(), rc.m_pFile->size(), unpack_params_with_flags(basist::cDecodeFlagsNoDeblockFiltering, rc.m_use_transcoder), err) ||
				!u.unpack(0, 0, 0, img, err))
			{
				check(false, "iter %u %s: %s", iter, rc.m_pName, err.c_str());
				continue;
			}
			images++;
			check((u.get_info().m_route == unpack_route::cKTX2Transcoder) == rc.m_expect_transcoder, "iter %u %s: route %s", iter, rc.m_pName,
				get_unpack_route_name(u.get_info().m_route));
			check((img.m_kind == unpacked_kind::cFloat) && img.m_hdr && img.m_alpha_stored && (diff_images(img, ref) == 0), "iter %u %s: %u texels differ from the "
				"reference decode (alpha included)", iter, rc.m_pName, diff_images(img, ref));

			basisu::vector<unpack_output> outs;
			unpack_save_result r;
			unpack_save_options o;
			for (int a = -1; a <= 1; a++)
			{
				o.m_alpha = a;
				const bool ok = build_unpacked_outputs(img, o, outs, &r, err) && (outs.size() == 1) && outs[0].m_exr;
				bool good = ok && (outs[0].m_exr_chans == ((a == 0) ? 3u : 4u)) && (r.m_wrote_alpha == (a != 0)) &&
					(r.m_alpha_non_opaque_texels == ((a == 0) ? 0 : total_non1));
				for (uint32_t y = 0; good && (y < 8); y++)
					for (uint32_t x = 0; good && (x < 8); x++)
						for (uint32_t c = 0; good && (c < outs[0].m_exr_chans); c++)
							good = same_float(outs[0].m_exr_image(x, y)[c], ref.m_float(x, y)[c]);
				check(good, "iter %u %s, m_alpha %d: EXR %u channels (wrote alpha %d, %llu non-opaque): expected the decoded RGB%s", iter, rc.m_pName, a,
					ok ? outs[0].m_exr_chans : 0, r.m_wrote_alpha, (unsigned long long)r.m_alpha_non_opaque_texels, (a == 0) ? "" : "A");
			}
		}
	}
	char note[64];
	snprintf(note, sizeof(note), "(%u images)", images);
	test_end_group(note);
}
