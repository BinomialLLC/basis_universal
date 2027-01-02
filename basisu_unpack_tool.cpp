// basisu_unpack_tool.cpp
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
// basisu_unpack: unpacks GPU texture files (.ktx2, .ktx, .dds, .astc, .pvr, .basis) to PNG, EXR or QOI images, and describes them (-info).
// The library is encoder/basisu_tex_unpack*. This file is the command line: main(), the option table
// and its parsing, per-input processing, outputs and the summary lines. The devel commands are in basisu_unpack_devel.cpp, the devel fuzzers in
// basisu_unpack_fuzz.cpp and the self test (-test) in basisu_unpack_test*.cpp; basisu_unpack_tool.h declares what they share.
#include "basisu_unpack_tool.h"
#include "encoder/basisu_format_names.h"
#include "encoder/basisu_debug_build.h"

// Set BASISU_CATCH_EXCEPTIONS to 1 to have main() catch exceptions (same switch as basisu_tool.cpp).
#ifndef BASISU_CATCH_EXCEPTIONS
	#define BASISU_CATCH_EXCEPTIONS 0
#endif

// Keep in sync with BASISU_TOOL_VERSION in basisu_tool.cpp (the tools ship together).
#define BASISU_UNPACK_TOOL_VERSION "3.00.00"

#include "basisu_unpack_tool_help.h"

static void print_help_chunks(const char* const* pChunks)
{
	if (!pChunks)
		return;
	for (const char* const* p = pChunks; *p; ++p)
		fputs(*p, stdout);
}

static void print_help_topics(FILE* out)
{
	fprintf(out, "\nDetailed help: basisu_unpack -help <topic>  (also -h, --help, -?, -help_all)\n");
	for (size_t i = 0; i < g_basisu_unpack_help_topic_count; i++)
		fprintf(out, "  %-10s %s\n", g_basisu_unpack_help_topics[i].m_name, g_basisu_unpack_help_topics[i].m_summary);
	fprintf(out, "  %-10s %s\n", "all", "Print the complete reference manual (same as -help_all)");
	fflush(out);
}

static void print_usage_short()
{
	printf("\nUsage: basisu_unpack [options] <file> [<file> ...]\n");
	print_help_chunks(g_basisu_unpack_help_short_chunks);
	print_help_topics(stdout);
}

static void print_usage_all()
{
	printf("\nUsage: basisu_unpack [options] <file> [<file> ...]\n");
	for (size_t i = 0; i < g_basisu_unpack_help_topic_count; i++)
	{
		printf("\n");
		print_help_chunks(g_basisu_unpack_help_topics[i].m_chunks);
	}
}

void print_usage()
{
	print_usage_short();
}

static bool is_help_topic_token(const char* p)
{
	return p && p[0] && (p[0] != '-') && (p[0] != '@') && (strpbrk(p, "./\\:") == nullptr);
}

static bool help_topic_matches(const basisu_help_topic& topic, const char* pQuery)
{
	if (strcasecmp(topic.m_name, pQuery) == 0)
		return true;

	const size_t query_len = strlen(pQuery);
	const char* p = topic.m_aliases;
	while (p && *p)
	{
		const char* pComma = strchr(p, ',');
		const size_t len = pComma ? static_cast<size_t>(pComma - p) : strlen(p);
		if ((len > 0) && (len == query_len))
		{
			bool eq = true;
			for (size_t i = 0; i < len; i++)
			{
				if (ascii_tolower(p[i]) != ascii_tolower(pQuery[i]))
				{
					eq = false;
					break;
				}
			}
			if (eq)
				return true;
		}
		if (!pComma)
			break;
		p = pComma + 1;
	}
	return false;
}

static bool handle_help_topic(const char* pTopic)
{
	if ((strcasecmp(pTopic, "all") == 0) || (strcasecmp(pTopic, "full") == 0))
	{
		print_usage_all();
		return true;
	}

	for (size_t i = 0; i < g_basisu_unpack_help_topic_count; i++)
	{
		if (help_topic_matches(g_basisu_unpack_help_topics[i], pTopic))
		{
			printf("\n");
			print_help_chunks(g_basisu_unpack_help_topics[i].m_chunks);
			return true;
		}
	}

	error_printf("Unknown help topic \"%s\".\n", pTopic);
	print_help_topics(stderr);
	return false;
}

//-----------------------------------------------------------------------------------
// The command line (plan section 3 and its amendments: 12, 22-25, 28, 30, 32, 33). Table-driven like basisu_pack's: options are matched
// case-insensitively and "--name" works for "-name"; inputs are positional, -file <name> or @listfile.

enum cli_choice_group { cChoiceType, cChoiceEXR, cChoiceAlpha, cChoiceASTCProfile, cChoiceASTCHDR, cChoiceDeblock, cChoiceColorspace, cChoiceTotal };

struct unpack_cli_options
{
	basisu::vector<std::string> m_inputs;
	basisu::vector<uint8_t> m_input_positional;			// parallel to m_inputs: only positional names expand as @listfiles (-file @x is a file)
	uint64_t m_max_decoded_bytes = 0;						// devel -dev_max_decoded_bytes (0: the library's 4 GiB budget)
	std::string m_output_path, m_output_file;
	bool m_info = false;
	int m_level = -1, m_layer = -1, m_face = -1;			// -level/-layer/-face (-1 = all)
	unpack_output_type m_type = unpack_output_type::cAuto;	// -png/-exr/-qoi (or the -output_file extension)
	int m_exr_float = -1;									// -exr_half 0, -exr_float 1
	bool m_png8 = false;
	int m_alpha = -1;										// -no_alpha 0, -force_alpha 1
	bool m_split_alpha = false;
	std::string m_out_swizzle;								// -out_swizzle (empty: rgba)
	unpack_signed_out m_signed_out = unpack_signed_out::cEXR;
	bool m_signed_out_set = false;							// -signed_out was given explicitly
	bool m_tag_colorspace = false;
	bool m_tag_colorspace_set = false;						// -tag_colorspace was given explicitly (separate from -out_srgb/-out_linear)
	int m_colorspace_override = -1;							// -out_linear 0, -out_srgb 1
	int m_astc_srgb = -1, m_astc_hdr = -1;
	uint32_t m_decode_flags = 0;
	int m_transcode_channel0 = -1, m_transcode_channel1 = -1;	// -transcode_channels
	bool m_transcode_channels_set = false;
	bool m_no_map_range = false, m_apply_orientation = false, m_apply_swizzle = false, m_y_flip = false;
	bool m_multithreading = true;
	uint32_t m_max_threads = 1024;
	bool m_max_threads_set = false;							// -max_threads was given (for -debug's settings list)
	bool m_no_simd = false;									// -no_simd / -no_sse (applied before basisu_encoder_init(); recorded here for -debug)
	uint32_t m_max_kvd_bytes = 0;							// 0: the library default (128 KB)
	bool m_max_kvd_bytes_set = false;
	bool m_dump_kvd = false;
	unpack_format m_etcpak_dds_format = unpack_format::cInvalid;
	bool m_quiet = false, m_verbose = false, m_verbose_set = false, m_debug = false, m_debug_set = false;
	bool m_no_transcoder = false;							// devel
	basisu::vector<std::pair<const char*, std::string>> m_repeat_warnings;	// deferred warnings for repeated single-value options with differing values

	std::string m_choice[cChoiceTotal];						// the option that made each exclusive choice (for conflict errors)

	// Devel commands (undocumented).
	bool m_test = false;
	bool m_golden_hashes = false;
	basisu::vector<std::string> m_reader_info, m_reader_dump, m_unpacker_info, m_unpacker_dump, m_to_f32, m_out_to_f32;
	bool m_fuzz = false, m_fuzz_kv = false, m_fuzz_unpacker = false;
	uint32_t m_fuzz_seed = 1, m_fuzz_iters = 1000;
};

// An exclusive choice (e.g. -png vs -exr): repeating the same option is fine, a different one in the same group is an error.
static bool cli_choice(unpack_cli_options& o, cli_choice_group g, const char* pCanonical, std::string& err)
{
	if (o.m_choice[g].size() && (o.m_choice[g] != pCanonical))
	{
		err = string_format("%s and %s can't be used together", o.m_choice[g].c_str(), pCanonical);
		return false;
	}
	o.m_choice[g] = pCanonical;
	return true;
}

typedef bool (*unpack_opt_handler)(unpack_cli_options& o, const char* pOpt, const char* const* pArgs, std::string& err);

struct unpack_opt_def
{
	const char* m_names[4];		// canonical first, then aliases
	uint32_t m_num_args;
	unpack_opt_handler m_handler;
};

#define UNPACK_OPT [](unpack_cli_options& o, const char* pOpt, const char* const* a, std::string& err) -> bool
#define UNPACK_UNUSED (void)o; (void)pOpt; (void)a; (void)err

// etcpak's codec names (its -c option) for its non-standard ETC DDS files, which don't record the codec (plan section 30). The DDS reader's
// warning names this option and these values: keep them in step.
static const struct { const char* m_pName; unpack_format m_fmt; } g_etcpak_names[] = { { "etc1", unpack_format::cETC1 }, { "etc2_rgb", unpack_format::cETC2_RGB },
	{ "etc2_r", unpack_format::cEAC_R11 }, { "etc2_rgba", unpack_format::cETC2_RGBA }, { "etc2_rg", unpack_format::cEAC_RG11 } };

// Record a warning when a single-value option is given more than once with a different value (deferred until parsing succeeds).
static void note_repeat_override(unpack_cli_options& o, const char* pOpt, const std::string& prev, const std::string& cur)
{
	o.m_repeat_warnings.push_back(std::make_pair(pOpt, string_format("%s specified more than once; using %s (ignoring previous value %s)", pOpt, cur.c_str(), prev.c_str())));
}

static const char* signed_out_name(unpack_signed_out s)
{
	switch (s)
	{
	case unpack_signed_out::cEXR: return "exr";
	case unpack_signed_out::cPNG8: return "png8";
	case unpack_signed_out::cPNG16: return "png16";
	case unpack_signed_out::cQOI: return "qoi";
	default: return "?";
	}
}

static const unpack_opt_def g_unpack_opts[] =
{
	// ---- Inputs and outputs
	{ { "-file" }, 1, UNPACK_OPT { UNPACK_UNUSED; o.m_inputs.push_back(a[0]); o.m_input_positional.push_back(0); return true; } },
	{ { "-output_path", "-out_path" }, 1, UNPACK_OPT { UNPACK_UNUSED;
		if (o.m_output_path.size() && (o.m_output_path != a[0]))
			note_repeat_override(o, "-output_path", string_format("\"%s\"", o.m_output_path.c_str()), string_format("\"%s\"", a[0]));
		o.m_output_path = a[0]; return true; } },
	{ { "-output_file", "-out_file" }, 1, UNPACK_OPT { UNPACK_UNUSED;
		if (o.m_output_file.size() && (o.m_output_file != a[0]))
			note_repeat_override(o, "-output_file", string_format("\"%s\"", o.m_output_file.c_str()), string_format("\"%s\"", a[0]));
		o.m_output_file = a[0]; return true; } },
	{ { "-info" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_info = true; return true; } },

	// ---- Image selection
	{ { "-level" }, 1, UNPACK_OPT { int v = -1; if (!parse_opt_int(pOpt, a[0], 0, 65535, v, err)) return false;
		if ((o.m_level >= 0) && (o.m_level != v)) note_repeat_override(o, "-level", string_format("%d", o.m_level), string_format("%d", v));
		o.m_level = v; return true; } },
	{ { "-layer" }, 1, UNPACK_OPT { int v = -1; if (!parse_opt_int(pOpt, a[0], 0, INT32_MAX, v, err)) return false;
		if ((o.m_layer >= 0) && (o.m_layer != v)) note_repeat_override(o, "-layer", string_format("%d", o.m_layer), string_format("%d", v));
		o.m_layer = v; return true; } },
	{ { "-face" }, 1, UNPACK_OPT { int v = -1; if (!parse_opt_int(pOpt, a[0], 0, 5, v, err)) return false;
		if ((o.m_face >= 0) && (o.m_face != v)) note_repeat_override(o, "-face", string_format("%d", o.m_face), string_format("%d", v));
		o.m_face = v; return true; } },

	// ---- Output type and policy
	{ { "-png" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_type = unpack_output_type::cPNG; return cli_choice(o, cChoiceType, "-png", err); } },
	{ { "-exr" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_type = unpack_output_type::cEXR; return cli_choice(o, cChoiceType, "-exr", err); } },
	{ { "-qoi" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_type = unpack_output_type::cQOI; return cli_choice(o, cChoiceType, "-qoi", err); } },
	{ { "-exr_half" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_exr_float = 0; return cli_choice(o, cChoiceEXR, "-exr_half", err); } },
	{ { "-exr_float" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_exr_float = 1; return cli_choice(o, cChoiceEXR, "-exr_float", err); } },
	{ { "-png8" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_png8 = true; return true; } },
	{ { "-no_alpha" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_alpha = 0; return cli_choice(o, cChoiceAlpha, "-no_alpha", err); } },
	{ { "-force_alpha" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_alpha = 1; return cli_choice(o, cChoiceAlpha, "-force_alpha", err); } },
	{ { "-split_alpha" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_split_alpha = true; return true; } },
	{ { "-out_swizzle" }, 1, UNPACK_OPT {
		const size_t n = strlen(a[0]);
		bool ok = (n == 4);
		std::string sw;
		for (size_t i = 0; ok && (i < n); i++)
		{
			const char c = (char)tolower((uint8_t)a[0][i]);
			ok = (c == 'r') || (c == 'g') || (c == 'b') || (c == 'a') || (c == '0') || (c == '1');
			sw.push_back(c);
		}
		if (!ok) { err = string_format("%s: expected 4 letters from r g b a 0 1 (e.g. rrr1), got \"%s\"", pOpt, a[0]); return false; }
		if (o.m_out_swizzle.size() && (o.m_out_swizzle != sw))
			note_repeat_override(o, "-out_swizzle", o.m_out_swizzle, sw);
		o.m_out_swizzle = sw;
		return true; } },
	{ { "-signed_out" }, 1, UNPACK_OPT {
		unpack_signed_out v = unpack_signed_out::cEXR;
		if (!strcasecmp(a[0], "exr")) v = unpack_signed_out::cEXR;
		else if (!strcasecmp(a[0], "png8")) v = unpack_signed_out::cPNG8;
		else if (!strcasecmp(a[0], "png16")) v = unpack_signed_out::cPNG16;
		else if (!strcasecmp(a[0], "qoi")) v = unpack_signed_out::cQOI;
		else { err = string_format("%s: expected exr, png8, png16 or qoi, got \"%s\"", pOpt, a[0]); return false; }
		if (o.m_signed_out_set && (o.m_signed_out != v))
			note_repeat_override(o, "-signed_out", signed_out_name(o.m_signed_out), signed_out_name(v));
		o.m_signed_out = v; o.m_signed_out_set = true;
		return true; } },
	{ { "-tag_colorspace" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_tag_colorspace = true; o.m_tag_colorspace_set = true; return true; } },
	{ { "-out_srgb" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_tag_colorspace = true; o.m_colorspace_override = 1; return cli_choice(o, cChoiceColorspace, "-out_srgb", err); } },
	{ { "-out_linear" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_tag_colorspace = true; o.m_colorspace_override = 0; return cli_choice(o, cChoiceColorspace, "-out_linear", err); } },
	{ { "-y_flip" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_y_flip = true; return true; } },
	{ { "-apply_orientation" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_apply_orientation = true; return true; } },
	{ { "-apply_swizzle" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_apply_swizzle = true; return true; } },

	// ---- Decoding
	{ { "-astc_srgb" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_astc_srgb = 1; return cli_choice(o, cChoiceASTCProfile, "-astc_srgb", err); } },
	{ { "-astc_linear" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_astc_srgb = 0; return cli_choice(o, cChoiceASTCProfile, "-astc_linear", err); } },
	{ { "-astc_hdr" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_astc_hdr = 1; return cli_choice(o, cChoiceASTCHDR, "-astc_hdr", err); } },
	{ { "-astc_ldr" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_astc_hdr = 0; return cli_choice(o, cChoiceASTCHDR, "-astc_ldr", err); } },
	{ { "-transcode_no_deblocking", "-transcode_disable_deblocking" }, 0, UNPACK_OPT { UNPACK_UNUSED;
		o.m_decode_flags = (o.m_decode_flags & ~(uint32_t)basist::cDecodeFlagsForceDeblockFiltering) | basist::cDecodeFlagsNoDeblockFiltering;
		return cli_choice(o, cChoiceDeblock, "-transcode_no_deblocking", err); } },
	{ { "-transcode_force_deblocking" }, 0, UNPACK_OPT { UNPACK_UNUSED;
		o.m_decode_flags = (o.m_decode_flags & ~(uint32_t)basist::cDecodeFlagsNoDeblockFiltering) | basist::cDecodeFlagsForceDeblockFiltering;
		return cli_choice(o, cChoiceDeblock, "-transcode_force_deblocking", err); } },
	// cDecodeFlagsHighQuality: no effect on ETC1S (ETC1S chroma filtering is -etc1s_hq_chroma_filtering, below).
	{ { "-higher_quality_transcoding" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_decode_flags |= basist::cDecodeFlagsHighQuality; return true; } },
	// basisu's other transcode flag options (the same names, flags and last-one-wins pairs as basisu's get_transcode_flags_from_options(), so a basisu
	// -unpack command line works here). Low-level flags passed straight to the transcoder and shown by -debug; they only change BC7/ETC2 output,
	// not the RGBA this tool decodes to. No warning, by design. basisu's deprecated -no_etc1s_chroma_filtering is deliberately not accepted
	// (an unrecognized option here), so such a command line fails.
	{ { "-no_fast_xuastc_ldr_bc7_transcoding" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_decode_flags |= basist::cDecodeFlagXUASTCLDRDisableFastBC7Transcoding; return true; } },
	{ { "-fast_xuastc_ldr_bc7_transcoding" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_decode_flags &= ~(uint32_t)basist::cDecodeFlagXUASTCLDRDisableFastBC7Transcoding; return true; } },
	{ { "-no_full_etc2_transcoding" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_decode_flags |= basist::cDecodeFlagsNoFullETC2Encoder; return true; } },
	{ { "-full_etc2_transcoding" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_decode_flags &= ~(uint32_t)basist::cDecodeFlagsNoFullETC2Encoder; return true; } },
	{ { "-bc7_exact_opaque_alpha_transcoding" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_decode_flags |= basist::cDecodeFlagsBC7ExactOpaqueAlpha; return true; } },
	// ETC1S high quality chroma filtering: unlike the BC7/ETC2-only flags above, it also changes the RGBA this tool decodes ETC1S files to (RGBA32 is filtered).
	{ { "-etc1s_hq_chroma_filtering" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_decode_flags |= basist::cDecodeFlagsETC1SHighQualityChromaFiltering; return true; } },
	{ { "-no_etc1s_hq_chroma_filtering" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_decode_flags &= ~(uint32_t)basist::cDecodeFlagsETC1SHighQualityChromaFiltering; return true; } },
	{ { "-transcode_channels" }, 2, UNPACK_OPT { if (!parse_opt_transcode_channels(pOpt, a[0], a[1], o.m_transcode_channel0, o.m_transcode_channel1, err)) return false; o.m_transcode_channels_set = true; return true; } },
	{ { "-no_map_range" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_no_map_range = true; return true; } },
	{ { "-etcpak_dds_format" }, 1, UNPACK_OPT {
		for (const auto& n : g_etcpak_names)
			if (!strcasecmp(a[0], n.m_pName))
			{
				if ((o.m_etcpak_dds_format != unpack_format::cInvalid) && (o.m_etcpak_dds_format != n.m_fmt))
				{
					const char* pPrev = "?";
					for (const auto& prev : g_etcpak_names)
						if (prev.m_fmt == o.m_etcpak_dds_format) { pPrev = prev.m_pName; break; }
					note_repeat_override(o, "-etcpak_dds_format", pPrev, n.m_pName);
				}
				o.m_etcpak_dds_format = n.m_fmt;
				return true;
			}
		err = string_format("%s: \"%s\" isn't one of etc1, etc2_rgb, etc2_r, etc2_rgba, etc2_rg", pOpt, a[0]);
		return false; } },

	// ---- Key/value data
	{ { "-max_kvd_bytes" }, 1, UNPACK_OPT {
		uint64_t v;
		if (!parse_uint_strict(a[0], 0, UINT32_MAX, v))
		{ err = string_format("%s: expected a byte count in [0,4294967295] (0 = the default, 131072), got \"%s\"", pOpt, a[0]); return false; }
		o.m_max_kvd_bytes = (uint32_t)v; o.m_max_kvd_bytes_set = true;
		return true; } },
	{ { "-dump_kvd" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_dump_kvd = true; return true; } },

	// ---- Threads and status
	{ { "-max_threads" }, 1, UNPACK_OPT { (void)o; int v; if (!parse_opt_int(pOpt, a[0], 1, 1024, v, err)) return false; o.m_max_threads = (uint32_t)v; o.m_max_threads_set = true; return true; } },
	{ { "-no_multithreading", "-no_threading", "-no_threads" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_multithreading = false; return true; } },
	{ { "-no_simd", "-no_sse" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_no_simd = true; return true; } },	// handled before basisu_encoder_init() in main_internal()
	{ { "-no_status_output", "-quiet" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_quiet = true; return true; } },
	{ { "-verbose" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_verbose = true; o.m_verbose_set = true; return true; } },
	{ { "-debug" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_debug = true; o.m_verbose = true; o.m_debug_set = true; return true; } },

	// ---- Self test (documented, as basisu's -test)
	{ { "-test" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_test = true; return true; } },

	// ---- Devel (undocumented, like basisu_pack's devel options)
	{ { "-no_transcoder" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_no_transcoder = true; return true; } },
	// The decoded-image memory budget (testing the CLI's batching; the default is the library's 4 GiB).
	{ { "-dev_max_decoded_bytes" }, 1, UNPACK_OPT {
		uint64_t v;
		if (!parse_uint_strict(a[0], 1, UINT64_MAX, v))
		{ err = string_format("%s: expected a byte count, got \"%s\"", pOpt, a[0]); return false; }
		o.m_max_decoded_bytes = v;
		return true; } },
	{ { "-golden_hashes" }, 0, UNPACK_OPT { UNPACK_UNUSED; o.m_golden_hashes = true; return true; } },
	{ { "-reader_info" }, 1, UNPACK_OPT { UNPACK_UNUSED; o.m_reader_info.push_back(a[0]); return true; } },
	{ { "-reader_dump" }, 1, UNPACK_OPT { UNPACK_UNUSED; o.m_reader_dump.push_back(a[0]); return true; } },
	{ { "-unpacker_info" }, 1, UNPACK_OPT { UNPACK_UNUSED; o.m_unpacker_info.push_back(a[0]); return true; } },
	{ { "-unpacker_dump" }, 1, UNPACK_OPT { UNPACK_UNUSED; o.m_unpacker_dump.push_back(a[0]); return true; } },
	{ { "-to_f32" }, 2, UNPACK_OPT { UNPACK_UNUSED; o.m_to_f32.push_back(a[0]); o.m_to_f32.push_back(a[1]); return true; } },
	{ { "-out_to_f32" }, 2, UNPACK_OPT { UNPACK_UNUSED; o.m_out_to_f32.push_back(a[0]); o.m_out_to_f32.push_back(a[1]); return true; } },
	{ { "-reader_fuzz", "-reader_fuzz_kv", "-unpacker_fuzz" }, 2, UNPACK_OPT {
		o.m_fuzz = true;
		o.m_fuzz_kv = opt_match(pOpt, "-reader_fuzz_kv");
		o.m_fuzz_unpacker = opt_match(pOpt, "-unpacker_fuzz");
		int s = 0, n = 0;
		if (!parse_opt_int(pOpt, a[0], 0, INT32_MAX, s, err) || !parse_opt_int(pOpt, a[1], 0, INT32_MAX, n, err))
			return false;
		o.m_fuzz_seed = (uint32_t)s;
		o.m_fuzz_iters = (uint32_t)n;
		return true; } },
};

#undef UNPACK_OPT
#undef UNPACK_UNUSED

// @listfile expansion: one filename per line (read_text_file_lines(), shared with basisu and basisu_pack: a UTF-8 BOM is skipped,
// LF/CRLF, leading/trailing whitespace incl. tabs trimmed, blank lines skipped; listing_file_text_to_utf8(): UTF-16 with a BOM converted;
// UTF-32, BOM-less UTF-16 (NUL bytes) and invalid UTF-8 rejected with a message; U3 review S5).
static bool cli_load_listing_file(const std::string& f, basisu::vector<std::string>& filenames, bool quiet)
{
	const std::string filename(f.c_str() + 1);
	basisu::vector<std::string> lines;
	std::string err;
	if (!read_text_file_lines(filename.c_str(), lines, &err))
	{
		if (err == cReadTextFileOpenError)
			error_printf("Failed opening listing file: \"%s\"\n", filename.c_str());
		else if (err == cReadTextFileReadError)
			error_printf("Failed reading from listing file: \"%s\"\n", filename.c_str());
		else
			error_printf("Listing file \"%s\" %s\n", filename.c_str(), err.c_str());
		return false;
	}
	for (uint32_t i = 0; i < lines.size(); i++)
		filenames.push_back(lines[i]);
	if (!quiet)
		printf("Successfully read %u filename(s) from listing file \"%s\"\n", lines.size_u32(), filename.c_str());
	return true;
}

// Returns 1 on success, 0 on error (printed), -1 if the tool should exit successfully now (-help, -version).
static int parse_unpack_cli(int argc, const char** argv, unpack_cli_options& o)
{
	for (int i = 1; i < argc; )
	{
		const char* pArg = argv[i];
		if (opt_match(pArg, "-help_all") || opt_match(pArg, "-help-all"))
		{
			print_usage_all();
			return -1;
		}
		if (opt_match(pArg, "-help") || opt_match(pArg, "-h") || (strcmp(pArg, "-?") == 0))
		{
			if ((i + 1 < argc) && is_help_topic_token(argv[i + 1]))
			{
				if (!handle_help_topic(argv[i + 1]))
					return 0;
			}
			else
			{
				print_usage_short();
			}
			return -1;
		}
		if (opt_match(pArg, "-version"))
			return -1;

		if (pArg[0] != '-')
		{
			// A positional input (or @listfile), so shell globbing works.
			o.m_inputs.push_back(pArg);
			o.m_input_positional.push_back(1);
			i++;
			continue;
		}

		const unpack_opt_def* pDef = nullptr;
		for (const unpack_opt_def& def : g_unpack_opts)
		{
			for (const char* pName : def.m_names)
				if (pName && opt_match(pArg, pName))
					pDef = &def;
			if (pDef)
				break;
		}
		if (!pDef)
		{
			error_printf("Unrecognized command line option: %s\n", pArg);
			return 0;
		}
		if ((argc - (i + 1)) < (int)pDef->m_num_args)
		{
			error_printf("Expected %u value(s) to follow %s!\n", pDef->m_num_args, pArg);
			return 0;
		}
		std::string err;
		if (!pDef->m_handler(o, pArg, argv + i + 1, err))
		{
			error_printf("%s\n", err.c_str());
			return 0;
		}
		i += 1 + (int)pDef->m_num_args;
	}

	if (o.m_quiet)
	{
		o.m_verbose = false;
		o.m_debug = false;
	}

	// @listfiles.
	basisu::vector<std::string> names;
	for (uint32_t k = 0; k < o.m_inputs.size(); k++)
	{
		const std::string& n = o.m_inputs[k];
		if (n.size() && (n[0] == '@') && o.m_input_positional[k])
		{
			if (!cli_load_listing_file(n, names, o.m_quiet))
				return 0;
		}
		else
			names.push_back(n);
	}
	o.m_inputs.swap(names);

	// Combinations.
	if (o.m_output_file.size())
	{
		if (o.m_info)
		{
			error_printf("-output_file can't be used with -info (-info writes no images)\n");
			return 0;
		}
		if (o.m_split_alpha)
		{
			error_printf("-output_file names exactly one output image; -split_alpha writes two\n");
			return 0;
		}
		if (!o.m_fuzz && (o.m_inputs.size() != 1))
		{
			error_printf("-output_file needs exactly one input file (%u given); use -output_path for several\n", o.m_inputs.size_u32());
			return 0;
		}
		// A trailing dot means "no extension" (the output type's is added). ".", ".." or a directory ("out/", "out/..") isn't a file name.
		const std::string given = o.m_output_file;
		while (o.m_output_file.size() && (o.m_output_file.back() == '.'))
			o.m_output_file.pop_back();
		if (o.m_output_file.empty() || (o.m_output_file.back() == '/') || (o.m_output_file.back() == '\\'))
		{
			error_printf("-output_file \"%s\" isn't a file name\n", given.c_str());
			return 0;
		}
		// The extension picks the output type of unsigned data unless -png/-exr/-qoi did; a different explicit type is an error.
		const std::string ext = string_get_extension(o.m_output_file);
		unpack_output_type t = unpack_output_type::cAuto;
		if (!strcasecmp(ext.c_str(), "png")) t = unpack_output_type::cPNG;
		else if (!strcasecmp(ext.c_str(), "exr")) t = unpack_output_type::cEXR;
		else if (!strcasecmp(ext.c_str(), "qoi")) t = unpack_output_type::cQOI;
		else if (ext.size())
		{
			error_printf("-output_file \"%s\": the extension must be .png, .exr or .qoi (or none: the output type's is added)\n", o.m_output_file.c_str());
			return 0;
		}
		if ((t != unpack_output_type::cAuto) && (o.m_type != unpack_output_type::cAuto) && (t != o.m_type))
		{
			error_printf("%s and -output_file \"%s\" disagree on the output type\n", o.m_choice[cChoiceType].c_str(), o.m_output_file.c_str());
			return 0;
		}
		if ((t != unpack_output_type::cAuto) && (o.m_type == unpack_output_type::cAuto))
			o.m_type = t;
		// As basisu_pack: -output_file wins over -output_path.
		if (o.m_output_path.size())
			warning_printf("-output_path \"%s\" is ignored because -output_file is given; writing \"%s\" (put the directory in the -output_file path instead)\n",
				o.m_output_path.c_str(), o.m_output_file.c_str());
	}
	if (o.m_split_alpha && (o.m_alpha == 0))
	{
		error_printf("-split_alpha and -no_alpha can't be used together (there's no alpha to split off)\n");
		return 0;
	}
	if (o.m_output_path.size() && o.m_output_file.empty() && !check_output_path_dir(o.m_output_path))
		return 0;
	return 1;
}

// The decode parameters for texture_unpacker. threads > 1: the CLI installed the global transcoder job pool (plan section 11.7).
static unpack_params make_cli_unpack_params(const unpack_cli_options& o, uint32_t threads)
{
	unpack_params p;
	p.m_use_transcoder = !o.m_no_transcoder;
	p.m_astc_srgb_profile = o.m_astc_srgb;
	p.m_astc_hdr = o.m_astc_hdr;
	p.m_decode_flags = o.m_decode_flags | ((threads > 1) ? (uint32_t)basist::cDecodeFlagsAllowJobPool : 0u);
	p.m_transcode_channel0 = o.m_transcode_channel0;
	p.m_transcode_channel1 = o.m_transcode_channel1;
	p.m_apply_map_range = !o.m_no_map_range;
	p.m_max_threads = threads;
	p.m_max_key_value_bytes = o.m_max_kvd_bytes;
	p.m_etcpak_dds_format = o.m_etcpak_dds_format;
	if (o.m_max_decoded_bytes)
		p.m_max_decoded_bytes = o.m_max_decoded_bytes;
	return p;
}

static reader_cli_options make_reader_cli_options(const unpack_cli_options& o, uint32_t threads)
{
	reader_cli_options r;
	r.m_output_path = o.m_output_path;
	r.m_verbose = o.m_verbose;
	r.m_debug = o.m_debug;
	r.m_quiet = o.m_quiet;
	r.m_astc_srgb = o.m_astc_srgb;
	r.m_max_kvd_bytes = o.m_max_kvd_bytes;
	r.m_dump_kvd = o.m_dump_kvd;
	r.m_no_transcoder = o.m_no_transcoder;
	r.m_decode_flags = o.m_decode_flags;
	r.m_transcode_channel0 = o.m_transcode_channel0;
	r.m_transcode_channel1 = o.m_transcode_channel1;
	r.m_no_map_range = o.m_no_map_range;
	r.m_astc_hdr = o.m_astc_hdr;
	r.m_max_threads = threads;
	r.m_etcpak_dds_format = o.m_etcpak_dds_format;
	return r;
}

// -info's "Native format code" line(s): the container's own format code(s), each with its name.
static void print_native_format_code(const texture_unpacker& u)
{
	uint32_t c1 = 0, c2 = 0, c3 = 0;
	u.get_native_format_code(c1, c2, c3);
	switch (u.get_native_format_kind())
	{
	case native_format_kind::cDXGI:
		printf("  Native format code: DXGI_FORMAT %s\n", value_and_name(c1, get_dxgi_format_name(c1)).c_str());
		break;
	case native_format_kind::cD3DFMT:
	{
		const std::string cc = get_fourcc_text(c1);
		if (cc.size())
			printf("  Native format code: DDS FourCC 0x%X (%s)\n", c1, cc.c_str());
		else
			printf("  Native format code: D3DFORMAT %s\n", value_and_name(c1, get_d3dfmt_name(c1)).c_str());
		break;
	}
	case native_format_kind::cDDSMasks:
		printf("  Native format code: DDS pixel format bit masks, %u bits per pixel\n", c1);
		break;
	case native_format_kind::cGL:
		printf("  Native format code: KTX1 glInternalFormat 0x%X (%s)\n", c1, get_gl_internal_format_name(c1) ? get_gl_internal_format_name(c1) : "unknown");
		if (!c2 && !c3)
			printf("    glFormat 0, glType 0 (compressed data)\n");
		else
			printf("    glFormat 0x%X (%s), glType 0x%X (%s)\n", c2, get_gl_format_name(c2) ? get_gl_format_name(c2) : "unknown", c3,
				get_gl_type_name(c3) ? get_gl_type_name(c3) : "unknown");
		break;
	case native_format_kind::cVkFormat:
		printf("  Native format code: vkFormat %s\n", value_and_name(c1, get_vk_format_name(c1)).c_str());
		break;
	case native_format_kind::cASTCFile:
		printf("  Native format code: .astc block size %ux%u\n", c1, c2);
		break;
	case native_format_kind::cPVRPixelFormat:
		if (!c2)
			printf("  Native format code: PVR pixelFormat %s, channelType %s\n", value_and_name(c1, get_pvr_pixel_format_name(c1)).c_str(),
				value_and_name(c3, get_pvr_channel_type_name(c3)).c_str());
		else
			printf("  Native format code: PVR pixelFormat 0x%08X%08X (%s), channelType %s\n", c2, c1, get_pvr_pixel_format_desc(c1, c2).c_str(),
				value_and_name(c3, get_pvr_channel_type_name(c3)).c_str());
		break;
	case native_format_kind::cBasisTexFormat:
		printf("  Native format code: basis_tex_format %u (%s)\n", c1, basist::basis_get_tex_format_name((basist::basis_tex_format)c1));
		break;
	default:
		break;
	}
}

// The container an extension names (cUnknown for any other extension).
static texture_container container_from_ext(const std::string& ext)
{
	static const struct { const char* m_pExt; texture_container m_c; } s_exts[] = { { "dds", texture_container::cDDS }, { "ktx", texture_container::cKTX1 },
		{ "ktx2", texture_container::cKTX2 }, { "astc", texture_container::cASTC }, { "pvr", texture_container::cPVR }, { "basis", texture_container::cBasis } };
	for (const auto& e : s_exts)
		if (!strcasecmp(ext.c_str(), e.m_pExt))
			return e.m_c;
	return texture_container::cUnknown;
}

// The full path of a file that exists (for the "wrote" lines): basisu::get_full_path() (Windows the full path with backslashes, POSIX the real
// path), else (e.g. WASI) the spelling.
static std::string cli_full_path(const std::string& fn)
{
	const std::string full(get_full_path(fn));
	return full.size() ? full : fn;
}

// U3 review S3: an output never overwrites any input (a basisu::file_registry of every input, built before the first is read: file IDs, so hard
// links, case aliases, Windows 8.3 names, junctions and subst drives are caught; a new file can't be an input; where there's no ID, the normalized
// path keys). U3 review S2: a later input never
// silently overwrites an earlier input's output (basisu::file_registry of the outputs written so far, owner = the input's index in o.m_inputs).
static std::string cli_collision_message(const std::string& fn, const std::string& earlier)
{
	return string_format("output \"%s\" would overwrite the output of earlier input \"%s\"; use -output_path or rename one of the inputs", fn.c_str(),
		earlier.c_str());
}

// The selection (-level/-layer/-face) applied to an unpacker's images; error_msg names the file's ranges when nothing matches.
static bool cli_select_images(const texture_unpacker& u, const unpack_cli_options& o, basisu::vector<uint32_t>& sel, std::string& error_msg)
{
	sel.clear();
	uint32_t max_levels = 0;
	for (uint32_t layer = 0; layer < u.get_num_layers(); layer++)
		max_levels = maximum(max_levels, u.get_num_levels(layer));
	if ((o.m_face >= 0) && ((uint32_t)o.m_face >= u.get_num_faces()))
		error_msg = string_format("-face %i: the file has %u face%s", o.m_face, u.get_num_faces(), (u.get_num_faces() == 1) ? "" : "s");
	else if ((o.m_layer >= 0) && ((uint32_t)o.m_layer >= u.get_num_layers()))
		error_msg = string_format("-layer %i: the file has %u layer%s", o.m_layer, u.get_num_layers(), (u.get_num_layers() == 1) ? "" : "s");
	else if ((o.m_level >= 0) && ((uint32_t)o.m_level >= max_levels))
		error_msg = string_format("-level %i: the file has %u mip level%s", o.m_level, max_levels, (max_levels == 1) ? "" : "s");
	if (error_msg.size())
		return false;
	for (uint32_t i = 0; i < u.get_num_images(); i++)
	{
		uint32_t layer = 0, face = 0, level = 0;
		u.get_image_coords(i, layer, face, level);
		if (((o.m_layer < 0) || (layer == (uint32_t)o.m_layer)) && ((o.m_face < 0) || (face == (uint32_t)o.m_face)) && ((o.m_level < 0) || (level == (uint32_t)o.m_level)))
			sel.push_back(i);
	}
	if (sel.empty())
	{
		error_msg = string_format("-layer %i -level %i selects no image (this layer has fewer levels)", o.m_layer, o.m_level);
		return false;
	}
	return true;
}

static const char* const g_face_names[6] = { "+X", "-X", "+Y", "-Y", "+Z", "-Z" };

// -info (plan sections 3.2, 13-17, 25): the dedicated getters, then the key/values, then the metadata list; -verbose adds each selected image's
// size and metadata list; -debug adds the routing notes and the reader's raw structure. Nothing is decoded.
static void print_cli_info(const char* pFilename, texture_unpacker& u, const unpack_cli_options& o, const basisu::vector<uint32_t>& sel)
{
	const texture_unpack_info& info = u.get_info();
	printf("File: \"%s\"\n", pFilename);
	printf("  Container: %s\n", get_texture_container_name(info.m_container));
	printf("  Format: %s", escape_text(info.m_format_name).c_str());
	if (info.m_format != unpack_format::cInvalid)
		printf(" [%s]", (info.m_format == unpack_format::cUncompressed) ? info.m_layout.m_pName : get_unpack_format_name(info.m_format));
	if (info.m_has_basis_tex_format)
		printf(", Basis texture format %s%s", basist::basis_get_tex_format_name(info.m_basis_tex_format), info.m_basis_family ? " (Basis family)" : "");
	printf("\n");
	print_native_format_code(u);
	printf("  Decoder: %s%s\n", get_unpack_route_name(info.m_route), info.m_used_transcoder ? " (transcoder)" : " (basisu_unpack's readers)");

	printf("  Size: %ux%u, %u level%s, %u layer%s%s, %u face%s", info.m_width, info.m_height, info.m_levels, (info.m_levels == 1) ? "" : "s", info.m_layers,
		(info.m_layers == 1) ? "" : "s", info.m_is_array ? " (array)" : "", info.m_faces, (info.m_faces == 1) ? "" : "s");
	if (info.m_is_cubemap)
		printf(" (cubemap: +X -X +Y -Y +Z -Z)");
	if (info.m_is_video)
		printf(", video (%u us per frame)", info.m_us_per_frame);
	printf("\n");
	if (!info.m_uniform)
	{
		printf("  Layers differ in size:\n");
		for (uint32_t layer = 0; layer < u.get_num_layers(); layer++)
		{
			uint32_t w = 0, h = 0;
			u.get_image_size(layer, 0, w, h);
			printf("    layer %u: %ux%u, %u level%s\n", layer, w, h, u.get_num_levels(layer), (u.get_num_levels(layer) == 1) ? "" : "s");
		}
	}
	printf("  Colorspace label: %s%s\n", info.m_hdr ? "linear (HDR)" : (info.m_srgb ? "sRGB" : "linear"),
		!info.m_srgb_is_guess ? "" : ((info.m_container == texture_container::cASTC) ? " (a guess: .astc files have no label)" : " (a guess: DX9 DDS files can't say)"));
	// Where info.m_alpha comes from (see its comment in basisu_tex_unpack.h). m_native_kind cBasisTexFormat: a .basis file, or a KTX2 file
	// only ktx2_transcoder reads (m_native_code is the basis_tex_format). There: plain ASTC HDR in KTX2 is always no, only a hint (the format
	// can store alpha); the other HDR formats are always no (no alpha by design); standard ASTC LDR is the DFD's channel id; the Basis
	// families are the file's own alpha flag; standard BC is ktx2_transcoder's per-vkFormat value (the format's capability). Every other
	// file (texture_file_reader's formats, including KTX2 files it reads): the format's capability.
	const bool transcoder_path = (info.m_native_kind == native_format_kind::cBasisTexFormat);
	const bool ktx2_transcoder_path = transcoder_path && (info.m_container == texture_container::cKTX2);
	const basist::basis_tex_format alpha_fmt = (basist::basis_tex_format)info.m_native_code;
	const char* pAlpha_src;
	if (ktx2_transcoder_path && (basist::basis_tex_format_is_std_astc_hdr(alpha_fmt) || (alpha_fmt == basist::basis_tex_format::cASTC_HDR_6x6)))
		pAlpha_src = "only a hint: ASTC HDR can store alpha";
	else if (transcoder_path && info.m_hdr && !info.m_alpha)
		pAlpha_src = "HDR has no alpha";
	else if (ktx2_transcoder_path && basist::basis_tex_format_is_astc_ldr(alpha_fmt))
		pAlpha_src = "file's DFD alpha channel";
	else if (transcoder_path && info.m_basis_family)
		pAlpha_src = "file's alpha flag";
	else
		pAlpha_src = info.m_alpha ? "format can store alpha" : "format can't store alpha";
	printf("  HDR: %s, alpha: %s (%s), premultiplied: %s, Y flipped (.basis): %s\n", yes_no(info.m_hdr), yes_no(info.m_alpha), pAlpha_src,
		yes_no(info.m_premultiplied), yes_no(info.m_y_flipped));
	if (info.m_astc_hdr >= 0)
		printf("  ASTC decode profile: %s, %llu invalid blocks\n", info.m_astc_hdr ? "HDR" : (info.m_astc_srgb ? "LDR sRGB8" : "LDR linear"),
			(unsigned long long)info.m_astc_invalid_blocks);
	// (cDecodeFlagsAllowJobPool, which the CLI adds when it has threads, isn't a property of the decode: left out.)
	if (info.m_used_transcoder)
		printf("  Transcoder decode flags: %s\n", get_decode_flags_desc(info.m_decode_flags & ~(uint32_t)basist::cDecodeFlagsAllowJobPool).c_str());
	const texture_color_info& c = info.m_color;
	if (c.m_has_dfd)
	{
		// Khronos Data Format names (KHR_DF_MODEL_*, KHR_DF_PRIMARIES_*, KHR_DF_TRANSFER_*, KHR_DF_FLAG_*).
		printf("  DFD: colorModel %s, colorPrimaries %s,\n", value_and_name(c.m_dfd_color_model, get_ktx2_dfd_color_model_name(c.m_dfd_color_model)).c_str(),
			value_and_name(c.m_dfd_color_primaries, get_ktx2_dfd_primaries_name(c.m_dfd_color_primaries)).c_str());
		printf("    transferFunction %s, flags 0x%X (%s)\n", value_and_name(c.m_dfd_transfer_function, get_ktx2_dfd_transfer_name(c.m_dfd_transfer_function)).c_str(),
			c.m_dfd_flags, get_ktx2_dfd_flags_desc(c.m_dfd_flags).c_str());
	}
	if (c.m_dds_alpha_mode >= 0)
		printf("  DDS alpha mode: %s\n", value_and_name((uint32_t)c.m_dds_alpha_mode, get_dds_alpha_mode_name((uint32_t)c.m_dds_alpha_mode)).c_str());
	if (info.m_container == texture_container::cPVR)
		printf("  PVR colorSpace: %s\n", value_and_name(c.m_pvr_color_space, get_pvr_color_space_name(c.m_pvr_color_space)).c_str());
	if (c.m_has_map_range)
		printf("  KTXmapRange: scale %.9g, offset %.9g (%s)\n", c.m_map_range_scale, c.m_map_range_offset, o.m_no_map_range ? "not applied: -no_map_range" : "applied to RGB");
	if (c.m_has_ldr_upconversion)
		printf("  LDR upconversion: multiplier %g, sRGB to linear %s\n", c.m_ldr_upconversion_multiplier, yes_no(c.m_ldr_upconversion_srgb_to_linear));
	if (c.m_has_deblock_filter_id)
		printf("  DeblockFilterID: present\n");
	if (c.m_orientation.size())
		printf("  Orientation: %s\n", escape_text(c.m_orientation).c_str());
	if (c.m_swizzle.size())
		printf("  Swizzle: %s\n", escape_text(c.m_swizzle).c_str());

	print_key_values(u, "  ");
	printf("  Metadata (%u item%s):\n", u.get_metadata().get_count(), (u.get_metadata().get_count() == 1) ? "" : "s");
	print_metadata_list(u.get_metadata(), "    ");

	if (o.m_verbose)
	{
		for (uint32_t i : sel)
		{
			uint32_t layer = 0, face = 0, level = 0, w = 0, h = 0;
			u.get_image_coords(i, layer, face, level);
			u.get_image_size(layer, level, w, h);
			printf("  image layer %u face %u%s%s level %u: %ux%u\n", layer, face, info.m_is_cubemap ? " " : "", info.m_is_cubemap ? g_face_names[face % 6] : "", level, w, h);
			print_metadata_list(u.get_image_metadata(layer, face, level), "    ");
		}
	}

	if (o.m_debug)
	{
		print_unpacker_notes(u);
		if (u.get_reader())
		{
			printf("  Structure (%u entries):\n", u.get_reader()->get_structure().size_u32());
			for (const texture_file_struct_note& n : u.get_reader()->get_structure())
				printf("    [%llu, +%llu] %s%s%s\n", (unsigned long long)n.m_offset, (unsigned long long)n.m_size, escape_text(n.m_what).c_str(),
					n.m_detail.size() ? ": " : "", escape_text(n.m_detail).c_str());
		}
	}
}

// One selected image: its decode, outputs and result.
struct cli_image_job
{
	uint32_t m_layer = 0, m_face = 0, m_level = 0;
	unpacked_image m_img;			// freed once the outputs are written (the fields below keep what the summary needs)
	uint32_t m_width = 0, m_height = 0, m_invalid_blocks = 0;
	unpacked_kind m_kind = unpacked_kind::cLDR8;
	bool m_snorm = false, m_signed_hdr = false, m_hdr = false;
	unpack_save_options m_opts;
	unpack_save_result m_res;
	basisu::vector<std::string> m_files;
	basisu::vector<std::string> m_file_types;
	basisu::vector<std::string> m_file_details;	// e.g. "RGBA, 8-bit": the channels and sample type, for the "wrote" lines
	std::string m_err;
	bool m_ok = false;
};

static const char* cli_output_type_name(const unpack_output& out, const unpack_save_result& res)
{
	if (out.m_exr)
		return out.m_exr_float32 ? "EXR float" : "EXR";
	if (out.m_qoi)
		return "QOI";
	return (res.m_png_bits == 16) ? "PNG16" : "PNG";
}

// An output's channels and sample type, e.g. "RGBA, 8-bit" or "RGB, half float". A split "_a" output is the alpha (QOI: replicated to RGB).
static std::string cli_output_details(const unpack_output& out, const unpack_save_result& res)
{
	static const char* const s_chans[5] = { "?", "gray", "gray+alpha", "RGB", "RGBA" };
	const bool alpha_only = (out.m_suffix == "_a");
	if (out.m_exr)
		return string_format("%s, %s", alpha_only ? "alpha" : s_chans[minimum<uint32_t>(out.m_exr_chans, 4)], out.m_exr_float32 ? "32-bit float" : "half float");
	if (out.m_qoi)
		return string_format("%s, 8-bit", alpha_only ? "alpha as RGB" : s_chans[minimum<uint32_t>(res.m_num_chans, 4)]);
	return string_format("%s, %u-bit", alpha_only ? "alpha" : s_chans[minimum<uint32_t>(res.m_num_chans, 4)], res.m_png_bits ? res.m_png_bits : 8);
}

// Builds and writes one image's outputs, then frees the decoded image. Thread safe: each job writes its own files; the registry (earlier inputs'
// outputs) is only read here.
static void cli_write_image_impl(cli_image_job& job, const std::string& base, const file_registry& inputs, const unpack_cli_options& o, const file_registry& reg);
static void cli_write_image(cli_image_job& job, const std::string& base, const file_registry& inputs, const unpack_cli_options& o, const file_registry& reg)
{
	job.m_width = job.m_img.m_width;
	job.m_height = job.m_img.m_height;
	job.m_invalid_blocks = job.m_img.m_num_invalid_blocks;
	job.m_kind = job.m_img.m_kind;
	job.m_snorm = job.m_img.m_snorm;
	job.m_signed_hdr = job.m_img.m_signed_hdr;
	job.m_hdr = job.m_img.m_hdr;
	cli_write_image_impl(job, base, inputs, o, reg);
	job.m_img.clear();
}

static void cli_write_image_impl(cli_image_job& job, const std::string& base, const file_registry& inputs, const unpack_cli_options& o, const file_registry& reg)
{
	basisu::vector<unpack_output> outputs;
	if (!build_unpacked_outputs(job.m_img, job.m_opts, outputs, &job.m_res, job.m_err))
		return;
	for (uint32_t i = 0; i < outputs.size(); i++)
	{
		unpack_output& out = outputs[i];
		const char* pExt = get_unpack_output_ext(out);
		std::string fn;
		if (o.m_output_file.size())
		{
			fn = o.m_output_file;
			const std::string ext = string_get_extension(fn);
			if (ext.empty())
				fn += pExt;
			else if (strcasecmp(ext.c_str(), pExt + 1) != 0)
			{
				job.m_err = string_format("-output_file \"%s\": this image's output is %s (%s); use a %s name%s", o.m_output_file.c_str(), pExt + 1,
					job.m_img.is_declared_signed() ? "signed data: -signed_out picks its type" : "pick another with -png, -exr or -qoi", pExt,
					job.m_img.is_declared_signed() ? " or -signed_out" : "");
				return;
			}
		}
		else
			fn = string_format("%s_unpacked_level_%u_face_%u_layer_%04u%s%s", base.c_str(), job.m_level, job.m_face, job.m_layer, out.m_suffix.c_str(), pExt);

		if (!check_output_not_input(fn, inputs, o.m_inputs, &job.m_err))
			return;
		const int earlier = reg.find(fn);
		if (earlier >= 0)
		{
			job.m_err = cli_collision_message(fn, o.m_inputs[earlier]);
			return;
		}
		const bool ok = out.m_exr ? write_exr(fn.c_str(), out.m_exr_image, out.m_exr_chans, out.m_exr_float32 ? WRITE_EXR_STORE_FLOATS : 0) :
			write_vec_to_file(fn.c_str(), out.m_data);
		if (!ok)
		{
			job.m_err = string_format("failed writing \"%s\"", fn.c_str());
			return;
		}
		job.m_files.push_back(fn);
		job.m_file_types.push_back(cli_output_type_name(out, job.m_res));
		job.m_file_details.push_back(cli_output_details(out, job.m_res));
		out.m_data.clear();
		out.m_exr_image.clear();
	}
	job.m_ok = true;
}

// The KTXswizzle key's 4 letters if they're a valid swizzle (r g b a 0 1), else empty.
static std::string cli_valid_file_swizzle(const std::string& s)
{
	if (s.size() != 4)
		return std::string();
	for (char c : s)
		if (!((c == 'r') || (c == 'g') || (c == 'b') || (c == 'a') || (c == '0') || (c == '1')))
			return std::string();
	return s;
}

// -dump_kvd with the collision and input checks; the names go into the registry.
static bool cli_dump_kvd(const texture_unpacker& u, const std::string& base, const file_registry& inputs, int input_index, const unpack_cli_options& o, file_registry& reg)
{
	basisu::vector<std::string> written;
	bool refused = false;		// the check refused a file: every name in written was written (otherwise the last one's write may have failed)
	const std::function<bool(const std::string&, std::string&)> check = [&](const std::string& f, std::string& err) -> bool
	{
		if (!check_output_not_input(f, inputs, o.m_inputs, &err))
		{
			refused = true;
			return false;
		}
		const int earlier = reg.find(f);
		if (earlier >= 0)
		{
			err = cli_collision_message(f, o.m_inputs[earlier]);
			refused = true;
			return false;
		}
		written.push_back(f);
		return true;
	};
	// (Its own "Wrote" lines would give the relative names: printed here instead, with each file's full path.)
	const bool ok = dump_key_values(u, base, true, &check);
	for (uint32_t i = 0; i < written.size(); i++)
	{
		// written[i] is key i's file. Unless the dump succeeded or a later file was refused, the last one's write failed (dump_key_values
		// printed the error): it's neither listed nor registered.
		if (!ok && !refused && ((i + 1) == written.size()))
			break;
		reg.add(written[i], input_index);
		if (!o.m_quiet)
			printf("  wrote %s (key/value \"%s\", %u bytes)\n", cli_full_path(written[i]).c_str(), escape_text(u.get_key_value(i).m_pKey).c_str(),
				u.get_key_value(i).m_value_size);
	}
	return ok;
}

// Per-run counters accumulated across unpacked inputs for batch-safe warnings.
struct cli_run_stats
{
	uint32_t m_exr_files_written = 0;
	bool m_any_etc1s_unpacked = false;
};

// Decodes one input and writes its images (or prints -info). Returns false when the input failed.
static bool cli_process_input(const std::string& fn, int input_index, const unpack_cli_options& o, uint32_t threads, job_pool* pPool, const file_registry& inputs, file_registry& reg, cli_run_stats& run_stats)
{
	interval_timer tm;
	tm.start();
	const char* pFn = fn.c_str();

	uint8_vec data;
	if (!read_file_to_vec(pFn, data))
	{
		error_printf("Failed reading \"%s\"\n", pFn);
		return false;
	}

	// Extension vs magic (plan section 1.1): the magic number decides.
	const texture_container magic = detect_texture_container(data.data(), data.size());
	const std::string ext = string_get_extension(fn);
	const texture_container ext_c = container_from_ext(ext);
	if ((magic != texture_container::cUnknown) && (ext_c != texture_container::cUnknown) && (ext_c != magic))
		warning_printf("\"%s\": the extension says %s but the file is %s; reading it as %s\n", pFn, get_texture_container_name(ext_c),
			get_texture_container_name(magic), get_texture_container_name(magic));

	texture_unpacker u;
	std::string err;
	const bool init_ok = u.init(std::move(data), make_cli_unpack_params(o, threads), err);
	print_workaround_warnings(u);
	if (!init_ok)
	{
		if (o.m_debug)
			print_unpacker_notes(u);
		// Every early failure return prints the library's other warnings (one may explain the failure).
		print_other_warnings(u);
		error_printf("\"%s\": %s\n", pFn, err.c_str());
		return false;
	}
	const texture_unpack_info& info = u.get_info();

	basisu::vector<uint32_t> sel;
	if (!cli_select_images(u, o, sel, err))
	{
		print_other_warnings(u);
		error_printf("\"%s\": %s\n", pFn, err.c_str());
		return false;
	}

	// Output base: -output_path (or -output_file's directory, for -dump_kvd) + the input's name without its extension.
	std::string name, base;
	string_split_path(pFn, nullptr, nullptr, &name, nullptr);
	base = name;
	if (o.m_output_file.size())
	{
		std::string drive, dir;
		string_split_path(o.m_output_file.c_str(), &drive, &dir, nullptr, nullptr);
		if ((drive + dir).size())
			string_combine_path(base, (drive + dir).c_str(), name.c_str());
	}
	else if (o.m_output_path.size())
		string_combine_path(base, o.m_output_path.c_str(), name.c_str());

	if (o.m_info)
	{
		if (!o.m_quiet)
			print_cli_info(pFn, u, o, sel);
		print_other_warnings(u);
		return !o.m_dump_kvd || cli_dump_kvd(u, base, inputs, input_index, o, reg);
	}

	if (o.m_output_file.size() && (sel.size() != 1))
	{
		print_other_warnings(u);
		error_printf("\"%s\": -output_file needs exactly one output image; this file has %u selected (pick one with -level, -layer and -face)\n", pFn, sel.size_u32());
		return false;
	}
	// -dump_kvd (unpack mode): written with the images, after every selected image decoded, so a decode failure writes nothing.
	auto dump_kvd_before_writes = [&]() -> bool
	{
		if (o.m_dump_kvd && !cli_dump_kvd(u, base, inputs, input_index, o, reg))
		{
			print_other_warnings(u);
			return false;
		}
		return true;
	};

	// Options that don't apply to this file (plan section 3.4; the library warns about the ASTC options itself), and the notes.
	const texture_color_info& ci = info.m_color;
	const std::string file_swizzle = cli_valid_file_swizzle(ci.m_swizzle);
	const bool flip_y_orient = (ci.m_orientation.size() >= 2) && (ci.m_orientation[1] == 'u');
	const bool flip_x_orient = (ci.m_orientation.size() >= 1) && (ci.m_orientation[0] == 'l');
	const bool astc_ldr_like = (info.m_astc_hdr == 0) || (info.m_has_basis_tex_format && (basist::basis_tex_format_is_xuastc_ldr(info.m_basis_tex_format) ||
		basist::basis_tex_format_is_astc_ldr(info.m_basis_tex_format)));
	// Warnings print even with -quiet; the notes are status output.
	{
		if (o.m_no_map_range && !ci.m_has_map_range)
			warning_printf("-no_map_range doesn't apply to \"%s\" (no KTXmapRange)\n", pFn);
		if (o.m_apply_orientation && !flip_x_orient && !flip_y_orient && !info.m_y_flipped)
			warning_printf("-apply_orientation doesn't apply to \"%s\" (%s)\n", pFn, ci.m_orientation.size() ? "its orientation is the default" : "no orientation or Y flip");
		if (o.m_apply_swizzle && file_swizzle.empty())
			warning_printf("-apply_swizzle doesn't apply to \"%s\" (%s)\n", pFn, ci.m_swizzle.size() ? "its KTXswizzle isn't a valid swizzle" : "no KTXswizzle");
		if ((o.m_decode_flags & (basist::cDecodeFlagsNoDeblockFiltering | basist::cDecodeFlagsForceDeblockFiltering)) && !astc_ldr_like)
			warning_printf("%s doesn't apply to \"%s\" (only ASTC LDR and XUASTC LDR are deblocked)\n", o.m_choice[cChoiceDeblock].c_str(), pFn);
		if (o.m_etcpak_dds_format != unpack_format::cInvalid)
		{
			bool etcpak = false;
			for (const std::string& w : u.get_warnings())
				etcpak = etcpak || (w.find("from etcpak") != std::string::npos);
			if (!etcpak)
				warning_printf("-etcpak_dds_format doesn't apply to \"%s\" (not an etcpak ETC DDS file)\n", pFn);
		}
	}
	if (!o.m_quiet)
	{
		if (flip_x_orient || flip_y_orient)
			printf("Note: KTXorientation \"%s\" %s\n", ci.m_orientation.c_str(), o.m_apply_orientation ? "applied" : "not applied (use -apply_orientation)");
		if (info.m_y_flipped)
			printf("Note: the .basis file is Y flipped; %s\n", o.m_apply_orientation ? "flipped back" : "not applied (use -apply_orientation)");
		if (file_swizzle.size() && (file_swizzle != "rgba"))
			printf("Note: KTXswizzle \"%s\" %s\n", file_swizzle.c_str(), o.m_apply_swizzle ? "applied" : "not applied (use -apply_swizzle)");
		if (info.m_premultiplied)
			printf("Note: premultiplied alpha (written as stored)\n");
		if (ci.m_has_map_range && !o.m_no_map_range && ((ci.m_map_range_scale != 1.0f) || (ci.m_map_range_offset != 0.0f)))
			printf("Note: KTXmapRange applied to RGB (scale %.9g, offset %.9g)\n", ci.m_map_range_scale, ci.m_map_range_offset);
	}

	// Save options shared by every image.
	unpack_save_options so;
	so.m_type = o.m_type;
	so.m_signed_out = o.m_signed_out;
	so.m_alpha = o.m_alpha;
	so.m_split_alpha = o.m_split_alpha;
	so.m_png_bits = o.m_png8 ? 8 : 0;
	so.m_exr_float = o.m_exr_float;
	so.m_tag_colorspace = o.m_tag_colorspace;
	so.m_colorspace_override = o.m_colorspace_override;
	const std::string out_sw = o.m_out_swizzle.size() ? o.m_out_swizzle : std::string("rgba");
	for (uint32_t i = 0; i < 4; i++)
	{
		// -out_swizzle applies on top of the KTXswizzle key (when applied): its letters pick from the key's result.
		char c = out_sw[i];
		if (o.m_apply_swizzle && file_swizzle.size() && (c != '0') && (c != '1'))
			c = file_swizzle[(c == 'r') ? 0 : ((c == 'g') ? 1 : ((c == 'b') ? 2 : 3))];
		so.m_swizzle[i] = c;
	}
	so.m_y_flip = o.m_y_flip ^ (o.m_apply_orientation && (flip_y_orient ^ info.m_y_flipped));
	so.m_x_flip = o.m_apply_orientation && flip_x_orient;

	// Decode and write in batches that fit the memory budget (U3 review S1): a first pass decodes every image (nothing is written if any fails),
	// then each batch is decoded, written (in parallel when there are threads) and freed before the next. When everything is selected and fits
	// in half the budget (the decoded images plus their encoded copies), one unpack_all() call decodes it (in parallel on the reader route).
	// Outputs don't depend on the batching or the thread count.
	// What's left of the budget after the file's own memory (reader bookkeeping, decompressed levels, the rewrap): the same figure unpack_all()
	// and unpack() check against.
	const uint64_t budget_total = u.get_params().m_max_decoded_bytes, resident = u.get_memory_used();
	const uint64_t budget = (budget_total > resident) ? (budget_total - resident) : 0;
	basisu::vector<uint64_t> est(sel.size());
	uint64_t total_est = 0;
	for (uint32_t i = 0; i < sel.size(); i++)
	{
		uint32_t layer = 0, face = 0, level = 0, w = 0, h = 0;
		u.get_image_coords(sel[i], layer, face, level);
		u.get_image_size(layer, level, w, h);
		est[i] = (uint64_t)w * h * 16;		// the largest decoded kind (RGBA float)
		total_est += est[i];
	}
	const bool one_shot = (sel.size() == u.get_num_images()) && (total_est <= budget / 2);
	basisu::vector<cli_image_job> jobs(sel.size());
	for (uint32_t i = 0; i < sel.size(); i++)
		u.get_image_coords(sel[i], jobs[i].m_layer, jobs[i].m_face, jobs[i].m_level);

	auto setup = [&](cli_image_job& j)
	{
		j.m_opts = so;
		// The colorspace hint: the file's label; HDR/float data is linear by definition. A guessed label (DX9 DDS) is unknown: not tagged
		// (plan section 24), unless -out_srgb/-out_linear says.
		j.m_opts.m_colorspace_hint = (j.m_img.m_hdr && !j.m_img.is_declared_signed()) ? 0 : (info.m_srgb_is_guess ? -1 : (info.m_srgb ? 1 : 0));
	};
	auto write_batch = [&](uint32_t first, uint32_t count)
	{
		if (pPool && (count > 1))
		{
			for (uint32_t i = first; i < first + count; i++)
			{
				cli_image_job* pJ = &jobs[i];
				pPool->add_job([pJ, &base, &inputs, &o, &reg]() { cli_write_image(*pJ, base, inputs, o, reg); });
			}
			pPool->wait_for_all();
		}
		else
		{
			for (uint32_t i = first; i < first + count; i++)
				cli_write_image(jobs[i], base, inputs, o, reg);
		}
		// This batch's files join the registry (not while its own jobs run: an input's names never collide with each other).
		for (uint32_t i = first; i < first + count; i++)
			for (const std::string& f : jobs[i].m_files)
				reg.add(f, input_index);
	};

	uint32_t num_batches = 0;
	double decode_secs = 0.0;
	std::string decode_error;		// a decode failure in the batch path's second pass (the first pass decoded every image): unexpected
	uint32_t decoded_ok = 0;
	if (one_shot)
	{
		interval_timer dtm;
		dtm.start();
		basisu::vector<unpacked_subresource> all;
		if (!u.unpack_all(all, err))
		{
			if (o.m_debug)
				print_unpacker_notes(u);
			print_other_warnings(u);
			error_printf("\"%s\": %s\n", pFn, err.c_str());
			return false;
		}
		decode_secs += dtm.get_elapsed_secs();
		for (uint32_t i = 0; i < all.size(); i++)
		{
			jobs[i].m_img = std::move(all[i].m_image);
			setup(jobs[i]);
		}
		all.clear();
		// -split_alpha is decided per file: when any image has alpha to write, every image gets its _a output.
		if (so.m_split_alpha && (so.m_alpha < 0))
		{
			bool any = false;
			for (uint32_t i = 0; (i < jobs.size()) && !any; i++)
				any = unpacked_image_has_alpha_to_write(jobs[i].m_img, jobs[i].m_opts);
			for (cli_image_job& j : jobs)
				j.m_opts.m_split_alpha_file = any;
		}
		if (!dump_kvd_before_writes())
			return false;
		write_batch(0, jobs.size_u32());
		num_batches = 1;
		decoded_ok = jobs.size_u32();
	}
	else
	{
		// No partial output on error, and -split_alpha decided per file: a first pass decodes every selected image, one at a time, before anything
		// is written. A decode failure there is the file's error (nothing written). The pass also finds whether any image has alpha to write
		// (-split_alpha with the default alpha policy: then every image gets its _a output). When the whole selection fits in one batch (the batch
		// rule below: max_batch_images, half the budget, or a single image) the pass keeps every image and they're written from it: decoded once.
		// Otherwise it keeps none (holding some while decoding the rest could go over the budget), so each image is decoded again by its batch.
		const uint32_t max_batch_images = maximum<uint32_t>(threads * 2, 1);
		const bool keep_all = (jobs.size() <= max_batch_images) && ((jobs.size() == 1) || (total_est <= budget / 2));
		const bool split_check = so.m_split_alpha && (so.m_alpha < 0);
		{
			interval_timer dtm;
			dtm.start();
			unpacked_image tmp;
			for (uint32_t i = 0; i < jobs.size(); i++)
			{
				unpacked_image& img = keep_all ? jobs[i].m_img : tmp;
				if (!u.unpack(jobs[i].m_layer, jobs[i].m_face, jobs[i].m_level, img, err))
				{
					// (The library's message names the image.) Nothing has been written.
					for (uint32_t k = 0; k < i; k++)
						jobs[k].m_img.clear();
					if (o.m_debug)
						print_unpacker_notes(u);
					print_other_warnings(u);
					error_printf("\"%s\": %s\n", pFn, err.c_str());
					return false;
				}
				if (split_check && !so.m_split_alpha_file && unpacked_image_has_alpha_to_write(img, so))
					so.m_split_alpha_file = true;
			}
			tmp.clear();
			decode_secs += dtm.get_elapsed_secs();
		}
		if (!dump_kvd_before_writes())
			return false;

		if (keep_all)
		{
			for (cli_image_job& j : jobs)
				setup(j);
			write_batch(0, jobs.size_u32());
			decoded_ok = jobs.size_u32();
			num_batches = 1;
		}
		for (uint32_t first = keep_all ? jobs.size_u32() : 0; (first < jobs.size()) && decode_error.empty(); )
		{
			uint32_t count = 0;
			uint64_t bytes = 0;
			while ((first + count < jobs.size()) && (count < max_batch_images) && (!count || ((bytes + est[first + count]) <= budget / 2)))
				bytes += est[first + count++];
			interval_timer dtm;
			dtm.start();
			for (uint32_t i = first; i < first + count; i++)
			{
				cli_image_job& j = jobs[i];
				if (!u.unpack(j.m_layer, j.m_face, j.m_level, j.m_img, err))
				{
					// The first pass decoded this image, so this shouldn't happen; the realistic trigger is a non-deterministic allocation
					// failure. (The library's message names the image.) This batch's images before it are still written; the rest are skipped.
					decode_error = err;
					j.m_img.clear();
					count = i - first;
					break;
				}
				setup(j);
			}
			decode_secs += dtm.get_elapsed_secs();
			write_batch(first, count);
			decoded_ok = first + count;
			first += count;
			num_batches++;
		}
	}

	// Results, in image order.
	bool ok = true;
	uint32_t invalid = 0;
	bool clamped = false, mapped = false, srgb_chunk = false, reduced = false, any_signed = false;
	uint64_t signed_clamped = 0, unflagged_alpha = 0;
	uint32_t unflagged_alpha_images = 0;
	// A reliable "no alpha" indicator: only the Basis families' alpha flag (.basis slice/header alpha flags, Basis-family KTX2 has-alpha). Other
	// formats and containers either can store alpha (ASTC) or have no such flag, so non-opaque decoded alpha there is written without a warning.
	// (The raw flag, not m_alpha: m_alpha is false for the Basis HDR formats by format, whatever their flag says.)
	const bool flagged_opaque = info.m_basis_family && !info.m_basis_alpha_flag;
	float signed_min = 0.0f, signed_max = 0.0f;
	int qoi_cs = -1;
	basisu::vector<std::pair<std::string, uint32_t>> type_counts;
	uint32_t files_written = 0, images_written = 0;
	for (uint32_t ji = 0; ji < decoded_ok; ji++)
	{
		cli_image_job& j = jobs[ji];
		files_written += j.m_files.size_u32();
		invalid += j.m_invalid_blocks;
		if (!j.m_ok)
		{
			error_printf("\"%s\" layer %u face %u level %u: %s\n", pFn, j.m_layer, j.m_face, j.m_level, j.m_err.c_str());
			ok = false;
			continue;
		}
		images_written++;
		clamped = clamped || j.m_res.m_clamped;
		mapped = mapped || j.m_res.m_signed_mapped;
		srgb_chunk = srgb_chunk || j.m_res.m_srgb_chunk;
		reduced = reduced || j.m_res.m_reduced_to_8bit;
		if (flagged_opaque && j.m_res.m_alpha_non_opaque_texels)
		{
			unflagged_alpha += j.m_res.m_alpha_non_opaque_texels;
			unflagged_alpha_images++;
		}
		any_signed = any_signed || j.m_snorm || j.m_signed_hdr;
		if (j.m_res.m_signed_clamped_texels)
		{
			signed_min = signed_clamped ? minimum(signed_min, j.m_res.m_signed_min) : j.m_res.m_signed_min;
			signed_max = signed_clamped ? maximum(signed_max, j.m_res.m_signed_max) : j.m_res.m_signed_max;
			signed_clamped += j.m_res.m_signed_clamped_texels;
		}
		// (Every image of a file shares one colorspace hint, so the last tagged QOI image's byte is the file's. Revisit if hints ever become
		// per image.)
		if (j.m_res.m_qoi && j.m_res.m_tagged)
			qoi_cs = j.m_res.m_qoi_colorspace;
		for (uint32_t f = 0; f < j.m_files.size(); f++)
		{
			if ((j.m_file_types[f] == "EXR") || (j.m_file_types[f] == "EXR float"))
				run_stats.m_exr_files_written++;
			bool found = false;
			for (auto& tc : type_counts)
				if (tc.first == j.m_file_types[f])
				{
					tc.second++;
					found = true;
				}
			if (!found)
				type_counts.push_back(std::make_pair(j.m_file_types[f], 1u));
		}
		if (o.m_verbose)
		{
			// The decoded image's sample type, then each output file (full path) with its type, channels and bits.
			const char* pKind = (j.m_kind == unpacked_kind::cLDR8) ? "8-bit unsigned (LDR8)" : ((j.m_kind == unpacked_kind::cUNorm16) ?
				"16-bit unsigned (UNORM16)" : "float");
			printf("  image layer %u face %u%s%s level %u: %ux%u, decoded as %s%s\n", j.m_layer, j.m_face, info.m_is_cubemap ? " " : "",
				info.m_is_cubemap ? g_face_names[j.m_face % 6] : "", j.m_level, j.m_width, j.m_height, pKind,
				j.m_snorm ? ", signed -1..1 (SNORM)" : (j.m_signed_hdr ? ", signed HDR" : (j.m_hdr ? ", HDR" : "")));
			for (uint32_t f = 0; f < j.m_files.size(); f++)
			{
				printf("    wrote %s (%s, %s", cli_full_path(j.m_files[f]).c_str(), j.m_file_types[f].c_str(), j.m_file_details[f].c_str());
				if (o.m_debug)
				{
					const unpack_save_result& r = j.m_res;
					const bool no_swizzle = !memcmp(j.m_opts.m_swizzle, "rgba", 4);
					printf("; alpha %s, swizzle %.4s%s%s%s", r.m_wrote_alpha ? "written" : "not written", j.m_opts.m_swizzle, no_swizzle ? " (none)" : "",
						j.m_opts.m_y_flip ? ", Y flipped" : "", j.m_opts.m_x_flip ? ", X flipped" : "");
					if (r.m_srgb_chunk)
						printf(", sRGB chunk");
					if (r.m_qoi_colorspace >= 0)
						printf(", QOI colorspace %d (%s)", r.m_qoi_colorspace, r.m_qoi_colorspace ? "all channels linear" : "sRGB, linear alpha");
					if (r.m_signed_mapped)
						printf(", signed x*0.5+0.5");
					if (r.m_clamped)
						printf(", clamped to [0,1]");
				}
				printf(")\n");
			}
		}
	}

	if (o.m_debug)
	{
		print_unpacker_notes(u);
		printf("Decoded %u image%s in %u batch%s (memory budget %llu bytes) in %.3f secs, total %.3f secs\n", jobs.size_u32(), (jobs.size() == 1) ? "" : "s",
			num_batches, (num_batches == 1) ? "" : "es", (unsigned long long)budget_total, decode_secs, tm.get_elapsed_secs());
	}
	// Warnings print even with -quiet (it hides status output only, as basisu_pack's -quiet).
	print_other_warnings(u);
	if (!decode_error.empty())
	{
		if (o.m_debug)
			print_unpacker_notes(u);
		error_printf("\"%s\": %s (%u output file%s of the %u image%s before it written)\n", pFn, decode_error.c_str(), files_written, (files_written == 1) ? "" : "s",
			decoded_ok, (decoded_ok == 1) ? "" : "s");
		return false;
	}
	if (invalid)
		warning_printf("\"%s\": %u invalid block%s (decoded with the invalid-block policy)\n", pFn, invalid, (invalid == 1) ? "" : "s");
	if (clamped)
		warning_printf("\"%s\": float values outside [0, 1] were clamped for 8/16-bit output (use -exr to keep them)\n", pFn);
	if (signed_clamped)
		warning_printf("\"%s\": %llu signed texel%s outside [-1, 1] (values %g to %g) clamped to [-1, 1] before x*0.5+0.5 (use -signed_out exr to keep them)\n",
			pFn, (unsigned long long)signed_clamped, (signed_clamped == 1) ? "" : "s", signed_min, signed_max);
	if (unflagged_alpha)
	{
		// Only ever a warning (the images are written; the exit code doesn't change): e.g. BC7 mode 6 p-bits can decode opaque alpha as 254.
		warning_printf("\"%s\" is flagged opaque (no alpha), but the decoded alpha isn't opaque at %llu pixel%s (in %u of %u image%s); writing it (use "
			"-no_alpha to drop it)\n", pFn, (unsigned long long)unflagged_alpha, (unflagged_alpha == 1) ? "" : "s", unflagged_alpha_images, images_written,
			(images_written == 1) ? "" : "s");
	}
	if (info.m_has_basis_tex_format && (info.m_basis_tex_format == basist::basis_tex_format::cETC1S))
		run_stats.m_any_etc1s_unpacked = true;
	if (any_signed)
	{
		if ((o.m_type != unpack_output_type::cAuto) && !o.m_signed_out_set && (o.m_type != unpack_output_type::cEXR))
		{
			const char* pTypeOpt = o.m_choice[cChoiceType].size() ? o.m_choice[cChoiceType].c_str() : ((o.m_type == unpack_output_type::cPNG) ? "-png" : "-qoi");
			warning_printf("%s doesn't apply to \"%s\" (signed data writes EXR by default; use -signed_out png8, png16, or qoi)\n", pTypeOpt, pFn);
		}
		if ((o.m_colorspace_override >= 0) && (o.m_type != unpack_output_type::cEXR) &&
			!((o.m_colorspace_override == 0) && (o.m_type == unpack_output_type::cPNG) && !o.m_tag_colorspace_set))
			warning_printf("%s doesn't apply to \"%s\" (signed data outputs are not colorspace-tagged)\n", o.m_colorspace_override ? "-out_srgb" : "-out_linear", pFn);
	}
	if (!ok)
		return false;
	if (o.m_quiet)
		return true;

	// Summary line (basisu_pack's style): what the file is and what was written.
	std::string what = string_format("%s %s %ux%u", escape_text(info.m_format_name).c_str(),
		any_signed ? (info.m_hdr ? "signed HDR" : "signed") : (info.m_hdr ? "HDR" : (info.m_srgb ? (info.m_srgb_is_guess ? "sRGB (guessed)" : "sRGB") : (info.m_srgb_is_guess ? "linear (guessed)" : "linear"))),
		info.m_width, info.m_height);
	if (info.m_levels > 1)
		what += string_format(", %u levels", info.m_levels);
	if (info.m_is_array || (info.m_layers > 1))
		what += string_format(", %u %s", info.m_layers, info.m_is_video ? "frames" : "layers");
	if (info.m_is_cubemap)
		what += ", cubemap";
	if (!info.m_uniform)
		what += " (layers differ)";
	std::string outs;
	uint32_t total_files = 0;
	for (uint32_t i = 0; i < type_counts.size(); i++)
	{
		outs += string_format("%s%u %s", i ? " + " : "", type_counts[i].second, type_counts[i].first.c_str());
		total_files += type_counts[i].second;
	}
	outs += (total_files == 1) ? " file" : " files";
	std::string extras;
	auto add_extra = [&extras](const std::string& s) { extras += (extras.size() ? "; " : "") + s; };
	if (sel.size() != u.get_num_images())
		add_extra(string_format("%u of %u images selected", sel.size_u32(), u.get_num_images()));
	if (mapped)
		add_extra(signed_clamped ? "x*0.5+0.5, clamped to [-1,1] first" : "x*0.5+0.5");
	if (srgb_chunk)
		add_extra("sRGB chunk");
	if (qoi_cs >= 0)
		add_extra(string_format("QOI colorspace %s", qoi_cs ? "linear" : "sRGB"));
	if (reduced)
		add_extra("16-bit data reduced to 8 bits");
	if (clamped)
		add_extra("clamped to [0,1]");
	printf("%s: %s -> %s%s%s%s\n", pFn, what.c_str(), outs.c_str(), extras.size() ? " (" : "", extras.c_str(), extras.size() ? ")" : "");
	// Every file written, by its full path (-verbose already listed them under each image).
	if (!o.m_verbose)
	{
		for (const cli_image_job& j : jobs)
			for (uint32_t f = 0; f < j.m_files.size(); f++)
				printf("  wrote %s (%ux%u, %s)\n", cli_full_path(j.m_files[f]).c_str(), j.m_width, j.m_height, j.m_file_details[f].c_str());
	}
	return true;
}

// -debug: every setting, one per line, in plain words, with the option that set it ("default" otherwise).
static void print_cli_settings(const unpack_cli_options& o, uint32_t threads)
{
	printf("Settings (the option that set each one, else the default):\n");

	printf(" Inputs and outputs:\n");
	printf("  Input files: %u\n", o.m_inputs.size_u32());
	if (o.m_output_file.size())
		printf("  Output file: \"%s\" (-output_file)\n", o.m_output_file.c_str());
	else
		printf("  Output file names: <input name>_unpacked_level_<L>_face_<F>_layer_<NNNN>.<ext> (default)\n");
	if (o.m_output_path.size())
		printf("  Output directory: \"%s\" (-output_path%s)\n", o.m_output_path.c_str(), o.m_output_file.size() ? ", ignored: -output_file" : "");
	else
		printf("  Output directory: the current directory (default)\n");
	printf("  Action: %s\n", o.m_info ? "describe each file, write no images (-info)" : "unpack the images (default)");
	if ((o.m_level < 0) && (o.m_layer < 0) && (o.m_face < 0))
		printf("  Images: every level, layer and face (default)\n");
	else
	{
		const std::string lv = (o.m_level >= 0) ? string_format("only level %i (-level)", o.m_level) : std::string("every level");
		const std::string ly = (o.m_layer >= 0) ? string_format("only layer %i (-layer)", o.m_layer) : std::string("every layer");
		const std::string fc = (o.m_face >= 0) ? string_format("only face %i %s (-face)", o.m_face, g_face_names[o.m_face % 6]) : std::string("every face");
		printf("  Images: %s, %s, %s\n", lv.c_str(), ly.c_str(), fc.c_str());
	}
	printf("  Key/value dump: %s\n", o.m_dump_kvd ? "yes, one <base>_key<N>.txt file per key (-dump_kvd)" : "no (default)");

	printf(" Output type:\n");
	switch (o.m_type)
	{
	case unpack_output_type::cPNG: printf("  Image type: PNG (-png)\n"); break;
	case unpack_output_type::cEXR: printf("  Image type: EXR (-exr)\n"); break;
	case unpack_output_type::cQOI: printf("  Image type: QOI (-qoi)\n"); break;
	default:
		printf("  Image type: %s\n", o.m_output_file.size() ? "from the -output_file extension" :
			"automatic: 8-bit data PNG, more bits 16-bit PNG, HDR/float EXR (default)");
		break;
	}
	printf("  16-bit PNGs: %s\n", o.m_png8 ? "written as 8-bit (-png8)" : "kept 16-bit (default)");
	printf("  EXR samples: %s\n", (o.m_exr_float == 1) ? "32-bit float (-exr_float)" : ((o.m_exr_float == 0) ? "half (-exr_half)" :
		"half, float for 32-bit float and 16-bit SNORM data (default)"));
	switch (o.m_signed_out)
	{
	case unpack_signed_out::cPNG8: printf("  Signed data: 8-bit PNG, mapped x*0.5+0.5 (-signed_out png8)\n"); break;
	case unpack_signed_out::cPNG16: printf("  Signed data: 16-bit PNG, mapped x*0.5+0.5 (-signed_out png16)\n"); break;
	case unpack_signed_out::cQOI: printf("  Signed data: QOI, mapped x*0.5+0.5 (-signed_out qoi)\n"); break;
	default: printf("  Signed data: EXR, true values (default)\n"); break;
	}

	printf(" Alpha, channels and orientation:\n");
	printf("  Alpha: %s\n", (o.m_alpha == 0) ? "never written (-no_alpha)" : ((o.m_alpha == 1) ? "always written (-force_alpha)" :
		"written if a decoded pixel's alpha isn't opaque, whatever the file says (default)"));
	printf("  Split alpha: %s\n", o.m_split_alpha ? "yes, color and alpha as two images, _rgb and _a (-split_alpha)" : "no (default)");
	if (o.m_out_swizzle.size())
		printf("  Output swizzle: %s (-out_swizzle; letters r g b a, or constants 0 1)\n", o.m_out_swizzle.c_str());
	else
		printf("  Output swizzle: none, rgba (default)\n");
	printf("  File's KTXswizzle key: %s\n", o.m_apply_swizzle ? "applied (-apply_swizzle)" : "reported, not applied (default)");
	printf("  File's orientation: %s\n", o.m_apply_orientation ? "applied (-apply_orientation)" : "reported, not applied (default)");
	printf("  Flip upside down: %s\n", o.m_y_flip ? "yes (-y_flip)" : "no (default)");

	printf(" Colorspace:\n");
	printf("  Colorspace tag in the outputs: %s\n", (o.m_colorspace_override == 1) ? "always sRGB (-out_srgb)" : ((o.m_colorspace_override == 0) ?
		"always linear (-out_linear)" : (o.m_tag_colorspace ? "the file's sRGB/linear label (-tag_colorspace)" : "none (default)")));

	printf(" Decoding:\n");
	printf("  ASTC LDR decode profile: %s\n", (o.m_astc_srgb == 1) ? "sRGB8 (-astc_srgb)" : ((o.m_astc_srgb == 0) ? "linear LDR8 (-astc_linear)" :
		"the file's sRGB/UNORM label; .astc files: linear (default)"));
	printf("  ASTC LDR or HDR: %s\n", (o.m_astc_hdr == 1) ? "HDR (-astc_hdr)" : ((o.m_astc_hdr == 0) ? "LDR (-astc_ldr)" :
		"the file's label; if it has none, any HDR block makes it HDR (default)"));
	printf("  KTXmapRange key: %s\n", o.m_no_map_range ? "not applied (-no_map_range)" : "applied (default)");
	if (o.m_etcpak_dds_format != unpack_format::cInvalid)
		printf("  etcpak DDS codec: %s (-etcpak_dds_format)\n", get_unpack_format_name(o.m_etcpak_dds_format));
	else
		printf("  etcpak DDS codec: from the block size: 8 bytes ETC2 RGB, 16 bytes ETC2 RGBA (default)\n");
	if (o.m_no_transcoder)
		printf("  Transcoder: not used where basisu_unpack's readers can decode the file (-no_transcoder)\n");
	// What texture_unpacker passes to the transcoder (cDecodeFlagsAllowJobPool when this run has threads).
	const uint32_t flags = o.m_decode_flags | ((threads > 1) ? (uint32_t)basist::cDecodeFlagsAllowJobPool : 0u);
	printf("  Transcoder decode flags: %s\n", get_decode_flags_desc(flags).c_str());
	printf("%s", get_decode_flags_lines(flags, "    ").c_str());
	printf("  Transcode channels (-transcode_channels; -1 = auto): %i %i\n", o.m_transcode_channel0, o.m_transcode_channel1);

	printf(" Limits and threads:\n");
	const uint32_t hw = get_num_hardware_threads();
	if (!o.m_multithreading)
		printf("  Threads: 1 (-no_multithreading)\n");
	else if (o.m_max_threads_set)
		printf("  Threads: %u (-max_threads %u; this machine has %u)\n", threads, o.m_max_threads, hw);
	else
		printf("  Threads: %u (all CPU threads, default)\n", threads);
	if (threads > 1)
		printf("  Thread pool: %u threads (this one included), for decoding and for writing the output files\n", threads);
#if BASISU_SUPPORT_SSE
	printf("  SIMD: %s (encoder SSE 4.1: %u, transcoder: %s; %s)\n", g_use_simd_if_available ? "allowed" : "disabled",
		(uint32_t)g_cpu_supports_sse41, basist::basisu_transcoder_get_simd_kind(), o.m_no_simd ? "-no_simd" : "default");
#else
	printf("  SIMD: %s (transcoder: %s; %s)\n", g_use_simd_if_available ? "allowed" : "disabled",
		basist::basisu_transcoder_get_simd_kind(), o.m_no_simd ? "-no_simd" : "default");
#endif
	if (o.m_max_kvd_bytes)
		printf("  Max key/value data: %u bytes (-max_kvd_bytes)\n", o.m_max_kvd_bytes);
	else
		printf("  Max key/value data: %u bytes (default)\n", texture_file_params().m_max_key_value_bytes);
	const uint64_t budget = o.m_max_decoded_bytes ? o.m_max_decoded_bytes : unpack_params().m_max_decoded_bytes;
	printf("  Decoded image memory budget: %llu bytes (%.4g MiB, %s)\n", (unsigned long long)budget, (double)budget / (1024.0 * 1024.0),
		o.m_max_decoded_bytes ? "-dev_max_decoded_bytes" : "default");
}

// Warn about CLI options and option combinations that are silently ignored or contradictory.
// Returns true if -exr_half/-exr_float was already warned at CLI level (so the per-run check won't duplicate it).
static bool warn_ignored_unpack_options(const unpack_cli_options& o, bool any_non_test_devel)
{
	auto append_opt = [](std::string& dst, const char* pName)
	{
		if (!pName || !pName[0])
			return;
		if (dst.size())
			dst += ", ";
		dst += pName;
	};

	// -test alone (no inputs, no other devel commands): run_self_test() ignores all unpack/info/threading/logging flags (only -no_simd applies).
	if (o.m_test && o.m_inputs.empty() && !any_non_test_devel)
	{
		std::string test_ignored;
		if (o.m_info) append_opt(test_ignored, "-info");
		if (o.m_output_path.size()) append_opt(test_ignored, "-output_path");
		if (o.m_level >= 0) append_opt(test_ignored, "-level");
		if (o.m_layer >= 0) append_opt(test_ignored, "-layer");
		if (o.m_face >= 0) append_opt(test_ignored, "-face");
		if (o.m_type != unpack_output_type::cAuto) append_opt(test_ignored, o.m_choice[cChoiceType].size() ? o.m_choice[cChoiceType].c_str() : "-png/-exr/-qoi");
		if (o.m_exr_float >= 0) append_opt(test_ignored, o.m_exr_float ? "-exr_float" : "-exr_half");
		if (o.m_png8) append_opt(test_ignored, "-png8");
		if (o.m_alpha >= 0) append_opt(test_ignored, o.m_alpha ? "-force_alpha" : "-no_alpha");
		if (o.m_split_alpha) append_opt(test_ignored, "-split_alpha");
		if (o.m_out_swizzle.size()) append_opt(test_ignored, "-out_swizzle");
		if (o.m_signed_out_set) append_opt(test_ignored, "-signed_out");
		if (o.m_tag_colorspace) append_opt(test_ignored, (o.m_colorspace_override == 1) ? "-out_srgb" : ((o.m_colorspace_override == 0) ? "-out_linear" : "-tag_colorspace"));
		if (o.m_y_flip) append_opt(test_ignored, "-y_flip");
		if (o.m_apply_orientation) append_opt(test_ignored, "-apply_orientation");
		if (o.m_apply_swizzle) append_opt(test_ignored, "-apply_swizzle");
		if (o.m_astc_srgb >= 0) append_opt(test_ignored, o.m_astc_srgb ? "-astc_srgb" : "-astc_linear");
		if (o.m_astc_hdr >= 0) append_opt(test_ignored, o.m_astc_hdr ? "-astc_hdr" : "-astc_ldr");
		if (o.m_decode_flags) append_opt(test_ignored, "transcode flags");
		if (o.m_transcode_channels_set) append_opt(test_ignored, "-transcode_channels");
		if (o.m_no_map_range) append_opt(test_ignored, "-no_map_range");
		if (o.m_etcpak_dds_format != unpack_format::cInvalid) append_opt(test_ignored, "-etcpak_dds_format");
		if (o.m_max_kvd_bytes_set) append_opt(test_ignored, "-max_kvd_bytes");
		if (o.m_dump_kvd) append_opt(test_ignored, "-dump_kvd");
		if (o.m_max_threads_set) append_opt(test_ignored, "-max_threads");
		if (!o.m_multithreading) append_opt(test_ignored, "-no_multithreading");
		if (o.m_quiet) append_opt(test_ignored, "-quiet");
		if (o.m_verbose_set) append_opt(test_ignored, "-verbose");
		if (o.m_debug_set) append_opt(test_ignored, "-debug");
		if (test_ignored.size())
			warning_printf("Option(s) ignored with -test: %s\n", test_ignored.c_str());
		return true;
	}

	// Emit deferred repeat warnings, skipping options that are themselves ignored in this mode to avoid contradictory messages.
	for (const auto& rw : o.m_repeat_warnings)
	{
		if ((strcmp(rw.first, "-output_path") == 0) && (o.m_output_file.size() || (o.m_info && !o.m_dump_kvd)))
			continue;
		if (o.m_info && ((strcmp(rw.first, "-out_swizzle") == 0) || (strcmp(rw.first, "-signed_out") == 0)))
			continue;
		warning_printf("%s\n", rw.second.c_str());
	}

	if (o.m_max_threads_set && !o.m_multithreading && (o.m_max_threads > 1))
		warning_printf("-max_threads %u is ignored because -no_multithreading is set\n", o.m_max_threads);

	// -info mode: warn about strictly write-only image output options (keeps transcoder flags, -dump_kvd, -level/-layer/-face, etc. silent).
	if (o.m_info && !o.m_inputs.empty() && !o.m_fuzz)
	{
		std::string info_ignored;
		if (o.m_output_path.size() && !o.m_dump_kvd) append_opt(info_ignored, "-output_path");
		if (o.m_type != unpack_output_type::cAuto) append_opt(info_ignored, o.m_choice[cChoiceType].c_str());
		if (o.m_exr_float >= 0) append_opt(info_ignored, o.m_exr_float ? "-exr_float" : "-exr_half");
		if (o.m_png8) append_opt(info_ignored, "-png8");
		if (o.m_alpha >= 0) append_opt(info_ignored, o.m_alpha ? "-force_alpha" : "-no_alpha");
		if (o.m_split_alpha) append_opt(info_ignored, "-split_alpha");
		if (o.m_out_swizzle.size()) append_opt(info_ignored, "-out_swizzle");
		if (o.m_signed_out_set) append_opt(info_ignored, "-signed_out");
		if (o.m_tag_colorspace) append_opt(info_ignored, (o.m_colorspace_override == 1) ? "-out_srgb" : ((o.m_colorspace_override == 0) ? "-out_linear" : "-tag_colorspace"));
		if (o.m_y_flip) append_opt(info_ignored, "-y_flip");
		if (o.m_apply_orientation) append_opt(info_ignored, "-apply_orientation");
		if (o.m_apply_swizzle) append_opt(info_ignored, "-apply_swizzle");
		if (info_ignored.size())
			warning_printf("Option(s) ignored with -info (no images are written): %s\n", info_ignored.c_str());
		return true;
	}

	if (o.m_info || o.m_fuzz || o.m_inputs.empty())
		return false;

	bool exr_prec_warned = false;
	const bool output_file_has_ext = o.m_output_file.size() && string_get_extension(o.m_output_file).size();

	if (o.m_png8 && ((o.m_type == unpack_output_type::cEXR) || (o.m_type == unpack_output_type::cQOI)))
		warning_printf("-png8 is ignored for %s output (PNG only)\n", (o.m_type == unpack_output_type::cEXR) ? "EXR" : "QOI");

	if (o.m_tag_colorspace && (o.m_type == unpack_output_type::cEXR))
		warning_printf("%s is ignored for EXR output (EXR has no PNG/QOI colorspace tag)\n",
			(o.m_colorspace_override == 1) ? "-out_srgb" : ((o.m_colorspace_override == 0) ? "-out_linear" : "-tag_colorspace"));

	if ((o.m_colorspace_override == 0) && (o.m_type == unpack_output_type::cPNG) && !o.m_tag_colorspace_set)
		warning_printf("-out_linear writes no colorspace tag in PNG output (PNG writes an sRGB chunk only for sRGB data; linear PNGs are untagged)\n");

	if ((o.m_exr_float >= 0) && ((o.m_type == unpack_output_type::cPNG) || (o.m_type == unpack_output_type::cQOI)) &&
		((o.m_signed_out != unpack_signed_out::cEXR) || output_file_has_ext))
	{
		warning_printf("%s is ignored because output type is %s (no EXR files will be written)\n",
			o.m_exr_float ? "-exr_float" : "-exr_half", (o.m_type == unpack_output_type::cPNG) ? "PNG" : "QOI");
		exr_prec_warned = true;
	}

	if (output_file_has_ext && o.m_signed_out_set && (o.m_type != unpack_output_type::cAuto))
	{
		const unpack_output_type signed_type = (o.m_signed_out == unpack_signed_out::cEXR) ? unpack_output_type::cEXR :
			((o.m_signed_out == unpack_signed_out::cQOI) ? unpack_output_type::cQOI : unpack_output_type::cPNG);
		if (signed_type != o.m_type)
			warning_printf("-signed_out %s disagrees with -output_file \"%s\" extension\n", signed_out_name(o.m_signed_out), o.m_output_file.c_str());
	}

	if ((o.m_alpha == 0) && (o.m_out_swizzle.size() == 4) && (o.m_out_swizzle[3] != 'a') && (o.m_out_swizzle[3] != '1'))
	{
		const char ch = o.m_out_swizzle[3];
		warning_printf("-out_swizzle \"%s\" routes %s '%c' into alpha, which -no_alpha discards\n",
			o.m_out_swizzle.c_str(), (ch == '0') ? "constant" : "channel", ch);
	}

	if (o.m_split_alpha && (o.m_alpha != 1) && (o.m_out_swizzle.size() == 4) && (o.m_out_swizzle[3] == '1'))
		warning_printf("-split_alpha will never write an _a image because -out_swizzle \"%s\" forces alpha to 1 (opaque); pass -force_alpha if you want _a anyway\n", o.m_out_swizzle.c_str());

	return exr_prec_warned;
}

// The whole command line: parse, then the devel commands, then every input. In process (the self test calls it), so it leaves no global
// state behind (debug printing is restored). Returns the exit code.
int run_unpack_cli(int argc, const char** argv)
{
	unpack_cli_options o;
	const int status = parse_unpack_cli(argc, argv, o);
	if (status < 0)
	{
		fflush(stdout);
		return EXIT_SUCCESS;
	}
	if (!status)
		return EXIT_FAILURE;

	const bool any_non_test_devel = o.m_golden_hashes || o.m_fuzz || o.m_reader_info.size() || o.m_reader_dump.size() || o.m_unpacker_info.size() || o.m_unpacker_dump.size() ||
		o.m_to_f32.size() || o.m_out_to_f32.size();
	const bool any_devel = o.m_test || any_non_test_devel;
	if (o.m_inputs.empty() && !any_devel)
	{
		error_printf("No input files (list them on the command line, with -file, or in an @listfile)\n");
		return EXIT_FAILURE;
	}

	const bool test_only = o.m_test && o.m_inputs.empty() && !any_non_test_devel;
	const bool exr_prec_warned = warn_ignored_unpack_options(o, any_non_test_devel);

	if (o.m_debug && !test_only)
		enable_debug_printf(true);

	// Threads (as basisu): every hardware thread up to -max_threads, or 1 with -no_multithreading. The tool, never the library, installs the
	// global transcoder job pool (plan section 11.7); texture_unpacker then passes cDecodeFlagsAllowJobPool.
	uint32_t threads = 1;
#if defined(__wasi__) && !BASISU_WASI_THREADS
	// Single threaded WASI build (as basisu): job_pool can't create threads.
	o.m_multithreading = false;
#endif
	if (o.m_multithreading && !test_only)
		threads = clamp<uint32_t>(get_num_hardware_threads(), 1, o.m_max_threads);
	std::unique_ptr<job_pool> pJob_pool;
	std::unique_ptr<transcoder_job_pool_adapter> pPool_adapter;
	std::unique_ptr<transcoder_job_pool_scope> pPool_scope;
	if (threads > 1)
	{
		pJob_pool.reset(new job_pool(threads));
		pPool_adapter.reset(new transcoder_job_pool_adapter(*pJob_pool));
		pPool_scope.reset(new transcoder_job_pool_scope(pPool_adapter.get()));
	}
	if (o.m_debug && !test_only)
		print_cli_settings(o, threads);

	bool ok = true;

	// Devel commands.
	{
		const reader_cli_options ro = make_reader_cli_options(o, threads);
		for (const std::string& f : o.m_unpacker_info)
			ok = unpacker_info_cmd(f.c_str(), ro) && ok;
		for (const std::string& f : o.m_unpacker_dump)
			ok = unpacker_dump_cmd(f.c_str(), ro) && ok;
		for (const std::string& f : o.m_reader_info)
			ok = reader_info_cmd(f.c_str(), ro) && ok;
		for (const std::string& f : o.m_reader_dump)
			ok = reader_dump_cmd(f.c_str(), ro) && ok;
		for (uint32_t i = 0; i + 1 < o.m_to_f32.size(); i += 2)
			ok = to_f32_cmd(o.m_to_f32[i].c_str(), o.m_to_f32[i + 1].c_str()) && ok;
		for (uint32_t i = 0; i + 1 < o.m_out_to_f32.size(); i += 2)
			ok = out_to_f32_cmd(o.m_out_to_f32[i].c_str(), o.m_out_to_f32[i + 1].c_str()) && ok;
		if (o.m_golden_hashes)
			ok = golden_hashes_cmd() && ok;
		if (o.m_fuzz)
			ok = reader_fuzz(o.m_fuzz_seed, o.m_fuzz_iters, o.m_inputs, o.m_fuzz_kv, o.m_fuzz_unpacker) && ok;
	}

	// The inputs (positional files are -reader_fuzz's corpus when fuzzing). A failed input doesn't stop the others (plan section 0.8).
	if (!o.m_fuzz && o.m_inputs.size())
	{
		uint32_t failed = 0;
		cli_run_stats run_stats;
		// Every input, up front: an earlier input's output must not overwrite a later input before it's read.
		const file_registry inputs(o.m_inputs);
		file_registry reg;
		for (uint32_t i = 0; i < o.m_inputs.size(); i++)
			if (!cli_process_input(o.m_inputs[i], (int)i, o, threads, pJob_pool.get(), inputs, reg, run_stats))
				failed++;
		if (!o.m_info && (failed < o.m_inputs.size()))
		{
			if ((o.m_exr_float >= 0) && !exr_prec_warned && (run_stats.m_exr_files_written == 0))
				warning_printf("%s had no effect (no EXR files were written; %s)\n", o.m_exr_float ? "-exr_float" : "-exr_half",
					(o.m_type == unpack_output_type::cAuto) ? "pass -exr to write EXR" : "use -exr instead");
			if ((o.m_decode_flags & basist::cDecodeFlagsETC1SHighQualityChromaFiltering) && !run_stats.m_any_etc1s_unpacked)
				warning_printf("-etc1s_hq_chroma_filtering had no effect (no ETC1S textures were unpacked)\n");
		}
		if (failed)
		{
			fflush(stdout);
			fprintf(stderr, "%u of %u inputs failed\n", failed, o.m_inputs.size_u32());
			fflush(stderr);
			ok = false;
		}
	}

	pPool_scope.reset();
	pPool_adapter.reset();
	pJob_pool.reset();

	if (o.m_test)
		ok = run_self_test() && ok;

	if (o.m_debug && !test_only)
		enable_debug_printf(false);
	fflush(stdout);
	return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}

//-----------------------------------------------------------------------------------

// Pre-scan argv for -no_simd / -no_sse before basisu_encoder_init() (same as basisu_tool.cpp).
// Walks g_unpack_opts so option arguments (e.g. -file -no_simd) aren't mistaken for the flag, and stops at "--", -help, -help_all, or -version.
static bool prescan_no_simd(int argc, const char** argv)
{
	for (int i = 1; i < argc; )
	{
		const char* pArg = argv[i];
		if ((strcmp(pArg, "--") == 0) || opt_match(pArg, "-help") || opt_match(pArg, "-h") || (strcmp(pArg, "-?") == 0) ||
			opt_match(pArg, "-help_all") || opt_match(pArg, "-help-all") || opt_match(pArg, "-version"))
			break;
		if (opt_match(pArg, "-no_simd") || opt_match(pArg, "-no_sse"))
			return true;
		if (pArg[0] == '-')
		{
			uint32_t num_args = 0;
			bool found = false;
			for (const unpack_opt_def& def : g_unpack_opts)
			{
				for (const char* pName : def.m_names)
				{
					if (pName && opt_match(pArg, pName))
					{
						num_args = def.m_num_args;
						found = true;
						break;
					}
				}
				if (found)
					break;
			}
			i += 1 + (int)num_args;
		}
		else
			i++;
	}
	return false;
}

static int main_internal(int argc, const char** argv)
{
	// The banner prints even with -quiet / -no_status_output (as basisu_pack's, so -quiet -version still identifies the build).
	printf("Basis Universal GPU Texture Unpacker (basisu_unpack) v" BASISU_UNPACK_TOOL_VERSION

#if defined(_M_ARM64EC) || defined(_ARM64EC_)
		" (ARM64EC)"
#elif defined(_M_ARM64) || defined(_ARM64_)
		" (ARM64)"
#elif defined(_M_IX86)
		" (x86)"
#elif defined(_M_X64) || defined(_M_AMD64)
		" (x64)"
#elif defined(__wasi__)
		" (WASI"
#if BASISU_WASI_THREADS
		" Threaded"
#endif
		")"
#endif

		"\nCopyright (C) 2019-2027 Binomial LLC, All rights reserved\n");

	// -no_simd (alias -no_sse) disables all optional SIMD code paths in both the encoder and the transcoder (see basisu_encoder_init()).
	const bool no_simd_flag = prescan_no_simd(argc, argv);
	basisu_encoder_init(false, false, !no_simd_flag);

	if (argc < 2)
	{
		print_usage();
		return EXIT_FAILURE;
	}

	return run_unpack_cli(argc, argv);
}

// Address sanitizer detection, for the startup note (same as basisu_tool.cpp).
#undef BASISU_UNPACK_USING_ASAN
#if !defined(__wasi__)
	#if defined(__has_feature)
		#if __has_feature(address_sanitizer)
			#define BASISU_UNPACK_USING_ASAN 1
		#endif
	#endif
	#if defined(__SANITIZE_ADDRESS__)	// gcc, MSVC /fsanitize=address
		#undef BASISU_UNPACK_USING_ASAN
		#define BASISU_UNPACK_USING_ASAN 1
	#endif
#endif
#ifndef BASISU_UNPACK_USING_ASAN
	#define BASISU_UNPACK_USING_ASAN 0
#endif

int main(int argc, const char** argv)
{
#ifdef _WIN32
	// Paths and messages are UTF-8 (basisu.manifest sets the process code page to UTF-8 on Windows 10 1903+).
	SetConsoleOutputCP(CP_UTF8);
#endif

	// Build notes, as basisu prints them: so a Debug or sanitizer build is never mistaken for a Release one.
	basisu_print_debug_build_banner(); // first line of Debug builds: "DEBUG build (assertions enabled)" (encoder/basisu_debug_build.h)
#if BASISU_UNPACK_USING_ASAN
	printf("Address sanitizer enabled\n");
#endif

	int status = EXIT_FAILURE;

#if BASISU_CATCH_EXCEPTIONS
	try
	{
		status = main_internal(argc, argv);
	}
	catch (const std::exception& exc)
	{
		fprintf(stderr, "Fatal error: Caught exception \"%s\"\n", exc.what());
	}
	catch (...)
	{
		fprintf(stderr, "Fatal error: Uncaught exception!\n");
	}
#else
	status = main_internal(argc, argv);
#endif

	return status;
}
