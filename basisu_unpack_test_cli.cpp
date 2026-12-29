// basisu_unpack_test_cli.cpp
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
// Self test: the command line, run in process: option parsing and its errors, output naming, every output type and policy, -info,
// -dump_kvd, -output_file, failure counting and exit codes, -quiet, signed output (plan sections 12 and 34).
#include "basisu_unpack_test.h"
#include "encoder/basisu_format_names.h"

#if !defined(_WIN32) && !defined(__wasi__)
#include <thread>
#include <sys/stat.h>
#endif

//-----------------------------------------------------------------------------------
// The command line (U3), run in process through run_unpack_cli() with stdout/stderr captured: option parsing and its errors, output naming,
// every output type and policy (QOI colorspace byte, PNG sRGB chunk), -info, -dump_kvd, -output_file, failure counting and exit codes, -quiet.
// Files go to the temp directory under a random prefix and are removed afterwards.

struct cli_test_env
{
	std::string m_prefix;			// <temp>/bu_unpack_cli_<random>
	std::string m_out_fn, m_err_fn;
	basisu::vector<std::string> m_cleanup;

	std::string path(const char* pName) { const std::string p = m_prefix + pName; m_cleanup.push_back(p); return p; }

	// Runs the command line with args (plus -no_multithreading unless threads); returns the exit code, stdout and stderr.
	int run(const std::vector<std::string>& args, std::string& out, std::string& err, bool threads = false)
	{
		basisu::vector<const char*> argv;
		argv.push_back("basisu_unpack");
		if (!threads)
			argv.push_back("-no_multithreading");
		for (const std::string& a : args)
			argv.push_back(a.c_str());
		int status;
		{
			stream_redirect so(stdout, m_out_fn.c_str()), se(stderr, m_err_fn.c_str());
			status = run_unpack_cli((int)argv.size(), argv.data());
		}
		out = read_text_file(m_out_fn);
		err = read_text_file(m_err_fn);
		return status;
	}

	~cli_test_env()
	{
		for (const std::string& f : m_cleanup)
			remove(f.c_str());
		remove(m_out_fn.c_str());
		remove(m_err_fn.c_str());
	}
};

// The chunk types of a PNG file, in order.
basisu::vector<std::string> png_chunk_types(const uint8_vec& f)
{
	basisu::vector<std::string> types;
	for (size_t ofs = 8; ofs + 12 <= f.size(); )
	{
		const uint32_t len = ((uint32_t)f[ofs] << 24) | ((uint32_t)f[ofs + 1] << 16) | ((uint32_t)f[ofs + 2] << 8) | f[ofs + 3];
		types.push_back(std::string(reinterpret_cast<const char*>(&f[ofs + 4]), 4));
		ofs += 12 + (size_t)len;
	}
	return types;
}

bool has_chunk(const basisu::vector<std::string>& types, const char* pType)
{
	for (const std::string& t : types)
		if (t == pType)
			return true;
	return false;
}

// A DX10 DDS of one w x h image of the given DXGI format (data as given).
uint8_vec make_dx10_dds(uint32_t dxgi, uint32_t w, uint32_t h, uint32_t bytes_per_pixel, const uint8_vec& data)
{
	uint8_vec f;
	append_le32(f, 0x20534444);			// "DDS "
	const uint32_t hdr[31] = { 124, 0x100F, h, w, w * bytes_per_pixel, 0, 1, 0,0,0,0,0,0,0,0,0,0,0,
		32, 4, 0x30315844, 0, 0, 0, 0, 0,	// DDS_PIXELFORMAT: DDPF_FOURCC "DX10"
		0x1000, 0, 0, 0, 0 };
	for (uint32_t v : hdr)
		append_le32(f, v);
	const uint32_t dx10[5] = { dxgi, 3, 0, 1, 0 };
	for (uint32_t v : dx10)
		append_le32(f, v);
	f.append(data);
	return f;
}

static bool contains(const std::string& s, const char* pText) { return s.find(pText) != std::string::npos; }

// Reads one of our PNG outputs: false if it's missing or invalid.
bool cli_read_png(const std::string& fn, uint32_t& w, uint32_t& h, uint32_t& chans, uint32_t& bits, basisu::vector<uint16_t>& samples,
	basisu::vector<std::string>* pChunks)
{
	uint8_vec f;
	std::string err;
	if (!read_file_to_vec(fn.c_str(), f))
		return false;
	if (pChunks)
		*pChunks = png_chunk_types(f);
	const bool ok = test_read_png(f, w, h, chans, bits, samples, err);
	return ok && (!pChunks || (has_chunk(*pChunks, "sRGB") == g_test_png_srgb));
}

bool file_exists(const std::string& fn)
{
	FILE* pF = fopen_safe(fn.c_str(), "rb");
	if (!pF)
		return false;
	fclose(pF);
	return true;
}

// .basis: recomputes the data and header CRC-16s after an edit (nothing for a file too small for its header or declared data).
static void fix_basis_crcs(uint8_vec& f)
{
	if (f.size() < sizeof(basist::basis_file_header))
		return;
	basist::basis_file_header* pHdr = reinterpret_cast<basist::basis_file_header*>(f.data());
	if ((uint64_t)(uint32_t)pHdr->m_data_size > f.size() - sizeof(basist::basis_file_header))
		return;
	pHdr->m_data_crc16 = basist::crc16(f.data() + sizeof(basist::basis_file_header), pHdr->m_data_size, 0);
	pHdr->m_header_crc16 = basist::crc16(&pHdr->m_data_size, sizeof(basist::basis_file_header) - BASISU_OFFSETOF(basist::basis_file_header, m_data_size), 0);
}

// .basis: the slice descriptions, or nullptr when the file is too small for them.
static basist::basis_slice_desc* get_basis_slices(uint8_vec& f, uint32_t& num_slices)
{
	num_slices = 0;
	if (f.size() < sizeof(basist::basis_file_header))
		return nullptr;
	const basist::basis_file_header* pHdr = reinterpret_cast<const basist::basis_file_header*>(f.data());
	const uint32_t n = pHdr->m_total_slices, ofs = pHdr->m_slice_desc_file_ofs;
	if ((uint64_t)ofs + (uint64_t)n * sizeof(basist::basis_slice_desc) > f.size())
		return nullptr;
	num_slices = n;
	return reinterpret_cast<basist::basis_slice_desc*>(f.data() + ofs);
}

// .basis: sets (alpha) or clears the alpha flags (the header's has-alpha-slices and every slice's has-alpha) and fixes the CRCs. Returns the
// number of flags changed, or -1 for a file too small for its slice descriptions.
static int set_basis_alpha_flags(uint8_vec& f, bool alpha)
{
	uint32_t num_slices = 0;
	basist::basis_slice_desc* pSlices = get_basis_slices(f, num_slices);
	if (!pSlices)
		return -1;
	basist::basis_file_header* pHdr = reinterpret_cast<basist::basis_file_header*>(f.data());
	int changed = 0;
	const uint32_t hf = pHdr->m_flags, hf2 = alpha ? (hf | basist::cBASISHeaderFlagHasAlphaSlices) : (hf & ~(uint32_t)basist::cBASISHeaderFlagHasAlphaSlices);
	changed += (hf != hf2);
	pHdr->m_flags = (uint16_t)hf2;
	for (uint32_t i = 0; i < num_slices; i++)
	{
		const uint32_t sf = pSlices[i].m_flags, sf2 = alpha ? (sf | basist::cSliceDescFlagsHasAlpha) : (sf & ~(uint32_t)basist::cSliceDescFlagsHasAlpha);
		changed += (sf != sf2);
		pSlices[i].m_flags = (uint8_t)sf2;
	}
	fix_basis_crcs(f);
	return changed;
}

void test_cli(basisu::rand& rng)
{
	test_begin_group("command line");
	if (!stream_redirect_works())
	{
		// Every check here reads the command line's stdout/stderr.
		test_not_run("command line (no stdout/stderr capture)");
		test_end_group("skipped: no stdout/stderr capture in this build (WASI)");
		return;
	}

	cli_test_env env;
	char suffix[96];
	snprintf(suffix, sizeof(suffix), "%08x_%s", rng.urand32(), get_test_unique_tag().c_str());
	const std::string dir = get_test_temp_dir();
	env.m_prefix = dir + "/bu_unpack_cli_" + suffix;
	env.m_out_fn = env.m_prefix + "_stdout.txt";
	env.m_err_fn = env.m_prefix + "_stderr.txt";
	auto out_name = [&](const char* pInput_base, uint32_t level, uint32_t face, uint32_t layer, const char* pSuffix_ext) -> std::string
	{
		return env.path(string_format("%s_unpacked_level_%u_face_%u_layer_%04u%s", pInput_base, level, face, layer, pSuffix_ext).c_str());
	};

	// ---- Test inputs
	astc_block_pool no_astc;
	std::string err_msg;
	packed_texture rgba_tex, eac_tex, half_tex, bc4_tex, cube_tex;
	make_random_packed(rng, no_astc, cDDSFmtA8B8G8R8, 13, 9, 3, 2, 1, true, rgba_tex);
	make_random_packed(rng, no_astc, cDDSFmtEAC_R11, 8, 8, 1, 1, 1, false, eac_tex);
	make_random_packed(rng, no_astc, cDDSFmtBC4, 8, 4, 1, 1, 1, false, bc4_tex);
	make_random_packed(rng, no_astc, cDDSFmtA8B8G8R8, 4, 4, 2, 1, 6, false, cube_tex);
	// Half data: values in [-2, 3] (no NaN/Inf), so clamping is visible.
	make_random_packed(rng, no_astc, cDDSFmtRGBA16F, 8, 8, 1, 1, 1, false, half_tex);
	for (size_t i = 0; i + 1 < half_tex.m_subresources[0].size(); i += 2)
	{
		const float v = (float)(rng.urand32() % 5001) / 1000.0f - 2.0f;
		const basist::half_float hv = basist::float_to_half(v);
		half_tex.m_subresources[0][i] = (uint8_t)hv;
		half_tex.m_subresources[0][i + 1] = (uint8_t)(hv >> 8);
	}

	ktx2_write_params kp;
	kp.m_zstd = false;
	uint8_vec rgba_ktx2, eac_ktx2, half_ktx2, bc4_ktx2, cube_ktx2, rgba_dds;
	const bool made = write_ktx2_from_packed(rgba_ktx2, rgba_tex, kp, err_msg) && write_ktx2_from_packed(eac_ktx2, eac_tex, kp, err_msg) &&
		write_ktx2_from_packed(half_ktx2, half_tex, kp, err_msg) && write_ktx2_from_packed(bc4_ktx2, bc4_tex, kp, err_msg) &&
		write_ktx2_from_packed(cube_ktx2, cube_tex, kp, err_msg) && write_dds_from_packed(rgba_dds, rgba_tex, err_msg);
	check(made, "building the test files: %s", err_msg.c_str());
	if (!made)
	{
		test_end_group();
		return;
	}

	// SNORM: a 4x4 R8G8B8A8_SNORM DDS (DXGI 31) with -128, -127, 0, 127 and random values.
	uint8_vec snorm_px(64);
	for (uint32_t i = 0; i < 64; i++)
		snorm_px[i] = (uint8_t)rng.urand32();
	snorm_px[0] = 0x80;
	snorm_px[1] = 0x81;
	snorm_px[2] = 0;
	snorm_px[3] = 0x7F;
	const uint8_vec snorm_dds = make_dx10_dds(31, 4, 4, 4, snorm_px);

	// KTX1 2x2 RGBA8 with KTXorientation "S=r,T=u" (rows bottom-up) and KTXswizzle "bgr1".
	uint8_vec kvd;
	append_kv(kvd, "KTXorientation", std::string("S=r,T=u", 8));
	append_kv(kvd, "KTXswizzle", std::string("bgr1", 5));
	uint8_vec orient_px(16);
	for (uint32_t i = 0; i < 16; i++)
		orient_px[i] = (uint8_t)(i * 16 + 3);
	const uint8_vec orient_ktx1 = make_ktx1(kvd, 0x1401, 0x1908, 0x8058, 2, 2, &orient_px);

	const std::string rgba_fn = env.path("_rgba.ktx2"), eac_fn = env.path("_eac.ktx2"), half_fn = env.path("_half.ktx2"), bc4_fn = env.path("_bc4.ktx2"),
		cube_fn = env.path("_cube.ktx2"), snorm_fn = env.path("_snorm.dds"), orient_fn = env.path("_orient.ktx"), rgba_dds_fn = env.path("_rgbadds.dds"),
		mismatch_fn = env.path("_mismatch.dds"), bad_fn = env.path("_bad.ktx2"), missing_fn = env.m_prefix + "_missing.ktx2", list_fn = env.path("_list.txt"),
		as_png_fn = env.path("_inpng.png");
	uint8_vec bad = rgba_ktx2;
	bad.resize(100);
	bool wrote = write_vec_to_file(rgba_fn.c_str(), rgba_ktx2) && write_vec_to_file(eac_fn.c_str(), eac_ktx2) && write_vec_to_file(half_fn.c_str(), half_ktx2) &&
		write_vec_to_file(bc4_fn.c_str(), bc4_ktx2) && write_vec_to_file(cube_fn.c_str(), cube_ktx2) && write_vec_to_file(snorm_fn.c_str(), snorm_dds) &&
		write_vec_to_file(orient_fn.c_str(), orient_ktx1) && write_vec_to_file(rgba_dds_fn.c_str(), rgba_dds) && write_vec_to_file(mismatch_fn.c_str(), rgba_ktx2) &&
		write_vec_to_file(bad_fn.c_str(), bad) && write_vec_to_file(as_png_fn.c_str(), eac_ktx2);
	{
		const std::string list = rgba_fn + "\n  " + eac_fn + "  \r\n\n";
		wrote = wrote && write_data_to_file(list_fn.c_str(), list.data(), list.size());
	}
	check(wrote, "writing the test files to \"%s\"", dir.c_str());
	if (!wrote)
	{
		test_end_group();
		return;
	}

	// Output names relative to the prefix (outputs are <output_path>/<input name>_unpacked_...).
	const std::string rgba_base = "_rgba", eac_base = "_eac", half_base = "_half", bc4_base = "_bc4", cube_base = "_cube", snorm_base = "_snorm",
		orient_base = "_orient";
	std::string out, err;
	int st;

	// ---- Option parsing: bad values and combinations are errors (exit 1, a message on stderr, nothing processed).
	{
		struct bad_case { std::vector<std::string> m_args; const char* m_pMsg; };
		const bad_case s_bad[] =
		{
			{ { "-level", "-1", rgba_fn }, "-level: expected an integer" },
			{ { "-level", "x", rgba_fn }, "-level: expected an integer" },
			{ { "-face", "6", rgba_fn }, "-face: expected an integer in [0,5]" },
			{ { "-layer", "1e3", rgba_fn }, "-layer: expected an integer" },
			{ { "-signed_out", "png4", rgba_fn }, "expected exr, png8, png16 or qoi" },
			{ { "-out_swizzle", "rgbx", rgba_fn }, "expected 4 letters from r g b a 0 1" },
			{ { "-out_swizzle", "rgb", rgba_fn }, "expected 4 letters" },
			{ { "-max_threads", "0", rgba_fn }, "-max_threads: expected an integer in [1,1024]" },
			{ { "-max_kvd_bytes", "1k", rgba_fn }, "-max_kvd_bytes: expected a byte count" },
			{ { "-max_kvd_bytes", "-5", rgba_fn }, "-max_kvd_bytes: expected a byte count" },
			{ { "-etcpak_dds_format", "etc3", rgba_fn }, "isn't one of etc1, etc2_rgb, etc2_r, etc2_rgba, etc2_rg" },
			{ { "-transcode_channels", "4", "1", rgba_fn }, "-transcode_channels: expected an integer in [-1,3], got \"4\"" },
			{ { "-transcode_channels", "0", "-2", rgba_fn }, "-transcode_channels: expected an integer in [-1,3], got \"-2\"" },
			{ { "-transcode_channels", "0", "x", rgba_fn }, "-transcode_channels: expected an integer in [-1,3], got \"x\"" },
			{ { rgba_fn, "-transcode_channels", "0" }, "Expected 2 value(s) to follow -transcode_channels" },
			{ { "-png", "-exr", rgba_fn }, "-png and -exr can't be used together" },
			{ { "-qoi", "--png", rgba_fn }, "-qoi and -png can't be used together" },
			{ { "-exr_half", "-exr_float", rgba_fn }, "-exr_half and -exr_float can't be used together" },
			{ { "-no_alpha", "-force_alpha", rgba_fn }, "-no_alpha and -force_alpha can't be used together" },
			{ { "-astc_srgb", "-astc_linear", rgba_fn }, "-astc_srgb and -astc_linear can't be used together" },
			{ { "-astc_hdr", "-astc_ldr", rgba_fn }, "-astc_hdr and -astc_ldr can't be used together" },
			{ { "-transcode_disable_deblocking", "-transcode_force_deblocking", rgba_fn }, "-transcode_no_deblocking and -transcode_force_deblocking can't be used together" },
			{ { "-out_srgb", "-out_linear", rgba_fn }, "-out_srgb and -out_linear can't be used together" },
			{ { "-split_alpha", "-no_alpha", rgba_fn }, "-split_alpha and -no_alpha can't be used together" },
			{ { "-output_file", env.m_prefix + "_x.png", "-info", rgba_fn }, "-output_file can't be used with -info" },
			{ { "-output_file", env.m_prefix + "_x.png", "-split_alpha", rgba_fn }, "-split_alpha writes two" },
			{ { "-output_file", env.m_prefix + "_x.png", rgba_fn, eac_fn }, "-output_file needs exactly one input file (2 given)" },
			{ { "-output_file", env.m_prefix + "_x.bmp", rgba_fn }, "the extension must be .png, .exr or .qoi" },
			{ { "-bogus_option", rgba_fn }, "Unrecognized command line option: -bogus_option" },
			{ { "-no_etc1s_chroma_filtering", rgba_fn }, "Unrecognized command line option: -no_etc1s_chroma_filtering" },	// (deprecated in basisu; not accepted here)
			{ { rgba_fn, "-level" }, "Expected 1 value(s) to follow -level" },
			{ { "-y_flip" }, "No input files" },
			{ { "@" + env.m_prefix + "_nolist.txt" }, "Failed opening listing file" },
		};
		for (const bad_case& c : s_bad)
		{
			st = env.run(c.m_args, out, err);
			std::string joined;
			for (const std::string& a : c.m_args)
				joined += " " + a;
			check((st == EXIT_FAILURE) && contains(err, c.m_pMsg) && !contains(out, "->"), "bad command line%s: status %d, stderr \"%s\"", joined.c_str(), st, err.c_str());
		}
		// Accepted spellings: --name, any case, aliases, repeating the same choice.
		st = env.run({ "--INFO", "-quiet", "-transcode_disable_deblocking", "-transcode_no_deblocking", rgba_fn }, out, err);
		check((st == EXIT_SUCCESS) && out.empty() && err.empty(), "accepted spellings (-info): status %d, stdout \"%s\", stderr \"%s\"", st, out.c_str(), err.c_str());
		st = env.run({ "-quiet", "-PNG", "--png", "-out_path", dir, "-Out_Swizzle", "RGBA", rgba_fn }, out, err);
		check((st == EXIT_SUCCESS) && out.empty() && err.empty(), "accepted spellings (unpack): status %d, stdout \"%s\", stderr \"%s\"", st, out.c_str(), err.c_str());
		// -transcode_channels (basisu's option, the shared parse): -1..3 is accepted.
		st = env.run({ "-info", "-quiet", "-transcode_channels", "-1", "3", rgba_fn }, out, err);
		check((st == EXIT_SUCCESS) && out.empty() && err.empty(), "-transcode_channels -1 3: status %d, stderr \"%s\"", st, err.c_str());
		// Layered help: short default, topics + aliases, full reference manual, unknown topics, and non-topic fallbacks.
		auto count_substr = [](const std::string& haystack, const char* pNeedle) -> size_t {
			size_t n = 0, pos = 0;
			const size_t needle_len = strlen(pNeedle);
			while ((pos = haystack.find(pNeedle, pos)) != std::string::npos)
			{
				n++;
				pos += needle_len;
			}
			return n;
		};
		static const char* const s_short_help_flags[] = { "-help", "--help", "-h", "-?", "-HELP", "--Help" };
		for (const char* pFlag : s_short_help_flags)
		{
			for (int t = 0; t < 2; t++)
			{
				st = env.run({ pFlag }, out, err, t != 0);
				check((st == EXIT_SUCCESS) && err.empty() && contains(out, "Usage: basisu_unpack") &&
					contains(out, "Detailed help: basisu_unpack -help <topic>  (also -h, --help, -?, -help_all)"),
					"short help %s (threads=%d): status %d, stderr \"%s\"", pFlag, t, st, err.c_str());
			}
		}
		// --? is not accepted (opt_match does not alias --? to -?).
		st = env.run({ "--?" }, out, err, true);
		check((st == EXIT_FAILURE) && out.empty() && contains(err, "Unrecognized command line option: --?"),
			"--?: status %d, stdout \"%s\", stderr \"%s\"", st, out.c_str(), err.c_str());

		// All 5 topics and representative case-insensitive aliases.
		struct help_topic_case { const char* m_pQuery; const char* m_pExpect; bool m_threads; };
		static const help_topic_case s_topic_cases[] =
		{
			{ "general", "Output names:", true },
			{ "IO", "Output names:", false },
			{ "FILES", "-output_file", false },
			{ "output", "Output type and precision:", false },
			{ "HDR", "-no_map_range:", false },
			{ "Swizzle", "-out_swizzle <xyzw>:", false },
			{ "decode", " -etc1s_hq_chroma_filtering:", true },
			{ "DeCoDe", " -transcode_channels <c0> <c1>:", false },
			{ "ASTC", "-astc_srgb / -astc_linear:", false },
			{ "info", "-help [topic|all]", false },
			{ "KVD", "-max_kvd_bytes", false },
			{ "Threads", "-max_threads", false },
			{ "formats", "(see -help decode).", false },
			{ "DDS", "Formats it decodes", false },
		};
		for (const help_topic_case& tc : s_topic_cases)
		{
			st = env.run({ "-help", tc.m_pQuery }, out, err, tc.m_threads);
			check((st == EXIT_SUCCESS) && err.empty() && contains(out, tc.m_pExpect),
				"-help %s: status %d, stderr \"%s\"", tc.m_pQuery, st, err.c_str());
		}
		// -help decode documents both ETC1S chroma filtering options and -transcode_channels.
		st = env.run({ "-help", "decode" }, out, err, true);
		check((st == EXIT_SUCCESS) && err.empty() &&
			contains(out, " -etc1s_hq_chroma_filtering:") &&
			contains(out, " -no_etc1s_hq_chroma_filtering:") &&
			contains(out, " -transcode_channels <c0> <c1>:"),
			"-help decode: ETC1S chroma filtering or -transcode_channels entries are missing");

		// Full reference manual: -help all / full and -help_all / --help-all variants; wiki URL must appear exactly once.
		struct help_all_case { std::vector<std::string> m_args; bool m_threads; };
		const help_all_case s_all_cases[] =
		{
			{ { "-help", "all" }, true },
			{ { "-help", "ALL" }, false },
			{ { "-help", "full" }, true },
			{ { "-help_all" }, true },
			{ { "--help_all" }, false },
			{ { "-help-all" }, false },
			{ { "--help-all" }, true },
			{ { "-HELP_ALL" }, false },
			{ { "-help_all", "-no_simd" }, true },
		};
		for (const help_all_case& ac : s_all_cases)
		{
			st = env.run(ac.m_args, out, err, ac.m_threads);
			const size_t wiki_count = count_substr(out, "https://github.com/BinomialLLC/basis_universal/wiki");
			check((st == EXIT_SUCCESS) && err.empty() &&
				contains(out, "Usage: basisu_unpack") &&
				contains(out, " -etc1s_hq_chroma_filtering:") &&
				contains(out, " -no_etc1s_hq_chroma_filtering:") &&
				contains(out, " -transcode_channels <c0> <c1>:") &&
				contains(out, "Formats it decodes") &&
				(wiki_count == 1),
				"full help %s: status %d, wiki_count %zu, stderr \"%s\"", ac.m_args[0].c_str(), st, wiki_count, err.c_str());
		}

		// Unknown topics fail with exit code 1, empty stdout, and error + dynamic topic index on stderr.
		const help_all_case s_unknown_topics[] =
		{
			{ { "-help", "bogus" }, true },
			{ { "-help", "bogus" }, false },
			{ { "-h", "notatopic" }, true },
			{ { "-?", "unknown" }, true },
		};
		for (const help_all_case& ut : s_unknown_topics)
		{
			st = env.run(ut.m_args, out, err, ut.m_threads);
			check((st == EXIT_FAILURE) && out.empty() &&
				contains(err, "Unknown help topic") &&
				contains(err, "Detailed help: basisu_unpack -help <topic>") &&
				contains(err, "  general ") &&
				contains(err, "  formats ") &&
				contains(err, "  all "),
				"unknown help topic %s: status %d, stdout \"%s\", stderr \"%s\"", ut.m_args[1].c_str(), st, out.c_str(), err.c_str());
		}

		// Non-topic tokens following -help fall back cleanly to short help (exit 0, empty stderr).
		static const char* const s_non_topics[] = { "foo.ktx2", "@list.txt", "-info", "--version", "a/b", "a\\b", "C:foo" };
		for (const char* pTok : s_non_topics)
		{
			st = env.run({ "-help", pTok }, out, err, true);
			check((st == EXIT_SUCCESS) && err.empty() &&
				contains(out, "Usage: basisu_unpack") &&
				contains(out, "Detailed help: basisu_unpack -help <topic>"),
				"-help %s fallback: status %d, stderr \"%s\"", pTok, st, err.c_str());
		}

		// Early exit before trailing unknown options.
		st = env.run({ "-help", "decode", "-bogus_option" }, out, err, true);
		check((st == EXIT_SUCCESS) && err.empty() && contains(out, " -etc1s_hq_chroma_filtering:"),
			"-help decode -bogus_option: status %d, stderr \"%s\"", st, err.c_str());
	}

	// ---- Default unpack: every image, <base>_unpacked_level_L_face_F_layer_NNNN.png, values = texture_unpacker's decode.
	texture_unpacker ref;
	check(ref.init(rgba_ktx2.data(), rgba_ktx2.size(), unpack_params(), err_msg), "reference init: %s", err_msg.c_str());
	st = env.run({ "-output_path", dir, rgba_fn }, out, err);
	check((st == EXIT_SUCCESS) && contains(out, "-> 6 PNG files") && contains(out, "sRGB 13x9, 3 levels, 2 layers"), "default unpack: status %d, stdout \"%s\" stderr \"%s\"",
		st, out.c_str(), err.c_str());
	{
		// Every written file is listed under the summary line, by its full path (Windows: drive letter and backslashes; POSIX: from /).
		uint32_t listed = 0, full = 0;
		for (size_t pos = out.find("\n  wrote "); pos != std::string::npos; pos = out.find("\n  wrote ", pos + 1))
		{
			const size_t end = out.find(" (", pos + 9);
			const std::string path = out.substr(pos + 9, (end == std::string::npos) ? 0 : (end - (pos + 9)));
			listed++;
#if defined(_WIN32)
			full += ((path.size() > 3) && (path[1] == ':') && (path[2] == '\\') && (path.find('/') == std::string::npos)) ? 1 : 0;
#elif defined(__wasi__)
			full += path.size() ? 1 : 0;	// (no realpath(): the spelling)
#else
			full += ((path.size() > 1) && (path[0] == '/')) ? 1 : 0;
#endif
		}
		check((listed == 6) && (full == 6) && contains(out, "_unpacked_level_2_face_0_layer_0001.png (3x2, RGBA, 8-bit)"),
			"default unpack: %u wrote lines (%u full paths), stdout \"%s\"", listed, full, out.c_str());
	}
	{
		uint32_t bad_px = 0, missing = 0;
		for (uint32_t layer = 0; layer < 2; layer++)
			for (uint32_t level = 0; level < 3; level++)
			{
				unpacked_image img;
				ref.unpack(layer, 0, level, img, err_msg);
				uint32_t w = 0, h = 0, chans = 0, bits = 0;
				basisu::vector<uint16_t> s;
				if (!cli_read_png(out_name(rgba_base.c_str(), level, 0, layer, ".png"), w, h, chans, bits, s) || (w != img.m_width) || (h != img.m_height) ||
					(bits != 8) || (chans != 4))
				{
					missing++;
					continue;
				}
				for (uint32_t i = 0; i < w * h * 4; i++)
					if (s[i] != img.m_ldr(i / 4 % w, i / 4 / w)[i & 3])
						bad_px++;
			}
		check(!missing && !bad_px, "default unpack outputs: %u missing/wrong shape, %u values differ", missing, bad_px);
	}

	// Threads give the same bytes (every image of the RGBA array and of the cubemap).
	{
		basisu::vector<std::string> names;
		for (uint32_t layer = 0; layer < 2; layer++)
			for (uint32_t level = 0; level < 3; level++)
				names.push_back(out_name(rgba_base.c_str(), level, 0, layer, ".png"));
		for (uint32_t face = 0; face < 6; face++)
			for (uint32_t level = 0; level < 2; level++)
				names.push_back(out_name(cube_base.c_str(), level, face, 0, ".png"));
		st = env.run({ "-output_path", dir, rgba_fn, cube_fn }, out, err);
		basisu::vector<uint8_vec> before(names.size());
		for (uint32_t i = 0; i < names.size(); i++)
			read_file_to_vec(names[i].c_str(), before[i]);
		const int st2 = env.run({ "-output_path", dir, "-max_threads", "4", rgba_fn, cube_fn }, out, err, true);
		uint32_t same = 0;
		for (uint32_t i = 0; i < names.size(); i++)
		{
			uint8_vec after;
			read_file_to_vec(names[i].c_str(), after);
			same += (before[i].size() && (after == before[i])) ? 1 : 0;
		}
		check((st == EXIT_SUCCESS) && (st2 == EXIT_SUCCESS) && (same == names.size()), "-max_threads 4: status %d/%d, %u of %u files identical", st, st2, same,
			names.size_u32());
	}

	// Selection.
	{
		const std::string one = out_name(rgba_base.c_str(), 1, 0, 1, ".png");
		remove(one.c_str());
		remove(out_name(rgba_base.c_str(), 0, 0, 0, ".png").c_str());
		st = env.run({ "-output_path", dir, "-level", "1", "-layer", "1", rgba_fn }, out, err);
		check((st == EXIT_SUCCESS) && file_exists(one) && !file_exists(out_name(rgba_base.c_str(), 0, 0, 0, ".png")) && contains(out, "1 of 6 images selected"),
			"-level 1 -layer 1: status %d, stdout \"%s\"", st, out.c_str());
		st = env.run({ "-output_path", dir, "-face", "3", rgba_fn }, out, err);
		check((st == EXIT_FAILURE) && contains(err, "-face 3: the file has 1 face") && contains(err, "1 of 1 inputs failed"), "-face 3 on a 2D file: \"%s\"", err.c_str());
		st = env.run({ "-output_path", dir, "-level", "3", rgba_fn }, out, err);
		check((st == EXIT_FAILURE) && contains(err, "-level 3: the file has 3 mip levels"), "-level 3: \"%s\"", err.c_str());
		remove(out_name(cube_base.c_str(), 0, 1, 0, ".png").c_str());
		st = env.run({ "-output_path", dir, "-face", "2", cube_fn }, out, err);
		check((st == EXIT_SUCCESS) && file_exists(out_name(cube_base.c_str(), 0, 2, 0, ".png")) && file_exists(out_name(cube_base.c_str(), 1, 2, 0, ".png")) &&
			!file_exists(out_name(cube_base.c_str(), 0, 1, 0, ".png")) && contains(out, "cubemap") && contains(out, "2 of 12 images selected"),
			"cubemap -face 2: status %d, stdout \"%s\"", st, out.c_str());
	}

	// Alpha policy and -split_alpha.
	{
		uint32_t w = 0, h = 0, chans = 0, bits = 0, chans2 = 0;
		basisu::vector<uint16_t> s, s2;
		st = env.run({ "-output_path", dir, "-no_alpha", "-level", "0", "-layer", "0", rgba_fn }, out, err);
		check((st == EXIT_SUCCESS) && cli_read_png(out_name(rgba_base.c_str(), 0, 0, 0, ".png"), w, h, chans, bits, s) && (chans == 3), "-no_alpha: %u channels", chans);
		st = env.run({ "-output_path", dir, "-force_alpha", eac_fn }, out, err);
		check((st == EXIT_SUCCESS) && cli_read_png(out_name(eac_base.c_str(), 0, 0, 0, ".png"), w, h, chans, bits, s) && (chans == 4) && (bits == 16),
			"-force_alpha on EAC R11: %u channels, %u bits", chans, bits);
		st = env.run({ "-output_path", dir, "-split_alpha", "-level", "0", "-layer", "0", rgba_fn }, out, err);
		check((st == EXIT_SUCCESS) && cli_read_png(out_name(rgba_base.c_str(), 0, 0, 0, "_rgb.png"), w, h, chans, bits, s) &&
			cli_read_png(out_name(rgba_base.c_str(), 0, 0, 0, "_a.png"), w, h, chans2, bits, s2) && (chans == 3) && (chans2 == 1) && contains(out, "-> 2 PNG files") &&
			contains(out, "_rgb.png (13x9, RGB, 8-bit)") && contains(out, "_a.png (13x9, alpha, 8-bit)"),
			"-split_alpha: %u + %u channels, stdout \"%s\"", chans, chans2, out.c_str());
		unpacked_image img;
		ref.unpack(0, 0, 0, img, err_msg);
		bool same = (s2.size() == (size_t)img.m_width * img.m_height);
		for (uint32_t i = 0; same && (i < s2.size()); i++)
			same = (s2[i] == img.m_ldr(i % img.m_width, i / img.m_width)[3]);
		check(same, "-split_alpha: the _a values aren't the alpha");
	}

	// PNG sRGB chunk (-tag_colorspace, -out_srgb/-out_linear): sRGB data only, never gAMA.
	{
		uint32_t w = 0, h = 0, chans = 0, bits = 0;
		basisu::vector<uint16_t> s;
		basisu::vector<std::string> chunks;
		const std::string f00 = out_name(rgba_base.c_str(), 0, 0, 0, ".png"), eac00 = out_name(eac_base.c_str(), 0, 0, 0, ".png");
		st = env.run({ "-output_path", dir, "-level", "0", "-layer", "0", rgba_fn }, out, err);
		check((st == EXIT_SUCCESS) && cli_read_png(f00, w, h, chans, bits, s, &chunks) && !has_chunk(chunks, "sRGB") && !has_chunk(chunks, "gAMA"), "untagged PNG has a color chunk");
		st = env.run({ "-output_path", dir, "-level", "0", "-layer", "0", "-tag_colorspace", rgba_fn }, out, err);
		check((st == EXIT_SUCCESS) && cli_read_png(f00, w, h, chans, bits, s, &chunks) && (chunks.size() >= 3) && (chunks[1] == "sRGB") && !has_chunk(chunks, "gAMA") &&
			contains(out, "sRGB chunk"), "-tag_colorspace on sRGB data: chunks %s, stdout \"%s\"", chunks.size() > 1 ? chunks[1].c_str() : "?", out.c_str());
		st = env.run({ "-output_path", dir, "-tag_colorspace", eac_fn }, out, err);
		check((st == EXIT_SUCCESS) && cli_read_png(eac00, w, h, chans, bits, s, &chunks) && !has_chunk(chunks, "sRGB") && !has_chunk(chunks, "gAMA"), "-tag_colorspace on linear data");
		st = env.run({ "-output_path", dir, "-out_srgb", eac_fn }, out, err);
		check((st == EXIT_SUCCESS) && cli_read_png(eac00, w, h, chans, bits, s, &chunks) && has_chunk(chunks, "sRGB"), "-out_srgb on linear data: no sRGB chunk");
		st = env.run({ "-output_path", dir, "-level", "0", "-layer", "0", "-out_linear", rgba_fn }, out, err);
		check((st == EXIT_SUCCESS) && cli_read_png(f00, w, h, chans, bits, s, &chunks) && !has_chunk(chunks, "sRGB"), "-out_linear on sRGB data: sRGB chunk");
	}

	// 16-bit sources: PNG16 by default, -png8 = basisu's 8-bit rounding, QOI the same 8-bit values (with a note).
	{
		uint32_t w = 0, h = 0, chans = 0, bits = 0, w8 = 0, h8 = 0, chans8 = 0, bits8 = 0;
		basisu::vector<uint16_t> s16, s8;
		const std::string eac00 = out_name(eac_base.c_str(), 0, 0, 0, ".png"), eac_q = out_name(eac_base.c_str(), 0, 0, 0, ".qoi");
		st = env.run({ "-output_path", dir, eac_fn }, out, err);
		const bool ok16 = (st == EXIT_SUCCESS) && cli_read_png(eac00, w, h, chans, bits, s16) && (bits == 16) && contains(out, "-> 1 PNG16 file");
		st = env.run({ "-output_path", dir, "-png8", eac_fn }, out, err);
		const bool ok8 = (st == EXIT_SUCCESS) && cli_read_png(eac00, w8, h8, chans8, bits8, s8) && (bits8 == 8) && (chans8 == chans);
		check(ok16 && ok8, "EAC R11: PNG16 %u, -png8 %u (%u bits, %u channels)", ok16, ok8, bits8, chans8);
		uint32_t bad8 = 0;
		for (uint32_t i = 0; ok16 && ok8 && (i < s16.size()); i++)
		{
			const uint32_t v11 = (s16[i] * 2047u * 2 + 65535) / (65535 * 2);
			if (s8[i] != (v11 * 255 + 1023) / 2047)
				bad8++;
		}
		check(!bad8, "-png8 of EAC R11: %u values aren't basisu's (v * 255 + 1023) / 2047", bad8);
		st = env.run({ "-output_path", dir, "-qoi", eac_fn }, out, err);
		image q;
		const bool okq = (st == EXIT_SUCCESS) && load_qoi(eac_q.c_str(), q) && (q.get_width() == w8) && contains(out, "16-bit data reduced to 8 bits");
		uint32_t badq = 0;
		for (uint32_t i = 0; okq && (i < w8 * h8); i++)
			if (q(i % w8, i / w8).r != s8[i * chans8])
				badq++;
		check(okq && !badq, "-qoi of EAC R11: ok %u, %u values differ from -png8, stdout \"%s\"", okq, badq, out.c_str());
	}

	// QOI: channels and the colorspace byte (header byte 13): 0 untagged, else from the label / -out_*; pixels round trip through load_qoi().
	{
		struct qcase { std::vector<std::string> m_args; const char* m_pBase; uint32_t m_chans; uint32_t m_cs; };
		const qcase s_q[] =
		{
			{ { "-qoi", "-level", "0", "-layer", "0", rgba_fn }, rgba_base.c_str(), 4, 0 },
			{ { "-qoi", "-no_alpha", "-level", "0", "-layer", "0", rgba_fn }, rgba_base.c_str(), 3, 0 },
			{ { "-qoi", "-tag_colorspace", "-level", "0", "-layer", "0", rgba_fn }, rgba_base.c_str(), 4, 0 },
			{ { "-qoi", "-out_linear", "-level", "0", "-layer", "0", rgba_fn }, rgba_base.c_str(), 4, 1 },
			{ { "-qoi", "-tag_colorspace", eac_fn }, eac_base.c_str(), 3, 1 },
			{ { "-qoi", eac_fn }, eac_base.c_str(), 3, 0 },
			{ { "-qoi", "-out_srgb", eac_fn }, eac_base.c_str(), 3, 0 },
			{ { "-signed_out", "qoi", "-tag_colorspace", snorm_fn }, snorm_base.c_str(), 4, 0 },
		};
		for (const qcase& c : s_q)
		{
			std::vector<std::string> args = c.m_args;
			args.insert(args.begin(), dir);
			args.insert(args.begin(), "-output_path");
			st = env.run(args, out, err);
			uint8_vec f;
			const std::string fn = out_name(c.m_pBase, 0, 0, 0, ".qoi");
			const bool ok = (st == EXIT_SUCCESS) && read_file_to_vec(fn.c_str(), f) && (f.size() > 14) && (memcmp(f.data(), "qoif", 4) == 0);
			check(ok && (f[12] == c.m_chans) && (f[13] == c.m_cs), "QOI %s: status %d, channels %u (want %u), colorspace %u (want %u)", args.back().c_str(), st,
				ok ? f[12] : 0, c.m_chans, ok ? f[13] : 0, c.m_cs);
		}
		// Tagging an sRGB file writes the same byte as no tagging (0): the summary says it was tagged.
		st = env.run({ "-output_path", dir, "-qoi", "-tag_colorspace", "-level", "0", "-layer", "0", rgba_fn }, out, err);
		check((st == EXIT_SUCCESS) && contains(out, "QOI colorspace sRGB"), "QOI -tag_colorspace on sRGB data: stdout \"%s\"", out.c_str());
		// Pixels: the QOI of the RGBA texture = the PNG.
		st = env.run({ "-output_path", dir, "-qoi", "-level", "0", "-layer", "1", rgba_fn }, out, err);
		image q;
		unpacked_image img;
		ref.unpack(1, 0, 0, img, err_msg);
		bool same = (st == EXIT_SUCCESS) && load_qoi(out_name(rgba_base.c_str(), 0, 0, 1, ".qoi").c_str(), q) && (q.get_width() == img.m_width);
		for (uint32_t y = 0; same && (y < img.m_height); y++)
			for (uint32_t x = 0; x < img.m_width; x++)
				same = same && (q(x, y) == img.m_ldr(x, y));
		check(same, "QOI pixels differ from the decode");
	}

	// ASTC HDR with real alpha (CEM 14, CEM 15, void-extent alpha 0.5; make_astc_hdr_alpha_files()), .astc and KTX2, both KTX2 routes: the default
	// and -force_alpha write the decoded alpha (RGBA EXR); -no_alpha writes RGB. No "flagged opaque" warning: ASTC can store alpha, and these files
	// have no reliable no-alpha flag. (Own generator: test_cli's later random sequences don't change.)
	{
		basisu::rand arng(0xA1FA15);
		uint8_vec astc_file, ktx2_file;
		std::string merr;
		const bool amade = make_astc_hdr_alpha_files(arng, astc_file, ktx2_file, nullptr, merr);
		check(amade, "making the ASTC HDR alpha files: %s", merr.c_str());
		const std::string a_fn = env.path("_hdra_astc.astc"), k_fn = env.path("_hdra_ktx2.ktx2");
		if (amade && write_vec_to_file(a_fn.c_str(), astc_file) && write_vec_to_file(k_fn.c_str(), ktx2_file))
		{
			struct hdra_case { const std::string* m_pFn; const char* m_pBase; bool m_no_transcoder; };
			const hdra_case cases[3] = { { &a_fn, "_hdra_astc", false }, { &k_fn, "_hdra_ktx2", false }, { &k_fn, "_hdra_ktx2", true } };
			for (const hdra_case& hc : cases)
			{
				for (const char* pOpt : { "", "-force_alpha", "-no_alpha" })
				{
					std::vector<std::string> args = { "-quiet", "-output_path", dir };
					if (*pOpt)
						args.push_back(pOpt);
					if (hc.m_no_transcoder)
						args.push_back("-no_transcoder");
					args.push_back(*hc.m_pFn);
					st = env.run(args, out, err);
					const bool no_alpha = (strcmp(pOpt, "-no_alpha") == 0);
					imagef e;
					int n = 0;
					const bool read = read_exr(out_name(hc.m_pBase, 0, 0, 0, ".exr").c_str(), e, n) && (e.get_width() == 8) && (e.get_height() == 8);
					const bool warned = contains(out, "decoded alpha isn't opaque");
					check((st == EXIT_SUCCESS) && read && (n == (no_alpha ? 3 : 4)) && !warned && (no_alpha || (e(0, 4)[3] == 0.5f)) && err.empty(),
						"ASTC HDR alpha %s%s %s: status %d, EXR read %d with %d channels, alpha(0,4) %f, warned %d, stdout \"%s\"", hc.m_pBase,
						hc.m_no_transcoder ? " -no_transcoder" : "", *pOpt ? pOpt : "(default)", st, read, n, read ? e(0, 4)[3] : 0.0f, warned, out.c_str());
				}
				// -info: ASTC can store alpha in either profile, so ASTC HDR says alpha: yes (as ASTC LDR does).
				std::vector<std::string> args = { "-info" };
				if (hc.m_no_transcoder)
					args.push_back("-no_transcoder");
				args.push_back(*hc.m_pFn);
				st = env.run(args, out, err);
				check((st == EXIT_SUCCESS) && contains(out, "HDR: yes, alpha: yes (format can store alpha),"), "ASTC HDR alpha %s%s -info: status %d, stdout \"%s\"", hc.m_pBase,
					hc.m_no_transcoder ? " -no_transcoder" : "", st, out.c_str());
			}
		}
		else
			check(false, "writing the ASTC HDR alpha files failed");
	}

	// A Basis-family file flagged opaque whose decoded alpha isn't: a UASTC LDR 4x4 KTX2 with alpha, its DFD channel changed from UASTC_RGBA (3) to
	// UASTC_RGB (0) (the KTX2 has-alpha flag, a reliable indicator). The default and -force_alpha write the decoded alpha (RGBA PNG, the same pixels
	// as the unflagged file) with the "flagged opaque" warning (shown under -quiet, exit code 0); -no_alpha writes RGB without it; the unflagged
	// original writes RGBA without it.
	{
		basisu::rand frng(0xF1A6);
		job_pool jp(1);
		basisu::vector<image> ldr;
		basisu::vector<imagef> no_hdr;
		ldr.push_back(make_test_image(frng, 16, 12, 7, true));
		uint8_vec orig;
		std::string merr;
		bool fmade = make_basis_file(basist::basis_tex_format::cUASTC_LDR_4x4, basist::cBASISTexType2D, ldr, no_hdr, false, nullptr, &orig, jp, merr, -1, -1, false);
		uint8_vec flagged = orig;
		const uint32_t dfd = fmade ? rd_le32(&flagged[48]) : 0;
		fmade = fmade && ((uint64_t)dfd + 32 <= flagged.size()) && ((flagged[dfd + 31] & 0x0F) == 3);
		check(fmade, "making the flagged-opaque UASTC LDR KTX2: %s", merr.c_str());
		if (fmade)
			flagged[dfd + 31] = (uint8_t)(flagged[dfd + 31] & 0xF0);
		const std::string o_fn = env.path("_fa_orig.ktx2"), f_fn = env.path("_fa_flag.ktx2");
		if (fmade && write_vec_to_file(o_fn.c_str(), orig) && write_vec_to_file(f_fn.c_str(), flagged))
		{
			uint32_t w = 0, h = 0, chans = 0, bits = 0;
			basisu::vector<uint16_t> ref_s;
			st = env.run({ "-quiet", "-output_path", dir, o_fn }, out, err);
			const bool ref_ok = (st == EXIT_SUCCESS) && !contains(out, "decoded alpha isn't opaque") && cli_read_png(out_name("_fa_orig", 0, 0, 0, ".png"), w, h, chans, bits, ref_s) &&
				(chans == 4);
			check(ref_ok, "UASTC LDR with alpha (unflagged): status %d, %u channels, stdout \"%s\"", st, chans, out.c_str());
			for (const char* pOpt : { "", "-force_alpha", "-no_alpha" })
			{
				std::vector<std::string> args = { "-quiet", "-output_path", dir };
				if (*pOpt)
					args.push_back(pOpt);
				args.push_back(f_fn);
				st = env.run(args, out, err);
				const bool no_alpha = (strcmp(pOpt, "-no_alpha") == 0);
				basisu::vector<uint16_t> s2;
				const bool read = cli_read_png(out_name("_fa_flag", 0, 0, 0, ".png"), w, h, chans, bits, s2);
				const bool warned = contains(out, "is flagged opaque (no alpha), but the decoded alpha isn't opaque at ") && contains(out, "use -no_alpha to drop it");
				check((st == EXIT_SUCCESS) && read && (chans == (no_alpha ? 3u : 4u)) && (warned == !no_alpha) && (no_alpha || (s2 == ref_s)) && err.empty(),
					"UASTC LDR flagged opaque %s: status %d, %u channels, same as unflagged %d, warned %d, stdout \"%s\"", *pOpt ? pOpt : "(default)", st, chans,
					(int)(s2 == ref_s), warned, out.c_str());
			}
		}
		else
			check(false, "writing the flagged-opaque UASTC LDR files failed");
	}

	// A .basis file flagged opaque (its header has-alpha-slices flag and slice alpha flags cleared) whose decoded alpha isn't, with mips: a UASTC
	// LDR 4x4 2D array, layer 0 with alpha and layer 1 opaque, 5 levels each. The warning counts the images with non-opaque alpha out of the
	// images written ("in 5 of 10 images"), exit code 0; -info says alpha: no. -split_alpha is decided per file: every image gets its _a output
	// (layer 1's all 255), in one batch and in several (-dev_max_decoded_bytes). (Own generator: test_cli's later random sequences don't change.)
	{
		basisu::rand brng(0xBA515);
		job_pool jp(1);
		basisu::vector<image> ldr;
		basisu::vector<imagef> no_hdr;
		ldr.push_back(make_test_image(brng, 16, 12, 7, true));
		ldr.push_back(make_test_image(brng, 16, 12, 9, false));
		uint8_vec orig;
		std::string merr;
		bool bmade = make_basis_file(basist::basis_tex_format::cUASTC_LDR_4x4, basist::cBASISTexType2DArray, ldr, no_hdr, true, &orig, nullptr, jp, merr);
		uint8_vec flagged = orig;
		uint32_t num_slices = 0;
		bmade = bmade && get_basis_slices(flagged, num_slices) && (num_slices == 10);
		const int cleared = bmade ? set_basis_alpha_flags(flagged, false) : 0;
		bmade = bmade && (cleared > 0);
		check(bmade, "making the flagged-opaque UASTC LDR .basis: %s (%d alpha flags cleared)", merr.c_str(), cleared);
		const char* const pBases[4] = { "_fb_orig", "_fb_flag", "_fb_split1", "_fb_split2" };
		bool written = bmade;
		for (uint32_t i = 0; written && (i < 4); i++)
			written = write_vec_to_file(env.path((std::string(pBases[i]) + ".basis").c_str()).c_str(), i ? flagged : orig);
		if (written)
		{
			const std::string o_fn = env.path("_fb_orig.basis"), f_fn = env.path("_fb_flag.basis");
			st = env.run({ "-info", o_fn }, out, err);
			const bool info_orig = (st == EXIT_SUCCESS) && contains(out, "alpha: yes (file's alpha flag),");
			st = env.run({ "-info", f_fn }, out, err);
			check(info_orig && (st == EXIT_SUCCESS) && contains(out, "alpha: no (file's alpha flag),"), "flagged-opaque .basis -info: status %d, stdout \"%s\"", st, out.c_str());

			// The unflagged original: RGBA layer 0 without the warning.
			uint32_t w = 0, h = 0, chans = 0, bits = 0;
			basisu::vector<uint16_t> ref_s, s2;
			st = env.run({ "-quiet", "-output_path", dir, o_fn }, out, err);
			const bool ref_ok = (st == EXIT_SUCCESS) && !contains(out, "decoded alpha isn't opaque") && cli_read_png(out_name("_fb_orig", 0, 0, 0, ".png"), w, h, chans, bits, ref_s) &&
				(chans == 4);
			check(ref_ok, "UASTC LDR .basis with alpha (unflagged): status %d, %u channels, stdout \"%s\"", st, chans, out.c_str());

			// Flagged: the decoded alpha is written (layer 0 RGBA, the same pixels; layer 1 RGB), with the warning counting 5 of 10 images.
			st = env.run({ "-quiet", "-output_path", dir, f_fn }, out, err);
			const bool l0 = cli_read_png(out_name("_fb_flag", 0, 0, 0, ".png"), w, h, chans, bits, s2) && (chans == 4) && (s2 == ref_s);
			const bool l1 = cli_read_png(out_name("_fb_flag", 0, 0, 1, ".png"), w, h, chans, bits, s2) && (chans == 3);
			check((st == EXIT_SUCCESS) && l0 && l1 && err.empty() && contains(out, "is flagged opaque (no alpha), but the decoded alpha isn't opaque at ") &&
				contains(out, " pixels (in 5 of 10 images); writing it (use -no_alpha to drop it)"),
				"flagged-opaque .basis: status %d, layer 0 RGBA and same %d, layer 1 RGB %d, stdout \"%s\", stderr \"%s\"", st, l0, l1, out.c_str(), err.c_str());
			st = env.run({ "-quiet", "-no_alpha", "-output_path", dir, f_fn }, out, err);
			check((st == EXIT_SUCCESS) && !contains(out, "decoded alpha isn't opaque") && cli_read_png(out_name("_fb_flag", 0, 0, 0, ".png"), w, h, chans, bits, s2) &&
				(chans == 3), "flagged-opaque .basis -no_alpha: status %d, %u channels, stdout \"%s\"", st, chans, out.c_str());

			// -split_alpha: every image of the file gets _rgb and _a (layer 1's _a all 255), in one batch and in several.
			for (uint32_t pass = 0; pass < 2; pass++)
			{
				const char* pBase = pBases[2 + pass];
				std::vector<std::string> args = { "-debug", "-split_alpha", "-output_path", dir };
				if (pass)
				{
					args.push_back("-dev_max_decoded_bytes");
					args.push_back("6000");
				}
				args.push_back(env.path((std::string(pBase) + ".basis").c_str()));
				st = env.run(args, out, err);
				uint32_t both = 0, l1_opaque = 0;
				for (uint32_t layer = 0; layer < 2; layer++)
				{
					for (uint32_t level = 0; level < 5; level++)
					{
						uint32_t c1 = 0, c2 = 0;
						basisu::vector<uint16_t> rgb_s, a_s;
						if (cli_read_png(out_name(pBase, level, 0, layer, "_rgb.png"), w, h, c1, bits, rgb_s) && cli_read_png(out_name(pBase, level, 0, layer, "_a.png"), w, h, c2, bits, a_s) &&
							(c1 == 3) && (c2 == 1))
						{
							both++;
							bool all255 = true;
							for (uint32_t i = 0; i < a_s.size(); i++)
								all255 = all255 && (a_s[i] == 255);
							l1_opaque += (layer == 1) && all255;
						}
					}
				}
				const bool batches = contains(out, " batches (memory budget");
				check((st == EXIT_SUCCESS) && (both == 10) && (l1_opaque == 5) && (batches == (pass == 1)) && contains(out, "in 5 of 10 images"),
					"flagged-opaque .basis -split_alpha%s: status %d, %u of 10 images with _rgb and _a, %u of layer 1's _a all 255, batches %d, stdout \"%s\"",
					pass ? " (batches)" : "", st, both, l1_opaque, batches, out.c_str());
			}
		}
		else
			check(false, "writing the flagged-opaque .basis files failed");
	}

	// The same with the layers swapped (layer 0 opaque, layer 1 with alpha): only LATE images have alpha, so the per-file -split_alpha decision
	// must see them before the first images are written; in one batch, in several, and with a -layer 0 selection (the batched path, decoded
	// once in one batch: layer 0's images alone have no alpha, so no _a).
	{
		basisu::rand brng(0xBA516);
		job_pool jp(1);
		basisu::vector<image> ldr;
		basisu::vector<imagef> no_hdr;
		ldr.push_back(make_test_image(brng, 16, 12, 9, false));
		ldr.push_back(make_test_image(brng, 16, 12, 7, true));
		uint8_vec f;
		std::string merr;
		uint32_t num_slices = 0;
		bool smade = make_basis_file(basist::basis_tex_format::cUASTC_LDR_4x4, basist::cBASISTexType2DArray, ldr, no_hdr, true, &f, nullptr, jp, merr) &&
			get_basis_slices(f, num_slices) && (num_slices == 10) && (set_basis_alpha_flags(f, false) > 0);
		check(smade, "making the flagged-opaque .basis with alpha in layer 1: %s", merr.c_str());
		const char* const pBases[3] = { "_fbs_one", "_fbs_batch", "_fbs_layer0" };
		for (uint32_t i = 0; smade && (i < 3); i++)
			smade = write_vec_to_file(env.path((std::string(pBases[i]) + ".basis").c_str()).c_str(), f);
		for (uint32_t pass = 0; smade && (pass < 3); pass++)
		{
			const char* pBase = pBases[pass];
			std::vector<std::string> args = { "-debug", "-split_alpha", "-output_path", dir };
			if (pass == 1)
			{
				args.push_back("-dev_max_decoded_bytes");
				args.push_back("6000");
			}
			else if (pass == 2)
			{
				// (Threads, so a batch can hold the 5 images: max_batch_images is twice the thread count.)
				args.push_back("-layer");
				args.push_back("0");
				args.push_back("-max_threads");
				args.push_back("4");
			}
			args.push_back(env.path((std::string(pBase) + ".basis").c_str()));
			st = env.run(args, out, err, pass == 2);
			uint32_t rgb = 0, a = 0, l0_opaque = 0;
			uint32_t w = 0, h = 0, bits = 0;
			for (uint32_t layer = 0; layer < 2; layer++)
			{
				for (uint32_t level = 0; level < 5; level++)
				{
					uint32_t c1 = 0, c2 = 0;
					basisu::vector<uint16_t> rgb_s, a_s;
					rgb += cli_read_png(out_name(pBase, level, 0, layer, "_rgb.png"), w, h, c1, bits, rgb_s) && (c1 == 3);
					if (cli_read_png(out_name(pBase, level, 0, layer, "_a.png"), w, h, c2, bits, a_s) && (c2 == 1))
					{
						a++;
						bool all255 = true;
						for (uint32_t k = 0; k < a_s.size(); k++)
							all255 = all255 && (a_s[k] == 255);
						l0_opaque += (layer == 0) && all255;
					}
				}
			}
			const bool batches = contains(out, " batches (memory budget");
			const bool good = (pass == 2) ? ((rgb == 5) && !a && contains(out, "Decoded 5 images in 1 batch (memory budget") && !contains(out, "decoded alpha isn't opaque")) :
				((rgb == 10) && (a == 10) && (l0_opaque == 5) && (batches == (pass == 1)) && contains(out, "in 5 of 10 images"));
			check((st == EXIT_SUCCESS) && good, "flagged-opaque .basis, alpha in layer 1, -split_alpha%s: status %d, %u _rgb, %u _a, %u of layer 0's _a all 255, "
				"batches %d, stdout \"%s\"", (pass == 1) ? " (batches)" : ((pass == 2) ? " -layer 0" : ""), st, rgb, a, l0_opaque, batches, out.c_str());
		}
	}

	// No partial output on error: a .basis with two images of different sizes (8x8, then 64x64) and a memory budget that fits the first but not
	// the second: the batched path's first pass fails on image 1 before anything is written (no image 0 output either), exit code 1.
	{
		basisu::rand frng(0xFA11);
		job_pool jp(1);
		basisu::vector<image> ldr;
		basisu::vector<imagef> no_hdr;
		ldr.push_back(make_test_image(frng, 8, 8, 3, false));
		ldr.push_back(make_test_image(frng, 64, 64, 5, false));
		uint8_vec f;
		std::string merr;
		bool lmade = make_basis_file(basist::basis_tex_format::cUASTC_LDR_4x4, basist::cBASISTexType2D, ldr, no_hdr, false, &f, nullptr, jp, merr);
		texture_unpacker mu;
		lmade = lmade && mu.init(f.data(), f.size(), unpack_params(), merr) && (mu.get_num_images() == 2);
		check(lmade, "making the 8x8 + 64x64 .basis: %s", merr.c_str());
		const std::string fn = env.path("_late_fail.basis");
		if (lmade && write_vec_to_file(fn.c_str(), f))
		{
			const std::string b = string_format("%llu", (unsigned long long)(mu.get_memory_used() + 4096));
			st = env.run({ "-output_path", dir, "-dev_max_decoded_bytes", b, fn }, out, err);
			const bool none = !file_exists(out_name("_late_fail", 0, 0, 0, ".png")) && !file_exists(out_name("_late_fail", 0, 0, 1, ".png"));
			check((st == EXIT_FAILURE) && none && contains(err, "decoding the 64x64 image needs") && contains(err, "1 of 1 inputs failed") &&
				!contains(err, "before it written"), "later image fails to decode (batched): status %d, no outputs %d, stderr \"%s\"", st, none, err.c_str());
			// The control: with the default budget both are written.
			st = env.run({ "-quiet", "-output_path", dir, fn }, out, err);
			check((st == EXIT_SUCCESS) && file_exists(out_name("_late_fail", 0, 0, 0, ".png")) && file_exists(out_name("_late_fail", 0, 0, 1, ".png")),
				"8x8 + 64x64 .basis, default budget: status %d, stderr \"%s\"", st, err.c_str());
		}
	}

	// No partial output on error, -dump_kvd included: an ETC1S KTX2 with mips (32x32, 6 levels; it has key/values) whose level 2 data is
	// overwritten, so images 0 and 1 decode and image 2 fails. With -dump_kvd, one-shot and batched (-dev_max_decoded_bytes): exit 1 and no file
	// at all (no _key0.txt, no PNG). The uncorrupted file (the control) writes the key/value files and every level.
	{
		basisu::rand crng(0xC0BB);
		job_pool jp(1);
		basisu::vector<image> ldr;
		basisu::vector<imagef> no_hdr;
		ldr.push_back(make_test_image(crng, 32, 32, 11, false));
		uint8_vec good;
		std::string merr;
		bool cmade = make_basis_file(basist::basis_tex_format::cETC1S, basist::cBASISTexType2D, ldr, no_hdr, true, nullptr, &good, jp, merr);
		texture_unpacker mu;
		cmade = cmade && mu.init(good.data(), good.size(), unpack_params(), merr) && (mu.get_num_images() == 6) && mu.get_num_key_values();
		uint8_vec corrupt = good;
		if (cmade && (corrupt.size() >= 80 + 3 * 24))
		{
			// The level index: level 2's byteOffset and byteLength.
			const uint64_t ofs = rd_le32(&corrupt[80 + 2 * 24]) | ((uint64_t)rd_le32(&corrupt[80 + 2 * 24 + 4]) << 32), len = rd_le32(&corrupt[80 + 2 * 24 + 8]);
			cmade = len && (ofs + len <= corrupt.size());
			// Whether a given overwrite still parses as a valid ETC1S slice depends on the file's Huffman tables and codebooks (an all-ones bit
			// string decodes to whichever endpoint-pred/selector symbols have the all-ones canonical code), and those come from the encoder, whose
			// output differs on x87 (gcc -m32) builds. So pick the fill: the highest byte value, from 0xFF down (so the x64/SSE file is unchanged),
			// with which the in-memory unpacker decodes levels 0 and 1 and rejects level 2.
			bool found = false;
			for (uint32_t fill = 0xFF + 1; cmade && !found && (fill-- > 0); )
			{
				for (uint64_t k = 0; k < len; k++)
					corrupt[(size_t)(ofs + k)] = (uint8_t)fill;
				texture_unpacker cu;
				unpacked_image cimg;
				std::string cerr;
				found = cu.init(corrupt.data(), corrupt.size(), unpack_params(), cerr) && cu.unpack(0, 0, 0, cimg, cerr) && cu.unpack(0, 0, 1, cimg, cerr) &&
					!cu.unpack(0, 0, 2, cimg, cerr);
			}
			if (cmade && !found)
				merr = "no fill byte makes level 2 fail to decode";
			cmade = cmade && found;
		}
		else
			cmade = false;
		check(cmade, "making the corrupt ETC1S KTX2: %s", merr.c_str());
		const char* const pBases[3] = { "_ckvd_good", "_ckvd_one", "_ckvd_batch" };
		for (uint32_t i = 0; cmade && (i < 3); i++)
			cmade = write_vec_to_file(env.path((std::string(pBases[i]) + ".ktx2").c_str()).c_str(), i ? corrupt : good);
		if (cmade)
		{
			const std::string b = string_format("%llu", (unsigned long long)(mu.get_memory_used() + 20000));
			for (uint32_t v = 0; v < 3; v++)
			{
				std::vector<std::string> args = { "-dump_kvd", "-output_path", dir };
				if (v == 2)
				{
					args.push_back("-dev_max_decoded_bytes");
					args.push_back(b);
					args.push_back("-debug");
				}
				args.push_back(env.path((std::string(pBases[v]) + ".ktx2").c_str()));
				st = env.run(args, out, err);
				uint32_t files = file_exists(env.path((std::string(pBases[v]) + "_key0.txt").c_str())) ? 1 : 0;
				for (uint32_t level = 0; level < 6; level++)
					files += file_exists(out_name(pBases[v], level, 0, 0, ".png")) ? 1 : 0;
				if (!v)
					check((st == EXIT_SUCCESS) && (files == 7), "ETC1S KTX2 -dump_kvd (uncorrupted): status %d, %u files, stderr \"%s\"", st, files, err.c_str());
				else
					check((st == EXIT_FAILURE) && !files && contains(err, "1 of 1 inputs failed") && ((v == 1) || contains(out, ("  Decoded image memory budget: " + b + " bytes").c_str())),
						"ETC1S KTX2, level 2 corrupt, -dump_kvd%s: status %d, %u files written, stdout \"%s\", stderr \"%s\"", (v == 2) ? " (batched)" : "",
						st, files, out.c_str(), err.c_str());
			}
		}
	}

	// The flagged-opaque warning follows the Basis alpha flag as stored, not -info's alpha (no for the Basis HDR formats by design): a UASTC HDR
	// 4x4 .basis whose blocks carry alpha (make_astc_hdr_alpha_files(): CEM 14/15, void-extent alpha 0.5). Flag set: alpha written, no warning;
	// flag clear: alpha written with the warning. -info says alpha: no either way.
	{
		basisu::rand hrng(0xA1FA15);
		uint8_vec astc_file, ktx2_unused, blocks;
		std::string merr;
		bool hmade = make_astc_hdr_alpha_files(hrng, astc_file, ktx2_unused, &blocks, merr) && (blocks.size() == 64);
		job_pool jp(1);
		basisu::vector<image> none;
		basisu::vector<imagef> hdr_imgs;
		hdr_imgs.push_back(make_test_image_hdr(hrng, 8, 8, 4.0f));
		uint8_vec f;
		hmade = hmade && make_basis_file(basist::basis_tex_format::cUASTC_HDR_4x4, basist::cBASISTexType2D, none, hdr_imgs, false, &f, nullptr, jp, merr);
		uint32_t num_slices = 0;
		basist::basis_slice_desc* pSlices = hmade ? get_basis_slices(f, num_slices) : nullptr;
		hmade = hmade && pSlices && (num_slices == 1) && ((uint32_t)pSlices[0].m_file_size == 64) && ((uint64_t)(uint32_t)pSlices[0].m_file_ofs + 64 <= f.size());
		if (hmade)
		{
			memcpy(&f[(uint32_t)pSlices[0].m_file_ofs], blocks.data(), 64);
			pSlices[0].m_slice_data_crc16 = basist::crc16(blocks.data(), 64, 0);
		}
		uint8_vec f_set = f, f_clear = f;
		hmade = hmade && (set_basis_alpha_flags(f_set, true) > 0) && (set_basis_alpha_flags(f_clear, false) >= 0);
		check(hmade, "making the UASTC HDR 4x4 .basis with alpha blocks: %s", merr.c_str());
		const std::string set_fn = env.path("_hdrflag_set.basis"), clear_fn = env.path("_hdrflag_clear.basis");
		if (hmade && write_vec_to_file(set_fn.c_str(), f_set) && write_vec_to_file(clear_fn.c_str(), f_clear))
		{
			for (uint32_t v = 0; v < 2; v++)
			{
				const char* pBase = v ? "_hdrflag_clear" : "_hdrflag_set";
				const std::string& fn = v ? clear_fn : set_fn;
				st = env.run({ "-info", fn }, out, err);
				const bool info_no = (st == EXIT_SUCCESS) && contains(out, "HDR: yes, alpha: no (HDR has no alpha),");
				st = env.run({ "-quiet", "-output_path", dir, fn }, out, err);
				imagef e;
				int n = 0;
				const bool read = read_exr(out_name(pBase, 0, 0, 0, ".exr").c_str(), e, n) && (e.get_width() == 8) && (e.get_height() == 8);
				const bool warned = contains(out, "is flagged opaque (no alpha)");
				check(info_no && (st == EXIT_SUCCESS) && read && (n == 4) && (e(0, 4)[3] == 0.5f) && (warned == (v == 1)) && err.empty(),
					"UASTC HDR 4x4 .basis with alpha blocks, alpha flag %s: -info alpha no %d, status %d, EXR %d with %d channels, alpha(0,4) %f, warned %d, "
					"stdout \"%s\"", v ? "clear" : "set", info_no, st, read, n, read ? e(0, 4)[3] : 0.0f, warned, out.c_str());
			}
		}
		else
			check(false, "writing the UASTC HDR 4x4 .basis files failed");
	}

	// HDR (half): EXR by default (half), -exr_float, -png/-qoi clamp with a warning; -exr on LDR is v/255.
	{
		const std::string exr = out_name(half_base.c_str(), 0, 0, 0, ".exr");
		st = env.run({ "-output_path", dir, half_fn }, out, err);
		imagef e;
		int n = 0;
		check((st == EXIT_SUCCESS) && contains(out, "-> 1 EXR file") && read_exr(exr.c_str(), e, n) && (e.get_width() == 8), "HDR default EXR: stdout \"%s\"", out.c_str());
		st = env.run({ "-output_path", dir, "-exr_float", half_fn }, out, err);
		check((st == EXIT_SUCCESS) && contains(out, "-> 1 EXR float file"), "-exr_float: stdout \"%s\"", out.c_str());
		st = env.run({ "-output_path", dir, "-png", half_fn }, out, err);
		check((st == EXIT_SUCCESS) && contains(out, "were clamped") && contains(out, "clamped to [0,1]") && file_exists(out_name(half_base.c_str(), 0, 0, 0, ".png")),
			"-png on HDR: stdout \"%s\"", out.c_str());
		st = env.run({ "-output_path", dir, "-qoi", half_fn }, out, err);
		check((st == EXIT_SUCCESS) && contains(out, "were clamped") && file_exists(out_name(half_base.c_str(), 0, 0, 0, ".qoi")), "-qoi on HDR: stdout \"%s\"", out.c_str());
		st = env.run({ "-output_path", dir, "-exr", "-level", "0", "-layer", "0", rgba_fn }, out, err);
		imagef l;
		unpacked_image img;
		ref.unpack(0, 0, 0, img, err_msg);
		bool same = (st == EXIT_SUCCESS) && read_exr(out_name(rgba_base.c_str(), 0, 0, 0, ".exr").c_str(), l, n) && (l.get_width() == img.m_width);
		for (uint32_t y = 0; same && (y < img.m_height); y++)
			for (uint32_t x = 0; x < img.m_width; x++)
				same = same && (fabsf(l(x, y)[0] - img.m_ldr(x, y).r / 255.0f) < 0.001f);
		check(same, "-exr on LDR isn't v/255");
	}

	// SNORM: EXR by default (-png doesn't apply to it), -signed_out png8/png16 biased (x*0.5+0.5).
	{
		const std::string png = out_name(snorm_base.c_str(), 0, 0, 0, ".png");
		st = env.run({ "-output_path", dir, "-png", snorm_fn }, out, err);
		check((st == EXIT_SUCCESS) && contains(out, "signed") && contains(out, "-> 1 EXR file") && file_exists(out_name(snorm_base.c_str(), 0, 0, 0, ".exr")),
			"SNORM default with -png: stdout \"%s\"", out.c_str());
		uint32_t w = 0, h = 0, chans = 0, bits = 0;
		basisu::vector<uint16_t> s;
		basisu::vector<std::string> chunks;
		st = env.run({ "-output_path", dir, "-signed_out", "png8", "-tag_colorspace", snorm_fn }, out, err);
		const bool ok8 = (st == EXIT_SUCCESS) && cli_read_png(png, w, h, chans, bits, s, &chunks) && (bits == 8) && (chans == 4) && contains(out, "x*0.5+0.5") &&
			!has_chunk(chunks, "sRGB");
		// -128 and -127 -> -1.0 -> 0; 0 -> 0.5 -> 128 (half up); 127 -> 255.
		check(ok8 && (s[0] == 0) && (s[1] == 0) && (s[2] == 128) && (s[3] == 255), "-signed_out png8: ok %u, values %u %u %u %u, stdout \"%s\"", ok8, ok8 ? s[0] : 0,
			ok8 ? s[1] : 0, ok8 ? s[2] : 0, ok8 ? s[3] : 0, out.c_str());
		st = env.run({ "-output_path", dir, "-signed_out", "png16", snorm_fn }, out, err);
		const bool ok16 = (st == EXIT_SUCCESS) && cli_read_png(png, w, h, chans, bits, s) && (bits == 16) && contains(out, "PNG16");
		check(ok16 && (s[0] == 0) && (s[2] == 32768) && (s[3] == 65535), "-signed_out png16: ok %u", ok16);
	}

	// -out_swizzle (rrr1: gray), -y_flip, KTXorientation / KTXswizzle (notes; -apply_orientation, -apply_swizzle).
	{
		uint32_t w = 0, h = 0, chans = 0, bits = 0;
		basisu::vector<uint16_t> s, a, b;
		st = env.run({ "-output_path", dir, "-out_swizzle", "rrr1", bc4_fn }, out, err);
		check((st == EXIT_SUCCESS) && cli_read_png(out_name(bc4_base.c_str(), 0, 0, 0, ".png"), w, h, chans, bits, s) && (chans == 1), "-out_swizzle rrr1: %u channels", chans);

		const std::string o00 = out_name(orient_base.c_str(), 0, 0, 0, ".png");
		st = env.run({ "-output_path", dir, orient_fn }, out, err);
		check((st == EXIT_SUCCESS) && contains(out, "KTXorientation \"ru\" not applied") && contains(out, "KTXswizzle \"bgr1\" not applied") &&
			cli_read_png(o00, w, h, chans, bits, a), "orientation/swizzle notes: stdout \"%s\"", out.c_str());
		st = env.run({ "-output_path", dir, "-y_flip", orient_fn }, out, err);
		const bool ok_flip = (st == EXIT_SUCCESS) && cli_read_png(o00, w, h, chans, bits, b) && (a.size() == 16) && (b.size() == 16);
		bool flipped = ok_flip;
		for (uint32_t i = 0; flipped && (i < 16); i++)
			flipped = (b[i] == a[(i + 8) & 15]);
		check(flipped, "-y_flip doesn't flip the rows");
		basisu::vector<uint16_t> c;
		st = env.run({ "-output_path", dir, "-apply_orientation", orient_fn }, out, err);
		check((st == EXIT_SUCCESS) && cli_read_png(o00, w, h, chans, bits, c) && (c == b) && contains(out, "\"ru\" applied"), "-apply_orientation != -y_flip");
		st = env.run({ "-output_path", dir, "-apply_swizzle", orient_fn }, out, err);
		bool swz = (st == EXIT_SUCCESS) && cli_read_png(o00, w, h, chans, bits, c) && (chans == 3);
		for (uint32_t p = 0; swz && (p < 4); p++)
			swz = (c[p * 3 + 0] == a[p * 4 + 2]) && (c[p * 3 + 1] == a[p * 4 + 1]) && (c[p * 3 + 2] == a[p * 4 + 0]);
		check(swz, "-apply_swizzle bgr1: %u channels", chans);
		st = env.run({ "-output_path", dir, "-apply_swizzle", "-out_swizzle", "bbb1", orient_fn }, out, err);
		bool comp = (st == EXIT_SUCCESS) && cli_read_png(o00, w, h, chans, bits, c) && (chans == 1);
		for (uint32_t p = 0; comp && (p < 4); p++)
			comp = (c[p] == a[p * 4 + 0]);
		check(comp, "-out_swizzle on top of -apply_swizzle: %u channels", chans);
		st = env.run({ "-output_path", dir, "-apply_orientation", "-apply_swizzle", "-no_map_range", "-level", "0", "-layer", "0", rgba_fn }, out, err);
		check((st == EXIT_SUCCESS) && contains(out, "-apply_orientation doesn't apply") && contains(out, "-apply_swizzle doesn't apply") &&
			contains(out, "-no_map_range doesn't apply"), "options that don't apply: stdout \"%s\"", out.c_str());
	}

	// -info: no images written; the getters, the metadata list, -verbose's per-image lists, -debug's routing notes.
	{
		const std::string f00 = out_name(rgba_base.c_str(), 0, 0, 0, ".png");
		remove(f00.c_str());
		st = env.run({ "-info", "-output_path", dir, rgba_fn }, out, err);
		check((st == EXIT_SUCCESS) && contains(out, "Container: KTX2") && contains(out, "Format: R8G8B8A8") && contains(out, "Colorspace label: sRGB") &&
			contains(out, "Key/values (") && contains(out, "Metadata (") && contains(out, "(integer) = ") && !contains(out, "image layer") && !file_exists(f00),
			"-info: stdout \"%s\"", out.c_str());
		st = env.run({ "-info", "-verbose", "-layer", "1", rgba_fn }, out, err);
		check((st == EXIT_SUCCESS) && contains(out, "image layer 1 face 0 level 2: 3x2") && !contains(out, "image layer 0"), "-info -verbose: stdout \"%s\"", out.c_str());
		st = env.run({ "-info", "-debug", rgba_dds_fn, snorm_fn, orient_fn, cube_fn }, out, err);
		check((st == EXIT_SUCCESS) && contains(out, "Note: route:") && contains(out, "Structure (") && contains(out, "DXGI_FORMAT") && contains(out, "(cubemap: +X -X +Y -Y +Z -Z)") &&
			contains(out, "Orientation: ru"), "-info -debug: stdout \"%s\"", out.c_str());
		st = env.run({ "-info", "-quiet", rgba_fn }, out, err);
		check((st == EXIT_SUCCESS) && out.empty(), "-info -quiet printed");
	}

	// -dump_kvd: each value's raw bytes to <base>_key<N>.txt (also with -info); the "wrote" lines show the real keys.
	{
		const std::string k0 = env.path("_orient_key0.txt"), k1 = env.path("_orient_key1.txt");
		st = env.run({ "-info", "-dump_kvd", "-output_path", dir, orient_fn }, out, err);
		uint8_vec v0, v1;
		check((st == EXIT_SUCCESS) && read_file_to_vec(k0.c_str(), v0) && read_file_to_vec(k1.c_str(), v1) && (v0.size() == 8) && (memcmp(v0.data(), "S=r,T=u", 8) == 0) &&
			(v1.size() == 5) && (memcmp(v1.data(), "bgr1", 5) == 0) && contains(out, "_orient_key0.txt (key/value \"KTXorientation\", 8 bytes)") &&
			contains(out, "_orient_key1.txt (key/value \"KTXswizzle\", 5 bytes)"), "-dump_kvd: status %d, sizes %u %u, stdout \"%s\"", st,
			v0.size_u32(), v1.size_u32(), out.c_str());

		// Key text never reaches a file name: hostile keys still give <base>_key<N>.txt in -output_path.
		uint8_vec hkvd;
		append_kv(hkvd, "../x", std::string("v0", 2));
		append_kv(hkvd, "a/b", std::string("v1", 2));
		append_kv(hkvd, "..\\y", std::string("v2", 2));
		const std::string hostile_fn = env.path("_hostile.ktx");
		const uint8_vec hostile_ktx1 = make_ktx1(hkvd, 0x1401, 0x1908, 0x8058, 2, 2, &orient_px);
		bool names_ok = write_vec_to_file(hostile_fn.c_str(), hostile_ktx1);
		st = env.run({ "-info", "-dump_kvd", "-output_path", dir, hostile_fn }, out, err);
		for (uint32_t i = 0; i < 3; i++)
		{
			uint8_vec v;
			names_ok = names_ok && read_file_to_vec(env.path(string_format("_hostile_key%u.txt", i).c_str()).c_str(), v) && (v.size() == 2) && (v[0] == 'v') &&
				(v[1] == (uint8_t)('0' + i)) && contains(out, string_format("_hostile_key%u.txt (key/value \"", i).c_str());
		}
		check((st == EXIT_SUCCESS) && names_ok && contains(out, "(key/value \"../x\"") && contains(out, "(key/value \"a/b\""),
			"-dump_kvd with hostile keys: status %d, stdout \"%s\"", st, out.c_str());
	}

	// -output_file: exactly one output image; the extension picks the type; none: the type's is added; never the input.
	{
		const std::string one = env.path("_one.png"), one_exr = env.path("_one.exr"), noext = env.m_prefix + "_noext", noext_png = env.path("_noext.png"),
			snorm_png = env.path("_snormout.png");
		st = env.run({ "-output_file", one, "-level", "2", "-layer", "1", rgba_fn }, out, err);
		uint32_t w = 0, h = 0, chans = 0, bits = 0;
		basisu::vector<uint16_t> s;
		check((st == EXIT_SUCCESS) && cli_read_png(one, w, h, chans, bits, s) && (w == 3) && (h == 2), "-output_file: status %d \"%s\"", st, err.c_str());
		st = env.run({ "-output_file", one, rgba_fn }, out, err);
		check((st == EXIT_FAILURE) && contains(err, "-output_file needs exactly one output image; this file has 6 selected"), "-output_file with 6 images: \"%s\"", err.c_str());
		st = env.run({ "-output_file", one_exr, "-level", "0", "-layer", "0", rgba_fn }, out, err);
		imagef e;
		int n = 0;
		check((st == EXIT_SUCCESS) && read_exr(one_exr.c_str(), e, n), "-output_file .exr on LDR: status %d", st);
		st = env.run({ "-output_file", noext, "-output_path", dir, eac_fn }, out, err);
		check((st == EXIT_SUCCESS) && file_exists(noext_png) && contains(out, "-output_path") && contains(out, "is ignored because -output_file is given"),
			"-output_file without an extension (and -output_path ignored): \"%s\"", out.c_str());
		st = env.run({ "-output_file", snorm_png, snorm_fn }, out, err);
		check((st == EXIT_FAILURE) && contains(err, "-signed_out") && !file_exists(snorm_png), "-output_file .png for SNORM data: \"%s\"", err.c_str());
		st = env.run({ "-output_file", snorm_png, "-signed_out", "png16", snorm_fn }, out, err);
		check((st == EXIT_SUCCESS) && file_exists(snorm_png), "-output_file .png with -signed_out png16");
		uint8_vec before, after;
		read_file_to_vec(as_png_fn.c_str(), before);
		st = env.run({ "-output_file", as_png_fn, as_png_fn }, out, err);
		read_file_to_vec(as_png_fn.c_str(), after);
		check((st == EXIT_FAILURE) && contains(err, "is the input file") && contains(err, "not overwriting an input") && (before == after), "-output_file = the input: \"%s\"", err.c_str());
	}

	// Failure counting: the others still run; "N of M inputs failed" on stderr; exit 1. -quiet: nothing on stdout, the count still on stderr.
	{
		const std::string f00 = out_name(eac_base.c_str(), 0, 0, 0, ".png");
		remove(f00.c_str());
		st = env.run({ "-output_path", dir, bad_fn, missing_fn, eac_fn }, out, err);
		check((st == EXIT_FAILURE) && contains(err, "2 of 3 inputs failed") && !contains(out, "inputs failed") && file_exists(f00) && contains(out, "-> 1 PNG16 file"),
			"failure counting: status %d, stdout \"%s\", stderr \"%s\"", st, out.c_str(), err.c_str());
		st = env.run({ "-quiet", "-output_path", dir, bad_fn, eac_fn }, out, err);
		check((st == EXIT_FAILURE) && out.empty() && contains(err, "1 of 2 inputs failed"), "-quiet failure: stdout \"%s\", stderr \"%s\"", out.c_str(), err.c_str());
		st = env.run({ "-quiet", "-output_path", dir, eac_fn, rgba_fn }, out, err);
		check((st == EXIT_SUCCESS) && out.empty() && err.empty(), "-quiet success: stdout \"%s\", stderr \"%s\"", out.c_str(), err.c_str());
	}

	// Inputs: @listfile and -file; the extension vs magic warning.
	{
		const std::string f00 = out_name(eac_base.c_str(), 0, 0, 0, ".png");
		remove(f00.c_str());
		st = env.run({ "-output_path", dir, "@" + list_fn }, out, err);
		check((st == EXIT_SUCCESS) && contains(out, "Successfully read 2 filename(s)") && file_exists(f00) && contains(out, "-> 6 PNG files"), "@listfile: stdout \"%s\"",
			out.c_str());
		st = env.run({ "-output_path", dir, "-file", eac_fn, "-file", mismatch_fn }, out, err);
		check((st == EXIT_SUCCESS) && contains(out, "the extension says DDS but the file is KTX2"), "-file and the extension warning: stdout \"%s\"", out.c_str());
		for (uint32_t layer = 0; layer < 2; layer++)
			for (uint32_t level = 0; level < 3; level++)
				env.path(string_format("_mismatch_unpacked_level_%u_face_0_layer_%04u.png", level, layer).c_str());
	}

	// A DX9 DDS (A8B8G8R8 masks): its sRGB label is a guess, so -tag_colorspace doesn't tag it (plan section 24); -out_srgb does.
	{
		uint8_vec f;
		append_le32(f, 0x20534444);
		const uint32_t hdr[31] = { 124, 0x100F, 2, 2, 8, 0, 1, 0,0,0,0,0,0,0,0,0,0,0,
			32, 0x41, 0, 32, 0xFF, 0xFF00, 0xFF0000, 0xFF000000, 0x1000, 0, 0, 0, 0 };
		for (uint32_t v : hdr)
			append_le32(f, v);
		for (uint32_t i = 0; i < 16; i++)
			f.push_back((uint8_t)(i * 13));
		const std::string dx9_fn = env.path("_dx9.dds");
		write_vec_to_file(dx9_fn.c_str(), f);
		const std::string png = out_name("_dx9", 0, 0, 0, ".png"), qoi = out_name("_dx9", 0, 0, 0, ".qoi");
		uint32_t w = 0, h = 0, chans = 0, bits = 0;
		basisu::vector<uint16_t> smp;
		basisu::vector<std::string> chunks;
		st = env.run({ "-output_path", dir, "-tag_colorspace", dx9_fn }, out, err);
		check((st == EXIT_SUCCESS) && cli_read_png(png, w, h, chans, bits, smp, &chunks) && !has_chunk(chunks, "sRGB") && contains(out, "(guessed)"),
			"DX9 guessed label tagged: stdout \"%s\"", out.c_str());
		uint8_vec q;
		st = env.run({ "-output_path", dir, "-qoi", "-tag_colorspace", dx9_fn }, out, err);
		check((st == EXIT_SUCCESS) && read_file_to_vec(qoi.c_str(), q) && (q.size() > 14) && (q[13] == 0), "DX9 QOI colorspace byte");
		st = env.run({ "-output_path", dir, "-out_srgb", dx9_fn }, out, err);
		check((st == EXIT_SUCCESS) && cli_read_png(png, w, h, chans, bits, smp, &chunks) && has_chunk(chunks, "sRGB"), "DX9 -out_srgb: no sRGB chunk");
		st = env.run({ "-info", dx9_fn }, out, err);
		check((st == EXIT_SUCCESS) && contains(out, "a guess: DX9 DDS files can't say"), "DX9 -info: stdout \"%s\"", out.c_str());
	}

	// Plan section 34: BC6H SF16 is signed by declaration: -signed_out decides (EXR by default; png8/png16/qoi map x*0.5+0.5 after clamping to
	// [-1, 1], with a warning giving the clamped texel count and the range). Unsigned BC6H keeps the HDR rule. One mode 11 block (10-bit
	// signed endpoints, random indices) per file: endpoints in [-200, 200] stay inside [-1, 1], in [-400, 400] mostly don't.
	for (uint32_t pass = 0; pass < 2; pass++)
	{
		uint8_t blk[16] = { 0 };
		uint32_t bit = 0;
		auto put = [&](uint32_t v, uint32_t n) { for (uint32_t i = 0; i < n; i++, bit++) if ((v >> i) & 1) blk[bit >> 3] |= (uint8_t)(1 << (bit & 7)); };
		put(3, 5);
		const int range = pass ? 400 : 200;
		for (uint32_t i = 0; i < 6; i++)
		{
			const int e = (int)(rng.urand32() % (uint32_t)(range * 2 + 1)) - range;
			put((uint32_t)e & 1023, 10);
		}
		for (uint32_t i = 0; i < 16; i++)
		{
			const uint32_t r = rng.urand32();
			put(r & ((i == 0) ? 7 : 15), (i == 0) ? 3 : 4);
		}
		uint8_vec blk_vec;
		blk_vec.append(blk, 16);
		const std::string sf_fn = env.path(pass ? "_sf16b.dds" : "_sf16a.dds"), uf_fn = env.path(pass ? "_uf16b.dds" : "_uf16a.dds");
		const char* pSf = pass ? "_sf16b" : "_sf16a";
		const char* pUf = pass ? "_uf16b" : "_uf16a";
		write_vec_to_file(sf_fn.c_str(), make_dx10_dds(96, 4, 4, 4, blk_vec));
		write_vec_to_file(uf_fn.c_str(), make_dx10_dds(95, 4, 4, 4, blk_vec));

		unpacked_image ref_img;
		const bool dec = test_decode(unpack_format::cBC6H_SF16, blk, 16, 4, 4, ref_img);
		check(dec && ref_img.m_signed_hdr && !ref_img.m_snorm && ref_img.is_declared_signed(), "BC6H SF16 decode: signed flags");
		uint64_t outside = 0;
		float mn = 0.0f, mx = 0.0f;
		for (uint32_t i = 0; dec && (i < 16); i++)
		{
			bool o = false;
			for (uint32_t c = 0; c < 3; c++)
			{
				const float v = ref_img.m_float(i & 3, i >> 2)[c];
				o = o || (v < -1.0f) || (v > 1.0f);
				mn = (i || c) ? minimum(mn, v) : v;
				mx = (i || c) ? maximum(mx, v) : v;
			}
			outside += o ? 1 : 0;
		}
		check((pass == 0) ? (outside == 0) : (outside > 0), "BC6H SF16 test block %u: %llu texels outside [-1, 1]", pass, (unsigned long long)outside);

		// EXR by default (the true values), whatever -png says.
		st = env.run({ "-output_path", dir, "-png", sf_fn }, out, err);
		imagef e;
		int n = 0;
		bool same = (st == EXIT_SUCCESS) && contains(out, "signed HDR") && contains(out, "-> 1 EXR file") && read_exr(out_name(pSf, 0, 0, 0, ".exr").c_str(), e, n);
		for (uint32_t i = 0; same && (i < 16); i++)
			for (uint32_t c = 0; c < 3; c++)
				same = same && (e(i & 3, i >> 2)[c] == ref_img.m_float(i & 3, i >> 2)[c]);
		check(same, "BC6H SF16 default EXR %u: stdout \"%s\"", pass, out.c_str());

		// png8, png16, qoi: x*0.5+0.5 after clamping; the warning when anything was clamped.
		for (uint32_t m = 0; m < 3; m++)
		{
			static const char* const s_modes[3] = { "png8", "png16", "qoi" };
			st = env.run({ "-output_path", dir, "-signed_out", s_modes[m], sf_fn }, out, err);
			const uint32_t maxv = (m == 1) ? 65535 : 255;
			basisu::vector<uint16_t> got;
			uint32_t w = 0, h = 0, chans = 0, bits = 0;
			bool ok = (st == EXIT_SUCCESS);
			if (m == 2)
			{
				image q;
				ok = ok && load_qoi(out_name(pSf, 0, 0, 0, ".qoi").c_str(), q) && (q.get_width() == 4);
				for (uint32_t i = 0; ok && (i < 16); i++)
					for (uint32_t c = 0; c < 3; c++)
						got.push_back(q(i & 3, i >> 2)[c]);
			}
			else
			{
				basisu::vector<uint16_t> smp;
				ok = ok && cli_read_png(out_name(pSf, 0, 0, 0, ".png"), w, h, chans, bits, smp) && (chans == 3) && (bits == ((m == 1) ? 16u : 8u));
				for (uint32_t i = 0; ok && (i < smp.size()); i++)
					got.push_back(smp[i]);
			}
			uint32_t bad_v = 0;
			for (uint32_t i = 0; ok && (i < 16); i++)
				for (uint32_t c = 0; c < 3; c++)
				{
					const double f = clamp<double>(ref_img.m_float(i & 3, i >> 2)[c], -1.0, 1.0) * 0.5 + 0.5;
					if (got[i * 3 + c] != (uint32_t)(f * maxv + 0.5))
						bad_v++;
				}
			const std::string want_warn = string_format("%llu signed texel%s outside [-1, 1] (values %g to %g)", (unsigned long long)outside, (outside == 1) ? "" : "s", mn, mx);
			const bool warn_ok = outside ? (contains(out, want_warn.c_str()) && contains(out, "use -signed_out exr") && contains(out, "clamped to [-1,1] first")) :
				!contains(out, "outside [-1, 1]");
			check(ok && !bad_v && warn_ok && contains(out, "x*0.5+0.5"), "BC6H SF16 %u -signed_out %s: ok %u, %u values differ, stdout \"%s\" (wanted \"%s\")", pass,
				s_modes[m], ok, bad_v, out.c_str(), want_warn.c_str());
		}

		// Unsigned BC6H: the HDR rule (-signed_out doesn't apply: EXR; -png clamps to [0, 1]).
		st = env.run({ "-output_path", dir, "-signed_out", "png8", uf_fn }, out, err);
		check((st == EXIT_SUCCESS) && contains(out, "-> 1 EXR file") && !contains(out, "x*0.5+0.5") && !contains(out, "signed"), "unsigned BC6H with -signed_out: \"%s\"",
			out.c_str());
		st = env.run({ "-output_path", dir, "-png", uf_fn }, out, err);
		check((st == EXIT_SUCCESS) && contains(out, "-> 1 PNG16 file") && contains(out, "were clamped") && !contains(out, "x*0.5+0.5"), "unsigned BC6H -png: \"%s\"", out.c_str());
		st = env.run({ "-output_path", dir, "-qoi", uf_fn }, out, err);
		check((st == EXIT_SUCCESS) && contains(out, "-> 1 QOI file") && contains(out, "were clamped") && !contains(out, "reduced to 8 bits"), "unsigned BC6H -qoi: \"%s\"",
			out.c_str());
		for (const char* pB : { pSf, pUf })
			for (const char* pX : { ".png", ".exr", ".qoi" })
				out_name(pB, 0, 0, 0, pX);
	}

	// U3 review fixes.
	{
		// S1: decoding in batches that fit the memory budget (a tiny one here: one image per batch) gives the same files; a budget below one image
		// fails that input cleanly.
		basisu::vector<std::string> names;
		for (uint32_t layer = 0; layer < 2; layer++)
			for (uint32_t level = 0; level < 3; level++)
				names.push_back(out_name(rgba_base.c_str(), level, 0, layer, ".png"));
		st = env.run({ "-output_path", dir, rgba_fn }, out, err);
		basisu::vector<uint8_vec> before(names.size());
		for (uint32_t i = 0; i < names.size(); i++)
			read_file_to_vec(names[i].c_str(), before[i]);
		const int st2 = env.run({ "-output_path", dir, "-debug", "-dev_max_decoded_bytes", "6000", "-max_threads", "4", rgba_fn }, out, err, true);
		uint32_t same = 0;
		for (uint32_t i = 0; i < names.size(); i++)
		{
			uint8_vec after;
			read_file_to_vec(names[i].c_str(), after);
			same += (before[i].size() && (after == before[i])) ? 1 : 0;
		}
		// (-debug's settings list: one per line, in words, with the option that set each.)
		check((st == EXIT_SUCCESS) && (st2 == EXIT_SUCCESS) && (same == names.size()) && contains(out, " batches (memory budget 6000 bytes)") && contains(out, "-> 6 PNG files") &&
			contains(out, "  Decoded image memory budget: 6000 bytes") && contains(out, "-dev_max_decoded_bytes)") && contains(out, "  Transcoder decode flags: 0x") &&
			contains(out, "  Alpha: written if a decoded pixel's alpha isn't opaque, whatever the file says (default)") && contains(out, ", decoded as 8-bit unsigned (LDR8)"),
			"budget batching: status %d/%d, %u of %u files identical, stdout \"%s\"", st, st2, same, names.size_u32(), out.c_str());
		st = env.run({ "-output_path", dir, "-dev_max_decoded_bytes", "100", rgba_fn }, out, err);
		check((st == EXIT_FAILURE) && contains(err, "limit") && contains(err, "1 of 1 inputs failed"), "budget below the file's own memory: status %d, stderr \"%s\"",
			st, err.c_str());
		// A budget between the file's own memory (bookkeeping) and one image: the batch path's decode fails cleanly, naming the image once.
		{
			texture_unpacker mu;
			mu.init(rgba_ktx2.data(), rgba_ktx2.size(), unpack_params(), err_msg);
			const std::string b = string_format("%llu", (unsigned long long)(mu.get_memory_used() + 100));
			st = env.run({ "-output_path", dir, "-dev_max_decoded_bytes", b, rgba_fn }, out, err);
			check((st == EXIT_FAILURE) && contains(err, "decoding the 13x9") && !contains(err, "before it written") &&
				contains(err, "1 of 1 inputs failed") && !contains(err, "level 0: layer"), "budget below one image: status %d, stderr \"%s\"", st, err.c_str());
		}

		// S2: a later input never overwrites an earlier one's outputs (same file twice; the same name in another container; -dump_kvd names).
		st = env.run({ "-output_path", dir, rgba_fn, rgba_fn }, out, err);
		check((st == EXIT_FAILURE) && contains(err, "would overwrite the output of earlier input") && contains(err, "1 of 2 inputs failed"),
			"same input twice: status %d, stderr \"%s\"", st, err.c_str());
		const std::string rgba_dds2 = env.path("_rgba.dds");
		write_vec_to_file(rgba_dds2.c_str(), rgba_dds);
		st = env.run({ "-output_path", dir, rgba_fn, rgba_dds2 }, out, err);
		check((st == EXIT_FAILURE) && contains(err, "would overwrite the output of earlier input") && contains(err, "use -output_path or rename"),
			"tex.ktx2 + tex.dds: status %d, stderr \"%s\"", st, err.c_str());
		st = env.run({ "-info", "-dump_kvd", "-output_path", dir, orient_fn, orient_fn }, out, err);
		check((st == EXIT_FAILURE) && contains(err, "_orient_key0.txt\" would overwrite the output of earlier input"), "-dump_kvd collision: stderr \"%s\"",
			err.c_str());
		// An earlier input's output never overwrites a later input before it's read (every input is checked, not only the output's own).
		{
			const std::string s2a = env.path("_s2.ktx"), s2b = env.path("_s2_key0.txt");
			// (The later inputs' own outputs, for the cleanup.)
			env.path("_s2_key0_key0.txt");
			env.path("_s2_key0_key1.txt");
			env.path("_s2img_unpacked_level_0_face_0_layer_0000_unpacked_level_0_face_0_layer_0000.png");
			uint8_vec before_b, after_b;
			const bool w = write_vec_to_file(s2a.c_str(), orient_ktx1) && write_vec_to_file(s2b.c_str(), orient_ktx1);
			read_file_to_vec(s2b.c_str(), before_b);
			st = env.run({ "-info", "-dump_kvd", "-output_path", dir, s2a, s2b }, out, err);
			read_file_to_vec(s2b.c_str(), after_b);
			check(w && (st == EXIT_FAILURE) && contains(err, "_s2_key0.txt\" is the input file \"") && contains(err, "not overwriting an input") &&
				contains(err, "1 of 2 inputs failed") && before_b.size() && (before_b == after_b), "-dump_kvd output = a later input: status %d, stderr \"%s\"",
				st, err.c_str());
			// The same for an image output.
			const std::string s2c = env.path("_s2img.ktx2"), s2d = env.path("_s2img_unpacked_level_0_face_0_layer_0000.png");
			uint8_vec before_d, after_d;
			const bool w2 = write_vec_to_file(s2c.c_str(), eac_ktx2) && write_vec_to_file(s2d.c_str(), eac_ktx2);
			read_file_to_vec(s2d.c_str(), before_d);
			st = env.run({ "-output_path", dir, s2c, s2d }, out, err);
			read_file_to_vec(s2d.c_str(), after_d);
			check(w2 && (st == EXIT_FAILURE) && contains(err, "is the input file \"") &&
				contains(err, "_s2img_unpacked_level_0_face_0_layer_0000.png\": not overwriting an input") && before_d.size() && (before_d == after_d),
				"image output = a later input: status %d, stderr \"%s\"", st, err.c_str());
		}

		// S3: the input is never overwritten, even through a hard link with an output name.
		const std::string hl = env.path("_hardlink.png");
		remove(hl.c_str());
		bool linked;
#ifdef _WIN32
		auto wide = [](const std::string& u8) { const int n = MultiByteToWideChar(CP_UTF8, 0, u8.c_str(), -1, nullptr, 0); std::wstring w((size_t)maximum(n, 1), L'\0');
			MultiByteToWideChar(CP_UTF8, 0, u8.c_str(), -1, &w[0], n); return w; };
		linked = CreateHardLinkW(wide(hl).c_str(), wide(as_png_fn).c_str(), nullptr) != 0;
#elif defined(__wasi__)
		linked = false;
#else
		linked = link(as_png_fn.c_str(), hl.c_str()) == 0;
#endif
		if (linked)
		{
			uint8_vec before_in, after_in;
			read_file_to_vec(as_png_fn.c_str(), before_in);
			st = env.run({ "-output_file", hl, as_png_fn }, out, err);
			read_file_to_vec(as_png_fn.c_str(), after_in);
			check((st == EXIT_FAILURE) && contains(err, "is the input file") && before_in.size() && (before_in == after_in),
				"hard link to the input as -output_file: status %d, stderr \"%s\"", st, err.c_str());
		}
		else
			check(true, "(hard links unavailable here)");

		// M1 (final review): an @listfile that's a pipe (no fseek/ftell) is read (POSIX: a FIFO fed by a thread).
#if !defined(_WIN32) && !defined(__wasi__)
		{
			const std::string fifo = env.path("_fifo.txt");
			remove(fifo.c_str());
			if (mkfifo(fifo.c_str(), 0600) == 0)
			{
				const std::string text = eac_fn + "\n";
				std::thread writer([&]() { FILE* pF = fopen(fifo.c_str(), "wb"); if (pF) { fwrite(text.data(), 1, text.size(), pF); fclose(pF); } });
				basisu::vector<std::string> lines;
				std::string lerr;
				const bool lok = read_text_file_lines(fifo.c_str(), lines, &lerr);
				writer.join();
				check(lok && (lines.size() == 1) && (lines[0] == eac_fn), "listfile from a pipe: %s", lerr.c_str());
			}
			else
				check(true, "(no FIFOs here)");
		}
#else
		check(true, "(pipe listfile: POSIX only)");
#endif
		// S5: @listfile with a UTF-8 BOM, tabs and CRLF; UTF-16 with a BOM is read (converted to UTF-8); UTF-32 is rejected with a message.
		const std::string list2 = env.path("_list2.txt"), list16 = env.path("_list16.txt");
		const std::string l2 = std::string("\xEF\xBB\xBF") + rgba_fn + "\t\r\n\t" + eac_fn + " \t\r\n\r\n";
		write_data_to_file(list2.c_str(), l2.data(), l2.size());
		uint8_vec u16;
		u16.push_back(0xFF);
		u16.push_back(0xFE);
		for (char c : eac_fn + "\r\n")
		{
			u16.push_back((uint8_t)c);	// the test file names are ASCII
			u16.push_back(0);
		}
		write_vec_to_file(list16.c_str(), u16);
		const std::string list32 = env.path("_list32.txt");
		const uint8_t u32[8] = { 0xFF, 0xFE, 0, 0, 'a', 0, 0, 0 };
		write_data_to_file(list32.c_str(), u32, sizeof(u32));
		st = env.run({ "-output_path", dir, "@" + list2 }, out, err);
		check((st == EXIT_SUCCESS) && contains(out, "Successfully read 2 filename(s)"), "@listfile with a BOM, tabs and CRLF: status %d, stderr \"%s\"", st, err.c_str());
		st = env.run({ "-output_path", dir, "@" + list16 }, out, err);
		check((st == EXIT_SUCCESS) && contains(out, "Successfully read 1 filename(s)"), "UTF-16 LE @listfile with a BOM: status %d, stderr \"%s\"", st, err.c_str());
		st = env.run({ "-output_path", dir, "@" + list32 }, out, err);
		check((st == EXIT_FAILURE) && contains(err, "is UTF-32") && contains(err, "save it as UTF-8"), "UTF-32 @listfile: stderr \"%s\"", err.c_str());
		// One byte order mark only: iconv's FF FE FF FE ... (UTF-16 of a UTF-8 file with a BOM) and a UTF-8 BOM later in the list are errors.
		{
			const std::string list16bb = env.path("_list16bb.txt"), list8bb = env.path("_list8bb.txt");
			uint8_vec u16bb;
			u16bb.push_back(0xFF);
			u16bb.push_back(0xFE);
			u16bb.push_back(0xFF);
			u16bb.push_back(0xFE);
			for (char c : eac_fn + "\r\n")
			{
				u16bb.push_back((uint8_t)c);
				u16bb.push_back(0);
			}
			write_vec_to_file(list16bb.c_str(), u16bb);
			const std::string l8bb = rgba_fn + "\n\xEF\xBB\xBF" + eac_fn + "\n";
			write_data_to_file(list8bb.c_str(), l8bb.data(), l8bb.size());
			st = env.run({ "-output_path", dir, "@" + list16bb }, out, err);
			check((st == EXIT_FAILURE) && contains(err, "misplaced byte order mark (U+FEFF) on line 1"), "UTF-16 @listfile with two BOMs: stderr \"%s\"", err.c_str());
			st = env.run({ "-output_path", dir, "@" + list8bb }, out, err);
			check((st == EXIT_FAILURE) && contains(err, "misplaced byte order mark (U+FEFF) on line 2"), "UTF-8 @listfile with a BOM on line 2: stderr \"%s\"", err.c_str());
		}
		// UTF-16 without a BOM (NUL bytes) is rejected too; a UTF-8 (non-ASCII) name is read verbatim.
		const std::string list16n = env.path("_list16n.txt");
		const uint8_t u16n[4] = { 'a', 0, '\n', 0 };
		write_data_to_file(list16n.c_str(), u16n, sizeof(u16n));
		st = env.run({ "-output_path", dir, "@" + list16n }, out, err);
		check((st == EXIT_FAILURE) && contains(err, "contains NUL bytes"), "UTF-16 @listfile without a BOM: stderr \"%s\"", err.c_str());
		const std::string utf8_fn = env.path("_\xC3\xBC\xE6\x97\xA5.ktx2"), list8 = env.path("_list8.txt");
		write_vec_to_file(utf8_fn.c_str(), eac_ktx2);
		const std::string l8 = "  " + utf8_fn + "\r\n";
		write_data_to_file(list8.c_str(), l8.data(), l8.size());
		st = env.run({ "-output_path", dir, "@" + list8 }, out, err);
		check((st == EXIT_SUCCESS) && file_exists(env.path("_\xC3\xBC\xE6\x97\xA5_unpacked_level_0_face_0_layer_0000.png")), "UTF-8 name in an @listfile: status %d, stderr \"%s\"",
			st, err.c_str());

		// S6: key names and text values from the file are escaped in -info (no raw control bytes reach the terminal).
		uint8_vec ekvd;
		append_kv(ekvd, std::string("evil\x1B]0;title\x07key"), std::string("v\x1B[2J", 6));
		append_kv(ekvd, "KTXswizzle", std::string("\x1B[31mrg\0", 9));
		const std::string evil_fn = env.path("_evil.ktx");
		const uint8_vec evil = make_ktx1(ekvd);
		write_vec_to_file(evil_fn.c_str(), evil);
		st = env.run({ "-info", evil_fn }, out, err);
		check((st == EXIT_SUCCESS) && contains(out, "evil\\x1B]0;title\\x07key") && contains(out, "Swizzle: \\x1B[31mrg") && (out.find('\x1B') == std::string::npos) &&
			(out.find('\x07') == std::string::npos), "-info escaping: stdout \"%s\"", escape_text(out).c_str());

		// S7: -quiet silences -dump_kvd's lines.
		st = env.run({ "-quiet", "-info", "-dump_kvd", "-output_path", dir, orient_fn }, out, err);
		check((st == EXIT_SUCCESS) && out.empty() && file_exists(env.path("_orient_key1.txt")), "-quiet -dump_kvd: stdout \"%s\"", out.c_str());

		// N1-N4: -png vs an .exr -output_file at parse time; a trailing dot; a missing -output_path; -file @name is a file name.
		st = env.run({ "-png", "-output_file", env.m_prefix + "_x.exr", rgba_fn }, out, err);
		check((st == EXIT_FAILURE) && contains(err, "disagree on the output type") && !contains(out, "->"), "-png with -output_file .exr: stderr \"%s\"", err.c_str());
		const std::string dot = env.m_prefix + "_dot.", dot_png = env.path("_dot.png");
		st = env.run({ "-output_file", dot, eac_fn }, out, err);
		check((st == EXIT_SUCCESS) && file_exists(dot_png) && !file_exists(env.path("_dot..png")), "-output_file with a trailing dot: status %d", st);
		st = env.run({ "-output_path", env.m_prefix + "_no_such_dir", rgba_fn }, out, err);
		check((st == EXIT_FAILURE) && contains(err, "isn't an existing directory"), "missing -output_path: stderr \"%s\"", err.c_str());
		st = env.run({ "-output_path", dir, "-file", "@" + list2 }, out, err);
		check((st == EXIT_FAILURE) && contains(err, "Failed reading \"@") && !contains(out, "Successfully read"), "-file @name: stderr \"%s\"", err.c_str());
		for (uint32_t layer = 0; layer < 2; layer++)
			for (uint32_t level = 0; level < 3; level++)
				env.path(string_format("_rgba_unpacked_level_%u_face_0_layer_%04u.png", level, layer).c_str());
	}

	// basisu's transcode flag options (the same names as basisu's get_transcode_flags_from_options()): low-level flags passed straight to the transcoder.
	// Each sets/clears its decode flag (shown by -debug; -no_multithreading, so no cDecodeFlagsAllowJobPool), with --name and any-case spellings, the
	// on/off pairs are last-one-wins both ways as in basisu, and none of them prints a warning (stdout and stderr stay clean, also with -quiet).
	{
		const uint32_t cNoFast = basist::cDecodeFlagXUASTCLDRDisableFastBC7Transcoding, cNoETC2 = basist::cDecodeFlagsNoFullETC2Encoder,
			cExact = basist::cDecodeFlagsBC7ExactOpaqueAlpha, cChroma = basist::cDecodeFlagsETC1SHighQualityChromaFiltering;
		struct flag_case { std::vector<std::string> m_args; uint32_t m_flags; };
		const flag_case s_flags[] =
		{
			{ { "-no_fast_xuastc_ldr_bc7_transcoding" }, cNoFast },
			{ { "--no_fast_xuastc_ldr_bc7_transcoding" }, cNoFast },
			{ { "--NO_FAST_XUASTC_LDR_BC7_TRANSCODING" }, cNoFast },
			{ { "-fast_xuastc_ldr_bc7_transcoding" }, 0 },
			{ { "--Fast_XUASTC_LDR_BC7_Transcoding" }, 0 },
			{ { "-no_fast_xuastc_ldr_bc7_transcoding", "-fast_xuastc_ldr_bc7_transcoding" }, 0 },
			{ { "-fast_xuastc_ldr_bc7_transcoding", "-no_fast_xuastc_ldr_bc7_transcoding" }, cNoFast },
			{ { "-no_fast_xuastc_ldr_bc7_transcoding", "-fast_xuastc_ldr_bc7_transcoding", "-no_fast_xuastc_ldr_bc7_transcoding" }, cNoFast },
			{ { "-no_full_etc2_transcoding" }, cNoETC2 },
			{ { "--NO_FULL_ETC2_TRANSCODING" }, cNoETC2 },
			{ { "-full_etc2_transcoding" }, 0 },
			{ { "--FULL_ETC2_TRANSCODING" }, 0 },
			{ { "-no_full_etc2_transcoding", "-full_etc2_transcoding" }, 0 },
			{ { "-full_etc2_transcoding", "-no_full_etc2_transcoding" }, cNoETC2 },
			{ { "-bc7_exact_opaque_alpha_transcoding" }, cExact },
			{ { "--BC7_Exact_Opaque_Alpha_Transcoding" }, cExact },
			{ { "-higher_quality_transcoding" }, basist::cDecodeFlagsHighQuality },
			{ { "-etc1s_hq_chroma_filtering" }, cChroma },
			{ { "--ETC1S_HQ_Chroma_Filtering" }, cChroma },
			{ { "-no_etc1s_hq_chroma_filtering" }, 0 },
			{ { "--NO_ETC1S_HQ_CHROMA_FILTERING" }, 0 },
			{ { "-etc1s_hq_chroma_filtering", "-no_etc1s_hq_chroma_filtering" }, 0 },
			{ { "-no_etc1s_hq_chroma_filtering", "-etc1s_hq_chroma_filtering" }, cChroma },
			{ { "-higher_quality_transcoding", "-etc1s_hq_chroma_filtering" }, basist::cDecodeFlagsHighQuality | cChroma },
			{ { "-transcode_disable_deblocking" }, basist::cDecodeFlagsNoDeblockFiltering },
			{ { "-transcode_no_deblocking" }, basist::cDecodeFlagsNoDeblockFiltering },
			{ { "-transcode_force_deblocking" }, basist::cDecodeFlagsForceDeblockFiltering },
			{ { "-higher_quality_transcoding", "-transcode_no_deblocking", "-no_fast_xuastc_ldr_bc7_transcoding", "-no_full_etc2_transcoding",
				"-bc7_exact_opaque_alpha_transcoding", "-etc1s_hq_chroma_filtering" },
				basist::cDecodeFlagsHighQuality | basist::cDecodeFlagsNoDeblockFiltering | cNoFast | cNoETC2 | cExact | cChroma },
			{ {}, 0 },
		};
		for (const flag_case& c : s_flags)
		{
			std::vector<std::string> args = { "-info", "-debug" };
			std::string joined;
			for (const std::string& a : c.m_args)
			{
				args.push_back(a);
				joined += " " + a;
			}
			args.push_back(rgba_fn);
			st = env.run(args, out, err);
			const std::string want = "  Transcoder decode flags: " + get_decode_flags_desc(c.m_flags);	// (no "\n": Windows stdout is CRLF; the hex value pins the whole set)
			check((st == EXIT_SUCCESS) && err.empty() && contains(out, want.c_str()) && !contains(out, "Warning"),
				"transcode flag options%s: status %d, expected \"%s\" and no warning, stdout \"%s\" stderr \"%s\"", joined.c_str(), st, want.c_str(), out.c_str(), err.c_str());
		}
		st = env.run({ "-quiet", "-info", "-no_fast_xuastc_ldr_bc7_transcoding", "-no_full_etc2_transcoding", "-bc7_exact_opaque_alpha_transcoding",
			"-etc1s_hq_chroma_filtering", "-no_etc1s_hq_chroma_filtering", rgba_fn }, out, err);
		check((st == EXIT_SUCCESS) && out.empty() && err.empty(), "-quiet with the transcode flag options: status %d, stdout \"%s\" stderr \"%s\"", st, out.c_str(), err.c_str());

		// End to end on an XUASTC LDR 6x6 KTX2 encoded without deblocking (no DeblockFilterID key; 6x6 is under 10x8, so it isn't deblocked): the flag
		// matters to the transcoder (its BC7 output differs, so the fast path is used on this file), but basisu_unpack decodes to RGBA32, which none of
		// the BC7/ETC2-only flags change: the PNG is byte-identical.
		basisu::rand xrng;
		xrng.seed(6606);
		basisu::vector<image> xu;
		xu.push_back(make_test_image(xrng, 60, 36, 21, false));
		basisu::vector<imagef> no_hdr;
		job_pool jp(1);
		uint8_vec xu6_ktx2;
		const bool xu_made = make_basis_file(basist::basis_tex_format::cXUASTC_LDR_6x6, basist::cBASISTexType2D, xu, no_hdr, false, nullptr, &xu6_ktx2, jp, err_msg,
			-1, (int)xuastc_ldr_deblocking_mode::cDisabled);
		check(xu_made, "XUASTC LDR 6x6 test file: %s", err_msg.c_str());
		if (xu_made)
		{
			basist::ktx2_transcoder kt;
			uint8_vec bc7[2];
			bool bc7_ok = kt.init(xu6_ktx2.data(), xu6_ktx2.size_u32()) && kt.start_transcoding();
			for (uint32_t k = 0; k < 2; k++)
			{
				bc7[k].resize(((60 + 3) / 4) * ((36 + 3) / 4) * 16);
				bc7_ok = bc7_ok && kt.transcode_image_level(0, 0, 0, bc7[k].data(), bc7[k].size_u32() / 16, basist::transcoder_texture_format::cTFBC7_RGBA,
					k ? (uint32_t)basist::cDecodeFlagXUASTCLDRDisableFastBC7Transcoding : 0u);
			}
			check(bc7_ok && (bc7[0] != bc7[1]), "XUASTC LDR 6x6 -> BC7: -no_fast_xuastc_ldr_bc7_transcoding's flag should change the BC7 output (ok %d)", bc7_ok);

			const std::string xu6_fn = env.path("_xu6.ktx2"), xu6_png = out_name("_xu6", 0, 0, 0, ".png");
			write_vec_to_file(xu6_fn.c_str(), xu6_ktx2);
			uint8_vec png[2];
			int xst[2] = { -1, -1 };
			bool warned = false;
			for (uint32_t k = 0; k < 2; k++)
			{
				// Remove the PNG first, so a run that doesn't (re)write it can't pass by comparing a stale file.
				remove(xu6_png.c_str());
				check(!file_exists(xu6_png.c_str()), "XUASTC LDR 6x6: couldn't remove \"%s\" before run %u", xu6_png.c_str(), k);
				if (k)
					xst[k] = env.run({ "-output_path", dir, "-no_fast_xuastc_ldr_bc7_transcoding", "-bc7_exact_opaque_alpha_transcoding", "-no_full_etc2_transcoding",
						xu6_fn }, out, err);
				else
					xst[k] = env.run({ "-output_path", dir, xu6_fn }, out, err);
				warned = warned || contains(out, "Warning") || contains(err, "Warning");
				read_file_to_vec(xu6_png.c_str(), png[k]);
			}
			check((xst[0] == EXIT_SUCCESS) && (xst[1] == EXIT_SUCCESS) && png[0].size() && (png[0] == png[1]) && !warned,
				"XUASTC LDR 6x6: the BC7/ETC2-only transcode flags changed the RGBA output or warned (status %d/%d, %u/%u bytes, warned %d)", xst[0], xst[1],
				png[0].size_u32(), png[1].size_u32(), warned);
			remove(xu6_png.c_str());

			// The flags reach the transcoder: -info -debug on this file (the ktx2_transcoder route) shows texture_unpacker's note of the decode flags
			// it passes to the transcoder, with each option's bit (and the clearing options' bit removed).
			const flag_case s_xflags[] =
			{
				{ { "-no_fast_xuastc_ldr_bc7_transcoding" }, cNoFast },
				{ { "-no_fast_xuastc_ldr_bc7_transcoding", "-fast_xuastc_ldr_bc7_transcoding" }, 0 },
				{ { "-no_full_etc2_transcoding" }, cNoETC2 },
				{ { "-no_full_etc2_transcoding", "-full_etc2_transcoding" }, 0 },
				{ { "-bc7_exact_opaque_alpha_transcoding" }, cExact },
				{ { "-no_fast_xuastc_ldr_bc7_transcoding", "-no_full_etc2_transcoding", "-bc7_exact_opaque_alpha_transcoding" }, cNoFast | cNoETC2 | cExact },
				{ { "-etc1s_hq_chroma_filtering" }, cChroma },
				{ { "-etc1s_hq_chroma_filtering", "-no_etc1s_hq_chroma_filtering" }, 0 },
				{ {}, 0 },
			};
			for (const flag_case& c : s_xflags)
			{
				std::vector<std::string> args = { "-info", "-debug" };
				std::string joined;
				for (const std::string& a : c.m_args)
				{
					args.push_back(a);
					joined += " " + a;
				}
				args.push_back(xu6_fn);
				st = env.run(args, out, err);
				const std::string want = "Note: decode flags passed to the transcoder: " + get_decode_flags_desc(c.m_flags);	// (the hex value pins the whole set)
				check((st == EXIT_SUCCESS) && err.empty() && contains(out, want.c_str()) && contains(out, "Note: route: ktx2_transcoder ("),
					"XUASTC LDR 6x6 transcode flag options%s: status %d, expected \"%s\" on the ktx2_transcoder route, stdout \"%s\" stderr \"%s\"", joined.c_str(), st,
					want.c_str(), out.c_str(), err.c_str());
			}
		}

		// End to end on an opaque ETC1S KTX2 of color tiles (18x18, not aligned to the 4x4 blocks, with luma noise: neighboring blocks with very
		// different chroma, which the ETC1S chroma filter smooths; api_test's "_opaque" recipe): basisu_unpack decodes to RGBA32, which
		// -etc1s_hq_chroma_filtering filters, so its PNG differs from the default one; the "no" option after it, and -higher_quality_transcoding
		// (no effect on ETC1S), give the default PNG byte for byte.
		basisu::rand trng;
		trng.seed(5150);
		basisu::vector<image> tiles;
		{
			static const uint8_t s_tile_colors[6][3] = { { 170, 100, 100 }, { 100, 165, 105 }, { 105, 110, 175 }, { 175, 165, 90 }, { 160, 100, 160 }, { 95, 160, 165 } };
			image t(72, 54);
			for (uint32_t y = 0; y < 54; y++)
				for (uint32_t x = 0; x < 72; x++)
				{
					const uint8_t* pC = s_tile_colors[(((x + 2) / 18) + 2 * ((y + 1) / 18)) % 6];
					const int luma_noise = (int)(trng.urand32() & 15) - 8;
					t(x, y).set((uint8_t)(pC[0] + luma_noise), (uint8_t)(pC[1] + luma_noise), (uint8_t)(pC[2] + luma_noise), 255);
				}
			tiles.push_back(t);
		}
		uint8_vec e1s_ktx2;
		const bool e1s_made = make_basis_file(basist::basis_tex_format::cETC1S, basist::cBASISTexType2D, tiles, no_hdr, false, nullptr, &e1s_ktx2, jp, err_msg);
		check(e1s_made, "ETC1S tiles test file: %s", err_msg.c_str());
		if (e1s_made)
		{
			const std::string e1s_fn = env.path("_e1s.ktx2"), e1s_png = out_name("_e1s", 0, 0, 0, ".png");
			write_vec_to_file(e1s_fn.c_str(), e1s_ktx2);
			const std::vector<std::vector<std::string>> s_runs =
			{
				{},
				{ "-etc1s_hq_chroma_filtering" },
				{ "-higher_quality_transcoding" },
				{ "-etc1s_hq_chroma_filtering", "-no_etc1s_hq_chroma_filtering" },
				{ "-no_etc1s_hq_chroma_filtering", "-etc1s_hq_chroma_filtering" },
			};
			uint8_vec png[5];
			int est[5] = { -1, -1, -1, -1, -1 };
			bool warned = false;
			for (uint32_t k = 0; k < 5; k++)
			{
				// Remove the PNG first, so a run that doesn't (re)write it can't pass by comparing a stale file.
				remove(e1s_png.c_str());
				check(!file_exists(e1s_png.c_str()), "ETC1S tiles: couldn't remove \"%s\" before run %u", e1s_png.c_str(), k);
				std::vector<std::string> args = { "-output_path", dir };
				for (const std::string& a : s_runs[k])
					args.push_back(a);
				args.push_back(e1s_fn);
				est[k] = env.run(args, out, err);
				warned = warned || contains(out, "Warning") || contains(err, "Warning") || (!err.empty());
				read_file_to_vec(e1s_png.c_str(), png[k]);
			}
			bool all_ok = !warned;
			for (uint32_t k = 0; k < 5; k++)
				all_ok = all_ok && (est[k] == EXIT_SUCCESS) && png[k].size();
			check(all_ok, "ETC1S tiles: a run failed, wrote no PNG, warned or wrote to stderr");
			check(all_ok && (png[1] != png[0]), "ETC1S tiles: -etc1s_hq_chroma_filtering didn't change the RGBA output (the chroma filter must be on)");
			check(all_ok && (png[2] == png[0]), "ETC1S tiles: -higher_quality_transcoding changed the RGBA output (it has no effect on ETC1S)");
			check(all_ok && (png[3] == png[0]), "ETC1S tiles: -etc1s_hq_chroma_filtering -no_etc1s_hq_chroma_filtering isn't the default output");
			check(all_ok && (png[4] == png[1]), "ETC1S tiles: -no_etc1s_hq_chroma_filtering -etc1s_hq_chroma_filtering isn't the filtered output");
			remove(e1s_png.c_str());
		}
	}

	// Remove every output the runs above may have written.
	const char* const s_exts[] = { ".png", ".exr", ".qoi", "_rgb.png", "_a.png" };
	const char* const s_bases[] = { "_rgba", "_eac", "_half", "_bc4", "_cube", "_snorm", "_orient", "_rgbadds" };
	for (const char* pBase : s_bases)
		for (uint32_t layer = 0; layer < 2; layer++)
			for (uint32_t face = 0; face < 6; face++)
				for (uint32_t level = 0; level < 3; level++)
					for (const char* pExt : s_exts)
						env.path(string_format("%s_unpacked_level_%u_face_%u_layer_%04u%s", pBase, level, face, layer, pExt).c_str());

	test_end_group();
}
