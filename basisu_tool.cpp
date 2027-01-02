// basisu_tool.cpp
// Copyright (C) 2019-2025 Binomial LLC. All Rights Reserved.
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
#if _MSC_VER
// For sprintf(), strcpy() 
#define _CRT_SECURE_NO_WARNINGS (1)
#pragma warning(disable:4505) //  unreferenced function with internal linkage has been removed
#pragma warning(disable:4189) // local variable is initialized but not referenced
#pragma warning(disable:4100) // unreferenced formal parameter
#endif

#include "transcoder/basisu.h"
#include "transcoder/basisu_transcoder_internal.h"
#include "encoder/basisu_enc.h"
#include "encoder/basisu_metrics_fast.h"
#include "encoder/basisu_debug_build.h"
#include "encoder/basisu_xbc7_encode.h"
#include "transcoder/basisu_xbc7_decoder.h"
#include "encoder/basisu_etc.h"
#include "encoder/basisu_gpu_texture.h"
#include "encoder/basisu_frontend.h"
#include "encoder/basisu_backend.h"
#include "encoder/basisu_comp.h"
#include "transcoder/basisu_transcoder.h"
#include "encoder/basisu_ssim.h"
#include "encoder/basisu_opencl.h"
#include "encoder/basisu_astc_ldr_common.h"
#include "encoder/basisu_astc_ldr_encode.h"
#include "encoder/basisu_format_names.h"
#include "basisu_tool_gen_astc.h"

namespace basisu
{
	bool basisu_run_determinism_test(const char* pRegen_inl_path, bool verbose, uint32_t num_threads = 0);
}

#define MINIZ_HEADER_FILE_ONLY
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "encoder/basisu_miniz.h"

#include <queue>
#include <atomic>
#include <array>
#include <initializer_list>
#include <filesystem>
#include <cerrno>

#include "encoder/basisu_resampler.h"
#include "encoder/basisu_resampler_filters.h"
#include "encoder/basisu_tex_pack.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
// Work around Win11 debug console bug. DO NOT SHIP SET TO 1.
#define CLEAR_WIN32_CONSOLE 0
#endif

// Set BASISU_CATCH_EXCEPTIONS if you want exceptions to crash the app, otherwise main() catches them.
#ifndef BASISU_CATCH_EXCEPTIONS
	#define BASISU_CATCH_EXCEPTIONS 0
#endif

using namespace basisu;
using namespace buminiz;

#define BASISU_TOOL_VERSION "3.00.00"

// clang reports #pragma message as a warning (-W#pragma-messages), so these informational messages are GCC/MSVC only.
#if defined(DEBUG) && !defined(__clang__)
#pragma message("DEBUG defined")
#endif

#if defined(_DEBUG) && !defined(__clang__)
#pragma message("_DEBUG defined")
#endif

#ifndef NDEBUG
#if !BASISU_DEBUG_CHECKS && !defined(__clang__)
#pragma message("NDEBUG is NOT defined, but BASISU_DEBUG_CHECKS is 0 (neither DEBUG nor _DEBUG defined), which isn't ideal as extra debug assertion checks will not be compiled.")
#endif
#endif

// Define to lower the -test and -test_hdr tolerances
//#define USE_TIGHTER_TEST_TOLERANCES

// Only enable to verify SAN is working.
//#define FORCE_SAN_FAILURE

enum tool_mode
{
	cDefault,
	cCompress,
	cValidate,
	cInfo,
	cUnpack,
	cCompare,
	cCompareHVS,
	cHDRCompare,
	cImageDumpStats,
	cVersion,
	cBench,
	cCompSize,
	cTestLDR,
	cTestHDR_4x4,
	cTestHDR_6x6,
	cTestHDR_6x6i,
	cTestXUASTCLDR,
	cTestCodecs,
	cTestCodecsGen,
	cTestMetrics,
	cTestDeterminism,
	cTestDeterminismRegen,
	cTestAll,
	cCLBench,
	cSplitImage,
	cCombineImages,
	cExtractChannel,
	cExtractSwizzle,
	cExtractRegion,
	cTonemapImage,
	cDDS,
	cExportDDS,
	cExportKTX,
	cTinyDDSInfo,
	cKTXInfo,
	cBenchmarkSingle,
	cBenchmarkSweep,
	cGenRandomASTC,
	cPeekASTC,
	// Developer/low-level only (intentionally omitted from help text):
	cDevAstcFuzz,
	cTestDDS,
	cTestDDSOverwrite
};

#include "basisu_tool_help.h"

static void print_help_chunks(const char* const* pChunks)
{
	if (!pChunks)
		return;
	for (const char* const* p = pChunks; *p; ++p)
		fputs(*p, stdout);
}

static void print_help_topics(FILE* out)
{
	fprintf(out, "\nDetailed help: basisu -help <topic>  (also -h, --help, -?, -help_all)\n");
	for (size_t i = 0; i < g_basisu_help_topic_count; i++)
		fprintf(out, "  %-10s %s\n", g_basisu_help_topics[i].m_name, g_basisu_help_topics[i].m_summary);
	fprintf(out, "  %-10s %s\n", "all", "Print the complete reference manual (same as -help_all)");
	fflush(out);
}

static void print_usage_short()
{
	printf("\nUsage: basisu [options] <file> [<file> ...]\n");
	print_help_chunks(g_basisu_help_short_chunks);
	print_help_topics(stdout);
}

static void print_usage_all()
{
	printf("\nUsage: basisu [options] <file> [<file> ...]\n");
	printf("Project & wiki: https://github.com/BinomialLLC/basis_universal/wiki\n");
	for (size_t i = 0; i < g_basisu_help_topic_count; i++)
	{
		printf("\n");
		print_help_chunks(g_basisu_help_topics[i].m_chunks);
	}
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

	for (size_t i = 0; i < g_basisu_help_topic_count; i++)
	{
		if (help_topic_matches(g_basisu_help_topics[i], pTopic))
		{
			printf("\n");
			print_help_chunks(g_basisu_help_topics[i].m_chunks);
			return true;
		}
	}

	error_printf("Unknown help topic \"%s\".\n", pTopic);
	print_help_topics(stderr);
	return false;
}

static bool load_listing_file(const std::string &f, basisu::vector<std::string> &filenames)
{
	std::string filename(f);
	filename.erase(0, 1);

	// One filename per line (read_text_file_lines(): BOM, CRLF, whitespace trimming; listing_file_text_to_utf8(): UTF-16 with a BOM converted;
	// UTF-32, BOM-less UTF-16 and invalid UTF-8 rejected).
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

	printf("Successfully read %u filename(s) from listing file \"%s\"\n", lines.size_u32(), filename.c_str());

	return true;
}

// Command line option matching helper. Recognizes an option by its canonical
// name (given with a single leading dash, e.g. "-etc1s"), accepting both the
// "-name" and Unix-style "--name" forms, case-insensitively.
static inline bool opt_match(const char *pArg, const char *pName)
{
	if (strcasecmp(pArg, pName) == 0)
		return true;
	// Accept the "--name" variant when the canonical name is "-name".
	if ((pArg[0] == '-') && (pArg[1] == '-') && (pName[0] == '-') && (strcasecmp(pArg + 1, pName) == 0))
		return true;
	return false;
}

// Same, but matches against any of several alias names, e.g.
// opt_match(pArg, { "-uastc", "-uastc_ldr", "-uastc_ldr_4x4" }).
static inline bool opt_match(const char *pArg, std::initializer_list<const char *> names)
{
	for (const char *pName : names)
		if (opt_match(pArg, pName))
			return true;
	return false;
}

// Fails (with an error) if writing out_filename would overwrite one of the input files (basisu::check_output_not_input(); fail open).
static bool check_output_not_input(const std::string& out_filename, const basisu::vector<std::string>& in_filenames)
{
	return basisu::check_output_not_input(out_filename, file_registry(in_filenames), in_filenames);
}

static bool check_output_not_input(const std::string& out_filename, const std::string& in_filename)
{
	basisu::vector<std::string> in_filenames;
	in_filenames.push_back(in_filename);
	return check_output_not_input(out_filename, in_filenames);
}

// Optional sRGB<->linear transform applied by the -extract_* modes.
enum extract_color_xform
{
	cExtractXformNone = 0,
	cExtractXformToLinear,	// treat input as sRGB, output linear light
	cExtractXformToSRGB		// treat input as linear light, output sRGB
};

// True if the argument is a non-empty run of decimal digits (an unsigned integer). Used to decide whether an
// optional region rectangle follows a command, so that a positional filename beginning with a digit (e.g.
// "5texture.png") is NOT mistaken for a region coordinate.
static bool arg_is_unsigned_int(const char* pArg)
{
	if ((!pArg) || (!pArg[0]))
		return false;
	for (const char* p = pArg; *p; p++)
		if ((*p < '0') || (*p > '9'))
			return false;
	return true;
}

// Maps a single channel token to a source channel index in [0,3] (R/G/B/A), or -1 if it is not a valid channel.
static int channel_token_to_index(char c)
{
	switch (c)
	{
	case 'r': case 'R': case '0': return 0;
	case 'g': case 'G': case '1': return 1;
	case 'b': case 'B': case '2': return 2;
	case 'a': case 'A': case '3': return 3;
	default: return -1;
	}
}

// Parses a -benchmark_single format token into a basis_tex_format (definition is down by codec_benchmark()).
static bool parse_benchmark_tex_format(const std::string& s, basist::basis_tex_format& out_fmt);

class command_line_params
{
	BASISU_NO_EQUALS_OR_COPY_CONSTRUCT(command_line_params);

	// A missing value or an invalid value of a recognized option is a parse error. The check_for_*() helpers return false both for
	// "not my option" and for an error, so their error paths also set m_parse_error, which parse() checks right after the helper chain.
	bool m_parse_error = false;

	// -max_endpoints and -max_selectors only work as a pair (one alone would be silently discarded): parse() checks both were given.
	bool m_max_endpoints_given = false;
	bool m_max_selectors_given = false;

	// -ensure_divisible_by_4_replicate, -ensure_divisible_by_4_resize, and -ensure_divisible_by_4_point set the same mode
	// (m_comp_params.m_ensure_div4_mode), so only one of them may be given: parse() checks.
	bool m_ensure_div4_replicate_given = false;
	bool m_ensure_div4_resize_given = false;
	bool m_ensure_div4_point_given = false;

	// -xy/-xyd (the removed windowed RDO / lossy supercompression pass) are accepted, so old scripts keep running, and ignored with one warning
	// per run.
	bool m_xy_warned = false;

	void warn_xy_removed()
	{
		if (!m_xy_warned)
		{
			fmt_warning_printf("-xy/-xyd: lossy supercompression was removed; this option is ignored.\n");
			m_xy_warned = true;
		}
	}

	// True while m_individual is false only because of -cubemap or a grouping -tex_type (not an explicit -tex_array), so a later -tex_type 2d
	// can turn individual mode back on.
	bool m_individual_off_by_tex_type = false;

#define REMAINING_ARGS_CHECK(n) if (num_remaining_args < (n)) { error_printf("Expected %u value(s) to follow %s\n", n, pArg); m_parse_error = true; return false; }

	// Strict number parsing (basisu::parse_opt_*()): garbage, trailing characters, overflow or a value outside [lo,hi] prints the shared
	// message and is a parse error (dst is then untouched). The defaults are the type's whole range.
	bool cli_fail(const std::string& err) { error_printf("%s\n", err.c_str()); m_parse_error = true; return false; }
	bool cli_int(const char* pOpt, const char* pStr, int& v, int lo = INT_MIN, int hi = INT_MAX) { std::string e; return parse_opt_int(pOpt, pStr, lo, hi, v, e) || cli_fail(e); }
	bool cli_u32(const char* pOpt, const char* pStr, uint32_t& v, uint32_t lo = 0, uint32_t hi = UINT32_MAX) { std::string e; return parse_opt_uint32(pOpt, pStr, lo, hi, v, e) || cli_fail(e); }
	bool cli_flt(const char* pOpt, const char* pStr, float& v, float lo = -FLT_MAX, float hi = FLT_MAX) { std::string e; return parse_opt_float(pOpt, pStr, lo, hi, v, e) || cli_fail(e); }
	// One call per option site (plan A): parse the type's whole range, then assign (a param<> clamps itself), or clamp to [lo,hi] and assign.
	template<typename T> bool cli_int_to(const char* pOpt, const char* pStr, T& dst) { int v; if (!cli_int(pOpt, pStr, v)) return false; dst = v; return true; }
	template<typename T> bool cli_int_clamp(const char* pOpt, const char* pStr, int lo, int hi, T& dst) { int v; if (!cli_int(pOpt, pStr, v)) return false; dst = clamp<int>(v, lo, hi); return true; }
	template<typename T> bool cli_flt_to(const char* pOpt, const char* pStr, T& dst) { float v; if (!cli_flt(pOpt, pStr, v)) return false; dst = v; return true; }
	template<typename T> bool cli_flt_clamp(const char* pOpt, const char* pStr, float lo, float hi, T& dst) { float v; if (!cli_flt(pOpt, pStr, v)) return false; dst = static_cast<T>(clamp<float>(v, lo, hi)); return true; }

	bool check_for_general_options(const char** arg_v, const char* pArg, int arg_index, const int num_remaining_args, int& arg_count)
	{
		BASISU_NOTE_UNUSED(arg_v);
		BASISU_NOTE_UNUSED(arg_index);
		BASISU_NOTE_UNUSED(num_remaining_args);
		BASISU_NOTE_UNUSED(arg_count);

		if (opt_match(pArg, "-wasi_threads"))
		{
			REMAINING_ARGS_CHECK(1);
			int num_threads; if (!cli_int(pArg, arg_v[arg_index + 1], num_threads, 0, 256)) return false;
			set_num_wasi_threads(num_threads);
			arg_count++;
			return true;
		}
		else if (opt_match(pArg, "-higher_quality_transcoding"))
		{
			m_higher_quality_transcoding = true;
			return true;
		}
		else if (opt_match(pArg, "-no_fast_xuastc_ldr_bc7_transcoding"))
		{
			m_xuastc_ldr_disable_bc7_transcoding = true;
			return true;
		}
		else if (opt_match(pArg, "-fast_xuastc_ldr_bc7_transcoding"))
		{
			m_xuastc_ldr_disable_bc7_transcoding = false;
			return true;
		}
		else if (opt_match(pArg, "-no_full_etc2_transcoding"))
		{
			m_no_full_etc2_transcoding = true;
			return true;
		}
		else if (opt_match(pArg, "-full_etc2_transcoding"))
		{
			m_no_full_etc2_transcoding = false;
			return true;
		}
		else if (opt_match(pArg, "-bc7_exact_opaque_alpha_transcoding"))
		{
			m_bc7_exact_opaque_alpha_transcoding = true;
			return true;
		}
		else if (opt_match(pArg, "-etc1s_hq_chroma_filtering"))
		{
			m_etc1s_hq_chroma_filtering = true;
			return true;
		}
		else if (opt_match(pArg, "-no_etc1s_hq_chroma_filtering"))
		{
			m_etc1s_hq_chroma_filtering = false;
			return true;
		}
		else if (opt_match(pArg, "-transcode_force_deblocking"))
		{
			m_transcode_force_deblocking = true;
			return true;
		}
		else if (opt_match(pArg, {"-transcode_disable_deblocking", "-transcode_no_deblocking"}))
		{
			m_transcode_disable_deblocking = true;
			return true;
		}
		else if (opt_match(pArg, "-transcode_channels"))
		{
			REMAINING_ARGS_CHECK(2);
			std::string err;
			if (!parse_opt_transcode_channels(pArg, arg_v[arg_index + 1], arg_v[arg_index + 2], m_transcode_channel0, m_transcode_channel1, err)) return cli_fail(err);
			arg_count += 2;
			return true;
		}
		else if (opt_match(pArg, {"-no_simd", "-no_sse"}))
		{
			// Normally applied before basisu_encoder_init() by prescan_init_options();
			// fail closed here if prescan missed it (e.g., an exotic option value stopped prescan early) so we never silently run with SIMD enabled.
			if (g_use_simd_if_available)
			{
				error_printf("%s was not applied before library initialization (place it earlier on the command line, before option values or \"--\").\n", pArg);
				m_parse_error = true;
				return false;
			}
			return true;
		}
		else if (opt_match(pArg, "-opencl_serialize"))
		{
			// Already applied before basisu_encoder_init() by prescan_init_options().
			return true;
		}
		
		return false;
	}

	bool check_for_xuastc_options(const char** arg_v, const char* pArg, int arg_index, const int num_remaining_args, int& arg_count)
	{
		// New unified -quality level which works across all codecs
		if (opt_match(pArg, "-quality"))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_int_clamp(pArg, arg_v[arg_index + 1], 1, 100, m_quality_level)) return false;
			arg_count++;
			return true;
		}
		// New unified -effort level, which works across all codecs
		else if (opt_match(pArg, "-effort"))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_int_clamp(pArg, arg_v[arg_index + 1], 0, 10, m_effort_level)) return false;
			//m_comp_params.m_xuastc_ldr_effort_level = atoi(arg_v[arg_index + 1]);
			arg_count++;
			return true;
		}
		else if ((opt_match(pArg, "-xuastc_debug_block")))
		{
			REMAINING_ARGS_CHECK(2);
			if (!cli_int_clamp(pArg, arg_v[arg_index + 1], 0, 4096, m_comp_params.m_xuastc_ldr_debug_block_x)) return false;
			if (!cli_int_clamp(pArg, arg_v[arg_index + 2], 0, 4096, m_comp_params.m_xuastc_ldr_debug_block_y)) return false;
			
			arg_count += 2;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_blurring", "-xuastc_ldr_blurring"})) // experimental, not recommended, very slow
		{
			m_comp_params.m_xuastc_ldr_blurring = true;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_no_blurring", "-xuastc_ldr_no_blurring"})) // experimental, not recommended, very slow
		{
			m_comp_params.m_xuastc_ldr_blurring = false;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_use_auto_comp", "-xuastc_ldr_use_auto_comp"}))
		{
			m_comp_params.m_xuastc_ldr_astc_comp_selection = (int)xuastc_ldr_astc_comp_selection::cAuto;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_use_basisu", "-xuastc_ldr_use_basisu"}))
		{
			m_comp_params.m_xuastc_ldr_astc_comp_selection = (int)xuastc_ldr_astc_comp_selection::cBasisU;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_use_astcg", "-xuastc_ldr_use_astcg"}))
		{
			m_comp_params.m_xuastc_ldr_astc_comp_selection = (int)xuastc_ldr_astc_comp_selection::cASTCG;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_use_astcf", "-xuastc_ldr_use_astcf"}))
		{
			m_comp_params.m_xuastc_ldr_astc_comp_selection = (int)xuastc_ldr_astc_comp_selection::cASTCF;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_merge_astcg", "-xuastc_ldr_merge_astcg"}))
		{
			m_comp_params.m_xuastc_ldr_astc_comp_selection = (int)xuastc_ldr_astc_comp_selection::cBasisU_and_ASTCG;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_merge_astcf", "-xuastc_ldr_merge_astcf"}))
		{
			m_comp_params.m_xuastc_ldr_astc_comp_selection = (int)xuastc_ldr_astc_comp_selection::cBasisU_and_ASTCF;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_merge_all", "-xuastc_ldr_merge_all"}))
		{
			m_comp_params.m_xuastc_ldr_astc_comp_selection = (int)xuastc_ldr_astc_comp_selection::cUseAll;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_use_astcf_astcg", "-xuastc_ldr_use_astcf_astcg"}))
		{
			m_comp_params.m_xuastc_ldr_astc_comp_selection = (int)xuastc_ldr_astc_comp_selection::cASTCF_and_ASTCG;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_use_auto_basisu_astcf", "-xuastc_ldr_use_auto_basisu_astcf"}))
		{
			m_comp_params.m_xuastc_ldr_astc_comp_selection = (int)xuastc_ldr_astc_comp_selection::cAutoBasisUOrASTCF;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_astcg_watchdog", "-xuastc_ldr_astcg_watchdog"}))
		{
			m_comp_params.m_xuastc_ldr_astcg_watchdog = true;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_no_astcg_watchdog", "-xuastc_ldr_no_astcg_watchdog"}))
		{
			m_comp_params.m_xuastc_ldr_astcg_watchdog = false;
			return true;
		}
		else if (opt_match(pArg, {"-allow_non_deterministic"}))
		{
			m_comp_params.m_allow_non_deterministic = true;
			return true;
		}
		else if (opt_match(pArg, {"-astc_lzrdo_full_cands"}))
		{
			m_comp_params.m_astc_lzrdo_full_cands = true;
			return true;
		}
		else if (opt_match(pArg, {"-astc_lzrdo_no_full_cands"}))
		{
			m_comp_params.m_astc_lzrdo_full_cands = false;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_no_deblocking", "-xuastc_ldr_no_deblocking"}))
		{
			m_comp_params.m_xuastc_ldr_deblocking_mode = (int)xuastc_ldr_deblocking_mode::cDisabled;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_deblocking_largest", "-xuastc_ldr_deblocking_largest"}))
		{
			m_comp_params.m_xuastc_ldr_deblocking_mode = (int)xuastc_ldr_deblocking_mode::cUseSCDAndFilteringOnlyLargestBlocks; // codec default
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_deblocking_all", "-xuastc_ldr_deblocking_all"}))
		{
			m_comp_params.m_xuastc_ldr_deblocking_mode = (int)xuastc_ldr_deblocking_mode::cUseSCDAndFilteringAllBlockSizes;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_deblocking_scd_no_filtering", "-xuastc_ldr_deblocking_scd_no_filtering"}))
		{
			m_comp_params.m_xuastc_ldr_deblocking_mode = (int)xuastc_ldr_deblocking_mode::cUseSCDNoFiltering;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_deblocking_no_scd_filtering_largest", "-xuastc_ldr_deblocking_no_scd_filtering_largest"}))
		{
			m_comp_params.m_xuastc_ldr_deblocking_mode = (int)xuastc_ldr_deblocking_mode::cNoSCDButEnableFilteringOnLargestBlocks;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_deblocking_no_scd_filtering_all", "-xuastc_ldr_deblocking_no_scd_filtering_all"}))
		{
			m_comp_params.m_xuastc_ldr_deblocking_mode = (int)xuastc_ldr_deblocking_mode::cNoSCDButEnableFilteringOnAllBlocks;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_deblocking_num_passes", "-xuastc_ldr_deblocking_num_passes"}))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_int_clamp(pArg, arg_v[arg_index + 1], 2, 256, m_comp_params.m_xuastc_ldr_num_deblocking_passes)) return false;
			arg_count++;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_sharpen", "-xuastc_ldr_sharpen"}))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_flt_to(pArg, arg_v[arg_index + 1], m_comp_params.m_xuastc_ldr_sharpen_amount)) return false;
			arg_count++;

			// setting to 0 disables
			if (m_comp_params.m_xuastc_ldr_sharpen_amount <= 0.0f)
				m_comp_params.m_xuastc_ldr_sharpen_mode = (int)xuastc_ldr_sharpen_mode::cDisabled;
			else
				m_comp_params.m_xuastc_ldr_sharpen_mode = (int)xuastc_ldr_sharpen_mode::cAllBlockSizes; // if they've specified -xuastc_sharpen, they want it no matter what block size

			return true;
		}
		else if (opt_match(pArg, {"-xuastc_no_sharpen", "-xuastc_ldr_no_sharpen"}))
		{
			m_comp_params.m_xuastc_ldr_sharpen_mode = (int)xuastc_ldr_sharpen_mode::cDisabled;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_sharpen_sigma", "-xuastc_ldr_sharpen_sigma"}))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_flt_to(pArg, arg_v[arg_index + 1], m_comp_params.m_xuastc_ldr_sharpen_sigma)) return false;
			arg_count++;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_weights", "-xuastc_ldr_weights", "-weights"}))
		{
			REMAINING_ARGS_CHECK(4);
			if (!cli_flt_clamp(pArg, arg_v[arg_index + 1], 1.0f, 256.0f, m_comp_params.m_ldr_channel_weights[0])) return false;
			if (!cli_flt_clamp(pArg, arg_v[arg_index + 2], 1.0f, 256.0f, m_comp_params.m_ldr_channel_weights[1])) return false;
			if (!cli_flt_clamp(pArg, arg_v[arg_index + 3], 1.0f, 256.0f, m_comp_params.m_ldr_channel_weights[2])) return false;
			if (!cli_flt_clamp(pArg, arg_v[arg_index + 4], 1.0f, 256.0f, m_comp_params.m_ldr_channel_weights[3])) return false;
			arg_count += 4;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_arith", "-xuastc_ldr_arith"}))
		{
			m_comp_params.m_xuastc_ldr_syntax = (int)basist::astc_ldr_t::xuastc_ldr_syntax::cFullArith;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_zstd", "-xuastc_ldr_zstd"}))
		{
			m_comp_params.m_xuastc_ldr_syntax = (int)basist::astc_ldr_t::xuastc_ldr_syntax::cFullZStd;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_hybrid", "-xuastc_ldr_hybrid"}))
		{
			m_comp_params.m_xuastc_ldr_syntax = (int)basist::astc_ldr_t::xuastc_ldr_syntax::cHybridArithZStd;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_heavy_subset_usage", "-xuastc_ldr_heavy_subset_usage"}))
		{
			m_comp_params.m_xuastc_ldr_heavy_subset_usage = true;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_no_heavy_subset_usage", "-xuastc_ldr_no_heavy_subset_usage"}))
		{
			m_comp_params.m_xuastc_ldr_heavy_subset_usage = false;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_no_self_validate", "-xuastc_ldr_no_self_validate"})) // self-validation is on by default
		{
			m_comp_params.m_xuastc_ldr_self_validate = false;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_no_stripes", "-xuastc_ldr_no_stripes"})) // striping is on by default
		{
			m_comp_params.m_xuastc_ldr_max_stripes = 0;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_max_stripes", "-xuastc_ldr_max_stripes"})) // default 8 (astc_ldr::DEFAULT_MAX_STRIPES), 0 or 1 = no stripes
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_int_clamp(pArg, arg_v[arg_index + 1], 0, 16, m_comp_params.m_xuastc_ldr_max_stripes)) return false;
			arg_count++;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_force_stripes", "-xuastc_ldr_force_stripes"})) // default 0 (automatic, see -xuastc_max_stripes), else up to N stripes per level, all three profiles (levels with <= 64 blocks are never split); ignored when stripes are disabled
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_int_clamp(pArg, arg_v[arg_index + 1], 0, 16, m_comp_params.m_xuastc_ldr_force_stripes)) return false;
			arg_count++;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_serial_stripes", "-xuastc_ldr_serial_stripes"})) // stripes (and Zstd profile frames) are coded in parallel by default (same output)
		{
			m_comp_params.m_xuastc_ldr_parallel_stripes = false;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_no_model_priming", "-xuastc_ldr_no_model_priming"})) // model priming is on by default (full arith and hybrid files)
		{
			m_comp_params.m_xuastc_ldr_model_priming = false;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_25_compatible", "-xuastc_ldr_25_compatible"})) // alias for -xuastc_no_stripes -xuastc_no_model_priming (v2.5 transcoder compatibility)
		{
			m_comp_params.m_xuastc_ldr_max_stripes = 0;
			m_comp_params.m_xuastc_ldr_model_priming = false;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_no_tuned_zstd", "-xuastc_ldr_no_tuned_zstd"})) // tuned Zstd (minimum match length 6) is on by default (hybrid and full ZStd files)
		{
			m_comp_params.m_xuastc_ldr_tuned_zstd = false;
			return true;
		}
		else if (opt_match(pArg, {"-xuastc_no_dpcm_weight_refit", "-xuastc_ldr_no_dpcm_weight_refit"})) // the DPCM weight refit (all XUASTC LDR profiles) is on by default
		{
			m_comp_params.m_xuastc_ldr_dpcm_weight_refit = false;
			return true;
		}
		else if (opt_match(pArg, "-xy"))
		{
			warn_xy_removed();
			return true;
		}
		else if (opt_match(pArg, "-xyd"))
		{
			warn_xy_removed();
			return true;
		}
		else if (opt_match(pArg, {"-lrdo", "-xuastc_rdo", "-xuastc_rdo_level", "-xuastc_ldr_rdo", "-xuastc_ldr_rdo_level", "-xubc7_rdo", "-xubc7_rdo_level"}))
		{
			// The unified LRDO level [0,100] (XUASTC LDR, plain ASTC LDR (LZ-RDO) and XUBC7). The XUASTC/XUBC7 specific names are aliases of -lrdo.
			REMAINING_ARGS_CHECK(1);
			if (!cli_int_clamp(pArg, arg_v[arg_index + 1], 0, 100, m_comp_params.m_lrdo_level)) return false;
			arg_count++;
			return true;
		}
		else if (opt_match(pArg, "-xs"))
		{
			m_comp_params.m_xuastc_ldr_force_disable_subsets = true;
			return true;
		}
		else if (opt_match(pArg, "-xsu"))
		{
			m_comp_params.m_xuastc_ldr_force_disable_subsets = false;
			return true;
		}
		else if (opt_match(pArg, "-xp"))
		{
			m_comp_params.m_xuastc_ldr_force_disable_rgb_dual_plane = true;
			return true;
		}
		else if (opt_match(pArg, "-xpu"))
		{
			m_comp_params.m_xuastc_ldr_force_disable_rgb_dual_plane = false;
			return true;
		}
		// Supercompressed XUASTC LDR 4x4-12x12
		else if (opt_match(pArg, {"-ldr_4x4i", "-xuastc_4x4", "-xuastc_ldr_4x4"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cXUASTC_LDR_4x4);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_5x4i", "-xuastc_5x4", "-xuastc_ldr_5x4"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cXUASTC_LDR_5x4);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_5x5i", "-xuastc_5x5", "-xuastc_ldr_5x5"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cXUASTC_LDR_5x5);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_6x5i", "-xuastc_6x5", "-xuastc_ldr_6x5"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cXUASTC_LDR_6x5);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_6x6i", "-xuastc_6x6", "-xuastc_ldr_6x6"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cXUASTC_LDR_6x6);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_8x5i", "-xuastc_8x5", "-xuastc_ldr_8x5"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cXUASTC_LDR_8x5);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_8x6i", "-xuastc_8x6", "-xuastc_ldr_8x6"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cXUASTC_LDR_8x6);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_10x5i", "-xuastc_10x5", "-xuastc_ldr_10x5"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cXUASTC_LDR_10x5);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_10x6i", "-xuastc_10x6", "-xuastc_ldr_10x6"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cXUASTC_LDR_10x6);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_8x8i", "-xuastc_8x8", "-xuastc_ldr_8x8"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cXUASTC_LDR_8x8);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_10x8i", "-xuastc_10x8", "-xuastc_ldr_10x8"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cXUASTC_LDR_10x8);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_10x10i", "-xuastc_10x10", "-xuastc_ldr_10x10"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cXUASTC_LDR_10x10);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_12x10i", "-xuastc_12x10", "-xuastc_ldr_12x10"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cXUASTC_LDR_12x10);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_12x12i", "-xuastc_12x12", "-xuastc_ldr_12x12"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cXUASTC_LDR_12x12);
			return true;
		}
		else if (opt_match(pArg, "-xubc7"))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cXUBC7);
			return true;
		}
		else if (opt_match(pArg, {"-xubc7_stripes", "-xubc7_num_stripes"}))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_int_clamp(pArg, arg_v[arg_index + 1], 1, 16, m_comp_params.m_xubc7_num_stripes)) return false;
			arg_count++;
			return true;
		}
		else if (opt_match(pArg, "-xubc7_bc7f"))
		{
			m_comp_params.m_xubc7_encoder = (int)basisu::xbc7::bc7_encoder_type::cBC7F;
			return true;
		}
		else if (opt_match(pArg, {"-xubc7_bc7e_scalar", "-xubc7_bc7e"}))
		{
			m_comp_params.m_xubc7_encoder = (int)basisu::xbc7::bc7_encoder_type::cBC7E_Scalar;
			return true;
		}
		else if (opt_match(pArg, {"-xubc7_bc7e_scalar_level", "-xubc7_bc7e_level"}))
		{
			REMAINING_ARGS_CHECK(1);
			m_comp_params.m_xubc7_encoder = (int)basisu::xbc7::bc7_encoder_type::cBC7E_Scalar;
			if (!cli_int_clamp(pArg, arg_v[arg_index + 1], (int)basisu::xbc7::BC7E_SCALAR_MIN_LEVEL, (int)basisu::xbc7::BC7E_SCALAR_MAX_LEVEL, m_comp_params.m_xubc7_bc7e_scalar_level)) return false;
			arg_count++;
			return true;
		}
		else if (opt_match(pArg, "-xubc7_exact_opaque_alpha"))
		{
			m_comp_params.m_xubc7_exact_opaque_alpha = true;
			return true;
		}
		// Plain ASTC LDR 4x4-12x12
		else if (opt_match(pArg, {"-ldr_4x4", "-astc_ldr_4x4"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cASTC_LDR_4x4);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_5x4", "-astc_ldr_5x4"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cASTC_LDR_5x4);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_5x5", "-astc_ldr_5x5"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cASTC_LDR_5x5);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_6x5", "-astc_ldr_6x5"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cASTC_LDR_6x5);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_6x6", "-astc_ldr_6x6"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cASTC_LDR_6x6);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_8x5", "-astc_ldr_8x5"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cASTC_LDR_8x5);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_8x6", "-astc_ldr_8x6"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cASTC_LDR_8x6);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_10x5", "-astc_ldr_10x5"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cASTC_LDR_10x5);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_10x6", "-astc_ldr_10x6"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cASTC_LDR_10x6);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_8x8", "-astc_ldr_8x8"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cASTC_LDR_8x8);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_10x8", "-astc_ldr_10x8"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cASTC_LDR_10x8);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_10x10", "-astc_ldr_10x10"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cASTC_LDR_10x10);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_12x10", "-astc_ldr_12x10"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cASTC_LDR_12x10);
			return true;
		}
		else if (opt_match(pArg, {"-ldr_12x12", "-astc_ldr_12x12"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cASTC_LDR_12x12);
			return true;
		}

		return false;
	}

	// -dds (basic DX10 DDS writer) options. Kept in its own function so the big option chain in parse() stays
	// under the compiler's block-nesting limit. See basisu_tex_pack.h.
	bool check_for_dds_options(const char** arg_v, const char* pArg, int arg_index, const int num_remaining_args, int& arg_count)
	{
		if (opt_match(pArg, "-dds"))
		{
			m_mode = cDDS;
			return true;
		}
		else if (opt_match(pArg, "-dds_format"))
		{
			REMAINING_ARGS_CHECK(1);
			m_dds_format = arg_v[arg_index + 1];
			arg_count++;
			return true;
		}
		else if (opt_match(pArg, "-dds_bc7f"))
		{
			m_dds_bc7_encoder = cDDSBC7Encoder_BC7F;
			return true;
		}
		else if (opt_match(pArg, {"-dds_bc7e_scalar", "-dds_bc7e"}))
		{
			m_dds_bc7_encoder = cDDSBC7Encoder_BC7E_Scalar;
			return true;
		}
		else if (opt_match(pArg, "-dds_bc7f_level"))
		{
			REMAINING_ARGS_CHECK(1);
			m_dds_bc7_encoder = cDDSBC7Encoder_BC7F;
			if (!cli_int_clamp(pArg, arg_v[arg_index + 1], 0, 2, m_dds_bc7f_level)) return false;
			arg_count++;
			return true;
		}
		else if (opt_match(pArg, {"-dds_bc7e_scalar_level", "-dds_bc7e_level"}))
		{
			REMAINING_ARGS_CHECK(1);
			m_dds_bc7_encoder = cDDSBC7Encoder_BC7E_Scalar;
			if (!cli_int_clamp(pArg, arg_v[arg_index + 1], 0, 6, m_dds_bc7e_scalar_level)) return false;
			arg_count++;
			return true;
		}
		// Same name as basisu_pack's option (exact match, so no clash with -bc7_exact_opaque_alpha_transcoding). -dds -dds_format BC7 only (bc7f and bc7e_scalar).
		else if (opt_match(pArg, "-bc7_exact_opaque_alpha"))
		{
			m_dds_bc7_exact_opaque_alpha = true;
			return true;
		}

		return false;
	}

	bool check_for_hdr_options(const char** arg_v, const char* pArg, int arg_index, const int num_remaining_args, int& arg_count)
	{
		if (opt_match(pArg, {"-hdr", "-hdr_4x4", "-uastc_hdr_4x4"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cUASTC_HDR_4x4);
			return true;
		}
		else if (opt_match(pArg, "-rec_2020"))
		{
			m_comp_params.m_astc_hdr_6x6_options.m_rec2020_bt2100_color_gamut = true;
			return true;
		}
		else if (opt_match(pArg, "-hdr_6x6i_16_compatibility"))
		{
			// UASTC HDR 6x6i: Write v1.60 compatible files vs. 2.0.
			m_comp_params.m_astc_hdr_6x6_options.m_write_basisu_1_6_compatible_files = true;
			return true;
		}
		else if (opt_match(pArg, "-hdr_6x6i_20_compatibility"))
		{
			// UASTC HDR 6x6i: Write v2.00 compatible files vs. 2.0.
			m_comp_params.m_astc_hdr_6x6_options.m_write_basisu_1_6_compatible_files = false;
			return true;
		}
		else if (opt_match(pArg, {"-hdr_6x6", "-astc_hdr_6x6"}))
		{
			// max quality (if -lambda=0) or RDO UASTC HDR 6x6
			m_comp_params.set_format_mode(basist::basis_tex_format::cASTC_HDR_6x6);
			return true;
		}
		else if (opt_match(pArg, {"-hdr_6x6i", "-uastc_hdr_6x6", "-uastc_hdr_6x6i"}))
		{
			// intermediate format UASTC HDR 6x6
			m_comp_params.set_format_mode(basist::basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE);
			return true;
		}
		else if (opt_match(pArg, "-lambda"))
		{
			REMAINING_ARGS_CHECK(1);

			float lambda; if (!cli_flt(pArg, arg_v[arg_index + 1], lambda, 0.0f, FLT_MAX)) return false;

			// Set UASTC HDR 6x6's lambda
			m_comp_params.m_astc_hdr_6x6_options.m_lambda = lambda;

			// Also set UASTC LDR 4x4's lambda
			m_comp_params.m_rdo_uastc_ldr_4x4_quality_scalar = lambda;
			m_comp_params.m_rdo_uastc_ldr_4x4 = true;

			m_used_old_style_codec_config_param = true;

			arg_count++;
			return true;
		}
		else if (opt_match(pArg, "-hdr_6x6_jnd"))
		{
			REMAINING_ARGS_CHECK(1);
			m_comp_params.m_astc_hdr_6x6_options.m_jnd_optimization = true;
			if (!cli_flt_to(pArg, arg_v[arg_index + 1], m_comp_params.m_astc_hdr_6x6_options.m_jnd_delta_itp_thresh)) return false;
			arg_count++;
			return true;
		}
		else if (opt_match(pArg, "-hdr_6x6_level"))
		{
			REMAINING_ARGS_CHECK(1);
			int level; if (!cli_int(pArg, arg_v[arg_index + 1], level)) return false;
			m_comp_params.m_astc_hdr_6x6_options.set_user_level(level);
			m_comp_params.set_format_mode(basist::basis_tex_format::cASTC_HDR_6x6);

			m_used_old_style_codec_config_param = true;

			arg_count++;
			return true;
		}
		else if (opt_match(pArg, "-hdr_6x6i_level"))
		{
			REMAINING_ARGS_CHECK(1);
			int level; if (!cli_int(pArg, arg_v[arg_index + 1], level)) return false;
			m_comp_params.m_astc_hdr_6x6_options.set_user_level(level);
			m_comp_params.set_format_mode(basist::basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE);

			m_used_old_style_codec_config_param = true;

			arg_count++;
			return true;
		}
		else if (opt_match(pArg, "-hdr_6x6_extra_pats"))
		{
			m_comp_params.m_astc_hdr_6x6_options.m_extra_patterns_flag = true;
			return true;
		}
		else if (opt_match(pArg, "-hdr_6x6_brute_force_pats"))
		{
			m_comp_params.m_astc_hdr_6x6_options.m_brute_force_partition_matching = true;
			return true;
		}
		else if (opt_match(pArg, {"-hdr_6x6_comp_levels", "-hdr_6x6i_comp_levels"}))
		{
			REMAINING_ARGS_CHECK(2);

			// Intended for low-level/development/testing
			int lo_level; if (!cli_int_clamp(pArg, arg_v[arg_index + 1], 0, astc_6x6_hdr::ASTC_HDR_6X6_MAX_COMP_LEVEL, lo_level)) return false;
			int hi_level; if (!cli_int_clamp(pArg, arg_v[arg_index + 2], 0, astc_6x6_hdr::ASTC_HDR_6X6_MAX_COMP_LEVEL, hi_level)) return false;

			m_comp_params.m_astc_hdr_6x6_options.m_master_comp_level = minimum(lo_level, hi_level);
			m_comp_params.m_astc_hdr_6x6_options.m_highest_comp_level = maximum(lo_level, hi_level);
			
			if (opt_match(pArg, "-hdr_6x6_comp_levels"))
				m_comp_params.set_format_mode(basist::basis_tex_format::cASTC_HDR_6x6);
			else
				m_comp_params.set_format_mode(basist::basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE);

			m_used_old_style_codec_config_param = true;

			arg_count += 2;
			return true;
		}
		else if (opt_match(pArg, "-hdr_6x6_no_gaussian"))
		{
			m_comp_params.m_astc_hdr_6x6_options.m_gaussian1_fallback = false;
			m_comp_params.m_astc_hdr_6x6_options.m_gaussian2_fallback = false;
			return true;
		}
		else if (opt_match(pArg, "-hdr_6x6_gaussian1"))
		{
			REMAINING_ARGS_CHECK(1);
			// The kernel scale of a same-size Gaussian blur of the source (default 1.45): huge values build an enormous kernel, 0 divides by zero.
			float v; if (!cli_flt(pArg, arg_v[arg_index + 1], v, 0.01f, 100.0f)) return false;
			m_comp_params.m_astc_hdr_6x6_options.m_gaussian1_strength = v;
			arg_count++;
			return true;
		}
		else if (opt_match(pArg, "-hdr_6x6_gaussian2"))
		{
			REMAINING_ARGS_CHECK(1);
			// The kernel scale of a same-size Gaussian blur of the source (default 1.83): huge values build an enormous kernel, 0 divides by zero.
			float v; if (!cli_flt(pArg, arg_v[arg_index + 1], v, 0.01f, 100.0f)) return false;
			m_comp_params.m_astc_hdr_6x6_options.m_gaussian2_strength = v;
			arg_count++;
			return true;
		}
		else if (opt_match(pArg, {"-hdr_ldr_no_srgb_to_linear", "-hdr_ldr_upconversion_no_srgb_to_linear"}))
		{
			m_comp_params.m_ldr_hdr_upconversion_srgb_to_linear = false;
			return true;
		}
		else if (opt_match(pArg, "-hdr_ldr_upconversion_black_bias"))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_flt_to(pArg, arg_v[arg_index + 1], m_comp_params.m_ldr_hdr_upconversion_black_bias)) return false;
			arg_count++;
			return true;
		}
		else if (opt_match(pArg, "-hdr_ldr_upconversion_nit_multiplier"))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_flt_to(pArg, arg_v[arg_index + 1], m_comp_params.m_ldr_hdr_upconversion_nit_multiplier)) return false;
			arg_count++;
			return true;
		}
		else if (opt_match(pArg, "-hdr_uber_mode"))
		{
			m_comp_params.m_uastc_hdr_4x4_options.m_allow_uber_mode = true;
			return true;
		}
		else if (opt_match(pArg, "-hdr_ultra_quant"))
		{
			m_comp_params.m_uastc_hdr_4x4_options.m_ultra_quant = true;
			return true;
		}
		else if (opt_match(pArg, "-hdr_favor_astc"))
		{
			m_comp_params.m_hdr_favor_astc = true;
			return true;
		}

		return false;
	}

	// ETC1S or UASTC LDR 4x4 specific options
	bool check_for_etc1s_or_uastc_options(const char** arg_v, const char* pArg, int arg_index, const int num_remaining_args, int& arg_count)
	{
		if (opt_match(pArg, {"-etc1s", "-ldr"}))
		{
			// -ldr selects the LDR/SDR default codec (ETC1S), symmetric with -hdr.
			m_comp_params.set_format_mode(basist::basis_tex_format::cETC1S);
			return true;
		}
		else if (opt_match(pArg, {"-uastc", "-uastc_ldr", "-uastc_ldr_4x4"}))
		{
			m_comp_params.set_format_mode(basist::basis_tex_format::cUASTC_LDR_4x4);
			return true;
		}
		else if (opt_match(pArg, "-uastc_level"))
		{
			REMAINING_ARGS_CHECK(1);

			int uastc_level; if (!cli_int(pArg, arg_v[arg_index + 1], uastc_level)) return false;

			uastc_level = clamp<int>(uastc_level, 0, TOTAL_PACK_UASTC_LEVELS - 1);

			static_assert(TOTAL_PACK_UASTC_LEVELS == 5, "TOTAL_PACK_UASTC_LEVELS==5");
			static const uint32_t s_level_flags[TOTAL_PACK_UASTC_LEVELS] = { cPackUASTCLevelFastest, cPackUASTCLevelFaster, cPackUASTCLevelDefault, cPackUASTCLevelSlower, cPackUASTCLevelVerySlow };

			m_comp_params.m_pack_uastc_ldr_4x4_flags &= ~cPackUASTCLevelMask;
			m_comp_params.m_pack_uastc_ldr_4x4_flags |= s_level_flags[uastc_level];

			m_comp_params.m_uastc_hdr_4x4_options.set_quality_level(uastc_level);

			m_used_old_style_codec_config_param = true;

			arg_count++;
			return true;
		}
		else if (opt_match(pArg, "-uastc_rdo_l"))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_flt_to(pArg, arg_v[arg_index + 1], m_comp_params.m_rdo_uastc_ldr_4x4_quality_scalar)) return false;
			m_comp_params.m_rdo_uastc_ldr_4x4 = true;

			m_used_old_style_codec_config_param = true;

			arg_count++;
			return true;
		}
		else if (opt_match(pArg, "-uastc_rdo_d"))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_int_to(pArg, arg_v[arg_index + 1], m_comp_params.m_rdo_uastc_ldr_4x4_dict_size)) return false;
			arg_count++;
			return true;
		}
		else if (opt_match(pArg, "-uastc_rdo_b"))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_flt_to(pArg, arg_v[arg_index + 1], m_comp_params.m_rdo_uastc_ldr_4x4_max_smooth_block_error_scale)) return false;
			arg_count++;
			return true;
		}
		else if (opt_match(pArg, "-uastc_rdo_s"))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_flt_to(pArg, arg_v[arg_index + 1], m_comp_params.m_rdo_uastc_ldr_4x4_smooth_block_max_std_dev)) return false;
			arg_count++;
			return true;
		}
		else if (opt_match(pArg, "-uastc_rdo_f"))
		{
			m_comp_params.m_rdo_uastc_ldr_4x4_favor_simpler_modes_in_rdo_mode = false;
			return true;
		}
		else if (opt_match(pArg, "-uastc_rdo_m"))
		{
			m_comp_params.m_rdo_uastc_ldr_4x4_multithreading = false;
			return true;
		}
		else if (opt_match(pArg, "-validate_etc1s"))
		{
			m_comp_params.m_validate_etc1s = true;
			return true;
		}
		else if (opt_match(pArg, "-comp_level"))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_int_to(pArg, arg_v[arg_index + 1], m_comp_params.m_etc1s_compression_level)) return false;

			m_used_old_style_codec_config_param = true;

			arg_count++;
			return true;
		}
		else if (opt_match(pArg, "-max_endpoints"))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_int_clamp(pArg, arg_v[arg_index + 1], 1, BASISU_MAX_ENDPOINT_CLUSTERS, m_comp_params.m_etc1s_max_endpoint_clusters)) return false;
			m_max_endpoints_given = true;

			m_used_old_style_codec_config_param = true;

			arg_count++;
			return true;
		}
		else if (opt_match(pArg, "-max_selectors"))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_int_clamp(pArg, arg_v[arg_index + 1], 1, BASISU_MAX_SELECTOR_CLUSTERS, m_comp_params.m_etc1s_max_selector_clusters)) return false;
			m_max_selectors_given = true;

			m_used_old_style_codec_config_param = true;

			arg_count++;
			return true;
		}
		else if (opt_match(pArg, "-etc1_only"))
		{
			m_etc1_only = true;
			m_unpack_format_only = (int)basist::transcoder_texture_format::cTFETC1_RGB;
			return true;
		}
		else if (opt_match(pArg, "-disable_hierarchical_endpoint_codebooks"))
		{
			m_comp_params.m_disable_hierarchical_endpoint_codebooks = true;
			return true;
		}
		else if (opt_match(pArg, "-q")) // old-style ETC1S -q X option, prefer -quality instead
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_int_clamp(pArg, arg_v[arg_index + 1], BASISU_QUALITY_MIN, BASISU_QUALITY_MAX, m_comp_params.m_quality_level)) return false;

			m_used_old_style_codec_config_param = true;

			arg_count++;
			return true;
		}
		else if (opt_match(pArg, "-no_selector_rdo"))
		{
			m_comp_params.m_no_selector_rdo = true;
			return true;
		}
		else if (opt_match(pArg, "-selector_rdo_thresh"))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_flt_to(pArg, arg_v[arg_index + 1], m_comp_params.m_selector_rdo_thresh)) return false;
			arg_count++;
			return true;
		}
		else if (opt_match(pArg, "-no_endpoint_rdo"))
		{
			m_comp_params.m_no_endpoint_rdo = true;
			return true;
		}
		else if (opt_match(pArg, "-endpoint_rdo_thresh"))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_flt_to(pArg, arg_v[arg_index + 1], m_comp_params.m_endpoint_rdo_thresh)) return false;
			arg_count++;
			return true;
		}

		return false;
	}

public:
	command_line_params() :
		m_mode(cDefault),
		m_benchmark_fmt(basist::basis_tex_format::cXUASTC_LDR_6x6),
		m_benchmark_effort(0),
		m_benchmark_quality(100),
		m_benchmark_path("../test_files/kodim"),
		m_benchmark_first(1),
		m_benchmark_last(24),
		m_benchmark_path_set(false),
		m_benchmark_range_set(false),
		m_benchmark_linear(false),
		m_benchmark_xubc7_encoder(0),
		m_benchmark_xuastc_profile((uint32_t)astc_ldr::get_first_xuastc_syntax()),
		m_benchmark_sweep_block_set(false),
		m_benchmark_sweep_block_lo(0), m_benchmark_sweep_block_hi(0),
		m_benchmark_sweep_effort_lo(3), m_benchmark_sweep_effort_hi(3),
		m_benchmark_sweep_quality_lo(10), m_benchmark_sweep_quality_hi(10),
		m_benchmark_sweep_csv("benchmark_sweep.csv"),
		m_ktx2_mode(true),
		m_ktx2_zstandard(true),
		m_ktx2_zstandard_level(6),
		m_ktx2_animdata_duration(1),
		m_ktx2_animdata_timescale(15),
		m_ktx2_animdata_loopcount(0),
		m_unpack_format_only(-1),
		m_multifile_first(0),
		m_multifile_num(0),
		m_max_threads(1024), // surely this is high enough
		m_individual(true),
		m_no_ktx(false),
		m_ktx_only(false),
		m_write_out(false),
		m_etc1_only(false),
		m_fuzz_testing(false),
		m_verify_threaded_transcoding(false),
		m_compare_ssim(false),
		m_compare_plot(false),
		m_dump_image_stats(false),
		m_dump_pixel_x(-1),
		m_dump_pixel_y(-1),
		m_dump_block_x(-1),
		m_dump_block_y(-1),
		m_stats_region_x(-1),
		m_stats_region_y(-1),
		m_stats_region_w(-1),
		m_stats_region_h(-1),
		m_extract_channel(-1),
		m_extract_region_x(-1),
		m_extract_region_y(-1),
		m_extract_region_w(-1),
		m_extract_region_h(-1),
		m_parallel_compression(false),
		m_tonemap_dither_flag(false),
		m_xuastc_ldr_disable_bc7_transcoding(false),
		m_no_full_etc2_transcoding(false),
		m_bc7_exact_opaque_alpha_transcoding(false),
		m_etc1s_hq_chroma_filtering(false),
		m_higher_quality_transcoding(false), 
		m_transcode_force_deblocking(false), 
		m_transcode_disable_deblocking(false), 
		m_effort_level(-1),
		m_quality_level(-1),
		m_used_old_style_codec_config_param(false)
	{
		// This command line tool defaults to ETC1S level 1, not 2 which is the API default (for backwards compat).
		m_comp_params.m_etc1s_compression_level = maximum<int>((int)BASISU_DEFAULT_ETC1S_COMPRESSION_LEVEL - 1, 0);
		
		m_comp_params.m_uastc_hdr_4x4_options.set_quality_level(uastc_hdr_4x4_codec_options::cDefaultLevel);

		// Default to sRGB colorspace metrics/transfer functions (independent of the code defaults).
		m_comp_params.m_perceptual = true;
		m_comp_params.m_ktx2_and_basis_srgb_transfer_function = true;

		m_test_file_dir = "../test_files";
	}

	// Container (-ktx2/-basis) and mode/tool options: the first part of parse()'s option chain, moved here verbatim (same order, still
	// ahead of the rest of the chain) so that chain stays under MSVC's block-nesting limit (FUTURE_TASKS FT-BASISU-PARSE-CHAIN-LIMIT-1).
	// Unlike the other check_for_*() helpers, these bodies return false only on an error (as they did in parse()), so "handled" is an
	// out param: returns false = parse error (stop), else handled = true when the option was one of these.
	bool check_for_mode_options(const char** arg_v, const char* pArg, int arg_index, const int num_remaining_args, int& arg_count, bool& handled)
	{
		handled = true;

		if (opt_match(pArg, "-ktx2"))
		{
			m_ktx2_mode = true;
		}
		else if (opt_match(pArg, "-basis"))
		{
			m_ktx2_mode = false;
		}
		else if (opt_match(pArg, "-ktx2_no_zstandard"))
		{
			m_ktx2_zstandard = false;
		}
		else if (opt_match(pArg, "-ktx2_zstandard_level"))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_int_to(pArg, arg_v[arg_index + 1], m_ktx2_zstandard_level)) return false;
			arg_count++;
		}
		else if (opt_match(pArg, "-ktx2_animdata_duration"))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_u32(pArg, arg_v[arg_index + 1], m_ktx2_animdata_duration)) return false;
			arg_count++;
		}
		else if (opt_match(pArg, "-ktx2_animdata_timescale"))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_u32(pArg, arg_v[arg_index + 1], m_ktx2_animdata_timescale)) return false;
			arg_count++;
		}
		else if (opt_match(pArg, "-ktx2_animdata_loopcount"))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_u32(pArg, arg_v[arg_index + 1], m_ktx2_animdata_loopcount)) return false;
			arg_count++;
		}
		else if (opt_match(pArg, "-compress"))
			m_mode = cCompress;
		else if (opt_match(pArg, "-compare"))
			m_mode = cCompare;
		else if (opt_match(pArg, "-compare_hvs"))
			m_mode = cCompareHVS;
		else if (opt_match(pArg, {"-hdr_compare", "-compare_hdr"}))
			m_mode = cHDRCompare;
		else if (opt_match(pArg, "-dump_image_stats"))
		{
			m_mode = cImageDumpStats;
			m_dump_image_stats = true;

			// Optional region: -dump_image_stats <x> <y> <w> <h>. If the next argument looks like a
			// number then all four must follow; otherwise the stats cover the whole image.
			if ((num_remaining_args >= 1) && arg_is_unsigned_int(arg_v[arg_index + 1]))
			{
				REMAINING_ARGS_CHECK(4);
				if (!cli_int(pArg, arg_v[arg_index + 1], m_stats_region_x)) return false;
				if (!cli_int(pArg, arg_v[arg_index + 2], m_stats_region_y)) return false;
				if (!cli_int(pArg, arg_v[arg_index + 3], m_stats_region_w)) return false;
				if (!cli_int(pArg, arg_v[arg_index + 4], m_stats_region_h)) return false;
				arg_count += 4;
				if ((m_stats_region_x < 0) || (m_stats_region_y < 0) || (m_stats_region_w <= 0) || (m_stats_region_h <= 0))
				{
					error_printf("-dump_image_stats region requires non-negative x,y and positive w,h: -dump_image_stats <x> <y> <w> <h>\n");
					return false;
				}
			}
		}
		else if (opt_match(pArg, "-dump_pixel"))
		{
			REMAINING_ARGS_CHECK(2);
			m_mode = cImageDumpStats;
			if (!cli_int(pArg, arg_v[arg_index + 1], m_dump_pixel_x)) return false;
			if (!cli_int(pArg, arg_v[arg_index + 2], m_dump_pixel_y)) return false;
			arg_count += 2;
			if ((m_dump_pixel_x < 0) || (m_dump_pixel_y < 0))
			{
				error_printf("-dump_pixel requires two non-negative integer coordinates: -dump_pixel <x> <y>\n");
				return false;
			}
		}
		else if (opt_match(pArg, "-dump_block"))
		{
			REMAINING_ARGS_CHECK(2);
			m_mode = cImageDumpStats;
			if (!cli_int(pArg, arg_v[arg_index + 1], m_dump_block_x)) return false;
			if (!cli_int(pArg, arg_v[arg_index + 2], m_dump_block_y)) return false;
			arg_count += 2;
			if ((m_dump_block_x < 0) || (m_dump_block_y < 0))
			{
				error_printf("-dump_block requires two non-negative integer block coordinates: -dump_block <bx> <by>\n");
				return false;
			}
		}
		else if (opt_match(pArg, "-split"))
			m_mode = cSplitImage;
		else if (opt_match(pArg, "-combine"))
			m_mode = cCombineImages;
		else if (opt_match(pArg, "-extract_channel"))
		{
			REMAINING_ARGS_CHECK(2);
			m_mode = cExtractChannel;

			// Channel: r/g/b/a (case-insensitive) or 0..3. Always assign (don't leave a stale value from a prior -extract_channel).
			const char* pCh = arg_v[arg_index + 1];
			m_extract_channel = ((pCh[0] != '\0') && (pCh[1] == '\0')) ? channel_token_to_index(pCh[0]) : -1;
			if (m_extract_channel < 0)
			{
				error_printf("-extract_channel requires a channel (r/g/b/a or 0..3): -extract_channel <c> <out.png> [x y w h]\n");
				return false;
			}

			m_extract_filename = arg_v[arg_index + 2];
			arg_count += 2;

			// Optional region: -extract_channel <c> <out.png> <x> <y> <w> <h>.
			if ((num_remaining_args >= 3) && arg_is_unsigned_int(arg_v[arg_index + 3]))
			{
				REMAINING_ARGS_CHECK(6);
				if (!cli_int(pArg, arg_v[arg_index + 3], m_extract_region_x)) return false;
				if (!cli_int(pArg, arg_v[arg_index + 4], m_extract_region_y)) return false;
				if (!cli_int(pArg, arg_v[arg_index + 5], m_extract_region_w)) return false;
				if (!cli_int(pArg, arg_v[arg_index + 6], m_extract_region_h)) return false;
				arg_count += 4;
				if ((m_extract_region_x < 0) || (m_extract_region_y < 0) || (m_extract_region_w <= 0) || (m_extract_region_h <= 0))
				{
					error_printf("-extract_channel region requires non-negative x,y and positive w,h: -extract_channel <c> <out.png> <x> <y> <w> <h>\n");
					return false;
				}
			}
		}
		else if (opt_match(pArg, "-extract_swizzle"))
		{
			REMAINING_ARGS_CHECK(2);
			m_mode = cExtractSwizzle;

			// Swizzle: comma-separated source channels for output R,G,B,A, e.g. "0,1,2,3" (identity) or "r,g,b,a" or "2,1,0".
			// Each token selects a source channel in [0,3]; 1..4 tokens. Any output channel not listed passes through unchanged.
			const char* p = arg_v[arg_index + 1];
			int count = 0;
			bool swizzle_ok = true;
			while (*p)
			{
				const int idx = channel_token_to_index(*p);
				if ((idx < 0) || (count >= 4))
				{
					swizzle_ok = false;
					break;
				}
				m_extract_swizzle[count++] = idx;
				p++;
				if (*p == ',')
				{
					p++;
					if (*p == '\0') { swizzle_ok = false; break; }	// trailing comma
				}
				else if (*p != '\0')
				{
					swizzle_ok = false;	// token longer than a single channel char
					break;
				}
			}
			if (!swizzle_ok || (count == 0))
			{
				error_printf("-extract_swizzle requires 1 to 4 comma-separated source channels (each r/g/b/a or 0..3), e.g. \"0,1,2,3\"\n");
				return false;
			}
			m_extract_swizzle_count = count;

			m_extract_filename = arg_v[arg_index + 2];
			arg_count += 2;

			// Optional region: -extract_swizzle <swizzle> <out.png> <x> <y> <w> <h>.
			if ((num_remaining_args >= 3) && arg_is_unsigned_int(arg_v[arg_index + 3]))
			{
				REMAINING_ARGS_CHECK(6);
				if (!cli_int(pArg, arg_v[arg_index + 3], m_extract_region_x)) return false;
				if (!cli_int(pArg, arg_v[arg_index + 4], m_extract_region_y)) return false;
				if (!cli_int(pArg, arg_v[arg_index + 5], m_extract_region_w)) return false;
				if (!cli_int(pArg, arg_v[arg_index + 6], m_extract_region_h)) return false;
				arg_count += 4;
				if ((m_extract_region_x < 0) || (m_extract_region_y < 0) || (m_extract_region_w <= 0) || (m_extract_region_h <= 0))
				{
					error_printf("-extract_swizzle region requires non-negative x,y and positive w,h: -extract_swizzle <swizzle> <out.png> <x> <y> <w> <h>\n");
					return false;
				}
			}
		}
		else if (opt_match(pArg, "-extract_region"))
		{
			REMAINING_ARGS_CHECK(5);
			m_mode = cExtractRegion;
			m_extract_filename = arg_v[arg_index + 1];
			if (!cli_int(pArg, arg_v[arg_index + 2], m_extract_region_x)) return false;
			if (!cli_int(pArg, arg_v[arg_index + 3], m_extract_region_y)) return false;
			if (!cli_int(pArg, arg_v[arg_index + 4], m_extract_region_w)) return false;
			if (!cli_int(pArg, arg_v[arg_index + 5], m_extract_region_h)) return false;
			arg_count += 5;
			if ((m_extract_region_x < 0) || (m_extract_region_y < 0) || (m_extract_region_w <= 0) || (m_extract_region_h <= 0))
			{
				error_printf("-extract_region requires non-negative x,y and positive w,h: -extract_region <out.png> <x> <y> <w> <h>\n");
				return false;
			}
		}
		// Optional color transforms applied by the -extract_* modes (modifiers; order vs. the -extract_* option does not matter).
		else if (opt_match(pArg, "-extract_to_linear"))
			m_extract_color_xform = cExtractXformToLinear;
		else if (opt_match(pArg, "-extract_to_srgb"))
			m_extract_color_xform = cExtractXformToSRGB;
		else if (opt_match(pArg, "-extract_xform_alpha"))
			m_extract_xform_alpha = true;
		else if (opt_match(pArg, "-tonemap"))
			m_mode = cTonemapImage;
		else if (opt_match(pArg, "-export_dds"))
		{
			REMAINING_ARGS_CHECK(1);
			m_mode = cExportDDS;
			m_export_dds_format = arg_v[arg_index + 1];
			arg_count++;
		}
		else if (opt_match(pArg, "-export_ktx"))
		{
			REMAINING_ARGS_CHECK(1);
			m_mode = cExportKTX;
			m_export_ktx_format = arg_v[arg_index + 1];
			arg_count++;
		}
		// -benchmark_single <FORMAT> <EFFORT> <QUALITY>: developer codec_benchmark() single run (not in help text yet).
		// FORMAT is any codec name with underscores, e.g. XUASTC_LDR_4x4..12x12, XUBC7, ETC1S, ASTC_LDR_6x6, UASTC_LDR_4x4.
		else if (opt_match(pArg, "-benchmark_single"))
		{
			REMAINING_ARGS_CHECK(3);
			m_mode = cBenchmarkSingle;
			if (!parse_benchmark_tex_format(arg_v[arg_index + 1], m_benchmark_fmt))
			{
				error_printf("-benchmark_single: unrecognized format \"%s\"\n", arg_v[arg_index + 1]);
				return false;
			}
			// Clamp to the same ranges as -effort [0,10] and -quality [1,100] (matches lines above); also keeps the cast non-negative.
			if (!cli_int_clamp(pArg, arg_v[arg_index + 2], 0, 10, m_benchmark_effort)) return false;
			if (!cli_int_clamp(pArg, arg_v[arg_index + 3], 1, 100, m_benchmark_quality)) return false;
			arg_count += 3;
		}
		// Optional overrides for -benchmark_single's base path and file index range (defaults: "../test_files/kodim", 1..24).
		else if (opt_match(pArg, "-benchmark_path"))
		{
			REMAINING_ARGS_CHECK(1);
			m_benchmark_path = arg_v[arg_index + 1];
			m_benchmark_path_set = true;
			arg_count++;
		}
		else if (opt_match(pArg, "-benchmark_range"))
		{
			REMAINING_ARGS_CHECK(2);
			if (!cli_int_clamp(pArg, arg_v[arg_index + 1], 0, 1000000, m_benchmark_first)) return false;
			if (!cli_int_clamp(pArg, arg_v[arg_index + 2], 0, 1000000, m_benchmark_last)) return false;
			if (m_benchmark_last < m_benchmark_first) // keep first<=last so codec_benchmark's (last-first+1) can't underflow
				std::swap(m_benchmark_first, m_benchmark_last);
			m_benchmark_range_set = true;
			arg_count += 2;
		}
		else if (opt_match(pArg, "-benchmark_linear"))
			m_benchmark_linear = true;
		// XUBC7-only BC7 base encoder: 0 = bc7f (default), 1-7 = bc7e_scalar level 0-6 (ignored for non-XUBC7 formats).
		else if (opt_match(pArg, "-benchmark_xubc7_encoder"))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_int_clamp(pArg, arg_v[arg_index + 1], 0, (int)basisu::cFlagXUBC7BaseEncoderMask, m_benchmark_xubc7_encoder)) return false;
			arg_count++;
		}
		// XUASTC LDR entropy syntax/profile: 0 = full arith (default), 1 = hybrid, 2 = full zstd, 3 = uncompressed if enabled (ignored for non-XUASTC formats).
		else if (opt_match(pArg, "-benchmark_xuastc_profile"))
		{
			REMAINING_ARGS_CHECK(1);
			if (!cli_int_clamp(pArg, arg_v[arg_index + 1], m_comp_params.m_xuastc_ldr_syntax.m_min, m_comp_params.m_xuastc_ldr_syntax.m_max, m_benchmark_xuastc_profile)) return false;
			arg_count++;
		}
		// -benchmark_sweep <FORMAT>: sweep block size/effort/quality for one codec, dumping a CSV (see benchmark_sweep_mode()).
		else if (opt_match(pArg, "-benchmark_sweep"))
		{
			REMAINING_ARGS_CHECK(1);
			m_mode = cBenchmarkSweep;
			if (!parse_benchmark_tex_format(arg_v[arg_index + 1], m_benchmark_fmt))
			{
				error_printf("-benchmark_sweep: unrecognized format \"%s\"\n", arg_v[arg_index + 1]);
				return false;
			}
			arg_count++;
		}
		// -benchmark_sweep axis ranges (inclusive low/high). Block index [0,5] (4x4..12x12 squares); effort [0,10]; quality [0,10] (x10 -> [1,100]).
		else if (opt_match(pArg, "-benchmark_sweep_block"))
		{
			REMAINING_ARGS_CHECK(2);
			m_benchmark_sweep_block_set = true;
			if (!cli_int_clamp(pArg, arg_v[arg_index + 1], 0, 5, m_benchmark_sweep_block_lo)) return false;
			if (!cli_int_clamp(pArg, arg_v[arg_index + 2], 0, 5, m_benchmark_sweep_block_hi)) return false;
			arg_count += 2;
		}
		else if (opt_match(pArg, "-benchmark_sweep_effort"))
		{
			REMAINING_ARGS_CHECK(2);
			if (!cli_int_clamp(pArg, arg_v[arg_index + 1], 0, 10, m_benchmark_sweep_effort_lo)) return false;
			if (!cli_int_clamp(pArg, arg_v[arg_index + 2], 0, 10, m_benchmark_sweep_effort_hi)) return false;
			arg_count += 2;
		}
		else if (opt_match(pArg, "-benchmark_sweep_quality"))
		{
			REMAINING_ARGS_CHECK(2);
			if (!cli_int_clamp(pArg, arg_v[arg_index + 1], 0, 10, m_benchmark_sweep_quality_lo)) return false;
			if (!cli_int_clamp(pArg, arg_v[arg_index + 2], 0, 10, m_benchmark_sweep_quality_hi)) return false;
			arg_count += 2;
		}
		else if (opt_match(pArg, "-benchmark_sweep_csv"))
		{
			REMAINING_ARGS_CHECK(1);
			m_benchmark_sweep_csv = arg_v[arg_index + 1];
			arg_count++;
		}
		else if (opt_match(pArg, "-tinydds_info"))	// opt_match also accepts the "--tinydds_info" form
			m_mode = cTinyDDSInfo;
		else if (opt_match(pArg, "-ktx_info"))
			m_mode = cKTXInfo;
		else if (opt_match(pArg, "-unpack"))
			m_mode = cUnpack;
		else if (opt_match(pArg, "-validate"))
			m_mode = cValidate;
		else if (opt_match(pArg, "-info"))
			m_mode = cInfo;
		else if (opt_match(pArg, "-version"))
			m_mode = cVersion;
		else if (opt_match(pArg, "-compare_ssim"))
			m_compare_ssim = true;
		else if (opt_match(pArg, "-compare_plot"))
			m_compare_plot = true;
		else if (opt_match(pArg, "-bench"))
			m_mode = cBench;
		else if (opt_match(pArg, "-comp_size"))
			m_mode = cCompSize;
		else if (opt_match(pArg, {"-test", "-test_ldr"}))
			m_mode = cTestLDR;
		else if (opt_match(pArg, {"-test_xuastc", "-test_xuastc_ldr"}))
			m_mode = cTestXUASTCLDR;
		else if (opt_match(pArg, {"-test_xuastc_dump", "-test_xuastc_ldr_dump"}))
		{
			// Run the XUASTC LDR test across all block sizes and print the expected-value
			// tables (for copy/paste into the code) instead of validating.
			m_mode = cTestXUASTCLDR;
			m_xuastc_test_dump = true;
		}
		else if (opt_match(pArg, "-test_hdr_4x4"))
			m_mode = cTestHDR_4x4;
		else if (opt_match(pArg, "-test_hdr_6x6"))
			m_mode = cTestHDR_6x6;
		else if (opt_match(pArg, "-test_hdr_6x6i"))
			m_mode = cTestHDR_6x6i;
		else if (opt_match(pArg, "-test_codecs"))
		{
			// Sweep all LDR+HDR codecs vs the golden .inl table. Optional trailing codec
			// filter (not beginning with '-'), e.g. "-test_codecs XUASTC".
			m_mode = cTestCodecs;
			if ((num_remaining_args >= 1) && (arg_v[arg_index + 1][0] != '-'))
			{
				m_codec_filter = std::string(arg_v[arg_index + 1]);
				arg_count++;
			}
		}
		else if (opt_match(pArg, "-test_codecs_gen"))
		{
			// (Re)generate the golden .inl table. Optional trailing output filename, then an
			// optional codec filter, both not beginning with '-'.
			m_mode = cTestCodecsGen;
			if ((num_remaining_args >= 1) && (arg_v[arg_index + 1][0] != '-'))
			{
				m_test_codecs_gen_filename = std::string(arg_v[arg_index + 1]);
				arg_count++;

				if ((num_remaining_args >= 2) && (arg_v[arg_index + 2][0] != '-'))
				{
					m_codec_filter = std::string(arg_v[arg_index + 2]);
					arg_count++;
				}
			}
		}
		else if (opt_match(pArg, "-test_metrics"))
		{
			m_mode = cTestMetrics;
			if ((num_remaining_args >= 1) && (arg_v[arg_index + 1][0] >= '0') && (arg_v[arg_index + 1][0] <= '9'))
			{
				char* pEnd = nullptr;
				unsigned long long s = strtoull(arg_v[arg_index + 1], &pEnd, 0);
				if (pEnd && (*pEnd == '\0'))
				{
					m_test_metrics_seed = (uint32_t)s;
					arg_count++;
				}
			}
		}
		else if (opt_match(pArg, "-test_determinism"))
			m_mode = cTestDeterminism;
		else if (opt_match(pArg, "-test_determinism_verbose"))
		{
			m_test_determinism_verbose = true;
			if (m_mode != cTestDeterminismRegen)
				m_mode = cTestDeterminism;
		}
		else if (opt_match(pArg, "-test_determinism_regen"))
		{
			m_mode = cTestDeterminismRegen;
			if ((num_remaining_args >= 1) && (arg_v[arg_index + 1][0] != '\0') && (arg_v[arg_index + 1][0] != '-'))
			{
				m_test_determinism_regen_filename = std::string(arg_v[arg_index + 1]);
				arg_count++;
			}
		}
		else if (opt_match(pArg, "-test_all"))
			m_mode = cTestAll;
		else if (opt_match(pArg, "-clbench"))
			m_mode = cCLBench;
		else if (opt_match(pArg, {"-peek_astc", "-peek"}))
			m_mode = cPeekASTC;
		// Developer/low-level only (intentionally omitted from help text):
		else if (opt_match(pArg, "-dev_astc_fuzz"))
			m_mode = cDevAstcFuzz;
		else if (opt_match(pArg, "-test_dds"))
			m_mode = cTestDDS;
		else if (opt_match(pArg, "-test_dds_overwrite"))
			m_mode = cTestDDSOverwrite;
		else if (opt_match(pArg, "-test_dir"))
		{
			REMAINING_ARGS_CHECK(1);
			m_test_file_dir = std::string(arg_v[arg_index + 1]);
			m_test_dir_explicit = true;
			arg_count++;
		}
		else
			handled = false;

		return true;
	}

	bool parse(int arg_c, const char **arg_v)
	{
		int arg_index = 1;
		while (arg_index < arg_c)
		{
			const char *pArg = arg_v[arg_index];
			const int num_remaining_args = arg_c - (arg_index + 1);
			int arg_count = 1;

			if (opt_match(pArg, {"-help_all", "-help-all"}))
			{
				print_usage_all();
				m_exit_early = true;
				m_exit_code = EXIT_SUCCESS;
				return true;
			}
			if (opt_match(pArg, {"-help", "-h"}) || (strcmp(pArg, "-?") == 0))
			{
				if ((num_remaining_args >= 1) && is_help_topic_token(arg_v[arg_index + 1]))
				{
					if (!handle_help_topic(arg_v[arg_index + 1]))
						return false;
				}
				else
				{
					print_usage_short();
				}
				m_exit_early = true;
				m_exit_code = EXIT_SUCCESS;
				return true;
			}
			
			// The check_for_*() helpers: true = handled. false = not their option, or an error (m_parse_error set): stop at an error, so a
			// failing option isn't also reported as unrecognized.
			bool handled_by_helper = check_for_etc1s_or_uastc_options(arg_v, pArg, arg_index, num_remaining_args, arg_count);
			if ((!handled_by_helper) && (!m_parse_error))
				handled_by_helper = check_for_hdr_options(arg_v, pArg, arg_index, num_remaining_args, arg_count);
			if ((!handled_by_helper) && (!m_parse_error))
				handled_by_helper = check_for_xuastc_options(arg_v, pArg, arg_index, num_remaining_args, arg_count);
			if ((!handled_by_helper) && (!m_parse_error))
				handled_by_helper = check_for_general_options(arg_v, pArg, arg_index, num_remaining_args, arg_count);
			if ((!handled_by_helper) && (!m_parse_error))
				handled_by_helper = check_for_dds_options(arg_v, pArg, arg_index, num_remaining_args, arg_count);
			if ((!handled_by_helper) && (!m_parse_error))
			{
				bool enable_gen_astc = false;
				handled_by_helper = parse_gen_random_astc_option(arg_v, pArg, arg_index, num_remaining_args, arg_count, m_gen_random_astc, enable_gen_astc, m_parse_error);
				if (enable_gen_astc)
					m_mode = cGenRandomASTC;
			}
			if (m_parse_error)
				return false;
			if ((!handled_by_helper) && (!check_for_mode_options(arg_v, pArg, arg_index, num_remaining_args, arg_count, handled_by_helper)))
				return false;

			// This else-if chain was at MSVC's nesting limit (fatal error C1061, "blocks nested too deeply": about 120 links), so its first
			// part moved to check_for_mode_options(). Put new options in a check_for_*_options() helper (above), not here
			// (FUTURE_TASKS FT-BASISU-PARSE-CHAIN-LIMIT-1).
			// Note: -no_simd/-no_sse and -opencl_serialize are normally applied before basisu_encoder_init()
			// by prescan_init_options(); in check_for_general_options(), -no_simd/-no_sse fails closed if
			// SIMD is still allowed, while -opencl_serialize is accepted as a no-op.
			if (handled_by_helper)
			{
			}
			else if (opt_match(pArg, {"-no_status_output", "-quiet"}))
			{
				m_comp_params.m_status_output = false;
			}
			else if (opt_match(pArg, "-file"))
			{
				REMAINING_ARGS_CHECK(1);
				m_input_filenames.push_back(std::string(arg_v[arg_index + 1]));
				arg_count++;
			}
			else if (opt_match(pArg, "-alpha_file"))
			{
				REMAINING_ARGS_CHECK(1);
				m_input_alpha_filenames.push_back(std::string(arg_v[arg_index + 1]));
				arg_count++;
			}
			else if (opt_match(pArg, "-multifile_printf"))
			{
				REMAINING_ARGS_CHECK(1);
				m_multifile_printf = std::string(arg_v[arg_index + 1]);
				arg_count++;
			}
			else if (opt_match(pArg, "-multifile_first"))
			{
				REMAINING_ARGS_CHECK(1);
				// Same ranges as basisu_pack.
				int v = 0;
				if (!cli_int(pArg, arg_v[arg_index + 1], v, 0, INT32_MAX)) return false;
				m_multifile_first = (uint32_t)v;
				arg_count++;
			}
			else if (opt_match(pArg, "-multifile_num"))
			{
				REMAINING_ARGS_CHECK(1);
				int v = 0;
				if (!cli_int(pArg, arg_v[arg_index + 1], v, 1, 65536)) return false;
				m_multifile_num = (uint32_t)v;
				arg_count++;
			}
			else if (opt_match(pArg, "-resample"))
			{
				REMAINING_ARGS_CHECK(2);
				// Out of range is an error (the param<> would clamp 0 to 1 silently: a 1x1 texture), as in basisu_pack.
				int w, h;
				if (!cli_int(pArg, arg_v[arg_index + 1], w, 1, 16384)) return false;
				if (!cli_int(pArg, arg_v[arg_index + 2], h, 1, 16384)) return false;
				m_comp_params.m_resample_width = w;
				m_comp_params.m_resample_height = h;
				arg_count += 2;
			}
			else if (opt_match(pArg, "-ensure_divisible_by_4_replicate") || opt_match(pArg, "-ensure_divisible_by_4_resize") || opt_match(pArg, "-ensure_divisible_by_4_point"))
			{
				// (one branch for all three: this else-if chain is at MSVC's C1061 nesting limit, see the note at its start)
				if (opt_match(pArg, "-ensure_divisible_by_4_resize"))
				{
					m_comp_params.m_ensure_div4_mode = ensure_div4_mode::cResize;
					m_ensure_div4_resize_given = true;
				}
				else if (opt_match(pArg, "-ensure_divisible_by_4_point"))
				{
					m_comp_params.m_ensure_div4_mode = ensure_div4_mode::cPointResample;
					m_ensure_div4_point_given = true;
				}
				else
				{
					m_comp_params.m_ensure_div4_mode = ensure_div4_mode::cReplicate;
					m_ensure_div4_replicate_given = true;
				}
			}
			else if (opt_match(pArg, "-resample_factor"))
			{
				REMAINING_ARGS_CHECK(1);
				// Out of range is an error (the param<> would clamp silently: 0 or below gave a 1x1 texture), as for -resample_filter_scale.
				float v; if (!cli_flt(pArg, arg_v[arg_index + 1], v, 0.00125f, 100.0f)) return false;
				m_comp_params.m_resample_factor = v;
				arg_count++;
			}
			else if (opt_match(pArg, "-resample_filter"))
			{
				REMAINING_ARGS_CHECK(1);
				// Checked here, even when nothing is resampled (the compressor checks it again).
				if (find_resample_filter(arg_v[arg_index + 1]) < 0)
				{
					error_printf("-resample_filter: unknown filter \"%s\" (supported: %s)\n", arg_v[arg_index + 1], get_resample_filter_names().c_str());
					return false;
				}
				m_comp_params.m_resample_filter = arg_v[arg_index + 1];
				arg_count++;
			}
			else if (opt_match(pArg, "-resample_filter_scale"))
			{
				REMAINING_ARGS_CHECK(1);
				// Out of range is an error (the param<> would clamp silently).
				float v; if (!cli_flt(pArg, arg_v[arg_index + 1], v, 0.000125f, 4.0f)) return false;
				m_comp_params.m_resample_filter_scale = v;
				arg_count++;
			}
			else if (opt_match(pArg, { "-output_file", "-out_file" }))
			{
				REMAINING_ARGS_CHECK(1);
				m_output_filename = arg_v[arg_index + 1];
				arg_count++;
			}
			else if (opt_match(pArg, { "-output_path", "-out_path" } ))
			{
				REMAINING_ARGS_CHECK(1);
				m_output_path = arg_v[arg_index + 1];
				arg_count++;
			}
			else if (opt_match(pArg, "-debug"))
			{
				m_explicit_debug = true;
				m_comp_params.m_debug = true;
				enable_debug_printf(true);
			}
			else if (opt_match(pArg, "-verbose"))
			{
				// -verbose is shorthand for -debug -stats (except -test_determinism uses clean per-case verbose output without encoder debug spam)
				m_verbose_flag = true;
				m_comp_params.m_debug = true;
				enable_debug_printf(true);
				m_comp_params.m_compute_stats = true;
				m_comp_params.m_psnr_hvs_m_stats = true;
			}
			else if (opt_match(pArg, "-validate_output"))
			{
				m_comp_params.m_validate_output_data = true;
			}
			else if (opt_match(pArg, "-debug_images"))
				m_comp_params.m_debug_images = true;
			else if (opt_match(pArg, {"-stats", "-image_stats"}))
			{
				m_comp_params.m_compute_stats = true;
				m_comp_params.m_psnr_hvs_m_stats = true;
			}
			else if (opt_match(pArg, "-no_stats"))
			{
				// Turn stats back off (e.g. to override -verbose or -csv_file, which enable them).
				m_comp_params.m_compute_stats = false;
				m_comp_params.m_psnr_hvs_m_stats = false;
			}
			else if (opt_match(pArg, "-fast_metrics"))
			{
				m_comp_params.m_use_fast_metrics = 1;
				basisu_set_use_fast_metrics(true);
			}
			else if (opt_match(pArg, "-no_fast_metrics"))
			{
				m_comp_params.m_use_fast_metrics = 0;
				basisu_set_use_fast_metrics(false);
			}
			else if (opt_match(pArg, "-verify_fast_metrics"))
			{
				m_comp_params.m_verify_fast_metrics = true;
				basisu_set_verify_fast_metrics(true);
			}
			else if (opt_match(pArg, "-y_flip"))
				m_comp_params.m_y_flip = true;
			else if (opt_match(pArg, {"-normal_map", "-texture"}))
			{
				// Normal map/plain texture preset - disable all fancy things, linear weights, no sharpening largest blocks, no deblocking awareness.
				m_comp_params.set_srgb_options(false);
								
				m_comp_params.m_no_selector_rdo = true;
				m_comp_params.m_no_endpoint_rdo = true;

				m_comp_params.set_ldr_srgb_channel_weights(false);

				m_comp_params.m_xuastc_ldr_sharpen_mode = (int)xuastc_ldr_sharpen_mode::cDisabled;
				m_comp_params.m_xuastc_ldr_deblocking_mode = (int)xuastc_ldr_deblocking_mode::cDisabled;

				// TODO: Once we support some sort of angular metric, enable them for -normal_map.
			}
			else if (opt_match(pArg, "-photo"))
			{
				// Photo preset (the codec's defaults, opposite of -normal_map/-texture)
				m_comp_params.set_srgb_options(true);

				// -normal_map sets these to true, this preset sets them to false
				m_comp_params.m_no_selector_rdo = false;
				m_comp_params.m_no_endpoint_rdo = false;

				m_comp_params.set_ldr_srgb_channel_weights(true);

				m_comp_params.m_xuastc_ldr_sharpen_mode = (int)xuastc_ldr_sharpen_mode::cDisabled;
				m_comp_params.m_xuastc_ldr_deblocking_mode = (int)xuastc_ldr_deblocking_mode::cUseSCDAndFilteringOnlyLargestBlocks;
			}
			else if (opt_match(pArg, {"-linear", "-tl"}))
			{
				// linear preset (opposite of -srgb)
				m_comp_params.set_srgb_options(false);

				m_comp_params.set_ldr_srgb_channel_weights(false);
			}
			else if (opt_match(pArg, {"-srgb", "-ts"}))
			{
				// sRGB preset (opposite of -linear)
				m_comp_params.set_srgb_options(true);

				m_comp_params.set_ldr_srgb_channel_weights(true);
			}
			else if (opt_match(pArg, "-no_alpha"))
				m_comp_params.m_check_for_alpha = false;
			else if (opt_match(pArg, "-force_alpha"))
				m_comp_params.m_force_alpha = true;
			else if (opt_match(pArg, {"-separate_rg_to_color_alpha", "-seperate_rg_to_color_alpha"})) // was mispelled for a while - whoops!
			{
				m_comp_params.m_swizzle[0] = 0;
				m_comp_params.m_swizzle[1] = 0;
				m_comp_params.m_swizzle[2] = 0;
				m_comp_params.m_swizzle[3] = 1;
				m_separate_rg_active = true;
			}
			else if (opt_match(pArg, "-swizzle"))
			{
				REMAINING_ARGS_CHECK(1);
				const char *swizzle = arg_v[arg_index + 1];
				if (strlen(swizzle) != 4)
				{
					error_printf("Swizzle requires exactly 4 characters (each one of [rgba] or [0123])\n");
					return false;
				}
				uint8_t sw[4];
				for (int i=0; i<4; ++i)
				{
					if ((tolower((unsigned char)swizzle[i]) == 'r') || (swizzle[i] == '0'))
						sw[i] = 0;
					else if ((tolower((unsigned char)swizzle[i]) == 'g') || (swizzle[i] == '1'))
						sw[i] = 1;
					else if ((tolower((unsigned char)swizzle[i]) == 'b') || (swizzle[i] == '2'))
						sw[i] = 2;
					else if ((tolower((unsigned char)swizzle[i]) == 'a') || (swizzle[i] == '3'))
						sw[i] = 3;
					else
					{
						error_printf("Swizzle must be one of [rgba] or [0123]");
						return false;
					}
				}
				memcpy(m_comp_params.m_swizzle, sw, 4);
				m_separate_rg_active = false;
				arg_count++;
			}
			else if (opt_match(pArg, "-renorm"))
				m_comp_params.m_renormalize = true;
			else if (opt_match(pArg, {"-no_multithreading", "-no_threading", "-no_threads"}))
			{
				m_comp_params.m_multithreading = false;
			}
			else if (opt_match(pArg, "-parallel"))
			{
				m_parallel_compression = true;
			}
			else if (opt_match(pArg, "-max_threads"))
			{
				REMAINING_ARGS_CHECK(1);
				if (!cli_int_clamp(pArg, arg_v[arg_index + 1], 1, INT_MAX, m_max_threads)) return false;
				arg_count++;
			}
			else if (opt_match(pArg, "-mipmap"))
				m_comp_params.m_mip_gen = true;
			else if (opt_match(pArg, {"-no_ktx", "-no_dds"}))
				m_no_ktx = true;
			else if (opt_match(pArg, {"-ktx_only", "-dds_only"}))
				m_ktx_only = true;
			else if (opt_match(pArg, "-write_out"))
				m_write_out = true;
			else if (opt_match(pArg, "-tonemap_dither"))
				m_tonemap_dither_flag = true;
			else if (opt_match(pArg, "-format_only"))
			{
				REMAINING_ARGS_CHECK(1);
				if (!cli_int(pArg, arg_v[arg_index + 1], m_unpack_format_only, 0, (int)basist::transcoder_texture_format::cTFTotalTextureFormats - 1)) return false;
				arg_count++;
			}
			else if (opt_match(pArg, "-opencl"))
			{
				m_comp_params.m_use_opencl = true;
			}
			else if (opt_match(pArg, "-mip_scale"))
			{
				REMAINING_ARGS_CHECK(1);
				// Out of range is an error (the param<> would clamp silently), as for -resample_filter_scale.
				float v; if (!cli_flt(pArg, arg_v[arg_index + 1], v, 0.000125f, 4.0f)) return false;
				m_comp_params.m_mip_scale = v;
				arg_count++;
			}
			else if (opt_match(pArg, "-mip_filter"))
			{
				REMAINING_ARGS_CHECK(1);
				// The filter must exist (as basis_compress() checks it, see find_resample_filter()).
				if (find_resample_filter(arg_v[arg_index + 1]) < 0)
				{
					error_printf("-mip_filter: unknown filter \"%s\" (supported: %s)\n", arg_v[arg_index + 1], get_resample_filter_names().c_str());
					return false;
				}
				m_comp_params.m_mip_filter = arg_v[arg_index + 1];
				arg_count++;
			}
			else if (opt_match(pArg, "-mip_renorm"))
				m_comp_params.m_mip_renormalize = true;
			else if (opt_match(pArg, "-mip_clamp"))
				m_comp_params.m_mip_wrapping = false; // the default; kept for scripts (the last of -mip_clamp/-mip_wrap wins)
			else if (opt_match(pArg, "-mip_wrap"))
				m_comp_params.m_mip_wrapping = true;
			else if (opt_match(pArg, "-mip_fast"))
				m_comp_params.m_mip_fast = true;
			else if (opt_match(pArg, "-mip_slow"))
				m_comp_params.m_mip_fast = false;
			else if (opt_match(pArg, "-mip_smallest"))
			{
				REMAINING_ARGS_CHECK(1);
				// Same range as basis_compress() and basisu_pack.
				int v = 0;
				if (!cli_int(pArg, arg_v[arg_index + 1], v, 1, 16384)) return false;
				m_comp_params.m_mip_smallest_dimension = v;
				arg_count++;
			}
			else if (opt_match(pArg, "-mip_srgb"))
				m_comp_params.m_mip_srgb = true;
			else if (opt_match(pArg, "-mip_linear"))
				m_comp_params.m_mip_srgb = false;
			else if (opt_match(pArg, "-userdata0"))
			{
				REMAINING_ARGS_CHECK(1);
				if (!cli_u32(pArg, arg_v[arg_index + 1], m_comp_params.m_userdata0)) return false;
				arg_count++;
			}
			else if (opt_match(pArg, "-userdata1"))
			{
				REMAINING_ARGS_CHECK(1);
				if (!cli_u32(pArg, arg_v[arg_index + 1], m_comp_params.m_userdata1)) return false;
				arg_count++;
			}
			else if (opt_match(pArg, "-framerate"))
			{
				REMAINING_ARGS_CHECK(1);
				double fps = 0;
				if (!parse_float_strict(arg_v[arg_index + 1], -DBL_MAX, DBL_MAX, fps))
				{
					error_printf("%s: expected a number, got \"%s\"\n", pArg, arg_v[arg_index + 1]);
					return false;
				}
				double us_per_frame = 0;
				if (fps > 0)
					us_per_frame = 1000000.0f / fps;
				// Clamped as a double before the cast: a tiny fps gives a huge value (or inf), which doesn't fit an int.
				if (!(us_per_frame < (double)basist::cBASISMaxUSPerFrame))
					us_per_frame = (double)basist::cBASISMaxUSPerFrame;

				m_comp_params.m_us_per_frame = clamp<int>(static_cast<int>(us_per_frame + .5f), 0, basist::cBASISMaxUSPerFrame);
				arg_count++;
			}
			else if (opt_match(pArg, "-cubemap"))
			{
				m_comp_params.m_tex_type = basist::cBASISTexTypeCubemapArray;
				if (m_individual)
					m_individual_off_by_tex_type = true; // only when this option turned per-input mode off (an explicit -tex_array keeps grouping)
				m_individual = false;
			}
			else if (opt_match(pArg, "-tex_type"))
			{
				REMAINING_ARGS_CHECK(1);
				const char* pType = arg_v[arg_index + 1];

				if (strcasecmp(pType, "2d") == 0)
				{
					m_comp_params.m_tex_type = basist::cBASISTexType2D;
					// One 2D texture per input again after an earlier -cubemap/-tex_type that grouped the inputs (an explicit -tex_array still groups them).
					if (m_individual_off_by_tex_type)
						m_individual = true;
					m_individual_off_by_tex_type = false;
				}
				else if (strcasecmp(pType, "2darray") == 0)
				{
					m_comp_params.m_tex_type = basist::cBASISTexType2DArray;
					if (m_individual)
						m_individual_off_by_tex_type = true; // only when this option turned per-input mode off (an explicit -tex_array keeps grouping)
					m_individual = false;
				}
				else if (strcasecmp(pType, "3d") == 0)
				{
					m_comp_params.m_tex_type = basist::cBASISTexTypeVolume;
					if (m_individual)
						m_individual_off_by_tex_type = true; // only when this option turned per-input mode off (an explicit -tex_array keeps grouping)
					m_individual = false;
				}
				else if (strcasecmp(pType, "cubemap") == 0)
				{
					m_comp_params.m_tex_type = basist::cBASISTexTypeCubemapArray;
					if (m_individual)
						m_individual_off_by_tex_type = true; // only when this option turned per-input mode off (an explicit -tex_array keeps grouping)
					m_individual = false;
				}
				else if (strcasecmp(pType, "video") == 0)
				{
					m_comp_params.m_tex_type = basist::cBASISTexTypeVideoFrames;
					if (m_individual)
						m_individual_off_by_tex_type = true; // only when this option turned per-input mode off (an explicit -tex_array keeps grouping)
					m_individual = false;
				}
				else
				{
					error_printf("Invalid texture type: %s\n", pType);
					return false;
				}
				arg_count++;
			}
			else if (opt_match(pArg, "-individual"))
			{
				m_individual = true;
				m_individual_off_by_tex_type = false;
			}
			else if (opt_match(pArg, {"-tex_array", "-texarray"}))
			{
				m_individual = false;
				m_individual_off_by_tex_type = false;
			}
			else if (opt_match(pArg, "-fuzz_testing"))
				m_fuzz_testing = true;
			else if (opt_match(pArg, "-verify_threaded_transcoding"))
				m_verify_threaded_transcoding = true;
			else if (opt_match(pArg, "-csv_file"))
			{
				REMAINING_ARGS_CHECK(1);
				m_csv_file = arg_v[arg_index + 1];
				m_comp_params.m_compute_stats = true;
				m_comp_params.m_psnr_hvs_m_stats = true;

				arg_count++;
			}
			else if (strcmp(pArg, "--") == 0)
			{
				// End of options: every remaining argument is a literal positional filename/argument.
				for (int j = arg_index + 1; j < arg_c; j++)
					m_input_filenames.push_back(arg_v[j]);
				break;
			}
			else if (pArg[0] == '-')
			{
				error_printf("Unrecognized command line option: %s\n", pArg);
				return false;
			}
			else
			{
				// Let's assume it's a source filename, so globbing works
				//error_printf("Unrecognized command line option: %s\n", pArg);
				m_input_filenames.push_back(pArg);
			}

			arg_index += arg_count;
			assert(arg_index <= arg_c);
		}

		if (((int)m_ensure_div4_replicate_given + (int)m_ensure_div4_resize_given + (int)m_ensure_div4_point_given) > 1)
		{
			if (m_ensure_div4_replicate_given && m_ensure_div4_resize_given && m_ensure_div4_point_given)
				error_printf("-ensure_divisible_by_4_replicate, -ensure_divisible_by_4_resize, and -ensure_divisible_by_4_point can't be used together: give only one of them\n");
			else if (m_ensure_div4_replicate_given && m_ensure_div4_resize_given)
				error_printf("-ensure_divisible_by_4_replicate and -ensure_divisible_by_4_resize can't be used together: give only one of them\n");
			else if (m_ensure_div4_replicate_given && m_ensure_div4_point_given)
				error_printf("-ensure_divisible_by_4_replicate and -ensure_divisible_by_4_point can't be used together: give only one of them\n");
			else
				error_printf("-ensure_divisible_by_4_resize and -ensure_divisible_by_4_point can't be used together: give only one of them\n");
			return false;
		}

		if (m_max_endpoints_given != m_max_selectors_given)
		{
			error_printf("-max_endpoints and -max_selectors must be given together (only %s was given)\n", m_max_endpoints_given ? "-max_endpoints" : "-max_selectors");
			return false;
		}

		if (m_comp_params.m_quality_level != -1) // they set the old-style "-q X" option, which is the legacy ETC1S-specific quality level which ranges from [1,255]
		{
			m_comp_params.m_etc1s_max_endpoint_clusters = 0;
			m_comp_params.m_etc1s_max_selector_clusters = 0;
						
			if (basis_tex_format_is_xuastc_ldr(m_comp_params.get_format_mode()))
			{
				warning_printf("Using \"-q [1,255]\" is not recommended for XUASTC LDR, instead use \"-quality [1,100]\"\n");

				// -q also controls XUASTC LDR/XUBC7 weight grid DCT quality level
				if (m_comp_params.m_quality_level < 100)
					m_comp_params.m_xuastc_ldr_use_dct = true;
			}
			else if (basis_tex_format_is_xubc7(m_comp_params.get_format_mode()))
			{
				warning_printf("Using \"-q [1,255]\" is not recommended for XUBC7, instead use \"-quality [1,100]\"\n");
			}
		}
		else if ((!m_comp_params.m_etc1s_max_endpoint_clusters) || (!m_comp_params.m_etc1s_max_selector_clusters))
		{
			m_comp_params.m_etc1s_max_endpoint_clusters = 0;
			m_comp_params.m_etc1s_max_selector_clusters = 0;

			// Don't slam to 128 unless it's ETC1S
			if (m_comp_params.get_format_mode() == basist::basis_tex_format::cETC1S)
				m_comp_params.m_quality_level = 128;
		}
		
		// Ensure mip_srgb is set to match the perceptual flag if the user didn't explicitly set it.
		if (!m_comp_params.m_mip_srgb.was_changed())
		{
			// They didn't specify what colorspace to do mipmap filtering in, so choose sRGB if they've specified that the texture is sRGB.
			// 4/26/2026: m_mip_srgb now defaults to true, unsure if this is needed now.
			if (m_comp_params.m_perceptual)
				m_comp_params.m_mip_srgb = true;
			else
				m_comp_params.m_mip_srgb = false;
		}

		// Handle new-style unified effort and quality levels across all codecs.
		// We have so many codecs now that it's necessary to unify the primary quality/effort controls otherwise it's too confusing.
		// If they've specified either -effort or -quality, assume they want the new unified API.
		// If they haven't specified either, they get the old parameters/options.
		if ((m_effort_level != -1) || (m_quality_level != -1))
		{
			if (m_used_old_style_codec_config_param)
			{
				fmt_warning_printf("Mixing old and new-style (-effort and/or -quality) codec configuration parameters.\nNew-style parameters may overwrite your old-style codec configuration settings.\nPrefer using -effort X and -quality X.\n");
			}
						
			// Set the new-style effort/quality level, but importantly don't override any settings already changed if they haven't explictly specified -effort or -quality.
			// Every format option sets m_hdr (set_format_mode()); with none given the format is still the default, so keep m_hdr unchanged: HDR inputs
			// ("basisu -quality 100 x.exr") then switch to UASTC HDR 4x4 without the "selected LDR format (ETC1S)" warning, as without -quality.
			const bool format_option_given = m_comp_params.m_hdr.was_changed();
			m_comp_params.set_format_mode_and_quality_effort(m_comp_params.get_format_mode(), m_quality_level, m_effort_level, false);
			if (!format_option_given)
				m_comp_params.m_hdr.set_changed(false);
		}
								
		return true;
	}

	bool process_listing_files()
	{
		basisu::vector<std::string> new_input_filenames;
		for (uint32_t i = 0; i < m_input_filenames.size(); i++)
		{
			if (m_input_filenames[i][0] == '@')
			{
				if (!load_listing_file(m_input_filenames[i], new_input_filenames))
					return false;
			}
			else
				new_input_filenames.push_back(m_input_filenames[i]);
		}
		new_input_filenames.swap(m_input_filenames);

		basisu::vector<std::string> new_input_alpha_filenames;
		for (uint32_t i = 0; i < m_input_alpha_filenames.size(); i++)
		{
			if (m_input_alpha_filenames[i][0] == '@')
			{
				if (!load_listing_file(m_input_alpha_filenames[i], new_input_alpha_filenames))
					return false;
			}
			else
				new_input_alpha_filenames.push_back(m_input_alpha_filenames[i]);
		}
		new_input_alpha_filenames.swap(m_input_alpha_filenames);
		
		return true;
	}

	basis_compressor_params m_comp_params;
		
	tool_mode m_mode;

	// Set by parse() for early-exit requests such as -help so main_internal() unwinds cleanly without printing SIMD status.
	bool m_exit_early = false;
	int m_exit_code = EXIT_SUCCESS;

	// -benchmark_single <FORMAT> <EFFORT> <QUALITY> parameters (cBenchmarkSingle).
	basist::basis_tex_format m_benchmark_fmt;
	uint32_t m_benchmark_effort;
	uint32_t m_benchmark_quality;
	// Optional overrides for the codec_benchmark() base path and file index range: -benchmark_path, -benchmark_range.
	// The _set flags record whether the user explicitly overrode them (so HDR can fall back to its own default set).
	std::string m_benchmark_path;
	uint32_t m_benchmark_first;
	uint32_t m_benchmark_last;
	bool m_benchmark_path_set;
	bool m_benchmark_range_set;
	// -benchmark_linear: use linear (not sRGB/perceptual) metrics for the benchmark. Default is sRGB.
	bool m_benchmark_linear;
	// -benchmark_xubc7_encoder [0,7]: XUBC7-only BC7 base encoder selection. 0 = bc7f (default), 1-7 = bc7e_scalar level 0-6.
	uint32_t m_benchmark_xubc7_encoder;
	// -benchmark_xuastc_profile [0,3]: XUASTC LDR entropy syntax/profile. 0 = full arith (default), 1 = hybrid, 2 = full zstd, 3 = uncompressed if enabled.
	uint32_t m_benchmark_xuastc_profile;
	// -benchmark_sweep axis ranges (cBenchmarkSweep). Block index [0,5] (4x4..12x12 squares), effort [0,10], quality [0,10] (x10 -> [1,100]).
	bool m_benchmark_sweep_block_set;
	uint32_t m_benchmark_sweep_block_lo, m_benchmark_sweep_block_hi;
	uint32_t m_benchmark_sweep_effort_lo, m_benchmark_sweep_effort_hi;
	uint32_t m_benchmark_sweep_quality_lo, m_benchmark_sweep_quality_hi;
	std::string m_benchmark_sweep_csv;

	// -gen_random_astc parameters (cGenRandomASTC, implemented in basisu_tool_gen_astc.cpp).
	gen_random_astc_options m_gen_random_astc;

	bool m_ktx2_mode;
	bool m_ktx2_zstandard;
	int m_ktx2_zstandard_level;
	uint32_t m_ktx2_animdata_duration;
	uint32_t m_ktx2_animdata_timescale;
	uint32_t m_ktx2_animdata_loopcount;
		
	basisu::vector<std::string> m_input_filenames;
	basisu::vector<std::string> m_input_alpha_filenames;

	std::string m_output_filename;
	std::string m_output_path;

	// Target texture format string for -export_dds (e.g. "BC1", "BC7", "RGBA32").
	std::string m_export_dds_format;

	// Target output format string for -dds (e.g. "bc7", "a8r8g8b8"); see basisu_tex_pack.h.
	std::string m_dds_format;

	// -dds BC7 packer options (defaults mean "not specified" -> use the dds_export_params default). See basisu_tex_pack.h.
	dds_bc7_encoder m_dds_bc7_encoder = cDDSBC7Encoder_Default;	// which BC7 packer
	int m_dds_bc7f_level = -1;			// 0 = analytical, 1 = partially analytical, 2 = non analytical (bc7f); -1 = unset
	int m_dds_bc7e_scalar_level = -1;	// 0..6 (bc7e_scalar); -1 = unset
	bool m_dds_bc7_exact_opaque_alpha = false;	// -bc7_exact_opaque_alpha: opaque blocks decode alpha 255 exactly (dds_export_params::m_bc7_exact_opaque_alpha)
	bool m_separate_rg_active = false;			// -separate_rg_to_color_alpha active (cleared by an explicit -swizzle)

	// Target texture format string for -export_ktx (e.g. "BC7", "ETC2_RGB", "ETC2" (= ETC2_RGBA), "ASTC_6x6").
	std::string m_export_ktx_format;

	int m_unpack_format_only;

	std::string m_multifile_printf;
	uint32_t m_multifile_first;
	uint32_t m_multifile_num;

	std::string m_csv_file;

	std::string m_test_file_dir;
	bool m_test_dir_explicit = false;	// true if -test_dir was explicitly given (so -test_codecs can default to test_files)
	uint32_t m_test_metrics_seed = 0x5EED2026u;

	// When true, -test_xuastc runs the compressor across all block sizes and prints the
	// expected-value tables (to copy/paste into the code) instead of validating.
	bool m_xuastc_test_dump = false;

	// -test_codecs: optional codec name filter (token-boundary, case-insensitive), e.g. "ETC1S", "XUASTC", "ASTC", "HDR".
	std::string m_codec_filter;
	// -test_codecs_gen: output .inl path (defaults to "basisu_tool_test_codecs.inl").
	std::string m_test_codecs_gen_filename;
	// -test_determinism_regen: output .inl path (defaults to "basisu_determinism_goldens.inl").
	std::string m_test_determinism_regen_filename;
	bool m_test_determinism_verbose = false;
	bool m_explicit_debug = false;
	bool m_verbose_flag = false;

	uint32_t m_max_threads;
		
	bool m_individual;
	bool m_no_ktx;
	bool m_ktx_only;
	bool m_write_out;
	bool m_etc1_only;
	bool m_fuzz_testing;
	bool m_verify_threaded_transcoding;
	bool m_compare_ssim;
	bool m_compare_plot;

	// -dump_image_stats / -dump_pixel / -dump_block (diagnostic image inspection; see image_stats_mode())
	bool m_dump_image_stats;
	int m_dump_pixel_x, m_dump_pixel_y;		// -1 == not requested
	int m_dump_block_x, m_dump_block_y;		// -1 == not requested (4x4 texel block coords)
	int m_stats_region_x, m_stats_region_y, m_stats_region_w, m_stats_region_h;	// -1 == stats cover the whole image; otherwise restrict to this rectangle
	int m_extract_channel;					// -extract_channel: 0=R,1=G,2=B,3=A; -1 == not requested
	int m_extract_swizzle[4] = { 0, 1, 2, 3 };	// -extract_swizzle: source channel index feeding each output R/G/B/A (identity by default)
	int m_extract_swizzle_count = -1;		// number of swizzle tokens given (1..4); -1 == not requested. Output channels >= count pass through unchanged
	std::string m_extract_filename;			// output PNG for -extract_channel / -extract_swizzle / -extract_region
	int m_extract_region_x, m_extract_region_y, m_extract_region_w, m_extract_region_h;	// region rectangle; w<=0 means "whole image" (optional for -extract_channel/-extract_swizzle, required for -extract_region)
	int m_extract_color_xform = cExtractXformNone;	// optional sRGB<->linear transform applied to the extracted output
	bool m_extract_xform_alpha = false;		// default: transform RGB only (A passes through); true == also transform the alpha channel
	bool m_parallel_compression;
	bool m_tonemap_dither_flag;
	bool m_xuastc_ldr_disable_bc7_transcoding;
	bool m_no_full_etc2_transcoding;	// -no_full_etc2_transcoding: cDecodeFlagsNoFullETC2Encoder
	bool m_bc7_exact_opaque_alpha_transcoding;	// -bc7_exact_opaque_alpha_transcoding: cDecodeFlagsBC7ExactOpaqueAlpha
	bool m_etc1s_hq_chroma_filtering;	// -etc1s_hq_chroma_filtering / -no_etc1s_hq_chroma_filtering (default, last wins): cDecodeFlagsETC1SHighQualityChromaFiltering
	bool m_higher_quality_transcoding;
	bool m_transcode_force_deblocking;
	bool m_transcode_disable_deblocking; 
	// -transcode_channels c0 c1 (see get_transcode_channels_from_options()). Source channels (0-3 = R,G,B,A) for BC4/EAC R11 (channel0) and BC5/EAC RG11 (both). -1 = auto (the default): BC4/R11 R; BC5/RG11 R,G, or R,A if a .ktx2/.basis written by basisu has alpha.
	// Ignored by the transcoder for other targets and HDR. Defaults: .ktx2/.basis BC5/RG11 R,A if the file has alpha, else R,G; other files R,G.
	int m_transcode_channel0 = -1;
	int m_transcode_channel1 = -1;
	
	int m_effort_level;
	int m_quality_level; // new-style -quality X
	bool m_used_old_style_codec_config_param; // true if the user has specified low-level or old-style codec configuration parameters
};

// The -multifile_printf string is used as the format string of snprintf(), with a single uint32_t argument (the file index).
// Accepts any text, "%%" escapes, and exactly one integer conversion: '%' [flags: '-', '+', ' ', '0'] [width: 1-3 digits] ['.' precision: 0-3 digits] then one of u d i x X.
// Anything else (%s, %n, %p, '*', length modifiers, a 2nd conversion, a trailing '%') is rejected: it would be undefined behavior.
static bool is_valid_multifile_printf(const std::string& fmt)
{
	uint32_t total_conversions = 0;

	for (size_t i = 0; i < fmt.size(); i++)
	{
		if (fmt[i] != '%')
			continue;

		i++;
		if ((i < fmt.size()) && (fmt[i] == '%'))
			continue;

		while ((i < fmt.size()) && ((fmt[i] == '-') || (fmt[i] == '+') || (fmt[i] == ' ') || (fmt[i] == '0')))
			i++;

		uint32_t num_digits = 0;
		while ((i < fmt.size()) && (fmt[i] >= '0') && (fmt[i] <= '9'))
		{
			i++;
			num_digits++;
		}
		if (num_digits > 3)
			return false;

		if ((i < fmt.size()) && (fmt[i] == '.'))
		{
			i++;
			num_digits = 0;
			while ((i < fmt.size()) && (fmt[i] >= '0') && (fmt[i] <= '9'))
			{
				i++;
				num_digits++;
			}
			if (num_digits > 3)
				return false;
		}

		if (i >= fmt.size())
			return false;

		const char c = fmt[i];
		if ((c != 'u') && (c != 'd') && (c != 'i') && (c != 'x') && (c != 'X'))
			return false;

		total_conversions++;
	}

	return total_conversions == 1;
}

static bool expand_multifile(command_line_params &opts)
{
	if (!opts.m_multifile_printf.size())
		return true;
	
	if (!opts.m_multifile_num)
	{
		error_printf("-multifile_printf specified, but not -multifile_num\n");
		return false;
	}
	
	std::string fmt(opts.m_multifile_printf);
	// Workaround for MSVC debugger issues. Questionable to leave in here.
	size_t x = fmt.find_first_of('!');
	if (x != std::string::npos)
		fmt[x] = '%';

	if (string_find_right(fmt, '%') == -1)
	{
		error_printf("Must include C-style printf() format character '%%' in -multifile_printf string\n");
		return false;
	}

	if (!is_valid_multifile_printf(fmt))
	{
		error_printf("Invalid -multifile_printf string \"%s\": it must contain exactly one integer conversion (%%u, %%d, %%i, %%x or %%X, with optional flags '-+ 0', a width and a precision of up to 3 digits each), and '%%%%' for a literal '%%'\n", fmt.c_str());
		return false;
	}
		
	// The end in 64 bits: first + num can't wrap (both are range checked at parse time, so every index fits in a uint32_t).
	const uint64_t multifile_end = (uint64_t)opts.m_multifile_first + opts.m_multifile_num;
	for (uint64_t i = opts.m_multifile_first; i < multifile_end; i++)
	{
		char buf[1024];
		// snprintf on all platforms (sprintf_s aborts via the invalid parameter handler on overflow): reject expansions that don't fit
		const int n = snprintf(buf, sizeof(buf), fmt.c_str(), (uint32_t)i);
		if ((n < 0) || (n >= (int)sizeof(buf)))
		{
			error_printf("-multifile_printf: expanded filename is too long (must be < %u characters)\n", (uint32_t)sizeof(buf));
			return false;
		}

		if (buf[0])
			opts.m_input_filenames.push_back(buf);
	}

	return true;
}

static uint32_t get_transcode_flags_from_options(const command_line_params& opts)
{
	uint32_t transcode_flags = opts.m_higher_quality_transcoding ? basist::cDecodeFlagsHighQuality : 0;

	if (opts.m_transcode_disable_deblocking)
		transcode_flags |= basist::cDecodeFlagsNoDeblockFiltering;
	else if (opts.m_transcode_force_deblocking)
		transcode_flags |= basist::cDecodeFlagsForceDeblockFiltering;

	if (opts.m_xuastc_ldr_disable_bc7_transcoding)
		transcode_flags |= basist::cDecodeFlagXUASTCLDRDisableFastBC7Transcoding;
	if (opts.m_no_full_etc2_transcoding)
		transcode_flags |= basist::cDecodeFlagsNoFullETC2Encoder;
	if (opts.m_bc7_exact_opaque_alpha_transcoding)
		transcode_flags |= basist::cDecodeFlagsBC7ExactOpaqueAlpha;
	if (opts.m_etc1s_hq_chroma_filtering)
		transcode_flags |= basist::cDecodeFlagsETC1SHighQualityChromaFiltering;

	return transcode_flags;
}

// -transcode_channels c0 c1: the channel0/channel1 every user-file transcode gets (.ktx2/.basis/.dds -unpack/-validate, -export_dds/-export_ktx),
// like get_transcode_flags_from_options() for the decode flags. Source channels (0-3 = R,G,B,A) for BC4/EAC R11 (channel0) and BC5/EAC RG11 (both). -1 = auto (the default): BC4/R11 R; BC5/RG11 R,G, or R,A if a .ktx2/.basis written by basisu has alpha.
struct transcode_channels
{
	int m_c0;
	int m_c1;
};

static transcode_channels get_transcode_channels_from_options(const command_line_params& opts)
{
	return { opts.m_transcode_channel0, opts.m_transcode_channel1 };
}

// For a .ktx2/.basis (Basis-family) source: true if the explicit -transcode_channels can't be honoured for fmt, with the reason in msg. The only such
// case: channel 3 (alpha) for BC4/BC5/EAC R11/EAC RG11 from an ETC1S file without alpha slices (the other Basis-family codecs always decode RGBA). The
// transcoder then fails (no assert); this lets -unpack/-validate/-export_* say why instead of a generic transcode failure.
static bool transcode_channels_unavailable(const transcode_channels& chans, basist::transcoder_texture_format fmt, bool etc1s, bool has_alpha, std::string& msg)
{
	const bool one = (fmt == basist::transcoder_texture_format::cTFBC4_R) || (fmt == basist::transcoder_texture_format::cTFETC2_EAC_R11);
	const bool two = (fmt == basist::transcoder_texture_format::cTFBC5_RG) || (fmt == basist::transcoder_texture_format::cTFETC2_EAC_RG11);
	if ((!etc1s) || (has_alpha) || ((!one) && (!two)))
		return false;

	const bool c0_alpha = (chans.m_c0 == 3), c1_alpha = (two) && (chans.m_c1 == 3);
	if ((!c0_alpha) && (!c1_alpha))
		return false;

	msg = string_format("-transcode_channels %i %i: channel 3 (alpha) requested as %s of %s, but the source has no alpha (ETC1S without alpha slices)",
		chans.m_c0, chans.m_c1, c0_alpha ? "channel0" : "channel1", basist::basis_get_format_name(fmt));
	return true;
}

// -unpack/-validate: the output "slots" of the per-format loops. Slots 0 .. cTFTotalTextureFormats - 1 are the transcoder_texture_format values. Slot
// UNPACK_SLOT_ASTC_4X4_DEBLOCKED is a second ASTC LDR 4x4 output set of XUASTC LDR / ASTC LDR files: the CPU deblocked 4x4 re-encode, transcoded with
// the tool's decode flags and only when they deblock it (basisu_transcoder::will_deblock() / ktx2_transcoder::will_deblock()), and written with an
// "ASTC_LDR_4X4_RGBA_DEBLOCKED" name. The plain ASTC LDR 4x4 set of those files is then always transcoded without deblocking (the passthrough of 4x4 files,
// the plain 4x4 re-encode of NxN files), so the two output sets are never ambiguous. (Every ASTC LDR / XUASTC LDR file supports ASTC LDR 4x4.)
static const int UNPACK_SLOT_ASTC_4X4_DEBLOCKED = (int)basist::transcoder_texture_format::cTFTotalTextureFormats;
static const int UNPACK_TOTAL_SLOTS = UNPACK_SLOT_ASTC_4X4_DEBLOCKED + 1;

static basist::transcoder_texture_format unpack_slot_format(int slot)
{
	return (slot == UNPACK_SLOT_ASTC_4X4_DEBLOCKED) ? basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA : static_cast<basist::transcoder_texture_format>(slot);
}

static std::string unpack_slot_name(int slot)
{
	return std::string(basist::basis_get_format_name(unpack_slot_format(slot))) + ((slot == UNPACK_SLOT_ASTC_4X4_DEBLOCKED) ? "_DEBLOCKED" : "");
}

// The last slot + 1 of the loops: -format_only of ASTC LDR 4x4 (or none) also gets the deblocked ASTC LDR 4x4 slot.
static int unpack_last_slot(const command_line_params& opts, int last_format)
{
	if ((opts.m_unpack_format_only == -1) || (opts.m_unpack_format_only == (int)basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA))
		return UNPACK_TOTAL_SLOTS;
	return last_format;
}

// Is the slot transcoded (and written) for a file of src_fmt, and with which decode flags? will_deblock: the deblocking query of the file's container
// (ktx2_transcoder::will_deblock() for KTX2, basisu_transcoder::will_deblock() for .basis) for ASTC LDR 4x4 with transcode_flags.
static bool unpack_slot_enabled(int slot, int last_format, basist::basis_tex_format src_fmt, uint32_t transcode_flags, bool will_deblock, uint32_t& slot_flags)
{
	slot_flags = transcode_flags;
	const bool astc_ldr_src = basist::basis_tex_format_is_xuastc_ldr(src_fmt) || basist::basis_tex_format_is_astc_ldr(src_fmt);
	if (slot == UNPACK_SLOT_ASTC_4X4_DEBLOCKED)
		return astc_ldr_src && will_deblock;
	if (slot >= last_format)
		return false;
	const basist::transcoder_texture_format fmt = unpack_slot_format(slot);
	if ((basist::basis_transcoder_format_is_uncompressed(fmt)) || (!basis_is_format_supported(fmt, src_fmt)) || (fmt == basist::transcoder_texture_format::cTFBC7_ALT))
		return false;
	if ((astc_ldr_src) && (fmt == basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA))
		slot_flags = (transcode_flags & ~(uint32_t)basist::cDecodeFlagsForceDeblockFiltering) | basist::cDecodeFlagsNoDeblockFiltering;
	return true;
}

// Is the uncompressed format fmt written (and, under -validate, transcoded) by the KTX2/.basis unpackers' uncompressed loops? Only where the transcoder
// supports it for the file's format src_fmt (it may not, e.g. in a BASISD_SUPPORT_XUASTC=0 build); without -format_only all of those are, with
// -format_only N only N's.
static bool unpack_uncompressed_wanted(const command_line_params& opts, basist::transcoder_texture_format fmt, basist::basis_tex_format src_fmt)
{
	if (!basist::basis_is_format_supported(fmt, src_fmt))
		return false;
	return (opts.m_unpack_format_only == -1) || (opts.m_unpack_format_only == (int)fmt);
}

// The option that set m_unpack_format_only, for error messages: "-etc1_only", or "-format_only N" (also when a later -format_only overrode -etc1_only).
static std::string unpack_format_only_option(const command_line_params& opts)
{
	if ((opts.m_etc1_only) && (opts.m_unpack_format_only == (int)basist::transcoder_texture_format::cTFETC1_RGB))
		return "-etc1_only";
	return string_format("-format_only %i", opts.m_unpack_format_only);
}

// The error for -format_only 7 (BC7_ALT), in every container: it's a legacy alias of BC7_RGBA, whose outputs are written as BC7_RGBA's.
static void unpack_format_only_bc7_alt_error()
{
	error_printf("-format_only %i is a legacy alias of BC7_RGBA, use -format_only %i\n", (int)basist::transcoder_texture_format::cTFBC7_ALT,
		(int)basist::transcoder_texture_format::cTFBC7_RGBA);
}

// -format_only N (or -etc1_only) for a KTX2/.basis file: N must be one of the file's outputs, i.e. a compressed slot (unpack_slot_enabled()) or one of the
// uncompressed targets of the file's kind (RGBA_HALF/RGB_HALF/RGB_9E5 for HDR sources, RGBA32/RGB565/BGR565/RGBA4444 for LDR sources) that the transcoder
// supports for it. Anything else is an error, rather than a "Success" that wrote nothing.
static bool unpack_check_format_only(const command_line_params& opts, basist::basis_tex_format src_fmt, bool is_hdr, const char* pContainer)
{
	if (opts.m_unpack_format_only == -1)
		return true;

	const basist::transcoder_texture_format fmt = static_cast<basist::transcoder_texture_format>(opts.m_unpack_format_only);

	bool supported = (fmt != basist::transcoder_texture_format::cTFBC7_ALT) && basist::basis_is_format_supported(fmt, src_fmt);
	if ((supported) && (basist::basis_transcoder_format_is_uncompressed(fmt)))
		supported = (basist::basis_transcoder_format_is_hdr(fmt) == is_hdr);

	if (!supported)
	{
		if (fmt == basist::transcoder_texture_format::cTFBC7_ALT)
			unpack_format_only_bc7_alt_error();
		else
			error_printf("%s (%s) is not a supported target format for this %s file (%s source)\n", unpack_format_only_option(opts).c_str(),
				basist::basis_get_format_name(fmt), pContainer, basist::basis_get_tex_format_name(src_fmt));
		return false;
	}

	return true;
}

static bool compress_mode(command_line_params &opts)
{
	uint32_t num_threads = 1;

	if (opts.m_comp_params.m_multithreading)
	{
		// We use std::thread::hardware_concurrency() as a hint to determine the default # of threads to put into a pool.
		num_threads = get_num_hardware_threads();
		if (num_threads < 1)
			num_threads = 1;
		if (num_threads > opts.m_max_threads)
			num_threads = opts.m_max_threads;
	}

	// num_threads is the total thread pool size, *including* the calling thread. So 1=no extra threads.
	job_pool compressor_jpool(opts.m_parallel_compression ? 1 : num_threads);
	if (!opts.m_parallel_compression)
		opts.m_comp_params.m_pJob_pool = &compressor_jpool;
		
	if (!expand_multifile(opts))
	{
		error_printf("-multifile expansion failed!\n");
		return false;
	}

	if (!opts.m_input_filenames.size())
	{
		error_printf("No input files to process!\n");
		return false;
	}

	// -alpha_file with HDR output: HDR has no alpha (always 1.0, by design), and basis_compressor would drop the alpha files without a message.
	// The output is HDR when an HDR format was picked (m_hdr) or an input is HDR (.exr/.hdr, or a half/float .dds: those switch to HDR or fail).
	// Individual mode checks each input that has an alpha file; otherwise all inputs make one output.
	if (opts.m_input_alpha_filenames.size())
	{
		bool any_hdr = false;
		for (uint32_t i = 0; (i < opts.m_input_filenames.size()) && !any_hdr; i++)
		{
			if ((opts.m_individual) && ((i >= opts.m_input_alpha_filenames.size()) || (!opts.m_input_alpha_filenames[i].size())))
				continue;

			const char* pFn = opts.m_input_filenames[i].c_str();
			bool dds_hdr = false;
			const bool is_dds = (strcasecmp(string_get_extension(opts.m_input_filenames[i]).c_str(), "dds") == 0);
			if (opts.m_comp_params.m_hdr || is_image_filename_hdr(pFn) || (is_dds && peek_dds_is_hdr(pFn, dds_hdr) && dds_hdr))
				any_hdr = true;
		}

		if (any_hdr)
		{
			error_printf("-alpha_file isn't supported for HDR output (HDR has no alpha)\n");
			return false;
		}
	}

	// Catch the common mistake of a .basis/.ktx2 output filename that contradicts the output container (KTX2 by default, see -ktx2/-basis), which
	// would write a mislabelled file. Other (or no) extensions aren't checked, so custom names still work.
	if (opts.m_output_filename.size())
	{
		const std::string ext(string_tolower(string_get_extension(opts.m_output_filename)));
		if (((ext == "basis") && (opts.m_ktx2_mode)) || ((ext == "ktx2") && (!opts.m_ktx2_mode)))
		{
			error_printf("Output file \"%s\" has a .%s extension, but the output format is %s (use %s)\n", opts.m_output_filename.c_str(), ext.c_str(),
				opts.m_ktx2_mode ? ".ktx2" : ".basis", opts.m_ktx2_mode ? "-basis" : "-ktx2");
			return false;
		}
	}

	// Disabled stripes (-xuastc_no_stripes, -xuastc_25_compatible, -xuastc_max_stripes 0/1) win over -xuastc_force_stripes, whatever their order: say so if both were given.
	if ((opts.m_comp_params.m_xuastc_ldr_force_stripes >= 2) && (opts.m_comp_params.m_xuastc_ldr_max_stripes < 2))
	{
		warning_printf("-xuastc_force_stripes %u is ignored: stripes are disabled (-xuastc_no_stripes, -xuastc_25_compatible, or -xuastc_max_stripes 0/1)\n",
			(uint32_t)opts.m_comp_params.m_xuastc_ldr_force_stripes);
	}

	// The output filename of file_index (-output_file, else <input base>.ktx2/.basis, in -output_path if given).
	auto get_output_filename = [&opts](size_t file_index) -> std::string
	{
		if (opts.m_output_filename.size())
			return opts.m_output_filename;

		std::string filename;

		string_get_filename(opts.m_input_filenames[file_index].c_str(), filename);
		string_remove_extension(filename);

		if (opts.m_ktx2_mode)
			filename += ".ktx2";
		else
			filename += ".basis";

		if (opts.m_output_path.size())
			string_combine_path(filename, opts.m_output_path.c_str(), filename.c_str());

		return filename;
	};

	// Never overwrite an input (source or alpha source image) with an output (.basis/.KTX2 or -csv_file), checked before anything is written.
	{
		basisu::vector<std::string> all_inputs(opts.m_input_filenames);
		all_inputs.append(opts.m_input_alpha_filenames);

		const file_registry input_set(all_inputs);
		const size_t total_outputs = (opts.m_individual ? opts.m_input_filenames.size() : 1U);
		for (size_t file_index = 0; file_index < total_outputs; file_index++)
			if (!basisu::check_output_not_input(get_output_filename(file_index), input_set, all_inputs))
				return false;

		if ((opts.m_csv_file.size()) && (!basisu::check_output_not_input(opts.m_csv_file, input_set, all_inputs)))
			return false;
	}

	basis_compressor_params &params = opts.m_comp_params;

	if (opts.m_ktx2_mode)
	{
		params.m_create_ktx2_file = true;
		if (opts.m_ktx2_zstandard)
			params.m_ktx2_uastc_supercompression = basist::KTX2_SS_ZSTANDARD;
		else
			params.m_ktx2_uastc_supercompression = basist::KTX2_SS_NONE;
				
		if (params.m_tex_type == basist::basis_texture_type::cBASISTexTypeVideoFrames)
		{
			// Create KTXanimData key value entry
			// TODO: Move this to basisu_comp.h
			basist::key_value kv;

			const char* pAD = "KTXanimData";
			kv.m_key.resize(strlen(pAD) + 1);
			strcpy((char*)kv.m_key.data(), pAD);
			
			basist::ktx2_animdata ad;
			ad.m_duration = opts.m_ktx2_animdata_duration;
			ad.m_timescale = opts.m_ktx2_animdata_timescale;
			ad.m_loopcount = opts.m_ktx2_animdata_loopcount;

			kv.m_value.resize(sizeof(ad));
			memcpy(kv.m_value.data(), &ad, sizeof(ad));

			params.m_key_values.push_back(kv);
		}
		
		// TODO- expose this to command line.
		params.m_ktx2_zstd_supercompression_level = opts.m_ktx2_zstandard_level;
	}

	params.m_read_source_images = true;
	params.m_write_output_basis_or_ktx2_files = true;
	
	// Get the transcode/decode flags used when validating the output by calling the transcoder from the options.
	params.m_transcode_flags = get_transcode_flags_from_options(opts);
	
	const size_t total_files = (opts.m_individual ? opts.m_input_filenames.size() : 1U);

	// Checked before the -csv_file fopen (moved 2026-11-30, clang static analysis): this error return used to leak the CSV FILE
	// and leave the CSV truncated to its header.
	if ((opts.m_individual) && (opts.m_output_filename.size()))
	{
		if (total_files > 1)
		{
			error_printf("-output_file specified in individual mode, but multiple input files have been specified which would cause the output file to be written multiple times.\n");
			return false;
		}
	}

	FILE *pCSV_file = nullptr;
	if (opts.m_csv_file.size())
	{
		//pCSV_file = fopen_safe(opts.m_csv_file.c_str(), "a");
		pCSV_file = fopen_safe(opts.m_csv_file.c_str(), "w");
		if (!pCSV_file)
		{
			error_printf("Failed opening CVS file \"%s\"\n", opts.m_csv_file.c_str());
			return false;
		}
		fprintf(pCSV_file, "Filename, Size, Slices, Width, Height, HasAlpha, BitsPerTexel, Slice0RGBAvgPSNR, Slice0RGBAAvgPSNR, Slice0Luma709PSNR, Slice0BestETC1SLuma709PSNR, Q, CL, Time, RGBAvgPSNRMin, RGBAvgPSNRAvg, AAvgPSNRMin, AAvgPSNRAvg, Luma709PSNRMin, Luma709PSNRAvg\n");
	}

	printf("Processing %u total file(s)\n", (uint32_t)opts.m_input_filenames.size());
				
	interval_timer all_tm;
	all_tm.start();

	basisu::vector<basis_compressor_params> comp_params_vec;

	bool result = true;

	uint32_t total_successes = 0, total_failures = 0;

	for (size_t file_index = 0; file_index < total_files; file_index++)
	{
		if (opts.m_individual)
		{
			params.m_source_filenames.resize(1);
			params.m_source_filenames[0] = opts.m_input_filenames[file_index];

			if (file_index < opts.m_input_alpha_filenames.size())
			{
				params.m_source_alpha_filenames.resize(1);
				params.m_source_alpha_filenames[0] = opts.m_input_alpha_filenames[file_index];

				if (params.m_status_output)
					printf("Processing source file \"%s\", alpha file \"%s\"\n", params.m_source_filenames[0].c_str(), params.m_source_alpha_filenames[0].c_str());
			}
			else
			{
				params.m_source_alpha_filenames.resize(0);

				if (params.m_status_output)
					printf("Processing source file \"%s\"\n", params.m_source_filenames[0].c_str());
			}
		}
		else
		{
			params.m_source_filenames = opts.m_input_filenames;
			params.m_source_alpha_filenames = opts.m_input_alpha_filenames;
		}
								
		params.m_out_filename = get_output_filename(file_index);

		if (opts.m_parallel_compression)
		{
			comp_params_vec.push_back(params);
		}
		else
		{
			basis_compressor c;

			if (!c.init(opts.m_comp_params))
			{
				error_printf("basis_compressor::init() failed!\n");

				if (pCSV_file)
				{
					fclose(pCSV_file);
					pCSV_file = nullptr;
				}

				return false;
			}

			interval_timer tm;
			tm.start();

			basis_compressor::error_code ec = c.process();

			tm.stop();

			if (ec == basis_compressor::cECSuccess)
			{
				total_successes++;

				if (params.m_status_output)
				{
					fmt_printf("Compression succeeded to file \"{}\" size {} bytes in {3.3} secs, {3.3} bits/texel\n",
						params.m_out_filename.c_str(),
						opts.m_ktx2_mode ? (uint64_t)c.get_output_ktx2_file().size() : (uint64_t)c.get_output_basis_file().size(),
						tm.get_elapsed_secs(),
						opts.m_ktx2_mode ? c.get_ktx2_bits_per_texel() : c.get_basis_bits_per_texel());
				}
			}
			else
			{
				total_failures++;

				result = false;

				if (!params.m_status_output)
				{
					error_printf("Compression failed on file \"%s\"\n", params.m_out_filename.c_str());
				}

				bool exit_flag = true;

				switch (ec)
				{
				case basis_compressor::cECFailedInvalidParameters:
				{
					error_printf("Invalid compressor parameters (internal error)\n");
					
					if (opts.m_individual)
						exit_flag = false;

					break;
				}
				case basis_compressor::cECFailedReadingSourceImages:
				{
					error_printf("Compressor failed reading a source image!\n");

					if (opts.m_individual)
						exit_flag = false;

					break;
				}
				case basis_compressor::cECFailedValidating:
					error_printf("Compressor failed 2darray/cubemap/video validation checks!\n");
					break;
				case basis_compressor::cECFailedEncodeUASTC:
					error_printf("Compressor UASTC encode failed!\n");
					break;
				case basis_compressor::cECFailedFrontEnd:
					error_printf("Compressor frontend stage failed!\n");
					break;
				case basis_compressor::cECFailedFrontendExtract:
					error_printf("Compressor frontend data extraction failed!\n");
					break;
				case basis_compressor::cECFailedBackend:
					error_printf("Compressor backend stage failed!\n");
					break;
				case basis_compressor::cECFailedCreateBasisFile:
					error_printf("Compressor failed creating Basis file data!\n");
					break;
				case basis_compressor::cECFailedWritingOutput:
					error_printf("Compressor failed writing to output Basis file!\n");
					break;
				case basis_compressor::cECFailedUASTCRDOPostProcess:
					error_printf("Compressor failed during the UASTC post process step!\n");
					break;
				case basis_compressor::cECFailedCreateKTX2File:
					error_printf("Compressor failed creating KTX2 file data!\n");
					break;
				default:
					error_printf("basis_compress::process() failed!\n");
					break;
				}

				if (exit_flag)
				{
					if (pCSV_file)
					{
						fclose(pCSV_file);
						pCSV_file = nullptr;
					}

					return false;
				}
			}

			if ((pCSV_file) && (c.get_stats().size()))
			{
				if (c.get_stats().size())
				{
					float rgb_avg_psnr_min = 1e+9f, rgb_avg_psnr_avg = 0.0f;
					float a_avg_psnr_min = 1e+9f, a_avg_psnr_avg = 0.0f;
					float luma_709_psnr_min = 1e+9f, luma_709_psnr_avg = 0.0f;

					for (size_t slice_index = 0; slice_index < c.get_stats().size(); slice_index++)
					{
						rgb_avg_psnr_min = basisu::minimum(rgb_avg_psnr_min, c.get_stats()[slice_index].m_basis_rgb_avg_psnr);
						rgb_avg_psnr_avg += c.get_stats()[slice_index].m_basis_rgb_avg_psnr;

						a_avg_psnr_min = basisu::minimum(a_avg_psnr_min, c.get_stats()[slice_index].m_basis_a_avg_psnr);
						a_avg_psnr_avg += c.get_stats()[slice_index].m_basis_a_avg_psnr;

						luma_709_psnr_min = basisu::minimum(luma_709_psnr_min, c.get_stats()[slice_index].m_basis_luma_709_psnr);
						luma_709_psnr_avg += c.get_stats()[slice_index].m_basis_luma_709_psnr;
					}

					rgb_avg_psnr_avg /= c.get_stats().size();
					a_avg_psnr_avg /= c.get_stats().size();
					luma_709_psnr_avg /= c.get_stats().size();

					// Q is params.m_quality_level, an int (-1 = not set, the default for non-ETC1S formats), so it is printed with %i.
					fprintf(pCSV_file, "\"%s\", %u, %u, %u, %u, %u, %f, %f, %f, %f, %f, %i, %i, %f, %f, %f, %f, %f, %f, %f\n",
						params.m_out_filename.c_str(),
						(uint32_t)c.get_basis_file_size(),
						(uint32_t)c.get_stats().size(),
						c.get_stats()[0].m_width, c.get_stats()[0].m_height, (uint32_t)c.get_any_source_image_has_alpha(),
						c.get_basis_bits_per_texel(),
						c.get_stats()[0].m_basis_rgb_avg_psnr,
						c.get_stats()[0].m_basis_rgba_avg_psnr,
						c.get_stats()[0].m_basis_luma_709_psnr,
						c.get_stats()[0].m_best_etc1s_luma_709_psnr,
						params.m_quality_level, (int)params.m_etc1s_compression_level, tm.get_elapsed_secs(),
						rgb_avg_psnr_min, rgb_avg_psnr_avg,
						a_avg_psnr_min, a_avg_psnr_avg,
						luma_709_psnr_min, luma_709_psnr_avg);
					fflush(pCSV_file);
				}
			}

			//if ((opts.m_individual) && (params.m_status_output))
			//	printf("\n");

		} // if (opts.m_parallel_compression)

	} // file_index

	if (opts.m_parallel_compression)
	{
		basisu::vector<parallel_results> results;

		bool any_failed = basis_parallel_compress(
			num_threads,
			comp_params_vec,
			results);
		BASISU_NOTE_UNUSED(any_failed);
				
		for (uint32_t i = 0; i < comp_params_vec.size(); i++)
		{
			if (results[i].m_error_code != basis_compressor::cECSuccess)
			{
				result = false;

				total_failures++;

				error_printf("File %u (first source image: \"%s\", output file: \"%s\") failed with error code %i!\n", i, 
					comp_params_vec[i].m_source_filenames[0].c_str(), 
					comp_params_vec[i].m_out_filename.c_str(),
					(int)results[i].m_error_code);
			}
			else
			{
				total_successes++;
			}
		}
				
	} // if (opts.m_parallel_compression)

	printf("Total successes: %u failures: %u\n", total_successes, total_failures);
		
	all_tm.stop();

	if (total_files > 1)
		printf("Total compression time: %3.3f secs\n", all_tm.get_elapsed_secs());

	if (pCSV_file)
	{
		fclose(pCSV_file);
		pCSV_file = nullptr;
	}

	return result;
}

// The tool's transcoder job pool adapter also counts the tasks queued into it, so -verify_threaded_transcoding can report how many of its
// transcodes actually ran multithreaded (queued at least one task). Tiny levels (<= 64 source blocks by default) transcode serially. Above that, striped
// levels thread their stripe decode, while unstriped levels thread only the banded deblocking/4x4 encode/PVRTC1 encode, when the level is large enough
// for at least 2 bands (see transcoder_job_pool in basisu_transcoder.h).
static std::atomic<uint64_t> g_total_transcode_tasks_queued(0);

class counting_transcoder_job_pool_adapter : public transcoder_job_pool_adapter
{
public:
	explicit counting_transcoder_job_pool_adapter(job_pool& jpool) : transcoder_job_pool_adapter(jpool) { }

	virtual void queue_task(job_group_handle h, job_task_func_ptr pTask, void* pData, uint32_t task_index) noexcept override
	{
		g_total_transcode_tasks_queued++;
		transcoder_job_pool_adapter::queue_task(h, pTask, pData, task_index);
	}
};

// True if every image in images has all its mip levels (unpacking skips levels it can't transcode, e.g. PVRTC1 at non-power-of-2 dims, leaving them
// empty). Multi-image containers (cubemaps, texture arrays) are only written when this holds, since the GPU file writers don't accept empty levels.
static bool are_gpu_images_complete(const basisu::vector<gpu_image_vec>& images)
{
	for (const gpu_image_vec& levels : images)
	{
		if (!levels.size())
			return false;

		for (const gpu_image& level : levels)
			if (!level.get_total_blocks())
				return false;
	}

	return true;
}

// True if each mip level's dimensions are max(1, level 0's dimensions >> level), as the format requires (the GPU file writers assert on a malformed
// chain, so a mismatch means the file is corrupted). Call only on a non-empty chain.
static bool is_gpu_mip_chain_valid(const gpu_image_vec& levels)
{
	for (uint32_t level_index = 1; level_index < levels.size(); level_index++)
	{
		if ((levels[level_index].get_pixel_width() != maximum<uint32_t>(1, levels[0].get_pixel_width() >> level_index)) ||
			(levels[level_index].get_pixel_height() != maximum<uint32_t>(1, levels[0].get_pixel_height() >> level_index)))
			return false;
	}

	return true;
}

// True if every cubemap face has the same dimensions and number of mip levels as the first one, and a valid mip chain. The format requires it, so a
// mismatch means the file is corrupted (the cubemap file writers assert on it). Call only after are_gpu_images_complete() returned true (every face has levels).
static bool are_cubemap_faces_consistent(const basisu::vector<gpu_image_vec>& faces)
{
	for (const gpu_image_vec& levels : faces)
	{
		if ((levels.size() != faces[0].size()) ||
			(levels[0].get_pixel_width() != faces[0][0].get_pixel_width()) ||
			(levels[0].get_pixel_height() != faces[0][0].get_pixel_height()) ||
			(!is_gpu_mip_chain_valid(levels)))
			return false;
	}

	return true;
}

// Format a human-readable summary of active basist::basisu_decode_flags for -stats headers.
static std::string format_transcode_flags_desc(uint32_t flags)
{
	if (!flags)
		return "0x0 (default)";

	struct flag_name_entry { uint32_t m_bit; const char* m_pName; };
	static const flag_name_entry s_flag_names[] =
	{
		{ basist::cDecodeFlagsPVRTCDecodeToNextPow2, "PVRTCDecodeToNextPow2" },
		{ basist::cDecodeFlagsTranscodeAlphaDataToOpaqueFormats, "TranscodeAlphaDataToOpaqueFormats" },
		{ basist::cDecodeFlagsBC1ForbidThreeColorBlocks, "BC1ForbidThreeColorBlocks" },
		{ basist::cDecodeFlagsOutputHasAlphaIndices, "OutputHasAlphaIndices" },
		{ basist::cDecodeFlagsHighQuality, "HighQuality" },
		{ basist::cDecodeFlagsNoDeblockFiltering, "NoDeblockFiltering" },
		{ basist::cDecodeFlagsForceDeblockFiltering, "ForceDeblockFiltering" },
		{ basist::cDecodeFlagXUASTCLDRDisableFastBC7Transcoding, "DisableFastBC7" },
		{ basist::cDecodeFlagsAllowJobPool, "AllowJobPool" },
		{ basist::cDecodeFlagsNoFullETC2Encoder, "NoFullETC2" },
		{ basist::cDecodeFlagsBC7ExactOpaqueAlpha, "BC7ExactOpaqueAlpha" },
		{ basist::cDecodeFlagsETC1SHighQualityChromaFiltering, "ETC1SHQChromaFilter" }
	};

	std::string desc;
	uint32_t remaining = flags;
	for (size_t i = 0; i < BASISU_ARRAY_SIZE(s_flag_names); i++)
	{
		if (flags & s_flag_names[i].m_bit)
		{
			if (!desc.empty())
				desc += " | ";
			desc += s_flag_names[i].m_pName;
			remaining &= ~s_flag_names[i].m_bit;
		}
	}
	if (remaining)
	{
		if (!desc.empty())
			desc += " | ";
		desc += string_format("0x%X", remaining);
	}
	return string_format("0x%X (%s)", flags, desc.c_str());
}

static std::string format_psnr_cell(const image_metrics& m)
{
	if (m.m_max == 0.0)
		return "  lossless";
	return string_format("%7.3f dB", m.m_psnr);
}

static const char* stats_channel_letter(int chan)
{
	switch (chan)
	{
	case 0: return "R";
	case 1: return "G";
	case 2: return "B";
	case 3: return "A";
	default: return "?";
	}
}

static bool is_one_channel_transcoder_fmt(basist::transcoder_texture_format fmt)
{
	return (fmt == basist::transcoder_texture_format::cTFBC4_R) || (fmt == basist::transcoder_texture_format::cTFETC2_EAC_R11);
}

static bool is_two_channel_transcoder_fmt(basist::transcoder_texture_format fmt)
{
	return (fmt == basist::transcoder_texture_format::cTFBC5_RG) || (fmt == basist::transcoder_texture_format::cTFETC2_EAC_RG11);
}

static bool ktx2_format_uses_alpha_to_opaque(const basist::ktx2_transcoder& dec, basist::transcoder_texture_format fmt, uint32_t fmt_flags, bool file_has_alpha)
{
	if ((!file_has_alpha) || ((fmt_flags & basist::cDecodeFlagsTranscodeAlphaDataToOpaqueFormats) == 0))
		return false;
	if (basist::basis_transcoder_format_has_alpha(fmt) || is_one_channel_transcoder_fmt(fmt) || is_two_channel_transcoder_fmt(fmt))
		return false;
	if (fmt == basist::transcoder_texture_format::cTFBC1_RGB)
		return dec.is_etc1s();
	if ((fmt == basist::transcoder_texture_format::cTFRGB565) || (fmt == basist::transcoder_texture_format::cTFBGR565))
		return dec.is_etc1s();
	if (basist::basis_transcoder_format_is_uncompressed(fmt))
		return false;
	return true;
}

static bool compute_crop_dims_and_note(
	const image& ref,
	const image& u,
	uint32_t& out_cmp_w,
	uint32_t& out_cmp_h,
	bool& out_dims_differ,
	std::string& out_crop_note)
{
	const uint32_t ref_w = ref.get_width(), ref_h = ref.get_height();
	const uint32_t u_w = u.get_width(), u_h = u.get_height();
	out_cmp_w = minimum(ref_w, u_w);
	out_cmp_h = minimum(ref_h, u_h);
	out_dims_differ = (u_w != ref_w) || (u_h != ref_h);
	out_crop_note.clear();

	if ((!out_cmp_w) || (!out_cmp_h))
		return false;

	if (out_dims_differ)
	{
		if ((out_cmp_w == ref_w) && (out_cmp_h == ref_h))
			out_crop_note = string_format("[comparing upper-left %ux%u of %ux%u]", out_cmp_w, out_cmp_h, u_w, u_h);
		else
			out_crop_note = string_format("[comparing upper-left %ux%u of %ux%u vs ref %ux%u]", out_cmp_w, out_cmp_h, u_w, u_h, ref_w, ref_h);
	}
	return true;
}

// Compare ref vs u over their overlapping upper-left region (min(w) x min(h)), explicitly cropping when dimensions differ.
static bool calc_cropped_ldr_metrics(
	const image& ref,
	const image& u,
	const command_line_params& opts,
	ldr_image_metrics_all& out_metrics,
	std::string& out_crop_note,
	uint32_t& out_cmp_w,
	uint32_t& out_cmp_h)
{
	bool dims_differ = false;
	if (!compute_crop_dims_and_note(ref, u, out_cmp_w, out_cmp_h, dims_differ, out_crop_note))
	{
		out_metrics.clear();
		return false;
	}

	const image* pRef_cmp = &ref;
	const image* pU_cmp = &u;
	image ref_cropped, u_cropped;
	if (dims_differ)
	{
		if ((ref.get_width() != out_cmp_w) || (ref.get_height() != out_cmp_h))
		{
			ref_cropped = ref;
			ref_cropped.crop(out_cmp_w, out_cmp_h);
			pRef_cmp = &ref_cropped;
		}
		if ((u.get_width() != out_cmp_w) || (u.get_height() != out_cmp_h))
		{
			u_cropped = u;
			u_cropped.crop(out_cmp_w, out_cmp_h);
			pU_cmp = &u_cropped;
		}
	}

	return calc_ldr_image_metrics_all_maybe_fast(*pRef_cmp, *pU_cmp, out_metrics, opts.m_comp_params.m_use_fast_metrics, opts.m_comp_params.m_verify_fast_metrics);
}

static bool print_ktx2_unpack_ldr_stats(
	basist::ktx2_transcoder& dec,
	const command_line_params& opts,
	const basisu::vector<gpu_image_vec> (&gpu_images)[UNPACK_TOTAL_SLOTS][6],
	int first_format,
	int last_format,
	int last_slot,
	uint32_t transcode_flags,
	bool will_deblock_astc_4x4,
	bool srgb_transfer_func_astc_unpacking,
	const transcode_channels& chans)
{
	if (!dec.is_transcode_format_supported(basist::transcoder_texture_format::cTFRGBA32))
	{
		printf("\nNote: -stats skipped: RGBA32 reference transcoding is not supported for this KTX2 format.\n");
		return true;
	}

	const basist::transcoder_texture_format uncomp_16bpp_fmts[3] =
	{
		basist::transcoder_texture_format::cTFRGB565,
		basist::transcoder_texture_format::cTFBGR565,
		basist::transcoder_texture_format::cTFRGBA4444
	};

	// Determine whether deblocking is active strictly from enabled comparison slots (GPU slots and 16bpp uncompressed slots),
	// so -format_only on a non-deblocked passthrough format skips an unused ref_deblocked transcode.
	const bool rgba32_will_deblock = dec.will_deblock(basist::transcoder_texture_format::cTFRGBA32, transcode_flags);
	bool any_deblocking_active = false;

	for (int format_iter = first_format; format_iter < last_slot; format_iter++)
	{
		uint32_t slot_flags = 0;
		if (!unpack_slot_enabled(format_iter, last_format, dec.get_basis_tex_format(), transcode_flags, will_deblock_astc_4x4, slot_flags))
			continue;
		if (dec.will_deblock(unpack_slot_format(format_iter), slot_flags))
			any_deblocking_active = true;
	}

	for (uint32_t i = 0; i < BASISU_ARRAY_SIZE(uncomp_16bpp_fmts); i++)
	{
		if (unpack_uncompressed_wanted(opts, uncomp_16bpp_fmts[i], dec.get_basis_tex_format()) &&
			dec.will_deblock(uncomp_16bpp_fmts[i], transcode_flags))
			any_deblocking_active = true;
	}

	// Always force NoDeblockFiltering on undeblocked_flags so ref_undeblocked is genuinely undeblocked even when
	// -format_only selects only a non-deblocked passthrough format on a file with DeblockFilterID=1.
	const uint32_t undeblocked_flags = (transcode_flags & ~(uint32_t)basist::cDecodeFlagsForceDeblockFiltering) | basist::cDecodeFlagsNoDeblockFiltering;
	const uint32_t deblocked_flags = rgba32_will_deblock
		? transcode_flags
		: ((transcode_flags & ~(uint32_t)basist::cDecodeFlagsNoDeblockFiltering) | basist::cDecodeFlagsForceDeblockFiltering);

	BASISU_ASSERT(!dec.will_deblock(basist::transcoder_texture_format::cTFRGBA32, undeblocked_flags));
	if (any_deblocking_active)
		BASISU_ASSERT(dec.will_deblock(basist::transcoder_texture_format::cTFRGBA32, deblocked_flags));

	printf("\n--- KTX2 Unpack PSNR Stats (LDR, Y=Rec.709, transcode_flags=%s, deblocking=%s) ---\n",
		format_transcode_flags_desc(transcode_flags).c_str(),
		any_deblocking_active ? "active" : "off");

	const uint32_t total_layers = maximum<uint32_t>(1, dec.get_layers());
	const bool file_has_alpha = (dec.get_has_alpha() != 0);

	for (uint32_t layer_index = 0; layer_index < total_layers; layer_index++)
	{
		for (uint32_t level_index = 0; level_index < dec.get_levels(); level_index++)
		{
			for (uint32_t face_index = 0; face_index < dec.get_faces(); face_index++)
			{
				basist::ktx2_image_level_info level_info;
				if (!dec.get_image_level_info(level_info, level_index, layer_index, face_index))
				{
					error_printf("-stats: Failed retrieving image level information (layer %u level %u face %u)!\n", layer_index, level_index, face_index);
					return false;
				}

				const uint32_t orig_w = level_info.m_orig_width;
				const uint32_t orig_h = level_info.m_orig_height;
				const uint32_t total_pixels = orig_w * orig_h;

				image ref_undeblocked(orig_w, orig_h);
				if (!dec.transcode_image_level(level_index, layer_index, face_index, ref_undeblocked.get_ptr(), total_pixels,
					basist::transcoder_texture_format::cTFRGBA32, undeblocked_flags, 0, 0, chans.m_c0, chans.m_c1))
				{
					error_printf("-stats: Failed transcoding RGBA32 (undeblocked) reference for layer %u level %u face %u (%ux%u)!\n",
						layer_index, level_index, face_index, orig_w, orig_h);
					return false;
				}

				image ref_deblocked;
				if (any_deblocking_active)
				{
					ref_deblocked.resize(orig_w, orig_h);
					if (!dec.transcode_image_level(level_index, layer_index, face_index, ref_deblocked.get_ptr(), total_pixels,
						basist::transcoder_texture_format::cTFRGBA32, deblocked_flags, 0, 0, chans.m_c0, chans.m_c1))
					{
						error_printf("-stats: Failed transcoding RGBA32 (deblocked) reference for layer %u level %u face %u (%ux%u)!\n",
							layer_index, level_index, face_index, orig_w, orig_h);
						return false;
					}
				}

				if ((orig_w != level_info.m_width) || (orig_h != level_info.m_height))
					printf("Layer %u, Level %u, Face %u (%ux%u; block grid %ux%u, comparing upper-left %ux%u):\n",
						layer_index, level_index, face_index, orig_w, orig_h, level_info.m_width, level_info.m_height, orig_w, orig_h);
				else
					printf("Layer %u, Level %u, Face %u (%ux%u):\n",
						layer_index, level_index, face_index, orig_w, orig_h);

				if (any_deblocking_active)
				{
					ldr_image_metrics_all deblock_diff;
					std::string deblock_crop_note;
					uint32_t cmp_w = 0, cmp_h = 0;
					if (!calc_cropped_ldr_metrics(ref_undeblocked, ref_deblocked, opts, deblock_diff, deblock_crop_note, cmp_w, cmp_h))
					{
						error_printf("-stats: Failed computing RGBA32 (deblocked) vs RGBA32 (undeblocked) metrics (layer %u level %u face %u)!\n",
							layer_index, level_index, face_index);
						return false;
					}
					printf("  RGBA32 (deblocked) vs RGBA32 (undeblocked): RGB %s | RGBA %s | A %s | Y %s\n",
						format_psnr_cell(deblock_diff.m_rgb).c_str(),
						format_psnr_cell(deblock_diff.m_rgba).c_str(),
						format_psnr_cell(deblock_diff.m_a).c_str(),
						format_psnr_cell(deblock_diff.m_y709).c_str());
				}

				bool alpha_ref_undeblocked_ready = false, alpha_ref_deblocked_ready = false;
				image alpha_ref_undeblocked, alpha_ref_deblocked;
				auto get_alpha_to_opaque_ref = [&](bool deblocked_ref) -> const image&
				{
					image& dst = deblocked_ref ? alpha_ref_deblocked : alpha_ref_undeblocked;
					bool& ready = deblocked_ref ? alpha_ref_deblocked_ready : alpha_ref_undeblocked_ready;
					if (!ready)
					{
						const image& src = deblocked_ref ? ref_deblocked : ref_undeblocked;
						dst.resize(src.get_width(), src.get_height());
						for (uint32_t y = 0; y < src.get_height(); y++)
						{
							for (uint32_t x = 0; x < src.get_width(); x++)
							{
								const uint8_t a = src(x, y).a;
								dst(x, y).set(a, a, a, 255);
							}
						}
						ready = true;
					}
					return dst;
				};

				auto make_ref_label = [&](bool use_deblocked_ref, bool alpha_to_opaque) -> std::string
				{
					if (any_deblocking_active)
					{
						if (alpha_to_opaque)
							return use_deblocked_ref ? "[vs RGBA32 (deblocked, alpha-to-opaque)]" : "[vs RGBA32 (undeblocked, alpha-to-opaque)]";
						return use_deblocked_ref ? "[vs RGBA32 (deblocked)]" : "[vs RGBA32 (undeblocked)]";
					}
					return alpha_to_opaque ? "[vs RGBA32 (alpha-to-opaque)]" : "[vs RGBA32]";
				};

				// Chart 1: Color / RGBA formats (3-channel and 4-channel GPU formats + 16bpp uncompressed formats)
				bool printed_color_header = false;
				auto print_color_row = [&](const char* pFmt_name, basist::transcoder_texture_format fmt, uint32_t fmt_flags, const image& u, bool unpack_ok) -> bool
				{
					if (!printed_color_header)
					{
						printf("  %-28s %-10s | %-10s | %-10s | %-10s %s\n",
							"Format", "RGB", "RGBA", "A", "Y", "Reference");
						printf("  %-28s %-10s | %-10s | %-10s | %-10s %s\n",
							"----------------------------", "----------", "----------", "----------", "----------", "-----------------------------");
						printed_color_header = true;
					}

					const bool slot_deblocked = dec.will_deblock(fmt, fmt_flags);
					const bool use_deblocked_ref = any_deblocking_active && slot_deblocked;
					const bool alpha_to_opaque = ktx2_format_uses_alpha_to_opaque(dec, fmt, fmt_flags, file_has_alpha);

					const image& base_ref = use_deblocked_ref ? ref_deblocked : ref_undeblocked;
					const image& cmp_ref = alpha_to_opaque ? get_alpha_to_opaque_ref(use_deblocked_ref) : base_ref;

					ldr_image_metrics_all all_m;
					std::string crop_note;
					uint32_t cmp_w = 0, cmp_h = 0;
					if (!calc_cropped_ldr_metrics(cmp_ref, u, opts, all_m, crop_note, cmp_w, cmp_h))
					{
						error_printf("-stats: Failed computing PSNR metrics for %s (layer %u level %u face %u)!\n",
							pFmt_name, layer_index, level_index, face_index);
						return false;
					}

					std::string ref_label = make_ref_label(use_deblocked_ref, alpha_to_opaque);

					std::string extra;
					if (!crop_note.empty())
					{
						extra += " ";
						extra += crop_note;
					}
					if (!unpack_ok)
						extra += " [unpack warning]";

					printf("  %-28s %s | %s | %s | %s %s%s\n",
						pFmt_name,
						format_psnr_cell(all_m.m_rgb).c_str(),
						format_psnr_cell(all_m.m_rgba).c_str(),
						format_psnr_cell(all_m.m_a).c_str(),
						format_psnr_cell(all_m.m_y709).c_str(),
						ref_label.c_str(),
						extra.c_str());
					return true;
				};

				// Compare Color / RGBA GPU format slots (excluding 1-ch R and 2-ch RG formats, printed in Chart 2 below)
				for (int format_iter = first_format; format_iter < last_slot; format_iter++)
				{
					uint32_t slot_flags = 0;
					if (!unpack_slot_enabled(format_iter, last_format, dec.get_basis_tex_format(), transcode_flags, will_deblock_astc_4x4, slot_flags))
						continue;

					const basist::transcoder_texture_format transcoder_tex_fmt = unpack_slot_format(format_iter);
					if (is_one_channel_transcoder_fmt(transcoder_tex_fmt) || is_two_channel_transcoder_fmt(transcoder_tex_fmt))
						continue;

					const basisu::vector<gpu_image_vec>& face_layers = gpu_images[format_iter][face_index];
					if (layer_index >= face_layers.size())
						continue;

					const gpu_image_vec& gi_vec = face_layers[layer_index];
					if ((level_index >= gi_vec.size()) || (!gi_vec[level_index].get_total_blocks()))
						continue;

					const std::string fmt_name_str(unpack_slot_name(format_iter));

					image u;
					const bool unpack_ok = gi_vec[level_index].unpack(u, srgb_transfer_func_astc_unpacking);

					if (!print_color_row(fmt_name_str.c_str(), transcoder_tex_fmt, slot_flags, u, unpack_ok))
						return false;
				}

				// Compare enabled 16bpp uncompressed formats (RGB565, BGR565, RGBA4444)
				for (uint32_t i = 0; i < BASISU_ARRAY_SIZE(uncomp_16bpp_fmts); i++)
				{
					const basist::transcoder_texture_format uncomp_fmt = uncomp_16bpp_fmts[i];
					if (!unpack_uncompressed_wanted(opts, uncomp_fmt, dec.get_basis_tex_format()))
						continue;

					basisu::vector<uint16_t> packed_img(total_pixels);
					if (!dec.transcode_image_level(level_index, layer_index, face_index, packed_img.get_ptr(), total_pixels,
						uncomp_fmt, transcode_flags, 0, 0, chans.m_c0, chans.m_c1))
					{
						error_printf("-stats: Failed transcoding %s for layer %u level %u face %u (%ux%u)!\n",
							basist::basis_get_format_name(uncomp_fmt), layer_index, level_index, face_index, orig_w, orig_h);
						return false;
					}

					image u(orig_w, orig_h);
					if (uncomp_fmt == basist::transcoder_texture_format::cTFRGB565)
					{
						for (uint32_t y = 0; y < orig_h; y++)
						{
							for (uint32_t x = 0; x < orig_w; x++)
							{
								const uint16_t p = packed_img[x + y * orig_w];
								uint32_t r = p >> 11, g = (p >> 5) & 63, b = p & 31;
								r = (r << 3) | (r >> 2);
								g = (g << 2) | (g >> 4);
								b = (b << 3) | (b >> 2);
								u(x, y).set(r, g, b, 255);
							}
						}
					}
					else if (uncomp_fmt == basist::transcoder_texture_format::cTFBGR565)
					{
						for (uint32_t y = 0; y < orig_h; y++)
						{
							for (uint32_t x = 0; x < orig_w; x++)
							{
								const uint16_t p = packed_img[x + y * orig_w];
								uint32_t b = p >> 11, g = (p >> 5) & 63, r = p & 31;
								r = (r << 3) | (r >> 2);
								g = (g << 2) | (g >> 4);
								b = (b << 3) | (b >> 2);
								u(x, y).set(r, g, b, 255);
							}
						}
					}
					else
					{
						for (uint32_t y = 0; y < orig_h; y++)
						{
							for (uint32_t x = 0; x < orig_w; x++)
							{
								const uint16_t p = packed_img[x + y * orig_w];
								uint32_t r = p >> 12, g = (p >> 8) & 15, b = (p >> 4) & 15, a = p & 15;
								r = (r << 4) | r;
								g = (g << 4) | g;
								b = (b << 4) | b;
								a = (a << 4) | a;
								u(x, y).set(r, g, b, a);
							}
						}
					}

					if (!print_color_row(basist::basis_get_format_name(uncomp_fmt), uncomp_fmt, transcode_flags, u, true))
						return false;
				}

				// Chart 2: 1-Channel (R) & 2-Channel (RG) formats (BC4_R, ETC2_EAC_R11, BC5_RG, ETC2_EAC_RG11)
				// Printed in two passes so 1-channel [R] formats group together followed by 2-channel [RG] formats.
				bool printed_rg_header = false;
				for (int ch_pass = 0; ch_pass < 2; ch_pass++)
				{
					const bool want_two_ch = (ch_pass == 1);
					for (int format_iter = first_format; format_iter < last_slot; format_iter++)
					{
						uint32_t slot_flags = 0;
						if (!unpack_slot_enabled(format_iter, last_format, dec.get_basis_tex_format(), transcode_flags, will_deblock_astc_4x4, slot_flags))
							continue;

						const basist::transcoder_texture_format transcoder_tex_fmt = unpack_slot_format(format_iter);
						const bool is_one_ch = is_one_channel_transcoder_fmt(transcoder_tex_fmt);
						const bool is_two_ch = is_two_channel_transcoder_fmt(transcoder_tex_fmt);
						if ((!is_one_ch) && (!is_two_ch))
							continue;
						if (is_two_ch != want_two_ch)
							continue;

						const basisu::vector<gpu_image_vec>& face_layers = gpu_images[format_iter][face_index];
						if (layer_index >= face_layers.size())
							continue;

						const gpu_image_vec& gi_vec = face_layers[layer_index];
						if ((level_index >= gi_vec.size()) || (!gi_vec[level_index].get_total_blocks()))
							continue;

						const std::string fmt_name_str(unpack_slot_name(format_iter));
						const char* pFmt_name = fmt_name_str.c_str();

						image u;
						const bool unpack_ok = gi_vec[level_index].unpack(u, srgb_transfer_func_astc_unpacking);

						const bool slot_deblocked = dec.will_deblock(transcoder_tex_fmt, slot_flags);
						const bool use_deblocked_ref = any_deblocking_active && slot_deblocked;
						const image& base_ref = use_deblocked_ref ? ref_deblocked : ref_undeblocked;

						uint32_t cmp_w = 0, cmp_h = 0;
						bool dims_differ = false;
						std::string crop_note;
						if (!compute_crop_dims_and_note(base_ref, u, cmp_w, cmp_h, dims_differ, crop_note))
						{
							error_printf("-stats: Failed computing comparison region for %s (layer %u level %u face %u)!\n",
								pFmt_name, layer_index, level_index, face_index);
							return false;
						}

						if (!printed_rg_header)
						{
							printf("  1/2-Channel Formats:\n");
							printf("    %-28s %-16s | %-10s | %-10s %-23s %s\n",
								"Format", "PSNR", "R", "G", "Channels", "Reference");
							printf("    %-28s %-16s | %-10s | %-10s %-23s %s\n",
								"----------------------------", "----------------", "----------", "----------", "-----------------------", "-----------------------------");
							printed_rg_header = true;
						}

						int c0 = -1, c1 = -1;
						if (!dec.get_transcode_channels(transcoder_tex_fmt, slot_flags, c0, c1, chans.m_c0, chans.m_c1))
						{
							error_printf("-stats: Failed resolving transcode channels for %s (layer %u level %u face %u)!\n",
								pFmt_name, layer_index, level_index, face_index);
							return false;
						}

						std::string primary_cell, r_cell, g_cell, chan_desc;
						if (is_one_ch)
						{
							image_metrics r_m;
							if ((c0 == 0) && (!dims_differ))
							{
								if (!calc_ldr_image_metrics_maybe_fast(base_ref, u, 0, 1, true, false, r_m, opts.m_comp_params.m_use_fast_metrics, opts.m_comp_params.m_verify_fast_metrics))
								{
									error_printf("-stats: Failed computing R channel metric for %s!\n", pFmt_name);
									return false;
								}
							}
							else
							{
								image ref_ch(cmp_w, cmp_h), u_ch(cmp_w, cmp_h);
								for (uint32_t y = 0; y < cmp_h; y++)
								{
									for (uint32_t x = 0; x < cmp_w; x++)
									{
										ref_ch(x, y).set(base_ref(x, y)[c0], 0, 0, 255);
										u_ch(x, y).set(u(x, y).r, 0, 0, 255);
									}
								}
								if (!calc_ldr_image_metrics_maybe_fast(ref_ch, u_ch, 0, 1, true, false, r_m, opts.m_comp_params.m_use_fast_metrics, opts.m_comp_params.m_verify_fast_metrics))
								{
									error_printf("-stats: Failed computing R channel metric for %s!\n", pFmt_name);
									return false;
								}
							}

							r_cell = format_psnr_cell(r_m);
							primary_cell = string_format("[R]   %s", r_cell.c_str());
							g_cell = "         -";
							chan_desc = string_format("R vs ref %s", stats_channel_letter(c0));
						}
						else
						{
							ldr_image_metrics_all ch_all;
							if ((c0 == 0) && (c1 == 1) && (!dims_differ))
							{
								if (!calc_ldr_image_metrics_all_maybe_fast(base_ref, u, ch_all, opts.m_comp_params.m_use_fast_metrics, opts.m_comp_params.m_verify_fast_metrics))
								{
									error_printf("-stats: Failed computing RG channel metrics for %s!\n", pFmt_name);
									return false;
								}
							}
							else
							{
								image ref_ch(cmp_w, cmp_h), u_ch(cmp_w, cmp_h);
								for (uint32_t y = 0; y < cmp_h; y++)
								{
									for (uint32_t x = 0; x < cmp_w; x++)
									{
										ref_ch(x, y).set(base_ref(x, y)[c0], base_ref(x, y)[c1], 0, 255);
										u_ch(x, y).set(u(x, y).r, u(x, y).g, 0, 255);
									}
								}
								if (!calc_ldr_image_metrics_all_maybe_fast(ref_ch, u_ch, ch_all, opts.m_comp_params.m_use_fast_metrics, opts.m_comp_params.m_verify_fast_metrics))
								{
									error_printf("-stats: Failed computing RG channel metrics for %s!\n", pFmt_name);
									return false;
								}
							}

							primary_cell = string_format("[RG]  %s", format_psnr_cell(ch_all.m_rg).c_str());
							r_cell = format_psnr_cell(ch_all.m_r);
							g_cell = format_psnr_cell(ch_all.m_g);
							chan_desc = string_format("R vs ref %s, G vs ref %s", stats_channel_letter(c0), stats_channel_letter(c1));
						}

						std::string ref_label = make_ref_label(use_deblocked_ref, false);

						std::string extra;
						if (!crop_note.empty())
						{
							extra += " ";
							extra += crop_note;
						}
						if (!unpack_ok)
							extra += " [unpack warning]";

						printf("    %-28s %s | %s | %s %-23s %s%s\n",
							pFmt_name,
							primary_cell.c_str(),
							r_cell.c_str(),
							g_cell.c_str(),
							chan_desc.c_str(),
							ref_label.c_str(),
							extra.c_str());
					}
				}

				if ((!printed_color_header) && (!printed_rg_header))
					printf("  (no transcoded comparison formats selected)\n");
			} // face_index
		} // level_index
	} // layer_index

	return true;
}

static bool print_ktx2_unpack_stats(
	basist::ktx2_transcoder& dec,
	const command_line_params& opts,
	const basisu::vector<gpu_image_vec> (&gpu_images)[UNPACK_TOTAL_SLOTS][6],
	int first_format,
	int last_format,
	int last_slot,
	uint32_t transcode_flags,
	bool will_deblock_astc_4x4,
	bool srgb_transfer_func_astc_unpacking,
	const transcode_channels& chans)
{
	if (dec.is_hdr())
	{
		printf("\nNote: -stats unpack PSNR comparison is currently supported for LDR KTX2 files only (HDR planned).\n");
		return true;
	}

	return print_ktx2_unpack_ldr_stats(dec, opts, gpu_images, first_format, last_format, last_slot, transcode_flags, will_deblock_astc_4x4, srgb_transfer_func_astc_unpacking, chans);
}

static bool unpack_and_validate_ktx2_file(
	uint32_t file_index,
	const std::string& base_filename,
	uint8_vec& ktx2_file_data,
	command_line_params& opts,
	FILE* pCSV_file,
	uint32_t& total_unpack_warnings,
	uint32_t& total_pvrtc_nonpow2_warnings)
{
	BASISU_NOTE_UNUSED(pCSV_file);
	BASISU_NOTE_UNUSED(file_index);

	const bool validate_flag = (opts.m_mode == cValidate);

	if (ktx2_file_data.size() > UINT32_MAX)
	{
		error_printf("KTX2 file too large!\n");
		return false;
	}

	basist::ktx2_transcoder dec;

	if (!dec.init(ktx2_file_data.data(), ktx2_file_data.size_u32()))
	{
		// Name the most common unsupported case: signed BC6H (the header's vkFormat, little-endian at byte offset 12).
		const uint32_t VK_FORMAT_BC6H_SFLOAT_BLOCK = 144;
		const uint8_t* pHdr = ktx2_file_data.data();
		if ((ktx2_file_data.size() >= 16) && ((pHdr[12] | (pHdr[13] << 8) | (pHdr[14] << 16) | ((uint32_t)pHdr[15] << 24)) == VK_FORMAT_BC6H_SFLOAT_BLOCK))
			error_printf("ktx2_transcoder::init() failed! Signed BC6H (VK_FORMAT_BC6H_SFLOAT_BLOCK) isn't supported, only unsigned BC6H (VK_FORMAT_BC6H_UFLOAT_BLOCK).\n");
		else
			error_printf("ktx2_transcoder::init() failed! File either uses an unsupported feature, is invalid, was corrupted, or this is a bug.\n");
		return false;
	}

	if (!dec.start_transcoding())
	{
		error_printf("ktx2_transcoder::start_transcoding() failed! File either uses an unsupported feature, is invalid, was corrupted, or this is a bug.\n");
		return false;
	}
		
	printf("Resolution: %ux%u\n", dec.get_width(), dec.get_height());
	fmt_printf("Block size: {}x{}\n", dec.get_block_width(), dec.get_block_height());
	printf("Mipmap Levels: %u\n", dec.get_levels());
	printf("Texture Array Size (layers): %u\n", dec.get_layers());
	printf("Total Faces: %u (%s)\n", dec.get_faces(), (dec.get_faces() == 6) ? "CUBEMAP" : "2D");
	printf("Is Texture Video: %u\n", dec.is_video());
	
	// The LDR to HDR upconversion nit multiplier only means something for our own HDR formats (UASTC HDR 4x4, ASTC HDR 6x6, UASTC HDR 6x6i: the encoder
	// writes the key when it upconverts an LDR input, 0 = not upconverted), or for a standard BC6H/ASTC HDR (4x4, 5x4-12x12) KTX2 file that actually has
	// the key (basisu_pack writes it for an upconverted LDR input). Other writers never set it, so it isn't printed for those.
	const bool is_standard_hdr = (dec.get_basis_tex_format() == basist::basis_tex_format::cBC6H) || basist::basis_tex_format_is_std_astc_hdr(dec.get_basis_tex_format());
	if ((dec.is_hdr()) && ((!is_standard_hdr) || (dec.find_key(BASISU_LDR_UPCONVERSION_SCALE_KEY_NAME) != nullptr)))
		fmt_printf("LDR to HDR upconversion nit multiplier: {}\n", dec.get_ldr_hdr_upconversion_nit_multiplier());
	
	printf("Deblocking filter ID: %u\n", dec.get_deblocking_filter_index());

	const bool is_etc1s = (dec.get_basis_tex_format() == basist::basis_tex_format::cETC1S);
	
	// HDR or LDR comes from the format itself (never set per case below), so a new HDR format can't be misclassified: it picks the uncompressed outputs (RGBA/RGB half + 9E5 vs. RGBA32/565/4444).
	const bool is_hdr = basist::basis_tex_format_is_hdr(dec.get_basis_tex_format());
	//bool is_xuastc_ldr = false, is_astc_ldr = false;

	std::string fmt_str_temp;

	const char* pFmt_str = nullptr;
	switch (dec.get_basis_tex_format())
	{
	case basist::basis_tex_format::cETC1S:
	{
		pFmt_str = "ETC1S";
		break;
	}
	case basist::basis_tex_format::cUASTC_LDR_4x4:
	{
		pFmt_str = "UASTC_LDR_4x4";
		break;
	}
	case basist::basis_tex_format::cUASTC_HDR_4x4:
	{
		pFmt_str = "UASTC_HDR_4x4";
		break;
	}
	case basist::basis_tex_format::cASTC_HDR_6x6:
	{
		pFmt_str = "ASTC_HDR_6x6";
		break;
	}
	case basist::basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE:
	{
		pFmt_str = "UASTC_HDR_6x6_INTERMEDIATE";
		break;
	}
	case basist::basis_tex_format::cXUASTC_LDR_4x4:
	case basist::basis_tex_format::cXUASTC_LDR_5x4:
	case basist::basis_tex_format::cXUASTC_LDR_5x5:
	case basist::basis_tex_format::cXUASTC_LDR_6x5:
	case basist::basis_tex_format::cXUASTC_LDR_6x6:
	case basist::basis_tex_format::cXUASTC_LDR_8x5:
	case basist::basis_tex_format::cXUASTC_LDR_8x6:
	case basist::basis_tex_format::cXUASTC_LDR_10x5:
	case basist::basis_tex_format::cXUASTC_LDR_10x6:
	case basist::basis_tex_format::cXUASTC_LDR_8x8:
	case basist::basis_tex_format::cXUASTC_LDR_10x8:
	case basist::basis_tex_format::cXUASTC_LDR_10x10:
	case basist::basis_tex_format::cXUASTC_LDR_12x10:
	case basist::basis_tex_format::cXUASTC_LDR_12x12:
	{
		//is_xuastc_ldr = true;

		uint32_t block_width = 0, block_height = 0;
		basist::get_basis_tex_format_block_size(dec.get_basis_tex_format(), block_width, block_height);
		fmt_str_temp = fmt_string("XUASTC_LDR_{}x{}", block_width, block_height);
		pFmt_str = fmt_str_temp.c_str();
		break;
	}
	case basist::basis_tex_format::cASTC_LDR_4x4:
	case basist::basis_tex_format::cASTC_LDR_5x4:
	case basist::basis_tex_format::cASTC_LDR_5x5:
	case basist::basis_tex_format::cASTC_LDR_6x5:
	case basist::basis_tex_format::cASTC_LDR_6x6:
	case basist::basis_tex_format::cASTC_LDR_8x5:
	case basist::basis_tex_format::cASTC_LDR_8x6:
	case basist::basis_tex_format::cASTC_LDR_10x5:
	case basist::basis_tex_format::cASTC_LDR_10x6:
	case basist::basis_tex_format::cASTC_LDR_8x8:
	case basist::basis_tex_format::cASTC_LDR_10x8:
	case basist::basis_tex_format::cASTC_LDR_10x10:
	case basist::basis_tex_format::cASTC_LDR_12x10:
	case basist::basis_tex_format::cASTC_LDR_12x12:
	{
		//is_astc_ldr = true;

		uint32_t block_width = 0, block_height = 0;
		basist::get_basis_tex_format_block_size(dec.get_basis_tex_format(), block_width, block_height);
		fmt_str_temp = fmt_string("ASTC_LDR_{}x{}", block_width, block_height);
		pFmt_str = fmt_str_temp.c_str();
		break;
	}
	case basist::basis_tex_format::cXUBC7:
	{
		pFmt_str = "XUBC7";
		break;
	}
	case basist::basis_tex_format::cBC1:
	case basist::basis_tex_format::cBC2:
	case basist::basis_tex_format::cBC3:
	case basist::basis_tex_format::cBC4:
	case basist::basis_tex_format::cBC5:
	case basist::basis_tex_format::cBC7:
	{
		// Standard BC1-5/BC7 KTX2 file (not one of our supercompressed formats).
		pFmt_str = basist::basis_get_tex_format_name(dec.get_basis_tex_format());
		break;
	}
	case basist::basis_tex_format::cBC6H:
	{
		// Standard BC6H KTX2 file: HDR (see is_hdr above), so -unpack writes the RGBA/RGB half (.EXR) and 9E5 outputs, not RGBA32 .PNGs.
		pFmt_str = basist::basis_get_tex_format_name(dec.get_basis_tex_format());
		break;
	}
	case basist::basis_tex_format::cASTC_HDR_4x4:
	{
		// Standard ASTC HDR 4x4 KTX2 file (DFD color model ASTC, not UASTC HDR 4x4).
		pFmt_str = "ASTC_HDR_4x4";
		break;
	}
	case basist::basis_tex_format::cASTC_HDR_5x4:
	case basist::basis_tex_format::cASTC_HDR_5x5:
	case basist::basis_tex_format::cASTC_HDR_6x5:
	case basist::basis_tex_format::cASTC_HDR_8x5:
	case basist::basis_tex_format::cASTC_HDR_8x6:
	case basist::basis_tex_format::cASTC_HDR_10x5:
	case basist::basis_tex_format::cASTC_HDR_10x6:
	case basist::basis_tex_format::cASTC_HDR_8x8:
	case basist::basis_tex_format::cASTC_HDR_10x8:
	case basist::basis_tex_format::cASTC_HDR_10x10:
	case basist::basis_tex_format::cASTC_HDR_12x10:
	case basist::basis_tex_format::cASTC_HDR_12x12:
	{
		// Standard ASTC HDR 5x4-12x12 KTX2 file (DFD color model ASTC): ASTC_HDR_<W>x<H>.
		pFmt_str = basist::basis_get_tex_format_name(dec.get_basis_tex_format());
		break;
	}
	default:
	{
		// The transcoder accepted a format this switch doesn't name: a clean failure (no assert), so the new format gets noticed and added above.
		fmt_error_printf("Unknown/invalid format {}!\n", (uint32_t)dec.get_basis_tex_format());
		return false;
	}
	}
			
	printf("KTX2 Supercompression Scheme: ");
	switch (dec.get_header().m_supercompression_scheme)
	{
	case basist::KTX2_SS_NONE: printf("NONE\n"); break;
	case basist::KTX2_SS_BASISLZ: printf("BASISLZ\n"); break;
	case basist::KTX2_SS_ZSTANDARD: printf("ZSTANDARD\n"); break;
	case basist::KTX2_SS_DEFLATE: printf("DEFLATE\n"); break;
	case basist::KTX2_SS_UASTC_HDR_6x6I: printf("UASTC_HDR_6x6I\n"); break;
	case basist::KTX2_SS_XUASTC_LDR: printf("XUASTC_LDR\n"); break;
	case basist::KTX2_SS_XUBC7: printf("XUBC7\n"); break;
	default:
		error_printf("Invalid/unknown/unsupported\n");
		return false;
	}

	printf("Library Supercompression Format: %s\n", pFmt_str);

	// Where get_has_alpha() comes from, by format:
	// - plain ASTC HDR (any block size; cASTC_HDR_6x6 is plain ASTC data in KTX2): always 0, only a hint (basisu_transcoder.h), though the
	//   format can store alpha;
	// - the other HDR formats (UASTC HDR 4x4, UASTC HDR 6x6i, BC6H): always 0, no alpha by design;
	// - standard BC: a fixed per-vkFormat value (the format's capability, basisu_ktx2_bc_transcoder.inl);
	// - standard ASTC LDR: the DFD's channel id (RGBA/RRRG or not);
	// - the Basis families: the file's own alpha flag (its DFD).
	const uint32_t ktx2_has_alpha = dec.get_has_alpha();
	const basist::basis_tex_format ktx2_fmt = dec.get_basis_tex_format();
	const char* pKtx2_alpha_src;
	if (basist::basis_tex_format_is_std_astc_hdr(ktx2_fmt) || (ktx2_fmt == basist::basis_tex_format::cASTC_HDR_6x6))
		pKtx2_alpha_src = "only a hint: ASTC HDR can store alpha";
	else if (dec.is_hdr())
		pKtx2_alpha_src = "HDR has no alpha";
	else if (basist::basis_tex_format_is_bc(ktx2_fmt))
		pKtx2_alpha_src = ktx2_has_alpha ? "format can store alpha" : "format can't store alpha";
	else if (basist::basis_tex_format_is_astc_ldr(ktx2_fmt))
		pKtx2_alpha_src = "file's DFD alpha channel";
	else
		pKtx2_alpha_src = "file's alpha flag";
	printf("Has Alpha: %u (%s)\n", ktx2_has_alpha, pKtx2_alpha_src);
	
	const char* pVk_name = get_vk_format_name((uint32_t)dec.get_header().m_vk_format);
	printf("\nKTX2 header vk_format: 0x%X (decimal %u) (%s%s)\n", (uint32_t)dec.get_header().m_vk_format, (uint32_t)dec.get_header().m_vk_format,
		pVk_name ? "VK_FORMAT_" : "", pVk_name ? pVk_name : "unknown");
	
	printf("\nData Format Descriptor (DFD):\n");
	printf("DFD length in bytes: %zu\n", dec.get_dfd().size());
	printf("DFD color model: %u (%s)\n", dec.get_dfd_color_model(), get_ktx2_dfd_color_model_name(dec.get_dfd_color_model()) ?
		get_ktx2_dfd_color_model_name(dec.get_dfd_color_model()) : "unknown");
	printf("DFD color primaries: %u (%s)\n", dec.get_dfd_color_primaries(), basist::ktx2_get_df_color_primaries_str(dec.get_dfd_color_primaries()));
	printf("DFD transfer func: %u (%s)\n", dec.get_dfd_transfer_func(), get_ktx2_dfd_transfer_name(dec.get_dfd_transfer_func()) ?
		get_ktx2_dfd_transfer_name(dec.get_dfd_transfer_func()) : "unknown");
	printf("DFD flags: %u (%s)\n", dec.get_dfd_flags(), get_ktx2_dfd_flags_desc(dec.get_dfd_flags()).c_str());
	printf("DFD samples: %u\n", dec.get_dfd_total_samples());
	if (dec.is_bc())
	{
		// BC DFD channel ids are per color model (e.g. BC1A: 0 = COLOR, 1 = ALPHA; BC2/BC3: 15 = ALPHA, 0 = COLOR; BC5: 0 = RED, 1 = GREEN).
		printf("DFD chan0: %u\n", (uint32_t)dec.get_dfd_channel_id0());
		if (dec.get_dfd_total_samples() == 2)
			printf("DFD chan1: %u\n", (uint32_t)dec.get_dfd_channel_id1());
	}
	else if (is_etc1s)
	{
		printf("DFD chan0: %s\n", basist::ktx2_get_etc1s_df_channel_id_str(dec.get_dfd_channel_id0()));
		if (dec.get_dfd_total_samples() == 2)
			printf("DFD chan1: %s\n", basist::ktx2_get_etc1s_df_channel_id_str(dec.get_dfd_channel_id1()));
	}
	else
	{
		printf("DFD chan0: %s\n", basist::ktx2_get_uastc_df_channel_id_str(dec.get_dfd_channel_id0()));
	}

	// For proper ASTC decoding we must know which ASTC decode profile to apply (sRGB or linear).
	const bool actual_ktx2_srgb_transfer_func = (dec.get_dfd_transfer_func() == basist::KTX2_KHR_DF_TRANSFER_SRGB);
		
	printf("DFD hex values:\n");
	for (uint32_t i = 0; i < dec.get_dfd().size(); i++)
	{
		printf("0x%X", dec.get_dfd()[i]);
		if ((i + 1) != dec.get_dfd().size())
			printf(",");
		if ((i & 3) == 3)
			printf("\n");
	}
	printf("\n");

	// the sRGB transfer function to use while unpacking astc content (ideally we want this to always match what we used during astc encoding)
	bool srgb_transfer_func_astc_unpacking = actual_ktx2_srgb_transfer_func;

	// the sRGB transfer function to use when writing out files (we want to indicate to the caller if the data is sRGB or linear)
	bool srgb_transfer_func_astc_writing = actual_ktx2_srgb_transfer_func;
		
	const bool is_uastc_ldr_4x4 = (dec.get_basis_tex_format() == basist::basis_tex_format::cUASTC_LDR_4x4);
	
	// BC1-5/BC7 sources are re-encoded to ASTC LDR 4x4 by bc7f, like ETC1S/UASTC LDR 4x4 (and the DDS transcoder): linear decode profile.
	// (BC6H is HDR: these LDR ASTC settings don't apply to it.)
	if ((is_etc1s) || (is_uastc_ldr_4x4) || (dec.is_bc()))
	{
		// The ETC1S and UASTC LDR 4x4 transcoders supply ASTC LDR 4x4 data assuming the decoder will NOT be using the sRGB read decode profile, which is likely the most common case (in geospatial rendering scenarios).
		// Note XUASTC/UASTC LDR 4x4-12x12 supports both linear and sRGB decode profiles throughout the entire pipeline (encoding/transcoding/decoding to raw pixels).
		srgb_transfer_func_astc_unpacking = false;
		
		// Previously we forced srgb_transfer_func_astc_writing = false to match our original tools so astcenc used linear by default when reading transcoded .KTX files.
		// However, the linear vs. sRGB8 ASTC decode difference on ETC1S/UASTC LDR 4x4/BC1-7 is <= 1 LSB (essentially PSNR noise), whereas marking sRGB content as linear breaks gamma in viewers/GPUs.
		// It's better to consistently indicate sRGB vs. linear content in written .KTX headers (matching -export_ktx and DDS -unpack).
		//srgb_transfer_func_astc_writing = false;

		// A status note (hidden by -quiet), not a warning: this is how the tool decodes these formats.
		if ((actual_ktx2_srgb_transfer_func) && (opts.m_comp_params.m_status_output))
			printf("Note: \"%s\": Transcoded ASTC LDR 4x4 outputs from this format are decoded by this tool to 24bpp/32bpp RGBA using the ASTC LDR linear decode profile (regardless of the KTX2 DFD transfer function).\n",
				opts.m_input_filenames[file_index].c_str());
	}

	printf("Total key values: %zu\n", dec.get_key_values().size());
	for (uint32_t i = 0; i < dec.get_key_values().size(); i++)
	{
		printf("%u. Key: \"%s\", Value length in bytes: %zu", i, (const char*)dec.get_key_values()[i].m_key.data(), dec.get_key_values()[i].m_value.size());

		if (dec.get_key_values()[i].m_value.size() > 256)
			continue;
		
		bool is_ascii = true;
		for (uint32_t j = 0; j < dec.get_key_values()[i].m_value.size(); j++)
		{
			uint8_t c = dec.get_key_values()[i].m_value[j];
			if (!(
				(!c) ||
				((c >= ' ') && (c < 0x80))  
				))
			{
				is_ascii = false;
				break;
			}
		}

		if (is_ascii)
		{
			uint8_vec s(dec.get_key_values()[i].m_value);
			s.push_back(0);
			printf(" Value String: \"%s\"", (const char *)s.data());
		}
		else
		{
			printf(" Value Bytes: ");
			for (uint32_t j = 0; j < dec.get_key_values()[i].m_value.size(); j++)
			{
				if (j)
					printf(",");
				printf("0x%X", dec.get_key_values()[i].m_value[j]);
			}
		}
		printf("\n");
	}

	if (is_etc1s)
	{
		printf("ETC1S header:\n");

		printf("Endpoint Count: %u, Selector Count: %u, Endpoint Length: %u, Selector Length: %u, Tables Length: %u, Extended Length: %u\n",
			(uint32_t)dec.get_etc1s_header().m_endpoint_count, (uint32_t)dec.get_etc1s_header().m_selector_count,
			(uint32_t)dec.get_etc1s_header().m_endpoints_byte_length, (uint32_t)dec.get_etc1s_header().m_selectors_byte_length,
			(uint32_t)dec.get_etc1s_header().m_tables_byte_length, (uint32_t)dec.get_etc1s_header().m_extended_byte_length);

		printf("Total ETC1S image descs: %zu\n", dec.get_etc1s_image_descs().size());
		for (uint32_t i = 0; i < dec.get_etc1s_image_descs().size(); i++)
		{
			printf("%u. Flags: 0x%X, RGB Ofs: %u Len: %u, Alpha Ofs: %u, Len: %u\n", i,
				(uint32_t)dec.get_etc1s_image_descs()[i].m_image_flags,
				(uint32_t)dec.get_etc1s_image_descs()[i].m_rgb_slice_byte_offset, (uint32_t)dec.get_etc1s_image_descs()[i].m_rgb_slice_byte_length,
				(uint32_t)dec.get_etc1s_image_descs()[i].m_alpha_slice_byte_offset, (uint32_t)dec.get_etc1s_image_descs()[i].m_alpha_slice_byte_length);
		}
	}

	printf("Levels:\n");
	for (uint32_t i = 0; i < dec.get_levels(); i++)
	{
		fmt_printf("{}. Offset: {}, Length: {}, Uncompressed Length: {}\n",
			i, dec.get_level_index()[i].m_byte_offset.get_uint64(),
			dec.get_level_index()[i].m_byte_length.get_uint64(),
			dec.get_level_index()[i].m_uncompressed_byte_length.get_uint64());
	}

	const uint32_t total_layers = maximum<uint32_t>(1, dec.get_layers());

	fmt_printf("Image level info:\n");

	for (uint32_t level_index = 0; level_index < dec.get_levels(); level_index++)
	{
		for (uint32_t layer_index = 0; layer_index < total_layers; layer_index++)
		{
			for (uint32_t face_index = 0; face_index < dec.get_faces(); face_index++)
			{
				basist::ktx2_image_level_info level_info;

				if (!dec.get_image_level_info(level_info, level_index, layer_index, face_index))
				{
					error_printf("Failed retrieving image level information (%u %u %u)!\n", layer_index, level_index, face_index);
					return false;
				}
				
				fmt_printf("--- Level Index: {}, Layer Index: {}, Face Index: {}\n",
					level_info.m_level_index, level_info.m_layer_index, level_info.m_face_index);
				
				fmt_printf("Orig width/height: {}x{}\n", level_info.m_orig_width, level_info.m_orig_height);
				fmt_printf("Width/height: {}x{}\n", level_info.m_width, level_info.m_height);
				fmt_printf("Block width/height: {}x{}\n", level_info.m_block_width, level_info.m_block_height);
				fmt_printf("Num blocks: {}x{}, Total blocks: {}\n", level_info.m_num_blocks_x, level_info.m_num_blocks_y, level_info.m_total_blocks);
				// Stripes: 1 = not striped (only XUASTC LDR levels, in all three profiles, and XUBC7 levels can be striped). Primed models: the level's arith models start from the
				// built-in prior (XUASTC LDR arithmetic or hybrid profile levels written with model priming, the encoder's default for both). Priming only exists
				// in those two profiles: "n/a (Zstd profile)" for a full Zstd profile level (no arith models), "n/a" for every other format.
				// A corrupt XUBC7 level (no stripe container, no arith models): "Primed models: n/a" and "Stripes: invalid (corrupt level data, see -debug)".
				bool primed_models = false, stripes_valid = false, priming_applies = false;
				const uint32_t num_stripes = dec.get_image_level_num_stripes(level_index, layer_index, face_index, &primed_models, &stripes_valid, &priming_applies);
				const bool xubc7_invalid = (!stripes_valid) && dec.is_xubc7();
				const char* pPrimed_str = xubc7_invalid ? "n/a" : !stripes_valid ? "invalid (corrupt or obsolete stripe container, see -debug)" :
					!priming_applies ? (dec.is_xuastc_ldr() ? "n/a (Zstd profile)" : "n/a") :
					(primed_models ? "true" : "false");
				if (xubc7_invalid)
					fmt_printf("Alpha flag: {}, I-frame flag: {}, Primed models: {}, Stripes: {}\n", level_info.m_alpha_flag, level_info.m_iframe_flag,
						pPrimed_str, "invalid (corrupt level data, see -debug)");
				else
					fmt_printf("Alpha flag: {}, I-frame flag: {}, Primed models: {}, Stripes: {}\n", level_info.m_alpha_flag, level_info.m_iframe_flag,
						pPrimed_str, num_stripes);
			}
		}
	}

	fmt_printf("\n");

	if (opts.m_mode == cInfo)
	{
		return true;
	}

	// gpu_images[format][face][layer][level]

	basisu::vector< gpu_image_vec > gpu_images[UNPACK_TOTAL_SLOTS][6]; // [slot] (see unpack_slot_enabled())

	int first_format = 0;
	int last_format = (int)basist::transcoder_texture_format::cTFTotalTextureFormats;

	if (opts.m_unpack_format_only > -1)
	{
		first_format = opts.m_unpack_format_only;
		last_format = first_format + 1;
	}

	if (!unpack_check_format_only(opts, dec.get_basis_tex_format(), is_hdr, "KTX2"))
		return false;

	// Opt in to multithreaded transcoding only if the transcoder has an active job pool (set by unpack_and_validate_mode() when using > 1 thread).
	uint32_t transcode_flags = get_transcode_flags_from_options(opts);
	if (basist::basisu_transcoder_get_job_pool())
		transcode_flags |= basist::cDecodeFlagsAllowJobPool;

	// -verify_threaded_transcoding: every opt-in multithreaded transcode below is repeated single threaded (same arguments, without
	// cDecodeFlagsAllowJobPool) into a separate buffer, and the two outputs must be identical. Always run when enabled, even without a job pool.
	// tm is the caller's per-level timer: it's stopped before the verification transcode, so the reported transcode times don't include it.
	// (unpack_and_validate_basis_file() has a copy of transcode_and_verify for .basis files: keep the two in sync.)
	const bool verify_mt = opts.m_verify_threaded_transcoding;

	// The output slots (see unpack_slot_enabled()): each slot's transcodes use its own decode flags (cur_transcode_flags, set per slot below).
	const int last_slot = unpack_last_slot(opts, last_format);
	const bool will_deblock_astc_4x4 = dec.will_deblock(basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, transcode_flags);
	uint32_t cur_transcode_flags = transcode_flags;
	const transcode_channels chans = get_transcode_channels_from_options(opts);

	uint32_t total_verify_compares = 0;
	uint32_t total_verify_multithreaded = 0; // compares whose opt-in transcode actually queued tasks into the job pool
	uint8_vec verify_buf;

	if ((verify_mt) && (!basist::basisu_transcoder_get_job_pool()))
		warning_printf("-verify_threaded_transcoding: no transcoder job pool is active (single thread), so both transcodes are single threaded and the verification is meaningless\n");

	auto transcode_and_verify = [&](uint32_t level_index, uint32_t layer_index, uint32_t face_index, void* pOutput, size_t output_size_in_bytes, uint32_t output_size_in_blocks_or_pixels, basist::transcoder_texture_format fmt, interval_timer& tm) -> bool
	{
		const uint64_t tasks_queued_before = g_total_transcode_tasks_queued;

		const bool mt_status = dec.transcode_image_level(level_index, layer_index, face_index, pOutput, output_size_in_blocks_or_pixels, fmt, cur_transcode_flags, 0, 0, chans.m_c0, chans.m_c1);

		const bool used_job_pool = (g_total_transcode_tasks_queued != tasks_queued_before);

		if (!verify_mt)
			return mt_status;

		tm.stop();

		verify_buf.resize(output_size_in_bytes);

		// Different seed than the caller's fill, so any bytes left unwritten by either transcode will differ.
		fill_buffer_with_random_bytes(verify_buf.data(), output_size_in_bytes, 2);

		const bool st_status = dec.transcode_image_level(level_index, layer_index, face_index, verify_buf.data(), output_size_in_blocks_or_pixels, fmt, cur_transcode_flags & ~basist::cDecodeFlagsAllowJobPool, 0, 0,
			chans.m_c0, chans.m_c1);

		total_verify_compares++;
		if (used_job_pool)
			total_verify_multithreaded++;

		if ((mt_status != st_status) || ((mt_status) && (memcmp(pOutput, verify_buf.data(), output_size_in_bytes) != 0)))
		{
			error_printf("-verify_threaded_transcoding: multithreaded and single threaded transcodes differ! File \"%s\" level %u layer %u face %u format %s (multithreaded %s, single threaded %s)\n",
				base_filename.c_str(), level_index, layer_index, face_index, basist::basis_get_format_name(fmt),
				mt_status ? "succeeded" : "failed", st_status ? "succeeded" : "failed");
			return false;
		}

		return mt_status;
	};

	auto print_verify_summary = [&]()
	{
		if (verify_mt)
			printf("verify_threaded_transcoding: \"%s\": %u transcodes compared (%u multithreaded), 0 mismatches\n", base_filename.c_str(), total_verify_compares, total_verify_multithreaded);
	};
					
	for (int format_iter = first_format; format_iter < last_slot; format_iter++)
	{
		uint32_t slot_flags = 0;
		if (!unpack_slot_enabled(format_iter, last_format, dec.get_basis_tex_format(), transcode_flags, will_deblock_astc_4x4, slot_flags))
			continue;

		for (uint32_t face_index = 0; face_index < dec.get_faces(); face_index++)
		{
			gpu_images[format_iter][face_index].resize(total_layers);

			for (uint32_t layer_index = 0; layer_index < total_layers; layer_index++)
				gpu_images[format_iter][face_index][layer_index].resize(dec.get_levels());
		}
	}

	// Now transcode the file to all supported texture formats and save mipmapped KTX/DDS files
	uint32_t total_slot_images_transcoded = 0;
	for (int format_iter = first_format; format_iter < last_slot; format_iter++)
	{
		uint32_t slot_flags = 0;
		if (!unpack_slot_enabled(format_iter, last_format, dec.get_basis_tex_format(), transcode_flags, will_deblock_astc_4x4, slot_flags))
			continue;

		const basist::transcoder_texture_format transcoder_tex_fmt = unpack_slot_format(format_iter);
		const std::string fmt_name_str(unpack_slot_name(format_iter));
		const char* pFmt_name = fmt_name_str.c_str();
		cur_transcode_flags = slot_flags;

		// An explicit -transcode_channels value this file can't provide for this format: fail the file (as any failed transcode does) with the reason.
		std::string chan_msg;
		if (transcode_channels_unavailable(chans, transcoder_tex_fmt, dec.is_etc1s(), dec.get_has_alpha() != 0, chan_msg))
		{
			error_printf("Can't transcode to %s: %s\n", pFmt_name, chan_msg.c_str());
			return false;
		}

		for (uint32_t level_index = 0; level_index < dec.get_levels(); level_index++)
		{
			for (uint32_t layer_index = 0; layer_index < total_layers; layer_index++)
			{
				for (uint32_t face_index = 0; face_index < dec.get_faces(); face_index++)
				{
					basist::ktx2_image_level_info level_info;

					if (!dec.get_image_level_info(level_info, level_index, layer_index, face_index))
					{
						error_printf("Failed retrieving image level information (%u %u %u)!\n", layer_index, level_index, face_index);
						return false;
					}

					if ((transcoder_tex_fmt == basist::transcoder_texture_format::cTFPVRTC1_4_RGB) || (transcoder_tex_fmt == basist::transcoder_texture_format::cTFPVRTC1_4_RGBA))
					{
						if (!is_pow2(level_info.m_orig_width) || !is_pow2(level_info.m_orig_height))
						{
							total_pvrtc_nonpow2_warnings++;

							warning_printf("Will not transcode image %u level %u res %ux%u to PVRTC1 (one or more dimension is not a power of 2)\n", layer_index, level_index, level_info.m_width, level_info.m_height);

							// Can't transcode this image level to PVRTC because it's not a pow2 (we're going to support transcoding non-pow2 to the next larger pow2 soon)
							continue;
						}
					}

					basisu::texture_format tex_fmt = basis_get_basisu_texture_format(transcoder_tex_fmt);

					gpu_image& gi = gpu_images[format_iter][face_index][layer_index][level_index];
					gi.init(tex_fmt, level_info.m_orig_width, level_info.m_orig_height);

					// Fill the buffer with psuedo-random bytes, to help more visibly detect cases where the transcoder fails to write to part of the output.
					fill_buffer_with_random_bytes(gi.get_ptr(), gi.get_size_in_bytes());
										
					interval_timer tm;
					tm.start();

					if (!transcode_and_verify(level_index, layer_index, face_index, gi.get_ptr(), gi.get_size_in_bytes(), gi.get_total_blocks(), transcoder_tex_fmt, tm))
					{
						error_printf("Failed transcoding layer %u level %u face %u (%ux%u) to %s: the block data may be invalid or unsupported\n", layer_index, level_index, face_index,
							level_info.m_orig_width, level_info.m_orig_height, pFmt_name);
						return false;
					}

					double total_time = tm.get_elapsed_ms();

					printf("Transcode of layer %u level %u face %u res %ux%u format %s succeeded in %3.3f ms\n", layer_index, level_index, face_index,
						level_info.m_orig_width, level_info.m_orig_height, pFmt_name, total_time);

					total_slot_images_transcoded++;
				}

			} // format_iter

		} // level_index

	} // image_info

	// -format_only of a block format that no image could be transcoded to (PVRTC1 without power of 2 dimensions): an error, not a "Success" that wrote nothing.
	if ((opts.m_unpack_format_only > -1) && (!total_slot_images_transcoded) &&
		(!basist::basis_transcoder_format_is_uncompressed(static_cast<basist::transcoder_texture_format>(opts.m_unpack_format_only))))
	{
		error_printf("%s (%s): no image of this file could be transcoded to it (PVRTC1 needs power of 2 dimensions)\n", unpack_format_only_option(opts).c_str(),
			basist::basis_get_format_name(static_cast<basist::transcoder_texture_format>(opts.m_unpack_format_only)));
		return false;
	}

	// The remaining transcodes (the uncompressed formats below) use the tool's decode flags.
	cur_transcode_flags = transcode_flags;

	// Now write KTX/DDS/ASTC files and unpack them to individual PNG's/EXR's.
	// -validate writes nothing, so it skips this loop (last_write_slot), but it still runs the uncompressed transcodes after it.
	const int last_write_slot = validate_flag ? first_format : last_slot;
	const bool is_cubemap = (dec.get_faces() > 1);
	const bool is_array = (total_layers > 1);
	const bool is_cubemap_array = is_cubemap && is_array;
	const bool is_mipmapped = dec.get_levels() > 1;
	BASISU_NOTE_UNUSED(is_cubemap_array);
	BASISU_NOTE_UNUSED(is_mipmapped);
	
	// The maximum Direct3D array size is 2048.
	const uint32_t MAX_DDS_TEXARRAY_SIZE = 2048;

	for (int format_iter = first_format; format_iter < last_write_slot; format_iter++)
	{
		uint32_t slot_flags = 0;
		if (!unpack_slot_enabled(format_iter, last_format, dec.get_basis_tex_format(), transcode_flags, will_deblock_astc_4x4, slot_flags))
			continue;

		const basist::transcoder_texture_format transcoder_tex_fmt = unpack_slot_format(format_iter);
		const basisu::texture_format tex_fmt = basis_get_basisu_texture_format(transcoder_tex_fmt);
		const std::string fmt_name_str(unpack_slot_name(format_iter));
		const char* pFmt_name = fmt_name_str.c_str();

		const bool is_fmt_astc = basis_is_transcoder_texture_format_astc(transcoder_tex_fmt);

		// TODO: Could write DDS texture arrays.
		
		// No KTX tool that we know of supports cubemap arrays, so write individual cubemap files for each layer.
		if ((!opts.m_no_ktx) && (is_cubemap))
		{
			// Write a separate compressed texture file for each layer in a texarray.
			for (uint32_t layer_index = 0; layer_index < total_layers; layer_index++)
			{
				basisu::vector<gpu_image_vec> cubemap;
				for (uint32_t face_index = 0; face_index < 6; face_index++)
					cubemap.push_back(gpu_images[format_iter][face_index][layer_index]);

				if (!are_gpu_images_complete(cubemap))
				{
					printf("Not writing %s cubemap files for layer %u: not all faces/levels were transcoded to this format\n", pFmt_name, layer_index);
					continue;
				}

				if (!are_cubemap_faces_consistent(cubemap))
				{
					error_printf("KTX2 file is corrupted: cubemap faces have different dimensions or mipmap counts, or a malformed mipmap chain (layer %u)\n", layer_index);
					return false;
				}

				// Write KTX1 file
				{
					std::string ktx_filename(base_filename + string_format("_transcoded_cubemap_%s_layer_%u.ktx", pFmt_name, layer_index));

					if (!write_compressed_texture_file(ktx_filename.c_str(), cubemap, true, is_fmt_astc ? srgb_transfer_func_astc_writing : actual_ktx2_srgb_transfer_func))
					{
						error_printf("Failed writing KTX file \"%s\"!\n", ktx_filename.c_str());
						return false;
					}
					printf("Wrote .KTX cubemap file \"%s\"\n", ktx_filename.c_str());
				}
								
				// Write .DDS file
				if (does_dds_support_format(cubemap[0][0].get_format()))
				{
					std::string dds_filename(base_filename + string_format("_transcoded_cubemap_%s_layer_%u.dds", pFmt_name, layer_index));

					if (!write_compressed_texture_file(dds_filename.c_str(), cubemap, true, actual_ktx2_srgb_transfer_func))
					{
						error_printf("Failed writing DDS file \"%s\"!\n", dds_filename.c_str());
						return false;
					}
					printf("Wrote .DDS cubemap file \"%s\"\n", dds_filename.c_str());
				}
			} // layer_index
		}

		// For texture arrays, let's be adventurous and write a DDS texture array file. RenderDoc and DDSView (DirectXTex) can view them. (Only RenderDoc allows viewing them entirely.)
		if ((!opts.m_no_ktx) && (is_array) && (total_layers <= MAX_DDS_TEXARRAY_SIZE))
		{
			if (does_dds_support_format(tex_fmt))
			{
				basisu::vector<gpu_image_vec> tex_array;
				for (uint32_t layer_index = 0; layer_index < total_layers; layer_index++)
					for (uint32_t face_index = 0; face_index < dec.get_faces(); face_index++)
						tex_array.push_back(gpu_images[format_iter][face_index][layer_index]);

				std::string dds_filename(base_filename + string_format("_transcoded_array_%s.dds", pFmt_name));

				if (!are_gpu_images_complete(tex_array))
				{
					printf("Not writing %s texture array file: not all images/levels were transcoded to this format\n", pFmt_name);
				}
				else
				{
					if (!write_compressed_texture_file(dds_filename.c_str(), tex_array, is_cubemap, actual_ktx2_srgb_transfer_func))
					{
						error_printf("Failed writing DDS file \"%s\"!\n", dds_filename.c_str());
						return false;
					}
					printf("Wrote .DDS texture array file \"%s\"\n", dds_filename.c_str());
				}
			}
		}

		// Now unpack each layer and face individually and write KTX/DDS/ASTC/PNG/EXR/OUT files for each
		for (uint32_t layer_index = 0; layer_index < total_layers; layer_index++)
		{
			for (uint32_t face_index = 0; face_index < dec.get_faces(); face_index++)
			{
				gpu_image_vec& gi = gpu_images[format_iter][face_index][layer_index];

				if (!gi.size())
					continue;

				uint32_t level;
				for (level = 0; level < gi.size(); level++)
					if (!gi[level].get_total_blocks())
						break;

				if (level < gi.size())
					continue;

				if (!is_gpu_mip_chain_valid(gi))
				{
					error_printf("Layer %u face %u has a malformed mipmap chain, file is corrupted\n", layer_index, face_index);
					return false;
				}

				// Write separate compressed KTX/DDS textures with mipmap levels for each individual texarray layer and face.
				if (!opts.m_no_ktx)
				{
					// Write KTX
					{
						std::string ktx_filename;
						if (is_cubemap)
							ktx_filename = base_filename + string_format("_transcoded_%s_face_%u_layer_%04u.ktx", pFmt_name, face_index, layer_index);
						else
							ktx_filename = base_filename + string_format("_transcoded_%s_layer_%04u.ktx", pFmt_name, layer_index);

						if (!write_compressed_texture_file(ktx_filename.c_str(), gi, is_fmt_astc ? srgb_transfer_func_astc_writing : actual_ktx2_srgb_transfer_func))
						{
							error_printf("Failed writing KTX file \"%s\"!\n", ktx_filename.c_str());
							return false;
						}
						printf("Wrote .KTX file \"%s\"\n", ktx_filename.c_str());
					}

					// Write DDS if it supports this texture format
					if (does_dds_support_format(gi[0].get_format()))
					{
						std::string dds_filename;
						if (is_cubemap)
							dds_filename = base_filename + string_format("_transcoded_%s_face_%u_layer_%04u.dds", pFmt_name, face_index, layer_index);
						else
							dds_filename = base_filename + string_format("_transcoded_%s_layer_%04u.dds", pFmt_name, layer_index);

						if (!write_compressed_texture_file(dds_filename.c_str(), gi, actual_ktx2_srgb_transfer_func))
						{
							error_printf("Failed writing DDS file \"%s\"!\n", dds_filename.c_str());
							return false;
						}
						printf("Wrote .DDS file \"%s\"\n", dds_filename.c_str());
					}
				}

				// Now unpack and save PNG/EXR files
				for (uint32_t level_index = 0; level_index < gi.size(); level_index++)
				{
					basist::ktx2_image_level_info level_info;

					if (!dec.get_image_level_info(level_info, level_index, layer_index, face_index))
					{
						error_printf("Failed retrieving image level information (%u %u %u)!\n", layer_index, level_index, face_index);
						return false;
					}

					if (basist::basis_transcoder_format_is_hdr(transcoder_tex_fmt))
					{
						imagef u;

						if (!gi[level_index].unpack_hdr(u))
						{
							warning_printf("Failed unpacking HDR GPU texture data (%u %u %u %u). Unpacking as much as possible.\n", format_iter, layer_index, level_index, face_index);
							total_unpack_warnings++;
						}

						if (!opts.m_ktx_only)
						{
							std::string rgb_filename;
							if (gi.size() > 1)
								rgb_filename = base_filename + string_format("_hdr_unpacked_rgb_%s_level_%u_face_%u_layer_%04u.exr", pFmt_name, level_index, face_index, layer_index);
							else
								rgb_filename = base_filename + string_format("_hdr_unpacked_rgb_%s_face_%u_layer_%04u.exr", pFmt_name, face_index, layer_index);

							if (!write_exr(rgb_filename.c_str(), u, 3, 0))
							{
								error_printf("Failed writing to EXR file \"%s\"\n", rgb_filename.c_str());
								return false;
							}
							printf("Wrote .EXR file \"%s\"\n", rgb_filename.c_str());
						}

						// Save .astc
						if ((!opts.m_ktx_only) && basist::basis_is_transcoder_texture_format_astc(transcoder_tex_fmt))
						{
							std::string astc_filename;
							if (gi.size() > 1)
								astc_filename = base_filename + string_format("_unpacked_%s_level_%u_face_%u_layer_%04u.astc", pFmt_name, level_index, face_index, layer_index);
							else
								astc_filename = base_filename + string_format("_unpacked_%s_face_%u_layer_%04u.astc", pFmt_name, face_index, layer_index);

							const gpu_image& level_g = gi[level_index];

							if (!write_astc_file(astc_filename.c_str(), level_g.get_ptr(), level_g.get_block_width(), level_g.get_block_height(), level_g.get_pixel_width(), level_g.get_pixel_height()))
							{
								error_printf("Failed writing to .ASTC file \"%s\"\n", astc_filename.c_str());
								return false;
							}
							printf("Wrote .ASTC file \"%s\"\n", astc_filename.c_str());
						}
					}
					else
					{
						image u;
						if (!gi[level_index].unpack(u, srgb_transfer_func_astc_unpacking))
						{
							warning_printf("Failed unpacking GPU texture data (%u %u %u %u). Unpacking as much as possible.\n", format_iter, layer_index, level_index, face_index);
							total_unpack_warnings++;
						}
						//u.crop(level_info.m_orig_width, level_info.m_orig_height);

						bool write_png = true;

						// Save PNG (ignoring alpha)
						if ((!opts.m_ktx_only) && (write_png))
						{
							std::string rgb_filename;
							if (gi.size() > 1)
								rgb_filename = base_filename + string_format("_unpacked_rgb_%s_level_%u_face_%u_layer_%04u.png", pFmt_name, level_index, face_index, layer_index);
							else
								rgb_filename = base_filename + string_format("_unpacked_rgb_%s_face_%u_layer_%04u.png", pFmt_name, face_index, layer_index);
							if (!save_png(rgb_filename, u, cImageSaveIgnoreAlpha))
							{
								error_printf("Failed writing to PNG file \"%s\"\n", rgb_filename.c_str());
								return false;
							}
							printf("Wrote .PNG file \"%s\"\n", rgb_filename.c_str());
						}
												
						// Save alpha
						if (basis_transcoder_format_has_alpha(transcoder_tex_fmt) && (!opts.m_ktx_only) && (write_png))
						{
							std::string a_filename;
							if (gi.size() > 1)
								a_filename = base_filename + string_format("_unpacked_a_%s_level_%u_face_%u_layer_%04u.png", pFmt_name, level_index, face_index, layer_index);
							else
								a_filename = base_filename + string_format("_unpacked_a_%s_face_%u_layer_%04u.png", pFmt_name, face_index, layer_index);
							if (!save_png(a_filename, u, cImageSaveGrayscale, 3))
							{
								error_printf("Failed writing to PNG file \"%s\"\n", a_filename.c_str());
								return false;
							}
							printf("Wrote .PNG file \"%s\"\n", a_filename.c_str());

							std::string rgba_filename;
							if (gi.size() > 1)
								rgba_filename = base_filename + string_format("_unpacked_rgba_%s_level_%u_face_%u_layer_%04u.png", pFmt_name, level_index, face_index, layer_index);
							else
								rgba_filename = base_filename + string_format("_unpacked_rgba_%s_face_%u_layer_%04u.png", pFmt_name, face_index, layer_index);
							if (!save_png(rgba_filename, u))
							{
								error_printf("Failed writing to PNG file \"%s\"\n", rgba_filename.c_str());
								return false;
							}
							printf("Wrote .PNG file \"%s\"\n", rgba_filename.c_str());
						}

						// Save .astc
						if ((!opts.m_ktx_only) && basist::basis_is_transcoder_texture_format_astc(transcoder_tex_fmt))
						{
							std::string astc_filename;
							if (gi.size() > 1)
								astc_filename = base_filename + string_format("_unpacked_%s_level_%u_face_%u_layer_%04u.astc", pFmt_name, level_index, face_index, layer_index);
							else
								astc_filename = base_filename + string_format("_unpacked_%s_face_%u_layer_%04u.astc", pFmt_name, face_index, layer_index);

							const gpu_image& level_g = gi[level_index];

							if (!write_astc_file(astc_filename.c_str(), level_g.get_ptr(), level_g.get_block_width(), level_g.get_block_height(), level_g.get_pixel_width(), level_g.get_pixel_height()))
							{
								error_printf("Failed writing to .ASTC file \"%s\"\n", astc_filename.c_str());
								return false;
							}
							printf("Wrote .ASTC file \"%s\"\n", astc_filename.c_str());
						}

						// Save .OUT
						if ((transcoder_tex_fmt == basist::transcoder_texture_format::cTFFXT1_RGB) && (opts.m_write_out))
						{
							std::string out_filename;
							if (gi.size() > 1)
								out_filename = base_filename + string_format("_unpacked_rgb_%s_level_%u_face_%u_layer_%04u.out", pFmt_name, level_index, face_index, layer_index);
							else
								out_filename = base_filename + string_format("_unpacked_rgb_%s_face_%u_layer_%04u.out", pFmt_name, face_index, layer_index);
							if (!write_3dfx_out_file(out_filename.c_str(), gi[level_index]))
							{
								error_printf("Failed writing to OUT file \"%s\"\n", out_filename.c_str());
								return false;
							}
							printf("Wrote .OUT file \"%s\"\n", out_filename.c_str());
						}
						
					} // is_hdr

				} // level_index

			} // face_index

		} // layer_index

	} // format_iter

	// -validate: round-trip each transcoded block image back to pixels, like DDS -validate (writing nothing), and fail on the first one that
	// doesn't unpack. (-unpack unpacks them in its write loop above, where a failure is a per-image warning that fails the run at the end.)
	if (validate_flag)
	{
		for (int format_iter = first_format; format_iter < last_slot; format_iter++)
		{
			uint32_t slot_flags = 0;
			if (!unpack_slot_enabled(format_iter, last_format, dec.get_basis_tex_format(), transcode_flags, will_deblock_astc_4x4, slot_flags))
				continue;

			const basist::transcoder_texture_format transcoder_tex_fmt = unpack_slot_format(format_iter);
			const std::string fmt_name_str(unpack_slot_name(format_iter));

			for (uint32_t layer_index = 0; layer_index < total_layers; layer_index++)
			{
				for (uint32_t face_index = 0; face_index < dec.get_faces(); face_index++)
				{
					const gpu_image_vec& gi = gpu_images[format_iter][face_index][layer_index];

					for (uint32_t level_index = 0; level_index < gi.size(); level_index++)
					{
						// Not transcoded (PVRTC1 without power of 2 dimensions, warned above).
						if (!gi[level_index].get_total_blocks())
							continue;

						bool unpack_ok;
						if (basist::basis_transcoder_format_is_hdr(transcoder_tex_fmt))
						{
							imagef u;
							unpack_ok = gi[level_index].unpack_hdr(u);
						}
						else
						{
							image u;
							unpack_ok = gi[level_index].unpack(u, srgb_transfer_func_astc_unpacking);
						}

						if (!unpack_ok)
						{
							error_printf("Failed unpacking %s block data to pixels (layer %u, face %u, level %u)\n", fmt_name_str.c_str(), layer_index, face_index, level_index);
							return false;
						}
					}
				}
			}
		}
	}

	// The uncompressed formats: transcoded under -unpack and -validate (-validate only skips the file writes, see the (!validate_flag) checks below).
	if (is_hdr)
	{
		// RGBA HALF
		if (unpack_uncompressed_wanted(opts, basist::transcoder_texture_format::cTFRGBA_HALF, dec.get_basis_tex_format()))
		{
			for (uint32_t level_index = 0; level_index < dec.get_levels(); level_index++)
			{
				for (uint32_t layer_index = 0; layer_index < total_layers; layer_index++)
				{
					for (uint32_t face_index = 0; face_index < dec.get_faces(); face_index++)
					{
						const basist::transcoder_texture_format transcoder_tex_fmt = basist::transcoder_texture_format::cTFRGBA_HALF;

						basist::ktx2_image_level_info level_info;

						if (!dec.get_image_level_info(level_info, level_index, layer_index, face_index))
						{
							fmt_error_printf("Failed retrieving image level information ({} {} {})!\n", layer_index, level_index, face_index);
							return false;
						}

						const uint32_t total_pixels = level_info.m_orig_width * level_info.m_orig_height;

						basisu::vector<basist::half_float> half_img(total_pixels * 4);

						fill_buffer_with_random_bytes(&half_img[0], half_img.size_in_bytes());

						interval_timer tm;
						tm.start();

						if (!transcode_and_verify(level_index, layer_index, face_index, half_img.data(), half_img.size_in_bytes(), total_pixels, transcoder_tex_fmt, tm))
						{
							fmt_error_printf("Failed transcoding layer {} level {} face {} ({}x{}) to {}: the block data may be invalid or unsupported\n", layer_index, level_index, face_index,
								level_info.m_orig_width, level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt));
							return false;
						}

						double total_transcode_time = tm.get_elapsed_ms();

						fmt_printf("Transcode of level {} layer {} face {} res {}x{} format {} succeeded in {} ms\n", 
							level_index, layer_index, face_index, 
							level_info.m_orig_width, level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt), total_transcode_time);

						if ((!validate_flag) && (!opts.m_ktx_only))
						{
							// TODO: HDR alpha support
							imagef float_img(level_info.m_orig_width, level_info.m_orig_height);

							for (uint32_t y = 0; y < level_info.m_orig_height; y++)
								for (uint32_t x = 0; x < level_info.m_orig_width; x++)
									for (uint32_t c = 0; c < 4; c++)
										float_img(x, y)[c] = basist::half_to_float(half_img[(x + y * level_info.m_orig_width) * 4 + c]);

							std::string rgb_filename(base_filename + fmt_string("_hdr_unpacked_rgba_{}_level_{}_face_{}_layer_{04}.exr", basist::basis_get_format_name(transcoder_tex_fmt), level_index, face_index, layer_index));
							if (!write_exr(rgb_filename.c_str(), float_img, 3, 0))
							{
								fmt_error_printf("Failed writing to .EXR file \"{}\"\n", rgb_filename.c_str());
								return false;
							}
							fmt_printf("Wrote .EXR file \"{}\"\n", rgb_filename.c_str());
						}

					} // face_index
				} // layer_index 
			} // level_index
		}

		// RGB HALF
		if (unpack_uncompressed_wanted(opts, basist::transcoder_texture_format::cTFRGB_HALF, dec.get_basis_tex_format()))
		{
			for (uint32_t level_index = 0; level_index < dec.get_levels(); level_index++)
			{
				for (uint32_t layer_index = 0; layer_index < total_layers; layer_index++)
				{
					for (uint32_t face_index = 0; face_index < dec.get_faces(); face_index++)
					{
						const basist::transcoder_texture_format transcoder_tex_fmt = basist::transcoder_texture_format::cTFRGB_HALF;

						basist::ktx2_image_level_info level_info;

						if (!dec.get_image_level_info(level_info, level_index, layer_index, face_index))
						{
							fmt_error_printf("Failed retrieving image level information ({} {} {})!\n", layer_index, level_index, face_index);
							return false;
						}

						const uint32_t total_pixels = level_info.m_orig_width * level_info.m_orig_height;

						basisu::vector<basist::half_float> half_img(total_pixels * 3);

						fill_buffer_with_random_bytes(&half_img[0], half_img.size_in_bytes());

						interval_timer tm;
						tm.start();

						if (!transcode_and_verify(level_index, layer_index, face_index, half_img.data(), half_img.size_in_bytes(), total_pixels, transcoder_tex_fmt, tm))
						{
							fmt_error_printf("Failed transcoding layer {} level {} face {} ({}x{}) to {}: the block data may be invalid or unsupported\n", layer_index, level_index, face_index,
								level_info.m_orig_width, level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt));
							return false;
						}

						double total_transcode_time = tm.get_elapsed_ms();

						fmt_printf("Transcode of level {} layer {} face {} res {}x{} format {} succeeded in {} ms\n",
							level_index, layer_index, face_index,
							level_info.m_orig_width, level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt), total_transcode_time);

						if ((!validate_flag) && (!opts.m_ktx_only))
						{
							// TODO: HDR alpha support
							imagef float_img(level_info.m_orig_width, level_info.m_orig_height);

							for (uint32_t y = 0; y < level_info.m_orig_height; y++)
								for (uint32_t x = 0; x < level_info.m_orig_width; x++)
									for (uint32_t c = 0; c < 3; c++)
										float_img(x, y)[c] = basist::half_to_float(half_img[(x + y * level_info.m_orig_width) * 3 + c]);

							std::string rgb_filename(base_filename + fmt_string("_hdr_unpacked_rgb_{}_level_{}_face_{}_layer_{04}.exr", basist::basis_get_format_name(transcoder_tex_fmt), level_index, face_index, layer_index));
							if (!write_exr(rgb_filename.c_str(), float_img, 3, 0))
							{
								fmt_error_printf("Failed writing to .EXR file \"{}\"\n", rgb_filename.c_str());
								return false;
							}
							fmt_printf("Wrote .EXR file \"{}\"\n", rgb_filename.c_str());
						}

					} // face_index
				} // layer_index 
			} // level_index
		}

		// RGB_9E5
		if (unpack_uncompressed_wanted(opts, basist::transcoder_texture_format::cTFRGB_9E5, dec.get_basis_tex_format()))
		{
			for (uint32_t level_index = 0; level_index < dec.get_levels(); level_index++)
			{
				for (uint32_t layer_index = 0; layer_index < total_layers; layer_index++)
				{
					for (uint32_t face_index = 0; face_index < dec.get_faces(); face_index++)
					{
						const basist::transcoder_texture_format transcoder_tex_fmt = basist::transcoder_texture_format::cTFRGB_9E5;

						basist::ktx2_image_level_info level_info;

						if (!dec.get_image_level_info(level_info, level_index, layer_index, face_index))
						{
							fmt_error_printf("Failed retrieving image level information ({} {} {})!\n", layer_index, level_index, face_index);
							return false;
						}

						const uint32_t total_pixels = level_info.m_orig_width * level_info.m_orig_height;

						basisu::vector<uint32_t> rgb9e5_img(total_pixels);

						fill_buffer_with_random_bytes(&rgb9e5_img[0], rgb9e5_img.size_in_bytes());

						interval_timer tm;
						tm.start();

						if (!transcode_and_verify(level_index, layer_index, face_index, rgb9e5_img.data(), rgb9e5_img.size_in_bytes(), total_pixels, transcoder_tex_fmt, tm))
						{
							fmt_error_printf("Failed transcoding layer {} level {} face {} ({}x{}) to {}: the block data may be invalid or unsupported\n", layer_index, level_index, face_index,
								level_info.m_orig_width, level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt));
							return false;
						}

						double total_transcode_time = tm.get_elapsed_ms();

						fmt_printf("Transcode of level {} layer {} face {} res {}x{} format {} succeeded in {} ms\n",
							level_index, layer_index, face_index,
							level_info.m_orig_width, level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt), total_transcode_time);

						if ((!validate_flag) && (!opts.m_ktx_only))
						{
							// TODO: HDR alpha support
							imagef float_img(level_info.m_orig_width, level_info.m_orig_height);

							for (uint32_t y = 0; y < level_info.m_orig_height; y++)
								for (uint32_t x = 0; x < level_info.m_orig_width; x++)
									astc_helpers::unpack_rgb9e5(rgb9e5_img[x + y * level_info.m_orig_width], float_img(x, y)[0], float_img(x, y)[1], float_img(x, y)[2]);

							std::string rgb_filename(base_filename + fmt_string("_hdr_unpacked_rgb_{}_level_{}_face_{}_layer_{04}.exr", basist::basis_get_format_name(transcoder_tex_fmt), level_index, face_index, layer_index));
							if (!write_exr(rgb_filename.c_str(), float_img, 3, 0))
							{
								fmt_error_printf("Failed writing to .EXR file \"{}\"\n", rgb_filename.c_str());
								return false;
							}
							fmt_printf("Wrote .EXR file \"{}\"\n", rgb_filename.c_str());
						}

					} // face_index
				} // layer_index 
			} // level_index
		}
					
	}
	else
	{
		// RGBA 32bpp
		if (unpack_uncompressed_wanted(opts, basist::transcoder_texture_format::cTFRGBA32, dec.get_basis_tex_format()))
		{
			for (uint32_t level_index = 0; level_index < dec.get_levels(); level_index++)
			{
				for (uint32_t layer_index = 0; layer_index < total_layers; layer_index++)
				{
					for (uint32_t face_index = 0; face_index < dec.get_faces(); face_index++)
					{
						const basist::transcoder_texture_format transcoder_tex_fmt = basist::transcoder_texture_format::cTFRGBA32;

						basist::ktx2_image_level_info level_info;

						if (!dec.get_image_level_info(level_info, level_index, layer_index, face_index))
						{
							fmt_error_printf("Failed retrieving image level information ({} {} {})!\n", layer_index, level_index, face_index);
							return false;
						}

						const uint32_t total_pixels = level_info.m_orig_width * level_info.m_orig_height;

						image img(level_info.m_orig_width, level_info.m_orig_height);

						fill_buffer_with_random_bytes(img.get_ptr(), img.get_total_pixels() * sizeof(color_rgba));

						interval_timer tm;
						tm.start();

						if (!transcode_and_verify(level_index, layer_index, face_index, img.get_ptr(), img.get_total_pixels() * sizeof(color_rgba), total_pixels, transcoder_tex_fmt, tm))
						{
							fmt_error_printf("Failed transcoding layer {} level {} face {} ({}x{}) to {}: the block data may be invalid or unsupported\n", layer_index, level_index, face_index,
								level_info.m_orig_width, level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt));
							return false;
						}

						double total_transcode_time = tm.get_elapsed_ms();

						fmt_printf("Transcode of level {} layer {} face {} res {}x{} format {} succeeded in {} ms\n",
							level_index, layer_index, face_index,
							level_info.m_orig_width, level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt), total_transcode_time);

						if ((!validate_flag) && (!opts.m_ktx_only))
						{
							std::string rgba_filename(base_filename + fmt_string("_unpacked_rgba_{}_level_{}_face_{}_layer{04}.png", basist::basis_get_format_name(transcoder_tex_fmt), level_index, face_index, layer_index));
							if (!save_png(rgba_filename, img))
							{
								error_printf("Failed writing to .PNG file \"%s\"\n", rgba_filename.c_str());
								return false;
							}

							std::string rgb_filename(base_filename + fmt_string("_unpacked_rgb_{}_level_{}_face_{}_layer{04}.png", basist::basis_get_format_name(transcoder_tex_fmt), level_index, face_index, layer_index));
							if (!save_png(rgb_filename, img, cImageSaveIgnoreAlpha))
							{
								error_printf("Failed writing to .PNG file \"%s\"\n", rgb_filename.c_str());
								return false;
							}
							printf("Wrote .PNG file \"%s\"\n", rgb_filename.c_str());

							std::string a_filename(base_filename + fmt_string("_unpacked_a_{}_{}_{}_{04}.png", basist::basis_get_format_name(transcoder_tex_fmt), level_index, face_index, layer_index));
							if (!save_png(a_filename, img, cImageSaveGrayscale, 3))
							{
								error_printf("Failed writing to .PNG file \"%s\"\n", a_filename.c_str());
								return false;
							}
							printf("Wrote .PNG file \"%s\"\n", a_filename.c_str());
						}

					} // face_index
				} // layer_index 
			} // level_index
		}

		// RGB565
		if (unpack_uncompressed_wanted(opts, basist::transcoder_texture_format::cTFRGB565, dec.get_basis_tex_format()))
		{
			for (uint32_t level_index = 0; level_index < dec.get_levels(); level_index++)
			{
				for (uint32_t layer_index = 0; layer_index < total_layers; layer_index++)
				{
					for (uint32_t face_index = 0; face_index < dec.get_faces(); face_index++)
					{
						const basist::transcoder_texture_format transcoder_tex_fmt = basist::transcoder_texture_format::cTFRGB565;

						basist::ktx2_image_level_info level_info;

						if (!dec.get_image_level_info(level_info, level_index, layer_index, face_index))
						{
							fmt_error_printf("Failed retrieving image level information ({} {} {})!\n", layer_index, level_index, face_index);
							return false;
						}

						const uint32_t total_pixels = level_info.m_orig_width * level_info.m_orig_height;
					
						basisu::vector<uint16_t> packed_img(total_pixels);
											
						fill_buffer_with_random_bytes(packed_img.get_ptr(), packed_img.size_in_bytes());

						interval_timer tm;
						tm.start();

						if (!transcode_and_verify(level_index, layer_index, face_index, packed_img.get_ptr(), packed_img.size_in_bytes(), total_pixels, transcoder_tex_fmt, tm))
						{
							fmt_error_printf("Failed transcoding layer {} level {} face {} ({}x{}) to {}: the block data may be invalid or unsupported\n", layer_index, level_index, face_index,
								level_info.m_orig_width, level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt));
							return false;
						}
											
						double total_transcode_time = tm.get_elapsed_ms();

						image img(level_info.m_orig_width, level_info.m_orig_height);

						for (uint32_t y = 0; y < level_info.m_orig_height; y++)
						{
							for (uint32_t x = 0; x < level_info.m_orig_width; x++)
							{
								const uint16_t p = packed_img[x + y * level_info.m_orig_width];
								uint32_t r = p >> 11, g = (p >> 5) & 63, b = p & 31;
								r = (r << 3) | (r >> 2);
								g = (g << 2) | (g >> 4);
								b = (b << 3) | (b >> 2);
								img(x, y).set(r, g, b, 255);
							}
						}

						fmt_printf("Transcode of level {} layer {} face {} res {}x{} format {} succeeded in {} ms\n",
							level_index, layer_index, face_index,
							level_info.m_orig_width, level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt), total_transcode_time);

						if ((!validate_flag) && (!opts.m_ktx_only))
						{
							std::string rgb_filename(base_filename + fmt_string("_unpacked_rgb_{}_level_{}_face_{}_layer{04}.png", basist::basis_get_format_name(transcoder_tex_fmt), level_index, face_index, layer_index));
							if (!save_png(rgb_filename, img, cImageSaveIgnoreAlpha))
							{
								error_printf("Failed writing to .PNG file \"%s\"\n", rgb_filename.c_str());
								return false;
							}
							printf("Wrote .PNG file \"%s\"\n", rgb_filename.c_str());

						}

					} // face_index
				} // layer_index 
			} // level_index
		}

		// BGR565 (like RGB565 with R and B swapped: R at bit 0), wherever the transcoder supports it (ETC1S, UASTC LDR 4x4, XUASTC/ASTC LDR, XUBC7; not BC1-5/BC7 sources)
		if (unpack_uncompressed_wanted(opts, basist::transcoder_texture_format::cTFBGR565, dec.get_basis_tex_format()))
		{
			for (uint32_t level_index = 0; level_index < dec.get_levels(); level_index++)
			{
				for (uint32_t layer_index = 0; layer_index < total_layers; layer_index++)
				{
					for (uint32_t face_index = 0; face_index < dec.get_faces(); face_index++)
					{
						const basist::transcoder_texture_format transcoder_tex_fmt = basist::transcoder_texture_format::cTFBGR565;

						basist::ktx2_image_level_info level_info;

						if (!dec.get_image_level_info(level_info, level_index, layer_index, face_index))
						{
							fmt_error_printf("Failed retrieving image level information ({} {} {})!\n", layer_index, level_index, face_index);
							return false;
						}

						const uint32_t total_pixels = level_info.m_orig_width * level_info.m_orig_height;

						basisu::vector<uint16_t> packed_img(total_pixels);

						fill_buffer_with_random_bytes(packed_img.get_ptr(), packed_img.size_in_bytes());

						interval_timer tm;
						tm.start();

						if (!transcode_and_verify(level_index, layer_index, face_index, packed_img.get_ptr(), packed_img.size_in_bytes(), total_pixels, transcoder_tex_fmt, tm))
						{
							fmt_error_printf("Failed transcoding layer {} level {} face {} ({}x{}) to {}: the block data may be invalid or unsupported\n", layer_index, level_index, face_index,
								level_info.m_orig_width, level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt));
							return false;
						}

						double total_transcode_time = tm.get_elapsed_ms();

						image img(level_info.m_orig_width, level_info.m_orig_height);

						for (uint32_t y = 0; y < level_info.m_orig_height; y++)
						{
							for (uint32_t x = 0; x < level_info.m_orig_width; x++)
							{
								const uint16_t p = packed_img[x + y * level_info.m_orig_width];
								uint32_t b = p >> 11, g = (p >> 5) & 63, r = p & 31;
								r = (r << 3) | (r >> 2);
								g = (g << 2) | (g >> 4);
								b = (b << 3) | (b >> 2);
								img(x, y).set(r, g, b, 255);
							}
						}

						fmt_printf("Transcode of level {} layer {} face {} res {}x{} format {} succeeded in {} ms\n",
							level_index, layer_index, face_index,
							level_info.m_orig_width, level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt), total_transcode_time);

						if ((!validate_flag) && (!opts.m_ktx_only))
						{
							std::string rgb_filename(base_filename + fmt_string("_unpacked_rgb_{}_level_{}_face_{}_layer{04}.png", basist::basis_get_format_name(transcoder_tex_fmt), level_index, face_index, layer_index));
							if (!save_png(rgb_filename, img, cImageSaveIgnoreAlpha))
							{
								error_printf("Failed writing to .PNG file \"%s\"\n", rgb_filename.c_str());
								return false;
							}
							printf("Wrote .PNG file \"%s\"\n", rgb_filename.c_str());

						}

					} // face_index
				} // layer_index
			} // level_index
		}

		// RGBA4444
		if (unpack_uncompressed_wanted(opts, basist::transcoder_texture_format::cTFRGBA4444, dec.get_basis_tex_format()))
		{
			for (uint32_t level_index = 0; level_index < dec.get_levels(); level_index++)
			{
				for (uint32_t layer_index = 0; layer_index < total_layers; layer_index++)
				{
					for (uint32_t face_index = 0; face_index < dec.get_faces(); face_index++)
					{
						const basist::transcoder_texture_format transcoder_tex_fmt = basist::transcoder_texture_format::cTFRGBA4444;

						basist::ktx2_image_level_info level_info;

						if (!dec.get_image_level_info(level_info, level_index, layer_index, face_index))
						{
							fmt_error_printf("Failed retrieving image level information ({} {} {})!\n", layer_index, level_index, face_index);
							return false;
						}

						const uint32_t total_pixels = level_info.m_orig_width * level_info.m_orig_height;

						basisu::vector<uint16_t> packed_img(total_pixels);

						fill_buffer_with_random_bytes(packed_img.get_ptr(), packed_img.size_in_bytes());

						interval_timer tm;
						tm.start();

						if (!transcode_and_verify(level_index, layer_index, face_index, packed_img.get_ptr(), packed_img.size_in_bytes(), total_pixels, transcoder_tex_fmt, tm))
						{
							fmt_error_printf("Failed transcoding layer {} level {} face {} ({}x{}) to {}: the block data may be invalid or unsupported\n", layer_index, level_index, face_index,
								level_info.m_orig_width, level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt));
							return false;
						}

						double total_transcode_time = tm.get_elapsed_ms();

						image img(level_info.m_orig_width, level_info.m_orig_height);

						for (uint32_t y = 0; y < level_info.m_orig_height; y++)
						{
							for (uint32_t x = 0; x < level_info.m_orig_width; x++)
							{
								const uint16_t p = packed_img[x + y * level_info.m_orig_width];
								uint32_t r = p >> 12, g = (p >> 8) & 15, b = (p >> 4) & 15, a = p & 15;
								r = (r << 4) | r;
								g = (g << 4) | g;
								b = (b << 4) | b;
								a = (a << 4) | a;
								img(x, y).set(r, g, b, a);
							}
						}

						fmt_printf("Transcode of level {} layer {} face {} res {}x{} format {} succeeded in {} ms\n",
							level_index, layer_index, face_index,
							level_info.m_orig_width, level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt), total_transcode_time);

						if ((!validate_flag) && (!opts.m_ktx_only))
						{
							std::string rgba_filename(base_filename + fmt_string("_unpacked_rgba_{}_level_{}_face_{}_layer{04}.png", basist::basis_get_format_name(transcoder_tex_fmt), level_index, face_index, layer_index));
							if (!save_png(rgba_filename, img))
							{
								error_printf("Failed writing to .PNG file \"%s\"\n", rgba_filename.c_str());
								return false;
							}

							std::string rgb_filename(base_filename + fmt_string("_unpacked_rgb_{}_level_{}_face_{}_layer{04}.png", basist::basis_get_format_name(transcoder_tex_fmt), level_index, face_index, layer_index));
							if (!save_png(rgb_filename, img, cImageSaveIgnoreAlpha))
							{
								error_printf("Failed writing to .PNG file \"%s\"\n", rgb_filename.c_str());
								return false;
							}
							printf("Wrote .PNG file \"%s\"\n", rgb_filename.c_str());

							std::string a_filename(base_filename + fmt_string("_unpacked_a_{}_{}_{}_{04}.png", basist::basis_get_format_name(transcoder_tex_fmt), level_index, face_index, layer_index));
							if (!save_png(a_filename, img, cImageSaveGrayscale, 3))
							{
								error_printf("Failed writing to .PNG file \"%s\"\n", a_filename.c_str());
								return false;
							}
							printf("Wrote .PNG file \"%s\"\n", a_filename.c_str());
						}

					} // face_index
				} // layer_index 
			} // level_index
		}
	}

	print_verify_summary();

	if (opts.m_comp_params.m_compute_stats)
	{
		if (!print_ktx2_unpack_stats(dec, opts, gpu_images, first_format, last_format, last_slot, transcode_flags, will_deblock_astc_4x4, srgb_transfer_func_astc_unpacking, chans))
			return false;
	}

	return true;
}

static bool vec_is_ascii(const uint8_vec& v)
{
	bool is_ascii = true;

	for (uint32_t j = 0; j < v.size(); j++)
	{
		uint8_t c = v[j];
		if (!c)
			break;

		if ((c < 32) || (c > 127))
		{
			is_ascii = false;
			break;
		}
	} // j

	return is_ascii;
}

static bool unpack_and_validate_basis_file(
	uint32_t file_index,
	const std::string &base_filename,
	uint8_vec &basis_file_data,
	command_line_params& opts, 
	FILE *pCSV_file,
	uint32_t &total_unpack_warnings,
	uint32_t &total_pvrtc_nonpow2_warnings)
{
	const bool validate_flag = (opts.m_mode == cValidate);

	basist::basisu_transcoder dec;

	if (!opts.m_fuzz_testing)
	{
		// Skip the full validation, which CRC16's the entire file.

		// Validate the file - note this isn't necessary for transcoding
		if (!dec.validate_file_checksums(&basis_file_data[0], (uint32_t)basis_file_data.size(), true))
		{
			if (basis_file_has_malformed_key_values(&basis_file_data[0], (uint32_t)basis_file_data.size()))
				error_printf("The file's key/value (extended) section is malformed: the file is invalid!\n");
			else
				error_printf("File version is unsupported, or file failed one or more CRC checks!\n");
			
			return false;
		}
	}

	printf("File version and CRC checks succeeded\n");

	basist::basisu_file_info fileinfo;
	if (!dec.get_file_info(&basis_file_data[0], (uint32_t)basis_file_data.size(), fileinfo))
	{
		if (basis_file_has_malformed_key_values(&basis_file_data[0], (uint32_t)basis_file_data.size()))
			error_printf("The file's key/value (extended) section is malformed: the file is invalid!\n");
		else
			error_printf("Failed retrieving Basis file information!\n");
		return false;
	}

	assert(fileinfo.m_total_images == fileinfo.m_image_mipmap_levels.size());
	assert(fileinfo.m_total_images == dec.get_total_images(&basis_file_data[0], (uint32_t)basis_file_data.size()));

	printf("File info:\n");
	printf("  Version: %X\n", fileinfo.m_version);
	printf("  Total header size: %u\n", fileinfo.m_total_header_size);
	printf("  Total selectors: %u\n", fileinfo.m_total_selectors);
	printf("  Selector codebook size: %u\n", fileinfo.m_selector_codebook_size);
	printf("  Total endpoints: %u\n", fileinfo.m_total_endpoints);
	printf("  Endpoint codebook size: %u\n", fileinfo.m_endpoint_codebook_size);
	printf("  Tables size: %u\n", fileinfo.m_tables_size);
	printf("  Slices size: %u\n", fileinfo.m_slices_size);
	fmt_printf("  Block Dimensions: {}x{}\n", fileinfo.m_block_width, fileinfo.m_block_height);

	// HDR or LDR comes from the format itself (never set per case below), so a new HDR format can't be misclassified: it picks the uncompressed outputs (RGBA/RGB half + 9E5 vs. RGBA32/565/4444).
	const bool is_hdr = basist::basis_tex_format_is_hdr(fileinfo.m_tex_format);

	std::string fmt_str_temp;
	
	const char* pFmt_str = nullptr;
	switch (fileinfo.m_tex_format)
	{
	case basist::basis_tex_format::cETC1S:
	{
		pFmt_str = "ETC1S";
		break;
	}
	case basist::basis_tex_format::cUASTC_LDR_4x4:
	{
		pFmt_str = "UASTC_LDR_4x4";
		break;
	}
	case basist::basis_tex_format::cUASTC_HDR_4x4:
	{
		pFmt_str = "UASTC_HDR_4x4";
		break;
	}
	case basist::basis_tex_format::cASTC_HDR_6x6:
	{
		pFmt_str = "ASTC_HDR_6x6";
		break;
	}
	case basist::basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE:
	{
		pFmt_str = "UASTC_HDR_6x6_INTERMEDIATE";
		break;
	}
	case basist::basis_tex_format::cXUASTC_LDR_4x4:
	case basist::basis_tex_format::cXUASTC_LDR_5x4:
	case basist::basis_tex_format::cXUASTC_LDR_5x5:
	case basist::basis_tex_format::cXUASTC_LDR_6x5:
	case basist::basis_tex_format::cXUASTC_LDR_6x6:
	case basist::basis_tex_format::cXUASTC_LDR_8x5:
	case basist::basis_tex_format::cXUASTC_LDR_8x6:
	case basist::basis_tex_format::cXUASTC_LDR_10x5:
	case basist::basis_tex_format::cXUASTC_LDR_10x6:
	case basist::basis_tex_format::cXUASTC_LDR_8x8:
	case basist::basis_tex_format::cXUASTC_LDR_10x8:
	case basist::basis_tex_format::cXUASTC_LDR_10x10:
	case basist::basis_tex_format::cXUASTC_LDR_12x10:
	case basist::basis_tex_format::cXUASTC_LDR_12x12:
	{
		uint32_t block_width = 0, block_height = 0;
		basist::get_basis_tex_format_block_size(fileinfo.m_tex_format, block_width, block_height);
		fmt_str_temp = fmt_string("XUASTC_LDR_{}x{}", block_width, block_height);
		pFmt_str = fmt_str_temp.c_str();
		break;
	}
	case basist::basis_tex_format::cASTC_LDR_4x4:
	case basist::basis_tex_format::cASTC_LDR_5x4:
	case basist::basis_tex_format::cASTC_LDR_5x5:
	case basist::basis_tex_format::cASTC_LDR_6x5:
	case basist::basis_tex_format::cASTC_LDR_6x6:
	case basist::basis_tex_format::cASTC_LDR_8x5:
	case basist::basis_tex_format::cASTC_LDR_8x6:
	case basist::basis_tex_format::cASTC_LDR_10x5:
	case basist::basis_tex_format::cASTC_LDR_10x6:
	case basist::basis_tex_format::cASTC_LDR_8x8:
	case basist::basis_tex_format::cASTC_LDR_10x8:
	case basist::basis_tex_format::cASTC_LDR_10x10:
	case basist::basis_tex_format::cASTC_LDR_12x10:
	case basist::basis_tex_format::cASTC_LDR_12x12:
	{
		uint32_t block_width = 0, block_height = 0;
		basist::get_basis_tex_format_block_size(fileinfo.m_tex_format, block_width, block_height);
		fmt_str_temp = fmt_string("ASTC_LDR_{}x{}", block_width, block_height);
		pFmt_str = fmt_str_temp.c_str();
		break;
	}
	case basist::basis_tex_format::cXUBC7:
	{
		pFmt_str = "XUBC7";
		break;
	}
	default:
	{
		// A format this switch doesn't name: a clean failure (no assert), so the new format gets noticed and added above.
		fmt_error_printf("Invalid/unknown format {}!\n", (uint32_t)fileinfo.m_tex_format);
		return false;
	}
	}

	fmt_printf("  Texture format: {}\n", pFmt_str);
		
	printf("  Texture type: %s\n", basist::basis_get_texture_type_name(fileinfo.m_tex_type));
	printf("  us per frame: %u (%f fps)\n", fileinfo.m_us_per_frame, fileinfo.m_us_per_frame ? (1.0f / ((float)fileinfo.m_us_per_frame / 1000000.0f)) : 0.0f);
	printf("  Total slices: %u\n", (uint32_t)fileinfo.m_slice_info.size());
	printf("  Total images: %i\n", fileinfo.m_total_images);
	printf("  Y Flipped: %u, Has alpha slices: %u, sRGB: %u\n", fileinfo.m_y_flipped, fileinfo.m_has_alpha_slices, fileinfo.m_srgb);
	printf("  userdata0: 0x%X userdata1: 0x%X\n", fileinfo.m_userdata0, fileinfo.m_userdata1);
	printf("  Per-image mipmap levels: ");
	for (uint32_t i = 0; i < fileinfo.m_total_images; i++)
		printf("%u ", fileinfo.m_image_mipmap_levels[i]);
	printf("\n");

	basist::key_value_vec key_values;
	if (!dec.get_key_values(&basis_file_data[0], (uint32_t)basis_file_data.size(), key_values))
	{
		error_printf("get_key_values() failed!\n");
		return false;
	}

	fmt_printf("\nTotal key value fields: {}\n", key_values.size_u32());

	if (key_values.size())\
	{
		for (uint32_t k = 0; k < key_values.size(); k++)
		{
			// Always zero terminated, always at least 1 character
			if (vec_is_ascii(key_values[k].m_key))
				fmt_printf(" {}. \"{}\" - {} bytes: ", k, (const char*)key_values[k].m_key.get_ptr(), key_values[k].m_value.size_u32());
			else
				fmt_printf(" {}. [Key not ASCII] - {} bytes: ", k, (const char*)key_values[k].m_key.get_ptr(), key_values[k].m_value.size_u32()); // shouldn't happen, but just in case - we could print as hex

			const uint8_vec& val = key_values[k].m_value;

			// val will always be empty, or it's guaranteed to be zero terminated (we always add an additional 0 at the end)
			if (val.size() >= 100)
			{
				fmt_printf("[too large to print]\n");
				continue;
			}

			if (vec_is_ascii(val))
			{
				fmt_printf("\"{}\"\n", (const char*)val.get_ptr());
			}
			else
			{
				for (uint32_t j = 0; j < val.size(); j++)
				{
					fmt_printf("0x{X} ", val[j]);

					if ((j & 15) == 15)
						fmt_printf("\n");
				} // j

				fmt_printf("\n");
			}

		} // k

		//fmt_printf("\n");
	}

	// the sRGB transfer function to use while astc unpacking (we want this to ideally match what we used during astc encoding)
	bool srgb_transfer_func_astc_unpacking = fileinfo.m_srgb; 
	
	// the sRGB transfer function to use when writing out files (we want to indicate to the caller if the data is sRGB or linear)
	bool srgb_transfer_func_astc_writing = fileinfo.m_srgb; 
	
	const bool is_etc1s = (fileinfo.m_tex_format == basist::basis_tex_format::cETC1S);
	const bool is_uastc_ldr_4x4 = (fileinfo.m_tex_format == basist::basis_tex_format::cUASTC_LDR_4x4);
	if ((is_etc1s) || (is_uastc_ldr_4x4))
	{
		// The ETC1S and UASTC LDR 4x4 transcoders supply ASTC LDR 4x4 data assuming the decoder will NOT be using the sRGB read decode profile, which is likely the most common case (in geospatial rendering scenarios).
		// Note XUASTC/UASTC LDR 4x4-12x12 supports both linear and sRGB decode profiles throughout the entire pipeline (encoding/transcoding/decoding to raw pixels).
		srgb_transfer_func_astc_unpacking = false;
		
		// Previously we forced srgb_transfer_func_astc_writing = false to match our original tools so astcenc used linear by default when reading transcoded .KTX files.
		// However, the linear vs. sRGB8 ASTC decode difference on ETC1S/UASTC LDR 4x4/BC1-7 is <= 1 LSB (essentially PSNR noise), whereas marking sRGB content as linear breaks gamma in viewers/GPUs.
		// It's better to consistently indicate sRGB vs. linear content in written .KTX headers (matching -export_ktx and DDS -unpack).
		//srgb_transfer_func_astc_writing = false;

		// A status note (hidden by -quiet), not a warning: this is how the tool decodes these formats.
		if ((fileinfo.m_srgb) && (opts.m_comp_params.m_status_output))
			printf("Note: \"%s\": Transcoded ASTC LDR 4x4 outputs from this format are decoded by this tool to 24bpp/32bpp RGBA using the ASTC LDR linear decode profile (regardless of the .basis sRGB flag).\n",
				opts.m_input_filenames[file_index].c_str());
	}
	
	uint32_t total_texels = 0;

	printf("\nImage info:\n");
	for (uint32_t i = 0; i < fileinfo.m_total_images; i++)
	{
		basist::basisu_image_info ii;
		if (!dec.get_image_info(&basis_file_data[0], (uint32_t)basis_file_data.size(), ii, i))
		{
			error_printf("get_image_info() failed!\n");
			return false;
		}

		printf("Image %u: MipLevels: %u OrigDim: %ux%u, BlockDim: %ux%u, FirstSlice: %u, HasAlpha: %u (file's alpha flag)\n", i, ii.m_total_levels, ii.m_orig_width, ii.m_orig_height,
			ii.m_num_blocks_x, ii.m_num_blocks_y, ii.m_first_slice_index, (uint32_t)ii.m_alpha_flag);

		total_texels += ii.m_width * ii.m_height;
	}

	printf("\nSlice info:\n");

	for (uint32_t i = 0; i < fileinfo.m_slice_info.size(); i++)
	{
		const basist::basisu_slice_info& sliceinfo = fileinfo.m_slice_info[i];
		printf("%u: OrigWidthHeight: %ux%u, NumBlocks: %ux%u, BlockSize: %ux%u, TotalBlocks: %u, Compressed size: %u, Image: %u, Level: %u, UnpackedCRC16: 0x%X, alpha: %u, iframe: %i\n",
			i,
			sliceinfo.m_orig_width, sliceinfo.m_orig_height,
			sliceinfo.m_num_blocks_x, sliceinfo.m_num_blocks_y,
			sliceinfo.m_block_width, sliceinfo.m_block_height,
			sliceinfo.m_total_blocks,
			sliceinfo.m_compressed_size,
			sliceinfo.m_image_index, sliceinfo.m_level_index,
			sliceinfo.m_unpacked_slice_crc16,
			(uint32_t)sliceinfo.m_alpha_flag,
			(uint32_t)sliceinfo.m_iframe_flag);
	}
	printf("\n");

	size_t comp_size = 0;
	void* pComp_data = tdefl_compress_mem_to_heap(&basis_file_data[0], basis_file_data.size(), &comp_size, TDEFL_MAX_PROBES_MASK);// TDEFL_DEFAULT_MAX_PROBES);
	mz_free(pComp_data);

	const float basis_bits_per_texel = basis_file_data.size() * 8.0f / total_texels;
	const float comp_bits_per_texel = comp_size * 8.0f / total_texels;

	printf("Original size: %u, bits per texel: %3.3f\nCompressed size (Deflate): %u, bits per texel: %3.3f\n", (uint32_t)basis_file_data.size(), basis_bits_per_texel, (uint32_t)comp_size, comp_bits_per_texel);

	// An ETC1S .basis that uses global codebooks (shared codebooks kept outside the file) can't be transcoded without them, and the basisu tool doesn't
	// support supplying them (the library still does: basisu_transcoder::set_global_codebooks()). -info prints what it can above, then fails too.
	// An ETC1S file without codebooks that doesn't set the header's global codebook flag is just corrupt.
	if (fileinfo.m_etc1s)
	{
		const bool global_codebook_flag = (((uint32_t)reinterpret_cast<const basist::basis_file_header*>(basis_file_data.data())->m_flags) & basist::cBASISHeaderFlagUsesGlobalCodebook) != 0;
		if (global_codebook_flag)
		{
			error_printf("ETC1S .basis file uses global codebooks, which the basisu tool doesn't support\n");
			return false;
		}
		if ((fileinfo.m_selector_codebook_size == 0) && (fileinfo.m_endpoint_codebook_size == 0))
		{
			error_printf("Corrupt ETC1S .basis file (no codebooks)\n");
			return false;
		}
	}

	if (opts.m_mode == cInfo)
	{
		return true;
	}

	interval_timer tm;
	tm.start();

	if (!dec.start_transcoding(&basis_file_data[0], (uint32_t)basis_file_data.size()))
	{
		error_printf("start_transcoding() failed!\n");
		return false;
	}

	const double start_transcoding_time_ms = tm.get_elapsed_ms();

	printf("start_transcoding time: %3.3f ms\n", start_transcoding_time_ms);

	basisu::vector< gpu_image_vec > gpu_images[UNPACK_TOTAL_SLOTS]; // [slot] (see unpack_slot_enabled())
	
	double total_format_transcoding_time_ms[UNPACK_TOTAL_SLOTS];
	clear_obj(total_format_transcoding_time_ms);

	int first_format = 0;
	int last_format = (int)basist::transcoder_texture_format::cTFTotalTextureFormats;

	if (opts.m_unpack_format_only > -1)
	{
		first_format = opts.m_unpack_format_only;
		last_format = first_format + 1;
	}

	if (!unpack_check_format_only(opts, fileinfo.m_tex_format, is_hdr, ".basis"))
		return false;

	if ((pCSV_file) && (file_index == 0))
	{
		std::string desc;
		desc = "filename,basis_bitrate,comp_bitrate,images,levels,slices,start_transcoding_time,";
		for (int format_iter = first_format; format_iter < last_format; format_iter++)
		{
			const basist::transcoder_texture_format transcoder_tex_fmt = static_cast<basist::transcoder_texture_format>(format_iter);

			if (!basis_is_format_supported(transcoder_tex_fmt, fileinfo.m_tex_format))
				continue;
			if (transcoder_tex_fmt == basist::transcoder_texture_format::cTFBC7_ALT)
				continue;

			desc += std::string(basis_get_format_name(transcoder_tex_fmt));
			if (format_iter != last_format - 1)
				desc += ",";
		}
		fprintf(pCSV_file, "%s\n", desc.c_str());
	}

	// Opt in to multithreaded transcoding only if the transcoder has an active job pool (set by unpack_and_validate_mode() when using > 1 thread).
	uint32_t transcode_flags = get_transcode_flags_from_options(opts);
	if (basist::basisu_transcoder_get_job_pool())
		transcode_flags |= basist::cDecodeFlagsAllowJobPool;

	// The output slots (see unpack_slot_enabled()): each slot's transcodes use its own decode flags (cur_transcode_flags, set per slot below).
	const int last_slot = unpack_last_slot(opts, last_format);
	const bool will_deblock_astc_4x4 = dec.will_deblock(&basis_file_data[0], (uint32_t)basis_file_data.size(), basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, transcode_flags);
	uint32_t cur_transcode_flags = transcode_flags;
	const transcode_channels chans = get_transcode_channels_from_options(opts);

	for (int format_iter = first_format; format_iter < last_slot; format_iter++)
	{
		uint32_t slot_flags = 0;
		if (!unpack_slot_enabled(format_iter, last_format, fileinfo.m_tex_format, transcode_flags, will_deblock_astc_4x4, slot_flags))
			continue;

		gpu_images[format_iter].resize(fileinfo.m_total_images);

		for (uint32_t image_index = 0; image_index < fileinfo.m_total_images; image_index++)
			gpu_images[format_iter][image_index].resize(fileinfo.m_image_mipmap_levels[image_index]);
	}

	// -verify_threaded_transcoding: every opt-in multithreaded transcode below is repeated single threaded (same arguments, without
	// cDecodeFlagsAllowJobPool) into a separate buffer, and the two outputs must be identical. Always run when enabled, even without a job pool.
	// tm (captured) is the per-level timer: it's stopped before the verification transcode, so the reported transcode times don't include it.
	// (A copy of the KTX2 transcode_and_verify in unpack_and_validate_ktx2_file(): keep the two in sync.)
	const bool verify_mt = opts.m_verify_threaded_transcoding;
	uint32_t total_verify_compares = 0;
	uint32_t total_verify_multithreaded = 0; // compares whose opt-in transcode actually queued tasks into the job pool
	uint8_vec verify_buf;

	if ((verify_mt) && (!basist::basisu_transcoder_get_job_pool()))
		warning_printf("-verify_threaded_transcoding: no transcoder job pool is active (single thread), so both transcodes are single threaded and the verification is meaningless\n");

	auto transcode_and_verify = [&](uint32_t image_index, uint32_t level_index, void* pOutput, size_t output_size_in_bytes, uint32_t output_size_in_blocks_or_pixels,
		basist::transcoder_texture_format fmt, uint32_t output_row_pitch_in_blocks_or_pixels, uint32_t output_rows_in_pixels) -> bool
	{
		const uint64_t tasks_queued_before = g_total_transcode_tasks_queued;

		const bool mt_status = dec.transcode_image_level(&basis_file_data[0], (uint32_t)basis_file_data.size(), image_index, level_index, pOutput, output_size_in_blocks_or_pixels,
			fmt, cur_transcode_flags, output_row_pitch_in_blocks_or_pixels, nullptr, output_rows_in_pixels, chans.m_c0, chans.m_c1);

		const bool used_job_pool = (g_total_transcode_tasks_queued != tasks_queued_before);

		if (!verify_mt)
			return mt_status;

		tm.stop();

		verify_buf.resize(output_size_in_bytes);

		// Different seed than the caller's fill, so any bytes left unwritten by either transcode will differ.
		fill_buffer_with_random_bytes(verify_buf.data(), output_size_in_bytes, 2);

		const bool st_status = dec.transcode_image_level(&basis_file_data[0], (uint32_t)basis_file_data.size(), image_index, level_index, verify_buf.data(), output_size_in_blocks_or_pixels,
			fmt, cur_transcode_flags & ~basist::cDecodeFlagsAllowJobPool, output_row_pitch_in_blocks_or_pixels, nullptr, output_rows_in_pixels,
			chans.m_c0, chans.m_c1);

		total_verify_compares++;
		if (used_job_pool)
			total_verify_multithreaded++;

		if ((mt_status != st_status) || ((mt_status) && (memcmp(pOutput, verify_buf.data(), output_size_in_bytes) != 0)))
		{
			error_printf("-verify_threaded_transcoding: multithreaded and single threaded transcodes differ! File \"%s\" image %u level %u format %s (multithreaded %s, single threaded %s)\n",
				base_filename.c_str(), image_index, level_index, basist::basis_get_format_name(fmt),
				mt_status ? "succeeded" : "failed", st_status ? "succeeded" : "failed");
			return false;
		}

		return mt_status;
	};

	// Now transcode the file to all supported texture formats and save mipmapped KTX files
	uint32_t total_slot_images_transcoded = 0;
	for (int format_iter = first_format; format_iter < last_slot; format_iter++)
	{
		uint32_t slot_flags = 0;
		if (!unpack_slot_enabled(format_iter, last_format, fileinfo.m_tex_format, transcode_flags, will_deblock_astc_4x4, slot_flags))
			continue;

		const basist::transcoder_texture_format transcoder_tex_fmt = unpack_slot_format(format_iter);
		const std::string fmt_name_str(unpack_slot_name(format_iter));
		const char* pFmt_name = fmt_name_str.c_str();
		cur_transcode_flags = slot_flags;

		// An explicit -transcode_channels value this file can't provide for this format: fail the file (as any failed transcode does) with the reason.
		std::string chan_msg;
		if (transcode_channels_unavailable(chans, transcoder_tex_fmt, fileinfo.m_tex_format == basist::basis_tex_format::cETC1S, fileinfo.m_has_alpha_slices, chan_msg))
		{
			error_printf("Can't transcode to %s: %s\n", pFmt_name, chan_msg.c_str());
			return false;
		}

		for (uint32_t image_index = 0; image_index < fileinfo.m_total_images; image_index++)
		{
			for (uint32_t level_index = 0; level_index < fileinfo.m_image_mipmap_levels[image_index]; level_index++)
			{
				basist::basisu_image_level_info level_info;

				if (!dec.get_image_level_info(&basis_file_data[0], (uint32_t)basis_file_data.size(), level_info, image_index, level_index))
				{
					error_printf("Failed retrieving image level information (%u %u)!\n", image_index, level_index);
					return false;
				}

				if ((transcoder_tex_fmt == basist::transcoder_texture_format::cTFPVRTC1_4_RGB) || (transcoder_tex_fmt == basist::transcoder_texture_format::cTFPVRTC1_4_RGBA))
				{
					if (!is_pow2(level_info.m_orig_width) || !is_pow2(level_info.m_orig_height))
					{
						total_pvrtc_nonpow2_warnings++;

						warning_printf("Will not transcode image %u level %u res %ux%u to PVRTC1 (one or more dimension is not a power of 2)\n", image_index, level_index, level_info.m_width, level_info.m_height);

						// Can't transcode this image level to PVRTC because it's not a pow2 (we're going to support transcoding non-pow2 to the next "larger" pow2 soon)
						continue;
					}
				}

				basisu::texture_format tex_fmt = basis_get_basisu_texture_format(transcoder_tex_fmt);

				fmt_printf("Transcoding format: {}\n", (uint32_t)tex_fmt);

				gpu_image& gi = gpu_images[format_iter][image_index][level_index];
				gi.init(tex_fmt, level_info.m_orig_width, level_info.m_orig_height);

				// Fill the buffer with psuedo-random bytes, to help more visibly detect cases where the transcoder fails to write to part of the output.
				fill_buffer_with_random_bytes(gi.get_ptr(), gi.get_size_in_bytes());
								
				tm.start();

				if (!transcode_and_verify(image_index, level_index, gi.get_ptr(), gi.get_size_in_bytes(), gi.get_total_blocks(), transcoder_tex_fmt, 0, 0))
				{
					error_printf("Failed transcoding image %u level %u (%ux%u) to %s: the block data may be invalid or unsupported\n", image_index, level_index, level_info.m_orig_width,
						level_info.m_orig_height, pFmt_name);
					return false;
				}

				double total_transcode_time = tm.get_elapsed_ms();

				total_format_transcoding_time_ms[format_iter] += total_transcode_time;

				printf("Transcode of image %u level %u res %ux%u format %s succeeded in %3.3f ms\n", image_index, level_index, level_info.m_orig_width, level_info.m_orig_height, pFmt_name, total_transcode_time);

				total_slot_images_transcoded++;

			} // format_iter

		} // level_index

	} // image_info

	// -format_only of a block format that no image could be transcoded to (PVRTC1 without power of 2 dimensions): an error, not a "Success" that wrote nothing.
	if ((opts.m_unpack_format_only > -1) && (!total_slot_images_transcoded) &&
		(!basist::basis_transcoder_format_is_uncompressed(static_cast<basist::transcoder_texture_format>(opts.m_unpack_format_only))))
	{
		error_printf("%s (%s): no image of this file could be transcoded to it (PVRTC1 needs power of 2 dimensions)\n", unpack_format_only_option(opts).c_str(),
			basist::basis_get_format_name(static_cast<basist::transcoder_texture_format>(opts.m_unpack_format_only)));
		return false;
	}

	// The remaining transcodes use the tool's decode flags.
	cur_transcode_flags = transcode_flags;

	// Upack UASTC LDR 4x4 files seperately, to validate we can transcode slices to UASTC LDR 4x4 and unpack them to pixels.
	// This is a special path because UASTC LDR 4x4 is not yet a valid transcoder_texture_format, but a lower-level block_format.
	// (Not a transcoder_texture_format, so -format_only N, which restricts the outputs to N's, skips it.)
	if ((fileinfo.m_tex_format == basist::basis_tex_format::cUASTC_LDR_4x4) && (opts.m_unpack_format_only == -1))
	{
		for (uint32_t image_index = 0; image_index < fileinfo.m_total_images; image_index++)
		{
			for (uint32_t level_index = 0; level_index < fileinfo.m_image_mipmap_levels[image_index]; level_index++)
			{
				basist::basisu_image_level_info level_info;

				if (!dec.get_image_level_info(&basis_file_data[0], (uint32_t)basis_file_data.size(), level_info, image_index, level_index))
				{
					error_printf("Failed retrieving image level information (%u %u)!\n", image_index, level_index);
					return false;
				}

				gpu_image gi;
				gi.init(basisu::texture_format::cUASTC4x4, level_info.m_orig_width, level_info.m_orig_height);

				// Fill the buffer with psuedo-random bytes, to help more visibly detect cases where the transcoder fails to write to part of the output.
				fill_buffer_with_random_bytes(gi.get_ptr(), gi.get_size_in_bytes());
								
				tm.start();

				if (!dec.transcode_slice(
					&basis_file_data[0], (uint32_t)basis_file_data.size(), 
					level_info.m_first_slice_index, gi.get_ptr(), gi.get_total_blocks(), basist::block_format::cUASTC_4x4, gi.get_bytes_per_block(), transcode_flags, 0, nullptr, nullptr, 0,
					chans.m_c0, chans.m_c1))
				{
					error_printf("Failed transcoding image %u level %u (%ux%u) to UASTC_4x4: the block data may be invalid or unsupported\n", image_index, level_index, level_info.m_orig_width,
						level_info.m_orig_height);
					return false;
				}

				double total_transcode_time = tm.get_elapsed_ms();

				printf("Transcode of image %u level %u res %ux%u format UASTC_4x4 succeeded in %3.3f ms\n", image_index, level_index, level_info.m_orig_width, level_info.m_orig_height, total_transcode_time);

				// -validate: round-trip it to pixels too (writing nothing), like the other block formats.
				if (validate_flag)
				{
					image u;
					if (!gi.unpack(u, srgb_transfer_func_astc_unpacking))
					{
						error_printf("Failed unpacking UASTC_4x4 block data to pixels (image %u, level %u)\n", image_index, level_index);
						return false;
					}
				}

				if ((!validate_flag) && (!opts.m_ktx_only))
				{
					image u;
					// -unpack: a warning (stdout), counted in the final "invalid GPU texture data" error (exit 1), like the other formats' unpacks below;
					// the PNGs are still written.
					if (!gi.unpack(u, srgb_transfer_func_astc_unpacking))
					{
						warning_printf("Failed unpacking UASTC_4x4 GPU texture data (image %u, level %u). Unpacking as much as possible.\n", image_index, level_index);
						total_unpack_warnings++;
					}
					//u.crop(level_info.m_orig_width, level_info.m_orig_height);

					std::string rgb_filename;
					if (fileinfo.m_image_mipmap_levels[image_index] > 1)
						rgb_filename = base_filename + string_format("_unpacked_rgb_UASTC_4x4_%u_%04u.png", level_index, image_index);
					else
						rgb_filename = base_filename + string_format("_unpacked_rgb_UASTC_4x4_%04u.png", image_index);

					if (!save_png(rgb_filename, u, cImageSaveIgnoreAlpha))
					{
						error_printf("Failed writing to PNG file \"%s\"\n", rgb_filename.c_str());
						return false;
					}
					printf("Wrote .PNG file \"%s\"\n", rgb_filename.c_str());

					std::string alpha_filename;
					if (fileinfo.m_image_mipmap_levels[image_index] > 1)
						alpha_filename = base_filename + string_format("_unpacked_a_UASTC_4x4_%u_%04u.png", level_index, image_index);
					else
						alpha_filename = base_filename + string_format("_unpacked_a_UASTC_4x4_%04u.png", image_index);
					if (!save_png(alpha_filename, u, cImageSaveGrayscale, 3))
					{
						error_printf("Failed writing to PNG file \"%s\"\n", rgb_filename.c_str());
						return false;
					}
					printf("Wrote .PNG file \"%s\"\n", alpha_filename.c_str());

				}
			}
		}
	}

	if (!validate_flag)
	{
		// Now write KTX files and unpack them to individual PNG's/EXR's

		for (int format_iter = first_format; format_iter < last_slot; format_iter++)
		{
			uint32_t slot_flags = 0;
			if (!unpack_slot_enabled(format_iter, last_format, fileinfo.m_tex_format, transcode_flags, will_deblock_astc_4x4, slot_flags))
				continue;

			const basist::transcoder_texture_format transcoder_tex_fmt = unpack_slot_format(format_iter);
			const std::string fmt_name_str(unpack_slot_name(format_iter));
			const char* pFmt_name = fmt_name_str.c_str();

			const bool is_fmt_astc = basis_is_transcoder_texture_format_astc(transcoder_tex_fmt);

			if ((!opts.m_no_ktx) && (fileinfo.m_tex_type == basist::cBASISTexTypeCubemapArray))
			{
				// The transcoder rejects cubemap .basis files whose image count isn't a multiple of 6, recheck it here so the loop can't read past gpu_images.
				if (fileinfo.m_total_images % 6)
				{
					error_printf(".basis file is corrupted: cubemap image count %u is not a multiple of 6\n", fileinfo.m_total_images);
					return false;
				}

				// No KTX tool that we know of supports cubemap arrays, so write individual cubemap files.
				for (uint32_t image_index = 0; image_index < fileinfo.m_total_images; image_index += 6)
				{
					basisu::vector<gpu_image_vec> cubemap;
					for (uint32_t i = 0; i < 6; i++)
						cubemap.push_back(gpu_images[format_iter][image_index + i]);

					if (!are_gpu_images_complete(cubemap))
					{
						printf("Not writing %s cubemap files for cubemap %u: not all faces/levels were transcoded to this format\n", pFmt_name, image_index / 6);
						continue;
					}

					if (!are_cubemap_faces_consistent(cubemap))
					{
						error_printf(".basis file is corrupted: cubemap faces have different dimensions or mipmap counts, or a malformed mipmap chain (cubemap %u)\n", image_index / 6);
						return false;
					}

					// KTX1
					{
						std::string ktx_filename(base_filename + string_format("_transcoded_cubemap_%s_%u.ktx", pFmt_name, image_index / 6));
						if (!write_compressed_texture_file(ktx_filename.c_str(), cubemap, true, is_fmt_astc ? srgb_transfer_func_astc_writing : fileinfo.m_srgb))
						{
							error_printf("Failed writing KTX file \"%s\"!\n", ktx_filename.c_str());
							return false;
						}
						printf("Wrote .KTX file \"%s\"\n", ktx_filename.c_str());
					}

					// DDS
					if (does_dds_support_format(cubemap[0][0].get_format()))
					{
						std::string dds_filename(base_filename + string_format("_transcoded_cubemap_%s_%u.dds", pFmt_name, image_index / 6));
						if (!write_compressed_texture_file(dds_filename.c_str(), cubemap, true, fileinfo.m_srgb))
						{
							error_printf("Failed writing DDS file \"%s\"!\n", dds_filename.c_str());
							return false;
						}
						printf("Wrote .DDS file \"%s\"\n", dds_filename.c_str());
					}
				}
			}

			for (uint32_t image_index = 0; image_index < fileinfo.m_total_images; image_index++)
			{
				gpu_image_vec& gi = gpu_images[format_iter][image_index];

				if (!gi.size())
					continue;

				uint32_t level;
				for (level = 0; level < gi.size(); level++)
					if (!gi[level].get_total_blocks())
						break;

				if (level < gi.size())
					continue;

				if (!is_gpu_mip_chain_valid(gi))
				{
					error_printf("Image %u has a malformed mipmap chain, file is corrupted\n", image_index);
					return false;
				}

				if ((!opts.m_no_ktx) && (fileinfo.m_tex_type != basist::cBASISTexTypeCubemapArray))
				{
					// KTX1
					{
						std::string ktx_filename(base_filename + string_format("_transcoded_%s_%04u.ktx", pFmt_name, image_index));
						if (!write_compressed_texture_file(ktx_filename.c_str(), gi, is_fmt_astc ? srgb_transfer_func_astc_writing : fileinfo.m_srgb))
						{
							error_printf("Failed writing KTX file \"%s\"!\n", ktx_filename.c_str());
							return false;
						}
						printf("Wrote .KTX file \"%s\"\n", ktx_filename.c_str());
					}

					// DDS
					if (does_dds_support_format(gi[0].get_format()))
					{
						std::string dds_filename(base_filename + string_format("_transcoded_%s_%04u.dds", pFmt_name, image_index));
						if (!write_compressed_texture_file(dds_filename.c_str(), gi, fileinfo.m_srgb))
						{
							error_printf("Failed writing DDS file \"%s\"!\n", dds_filename.c_str());
							return false;
						}
						printf("Wrote .DDS file \"%s\"\n", dds_filename.c_str());
					}
				}

				for (uint32_t level_index = 0; level_index < gi.size(); level_index++)
				{
					basist::basisu_image_level_info level_info;

					if (!dec.get_image_level_info(&basis_file_data[0], (uint32_t)basis_file_data.size(), level_info, image_index, level_index))
					{
						error_printf("Failed retrieving image level information (%u %u)!\n", image_index, level_index);
						return false;
					}

					if (basist::basis_transcoder_format_is_hdr(transcoder_tex_fmt))
					{
						imagef u;

						if (!gi[level_index].unpack_hdr(u))
						{
							warning_printf("Failed unpacking GPU texture data (%u %u %u). Unpacking as much as possible.\n", format_iter, image_index, level_index);
							total_unpack_warnings++;
						}

						if (!opts.m_ktx_only)
						{
							std::string rgb_filename;
							if (gi.size() > 1)
								rgb_filename = base_filename + string_format("_hdr_unpacked_rgb_%s_%u_%04u.exr", pFmt_name, level_index, image_index);
							else
								rgb_filename = base_filename + string_format("_hdr_unpacked_rgb_%s_%04u.exr", pFmt_name, image_index);

							if (!write_exr(rgb_filename.c_str(), u, 3, 0))
							{
								error_printf("Failed writing to EXR file \"%s\"\n", rgb_filename.c_str());
								return false;
							}
							printf("Wrote .EXR file \"%s\"\n", rgb_filename.c_str());
						}
					}
					else
					{
						image u;
						if (!gi[level_index].unpack(u, srgb_transfer_func_astc_unpacking))
						{
							warning_printf("Failed unpacking GPU texture data (%u %u %u). Unpacking as much as possible.\n", format_iter, image_index, level_index);
							total_unpack_warnings++;
						}
						//u.crop(level_info.m_orig_width, level_info.m_orig_height);

						bool write_png = true;

						if ((!opts.m_ktx_only) && (write_png))
						{
							std::string rgb_filename;
							if (gi.size() > 1)
								rgb_filename = base_filename + string_format("_unpacked_rgb_%s_%u_%04u.png", pFmt_name, level_index, image_index);
							else
								rgb_filename = base_filename + string_format("_unpacked_rgb_%s_%04u.png", pFmt_name, image_index);
							if (!save_png(rgb_filename, u, cImageSaveIgnoreAlpha))
							{
								error_printf("Failed writing to PNG file \"%s\"\n", rgb_filename.c_str());
								return false;
							}
							printf("Wrote .PNG file \"%s\"\n", rgb_filename.c_str());
						}

						if ((transcoder_tex_fmt == basist::transcoder_texture_format::cTFFXT1_RGB) && (opts.m_write_out))
						{
							std::string out_filename;
							if (gi.size() > 1)
								out_filename = base_filename + string_format("_unpacked_rgb_%s_%u_%04u.out", pFmt_name, level_index, image_index);
							else
								out_filename = base_filename + string_format("_unpacked_rgb_%s_%04u.out", pFmt_name, image_index);
							if (!write_3dfx_out_file(out_filename.c_str(), gi[level_index]))
							{
								error_printf("Failed writing to OUT file \"%s\"\n", out_filename.c_str());
								return false;
							}
							printf("Wrote .OUT file \"%s\"\n", out_filename.c_str());
						}

						if (basis_transcoder_format_has_alpha(transcoder_tex_fmt) && (!opts.m_ktx_only) && (write_png))
						{
							std::string a_filename;
							if (gi.size() > 1)
								a_filename = base_filename + string_format("_unpacked_a_%s_%u_%04u.png", pFmt_name, level_index, image_index);
							else
								a_filename = base_filename + string_format("_unpacked_a_%s_%04u.png", pFmt_name, image_index);
							if (!save_png(a_filename, u, cImageSaveGrayscale, 3))
							{
								error_printf("Failed writing to PNG file \"%s\"\n", a_filename.c_str());
								return false;
							}
							printf("Wrote .PNG file \"%s\"\n", a_filename.c_str());

							std::string rgba_filename;
							if (gi.size() > 1)
								rgba_filename = base_filename + string_format("_unpacked_rgba_%s_%u_%04u.png", pFmt_name, level_index, image_index);
							else
								rgba_filename = base_filename + string_format("_unpacked_rgba_%s_%04u.png", pFmt_name, image_index);
							if (!save_png(rgba_filename, u))
							{
								error_printf("Failed writing to PNG file \"%s\"\n", rgba_filename.c_str());
								return false;
							}
							printf("Wrote .PNG file \"%s\"\n", rgba_filename.c_str());
						}
					
					} // is_hdr

				} // level_index

			} // image_index

		} // format_iter

	} // if (!validate_flag)
	else
	{
		// -validate: round-trip each transcoded block image back to pixels, like DDS -validate (writing nothing), and fail on the first one that
		// doesn't unpack. (-unpack unpacks them in the write loop above, where a failure is a per-image warning that fails the run at the end.)
		for (int format_iter = first_format; format_iter < last_slot; format_iter++)
		{
			uint32_t slot_flags = 0;
			if (!unpack_slot_enabled(format_iter, last_format, fileinfo.m_tex_format, transcode_flags, will_deblock_astc_4x4, slot_flags))
				continue;

			const basist::transcoder_texture_format transcoder_tex_fmt = unpack_slot_format(format_iter);
			const std::string fmt_name_str(unpack_slot_name(format_iter));

			for (uint32_t image_index = 0; image_index < fileinfo.m_total_images; image_index++)
			{
				const gpu_image_vec& gi = gpu_images[format_iter][image_index];

				for (uint32_t level_index = 0; level_index < gi.size(); level_index++)
				{
					// Not transcoded (PVRTC1 without power of 2 dimensions, warned above).
					if (!gi[level_index].get_total_blocks())
						continue;

					bool unpack_ok;
					if (basist::basis_transcoder_format_is_hdr(transcoder_tex_fmt))
					{
						imagef u;
						unpack_ok = gi[level_index].unpack_hdr(u);
					}
					else
					{
						image u;
						unpack_ok = gi[level_index].unpack(u, srgb_transfer_func_astc_unpacking);
					}

					if (!unpack_ok)
					{
						error_printf("Failed unpacking %s block data to pixels (image %u, level %u)\n", fmt_name_str.c_str(), image_index, level_index);
						return false;
					}
				}
			}
		}
	}

	// For the -csv_file row (computed here, not in a format's loop, so it's right whatever -format_only selects).
	uint32_t max_mipmap_levels = 0;
	for (uint32_t image_index = 0; image_index < fileinfo.m_total_images; image_index++)
		max_mipmap_levels = basisu::maximum(max_mipmap_levels, fileinfo.m_image_mipmap_levels[image_index]);

	//if (!opts.m_etc1_only)
	// The uncompressed formats: transcoded under -unpack and -validate (-validate only skips the file writes, see the (!validate_flag) checks below).
	if (is_hdr)
	{
		// Now unpack to RGBA_HALF using the transcoder itself to do the unpacking to raster images
		if (unpack_uncompressed_wanted(opts, basist::transcoder_texture_format::cTFRGBA_HALF, fileinfo.m_tex_format))
		{
			for (uint32_t image_index = 0; image_index < fileinfo.m_total_images; image_index++)
			{
				for (uint32_t level_index = 0; level_index < fileinfo.m_image_mipmap_levels[image_index]; level_index++)
				{
					const basist::transcoder_texture_format transcoder_tex_fmt = basist::transcoder_texture_format::cTFRGBA_HALF;

					basist::basisu_image_level_info level_info;

					if (!dec.get_image_level_info(&basis_file_data[0], (uint32_t)basis_file_data.size(), level_info, image_index, level_index))
					{
						error_printf("Failed retrieving image level information (%u %u)!\n", image_index, level_index);
						return false;
					}

					const uint32_t total_pixels = level_info.m_orig_width * level_info.m_orig_height;
					basisu::vector<basist::half_float> half_img(total_pixels * 4);

					fill_buffer_with_random_bytes(&half_img[0], half_img.size_in_bytes());

					tm.start();

					if (!transcode_and_verify(image_index, level_index,
						half_img.get_ptr(), half_img.size_in_bytes(), total_pixels, transcoder_tex_fmt, level_info.m_orig_width, level_info.m_orig_height))
					{
						error_printf("Failed transcoding image %u level %u (%ux%u) to %s: the block data may be invalid or unsupported\n", image_index, level_index, level_info.m_orig_width,
							level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt));
						return false;
					}

					double total_transcode_time = tm.get_elapsed_ms();

					total_format_transcoding_time_ms[(int)transcoder_tex_fmt] += total_transcode_time;

					printf("Transcode of image %u level %u res %ux%u format %s succeeded in %3.3f ms\n", image_index, level_index, level_info.m_orig_width, level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt), total_transcode_time);

					if ((!validate_flag) && (!opts.m_ktx_only))
					{
						// TODO: HDR alpha support
						imagef float_img(level_info.m_orig_width, level_info.m_orig_height);

						for (uint32_t y = 0; y < level_info.m_orig_height; y++)
							for (uint32_t x = 0; x < level_info.m_orig_width; x++)
								for (uint32_t c = 0; c < 4; c++)
									float_img(x, y)[c] = basist::half_to_float(half_img[(x + y * level_info.m_orig_width) * 4 + c]);

						std::string rgb_filename(base_filename + string_format("_hdr_unpacked_rgba_%s_%u_%04u.exr", basist::basis_get_format_name(transcoder_tex_fmt), level_index, image_index));
						if (!write_exr(rgb_filename.c_str(), float_img, 3, 0))
						{
							error_printf("Failed writing to EXR file \"%s\"\n", rgb_filename.c_str());
							return false;
						}
						printf("Wrote .EXR file \"%s\"\n", rgb_filename.c_str());
					}

				} // level_index
			} // image_index
		}

		// Now unpack to RGB_HALF using the transcoder itself to do the unpacking to raster images
		if (unpack_uncompressed_wanted(opts, basist::transcoder_texture_format::cTFRGB_HALF, fileinfo.m_tex_format))
		{
			for (uint32_t image_index = 0; image_index < fileinfo.m_total_images; image_index++)
			{
				for (uint32_t level_index = 0; level_index < fileinfo.m_image_mipmap_levels[image_index]; level_index++)
				{
					const basist::transcoder_texture_format transcoder_tex_fmt = basist::transcoder_texture_format::cTFRGB_HALF;

					basist::basisu_image_level_info level_info;

					if (!dec.get_image_level_info(&basis_file_data[0], (uint32_t)basis_file_data.size(), level_info, image_index, level_index))
					{
						error_printf("Failed retrieving image level information (%u %u)!\n", image_index, level_index);
						return false;
					}

					const uint32_t total_pixels = level_info.m_orig_width * level_info.m_orig_height;
					basisu::vector<basist::half_float> half_img(total_pixels * 3);

					fill_buffer_with_random_bytes(&half_img[0], half_img.size_in_bytes());

					tm.start();

					if (!transcode_and_verify(image_index, level_index,
						half_img.get_ptr(), half_img.size_in_bytes(), total_pixels, transcoder_tex_fmt, level_info.m_orig_width, level_info.m_orig_height))
					{
						error_printf("Failed transcoding image %u level %u (%ux%u) to %s: the block data may be invalid or unsupported\n", image_index, level_index, level_info.m_orig_width,
							level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt));
						return false;
					}

					double total_transcode_time = tm.get_elapsed_ms();

					total_format_transcoding_time_ms[(int)transcoder_tex_fmt] += total_transcode_time;

					printf("Transcode of image %u level %u res %ux%u format %s succeeded in %3.3f ms\n", image_index, level_index, level_info.m_orig_width, level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt), total_transcode_time);

					if ((!validate_flag) && (!opts.m_ktx_only))
					{
						// TODO: HDR alpha support
						imagef float_img(level_info.m_orig_width, level_info.m_orig_height);

						for (uint32_t y = 0; y < level_info.m_orig_height; y++)
							for (uint32_t x = 0; x < level_info.m_orig_width; x++)
								for (uint32_t c = 0; c < 3; c++)
									float_img(x, y)[c] = basist::half_to_float(half_img[(x + y * level_info.m_orig_width) * 3 + c]);

						std::string rgb_filename(base_filename + string_format("_hdr_unpacked_rgb_%s_%u_%04u.exr", basist::basis_get_format_name(transcoder_tex_fmt), level_index, image_index));
						if (!write_exr(rgb_filename.c_str(), float_img, 3, 0))
						{
							error_printf("Failed writing to EXR file \"%s\"\n", rgb_filename.c_str());
							return false;
						}
						printf("Wrote .EXR file \"%s\"\n", rgb_filename.c_str());
					}

				} // level_index
			} // image_index
		}

		// Now unpack to RGB_9E5 using the transcoder itself to do the unpacking to raster images
		if (unpack_uncompressed_wanted(opts, basist::transcoder_texture_format::cTFRGB_9E5, fileinfo.m_tex_format))
		{
			for (uint32_t image_index = 0; image_index < fileinfo.m_total_images; image_index++)
			{
				for (uint32_t level_index = 0; level_index < fileinfo.m_image_mipmap_levels[image_index]; level_index++)
				{
					const basist::transcoder_texture_format transcoder_tex_fmt = basist::transcoder_texture_format::cTFRGB_9E5;

					basist::basisu_image_level_info level_info;

					if (!dec.get_image_level_info(&basis_file_data[0], (uint32_t)basis_file_data.size(), level_info, image_index, level_index))
					{
						error_printf("Failed retrieving image level information (%u %u)!\n", image_index, level_index);
						return false;
					}

					const uint32_t total_pixels = level_info.m_orig_width * level_info.m_orig_height;
					basisu::vector<uint32_t> rgb9e5_img(total_pixels);

					fill_buffer_with_random_bytes(&rgb9e5_img[0], rgb9e5_img.size_in_bytes());

					tm.start();

					if (!transcode_and_verify(image_index, level_index,
						rgb9e5_img.get_ptr(), rgb9e5_img.size_in_bytes(), total_pixels, transcoder_tex_fmt, level_info.m_orig_width, level_info.m_orig_height))
					{
						error_printf("Failed transcoding image %u level %u (%ux%u) to %s: the block data may be invalid or unsupported\n", image_index, level_index, level_info.m_orig_width,
							level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt));
						return false;
					}

					double total_transcode_time = tm.get_elapsed_ms();

					total_format_transcoding_time_ms[(int)transcoder_tex_fmt] += total_transcode_time;

					printf("Transcode of image %u level %u res %ux%u format %s succeeded in %3.3f ms\n", image_index, level_index, level_info.m_orig_width, level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt), total_transcode_time);

					if ((!validate_flag) && (!opts.m_ktx_only))
					{
						// TODO: Write KTX or DDS
						imagef float_img(level_info.m_orig_width, level_info.m_orig_height);

						for (uint32_t y = 0; y < level_info.m_orig_height; y++)
							for (uint32_t x = 0; x < level_info.m_orig_width; x++)
								astc_helpers::unpack_rgb9e5(rgb9e5_img[x + y * level_info.m_orig_width], float_img(x, y)[0], float_img(x, y)[1], float_img(x, y)[2]);

						std::string rgb_filename(base_filename + string_format("_hdr_unpacked_rgb_%s_%u_%04u.exr", basist::basis_get_format_name(transcoder_tex_fmt), level_index, image_index));
						if (!write_exr(rgb_filename.c_str(), float_img, 3, 0))
						{
							error_printf("Failed writing to EXR file \"%s\"\n", rgb_filename.c_str());
							return false;
						}
						printf("Wrote .EXR file \"%s\"\n", rgb_filename.c_str());
					}

				} // level_index
			} // image_index
		}
	}
	else
	{
		// Now unpack to RGBA using the transcoder itself to do the unpacking to raster images
		if (unpack_uncompressed_wanted(opts, basist::transcoder_texture_format::cTFRGBA32, fileinfo.m_tex_format))
		{
			for (uint32_t image_index = 0; image_index < fileinfo.m_total_images; image_index++)
			{
				for (uint32_t level_index = 0; level_index < fileinfo.m_image_mipmap_levels[image_index]; level_index++)
				{
					const basist::transcoder_texture_format transcoder_tex_fmt = basist::transcoder_texture_format::cTFRGBA32;

					basist::basisu_image_level_info level_info;

					if (!dec.get_image_level_info(&basis_file_data[0], (uint32_t)basis_file_data.size(), level_info, image_index, level_index))
					{
						error_printf("Failed retrieving image level information (%u %u)!\n", image_index, level_index);
						return false;
					}

					image img(level_info.m_orig_width, level_info.m_orig_height);

					fill_buffer_with_random_bytes(&img(0, 0), img.get_total_pixels() * sizeof(uint32_t));

					tm.start();

					if (!transcode_and_verify(image_index, level_index, &img(0, 0).r, (size_t)img.get_pitch() * img.get_height() * sizeof(uint32_t), img.get_total_pixels(), transcoder_tex_fmt, img.get_pitch(), img.get_height()))
					{
						error_printf("Failed transcoding image %u level %u (%ux%u) to %s: the block data may be invalid or unsupported\n", image_index, level_index, level_info.m_orig_width,
							level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt));
						return false;
					}

					double total_transcode_time = tm.get_elapsed_ms();

					total_format_transcoding_time_ms[(int)transcoder_tex_fmt] += total_transcode_time;

					printf("Transcode of image %u level %u res %ux%u format %s succeeded in %3.3f ms\n", image_index, level_index, level_info.m_orig_width, level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt), total_transcode_time);

					if ((!validate_flag) && (!opts.m_ktx_only))
					{
						std::string rgba_filename(base_filename + string_format("_unpacked_rgba_%s_%u_%04u.png", basist::basis_get_format_name(transcoder_tex_fmt), level_index, image_index));
						if (!save_png(rgba_filename, img))
						{
							error_printf("Failed writing to PNG file \"%s\"\n", rgba_filename.c_str());
							return false;
						}
						printf("Wrote .PNG file \"%s\"\n", rgba_filename.c_str());

						std::string rgb_filename(base_filename + string_format("_unpacked_rgb_%s_%u_%04u.png", basist::basis_get_format_name(transcoder_tex_fmt), level_index, image_index));
						if (!save_png(rgb_filename, img, cImageSaveIgnoreAlpha))
						{
							error_printf("Failed writing to PNG file \"%s\"\n", rgb_filename.c_str());
							return false;
						}
						printf("Wrote .PNG file \"%s\"\n", rgb_filename.c_str());

						std::string a_filename(base_filename + string_format("_unpacked_a_%s_%u_%04u.png", basist::basis_get_format_name(transcoder_tex_fmt), level_index, image_index));
						if (!save_png(a_filename, img, cImageSaveGrayscale, 3))
						{
							error_printf("Failed writing to PNG file \"%s\"\n", a_filename.c_str());
							return false;
						}
						printf("Wrote .PNG file \"%s\"\n", a_filename.c_str());
					}

				} // level_index
			} // image_index
		}

		// Now unpack to RGB565 using the transcoder itself to do the unpacking to raster images
		if (unpack_uncompressed_wanted(opts, basist::transcoder_texture_format::cTFRGB565, fileinfo.m_tex_format))
		{
			for (uint32_t image_index = 0; image_index < fileinfo.m_total_images; image_index++)
			{
				for (uint32_t level_index = 0; level_index < fileinfo.m_image_mipmap_levels[image_index]; level_index++)
				{
					const basist::transcoder_texture_format transcoder_tex_fmt = basist::transcoder_texture_format::cTFRGB565;

					basist::basisu_image_level_info level_info;

					if (!dec.get_image_level_info(&basis_file_data[0], (uint32_t)basis_file_data.size(), level_info, image_index, level_index))
					{
						error_printf("Failed retrieving image level information (%u %u)!\n", image_index, level_index);
						return false;
					}

					basisu::vector<uint16_t> packed_img(level_info.m_orig_width * level_info.m_orig_height);

					fill_buffer_with_random_bytes(&packed_img[0], packed_img.size() * sizeof(uint16_t));

					tm.start();

					if (!transcode_and_verify(image_index, level_index, &packed_img[0], packed_img.size() * sizeof(uint16_t), (uint32_t)packed_img.size(), transcoder_tex_fmt, level_info.m_orig_width, level_info.m_orig_height))
					{
						error_printf("Failed transcoding image %u level %u (%ux%u) to %s: the block data may be invalid or unsupported\n", image_index, level_index, level_info.m_orig_width,
							level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt));
						return false;
					}

					double total_transcode_time = tm.get_elapsed_ms();

					total_format_transcoding_time_ms[(int)transcoder_tex_fmt] += total_transcode_time;

					image img(level_info.m_orig_width, level_info.m_orig_height);
					for (uint32_t y = 0; y < level_info.m_orig_height; y++)
					{
						for (uint32_t x = 0; x < level_info.m_orig_width; x++)
						{
							const uint16_t p = packed_img[x + y * level_info.m_orig_width];
							uint32_t r = p >> 11, g = (p >> 5) & 63, b = p & 31;
							r = (r << 3) | (r >> 2);
							g = (g << 2) | (g >> 4);
							b = (b << 3) | (b >> 2);
							img(x, y).set(r, g, b, 255);
						}
					}

					printf("Transcode of image %u level %u res %ux%u format %s succeeded in %3.3f ms\n", image_index, level_index, level_info.m_orig_width, level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt), total_transcode_time);

					if ((!validate_flag) && (!opts.m_ktx_only))
					{
						std::string rgb_filename(base_filename + string_format("_unpacked_rgb_%s_%u_%04u.png", basist::basis_get_format_name(transcoder_tex_fmt), level_index, image_index));
						if (!save_png(rgb_filename, img, cImageSaveIgnoreAlpha))
						{
							error_printf("Failed writing to PNG file \"%s\"\n", rgb_filename.c_str());
							return false;
						}
						printf("Wrote .PNG file \"%s\"\n", rgb_filename.c_str());
					}

				} // level_index
			} // image_index
		}

		// Now unpack to BGR565 (like RGB565 with R and B swapped: R at bit 0), wherever the transcoder supports it
		if (unpack_uncompressed_wanted(opts, basist::transcoder_texture_format::cTFBGR565, fileinfo.m_tex_format))
		{
			for (uint32_t image_index = 0; image_index < fileinfo.m_total_images; image_index++)
			{
				for (uint32_t level_index = 0; level_index < fileinfo.m_image_mipmap_levels[image_index]; level_index++)
				{
					const basist::transcoder_texture_format transcoder_tex_fmt = basist::transcoder_texture_format::cTFBGR565;

					basist::basisu_image_level_info level_info;

					if (!dec.get_image_level_info(&basis_file_data[0], (uint32_t)basis_file_data.size(), level_info, image_index, level_index))
					{
						error_printf("Failed retrieving image level information (%u %u)!\n", image_index, level_index);
						return false;
					}

					basisu::vector<uint16_t> packed_img(level_info.m_orig_width * level_info.m_orig_height);

					fill_buffer_with_random_bytes(&packed_img[0], packed_img.size() * sizeof(uint16_t));

					tm.start();

					if (!transcode_and_verify(image_index, level_index, &packed_img[0], packed_img.size() * sizeof(uint16_t), (uint32_t)packed_img.size(), transcoder_tex_fmt, level_info.m_orig_width, level_info.m_orig_height))
					{
						error_printf("Failed transcoding image %u level %u (%ux%u) to %s: the block data may be invalid or unsupported\n", image_index, level_index, level_info.m_orig_width,
							level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt));
						return false;
					}

					double total_transcode_time = tm.get_elapsed_ms();

					total_format_transcoding_time_ms[(int)transcoder_tex_fmt] += total_transcode_time;

					image img(level_info.m_orig_width, level_info.m_orig_height);
					for (uint32_t y = 0; y < level_info.m_orig_height; y++)
					{
						for (uint32_t x = 0; x < level_info.m_orig_width; x++)
						{
							const uint16_t p = packed_img[x + y * level_info.m_orig_width];
							uint32_t b = p >> 11, g = (p >> 5) & 63, r = p & 31;
							r = (r << 3) | (r >> 2);
							g = (g << 2) | (g >> 4);
							b = (b << 3) | (b >> 2);
							img(x, y).set(r, g, b, 255);
						}
					}

					printf("Transcode of image %u level %u res %ux%u format %s succeeded in %3.3f ms\n", image_index, level_index, level_info.m_orig_width, level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt), total_transcode_time);

					if ((!validate_flag) && (!opts.m_ktx_only))
					{
						std::string rgb_filename(base_filename + string_format("_unpacked_rgb_%s_%u_%04u.png", basist::basis_get_format_name(transcoder_tex_fmt), level_index, image_index));
						if (!save_png(rgb_filename, img, cImageSaveIgnoreAlpha))
						{
							error_printf("Failed writing to PNG file \"%s\"\n", rgb_filename.c_str());
							return false;
						}
						printf("Wrote .PNG file \"%s\"\n", rgb_filename.c_str());
					}

				} // level_index
			} // image_index
		}

		// Now unpack to RGBA4444 using the transcoder itself to do the unpacking to raster images
		if (unpack_uncompressed_wanted(opts, basist::transcoder_texture_format::cTFRGBA4444, fileinfo.m_tex_format))
		{
			for (uint32_t image_index = 0; image_index < fileinfo.m_total_images; image_index++)
			{
				for (uint32_t level_index = 0; level_index < fileinfo.m_image_mipmap_levels[image_index]; level_index++)
				{
					const basist::transcoder_texture_format transcoder_tex_fmt = basist::transcoder_texture_format::cTFRGBA4444;

					basist::basisu_image_level_info level_info;

					if (!dec.get_image_level_info(&basis_file_data[0], (uint32_t)basis_file_data.size(), level_info, image_index, level_index))
					{
						error_printf("Failed retrieving image level information (%u %u)!\n", image_index, level_index);
						return false;
					}

					basisu::vector<uint16_t> packed_img(level_info.m_orig_width * level_info.m_orig_height);

					fill_buffer_with_random_bytes(&packed_img[0], packed_img.size() * sizeof(uint16_t));

					tm.start();

					if (!transcode_and_verify(image_index, level_index, &packed_img[0], packed_img.size() * sizeof(uint16_t), (uint32_t)packed_img.size(), transcoder_tex_fmt, level_info.m_orig_width, level_info.m_orig_height))
					{
						error_printf("Failed transcoding image %u level %u (%ux%u) to %s: the block data may be invalid or unsupported\n", image_index, level_index, level_info.m_orig_width,
							level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt));
						return false;
					}

					double total_transcode_time = tm.get_elapsed_ms();

					total_format_transcoding_time_ms[(int)transcoder_tex_fmt] += total_transcode_time;

					image img(level_info.m_orig_width, level_info.m_orig_height);
					for (uint32_t y = 0; y < level_info.m_orig_height; y++)
					{
						for (uint32_t x = 0; x < level_info.m_orig_width; x++)
						{
							const uint16_t p = packed_img[x + y * level_info.m_orig_width];
							uint32_t r = p >> 12, g = (p >> 8) & 15, b = (p >> 4) & 15, a = p & 15;
							r = (r << 4) | r;
							g = (g << 4) | g;
							b = (b << 4) | b;
							a = (a << 4) | a;
							img(x, y).set(r, g, b, a);
						}
					}

					printf("Transcode of image %u level %u res %ux%u format %s succeeded in %3.3f ms\n", image_index, level_index, level_info.m_orig_width, level_info.m_orig_height, basist::basis_get_format_name(transcoder_tex_fmt), total_transcode_time);

					if ((!validate_flag) && (!opts.m_ktx_only))
					{
						std::string rgba_filename(base_filename + string_format("_unpacked_rgba_%s_%u_%04u.png", basist::basis_get_format_name(transcoder_tex_fmt), level_index, image_index));
						if (!save_png(rgba_filename, img))
						{
							error_printf("Failed writing to PNG file \"%s\"\n", rgba_filename.c_str());
							return false;
						}
						printf("Wrote .PNG file \"%s\"\n", rgba_filename.c_str());

						std::string rgb_filename(base_filename + string_format("_unpacked_rgb_%s_%u_%04u.png", basist::basis_get_format_name(transcoder_tex_fmt), level_index, image_index));
						if (!save_png(rgb_filename, img, cImageSaveIgnoreAlpha))
						{
							error_printf("Failed writing to PNG file \"%s\"\n", rgb_filename.c_str());
							return false;
						}
						printf("Wrote .PNG file \"%s\"\n", rgb_filename.c_str());

						std::string a_filename(base_filename + string_format("_unpacked_a_%s_%u_%04u.png", basist::basis_get_format_name(transcoder_tex_fmt), level_index, image_index));
						if (!save_png(a_filename, img, cImageSaveGrayscale, 3))
						{
							error_printf("Failed writing to PNG file \"%s\"\n", a_filename.c_str());
							return false;
						}
						printf("Wrote .PNG file \"%s\"\n", a_filename.c_str());
					}

				} // level_index
			} // image_index
		}
	
	} // is_hdr

	if (pCSV_file)
	{
		fprintf(pCSV_file, "%s, %3.3f, %3.3f, %u, %u, %u, %3.3f, ",
			base_filename.c_str(),
			basis_bits_per_texel,
			comp_bits_per_texel,
			fileinfo.m_total_images,
			max_mipmap_levels,
			(uint32_t)fileinfo.m_slice_info.size(),
			start_transcoding_time_ms);

		for (int format_iter = first_format; format_iter < last_format; format_iter++)
		{
			const basist::transcoder_texture_format transcoder_tex_fmt = static_cast<basist::transcoder_texture_format>(format_iter);

			if (!basis_is_format_supported(transcoder_tex_fmt, fileinfo.m_tex_format))
				continue;
			if (transcoder_tex_fmt == basist::transcoder_texture_format::cTFBC7_ALT)
				continue;

			fprintf(pCSV_file, "%3.3f", total_format_transcoding_time_ms[format_iter]);
			if (format_iter != (last_format - 1))
				fprintf(pCSV_file, ",");
		}
		fprintf(pCSV_file, "\n");
	}

	if (verify_mt)
		printf("verify_threaded_transcoding (.basis): \"%s\": %u transcodes compared (%u multithreaded), 0 mismatches\n", base_filename.c_str(), total_verify_compares, total_verify_multithreaded);

	return true;
}

// Unpacks a Microsoft DDS file (DX9/DX10) using basist::dds_transcoder, bringing it up to the .ktx2/.basis bar.
// It transcodes the source to each target format the DDS transcoder supports for it (is_transcode_format_supported(); the counts below are today's) and:
//  LDR sources:
//  (1) for the 13 block-compressed targets (BC1/3/4/5/7, ETC1, ETC2 RGBA, ETC2 RGB, EAC R11/RG11, ASTC 4x4, PVRTC1) -- writes the
//      GPU container files (per-image whole-mip-chain, plus cubemap and DDS texture-array shapes; .KTX for all,
//      .DDS for BC1-7 only; ASTC 4x4 also as one raw .astc per image), AND round-trips each transcoded block image
//      back to RGBA as one _unpacked_rgba_ PNG;
//  (2) for the 4 uncompressed targets (RGBA32, RGB565, BGR565, RGBA4444) -- writes one _unpacked_rgba_ PNG each (the
//      RGBA32 decode is the source ground truth).
//  HDR (BC6H) sources, like the .ktx2 HDR unpacker:
//  (1) for the 2 block-compressed targets (BC6H, ASTC HDR 4x4) -- the same GPU container files (.DDS for BC6H
//      only; ASTC HDR 4x4 also as one raw .astc per image), AND round-trips each transcoded block image back to
//      float as one _hdr_unpacked_rgb_ EXR;
//  (2) for the 3 uncompressed targets (RGBA_HALF, RGB_HALF, RGB_9E5) -- writes one _hdr_unpacked_rgba_/_hdr_unpacked_rgb_
//      EXR each (the RGBA_HALF decode is the source ground truth).
// -validate runs the full pipeline (transcode AND round-trip unpack, so a broken unpack path is caught too) but
// writes nothing. Honors -output_path, -no_ktx (skip GPU container files), -ktx_only (skip PNGs/EXRs/.astc), and
// -format_only N or -etc1_only (restrict to the single transcoder format whose enum index == N).
static bool unpack_and_validate_dds_file(
	const std::string& base_filename,
	uint8_vec& dds_file_data,
	command_line_params& opts,
	uint32_t& total_unpack_warnings,
	uint32_t& total_pvrtc_nonpow2_warnings)
{
	if (dds_file_data.size() > UINT32_MAX)
	{
		error_printf("DDS file too large!\n");
		return false;
	}

	basist::dds_transcoder dec;
	const transcode_channels dds_chans = get_transcode_channels_from_options(opts);

	if (!dec.init(dds_file_data.data(), dds_file_data.size_u32()))
	{
		// Name the most common unsupported case: signed BC6H (a DX10 header, FourCC "DX10" at byte offset 84, whose DXGI format at byte offset 128 is BC6H_SF16).
		const uint32_t DXGI_FORMAT_BC6H_SF16 = 96;
		const uint8_t* pHdr = dds_file_data.data();
		if ((dds_file_data.size() >= 132) && (memcmp(pHdr + 84, "DX10", 4) == 0) &&
			((pHdr[128] | (pHdr[129] << 8) | (pHdr[130] << 16) | ((uint32_t)pHdr[131] << 24)) == DXGI_FORMAT_BC6H_SF16))
			error_printf("dds_transcoder::init() failed! Signed BC6H (DXGI_FORMAT_BC6H_SF16) isn't supported, only unsigned BC6H (DXGI_FORMAT_BC6H_UF16).\n");
		else
			error_printf("dds_transcoder::init() failed! File either uses an unsupported feature, is invalid, was corrupted, or this is a bug.\n");
		return false;
	}

	if (!dec.start_transcoding())
	{
		error_printf("dds_transcoder::start_transcoding() failed!\n");
		return false;
	}

	const uint32_t levels = dec.get_levels();
	const uint32_t faces = dec.get_faces();
	const uint32_t num_layers = dec.get_layers();			// 0 == not an array (ktx2 convention)
	const uint32_t eff_layers = num_layers ? num_layers : 1;
	const basist::transcoder_texture_format src_fmt = dec.get_format();
	const char* pFmt_name = basist::basis_get_format_name(src_fmt);

	printf("Resolution: %ux%u\n", dec.get_width(), dec.get_height());
	printf("Mipmap Levels: %u\n", levels);
	printf("Texture Array Size (layers): %u\n", num_layers);
	printf("Total Faces: %u (%s)\n", faces, (faces == 6) ? "CUBEMAP" : "2D");
	printf("DDS source format: %s\n", basisu::get_dds_format_string(dec.get_dds_format()));
	printf("Contained format: %s\n", pFmt_name);
	// For uncompressed sources the "Contained format" is the CLOSEST-matching transcoder format, not necessarily
	// the .DDS's physical pixel layout (e.g. an A8R8G8B8/X8R8G8B8 or B5G5R5A1 file reports RGBA32 / RGBA4444).
	// The exact physical layout is shown above on the "DDS source format" line.
	if (dec.get_source_kind() == basist::dds_transcoder::source_kind::cUncompressed)
		printf("  (note: 'Contained format' is the closest matching transcoder format; use -tinydds_info for the full DDS header)\n");
	// get_has_alpha() comes from the DDS format (BC1/BC2/BC3/BC7, or a nonzero alpha mask), not from the pixels or a flag.
	printf("Has Alpha: %u (%s), sRGB: %u, HDR: %u\n", dec.get_has_alpha(), dec.get_has_alpha() ? "format can store alpha" : "format can't store alpha",
		dec.is_srgb() ? 1 : 0, dec.is_hdr() ? 1 : 0);

	// -info reports metadata only. -unpack writes files; -validate just decodes every image to exercise the path.
	if (opts.m_mode == cInfo)
		return true;
	const bool write_files = (opts.m_mode == cUnpack);
	const bool validating = (opts.m_mode == cValidate);
	const bool write_gpu_files = write_files && !opts.m_no_ktx;	// _transcoded_ .ktx/.dds container files
	const bool write_png = write_files && !opts.m_ktx_only;		// decoded _unpacked_ images (PNGs for LDR, EXRs for HDR)
	const bool is_hdr = dec.is_hdr();							// BC6H source: HDR targets and EXR output only
	const bool srgb = dec.is_srgb();
	const bool status_output = opts.m_comp_params.m_status_output;	// -no_status_output / -quiet silences progress

	// -validate exercises every codec like -unpack but writes nothing. Like the .ktx2/.basis validate, it also
	// round-trips the block data back to pixels below, so a broken unpack path is caught too.
	bool any_format_matched = false;	// for the -format_only "not a target of this file" error

	const bool is_cubemap = (faces == 6);
	const bool is_array = (num_layers != 0);						// ktx2 convention: 0 == not an array
	const uint32_t MAX_DDS_TEXARRAY_SIZE = 2048;				// Direct3D maximum array size

	// The target formats come from the DDS transcoder itself (is_transcode_format_supported()), never from hand-written lists, so the
	// tool can't drift from it. Block-compressed targets go to .ktx (BC1-7/BC6H also to .dds, does_dds_support_format) and are
	// round-tripped to pixels; uncompressed targets are transcoded to pixels and written as PNGs (LDR) or EXRs (HDR). Today:
	//  LDR source: BC1/3/4/5/7, ETC1, ETC2 RGB/RGBA, EAC R11/RG11, ASTC LDR 4x4, PVRTC1 RGB/RGBA; RGBA32 (the source ground truth), RGB565, BGR565, RGBA4444.
	//  HDR (BC6H) source: BC6H (passthrough), ASTC HDR 4x4; RGBA_HALF (alpha always 1.0; the source ground truth), RGB_HALF, RGB_9E5.
	// PVRTC1 needs power-of-2 dimensions, so the transcoder doesn't support it otherwise: an LDR source still lists it (where this build
	// supports PVRTC1 for it at all), and the block-compressed loop below counts its skipped images (the "could not be transcoded to PVRTC1"
	// warning). Whether the build supports PVRTC1 from an LDR DDS source, whatever its dimensions: a KTX2 BC7 source has the same targets as
	// dds_transcoder (ktx2_bc_is_format_supported()), and basis_is_format_supported() doesn't check dimensions. (False when BASISD_SUPPORT_XUASTC=0:
	// then only a passthrough of the contained format is supported.)
	const bool dims_pow2 = is_pow2(dec.get_width()) && is_pow2(dec.get_height());
	const bool pvrtc1_npot_listed = (!is_hdr) && (!dims_pow2) &&
		basist::basis_is_format_supported(basist::transcoder_texture_format::cTFPVRTC1_4_RGB, basist::basis_tex_format::cBC7);
	basisu::vector<basist::transcoder_texture_format> compressed_formats, uncompressed_formats, hdr_uncompressed_formats;
	for (uint32_t i = 0; i < (uint32_t)basist::transcoder_texture_format::cTFTotalTextureFormats; i++)
	{
		const basist::transcoder_texture_format tex_fmt = static_cast<basist::transcoder_texture_format>(i);
		if (tex_fmt == basist::transcoder_texture_format::cTFBC7_ALT)
			continue;	// legacy alias of cTFBC7_RGBA
		const bool is_pvrtc1 = (tex_fmt == basist::transcoder_texture_format::cTFPVRTC1_4_RGB) || (tex_fmt == basist::transcoder_texture_format::cTFPVRTC1_4_RGBA);
		if ((!dec.is_transcode_format_supported(tex_fmt)) && (!(is_pvrtc1 && pvrtc1_npot_listed)))
			continue;
		if (!basist::basis_transcoder_format_is_uncompressed(tex_fmt))
			compressed_formats.push_back(tex_fmt);
		else if (basist::basis_transcoder_format_is_hdr(tex_fmt))
			hdr_uncompressed_formats.push_back(tex_fmt);
		else
			uncompressed_formats.push_back(tex_fmt);
	}

	// -format_only N restricts processing to the single transcoder format whose enum index == N
	// (consistent with the .ktx2/.basis unpackers). A format the DDS transcoder doesn't support for this file is an error (below).
	const int only_fmt = opts.m_unpack_format_only;

	// BC7_ALT is never a target (it's skipped above): the same legacy alias error as the .ktx2/.basis unpackers.
	if (only_fmt == (int)basist::transcoder_texture_format::cTFBC7_ALT)
	{
		unpack_format_only_bc7_alt_error();
		return false;
	}

	// PVRTC1 needs power-of-2 dims; warn up front so the user understands the per-image skips below.
	if (pvrtc1_npot_listed)
		warning_printf("dimensions %ux%u are not a power of 2 -- PVRTC1 output will be skipped (it requires power-of-2 dimensions).\n", dec.get_width(), dec.get_height());

	// ============================ Block-compressed targets ============================
	// For each format: transcode every (layer, face) into a full mip chain, round-trip each level back to RGBA
	// (one _unpacked_rgba_ PNG), and write the GPU container files in per-image / cubemap / texture-array shapes.
	for (basist::transcoder_texture_format tex_fmt : compressed_formats)
	{
		if ((only_fmt > -1) && ((int)tex_fmt != only_fmt))
			continue;
		any_format_matched = true;

		const basisu::texture_format gpu_fmt = basis_get_basisu_texture_format(tex_fmt);
		const char* pTarget_fmt_name = basist::basis_get_format_name(tex_fmt);
		const bool dds_ok = does_dds_support_format(gpu_fmt);
		const bool ktx_ok = does_ktx_support_format(gpu_fmt);
		if (!dds_ok && !ktx_ok)
			continue;

		// PVRTC1 on non-power-of-2 dims (warned up front): the transcoder can't produce it, so skip every image without trying.
		if (((tex_fmt == basist::transcoder_texture_format::cTFPVRTC1_4_RGB) || (tex_fmt == basist::transcoder_texture_format::cTFPVRTC1_4_RGBA)) && !dims_pow2)
		{
			// -format_only of it: nothing at all could be produced, an error rather than a "Success" that wrote nothing.
			if (only_fmt > -1)
			{
				error_printf("%s (%s): this DDS file can't be transcoded to it (PVRTC1 needs power of 2 dimensions, this file is %ux%u)\n",
					unpack_format_only_option(opts).c_str(), pTarget_fmt_name, dec.get_width(), dec.get_height());
				return false;
			}

			total_pvrtc_nonpow2_warnings += eff_layers * faces;
			continue;
		}

		// Transcoded mip chains, indexed [layer * faces + face]. Built for both -unpack and -validate so
		// -validate exercises every codec; only -unpack actually writes anything below.
		basisu::vector<gpu_image_vec> chains;
		chains.resize(eff_layers * faces);

		bool format_complete = true;	// false if any image dropped a level (PVRTC1 on non-power-of-2 dims)

		for (uint32_t layer = 0; layer < eff_layers; layer++)
		{
			for (uint32_t face = 0; face < faces; face++)
			{
				gpu_image_vec& chain = chains[layer * faces + face];

				for (uint32_t level = 0; level < levels; level++)
				{
					basist::ktx2_image_level_info level_info;
					if (!dec.get_image_level_info(level_info, level, layer, face))
					{
						error_printf("dds_transcoder::get_image_level_info() failed (layer %u, face %u, level %u)\n", layer, face, level);
						return false;
					}

					gpu_image gi(gpu_fmt, level_info.m_orig_width, level_info.m_orig_height);
					// Pre-fill with pseudo-random bytes so a transcoder that fails to write part of the output
					// is detectable (matches the .ktx2 unpacker's under-write detection).
					fill_buffer_with_random_bytes(gi.get_ptr(), gi.get_size_in_bytes());

					if (status_output)
						printf("Transcoding to %s: layer %u, face %u, level %u, res %ux%u\n", pTarget_fmt_name, layer, face, level, level_info.m_orig_width, level_info.m_orig_height);

					interval_timer tm;
					tm.start();
					const bool transcode_ok = dec.transcode_image_level(level, layer, face, gi.get_ptr(), gi.get_total_blocks(), tex_fmt, get_transcode_flags_from_options(opts), 0, 0,
						dds_chans.m_c0, dds_chans.m_c1);
					const double transcode_ms = tm.get_elapsed_ms();

					if (!transcode_ok)
					{
						// PVRTC1 on non-power-of-2 dims is an expected skip (warned up front), NOT a failure. Any
						// other transcode failure is a real error -> fail (so -validate catches a broken codec path).
						if ((tex_fmt == basist::transcoder_texture_format::cTFPVRTC1_4_RGB) || (tex_fmt == basist::transcoder_texture_format::cTFPVRTC1_4_RGBA))
						{
							total_pvrtc_nonpow2_warnings++;
							format_complete = false;
							break;	// can't build a partial mip chain -- drop this whole image
						}
						error_printf("Failed transcoding image to %s (layer %u, face %u, level %u)\n", pTarget_fmt_name, layer, face, level);
						return false;
					}

					if (status_output)
						printf("Transcode to %s succeeded in %3.3f ms\n", pTarget_fmt_name, transcode_ms);

					chain.push_back(gi);
				}
			}
		}

		// (a) Round-trip each transcoded block image back to RGBA. We always do the unpack when -validate (to
		// exercise the unpack path), and write one _unpacked_rgba_ PNG only when actually unpacking to files.
		if (write_png || validating)
		{
			for (uint32_t layer = 0; layer < eff_layers; layer++)
			{
				for (uint32_t face = 0; face < faces; face++)
				{
					const gpu_image_vec& chain = chains[layer * faces + face];
					for (uint32_t level = 0; level < chain.size(); level++)
					{
						// ASTC LDR/HDR 4x4: also write the raw blocks as an .astc file (for ARM's astcenc), like the .ktx2
						// unpacker. Written before the round-trip unpack, so a failed decode still leaves the blocks on disk.
						if (write_png && basist::basis_is_transcoder_texture_format_astc(tex_fmt))
						{
							const gpu_image& level_g = chain[level];
							std::string fn = (levels > 1)
								? base_filename + string_format("_unpacked_%s_level_%u_face_%u_layer_%04u.astc", pTarget_fmt_name, level, face, layer)
								: base_filename + string_format("_unpacked_%s_face_%u_layer_%04u.astc", pTarget_fmt_name, face, layer);
							if (!write_astc_file(fn.c_str(), level_g.get_ptr(), level_g.get_block_width(), level_g.get_block_height(), level_g.get_pixel_width(), level_g.get_pixel_height()))
							{
								error_printf("Failed writing to .ASTC file \"%s\"\n", fn.c_str());
								return false;
							}
							printf("Wrote .ASTC file \"%s\"\n", fn.c_str());
						}

						if (is_hdr)
						{
							// HDR (BC6H / ASTC HDR 4x4): round-trip to float and write an EXR, like the .ktx2 HDR unpacker.
							imagef hdr_img;
							if (!chain[level].unpack_hdr(hdr_img))
							{
								if (validating)
								{
									error_printf("Failed unpacking %s block data to pixels (layer %u, face %u, level %u)\n", pTarget_fmt_name, layer, face, level);
									return false;
								}
								// -unpack: a warning (stdout), counted in the final "invalid GPU texture data" error (exit 1); this image's file isn't written.
								warning_printf("Failed unpacking %s block data to pixels (layer %u, face %u, level %u), not writing its file\n", pTarget_fmt_name, layer, face, level);
								total_unpack_warnings++;
								continue;
							}

							if (!write_png)
								continue;	// -validate: exercised the unpack above, but don't write a file

							std::string fn = (levels > 1)
								? base_filename + string_format("_hdr_unpacked_rgb_%s_level_%u_face_%u_layer_%04u.exr", pTarget_fmt_name, level, face, layer)
								: base_filename + string_format("_hdr_unpacked_rgb_%s_face_%u_layer_%04u.exr", pTarget_fmt_name, face, layer);
							if (!write_exr(fn.c_str(), hdr_img, 3, 0)) { error_printf("Failed writing to EXR file \"%s\"\n", fn.c_str()); return false; }
							printf("Wrote .EXR file \"%s\"\n", fn.c_str());
							continue;
						}

						image img;
						if (!chain[level].unpack(img, srgb))
						{
							// Under -unpack, mirror the .ktx2 unpacker: a failed round-trip unpack is a warning, and
							// we unpack as much as possible. Under -validate it's a hard failure (catching it is the point).
							if (validating)
							{
								error_printf("Failed unpacking %s block data to pixels (layer %u, face %u, level %u)\n", pTarget_fmt_name, layer, face, level);
								return false;
							}
							// -unpack: a warning (stdout), counted in the final "invalid GPU texture data" error (exit 1); this image's file isn't written.
							warning_printf("Failed unpacking %s block data to pixels (layer %u, face %u, level %u), not writing its file\n", pTarget_fmt_name, layer, face, level);
							total_unpack_warnings++;
							continue;
						}

						if (!write_png)
							continue;	// -validate: exercised the unpack above, but don't write a file

						std::string fn = (levels > 1)
							? base_filename + string_format("_unpacked_rgba_%s_level_%u_face_%u_layer_%04u.png", pTarget_fmt_name, level, face, layer)
							: base_filename + string_format("_unpacked_rgba_%s_face_%u_layer_%04u.png", pTarget_fmt_name, face, layer);
						if (!save_png(fn, img)) { error_printf("Failed writing to PNG file \"%s\"\n", fn.c_str()); return false; }
						printf("Wrote .PNG file \"%s\"\n", fn.c_str());
					}
				}
			}
		}

		// (b) GPU container files: cubemap (per layer), texture array (one DDS), and per-image whole-mip-chain.
		// Skipped entirely if any image was incomplete (format_complete == false), since the chains don't line up.
		if (write_gpu_files && format_complete)
		{
			// Cubemap: one file per layer holding all 6 faces (KTX for any format, DDS for BC1-7).
			if (is_cubemap)
			{
				for (uint32_t layer = 0; layer < eff_layers; layer++)
				{
					basisu::vector<gpu_image_vec> cubemap;
					for (uint32_t face = 0; face < 6; face++)
						cubemap.push_back(chains[layer * faces + face]);

					if (ktx_ok)
					{
						std::string fn = base_filename + string_format("_transcoded_cubemap_%s_layer_%u.ktx", pTarget_fmt_name, layer);
						if (!write_compressed_texture_file(fn.c_str(), cubemap, true, srgb)) { error_printf("Failed writing KTX file \"%s\"\n", fn.c_str()); return false; }
						printf("Wrote .KTX cubemap file \"%s\"\n", fn.c_str());
					}
					if (dds_ok)
					{
						std::string fn = base_filename + string_format("_transcoded_cubemap_%s_layer_%u.dds", pTarget_fmt_name, layer);
						if (!write_compressed_texture_file(fn.c_str(), cubemap, true, srgb)) { error_printf("Failed writing DDS file \"%s\"\n", fn.c_str()); return false; }
						printf("Wrote .DDS cubemap file \"%s\"\n", fn.c_str());
					}
				}
			}

			// Texture array: a single DDS holding every layer x face (DDS only, matching the .ktx2 unpacker).
			if (is_array && dds_ok && (eff_layers <= MAX_DDS_TEXARRAY_SIZE))
			{
				basisu::vector<gpu_image_vec> tex_array;
				for (uint32_t layer = 0; layer < eff_layers; layer++)
					for (uint32_t face = 0; face < faces; face++)
						tex_array.push_back(chains[layer * faces + face]);

				std::string fn = base_filename + string_format("_transcoded_array_%s.dds", pTarget_fmt_name);
				if (!write_compressed_texture_file(fn.c_str(), tex_array, is_cubemap, srgb)) { error_printf("Failed writing DDS file \"%s\"\n", fn.c_str()); return false; }
				printf("Wrote .DDS texture array file \"%s\"\n", fn.c_str());
			}

			// Per-image whole-mip-chain files (one per layer/face).
			for (uint32_t layer = 0; layer < eff_layers; layer++)
			{
				for (uint32_t face = 0; face < faces; face++)
				{
					const gpu_image_vec& chain = chains[layer * faces + face];
					if (!chain.size())
						continue;

					if (ktx_ok)
					{
						std::string fn = is_cubemap
							? base_filename + string_format("_transcoded_%s_face_%u_layer_%04u.ktx", pTarget_fmt_name, face, layer)
							: base_filename + string_format("_transcoded_%s_layer_%04u.ktx", pTarget_fmt_name, layer);
						if (!write_compressed_texture_file(fn.c_str(), chain, srgb)) { error_printf("Failed writing KTX file \"%s\"\n", fn.c_str()); return false; }
						printf("Wrote .KTX file \"%s\"\n", fn.c_str());
					}
					if (dds_ok)
					{
						std::string fn = is_cubemap
							? base_filename + string_format("_transcoded_%s_face_%u_layer_%04u.dds", pTarget_fmt_name, face, layer)
							: base_filename + string_format("_transcoded_%s_layer_%04u.dds", pTarget_fmt_name, layer);
						if (!write_compressed_texture_file(fn.c_str(), chain, srgb)) { error_printf("Failed writing DDS file \"%s\"\n", fn.c_str()); return false; }
						printf("Wrote .DDS file \"%s\"\n", fn.c_str());
					}
				}
			}
		}
	}

	// ============================ Uncompressed HDR targets ============================
	// BC6H source: transcode to each HDR pixel format (RGBA_HALF, RGB_HALF, RGB_9E5) and write one EXR per image (like the .ktx2
	// HDR unpacker). This exercises those transcode paths (for -validate); the RGBA_HALF decode is the ground truth.
	if (is_hdr)
	{
		for (basist::transcoder_texture_format tex_fmt : hdr_uncompressed_formats)
		{
			if ((only_fmt > -1) && ((int)tex_fmt != only_fmt))
				continue;
			any_format_matched = true;

			const char* pTarget_fmt_name = basist::basis_get_format_name(tex_fmt);

			// The HDR pixel formats this loop knows how to expand to an EXR. A new one from the transcoder must be added here, not misread.
			if ((tex_fmt != basist::transcoder_texture_format::cTFRGBA_HALF) && (tex_fmt != basist::transcoder_texture_format::cTFRGB_HALF) &&
				(tex_fmt != basist::transcoder_texture_format::cTFRGB_9E5))
			{
				error_printf("Unhandled DDS target %s\n", pTarget_fmt_name);
				return false;
			}

			const bool has_alpha_chan = (tex_fmt == basist::transcoder_texture_format::cTFRGBA_HALF);
			const bool is_rgb9e5 = (tex_fmt == basist::transcoder_texture_format::cTFRGB_9E5);	// one packed uint32 per pixel, not halfs
			const uint32_t num_chans = has_alpha_chan ? 4 : 3;

			for (uint32_t layer = 0; layer < eff_layers; layer++)
			{
				for (uint32_t face = 0; face < faces; face++)
				{
					for (uint32_t level = 0; level < levels; level++)
					{
						basist::ktx2_image_level_info level_info;
						if (!dec.get_image_level_info(level_info, level, layer, face))
						{
							error_printf("dds_transcoder::get_image_level_info() failed (layer %u, face %u, level %u)\n", layer, face, level);
							return false;
						}

						const uint32_t mw = level_info.m_orig_width, mh = level_info.m_orig_height;
						basisu::vector<basist::half_float> half_img;
						basisu::vector<uint32_t> rgb9e5_img;
						// Pre-fill with random bytes to detect a partial (under-)write, like the .ktx2 unpacker.
						if (is_rgb9e5)
						{
							rgb9e5_img.resize((size_t)mw * mh);
							fill_buffer_with_random_bytes(rgb9e5_img.data(), rgb9e5_img.size_in_bytes());
						}
						else
						{
							half_img.resize((size_t)mw * mh * num_chans);
							fill_buffer_with_random_bytes(half_img.data(), half_img.size_in_bytes());
						}

						if (status_output)
							printf("Transcoding to %s: layer %u, face %u, level %u, res %ux%u\n", pTarget_fmt_name, layer, face, level, mw, mh);

						interval_timer tm;
						tm.start();
						void* pPixels = is_rgb9e5 ? (void*)rgb9e5_img.data() : (void*)half_img.data();
						const bool transcode_ok = dec.transcode_image_level(level, layer, face, pPixels, mw * mh, tex_fmt, 0, mw, mh,
							dds_chans.m_c0, dds_chans.m_c1);
						const double transcode_ms = tm.get_elapsed_ms();
						if (!transcode_ok)
						{
							error_printf("Failed transcoding image to %s (layer %u, face %u, level %u)\n", pTarget_fmt_name, layer, face, level);
							return false;
						}

						if (status_output)
							printf("Transcode to %s succeeded in %3.3f ms\n", pTarget_fmt_name, transcode_ms);

						if (write_png)
						{
							imagef float_img(mw, mh);
							for (uint32_t y = 0; y < mh; y++)
							{
								for (uint32_t x = 0; x < mw; x++)
								{
									if (is_rgb9e5)
										astc_helpers::unpack_rgb9e5(rgb9e5_img[(size_t)y * mw + x], float_img(x, y)[0], float_img(x, y)[1], float_img(x, y)[2]);
									else
									{
										for (uint32_t c = 0; c < num_chans; c++)
											float_img(x, y)[c] = basist::half_to_float(half_img[((size_t)y * mw + x) * num_chans + c]);
									}
								}
							}

							const char* pPrefix = has_alpha_chan ? "_hdr_unpacked_rgba_" : "_hdr_unpacked_rgb_";
							std::string fn = (levels > 1)
								? base_filename + string_format("%s%s_level_%u_face_%u_layer_%04u.exr", pPrefix, pTarget_fmt_name, level, face, layer)
								: base_filename + string_format("%s%s_face_%u_layer_%04u.exr", pPrefix, pTarget_fmt_name, face, layer);
							if (!write_exr(fn.c_str(), float_img, 3, 0)) { error_printf("Failed writing to EXR file \"%s\"\n", fn.c_str()); return false; }
							printf("Wrote .EXR file \"%s\"\n", fn.c_str());
						}
					}
				}
			}
		}
	}

	// ============================ Uncompressed LDR targets ============================
	// Transcode the source to each uncompressed pixel format and write one _unpacked_rgba_ PNG per image. This
	// exercises those transcode paths (for -validate) and the RGBA32 decode also serves as the corruption canary.
	// (An HDR source has none: uncompressed_formats is empty.)
	for (basist::transcoder_texture_format tex_fmt : uncompressed_formats)
	{
		if ((only_fmt > -1) && ((int)tex_fmt != only_fmt))
			continue;
		any_format_matched = true;

		const char* pTarget_fmt_name = basist::basis_get_format_name(tex_fmt);

		// The LDR pixel formats this loop knows how to expand to a PNG. A new one from the transcoder must be added here, not misread.
		if ((tex_fmt != basist::transcoder_texture_format::cTFRGBA32) && (tex_fmt != basist::transcoder_texture_format::cTFRGB565) &&
			(tex_fmt != basist::transcoder_texture_format::cTFBGR565) && (tex_fmt != basist::transcoder_texture_format::cTFRGBA4444))
		{
			error_printf("Unhandled DDS target %s\n", pTarget_fmt_name);
			return false;
		}

		for (uint32_t layer = 0; layer < eff_layers; layer++)
		{
			for (uint32_t face = 0; face < faces; face++)
			{
				for (uint32_t level = 0; level < levels; level++)
				{
					basist::ktx2_image_level_info level_info;
					if (!dec.get_image_level_info(level_info, level, layer, face))
					{
						error_printf("dds_transcoder::get_image_level_info() failed (layer %u, face %u, level %u)\n", layer, face, level);
						return false;
					}

					const uint32_t mw = level_info.m_orig_width, mh = level_info.m_orig_height;
					image img(mw, mh);

					if (status_output)
						printf("Transcoding to %s: layer %u, face %u, level %u, res %ux%u\n", pTarget_fmt_name, layer, face, level, mw, mh);

					interval_timer tm;
					double transcode_ms = 0.0;

					if (tex_fmt == basist::transcoder_texture_format::cTFRGBA32)
					{
						// Direct RGBA decode of the source -- the ground-truth pixels (and a corruption canary when
						// -format_only selects RGBA32; otherwise the compressed loop above fails first).
						// Pre-fill with random bytes to detect a partial (under-)write, like the .ktx2 unpacker.
						fill_buffer_with_random_bytes(img.get_ptr(), (size_t)img.get_total_pixels() * sizeof(color_rgba));
						tm.start();
						const bool transcode_ok = dec.transcode_image_level(level, layer, face, img.get_ptr(), img.get_total_pixels(), tex_fmt, 0, mw, mh,
							dds_chans.m_c0, dds_chans.m_c1);
						transcode_ms = tm.get_elapsed_ms();
						if (!transcode_ok)
						{
							error_printf("Failed decoding image to RGBA32 (layer %u, face %u, level %u) -- invalid or corrupt DDS data\n", layer, face, level);
							return false;
						}
					}
					else
					{
						// 16-bpp packed formats: transcode into a uint16 buffer, then expand to 8-bit RGBA for the PNG.
						basisu::vector<uint16_t> packed(mw * mh);
						// Pre-fill with random bytes to detect a partial (under-)write, like the .ktx2 unpacker.
						fill_buffer_with_random_bytes(packed.data(), packed.size() * sizeof(uint16_t));
						tm.start();
						const bool transcode_ok = dec.transcode_image_level(level, layer, face, packed.data(), (uint32_t)packed.size(), tex_fmt, 0, mw, mh,
							dds_chans.m_c0, dds_chans.m_c1);
						transcode_ms = tm.get_elapsed_ms();
						if (!transcode_ok)
						{
							error_printf("Failed transcoding image to %s (layer %u, face %u, level %u)\n", pTarget_fmt_name, layer, face, level);
							return false;
						}

						for (uint32_t y = 0; y < mh; y++)
						{
							for (uint32_t x = 0; x < mw; x++)
							{
								const uint16_t p = packed[x + y * mw];
								if ((tex_fmt == basist::transcoder_texture_format::cTFRGB565) || (tex_fmt == basist::transcoder_texture_format::cTFBGR565))
								{
									// BGR565 (not a DDS target today, but the list comes from the transcoder) is RGB565 with R and B swapped.
									uint32_t r = p >> 11, g = (p >> 5) & 63, b = p & 31;
									if (tex_fmt == basist::transcoder_texture_format::cTFBGR565)
										std::swap(r, b);
									r = (r << 3) | (r >> 2);
									g = (g << 2) | (g >> 4);
									b = (b << 3) | (b >> 2);
									img(x, y).set(r, g, b, 255);
								}
								else // cTFRGBA4444 (the only other format, see the check above)
								{
									uint32_t r = p >> 12, g = (p >> 8) & 15, b = (p >> 4) & 15, a = p & 15;
									img(x, y).set((r << 4) | r, (g << 4) | g, (b << 4) | b, (a << 4) | a);
								}
							}
						}
					}

					if (status_output)
						printf("Transcode to %s succeeded in %3.3f ms\n", pTarget_fmt_name, transcode_ms);

					if (write_png)
					{
						std::string fn = (levels > 1)
							? base_filename + string_format("_unpacked_rgba_%s_level_%u_face_%u_layer_%04u.png", pTarget_fmt_name, level, face, layer)
							: base_filename + string_format("_unpacked_rgba_%s_face_%u_layer_%04u.png", pTarget_fmt_name, face, layer);
						if (!save_png(fn, img)) { error_printf("Failed writing to PNG file \"%s\"\n", fn.c_str()); return false; }
						printf("Wrote .PNG file \"%s\"\n", fn.c_str());
					}
				}
			}
		}
	}

	// -format_only asked for a format that isn't a DDS-transcodable target: an error, like the .ktx2/.basis unpackers, rather than
	// succeeding with no output.
	if ((only_fmt > -1) && !any_format_matched)
	{
		error_printf("%s (%s) is not a supported target format for this DDS file (%s source, %s)\n", unpack_format_only_option(opts).c_str(),
			basist::basis_get_format_name(static_cast<basist::transcoder_texture_format>(only_fmt)), pFmt_name, is_hdr ? "HDR" : "LDR");
		return false;
	}

	return true;
}

// Prints basic header info about a PNG file (used by -info), header only (no full decode). The header is parsed by the image loader
// (Wuffs, get_ldr_image_info()).
static bool print_png_info(const char* pInput_filename, const uint8_vec& file_data)
{
	// The image loader (Wuffs) parses the header: no pixel decode, no size cap (reports true dimensions, even beyond the decode cap).
	uint32_t width = 0, height = 0;
	if (!get_ldr_image_info(file_data.data(), file_data.size(), "png", width, height))
	{
		error_printf("Failed parsing PNG file \"%s\"\n", pInput_filename);
		return false;
	}
	printf("Dimensions: %ux%u\n", width, height);
	if ((width > BASISU_WUFFS_LDR_MAX_DIM) || (height > BASISU_WUFFS_LDR_MAX_DIM))
	{
		// A file the loader can't load is a failure (EXIT_FAILURE), even though its header was printed.
		error_printf("Exceeds the maximum loadable dimension (%u), this file can't be loaded\n", (uint32_t)BASISU_WUFFS_LDR_MAX_DIM);
		return false;
	}
	return true;
}

static bool unpack_and_validate_mode(command_line_params &opts)
{
	interval_timer tm;
	tm.start();

	//const bool validate_flag = (opts.m_mode == cValidate);
		
	if (!opts.m_input_filenames.size())
	{
		error_printf("No input files to process!\n");
		return false;
	}

	FILE* pCSV_file = nullptr;
	if ((opts.m_csv_file.size()) && (opts.m_mode == cValidate))
	{
		if (!check_output_not_input(opts.m_csv_file, opts.m_input_filenames))
			return false;

		pCSV_file = fopen_safe(opts.m_csv_file.c_str(), "w");
		if (!pCSV_file)
		{
			error_printf("Failed opening CVS file \"%s\"\n", opts.m_csv_file.c_str());
			return false;
		}
		//fprintf(pCSV_file, "Filename, Size, Slices, Width, Height, HasAlpha, BitsPerTexel, Slice0RGBAvgPSNR, Slice0RGBAAvgPSNR, Slice0Luma709PSNR, Slice0BestETC1SLuma709PSNR, Q, CL, Time, RGBAvgPSNRMin, RGBAvgPSNRAvg, AAvgPSNRMin, AAvgPSNRAvg, Luma709PSNRMin, Luma709PSNRAvg\n");
	}

	uint32_t total_unpack_warnings = 0;
	uint32_t total_pvrtc_nonpow2_warnings = 0;

	// The global transcoder job pool, for the opt-in (cDecodeFlagsAllowJobPool) transcodes below. Honors -no_multithreading and -max_threads; with 1 thread no pool is set.
	// Declaration order: pool -> adapter -> scope, so the scope clears the global first on every exit path.
	uint32_t num_transcode_threads = 1;
	if (opts.m_comp_params.m_multithreading)
	{
		num_transcode_threads = get_num_hardware_threads();
		if (num_transcode_threads < 1)
			num_transcode_threads = 1;
		if (num_transcode_threads > opts.m_max_threads)
			num_transcode_threads = opts.m_max_threads;
	}

	job_pool transcode_jpool(num_transcode_threads);
	counting_transcoder_job_pool_adapter transcode_jpool_adapter(transcode_jpool);
	transcoder_job_pool_scope transcode_jpool_scope((num_transcode_threads > 1) ? &transcode_jpool_adapter : nullptr);

	for (uint32_t file_index = 0; file_index < opts.m_input_filenames.size(); file_index++)
	{
		const char* pInput_filename = opts.m_input_filenames[file_index].c_str();

		std::string base_filename;
		string_split_path(pInput_filename, nullptr, nullptr, &base_filename, nullptr);

		// Honor -output_path when unpacking: both the .basis and .KTX2 unpackers
		// build all their output filenames by prefixing base_filename, so prefixing
		// the output directory here redirects every unpacked file.
		if (opts.m_output_path.size())
			string_combine_path(base_filename, opts.m_output_path.c_str(), base_filename.c_str());

		uint8_vec file_data;
		if (!basisu::read_file_to_vec(pInput_filename, file_data))
		{
			error_printf("Failed reading file \"%s\"\n", pInput_filename);
			if (pCSV_file) fclose(pCSV_file);
			return false;
		}

		if (!file_data.size())
		{
			error_printf("File is empty!\n");
			if (pCSV_file) fclose(pCSV_file);
			return false;
		}

		if (file_data.size() > UINT32_MAX)
		{
			error_printf("File is too large!\n");
			if (pCSV_file) fclose(pCSV_file);
			return false;
		}
		
		bool is_ktx2 = false;
		if (file_data.size() >= sizeof(basist::g_ktx2_file_identifier))
			is_ktx2 = (memcmp(file_data.data(), basist::g_ktx2_file_identifier, sizeof(basist::g_ktx2_file_identifier)) == 0);

		// Microsoft DDS magic ("DDS ", 0x20534444 little-endian).
		bool is_dds = false;
		if (file_data.size() >= 4)
			is_dds = (memcmp(file_data.data(), "DDS ", 4) == 0);

		// KTX1 (.ktx) 12-byte identifier. KTX1 holds already-compressed GPU data we can't transcode here,
		// so we just print its header info (via print_ktx_info), regardless of mode.
		static const uint8_t s_ktx1_identifier[12] = { 0xAB, 0x4B, 0x54, 0x58, 0x20, 0x31, 0x31, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A };
		const bool is_ktx1 = (file_data.size() >= 12) && (memcmp(file_data.data(), s_ktx1_identifier, 12) == 0);

		// .basis container 2-byte signature ("sB", i.e. cBASISSigValue stored little-endian).
		bool is_basis = false;
		if (file_data.size() >= 2)
			is_basis = ((file_data[0] | (file_data[1] << 8)) == basist::basis_file_header::cBASISSigValue);

		// PNG 8-byte signature.
		static const uint8_t s_png_identifier[8] = { 0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A };
		const bool is_png = (file_data.size() >= 8) && (memcmp(file_data.data(), s_png_identifier, 8) == 0);

		// Detect by magic, not extension, so each file in a mixed input list routes correctly. The fallback
		// (else) path below still attempts a .basis parse for an unrecognized file, which fails with a clear error.
		const char* pFormat = is_ktx2 ? "KTX2" : (is_ktx1 ? "KTX1" : (is_dds ? "DDS" : (is_basis ? ".basis" : (is_png ? "PNG" : "unknown"))));
		printf("\nInput file \"%s\", Format: %s\n", pInput_filename, pFormat);

		bool status;
		if (is_ktx2)
		{
			status = unpack_and_validate_ktx2_file(
				file_index,
				base_filename,
				file_data,
				opts,
				pCSV_file,
				total_unpack_warnings,
				total_pvrtc_nonpow2_warnings);
		}
		else if (is_dds)
		{
			status = unpack_and_validate_dds_file(
				base_filename,
				file_data,
				opts,
				total_unpack_warnings,
				total_pvrtc_nonpow2_warnings);
		}
		else if (is_ktx1)
		{
			// KTX1 holds already-compressed GPU data this tool can't transcode. -info dumps the header
			// (same as -ktx_info); -unpack/-validate are unsupported and fail with a clear error rather
			// than a misleading "Success".
			if (opts.m_mode == cInfo)
			{
				status = print_ktx_info(pInput_filename);
			}
			else
			{
				error_printf("KTX1 (.ktx) files can't be unpacked or validated yet -- use -info (or -ktx_info) for header info\n");
				status = false;
			}
		}
		else if (is_png)
		{
			// PNG is a source image, not a GPU texture container: -info dumps its header; unpack/validate don't apply.
			if (opts.m_mode == cInfo)
			{
				status = print_png_info(pInput_filename, file_data);
			}
			else
			{
				error_printf("PNG files can't be unpacked or validated (they're source images, not GPU textures) -- use -info for header info\n");
				status = false;
			}
		}
		else
		{
			status = unpack_and_validate_basis_file(
				file_index,
				base_filename,
				file_data,
				opts,
				pCSV_file,
				total_unpack_warnings,
				total_pvrtc_nonpow2_warnings);
		}

		if (!status)
		{
			if (pCSV_file) 
				fclose(pCSV_file);

			return false;
		}

	} // file_index

	if (total_pvrtc_nonpow2_warnings)
		warning_printf("%u images could not be transcoded to PVRTC1 because one or both dimensions were not a power of 2\n", total_pvrtc_nonpow2_warnings);

	// Images whose GPU texture data failed to unpack to pixels (the per-image "Warning:" lines above; -unpack still wrote every file it could) fail the run.
	// (-validate fails on the first such image instead.)
	if (total_unpack_warnings)
		error_printf("%u total images had invalid GPU texture data!\n", total_unpack_warnings);
	else
		printf("Success\n");

	debug_printf("Elapsed time: %3.3f secs\n", tm.get_elapsed_secs());

	if (pCSV_file)
	{
		fclose(pCSV_file);
		pCSV_file = nullptr;
	}

	return (total_unpack_warnings == 0);
}

static bool hdr_compare_mode(command_line_params& opts)
{
	if (opts.m_input_filenames.size() != 2)
	{
		error_printf("Must specify two PNG filenames using -file\n");
		return false;
	}

	imagef a, b;

	if (!load_image_hdr(opts.m_input_filenames[0].c_str(), a))
	{
		error_printf("Failed loading image from file \"%s\"!\n", opts.m_input_filenames[0].c_str());
		return false;
	}

	printf("Loaded \"%s\", %ux%u\n", opts.m_input_filenames[0].c_str(), a.get_width(), a.get_height());

	if (!load_image_hdr(opts.m_input_filenames[1].c_str(), b))
	{
		error_printf("Failed loading image from file \"%s\"!\n", opts.m_input_filenames[1].c_str());
		return false;
	}

	printf("Loaded \"%s\", %ux%u\n", opts.m_input_filenames[1].c_str(), b.get_width(), b.get_height());

	if ((a.get_width() != b.get_width()) || (a.get_height() != b.get_height()))
	{
		printf("Images don't have the same dimensions - cropping input images to smallest common dimensions\n");

		uint32_t w = minimum(a.get_width(), b.get_width());
		uint32_t h = minimum(a.get_height(), b.get_height());

		a.crop(w, h);
		b.crop(w, h);
	}

	printf("Comparison image res: %ux%u\n", a.get_width(), a.get_height());

	image_metrics im;
		
	im.calc_half(a, b, 0, 1, true);
	im.print("R      ");

	im.calc_half(a, b, 1, 1, true);
	im.print("G      ");

	im.calc_half(a, b, 2, 1, true);
	im.print("B      ");

	im.calc_half(a, b, 0, 3, true);
	im.print("RGB    ");

	return true;
}

// Reference-free image diagnostics: per-channel RGBA statistics, plus optional single-pixel / 4x4-block dumps.
// Intended to make image problems (e.g. a dropped/constant channel, an all-opaque or all-zero alpha, an
// unexpected channel swizzle) obvious WITHOUT needing a second image to diff against. LDR/8-bit inputs only
// for now (PNG/TGA/QOI/etc); HDR (.exr/.hdr) support can be added later.
static bool image_stats_mode(command_line_params& opts)
{
	if (!opts.m_input_filenames.size())
	{
		error_printf("Must specify at least one image filename using -file\n");
		return false;
	}

	const bool do_stats = opts.m_dump_image_stats;
	const bool do_dump_pixel = (opts.m_dump_pixel_x >= 0) && (opts.m_dump_pixel_y >= 0);
	const bool do_dump_block = (opts.m_dump_block_x >= 0) && (opts.m_dump_block_y >= 0);

	bool any_failed = false;

	for (uint32_t file_index = 0; file_index < opts.m_input_filenames.size(); file_index++)
	{
		const char* pFilename = opts.m_input_filenames[file_index].c_str();

		std::string ext(string_get_extension(opts.m_input_filenames[file_index]));
		if ((strcasecmp(ext.c_str(), "exr") == 0) || (strcasecmp(ext.c_str(), "hdr") == 0))
		{
			error_printf("Skipping HDR image \"%s\" (-image_stats/-dump_* are LDR/8-bit only for now)\n", pFilename);
			any_failed = true;
			continue;
		}

		image img;
		if (!load_image(pFilename, img))
		{
			error_printf("Failed loading image from file \"%s\"!\n", pFilename);
			any_failed = true;
			continue;
		}

		const uint32_t width = img.get_width(), height = img.get_height();
		printf("\nImage \"%s\": %ux%u (%llu pixels), loader reports has_alpha: %u\n",
			pFilename, width, height, (unsigned long long)((uint64_t)width * height), img.has_alpha());

		// ---- Per-channel statistics (single pass over the pixels) ----
		if (do_stats)
		{
			// Resolve the region to gather stats over: the whole image by default, or the user's rectangle
			// (-dump_image_stats <x> <y> <w> <h>). The rectangle must lie fully inside the image.
			uint32_t region_x0 = 0, region_y0 = 0, region_w = width, region_h = height;
			bool region_valid = true;
			if (opts.m_stats_region_w > 0)
			{
				region_x0 = (uint32_t)opts.m_stats_region_x;
				region_y0 = (uint32_t)opts.m_stats_region_y;
				region_w = (uint32_t)opts.m_stats_region_w;
				region_h = (uint32_t)opts.m_stats_region_h;

				if (((uint64_t)region_x0 + region_w > width) || ((uint64_t)region_y0 + region_h > height))
				{
					error_printf("stats region (%u,%u) %ux%u is out of range (image is %ux%u)\n",
						region_x0, region_y0, region_w, region_h, width, height);
					any_failed = true;
					region_valid = false;
				}
				else
				{
					printf("  Stats restricted to region (%u,%u) %ux%u  [x %u..%u, y %u..%u]\n",
						region_x0, region_y0, region_w, region_h,
						region_x0, region_x0 + region_w - 1, region_y0, region_y0 + region_h - 1);
				}
			}

			if (region_valid)
			{
			const uint32_t region_x1 = region_x0 + region_w, region_y1 = region_y0 + region_h;
			const uint64_t total_pixels = (uint64_t)region_w * region_h;

			uint32_t chan_min[4] = { 255, 255, 255, 255 };
			uint32_t chan_max[4] = { 0, 0, 0, 0 };
			double chan_sum[4] = { 0, 0, 0, 0 };
			double chan_sum_sq[4] = { 0, 0, 0, 0 };
			bool seen[4][256];
			memset(seen, 0, sizeof(seen));
			uint64_t alpha_lt_255 = 0, alpha_eq_0 = 0;
			bool premult_possible = true; // true while R,G,B <= A holds for every pixel (a hint of premultiplied alpha)
			bool rgb_identical = true;    // true while R==G==B for every pixel (effectively grayscale / duplicated channel)

			for (uint32_t y = region_y0; y < region_y1; y++)
			{
				for (uint32_t x = region_x0; x < region_x1; x++)
				{
					const color_rgba& c = img(x, y);
					for (uint32_t ch = 0; ch < 4; ch++)
					{
						const uint32_t v = c[ch];
						if (v < chan_min[ch]) chan_min[ch] = v;
						if (v > chan_max[ch]) chan_max[ch] = v;
						chan_sum[ch] += (double)v;
						chan_sum_sq[ch] += (double)v * (double)v;
						seen[ch][v] = true;
					}
					if (c.a < 255) alpha_lt_255++;
					if (c.a == 0) alpha_eq_0++;
					if ((c.r > c.a) || (c.g > c.a) || (c.b > c.a)) premult_possible = false;
					if ((c.r != c.g) || (c.g != c.b)) rgb_identical = false;
				}
			}

			printf("  Chan |  Min |  Max |        Mean |        Variance |     StdDev | Unique | Notes\n");
			static const char chan_names[4] = { 'R', 'G', 'B', 'A' };
			for (uint32_t ch = 0; ch < 4; ch++)
			{
				const double mean = total_pixels ? (chan_sum[ch] / (double)total_pixels) : 0.0;
				double var = total_pixels ? (chan_sum_sq[ch] / (double)total_pixels - mean * mean) : 0.0;
				if (var < 0.0) var = 0.0; // guard against tiny negative floating point error
				const double stddev = sqrt(var);
				uint32_t unique = 0;
				for (uint32_t v = 0; v < 256; v++) unique += seen[ch][v] ? 1u : 0u;

				char notes[64]; notes[0] = '\0';
				if (chan_min[ch] == chan_max[ch])
					snprintf(notes, sizeof(notes), "CONSTANT = %u", chan_min[ch]);

				printf("  %c    | %4u | %4u | %11.4f | %15.4f | %10.4f | %6u | %s\n",
					chan_names[ch], chan_min[ch], chan_max[ch], mean, var, stddev, unique, notes);
			}

			// Alpha-focused summary -- a frequent source of bugs.
			printf("  Alpha: ");
			if (chan_min[3] == 255)
				printf("fully opaque (all 255)\n");
			else if (chan_max[3] == 0)
				printf("fully transparent (all 0)\n");
			else
				printf("varies [%u..%u]; %llu px (%.2f%%) < 255, %llu px (%.2f%%) == 0\n",
					chan_min[3], chan_max[3],
					(unsigned long long)alpha_lt_255, total_pixels ? (100.0 * (double)alpha_lt_255 / (double)total_pixels) : 0.0,
					(unsigned long long)alpha_eq_0, total_pixels ? (100.0 * (double)alpha_eq_0 / (double)total_pixels) : 0.0);

			// Flags that commonly indicate a problem.
			if (img.has_alpha() && (chan_min[3] == 255))
				printf("  Note: image has an alpha channel but every alpha value is 255 (effectively opaque).\n");
			if ((chan_min[3] != 255) && premult_possible)
				printf("  Note: every pixel has R,G,B <= A -- the image may use premultiplied alpha.\n");
			for (uint32_t ch = 0; ch < 3; ch++)
				if (chan_min[ch] == chan_max[ch])
					printf("  Note: %c channel is constant (%u) everywhere -- possible dropped/unused channel.\n", chan_names[ch], chan_min[ch]);
			if (rgb_identical)
				printf("  Note: R, G, B are identical for every pixel -- image is effectively grayscale (or a duplicated/swizzled channel).\n");
			} // region_valid
		}

		// ---- Single-pixel dump ----
		if (do_dump_pixel)
		{
			const uint32_t px = (uint32_t)opts.m_dump_pixel_x, py = (uint32_t)opts.m_dump_pixel_y;
			if ((px >= width) || (py >= height))
			{
				error_printf("dump_pixel: (%u,%u) is out of range (image is %ux%u)\n", px, py, width, height);
				any_failed = true;
			}
			else
			{
				const color_rgba& c = img(px, py);
				printf("  Pixel (%u,%u): R=%3u G=%3u B=%3u A=%3u  (hex 0x%02X%02X%02X%02X)\n",
					px, py, c.r, c.g, c.b, c.a, c.r, c.g, c.b, c.a);
			}
		}

		// ---- 4x4 texel-block dump: source texels [bx*4..bx*4+3] x [by*4..by*4+3] (matches the 4x4 grid the
		//      block codecs use, so you can line this up against a transcoded/decoded block). ----
		if (do_dump_block)
		{
			const uint32_t bx = (uint32_t)opts.m_dump_block_x, by = (uint32_t)opts.m_dump_block_y;
			const uint32_t num_blocks_x = (width + 3) / 4, num_blocks_y = (height + 3) / 4;
			if ((bx >= num_blocks_x) || (by >= num_blocks_y))
			{
				error_printf("dump_block: block (%u,%u) out of range (image has %ux%u 4x4 blocks)\n", bx, by, num_blocks_x, num_blocks_y);
				any_failed = true;
			}
			else
			{
				printf("  4x4 block (%u,%u) -> texels (%u,%u)..(%u,%u)  [R,G,B,A]:\n", bx, by, bx * 4, by * 4, bx * 4 + 3, by * 4 + 3);
				for (uint32_t ty = 0; ty < 4; ty++)
				{
					const uint32_t sy = by * 4 + ty;
					printf("   ");
					for (uint32_t tx = 0; tx < 4; tx++)
					{
						const uint32_t sx = bx * 4 + tx;
						if ((sx < width) && (sy < height))
						{
							const color_rgba& c = img(sx, sy);
							printf(" [%3u,%3u,%3u,%3u]", c.r, c.g, c.b, c.a);
						}
						else
							printf(" [  -- oob  --  ]");
					}
					printf("\n");
				}
			}
		}
	}

	return !any_failed;
}

static bool compare_mode(command_line_params &opts)
{
	if (opts.m_input_filenames.size() != 2)
	{
		error_printf("Must specify two PNG filenames using -file\n");
		return false;
	}

	std::string ext0(string_get_extension(opts.m_input_filenames[0]));
	if ((strcasecmp(ext0.c_str(), "exr") == 0) || (strcasecmp(ext0.c_str(), "hdr") == 0))
	{
		error_printf("Can't compare HDR image files with this option. Use -hdr_compare instead.\n");
		return false;
	}

	std::string ext1(string_get_extension(opts.m_input_filenames[1]));
	if ((strcasecmp(ext1.c_str(), "exr") == 0) || (strcasecmp(ext1.c_str(), "hdr") == 0))
	{
		error_printf("Can't compare HDR image files with this option. Use -hdr_compare instead.\n");
		return false;
	}

	// The output images (written after the metrics), in -output_path if given.
	enum { cCompareOutARGB, cCompareOutAAlpha, cCompareOutBRGB, cCompareOutBAlpha, cCompareOutDeltaRGB, cCompareOutDeltaA, cCompareOutTotal };
	static const char* const s_compare_out_names[cCompareOutTotal] = { "a_rgb.png", "a_alpha.png", "b_rgb.png", "b_alpha.png", "delta_img_rgb.png", "delta_img_a.png" };
	std::string out_filenames[cCompareOutTotal];
	for (uint32_t i = 0; i < cCompareOutTotal; i++)
	{
		out_filenames[i] = s_compare_out_names[i];
		if (opts.m_output_path.size())
			string_combine_path(out_filenames[i], opts.m_output_path.c_str(), s_compare_out_names[i]);
		if (!check_output_not_input(out_filenames[i], opts.m_input_filenames))
			return false;
	}

	image a, b;
	if (!load_image(opts.m_input_filenames[0].c_str(), a))
	{
		error_printf("Failed loading image from file \"%s\"!\n", opts.m_input_filenames[0].c_str());
		return false;
	}

	printf("Loaded \"%s\", %ux%u, has alpha: %u\n", opts.m_input_filenames[0].c_str(), a.get_width(), a.get_height(), a.has_alpha());

	if (!load_image(opts.m_input_filenames[1].c_str(), b))
	{
		error_printf("Failed loading image from file \"%s\"!\n", opts.m_input_filenames[1].c_str());
		return false;
	}

	printf("Loaded \"%s\", %ux%u, has alpha: %u\n", opts.m_input_filenames[1].c_str(), b.get_width(), b.get_height(), b.has_alpha());

	if ((a.get_width() != b.get_width()) || (a.get_height() != b.get_height()))
	{
		printf("Images don't have the same dimensions - cropping input images to smallest common dimensions\n");

		uint32_t w = minimum(a.get_width(), b.get_width());
		uint32_t h = minimum(a.get_height(), b.get_height());

		a.crop(w, h);
		b.crop(w, h);
	}

	const char* const metrics_tag = basisu_metrics_engine_tag(opts.m_comp_params.m_use_fast_metrics);
	printf("Comparison image res: %ux%u [%s]\n", a.get_width(), a.get_height(), metrics_tag);

	const bool verify_fast = (bool)opts.m_comp_params.m_verify_fast_metrics || basisu_get_verify_fast_metrics();
	if (!print_ldr_image_metrics_maybe_fast(a, b, opts.m_comp_params.m_use_fast_metrics, verify_fast))
	{
		if (verify_fast)
			error_printf("Fast metrics verification FAILED (LDR metrics, backend=%s)!\n", metrics_backend_name(metrics_get_active_backend()));
		return false;
	}
	
	if (opts.m_compare_ssim)
	{
		vec4F s_rgb(compute_ssim(a, b, false, false));

		printf("R SSIM: %f\n", s_rgb[0]);
		printf("G SSIM: %f\n", s_rgb[1]);
		printf("B SSIM: %f\n", s_rgb[2]);
		printf("RGB Avg SSIM: %f\n", (s_rgb[0] + s_rgb[1] + s_rgb[2]) / 3.0f);
		printf("A SSIM: %f\n", s_rgb[3]);

		vec4F s_y_709(compute_ssim(a, b, true, false));
		printf("Y 709 SSIM: %f\n", s_y_709[0]);

		vec4F s_y_601(compute_ssim(a, b, true, true));
		printf("Y 601 SSIM: %f\n", s_y_601[0]);
	}

	image delta_img(a.get_width(), a.get_height());

	const int X = 2;

	for (uint32_t y = 0; y < a.get_height(); y++)
	{
		for (uint32_t x = 0; x < a.get_width(); x++)
		{
			color_rgba &d = delta_img(x, y);

			for (int c = 0; c < 4; c++)
				d[c] = (uint8_t)clamp<int>((a(x, y)[c] - b(x, y)[c]) * X + 128, 0, 255);
		} // x
	} // y

	fmt_printf("\nPSNR-HVS and PSNR-HVS-M metrics [{}]:\n", metrics_tag);
	psnr_hvs_metrics hvs_metrics;
	if (!psnr_hvs_compute_metrics_maybe_fast(a, b, hvs_metrics, opts.m_comp_params.m_use_fast_metrics, verify_fast))
	{
		error_printf("psnr_hvs_compute_metrics() failed!\n");
		if (verify_fast)
			error_printf("Fast metrics verification FAILED (PSNR-HVS metrics, backend=%s)!\n", metrics_backend_name(metrics_get_active_backend()));
		return false;
	}
	psnr_hvs_print_metrics(hvs_metrics);
	if (verify_fast && opts.m_comp_params.m_status_output)
	{
		printf("Fast metrics verification PASSED (backend=%s, 1 LDR check, 1 PSNR-HVS check).\n",
			metrics_backend_name(metrics_get_active_backend()));
	}
	fmt_printf("\n");

	auto save_out = [&out_filenames](uint32_t index, const image& img, uint32_t flags, uint32_t channel) -> bool
	{
		if (!save_png(out_filenames[index].c_str(), img, flags, channel))
		{
			error_printf("Failed writing file %s\n", out_filenames[index].c_str());
			return false;
		}
		return true;
	};

	if ((!save_out(cCompareOutARGB, a, cImageSaveIgnoreAlpha, 0)) || (!save_out(cCompareOutAAlpha, a, cImageSaveGrayscale, 3)))
		return false;
	printf("Wrote %s and %s\n", out_filenames[cCompareOutARGB].c_str(), out_filenames[cCompareOutAAlpha].c_str());

	if ((!save_out(cCompareOutBRGB, b, cImageSaveIgnoreAlpha, 0)) || (!save_out(cCompareOutBAlpha, b, cImageSaveGrayscale, 3)))
		return false;
	printf("Wrote %s and %s\n", out_filenames[cCompareOutBRGB].c_str(), out_filenames[cCompareOutBAlpha].c_str());

	if (!save_out(cCompareOutDeltaRGB, delta_img, cImageSaveIgnoreAlpha, 0))
		return false;
	printf("Wrote %s\n", out_filenames[cCompareOutDeltaRGB].c_str());

	if (!save_out(cCompareOutDeltaA, delta_img, cImageSaveGrayscale, 3))
		return false;
	printf("Wrote %s\n", out_filenames[cCompareOutDeltaA].c_str());

	if (opts.m_compare_plot)
	{
		uint32_t bins[5][512];
		clear_obj(bins);

		running_stat delta_stats[5];
		basisu::rand rm;

		double avg[5];
		clear_obj(avg);

		for (uint32_t y = 0; y < a.get_height(); y++)
		{
			for (uint32_t x = 0; x < a.get_width(); x++)
			{
				//color_rgba& d = delta_img(x, y);

				for (int c = 0; c < 4; c++)
				{
					int delta = a(x, y)[c] - b(x, y)[c];

					//delta = clamp<int>((int)std::round(rm.gaussian(70.0f, 10.0f)), -255, 255);

					bins[c][delta + 256]++;
					delta_stats[c].push(delta);

					avg[c] += delta;
				}

				int y_delta = a(x, y).get_709_luma() - b(x, y).get_709_luma();
				bins[4][y_delta + 256]++;
				delta_stats[4].push(y_delta);

				avg[4] += y_delta;

			} // x
		} // y

		for (uint32_t i = 0; i <= 4; i++)
			avg[i] /= a.get_total_pixels();

		printf("\n");

		//bins[2][256+-255] = 100000;
		//bins[2][256-56] = 50000;

		const uint32_t X_SIZE = 128, Y_SIZE = 40;

		for (uint32_t c = 0; c <= 4; c++)
		{
			std::vector<uint8_t> plot[Y_SIZE + 1];
			for (uint32_t i = 0; i < Y_SIZE; i++)
			{
				plot[i].resize(X_SIZE + 2);
				memset(plot[i].data(), ' ', X_SIZE + 1);
			}

			uint32_t max_val = 0;
			int max_val_bin_index = 0;
			int lowest_bin_index = INT_MAX, highest_bin_index = INT_MIN;
			double avg_val = 0;
			double total_val = 0;
			running_stat bin_stats;

			for (int y = -255; y <= 255; y++)
			{
				uint32_t val = bins[c][256 + y];
				if (!val)
					continue;

				bin_stats.push(y);

				total_val += (double)val;

				lowest_bin_index = minimum(lowest_bin_index, y);
				highest_bin_index = maximum(highest_bin_index, y);

				if (val > max_val)
				{
					max_val = val;
					max_val_bin_index = y;
				}
				avg_val += y * (double)val;
			}
			avg_val /= total_val;

			int lo_limit = -(int)X_SIZE / 2;
			int hi_limit = X_SIZE / 2;
			for (int x = lo_limit; x <= hi_limit; x++)
			{
				uint32_t total = 0;
				if (x == lo_limit)
				{
					for (int i = -255; i <= lo_limit; i++)
						total += bins[c][256 + i];
				}
				else if (x == hi_limit)
				{
					for (int i = hi_limit; i <= 255; i++)
						total += bins[c][256 + i];
				}
				else
				{
					total = bins[c][256 + x];
				}

				uint32_t height = max_val ? (total * Y_SIZE + max_val - 1) / max_val : 0;

				if (height)
				{
					for (uint32_t y = (Y_SIZE - 1) - (height - 1); y <= (Y_SIZE - 1); y++)
						plot[y][x + X_SIZE / 2] = '*';
				}
			}

			printf("%c delta histogram: total samples: %5.0f, max bin value: %u index: %i (%3.3f%% of total), range %i [%i,%i], weighted mean: %f\n", "RGBAY"[c], total_val, max_val, max_val_bin_index, max_val * 100.0f / total_val, highest_bin_index - lowest_bin_index + 1, lowest_bin_index, highest_bin_index, avg_val);
			printf("bin mean: %f, bin std deviation: %f, non-zero bins: %u\n", bin_stats.get_mean(), bin_stats.get_std_dev(), bin_stats.get_num());
			printf("delta mean: %f, delta std deviation: %f\n", delta_stats[c].get_mean(), delta_stats[c].get_std_dev());
			printf("\n");

			for (uint32_t y = 0; y < Y_SIZE; y++)
				printf("%s\n", (char*)plot[y].data());

			char tics[1024];
			tics[0] = '\0';
			char tics2[1024];
			tics2[0] = '\0';

			for (int x = 0; x <= (int)X_SIZE; x++)
			{
				char buf[64];
				if (x == X_SIZE / 2)
				{
					while ((int)strlen(tics) < x)
						strcat(tics, ".");

					while ((int)strlen(tics2) < x)
						strcat(tics2, " ");

					snprintf(buf, sizeof(buf), "0");
					strcat(tics, buf);
				}
				else if (((x & 7) == 0) || (x == X_SIZE))
				{
					while ((int)strlen(tics) < x)
						strcat(tics, ".");

					while ((int)strlen(tics2) < x)
						strcat(tics2, " ");

					int v = (x - (int)X_SIZE / 2);
					snprintf(buf, sizeof(buf), "%i", v / 10);
					strcat(tics, buf);

					if (v < 0)
					{
						if (-v < 10)
							snprintf(buf, sizeof(buf), "%i", v % 10);
						else
							snprintf(buf, sizeof(buf), " %i", -v % 10);
					}
					else
						snprintf(buf, sizeof(buf), "%i", v % 10);
					strcat(tics2, buf);
				}
				else
				{
					while ((int)strlen(tics) < x)
						strcat(tics, ".");
				}
			}
			printf("%s\n", tics);
			printf("%s\n", tics2);

			printf("\n");
		}

	} // display_plot

	return true;
}

// -compare_hvs: computes and prints standard image metrics plus PSNR-HVS / PSNR-HVS-M for two LDR images (specified via
// -file). Uses the same psnr_hvs_compute_metrics()/print sequence the old dev test code used - the details matter.
static bool compare_hvs_mode(command_line_params& opts)
{
	if (opts.m_input_filenames.size() != 2)
	{
		error_printf("Must specify two PNG filenames using -file\n");
		return false;
	}

	for (uint32_t i = 0; i < 2; i++)
	{
		std::string ext(string_get_extension(opts.m_input_filenames[i]));
		if ((strcasecmp(ext.c_str(), "exr") == 0) || (strcasecmp(ext.c_str(), "hdr") == 0))
		{
			error_printf("Can't compare HDR image files with this option (LDR only).\n");
			return false;
		}
	}

	image a, b;
	if (!load_png(opts.m_input_filenames[0].c_str(), a))
	{
		error_printf("Failed loading image from file \"%s\"!\n", opts.m_input_filenames[0].c_str());
		return false;
	}
	printf("Loaded \"%s\", %ux%u, has alpha: %u\n", opts.m_input_filenames[0].c_str(), a.get_width(), a.get_height(), a.has_alpha());

	if (!load_png(opts.m_input_filenames[1].c_str(), b))
	{
		error_printf("Failed loading image from file \"%s\"!\n", opts.m_input_filenames[1].c_str());
		return false;
	}
	printf("Loaded \"%s\", %ux%u, has alpha: %u\n", opts.m_input_filenames[1].c_str(), b.get_width(), b.get_height(), b.has_alpha());

	if ((a.get_width() != b.get_width()) || (a.get_height() != b.get_height()))
	{
		printf("Images don't have the same dimensions - cropping input images to smallest common dimensions\n");

		uint32_t w = minimum(a.get_width(), b.get_width());
		uint32_t h = minimum(a.get_height(), b.get_height());

		a.crop(w, h);
		b.crop(w, h);
	}

	const char* const metrics_tag = basisu_metrics_engine_tag(opts.m_comp_params.m_use_fast_metrics);
	fmt_printf("Resolution: {}x{} [{}]\n", a.get_width(), a.get_height(), metrics_tag);

	const bool verify_fast = (bool)opts.m_comp_params.m_verify_fast_metrics || basisu_get_verify_fast_metrics();
	if (!print_ldr_image_metrics_maybe_fast(a, b, opts.m_comp_params.m_use_fast_metrics, verify_fast))
	{
		if (verify_fast)
			error_printf("Fast metrics verification FAILED (LDR metrics, backend=%s)!\n", metrics_backend_name(metrics_get_active_backend()));
		return false;
	}

	psnr_hvs_metrics hvs_metrics;
	if (!psnr_hvs_compute_metrics_maybe_fast(a, b, hvs_metrics, opts.m_comp_params.m_use_fast_metrics, verify_fast))
	{
		error_printf("psnr_hvs_compute_metrics() failed!\n");
		if (verify_fast)
			error_printf("Fast metrics verification FAILED (PSNR-HVS metrics, backend=%s)!\n", metrics_backend_name(metrics_get_active_backend()));
		return false;
	}
	psnr_hvs_print_metrics(hvs_metrics);
	if (verify_fast && opts.m_comp_params.m_status_output)
	{
		printf("Fast metrics verification PASSED (backend=%s, 1 LDR check, 1 PSNR-HVS check).\n",
			metrics_backend_name(metrics_get_active_backend()));
	}

	return true;
}

static bool split_image_mode(command_line_params& opts)
{
	if (opts.m_input_filenames.size() != 1)
	{
		error_printf("Must specify one image filename using -file\n");
		return false;
	}

	if (!check_output_not_input("split_rgb.png", opts.m_input_filenames))
		return false;
	for (uint32_t i = 0; i < 4; i++)
	{
		if (!check_output_not_input(string_format("split_%c.png", "RGBA"[i]), opts.m_input_filenames))
			return false;
	}

	image a;
	if (!load_image(opts.m_input_filenames[0].c_str(), a))
	{
		error_printf("Failed loading image from file \"%s\"!\n", opts.m_input_filenames[0].c_str());
		return false;
	}

	printf("Loaded \"%s\", %ux%u, has alpha: %u\n", opts.m_input_filenames[0].c_str(), a.get_width(), a.get_height(), a.has_alpha());

	if (!save_png("split_rgb.png", a, cImageSaveIgnoreAlpha))
	{
		fprintf(stderr, "Failed writing file split_rgb.png\n");
		return false;
	}
	printf("Wrote file split_rgb.png\n");

	for (uint32_t i = 0; i < 4; i++)
	{
		char buf[256];
		snprintf(buf, sizeof(buf), "split_%c.png", "RGBA"[i]);
		if (!save_png(buf, a, cImageSaveGrayscale, i))
		{
			fprintf(stderr, "Failed writing file %s\n", buf);
			return false;
		}
		printf("Wrote file %s\n", buf);
	}
	
	return true;
}

static bool combine_images_mode(command_line_params& opts)
{
	if (opts.m_input_filenames.size() != 2)
	{
		error_printf("Must specify two image filename using -file\n");
		return false;
	}

	// -output_file, else combined.png (in -output_path if given).
	std::string output_filename("combined.png");
	if (opts.m_output_filename.size())
		output_filename = opts.m_output_filename;
	else if (opts.m_output_path.size())
		string_combine_path(output_filename, opts.m_output_path.c_str(), "combined.png");
	const char* pOutput_filename = output_filename.c_str();

	if (!check_output_not_input(pOutput_filename, opts.m_input_filenames))
		return false;

	image a, b;
	if (!load_image(opts.m_input_filenames[0].c_str(), a))
	{
		error_printf("Failed loading image from file \"%s\"!\n", opts.m_input_filenames[0].c_str());
		return false;
	}

	printf("Loaded \"%s\", %ux%u, has alpha: %u\n", opts.m_input_filenames[0].c_str(), a.get_width(), a.get_height(), a.has_alpha());

	if (!load_image(opts.m_input_filenames[1].c_str(), b))
	{
		error_printf("Failed loading image from file \"%s\"!\n", opts.m_input_filenames[1].c_str());
		return false;
	}

	printf("Loaded \"%s\", %ux%u, has alpha: %u\n", opts.m_input_filenames[1].c_str(), b.get_width(), b.get_height(), b.has_alpha());

	const uint32_t width = minimum(a.get_width(), b.get_width());
	const uint32_t height = minimum(a.get_height(), b.get_height());

	image combined_img(width, height);
	for (uint32_t y = 0; y < height; y++)
	{
		for (uint32_t x = 0; x < width; x++)
		{
			combined_img(x, y) = a(x, y);
			combined_img(x, y).a = b(x, y).g;
		}
	}

	if (!save_png(pOutput_filename, combined_img))
	{
		fprintf(stderr, "Failed writing file %s\n", pOutput_filename);
		return false;
	}
	printf("Wrote file %s\n", pOutput_filename);

	return true;
}

// Resolves the optional rectangle for the -extract_* modes against an image's dimensions.
// If no region was given (region_w <= 0), returns the whole image. Returns false (with a message) if the rectangle lies outside the image.
static bool resolve_extract_region(const command_line_params& opts, uint32_t width, uint32_t height,
	uint32_t& out_x, uint32_t& out_y, uint32_t& out_w, uint32_t& out_h)
{
	if (opts.m_extract_region_w <= 0)
	{
		out_x = 0; out_y = 0; out_w = width; out_h = height;
		return true;
	}

	out_x = (uint32_t)opts.m_extract_region_x;
	out_y = (uint32_t)opts.m_extract_region_y;
	out_w = (uint32_t)opts.m_extract_region_w;
	out_h = (uint32_t)opts.m_extract_region_h;

	if (((uint64_t)out_x + out_w > width) || ((uint64_t)out_y + out_h > height))
	{
		error_printf("Region (%u,%u) %ux%u is out of range (image is %ux%u)\n", out_x, out_y, out_w, out_h, width, height);
		return false;
	}
	return true;
}

// Applies one sRGB<->linear transform to an 8-bit value. The transform functions take/return normalized [0,1]
// (and assert that range), so we normalize, transform, then round-to-nearest back to 8-bit.
static uint8_t apply_extract_xform_u8(uint8_t v, int xform)
{
	const float f = (float)v * (1.0f / 255.0f);	// [0,1] as a float; can be slightly above 1 for v=255 in x87 extended precision (the transforms clamp)
	const float g = (xform == cExtractXformToLinear) ? srgb_to_linear(f) : linear_to_srgb(f);
	const int q = (int)(g * 255.0f + 0.5f);		// round to nearest
	return (uint8_t)clamp<int>(q, 0, 255);
}

// Applies the optional color transform to an output image in place: RGB always, alpha only if xform_alpha is set.
static void apply_extract_xform_image(image& img, int xform, bool xform_alpha)
{
	if (xform == cExtractXformNone)
		return;
	const uint32_t num_channels = xform_alpha ? 4u : 3u;
	for (uint32_t y = 0; y < img.get_height(); y++)
		for (uint32_t x = 0; x < img.get_width(); x++)
		{
			color_rgba& c = img(x, y);
			for (uint32_t ch = 0; ch < num_channels; ch++)
				c[ch] = apply_extract_xform_u8(c[ch], xform);
		}
}

// Human-readable suffix describing the active transform (for the "Wrote ..." messages).
static const char* extract_xform_desc(int xform)
{
	if (xform == cExtractXformToLinear) return " [sRGB->linear]";
	if (xform == cExtractXformToSRGB) return " [linear->sRGB]";
	return "";
}

static bool extract_channel_mode(command_line_params& opts)
{
	if (opts.m_input_filenames.size() != 1)
	{
		error_printf("Must specify one image filename using -file\n");
		return false;
	}

	if (!check_output_not_input(opts.m_extract_filename, opts.m_input_filenames))
		return false;

	image img;
	if (!load_image(opts.m_input_filenames[0].c_str(), img))
	{
		error_printf("Failed loading image from file \"%s\"!\n", opts.m_input_filenames[0].c_str());
		return false;
	}

	const uint32_t width = img.get_width(), height = img.get_height();
	printf("Loaded \"%s\", %ux%u, has alpha: %u\n", opts.m_input_filenames[0].c_str(), width, height, img.has_alpha());

	uint32_t rx, ry, rw, rh;
	if (!resolve_extract_region(opts, width, height, rx, ry, rw, rh))
		return false;

	// Copy the (possibly cropped) region; only the requested channel is later written out as grayscale.
	const uint32_t channel = (uint32_t)opts.m_extract_channel;
	image out_img(rw, rh);
	for (uint32_t y = 0; y < rh; y++)
		for (uint32_t x = 0; x < rw; x++)
			out_img(x, y) = img(rx + x, ry + y);

	// Optional sRGB<->linear transform on just the extracted channel. Alpha is only transformed if -extract_xform_alpha was given,
	// so for the alpha channel the transform may be requested but not actually applied (reflected in the message below).
	const bool channel_is_alpha = (channel == 3);
	const bool xform_applied = (opts.m_extract_color_xform != cExtractXformNone) && (!channel_is_alpha || opts.m_extract_xform_alpha);
	if (xform_applied)
	{
		for (uint32_t y = 0; y < rh; y++)
			for (uint32_t x = 0; x < rw; x++)
				out_img(x, y)[channel] = apply_extract_xform_u8(out_img(x, y)[channel], opts.m_extract_color_xform);
	}

	if (!save_png(opts.m_extract_filename.c_str(), out_img, cImageSaveGrayscale, channel))
	{
		error_printf("Failed writing file %s\n", opts.m_extract_filename.c_str());
		return false;
	}

	printf("Wrote channel %c of region (%u,%u) %ux%u as grayscale to \"%s\"%s\n",
		"RGBA"[channel], rx, ry, rw, rh, opts.m_extract_filename.c_str(), xform_applied ? extract_xform_desc(opts.m_extract_color_xform) : "");
	return true;
}

static bool extract_swizzle_mode(command_line_params& opts)
{
	if (opts.m_input_filenames.size() != 1)
	{
		error_printf("Must specify one image filename using -file\n");
		return false;
	}

	if (!check_output_not_input(opts.m_extract_filename, opts.m_input_filenames))
		return false;

	image img;
	if (!load_image(opts.m_input_filenames[0].c_str(), img))
	{
		error_printf("Failed loading image from file \"%s\"!\n", opts.m_input_filenames[0].c_str());
		return false;
	}

	const uint32_t width = img.get_width(), height = img.get_height();
	printf("Loaded \"%s\", %ux%u, has alpha: %u\n", opts.m_input_filenames[0].c_str(), width, height, img.has_alpha());

	uint32_t rx, ry, rw, rh;
	if (!resolve_extract_region(opts, width, height, rx, ry, rw, rh))
		return false;

	// Build the per-output-channel source map: listed channels are swizzled, the rest pass through unchanged (identity).
	uint32_t src_chan[4] = { 0, 1, 2, 3 };
	for (int i = 0; i < opts.m_extract_swizzle_count; i++)
		src_chan[i] = (uint32_t)opts.m_extract_swizzle[i];

	image out_img(rw, rh);
	for (uint32_t y = 0; y < rh; y++)
	{
		for (uint32_t x = 0; x < rw; x++)
		{
			const color_rgba& s = img(rx + x, ry + y);
			color_rgba& d = out_img(x, y);
			for (uint32_t c = 0; c < 4; c++)
				d[c] = s[src_chan[c]];
		}
	}

	// Optional sRGB<->linear transform: RGB always, alpha only with -extract_xform_alpha.
	apply_extract_xform_image(out_img, opts.m_extract_color_xform, opts.m_extract_xform_alpha);

	if (!save_png(opts.m_extract_filename.c_str(), out_img))
	{
		error_printf("Failed writing file %s\n", opts.m_extract_filename.c_str());
		return false;
	}

	printf("Wrote swizzle R<-%c G<-%c B<-%c A<-%c of region (%u,%u) %ux%u to \"%s\"%s\n",
		"RGBA"[src_chan[0]], "RGBA"[src_chan[1]], "RGBA"[src_chan[2]], "RGBA"[src_chan[3]],
		rx, ry, rw, rh, opts.m_extract_filename.c_str(), extract_xform_desc(opts.m_extract_color_xform));
	return true;
}

static bool extract_region_mode(command_line_params& opts)
{
	if (opts.m_input_filenames.size() != 1)
	{
		error_printf("Must specify one image filename using -file\n");
		return false;
	}

	if (!check_output_not_input(opts.m_extract_filename, opts.m_input_filenames))
		return false;

	image img;
	if (!load_image(opts.m_input_filenames[0].c_str(), img))
	{
		error_printf("Failed loading image from file \"%s\"!\n", opts.m_input_filenames[0].c_str());
		return false;
	}

	const uint32_t width = img.get_width(), height = img.get_height();
	printf("Loaded \"%s\", %ux%u, has alpha: %u\n", opts.m_input_filenames[0].c_str(), width, height, img.has_alpha());

	uint32_t rx, ry, rw, rh;
	if (!resolve_extract_region(opts, width, height, rx, ry, rw, rh))
		return false;

	image out_img(rw, rh);
	for (uint32_t y = 0; y < rh; y++)
		for (uint32_t x = 0; x < rw; x++)
			out_img(x, y) = img(rx + x, ry + y);

	// Optional sRGB<->linear transform: RGB always, alpha only with -extract_xform_alpha.
	apply_extract_xform_image(out_img, opts.m_extract_color_xform, opts.m_extract_xform_alpha);

	if (!save_png(opts.m_extract_filename.c_str(), out_img))
	{
		error_printf("Failed writing file %s\n", opts.m_extract_filename.c_str());
		return false;
	}

	printf("Wrote region (%u,%u) %ux%u to \"%s\"%s\n", rx, ry, rw, rh, opts.m_extract_filename.c_str(), extract_xform_desc(opts.m_extract_color_xform));
	return true;
}

static bool tonemap_image_mode(command_line_params& opts)
{
	if (opts.m_input_filenames.size() != 1)
	{
		error_printf("Must specify one LDR image filename using -file\n");
		return false;
	}

	std::string output_filename;
	string_get_filename(opts.m_input_filenames[0].c_str(), output_filename);
	string_remove_extension(output_filename);
	if (!output_filename.size())
		output_filename = "tonemapped";

	if (opts.m_output_path.size())
		string_combine_path(output_filename, opts.m_output_path.c_str(), output_filename.c_str());

	const char* pBasename = output_filename.c_str();

	// Never overwrite the input with one of the output PNG's (named below).
	{
		basisu::vector<std::string> out_filenames;
		out_filenames.push_back(string_format("%s_linear_clamped_to_srgb.png", pBasename));
		out_filenames.push_back(string_format("%s_linear_clamped.png", pBasename));
		out_filenames.push_back(string_format("%s_compressive_tonemapped.png", pBasename));
		for (int e = -6; e <= 6; e++)
			out_filenames.push_back(string_format("%s_reinhard_tonemapped_scale_%f.png", pBasename, powf(2.0f, (float)e)));

		for (size_t i = 0; i < out_filenames.size(); i++)
			if (!check_output_not_input(out_filenames[i], opts.m_input_filenames))
				return false;
	}

	imagef hdr_img;
	if (!load_image_hdr(opts.m_input_filenames[0].c_str(), hdr_img, opts.m_comp_params.m_ldr_hdr_upconversion_srgb_to_linear))
	{
		error_printf("Failed loading LDR image from file \"%s\"!\n", opts.m_input_filenames[0].c_str());
		return false;
	}

	hdr_img.clean_astc_hdr_pixels(1e+30f);

	const uint32_t width = hdr_img.get_width(), height = hdr_img.get_height();

	printf("Loaded \"%s\", %ux%u\n", opts.m_input_filenames[0].c_str(), width, height);

	image srgb_img(width, height);
	image lin_img(width, height);

	for (uint32_t y = 0; y < height; y++)
	{
		for (uint32_t x = 0; x < width; x++)
		{
			vec4F p(hdr_img(x, y));

			p[0] = clamp(p[0], 0.0f, 1.0f);
			p[1] = clamp(p[1], 0.0f, 1.0f);
			p[2] = clamp(p[2], 0.0f, 1.0f);
						
			{
				int rc = (int)std::round(linear_to_srgb(p[0]) * 255.0f);
				int gc = (int)std::round(linear_to_srgb(p[1]) * 255.0f);
				int bc = (int)std::round(linear_to_srgb(p[2]) * 255.0f);

				srgb_img.set_clipped(x, y, color_rgba(rc, gc, bc, 255));
			}

			{
				int rc = (int)std::round(p[0] * 255.0f);
				int gc = (int)std::round(p[1] * 255.0f);
				int bc = (int)std::round(p[2] * 255.0f);

				lin_img.set_clipped(x, y, color_rgba(rc, gc, bc, 255));
			}
		}
	}

	{
		const std::string filename(string_format("%s_linear_clamped_to_srgb.png", pBasename));
		if (!save_png(filename.c_str(), srgb_img))
		{
			error_printf("Failed writing file %s\n", filename.c_str());
			return false;
		}
		printf("Wrote .PNG file %s\n", filename.c_str());
	}

	{
		const std::string filename(string_format("%s_linear_clamped.png", pBasename));
		if (!save_png(filename.c_str(), lin_img))
		{
			error_printf("Failed writing file %s\n", filename.c_str());
			return false;
		}
		printf("Wrote .PNG file %s\n", filename.c_str());
	}

	{
		const std::string filename(string_format("%s_compressive_tonemapped.png", pBasename));
		image compressive_tonemapped_img;

		bool status = tonemap_image_compressive(compressive_tonemapped_img, hdr_img);
		if (!status)
		{
			error_printf("tonemap_image_compressive() failed (invalid half-float input)\n");
		}
		else
		{
			if (!save_png(filename.c_str(), compressive_tonemapped_img))
			{
				error_printf("Failed writing file %s\n", filename.c_str());
				return false;
			}
			printf("Wrote .PNG file %s\n", filename.c_str());
		}
	}

	image tonemapped_img;

	for (int e = -6; e <= 6; e++)
	{
		const float scale = powf(2.0f, (float)e);
				
		tonemap_image_reinhard(tonemapped_img, hdr_img, scale, opts.m_tonemap_dither_flag);

		std::string filename(string_format("%s_reinhard_tonemapped_scale_%f.png", pBasename, scale));
		if (!save_png(filename.c_str(), tonemapped_img, cImageSaveIgnoreAlpha))
		{
			error_printf("Failed writing file %s\n", filename.c_str());
			return false;
		}
		printf("Wrote .PNG file %s\n", filename.c_str());
	}

	return true;
}

static bool bench_mode(command_line_params& opts)
{
	BASISU_NOTE_UNUSED(opts);
	error_printf("Unsupported\n");
	return false;
}

// Returns false (with an error) if the file can't be read or compressed. An empty file is 0 bytes compressed.
static bool compute_miniz_compressed_size(const char* pFilename, uint32_t &orig_size, uint32_t &comp_size)
{
	orig_size = 0;
	comp_size = 0;

	uint8_vec buf;
	if (!read_file_to_vec(pFilename, buf))
	{
		error_printf("Failed reading file \"%s\"\n", pFilename);
		return false;
	}

	if (!buf.size())
		return true;

	if (buf.size() > UINT32_MAX)
	{
		error_printf("compute_miniz_compressed_size: File \"%s\" too large!\n", pFilename);
		return false;
	}

	orig_size = buf.size_u32();

	size_t comp_size_t = 0;
	void* pComp_data = tdefl_compress_mem_to_heap(&buf[0], buf.size(), &comp_size_t, TDEFL_MAX_PROBES_MASK);// TDEFL_DEFAULT_MAX_PROBES);
	if (!pComp_data)
	{
		error_printf("compute_miniz_compressed_size: compression of \"%s\" failed\n", pFilename);
		return false;
	}

	mz_free(pComp_data);

	comp_size = (uint32_t)comp_size_t;
	return true;
}

static bool compsize_mode(command_line_params& opts)
{
	if (opts.m_input_filenames.size() != 1)
	{
		error_printf("Must specify a filename using -file\n");
		return false;
	}

	uint32_t orig_size, comp_size;
	if (!compute_miniz_compressed_size(opts.m_input_filenames[0].c_str(), orig_size, comp_size))
		return false;
	printf("Original file size: %u bytes\n", orig_size);
	printf("miniz compressed size: %u bytes\n", comp_size);

	return true;
}

const struct etc1s_uastc_4x4_ldr_test_file
{
	const char* m_pFilename;
	uint32_t m_etc1s_size;
	float m_etc1s_psnr;
	float m_uastc_psnr;
	
	uint32_t m_etc1s_128_size;
    float m_etc1s_128_psnr;
} g_etc1s_uastc_4x4_ldr_test_files[] = 
{
	{ "black_1x1.png", 220, 100.0f, 100.0f, 220, 100.0f },
	{ "kodim01.png", 31003, 27.40f, 44.14f, 58385, 30.356064f },
	{ "kodim02.png", 28560, 32.20f, 41.06f, 51442, 34.713940f },
	{ "kodim03.png", 23442, 32.57f, 44.87f, 49548, 36.709675f },
	{ "kodim04.png", 28287, 31.76f, 43.02f, 57034, 34.864861f },
	{ "kodim05.png", 32677, 25.94f, 40.28f, 65742, 29.935091f },
	{ "kodim06.png", 27367, 28.66f, 44.57f, 54994, 32.294220f },
	{ "kodim07.png", 26649, 31.51f, 43.94f, 53374, 35.576595f },
	{ "kodim08.png", 31164, 25.28f, 41.15f, 63516, 29.509914f },
	{ "kodim09.png", 24808, 32.05f, 45.85f, 51402, 35.985966f },
	{ "kodim10.png", 27278, 32.20f, 45.77f, 54322, 36.395000f },
	{ "kodim11.png", 26610, 29.22f, 43.68f, 55526, 33.468971f },
	{ "kodim12.png", 25133, 32.96f, 46.77f, 51503, 36.722233f },
	{ "kodim13.png", 31635, 24.25f, 41.25f, 62660, 27.588623f },
	{ "kodim14.png", 31193, 27.81f, 39.65f, 62897, 31.206463f },
	{ "kodim15.png", 25559, 31.26f, 42.87f, 53424, 35.026314f },
	{ "kodim16.png", 26925, 32.21f, 47.78f, 51354, 35.555458f },
	{ "kodim17.png", 29365, 31.40f, 45.66f, 55675, 35.909283f },
	{ "kodim18.png", 30960, 27.46f, 41.54f, 62388, 31.348171f },
	{ "kodim19.png", 27920, 29.69f, 44.95f, 55098, 33.613987f },
	{ "kodim20.png", 21135, 31.30f, 45.31f, 47160, 35.759407f },
	{ "kodim21.png", 25974, 28.53f, 44.45f, 54799, 32.415817f },
	{ "kodim22.png", 29111, 29.85f, 42.63f, 60994, 33.495415f },
	{ "kodim23.png", 23825, 31.69f, 45.11f, 53614, 36.223492f },
	{ "kodim24.png", 29644, 26.75f, 40.61f, 58909, 31.522869f },
	{ "white_1x1.png", 220, 100.0f, 100.0f, 220, 100.000000f },
	{ "wikipedia.png", 38992, 24.10f, 30.47f, 69608, 27.630802f },
	{ "alpha0.png", 807, 100.0f, 78.23f, 810, 100.000000f }
};

// Image loader regressions: each file must load with these dimensions and pixels (FNV-1a 32 of the RGBA bytes, alpha 255 for RGB sources,
// computed with zlib + PNG unfiltering, independent of basisu).
struct loader_test_file
{
	const char* m_pFilename;
	uint32_t m_width, m_height;
	uint32_t m_fnv1a_rgba;
};

static const loader_test_file g_loader_test_files[] =
{
	// A dynamic Huffman deflate block with one distance code of length 0 (literals only, valid per RFC 1951). Wuffs v0.4 alpha.12+4048
	// (and upstream main as of 4be865da) rejects it ("deflate: no Huffman codes"); accepted with google/wuffs PR #208 applied.
	{ "deflate_no_huffman_16x16.png", 16, 16, 0xAE4D9D78 },
};

static bool test_loader_regressions(const command_line_params& opts)
{
	for (const loader_test_file& f : g_loader_test_files)
	{
		std::string filename(opts.m_test_file_dir);
		if (filename.size())
		{
			filename.push_back('/');
		}
		filename += f.m_pFilename;

		image img;
		if (!load_png(filename.c_str(), img))
		{
			error_printf("Loader test: failed loading \"%s\"\n", filename.c_str());
			return false;
		}

		uint32_t h = 0x811C9DC5;
		for (uint32_t i = 0; i < img.get_total_pixels(); i++)
			for (uint32_t c = 0; c < 4; c++)
				h = (h ^ img.get_ptr()[i].m_comps[c]) * 0x01000193;

		if ((img.get_width() != f.m_width) || (img.get_height() != f.m_height) || (h != f.m_fnv1a_rgba))
		{
			error_printf("Loader test: \"%s\" loaded as %ux%u pixels hash 0x%08X, expected %ux%u 0x%08X\n", filename.c_str(),
				img.get_width(), img.get_height(), h, f.m_width, f.m_height, f.m_fnv1a_rgba);
			return false;
		}

		printf("Loader test: \"%s\" OK\n", filename.c_str());
	}

	return true;
}

// Hand-made ETC2 RGB blocks covering every mode on its own (see the comments in the .inl), generated and cross-checked against
// reference ETC2 decoders. Checks unpack_etc2_rgb() (also from a misaligned buffer), the unpack_block() ETC2_RGB/ETC2_RGBA
// paths and gpu_image::unpack() bit-exactly, that unpack_etc1() agrees on the ETC1-mode blocks, and that plain ETC1 still rejects
// the T/H/planar (differential overflow) blocks.
#include "basisu_tool_etc2_test.inl"

static bool test_etc2_rgb_decoder()
{
	uint32_t failures = 0, mode_counts[5] = { };
	const uint32_t num_blocks = (uint32_t)std::size(g_etc2_rgb_test_blocks);

	for (uint32_t block_index = 0; block_index < num_blocks; block_index++)
	{
		const etc2_rgb_test_block& t = g_etc2_rgb_test_blocks[block_index];
		if (t.m_mode < 5)
			mode_counts[t.m_mode]++;
		else
		{
			error_printf("ETC2 RGB decoder test FAILED: block %u (%s) has an invalid mode %u\n", block_index, t.m_pDesc, (uint32_t)t.m_mode);
			failures++;
			continue;
		}

		color_rgba pixels[4][16];
		for (uint32_t k = 0; k < 4; k++)
			for (uint32_t i = 0; i < 16; i++)
				pixels[k][i].set((int)k * 60, 7, 11, 13);

		// unpack_etc2_rgb() directly, and from a misaligned copy of the block.
		bool status = unpack_etc2_rgb(t.m_block, pixels[0]);

		uint8_t misaligned[1 + 8];
		misaligned[0] = 0xCD;
		memcpy(misaligned + 1, t.m_block, 8);
		status = unpack_etc2_rgb(misaligned + 1, pixels[3]) && status;

		// unpack_block() with ETC2_RGB.
		status = unpack_block(texture_format::cETC2_RGB, t.m_block, pixels[1], false) && status;

		// unpack_block() with ETC2_RGBA: an EAC alpha block (varied per test block) followed by the color block.
		uint8_t rgba_block[16] = { (uint8_t)(block_index * 37), (uint8_t)(((block_index % 15) + 1) << 4 | (block_index & 15)),
			(uint8_t)(block_index * 11), 0x34, (uint8_t)(block_index * 5), 0x78, 0x9A, (uint8_t)(255 - block_index) };
		memcpy(rgba_block + 8, t.m_block, 8);
		status = unpack_block(texture_format::cETC2_RGBA, rgba_block, pixels[2], false) && status;

		color_rgba alpha_only[16];
		for (uint32_t i = 0; i < 16; i++)
			alpha_only[i].set(0, 0, 0, 0);
		unpack_etc2_eac(rgba_block, alpha_only);

		bool match = status;
		for (uint32_t k = 0; k < 4; k++)
		{
			for (uint32_t i = 0; i < 16; i++)
			{
				const color_rgba& c = pixels[k][i];
				if ((c.r != t.m_rgb[i * 3 + 0]) || (c.g != t.m_rgb[i * 3 + 1]) || (c.b != t.m_rgb[i * 3 + 2]))
					match = false;
				if (c.a != ((k == 2) ? alpha_only[i].a : 255))
					match = false;
			}
		}

		// get_etc2_rgb_block_mode() (also misaligned) must name the block's mode, and is_etc1_compatible_block() be true for the ETC1 modes only.
		if ((get_etc2_rgb_block_mode(t.m_block) != (etc2_rgb_block_mode)t.m_mode) || (get_etc2_rgb_block_mode(misaligned + 1) != (etc2_rgb_block_mode)t.m_mode) ||
			(is_etc1_compatible_block(t.m_block) != (t.m_mode <= 1)))
			match = false;

		if (t.m_mode <= 1)
		{
			// The ETC1 modes must decode identically through unpack_etc1().
			color_rgba etc1_pixels[16];
			if (!unpack_etc1(*reinterpret_cast<const etc_block*>(t.m_block), etc1_pixels))
				match = false;
			else if (memcmp((const void*)etc1_pixels, (const void*)pixels[0], sizeof(etc1_pixels)) != 0)
				match = false;
		}
		else
		{
			// Plain ETC1 is unchanged: a differential block that overflows is invalid ETC1, and unpack_block(cETC1) still fails on it.
			color_rgba etc1_pixels[16];
			if (unpack_block(texture_format::cETC1, t.m_block, etc1_pixels, false))
				match = false;
		}

		if (!match)
		{
			error_printf("ETC2 RGB decoder test FAILED on block %02X%02X%02X%02X%02X%02X%02X%02X (%s)\n",
				t.m_block[0], t.m_block[1], t.m_block[2], t.m_block[3], t.m_block[4], t.m_block[5], t.m_block[6], t.m_block[7], t.m_pDesc);
			failures++;
		}
	}

	// gpu_image::unpack() on a 16x8 ETC2_RGB image (8 blocks) made of the first test block of each mode plus three others.
	{
		const uint32_t num_x = 4, num_y = 2;
		uint32_t picks[num_x * num_y];
		uint32_t n = 0;
		for (uint32_t m = 0; m < 5; m++)
			for (uint32_t i = 0; i < num_blocks; i++)
				if (g_etc2_rgb_test_blocks[i].m_mode == m) { picks[n++] = i; break; }
		while (n < num_x * num_y)
		{
			picks[n] = (n * 97 + 13) % num_blocks;
			n++;
		}

		gpu_image gi(texture_format::cETC2_RGB, num_x * 4, num_y * 4);
		for (uint32_t i = 0; i < num_x * num_y; i++)
			memcpy(gi.get_block_ptr(i % num_x, i / num_x), g_etc2_rgb_test_blocks[picks[i]].m_block, 8);

		image img;
		bool match = gi.unpack(img, false) && (img.get_width() == num_x * 4) && (img.get_height() == num_y * 4);
		for (uint32_t i = 0; match && (i < num_x * num_y); i++)
		{
			const etc2_rgb_test_block& t = g_etc2_rgb_test_blocks[picks[i]];
			for (uint32_t p = 0; p < 16; p++)
			{
				const color_rgba& c = img((i % num_x) * 4 + (p & 3), (i / num_x) * 4 + (p >> 2));
				if ((c.r != t.m_rgb[p * 3 + 0]) || (c.g != t.m_rgb[p * 3 + 1]) || (c.b != t.m_rgb[p * 3 + 2]) || (c.a != 255))
					match = false;
			}
		}
		if (!match)
		{
			error_printf("ETC2 RGB decoder test FAILED: gpu_image::unpack() of an ETC2_RGB image\n");
			failures++;
		}
	}

	// Every mode must have test blocks (a table that lost one would check nothing of it).
	for (uint32_t m = 0; m < 5; m++)
	{
		if (!mode_counts[m])
		{
			error_printf("ETC2 RGB decoder test FAILED: no test block of mode %u\n", m);
			failures++;
		}
	}

	printf("ETC2 RGB decoder test: %u blocks (individual %u, differential %u, T %u, H %u, planar %u), %u failures\n",
		num_blocks, mode_counts[0], mode_counts[1], mode_counts[2], mode_counts[3], mode_counts[4], failures);

	return failures == 0;
}

// The job pool size for the test and benchmark modes: all hardware threads by default, 1 with -no_multithreading, and at most
// -max_threads (the same rule as compress_mode()). The pool size includes the calling thread, so 1 = no extra threads.
static uint32_t test_num_threads(const command_line_params& opts)
{
	if (!opts.m_comp_params.m_multithreading)
		return 1;

	uint32_t n = get_num_hardware_threads();
	if (n < 1)
		n = 1;
	if (n > opts.m_max_threads)
		n = opts.m_max_threads;
	return n;
}

// basis_compress()/basis_compress2() with a job pool of test_num_threads(opts) threads (they always use every hardware thread with
// cFlagThreaded). Exactly one of pSource_images/pSource_images_hdr is non-null.
static void* test_basis_compress(const command_line_params& opts, basist::basis_tex_format mode,
	const basisu::vector<image>* pSource_images, const basisu::vector<imagef>* pSource_images_hdr,
	uint64_t flags_and_quality, float uastc_rdo_or_dct_quality, size_t* pSize, image_stats* pStats,
	int quality_level = -1, int effort_level = -1)
{
	basis_compress_extra_params extra;
	extra.m_num_threads = test_num_threads(opts);
	return basis_compress_internal(mode, pSource_images, pSource_images_hdr, flags_and_quality, uastc_rdo_or_dct_quality, pSize, pStats,
		quality_level, effort_level, nullptr, &extra);
}

// -test: plain ASTC LDR 6x6 with LRDO (the LZ-RDO stage), a 384x288 crop of kodim23.png (2 strips by the default strip rule; the seam pass runs only at effort 6+, so not here), sRGB, effort 2,
// KTX2 + Zstd. Runs the default cAuto pair (LRDO 0 uses full 2D ASTC LDR astcg; LRDO 40 uses astcg + LZ-RDO with full ASTC candidates, m_astc_lzrdo_full_cands
// on, so blocks outside the XUASTC LDR subset are legal), a cAuto LRDO 40 encode with m_astc_lzrdo_full_cands off (subset only), and a same-encoder cASTCF pair
// (isolating the LZ-RDO stage, 2.0 dB bound; astcf only makes subset blocks). Checks: smaller file; every LRDO 40 block valid (unpacks and repacks to
// itself, LDR, decodes in sRGB8 and LDR8, and is in the XUASTC LDR subset wherever full candidates can't occur); RGBA32 decode's RGB PSNR >= 30 dB and within bound;
// byte-identical files across thread counts. The count of cAuto LRDO 40 blocks outside the subset (by is_block_xuastc_ldr(), a lower bound) is printed for information.
// Without LRDO compiled in: LRDO 40 == LRDO 0.
// Returns the number of mismatches (0 = pass), or -1 on a setup failure.
static int test_astc_ldr_lz_rdo(const command_line_params& opts)
{
	printf("**** Testing plain ASTC LDR 6x6 LZ RDO (LRDO 0 and 40)\n");

	std::string filename(opts.m_test_file_dir);
	if (filename.size())
		filename.push_back('/');
	filename += "kodim23.png";

	image full_img;
	if ((!load_png(filename.c_str(), full_img)) || (full_img.get_width() < 384) || (full_img.get_height() < 288))
	{
		error_printf("Failed loading test image \"%s\" (or it's smaller than 384x288)\n", filename.c_str());
		return -1;
	}

	// The centre 384x288 crop: 64x48 blocks = 3072 > 2048, so the default strip rule gives 2 strips of 24 rows (no seam pass at effort 2)
	const uint32_t cw = 384, ch = 288;
	basisu::vector<image> source_images(1);
	source_images[0].resize(cw, ch);
	for (uint32_t y = 0; y < ch; y++)
		for (uint32_t x = 0; x < cw; x++)
			source_images[0](x, y) = full_img(x + (full_img.get_width() - cw) / 2, y + (full_img.get_height() - ch) / 2);
	const image& src = source_images[0];
	const uint32_t bw = 6, bh = 6, effort = 2;

	auto encode = [&](uint32_t lrdo, uint32_t num_threads, xuastc_ldr_astc_comp_selection comp_sel, uint8_vec& out, bool full_cands = true) -> bool
	{
		out.clear();
		job_pool jp(num_threads);
		basis_compressor_params params;
		params.set_format_mode(basist::basis_tex_format::cASTC_LDR_6x6);
		params.m_source_images = source_images;
		params.set_srgb_options(true);
		params.set_ldr_srgb_channel_weights(true);
		params.m_create_ktx2_file = true;
		params.m_ktx2_uastc_supercompression = basist::KTX2_SS_ZSTANDARD;
		params.m_write_output_basis_or_ktx2_files = false;
		params.m_status_output = false;
		params.m_compute_stats = false;
		params.m_multithreading = (num_threads > 1);
		params.m_pJob_pool = &jp;
		params.m_xuastc_ldr_effort_level = (int)effort;
		params.m_lrdo_level = (int)lrdo;
		params.m_xuastc_ldr_astc_comp_selection = (int)comp_sel;
		params.m_astc_lzrdo_full_cands = full_cands;

		basis_compressor comp;
		if (!comp.init(params))
			return false;
		if (comp.process() != basis_compressor::cECSuccess)
			return false;
		out = comp.get_output_ktx2_file();
		return !out.empty();
	};

	// The file's blocks (the ASTC 6x6 passthrough) and RGBA32 decode
	auto decode = [&](const uint8_vec& f, uint8_vec& blocks, image& rgba) -> bool
	{
		basist::ktx2_transcoder dec;
		if ((!dec.init(f.data(), f.size_u32())) || (!dec.start_transcoding()))
			return false;
		const uint32_t nbx = (src.get_width() + bw - 1) / bw, nby = (src.get_height() + bh - 1) / bh;
		blocks.resize((size_t)nbx * nby * 16);
		rgba.resize(src.get_width(), src.get_height());
		return (dec.transcode_image_level(0, 0, 0, blocks.data(), nbx * nby, basist::transcoder_texture_format::cTFASTC_LDR_6x6_RGBA)) &&
			(dec.transcode_image_level(0, 0, 0, rgba.get_ptr(), src.get_total_pixels(), basist::transcoder_texture_format::cTFRGBA32, 0, src.get_width(), src.get_height()));
	};

	auto psnr_rgb = [&](const image& d) -> double
	{
		double se = 0;
		for (uint32_t y = 0; y < src.get_height(); y++)
			for (uint32_t x = 0; x < src.get_width(); x++)
				for (uint32_t c = 0; c < 3; c++)
				{
					const double e = (double)src(x, y)[c] - (double)d(x, y)[c];
					se += e * e;
				}
		const double mse = se / ((double)src.get_total_pixels() * 3.0);
		return (mse <= 0.0) ? 100.0 : 10.0 * log10(255.0 * 255.0 / mse);
	};

	const uint32_t num_threads = test_num_threads(opts);
	// Compare multi-threaded vs 1-thread output when threading is enabled; when num_threads == 1 (-no_multithreading, -max_threads 1, or ST WASI), never spawn threads.
	const uint32_t other_threads = 1;
	uint8_vec f0, f40, f40_1;
	if ((!encode(0, num_threads, xuastc_ldr_astc_comp_selection::cAuto, f0)) ||
		(!encode(40, num_threads, xuastc_ldr_astc_comp_selection::cAuto, f40)) ||
		((other_threads != num_threads) && (!encode(40, other_threads, xuastc_ldr_astc_comp_selection::cAuto, f40_1))))
	{
		error_printf("basis_compressor failed (cAuto)!\n");
		return -1;
	}

	uint8_vec b0, b40;
	image d0, d40;
	if ((!decode(f0, b0, d0)) || (!decode(f40, b40, d40)))
	{
		error_printf("Plain ASTC LZ RDO: transcoding failed\n");
		return -1;
	}

	int mismatches = 0;
	if (!astc_ldr::is_xuastc_ldr_rdo_supported())
	{
		printf("Plain ASTC LZ RDO: LRDO isn't compiled in, so LRDO 40 must give the LRDO 0 file\n");
		if (f40 != f0)
		{
			error_printf("Mismatch: plain ASTC 6x6: LRDO isn't compiled in, but LRDO 40 changed the file\n");
			mismatches++;
		}
		return mismatches;
	}

	auto check_pair = [&](const char* pTag, const uint8_vec& pf0, const uint8_vec& pf40, const uint8_vec& pb0, const uint8_vec& pb40,
		const image& pd0, const image& pd40, double max_drop_db, bool require_subset)
	{
		// require_subset: the XUASTC LDR subset is required only where full ASTC candidates can't occur (astcf, or m_astc_lzrdo_full_cands off);
		// otherwise any valid standard ASTC LDR block is legal, and the blocks outside the subset are only counted (is_block_xuastc_ldr(): a lower bound).
		uint32_t bad = 0, non_subset = 0;
		for (size_t i = 0; i < pb40.size() / 16; i++)
		{
			astc_helpers::log_astc_block lb;
			astc_helpers::astc_block pb;
			bool ok = (astc_helpers::unpack_block(&pb40[i * 16], lb, bw, bh)) && (astc_helpers::pack_astc_block(pb, lb)) && (memcmp(&pb, &pb40[i * 16], 16) == 0) &&
				(!lb.m_error_flag) && (!lb.m_solid_color_flag_hdr);
			if ((ok) && (!astc_helpers::is_block_xuastc_ldr(lb)))
			{
				non_subset++;
				if (require_subset)
					ok = false;
			}
			if ((ok) && (!lb.m_solid_color_flag_ldr))
				for (uint32_t p = 0; p < lb.m_num_partitions; p++)
					ok = ok && astc_helpers::is_cem_ldr(lb.m_color_endpoint_modes[p]);
			uint8_t pixels[astc_helpers::MAX_BLOCK_PIXELS * 4];
			ok = ok && (astc_helpers::decode_block(lb, pixels, bw, bh, astc_helpers::cDecodeModeSRGB8)) && (astc_helpers::decode_block(lb, pixels, bw, bh, astc_helpers::cDecodeModeLDR8));
			if (!ok)
				bad++;
		}

		const double p0 = psnr_rgb(pd0), p40 = psnr_rgb(pd40);
		fmt_printf("Plain ASTC 6x6 LZ RDO ({}): LRDO 0: {} bytes, RGB PSNR {3.3} dB; LRDO 40: {} bytes, RGB PSNR {3.3} dB (drop {3.3} dB, bound {3.2}); {} invalid blocks; {} blocks outside the XUASTC LDR subset ({})\n",
			pTag, (uint32_t)pf0.size(), p0, (uint32_t)pf40.size(), p40, p0 - p40, max_drop_db, bad, non_subset, require_subset ? "not allowed" : "allowed");

		if (bad)
		{
			fmt_error_printf("Mismatch ({}): plain ASTC 6x6 LRDO 40: {} of {} blocks are invalid\n", pTag, bad, (uint32_t)(pb40.size() / 16));
			mismatches++;
		}
		if (pb40 == pb0)
		{
			fmt_error_printf("Mismatch ({}): plain ASTC 6x6: LRDO 40 didn't change the blocks\n", pTag);
			mismatches++;
		}
		if (pf40.size() >= pf0.size())
		{
			fmt_error_printf("Mismatch ({}): plain ASTC 6x6: LRDO 40 didn't make the file smaller ({} vs {} bytes)\n", pTag, (uint32_t)pf40.size(), (uint32_t)pf0.size());
			mismatches++;
		}
		if ((p40 < 30.0) || (p40 < p0 - max_drop_db))
		{
			fmt_error_printf("Mismatch ({}): plain ASTC 6x6 LRDO 40 RGB PSNR {3.3} dB (LRDO 0: {3.3} dB): below 30 dB or more than {3.2} dB lower\n", pTag, p40, p0, max_drop_db);
			mismatches++;
		}
	};

	// Default pair (cAuto): LRDO 0 uses full 2D ASTC LDR while LRDO 40 uses astcg + LZ-RDO with full ASTC candidates (blocks outside the XUASTC LDR subset allowed).
	check_pair("cAuto", f0, f40, b0, b40, d0, d40, 1.5, false);
	if ((other_threads != num_threads) && (f40_1 != f40))
	{
		fmt_error_printf("Mismatch: plain ASTC 6x6 LRDO 40: {} and {} threads give different files\n", num_threads, other_threads);
		mismatches++;
	}

	// cAuto with m_astc_lzrdo_full_cands off: subset astcg + LZ-RDO only (every block in the XUASTC LDR subset).
	{
		uint8_vec fn40, bn40;
		image dn40;
		if ((!encode(40, num_threads, xuastc_ldr_astc_comp_selection::cAuto, fn40, false)) || (!decode(fn40, bn40, dn40)))
		{
			error_printf("Plain ASTC LZ RDO (cAuto, full candidates off): encode or transcode failed\n");
			return -1;
		}
		check_pair("cAuto, full candidates off", f0, fn40, b0, bn40, d0, dn40, 2.0, true); // 2.0 dB like cASTCF (measured 1.456 dB, 2026-12-08; 1.193 dB after the 2026-12-09 effort retune)
	}

	// Same-encoder pair (cASTCF): both LRDO 0 and LRDO 40 use subset astcf (never full candidates): the LZ-RDO stage's own regression bound.
	// Measured 2026-12-08, MSVC x64: drop 0.506 dB before the no-deblocking seam rule, 1.528 dB after it; 1.299 dB after the 2026-12-09 effort retune.
	uint8_vec cf0, cf40, cb0, cb40;
	image cd0, cd40;
	if ((!encode(0, num_threads, xuastc_ldr_astc_comp_selection::cASTCF, cf0)) ||
		(!encode(40, num_threads, xuastc_ldr_astc_comp_selection::cASTCF, cf40)) ||
		(!decode(cf0, cb0, cd0)) || (!decode(cf40, cb40, cd40)))
	{
		error_printf("Plain ASTC LZ RDO (cASTCF): encode or transcode failed\n");
		return -1;
	}
	check_pair("cASTCF", cf0, cf40, cb0, cb40, cd0, cd40, 2.0, true); // re-baselined 2026-12-08 for the plain-ASTC LZ-RDO seam-off rule (owner OK); was 1.5

	return mismatches;
}

static bool test_psnr_metrics_sanity()
{
	const char* pActive_tag = basisu_metrics_engine_tag(1);
	printf("**** Validating RGB/RGBA PSNR metrics (oracle vs fastscalar vs active=%s) across 16 synthetic image pairs\n", pActive_tag);

	static const uint32_t s_dims[16][2] =
	{
		{  1,  1 }, {  7,  5 }, { 15, 13 }, { 17, 19 },
		{ 31, 29 }, { 32, 32 }, { 33, 17 }, { 47, 41 },
		{ 53, 37 }, { 63, 61 }, { 64, 64 }, { 65, 33 },
		{ 71, 59 }, { 83, 47 }, { 95, 67 }, { 97, 71 }
	};

	basisu::rand rng(0x50534E52u);

	for (uint32_t pair_idx = 0; pair_idx < 16; pair_idx++)
	{
		const uint32_t w = s_dims[pair_idx][0], h = s_dims[pair_idx][1];
		image img_a(w, h), img_b(w, h);

		const int max_delta = (pair_idx == 0) ? 0 : (pair_idx == 1) ? 2 : (pair_idx < 15) ? (int)(4 + pair_idx * 5) : 255;

		for (uint32_t y = 0; y < h; y++)
		{
			for (uint32_t x = 0; x < w; x++)
			{
				const uint32_t edge = (((x >> 2) ^ (y >> 2)) & 1u) ? 48u : 0u;
				const color_rgba ca(
					(uint8_t)(((x * 13u + y * 7u + edge + (rng.urand32() & 63u)) + pair_idx * 17u) & 255u),
					(uint8_t)(((x * 5u + y * 19u + (edge ^ 48u) + (rng.urand32() & 63u)) + pair_idx * 29u) & 255u),
					(uint8_t)(((x * 11u + y * 3u + (rng.urand32() & 127u)) + pair_idx * 43u) & 255u),
					(uint8_t)((pair_idx == 2) ? 255u : ((x * 9u + y * 15u + (rng.urand32() & 127u)) & 255u)));
				img_a(x, y) = ca;

				if (pair_idx == 0)
				{
					img_b(x, y) = ca;
				}
				else if (pair_idx == 15)
				{
					img_b(x, y).set(
						(uint8_t)(rng.urand32() & 255u),
						(uint8_t)(rng.urand32() & 255u),
						(uint8_t)(rng.urand32() & 255u),
						(uint8_t)(rng.urand32() & 255u));
				}
				else
				{
					color_rgba cb;
					for (uint32_t c = 0; c < 4; c++)
					{
						const int d = rng.irand(-max_delta, max_delta);
						cb[c] = (uint8_t)clamp<int>((int)ca[c] + d, 0, 255);
					}
					img_b(x, y) = cb;
				}
			}
		}

		image_metrics orc_rgb, orc_rgba;
		orc_rgb.calc(img_a, img_b, 0, 3);
		orc_rgba.calc(img_a, img_b, 0, 4);

		image_metrics sc_rgb, sc_rgba, act_rgb, act_rgba;
		ldr_image_metrics_all all_fast;
		if (!calc_ldr_image_metrics_fast_ex(img_a, img_b, 0, 3, true, false, sc_rgb, metrics_simd_backend::cScalar) ||
			!calc_ldr_image_metrics_fast_ex(img_a, img_b, 0, 4, true, false, sc_rgba, metrics_simd_backend::cScalar) ||
			!calc_ldr_image_metrics_fast(img_a, img_b, 0, 3, true, false, act_rgb) ||
			!calc_ldr_image_metrics_fast(img_a, img_b, 0, 4, true, false, act_rgba) ||
			!calc_ldr_image_metrics_all_fast(img_a, img_b, all_fast))
		{
			error_printf("test_psnr_metrics_sanity: fast metrics call failed on pair %u (%ux%u)\n", pair_idx, w, h);
			return false;
		}

		const bool rgb_ok =
			image_metrics_equal_bitwise(orc_rgb, sc_rgb) &&
			image_metrics_equal_bitwise(orc_rgb, act_rgb) &&
			image_metrics_equal_bitwise(orc_rgb, all_fast.m_rgb);
		const bool rgba_ok =
			image_metrics_equal_bitwise(orc_rgba, sc_rgba) &&
			image_metrics_equal_bitwise(orc_rgba, act_rgba) &&
			image_metrics_equal_bitwise(orc_rgba, all_fast.m_rgba);

		printf("  PSNR pair %2u (%2ux%2u): RGB=%.4f dB (orc=%.4f sc=%.4f %s=%.4f), RGBA=%.4f dB (orc=%.4f sc=%.4f %s=%.4f) [%s]\n",
			pair_idx, w, h,
			act_rgb.m_psnr, orc_rgb.m_psnr, sc_rgb.m_psnr, pActive_tag, act_rgb.m_psnr,
			act_rgba.m_psnr, orc_rgba.m_psnr, sc_rgba.m_psnr, pActive_tag, act_rgba.m_psnr,
			(rgb_ok && rgba_ok) ? "OK" : "MISMATCH");

		if (!rgb_ok || !rgba_ok)
		{
			error_printf("test_psnr_metrics_sanity FAILED on pair %u (%ux%u): rgb_ok=%u rgba_ok=%u\n"
				"  RGB : oracle=(psnr=%.17g rms=%.17g max=%g) fastscalar=(psnr=%.17g rms=%.17g max=%g) active[%s]=(psnr=%.17g rms=%.17g max=%g) all=(psnr=%.17g rms=%.17g max=%g)\n"
				"  RGBA: oracle=(psnr=%.17g rms=%.17g max=%g) fastscalar=(psnr=%.17g rms=%.17g max=%g) active[%s]=(psnr=%.17g rms=%.17g max=%g) all=(psnr=%.17g rms=%.17g max=%g)\n",
				pair_idx, w, h, (uint32_t)rgb_ok, (uint32_t)rgba_ok,
				orc_rgb.m_psnr, orc_rgb.m_rms, orc_rgb.m_max,
				sc_rgb.m_psnr, sc_rgb.m_rms, sc_rgb.m_max,
				pActive_tag, act_rgb.m_psnr, act_rgb.m_rms, act_rgb.m_max,
				all_fast.m_rgb.m_psnr, all_fast.m_rgb.m_rms, all_fast.m_rgb.m_max,
				orc_rgba.m_psnr, orc_rgba.m_rms, orc_rgba.m_max,
				sc_rgba.m_psnr, sc_rgba.m_rms, sc_rgba.m_max,
				pActive_tag, act_rgba.m_psnr, act_rgba.m_rms, act_rgba.m_max,
				all_fast.m_rgba.m_psnr, all_fast.m_rgba.m_rms, all_fast.m_rgba.m_max);
			return false;
		}
	}

	printf("**** RGB/RGBA PSNR metrics sanity validation PASSED (16/16 pairs exact: oracle == fastscalar == %s == fused_all)\n", pActive_tag);
	return true;
}

static bool test_mode_ldr(command_line_params& opts)
{
	uint32_t total_mismatches = 0;

	if (!test_psnr_metrics_sanity())
		return false;

	if (!test_loader_regressions(opts))
		return false;

	if (!test_etc2_rgb_decoder())
		return false;

	// TODO: Record min/max/avgs
	// TODO: Add another ETC1S quality level

	// Minor differences in how floating point code is optimized can result in slightly different generated files.
#ifdef USE_TIGHTER_TEST_TOLERANCES
	const float ETC1S_PSNR_THRESHOLD = .125f;
	const float UASTC_PSNR_THRESHOLD = .125f;
#else
	const float ETC1S_PSNR_THRESHOLD = .3f;
	const float UASTC_PSNR_THRESHOLD = .3f;
#endif
	const float ETC1S_FILESIZE_THRESHOLD = .045f;

	for (uint32_t i = 0; i < std::size(g_etc1s_uastc_4x4_ldr_test_files); i++)
	{
		const auto& test_file = g_etc1s_uastc_4x4_ldr_test_files[i];

		std::string filename(opts.m_test_file_dir);
		if (filename.size())
		{
			filename.push_back('/');
		}
		filename += std::string(test_file.m_pFilename);

		basisu::vector<image> source_images(1);

		image& source_image = source_images[0];
		if (!load_png(filename.c_str(), source_image))
		{
			error_printf("Failed loading test image \"%s\"\n", filename.c_str());
			return false;
		}

		printf("Loaded file \"%s\", dimensions %ux%u has alpha: %u\n", filename.c_str(), source_image.get_width(), source_image.get_height(), source_image.has_alpha());

		image_stats stats;

		uint32_t flags_and_quality;
		float uastc_rdo_quality = 0.0f;
		size_t data_size = 0;

		// Test ETC1S
		flags_and_quality = (opts.m_comp_params.m_multithreading ? cFlagThreaded : 0u) | cFlagPrintStats | cFlagPrintStatus;
		
		{
			printf("**** Testing ETC1S non-OpenCL level 1\n");

			// Level 1
			void* pData = test_basis_compress(opts, basist::basis_tex_format::cETC1S, &source_images, nullptr, flags_and_quality, uastc_rdo_quality, &data_size, &stats);
			if (!pData)
			{
				error_printf("basis_compress() failed!\n");
				return false;
			}
			basis_free_data(pData);

			printf("ETC1S level 1 Size: %u, PSNR: %f\n", (uint32_t)data_size, stats.m_basis_rgba_avg_psnr);

			float file_size_ratio = fabs((data_size / (float)test_file.m_etc1s_size) - 1.0f);
			if (file_size_ratio > ETC1S_FILESIZE_THRESHOLD)
			{
				error_printf("Expected ETC1S file size was %u, but got %u instead!\n", test_file.m_etc1s_size, (uint32_t)data_size);
				total_mismatches++;
			}

			if (fabs(stats.m_basis_rgba_avg_psnr - test_file.m_etc1s_psnr) > ETC1S_PSNR_THRESHOLD)
			{
				error_printf("Expected ETC1S RGBA Avg PSNR was %f, but got %f instead!\n", test_file.m_etc1s_psnr, stats.m_basis_rgba_avg_psnr);
				total_mismatches++;
			}
		}

		{
			printf("**** Testing ETC1S non-OpenCL level 128\n");

			// Test ETC1S level 128
			flags_and_quality |= 128;

			void* pData = test_basis_compress(opts, basist::basis_tex_format::cETC1S, &source_images, nullptr, flags_and_quality, uastc_rdo_quality, &data_size, &stats);
			if (!pData)
			{
				error_printf("basis_compress() failed!\n");
				return false;
			}
			basis_free_data(pData);

			printf("ETC1S level 128 Size: %u, PSNR: %f\n", (uint32_t)data_size, stats.m_basis_rgba_avg_psnr);

			float file_size_ratio = fabs((data_size / (float)test_file.m_etc1s_128_size) - 1.0f);
			if (file_size_ratio > ETC1S_FILESIZE_THRESHOLD)
			{
				error_printf("Expected ETC1S file size was %u, but got %u instead!\n", test_file.m_etc1s_128_size, (uint32_t)data_size);
				total_mismatches++;
			}

			if (fabs(stats.m_basis_rgba_avg_psnr - test_file.m_etc1s_128_psnr) > ETC1S_PSNR_THRESHOLD)
			{
				error_printf("Expected ETC1S RGBA Avg PSNR was %f, but got %f instead!\n", test_file.m_etc1s_128_psnr, stats.m_basis_rgba_avg_psnr);
				total_mismatches++;
			}
		}

		if (opencl_is_available())
		{
			printf("**** Testing ETC1S OpenCL level 1\n");

			// Test ETC1S OpenCL level 1
			flags_and_quality = (opts.m_comp_params.m_multithreading ? cFlagThreaded : 0u) | cFlagUseOpenCL | cFlagPrintStats | cFlagPrintStatus;

			void *pData = test_basis_compress(opts, basist::basis_tex_format::cETC1S, &source_images, nullptr, flags_and_quality, uastc_rdo_quality, &data_size, &stats);
			if (!pData)
			{
				error_printf("basis_compress() failed!\n");
				return false;
			}
			basis_free_data(pData);

			printf("ETC1S+OpenCL Size: %u, PSNR: %f\n", (uint32_t)data_size, stats.m_basis_rgba_avg_psnr);

			float file_size_ratio = fabs((data_size / (float)test_file.m_etc1s_size) - 1.0f);
			if (file_size_ratio > .04f)
			{
				error_printf("Expected ETC1S+OpenCL file size was %u, but got %u instead!\n", test_file.m_etc1s_size, (uint32_t)data_size);
				total_mismatches++;
			}

			if (test_file.m_etc1s_psnr == 100.0f)
			{
				// TODO
				if (stats.m_basis_rgba_avg_psnr < 69.0f)
				{
					error_printf("Expected ETC1S+OpenCL RGBA Avg PSNR was %f, but got %f instead!\n", test_file.m_etc1s_psnr, stats.m_basis_rgba_avg_psnr);
					total_mismatches++;
				}
			}
			else if (fabs(stats.m_basis_rgba_avg_psnr - test_file.m_etc1s_psnr) > .2f)
			{
				error_printf("Expected ETC1S+OpenCL RGBA Avg PSNR was %f, but got %f instead!\n", test_file.m_etc1s_psnr, stats.m_basis_rgba_avg_psnr);
				total_mismatches++;
			}
		}

		// Test UASTC
		{
			printf("**** Testing UASTC LDR 4x4\n");

			flags_and_quality = (opts.m_comp_params.m_multithreading ? cFlagThreaded : 0u) | cFlagPrintStats | cFlagPrintStatus;

			void* pData = test_basis_compress(opts, basist::basis_tex_format::cUASTC_LDR_4x4, &source_images, nullptr, flags_and_quality, uastc_rdo_quality, &data_size, &stats);
			if (!pData)
			{
				error_printf("basis_compress() failed!\n");
				return false;
			}
			basis_free_data(pData);

			printf("UASTC Size: %u, PSNR: %f\n", (uint32_t)data_size, stats.m_basis_rgba_avg_psnr);

			if (fabs(stats.m_basis_rgba_avg_psnr - test_file.m_uastc_psnr) > UASTC_PSNR_THRESHOLD)
			{
				error_printf("Expected UASTC RGBA Avg PSNR was %f, but got %f instead!\n", test_file.m_uastc_psnr, stats.m_basis_rgba_avg_psnr);
				total_mismatches++;
			}
		}
	}

	{
		const int lz_mismatches = test_astc_ldr_lz_rdo(opts);
		if (lz_mismatches < 0)
			return false;
		total_mismatches += (uint32_t)lz_mismatches;
	}

	printf("Total LDR mismatches: %u\n", total_mismatches);

	bool result = true;
	if (total_mismatches)
	{
		error_printf("LDR test FAILED\n");
		result = false;
	}
	else
	{
		printf("LDR test succeeded\n");
	}

	return result;
}

const uint32_t MAX_ASTC_HDR_4x4_TEST_LEVEL = 4;

struct hdr_test_file
{
	const char* m_pFilename;
	float m_level_psnr_astc[MAX_ASTC_HDR_4x4_TEST_LEVEL + 1];
	float m_level_psnr_bc6h[MAX_ASTC_HDR_4x4_TEST_LEVEL + 1];
};

static const hdr_test_file g_hdr_4x4_test_files[] =
{
	{ "black_1x1.png", { 1000.000000f,1000.000000f,1000.000000f,1000.000000f,1000.000000f }, { 1000.000000f,1000.000000f,1000.000000f,1000.000000f,1000.000000f } },
	{ "atrium.exr", { 38.630527f,39.037231f,39.561947f,39.604759f,40.181847f }, { 38.218285f,38.801189f,39.232151f,39.271103f,39.689102f } },
	{ "backyard.exr", { 39.930801f,39.894077f,40.001156f,40.020653f,40.233330f }, { 39.125782f,39.504299f,39.602329f,39.621807f,39.804798f } },
	{ "Desk.exr", { 23.786697f,24.840689f,25.399199f,25.476711f,26.183117f }, { 23.523026f,24.634579f,25.172062f,25.242109f,25.930155f } },
	{ "atrium.exr", { 38.630527f,39.037231f,39.561947f,39.604759f,40.181847f }, { 38.218285f,38.801189f,39.232151f,39.271103f,39.689102f } },
	{ "yucca.exr", { 33.830448f,34.716824f,34.941631f,35.032707f,35.377048f }, { 33.530876f,34.388000f,34.614750f,34.706139f,35.021336f } },
	{ "tough.png", { 30.077433f,32.829239f,33.760094f,35.076836f,38.015430f }, { 30.042871f,32.868286f,33.872608f,34.709766f,37.002869f } },
	{ "kodim03.png", { 44.012009f,44.699100f,44.914505f,45.099625f,45.585442f }, { 43.358746f,44.380592f,44.552963f,44.728668f,45.161995f } },
	{ "kodim18.png", { 40.636051f,40.661617f,40.807407f,40.855389f,41.059860f }, { 40.235321f,40.500309f,40.628899f,40.666466f,40.814095f } },
	{ "kodim23.png", { 43.154652f,43.808632f,44.074600f,44.188736f,44.576088f }, { 42.515514f,43.478119f,43.710693f,43.826859f,44.179974f } }
};

static const hdr_test_file g_hdr_6x6_test_files[] =
{
	{ "black_1x1.png", { 1000.000000f,1000.000000f,1000.000000f,1000.000000f,1000.000000f }, { 1000.000000f,1000.000000f,1000.000000f,1000.000000f,1000.000000f } },
	{ "atrium.exr", { 30.959572f,30.959572f,30.770338f,30.772770f,31.128767f }, { 30.882959f,30.882959f,30.612440f,30.598936f,30.895250f } },
	{ "backyard.exr", { 31.784214f,31.784214f,31.791901f,31.803551f,31.944782f }, { 31.591133f,31.591133f,31.597143f,31.591780f,31.732521f } },
	{ "Desk.exr", { 16.434078f,16.434078f,17.116821f,17.119164f,17.473869f }, { 16.378624f,16.378624f,16.720890f,16.720837f,16.989027f } },
	{ "atrium.exr", { 30.959572f,30.959572f,30.770338f,30.772770f,31.128767f }, { 30.882959f,30.882959f,30.612440f,30.598936f,30.895250f } },
	{ "yucca.exr", { 28.273916f,28.273916f,28.855904f,28.878124f,29.159794f }, { 27.989918f,27.989918f,28.310234f,28.293547f,28.570906f } },
	{ "tough.png", { 26.233910f,26.233910f,27.691349f,27.709543f,28.563215f }, { 25.678591f,25.678591f,26.385843f,26.392776f,26.868755f } },
	{ "kodim03.png", { 38.326469f,38.326469f,38.436966f,38.471195f,38.595867f }, { 37.782318f,37.782318f,37.837765f,37.847427f,37.938293f } },
	{ "kodim18.png", { 32.514179f,32.514179f,32.408348f,32.392838f,32.517056f }, { 32.434414f,32.434414f,32.321037f,32.299664f,32.424305f } },
	{ "kodim23.png", { 36.778912f,36.778912f,36.861130f,36.879044f,37.061916f }, { 36.433865f,36.433865f,36.466240f,36.460670f,36.623734f } },
};

static const hdr_test_file g_hdr_6x6i_test_files[] =
{
	{ "black_1x1.png", { 1000.000000f,1000.000000f,1000.000000f,1000.000000f,1000.000000f }, { 1000.000000f,1000.000000f,1000.000000f,1000.000000f,1000.000000f } },
	{ "atrium.exr", { 30.959572f,30.959572f,30.770338f,30.772770f,31.128767f }, { 30.882959f,30.882959f,30.612440f,30.598936f,30.895250f } },
	{ "backyard.exr", { 31.784214f,31.784214f,31.791901f,31.803551f,31.944782f }, { 31.591133f,31.591133f,31.597143f,31.591780f,31.732521f } },
	{ "Desk.exr", { 16.434078f,16.434078f,17.116821f,17.119164f,17.473869f }, { 16.378624f,16.378624f,16.720890f,16.720837f,16.989027f } },
	{ "atrium.exr", { 30.959572f,30.959572f,30.770338f,30.772770f,31.128767f }, { 30.882959f,30.882959f,30.612440f,30.598936f,30.895250f } },
	{ "yucca.exr", { 28.273916f,28.273916f,28.855904f,28.878124f,29.159794f }, { 27.989918f,27.989918f,28.310234f,28.293547f,28.570906f } },
	{ "tough.png", { 26.233910f,26.233910f,27.691349f,27.709543f,28.563215f }, { 25.678591f,25.678591f,26.385843f,26.392776f,26.868755f } },
	{ "kodim03.png", { 38.326469f,38.326469f,38.436966f,38.471195f,38.595867f }, { 37.782318f,37.782318f,37.837765f,37.847427f,37.938293f } },
	{ "kodim18.png", { 32.514179f,32.514179f,32.408348f,32.392838f,32.517056f }, { 32.434414f,32.434414f,32.321037f,32.299664f,32.424305f } },
	{ "kodim23.png", { 36.778912f,36.778912f,36.861130f,36.879044f,37.061916f }, { 36.433865f,36.433865f,36.466240f,36.460670f,36.623734f } },
};

static const hdr_test_file g_hdr_6x6i_l_test_files[] =
{
	{ "black_1x1.png", { 1000.000000f,1000.000000f,1000.000000f,1000.000000f,1000.000000f }, { 1000.000000f,1000.000000f,1000.000000f,1000.000000f,1000.000000f } },
	{ "atrium.exr", { 30.870792f,30.891232f,30.621367f,30.623915f,30.975077f }, { 30.792868f,30.800392f,30.463884f,30.454252f,30.764057f } },
	{ "backyard.exr", { 31.341709f,31.305914f,31.310831f,31.316299f,31.430468f }, { 31.179270f,31.146502f,31.150509f,31.140987f,31.252031f } },
	{ "Desk.exr", { 16.445023f,16.457247f,17.120258f,17.122082f,17.468046f }, { 16.382484f,16.391695f,16.726139f,16.725529f,16.985308f } },
	{ "atrium.exr", { 30.870792f,30.891232f,30.621367f,30.623915f,30.975077f }, { 30.792868f,30.800392f,30.463884f,30.454252f,30.764057f } },
	{ "yucca.exr", { 28.193764f,28.203444f,28.750029f,28.770260f,29.046646f }, { 27.918747f,27.925451f,28.228069f,28.217707f,28.486164f } },
	{ "tough.png", { 25.630802f,25.532228f,27.172880f,27.189053f,28.139309f }, { 25.160349f,25.056414f,26.012842f,26.018627f,26.592100f } },
	{ "kodim03.png", { 36.871231f,36.667595f,36.741497f,36.806915f,36.872837f }, { 36.500050f,36.309052f,36.360775f,36.404907f,36.454163f } },
	{ "kodim18.png", { 32.275890f,32.219872f,32.162785f,32.163559f,32.268921f }, { 32.201065f,32.143383f,32.078678f,32.073696f,32.188496f } },
	{ "kodim23.png", { 35.954903f,35.869717f,35.914257f,35.956097f,36.107834f }, { 35.681644f,35.612144f,35.616695f,35.638779f,35.797539f } },
};

static bool test_mode_hdr(command_line_params& opts, basist::basis_tex_format tex_fmt, uint32_t num_test_files, const hdr_test_file *pTest_files, float lambda)
{
	BASISU_ASSUME(uastc_hdr_4x4_codec_options::cMaxLevel == 4);

	fmt_printf("test_mode_hdr: Testing basis_tex_format {}, lambda {}\n", (uint32_t)tex_fmt, lambda);

	uint32_t total_mismatches = 0;
					
#ifdef USE_TIGHTER_TEST_TOLERANCES
	// The PSNR's above were created with a MSVC compiled executable, x64. Hopefully this is not too low a threshold.
	const float PSNR_THRESHOLD = .125f;
#else
	// Minor differences in how floating point code is optimized can result in slightly different generated files.
	const float PSNR_THRESHOLD = .3f;
#endif
	
	double highest_delta = 0.0f;

	// TODO: This doesn't test all 6x6 levels, but that's fine for now.
	basisu::vector2D<float> astc_psnr(num_test_files, MAX_ASTC_HDR_4x4_TEST_LEVEL + 1);
	basisu::vector2D<float> bc6h_psnr(num_test_files, MAX_ASTC_HDR_4x4_TEST_LEVEL + 1);

	for (uint32_t i = 0; i < num_test_files; i++)
	{
		std::string filename(opts.m_test_file_dir);
		if (filename.size())
		{
			filename.push_back('/');
		}
		filename += std::string(pTest_files[i].m_pFilename);

		basisu::vector<imagef> source_imagesf(1);

		imagef& source_image = source_imagesf[0];
		if (!load_image_hdr(filename.c_str(), source_image))
		{
			error_printf("Failed loading test image \"%s\"\n", filename.c_str());
			return false;
		}

		printf("Loaded file \"%s\", dimensions %ux%u\n", filename.c_str(), source_image.get_width(), source_image.get_height());
				
		for (uint32_t uastc_hdr_level = 0; uastc_hdr_level <= MAX_ASTC_HDR_4x4_TEST_LEVEL; uastc_hdr_level++)
		{
			image_stats stats;

			uint32_t flags_and_quality;
			size_t data_size = 0;

			printf("**** Testing UASTC HDR Level %u\n", uastc_hdr_level);

			flags_and_quality = (opts.m_comp_params.m_multithreading ? cFlagThreaded : 0u);// | cFlagPrintStats | cFlagPrintStatus;
			flags_and_quality |= uastc_hdr_level;

			void* pData = test_basis_compress(opts, tex_fmt,
				nullptr, &source_imagesf, flags_and_quality, lambda, 
				&data_size, &stats);
			if (!pData)
			{
				error_printf("basis_compress() failed!\n");
				return false;
			}
			basis_free_data(pData);

			double delta1, delta2;

			printf("ASTC PSNR: %f (expected %f, delta %f), BC6H PSNR: %f (expected %f, delta %f)\n", 
				stats.m_basis_rgb_avg_astc_hdr_log2_psnr, pTest_files[i].m_level_psnr_astc[uastc_hdr_level], delta1 = fabs(stats.m_basis_rgb_avg_astc_hdr_log2_psnr - pTest_files[i].m_level_psnr_astc[uastc_hdr_level]),
				stats.m_basis_rgb_avg_bc6h_log2_psnr, pTest_files[i].m_level_psnr_bc6h[uastc_hdr_level], delta2 = fabs(stats.m_basis_rgb_avg_bc6h_log2_psnr - pTest_files[i].m_level_psnr_bc6h[uastc_hdr_level]));

			highest_delta = maximum(highest_delta, delta1);
			highest_delta = maximum(highest_delta, delta2);

			if (fabs(stats.m_basis_rgb_avg_astc_hdr_log2_psnr - pTest_files[i].m_level_psnr_astc[uastc_hdr_level]) > PSNR_THRESHOLD)
			{
				error_printf("Expected UASTC HDR RGB Avg PSNR was %f, but got %f instead!\n", pTest_files[i].m_level_psnr_astc[uastc_hdr_level], stats.m_basis_rgb_avg_astc_hdr_log2_psnr);
				total_mismatches++;
			}

			if (fabs(stats.m_basis_rgb_avg_bc6h_log2_psnr - pTest_files[i].m_level_psnr_bc6h[uastc_hdr_level]) > PSNR_THRESHOLD)
			{
				error_printf("Expected UASTC/ASTC->BC6H HDR RGB Avg PSNR was %f, but got %f instead!\n", pTest_files[i].m_level_psnr_bc6h[uastc_hdr_level], stats.m_basis_rgb_avg_bc6h_log2_psnr);
				total_mismatches++;
			}

			astc_psnr(i, uastc_hdr_level) = stats.m_basis_rgb_avg_astc_hdr_log2_psnr;
			bc6h_psnr(i, uastc_hdr_level) = stats.m_basis_rgb_avg_bc6h_log2_psnr;
		}
	}

	printf("Total HDR mismatches: %u\n", total_mismatches);
	printf("Highest delta: %f\n", highest_delta);

	bool result = true;
	if (total_mismatches)
	{
		error_printf("HDR test FAILED\n");
		result = false;
	}
	else
	{
		printf("HDR test succeeded\n");
	}

#if 0
	for (uint32_t i = 0; i < num_test_files; i++)
	{
		printf("{ \"%s\", { ", pTest_files[i].m_pFilename);
		for (uint32_t uastc_hdr_level = 0; uastc_hdr_level <= 4; uastc_hdr_level++)
			printf("%ff%c", astc_psnr(i, uastc_hdr_level), (uastc_hdr_level < 4) ? ',' : ' ');

		printf("}, { ");

		for (uint32_t uastc_hdr_level = 0; uastc_hdr_level <= 4; uastc_hdr_level++)
			printf("%ff%c", bc6h_psnr(i, uastc_hdr_level), (uastc_hdr_level < 4) ? ',' : ' ');
		printf("} },\n");
	} // i
#endif

	for (uint32_t uastc_hdr_level = 0; uastc_hdr_level <= MAX_ASTC_HDR_4x4_TEST_LEVEL; uastc_hdr_level++)
	{
		float tot_astc = 0.0f, tot_bc6h = 0.0f;
		for (uint32_t i = 0; i < num_test_files; i++)
		{
			tot_astc += astc_psnr(i, uastc_hdr_level);
			tot_bc6h += bc6h_psnr(i, uastc_hdr_level);
		}

		tot_astc /= (float)num_test_files;
		tot_bc6h /= (float)num_test_files;

		fmt_printf("Level: {}, Avg. ASTC PSNR: {}, Avg. BC6H PSNR: {}\n", uastc_hdr_level, tot_astc, tot_bc6h);
	}

	return result;
}

const uint32_t XUASTC_LDR_TEST_FILE_NUM_RUNS = 3;

struct xuastc_ldr_test_file
{
	const char* m_pFilename;

	struct test_run
	{
		float m_dct_q;
		uint32_t m_comp_size;
		float m_rgba_psnr;
	};

	test_run m_test_runs[XUASTC_LDR_TEST_FILE_NUM_RUNS];
};

xuastc_ldr_test_file g_xuastc_ldr_test_files_6x6[] =
{
	{ "black_1x1.png", { { 100.000000f, 142, 100.000000f },  { 75.000000f, 143, 100.000000f },  { 35.000000f, 143, 100.000000f } } },
	{ "kodim01.png", { { 100.000000f, 144822, 37.805317f },  { 75.000000f, 133735, 35.234283f },  { 35.000000f, 111137, 31.865080f } } },
	{ "kodim02.png", { { 100.000000f, 138450, 40.909214f },  { 75.000000f, 106180, 38.506638f },  { 35.000000f, 82803, 36.163162f } } },
	{ "kodim03.png", { { 100.000000f, 137043, 43.312046f },  { 75.000000f, 91718, 40.327438f },  { 35.000000f, 69891, 37.409458f } } },
	{ "kodim04.png", { { 100.000000f, 142153, 41.210346f },  { 75.000000f, 106057, 38.431843f },  { 35.000000f, 85209, 35.891186f } } },
	{ "kodim05.png", { { 100.000000f, 150996, 36.529732f },  { 75.000000f, 140957, 35.041588f },  { 35.000000f, 123763, 32.126553f } } },
	{ "kodim06.png", { { 100.000000f, 137978, 39.247528f },  { 75.000000f, 114573, 36.485100f },  { 35.000000f, 91973, 33.092464f } } },
	{ "kodim07.png", { { 100.000000f, 140572, 41.690708f },  { 75.000000f, 104023, 39.905636f },  { 35.000000f, 85235, 37.523720f } } },
	{ "kodim08.png", { { 100.000000f, 150384, 36.617165f },  { 75.000000f, 137510, 34.947952f },  { 35.000000f, 118879, 32.027798f } } },
	{ "kodim09.png", { { 100.000000f, 137606, 42.827850f },  { 75.000000f, 86940, 39.828251f },  { 35.000000f, 63719, 37.245144f } } },
	{ "kodim10.png", { { 100.000000f, 140701, 42.461258f },  { 75.000000f, 96313, 39.691132f },  { 35.000000f, 74925, 37.157555f } } },
	{ "kodim11.png", { { 100.000000f, 140752, 39.265583f },  { 75.000000f, 114377, 36.981224f },  { 35.000000f, 92418, 34.151756f } } },
	{ "kodim12.png", { { 100.000000f, 136575, 43.380291f },  { 75.000000f, 92477, 39.850349f },  { 35.000000f, 68732, 37.170372f } } },
	{ "kodim13.png", { { 100.000000f, 145141, 34.384945f },  { 75.000000f, 141832, 32.440533f },  { 35.000000f, 119988, 29.441633f } } },
	{ "kodim14.png", { { 100.000000f, 144922, 37.576721f },  { 75.000000f, 129626, 35.752155f },  { 35.000000f, 107251, 33.186047f } } },
	{ "kodim15.png", { { 100.000000f, 139492, 41.027222f },  { 75.000000f, 98089, 38.519409f },  { 35.000000f, 75523, 35.905075f } } },
	{ "kodim16.png", { { 100.000000f, 137184, 42.774193f },  { 75.000000f, 104072, 38.885567f },  { 35.000000f, 81159, 35.450726f } } },
	{ "kodim17.png", { { 100.000000f, 142739, 41.119862f },  { 75.000000f, 104007, 38.609383f },  { 35.000000f, 83274, 35.949795f } } },
	{ "kodim18.png", { { 100.000000f, 146886, 36.894680f },  { 75.000000f, 124626, 35.095551f },  { 35.000000f, 102050, 32.262951f } } },
	{ "kodim19.png", { { 100.000000f, 142218, 40.181152f },  { 75.000000f, 108887, 37.303673f },  { 35.000000f, 87083, 34.541641f } } },
	{ "kodim20.png", { { 100.000000f, 124723, 41.629345f },  { 75.000000f, 82370, 38.810963f },  { 35.000000f, 60038, 36.351116f } } },
	{ "kodim21.png", { { 100.000000f, 141441, 38.840199f },  { 75.000000f, 106100, 36.617626f },  { 35.000000f, 81469, 33.638512f } } },
	{ "kodim22.png", { { 100.000000f, 145356, 39.111610f },  { 75.000000f, 116706, 36.901093f },  { 35.000000f, 92465, 34.164959f } } },
	{ "kodim23.png", { { 100.000000f, 143761, 43.082802f },  { 75.000000f, 94453, 40.809292f },  { 35.000000f, 76591, 38.676254f } } },
	{ "kodim24.png", { { 100.000000f, 142398, 36.629402f },  { 75.000000f, 121734, 35.135242f },  { 35.000000f, 102869, 32.559071f } } },
	{ "white_1x1.png", { { 100.000000f, 142, 100.000000f },  { 75.000000f, 143, 100.000000f },  { 35.000000f, 143, 100.000000f } } },
	{ "wikipedia.png", { { 100.000000f, 192867, 32.997627f },  { 75.000000f, 175076, 32.893936f },  { 35.000000f, 170066, 31.984352f } } },
	//{ "alpha0.png", { { 100.000000f, 1389, 49.883366f },  { 75.000000f, 1385, 49.125038f },  { 35.000000f, 1479, 42.865246f } } } // alpha0.png is minor nightmare for testing XUASTC LDR because it's very sensitive to tiny FP differences
};

xuastc_ldr_test_file g_xuastc_ldr_test_files_4x4[] =
{
	{ "black_1x1.png", { { 100.000000f, 142, 100.000000f },  { 75.000000f, 143, 100.000000f },  { 35.000000f, 143, 100.000000f } } },
	{ "kodim01.png", { { 100.000000f, 315183, 47.088867f },  { 75.000000f, 270811, 38.568821f },  { 35.000000f, 228616, 34.270802f } } },
	{ "kodim02.png", { { 100.000000f, 300967, 47.530437f },  { 75.000000f, 205316, 41.043102f },  { 35.000000f, 166578, 38.300266f } } },
	{ "kodim03.png", { { 100.000000f, 291550, 49.928162f },  { 75.000000f, 177050, 42.810913f },  { 35.000000f, 136957, 39.513191f } } },
	{ "kodim04.png", { { 100.000000f, 308706, 47.489960f },  { 75.000000f, 207920, 40.850182f },  { 35.000000f, 170729, 37.973282f } } },
	{ "kodim05.png", { { 100.000000f, 327325, 44.080727f },  { 75.000000f, 279550, 39.142715f },  { 35.000000f, 243147, 34.508663f } } },
	{ "kodim06.png", { { 100.000000f, 300391, 47.023464f },  { 75.000000f, 230559, 39.874001f },  { 35.000000f, 188993, 35.651188f } } },
	{ "kodim07.png", { { 100.000000f, 305203, 48.190907f },  { 75.000000f, 203821, 43.065208f },  { 35.000000f, 165467, 39.655247f } } },
	{ "kodim08.png", { { 100.000000f, 326527, 44.397449f },  { 75.000000f, 278705, 39.055500f },  { 35.000000f, 239090, 34.537186f } } },
	{ "kodim09.png", { { 100.000000f, 301660, 49.258404f },  { 75.000000f, 176905, 42.185516f },  { 35.000000f, 128085, 39.284428f } } },
	{ "kodim10.png", { { 100.000000f, 306013, 48.929230f },  { 75.000000f, 187898, 42.174294f },  { 35.000000f, 145634, 39.101471f } } },
	{ "kodim11.png", { { 100.000000f, 303597, 46.845810f },  { 75.000000f, 224987, 40.357697f },  { 35.000000f, 185572, 36.544048f } } },
	{ "kodim12.png", { { 100.000000f, 297386, 50.165627f },  { 75.000000f, 181413, 42.184162f },  { 35.000000f, 139418, 39.352638f } } },
	{ "kodim13.png", { { 100.000000f, 319168, 43.281696f },  { 75.000000f, 292449, 36.940910f },  { 35.000000f, 252196, 31.931395f } } },
	{ "kodim14.png", { { 100.000000f, 315954, 44.748512f },  { 75.000000f, 256286, 39.208698f },  { 35.000000f, 218240, 35.592495f } } },
	{ "kodim15.png", { { 100.000000f, 298302, 47.662502f },  { 75.000000f, 194822, 41.220425f },  { 35.000000f, 152898, 38.056671f } } },
	{ "kodim16.png", { { 100.000000f, 297868, 49.887096f },  { 75.000000f, 206421, 41.500465f },  { 35.000000f, 166677, 38.007584f } } },
	{ "kodim17.png", { { 100.000000f, 309474, 48.226151f },  { 75.000000f, 201520, 41.541012f },  { 35.000000f, 164419, 38.285622f } } },
	{ "kodim18.png", { { 100.000000f, 320444, 43.854996f },  { 75.000000f, 249511, 38.681034f },  { 35.000000f, 209021, 34.727722f } } },
	{ "kodim19.png", { { 100.000000f, 310587, 47.215401f },  { 75.000000f, 219254, 40.232670f },  { 35.000000f, 179536, 36.960163f } } },
	{ "kodim20.png", { { 100.000000f, 262801, 48.858410f },  { 75.000000f, 160929, 41.793991f },  { 35.000000f, 120254, 38.614429f } } },
	{ "kodim21.png", { { 100.000000f, 308118, 46.974575f },  { 75.000000f, 213959, 40.080585f },  { 35.000000f, 166265, 35.936241f } } },
	{ "kodim22.png", { { 100.000000f, 316818, 45.689014f },  { 75.000000f, 230606, 39.832897f },  { 35.000000f, 189714, 36.570915f } } },
	{ "kodim23.png", { { 100.000000f, 305973, 49.094719f },  { 75.000000f, 183022, 43.324821f },  { 35.000000f, 145981, 40.555401f } } },
	{ "kodim24.png", { { 100.000000f, 307031, 44.285179f },  { 75.000000f, 239539, 39.583115f },  { 35.000000f, 203376, 35.182877f } } },
	{ "white_1x1.png", { { 100.000000f, 142, 100.000000f },  { 75.000000f, 143, 100.000000f },  { 35.000000f, 143, 100.000000f } } },
	{ "wikipedia.png", { { 100.000000f, 362332, 40.309002f },  { 75.000000f, 334690, 39.588726f },  { 35.000000f, 318398, 37.213520f } } },
};
xuastc_ldr_test_file g_xuastc_ldr_test_files_5x4[] =
{
	{ "black_1x1.png", { { 100.000000f, 142, 100.000000f },  { 75.000000f, 143, 100.000000f },  { 35.000000f, 143, 100.000000f } } },
	{ "kodim01.png", { { 100.000000f, 253178, 44.634125f },  { 75.000000f, 223720, 37.763771f },  { 35.000000f, 185529, 33.373871f } } },
	{ "kodim02.png", { { 100.000000f, 244034, 45.521713f },  { 75.000000f, 171557, 40.277489f },  { 35.000000f, 137333, 37.545040f } } },
	{ "kodim03.png", { { 100.000000f, 236816, 47.994953f },  { 75.000000f, 146523, 42.130543f },  { 35.000000f, 113332, 38.749008f } } },
	{ "kodim04.png", { { 100.000000f, 249054, 45.646965f },  { 75.000000f, 172109, 40.110493f },  { 35.000000f, 140359, 37.203068f } } },
	{ "kodim05.png", { { 100.000000f, 264774, 41.959984f },  { 75.000000f, 231000, 37.983124f },  { 35.000000f, 199757, 33.557495f } } },
	{ "kodim06.png", { { 100.000000f, 242709, 45.062733f },  { 75.000000f, 189210, 38.996754f },  { 35.000000f, 153637, 34.755714f } } },
	{ "kodim07.png", { { 100.000000f, 247284, 46.285320f },  { 75.000000f, 168344, 42.188301f },  { 35.000000f, 137106, 38.862015f } } },
	{ "kodim08.png", { { 100.000000f, 263840, 42.159454f },  { 75.000000f, 229898, 37.960972f },  { 35.000000f, 196238, 33.543571f } } },
	{ "kodim09.png", { { 100.000000f, 243516, 47.406731f },  { 75.000000f, 143575, 41.530163f },  { 35.000000f, 102838, 38.554520f } } },
	{ "kodim10.png", { { 100.000000f, 246979, 47.071091f },  { 75.000000f, 155291, 41.444344f },  { 35.000000f, 120062, 38.288742f } } },
	{ "kodim11.png", { { 100.000000f, 245866, 44.818836f },  { 75.000000f, 185461, 39.431313f },  { 35.000000f, 151731, 35.668007f } } },
	{ "kodim12.png", { { 100.000000f, 240365, 48.256168f },  { 75.000000f, 149173, 41.501209f },  { 35.000000f, 114023, 38.658142f } } },
	{ "kodim13.png", { { 100.000000f, 255041, 41.116318f },  { 75.000000f, 239796, 35.737873f },  { 35.000000f, 204142, 30.989157f } } },
	{ "kodim14.png", { { 100.000000f, 255473, 42.672604f },  { 75.000000f, 211129, 38.214863f },  { 35.000000f, 178119, 34.793617f } } },
	{ "kodim15.png", { { 100.000000f, 242256, 45.584702f },  { 75.000000f, 162061, 40.487873f },  { 35.000000f, 127032, 37.310116f } } },
	{ "kodim16.png", { { 100.000000f, 240726, 48.090179f },  { 75.000000f, 168930, 40.779629f },  { 35.000000f, 135444, 37.188248f } } },
	{ "kodim17.png", { { 100.000000f, 249569, 46.229122f },  { 75.000000f, 166340, 40.696556f },  { 35.000000f, 134367, 37.444427f } } },
	{ "kodim18.png", { { 100.000000f, 259420, 41.881611f },  { 75.000000f, 206599, 37.623192f },  { 35.000000f, 171192, 33.866859f } } },
	{ "kodim19.png", { { 100.000000f, 250850, 45.326130f },  { 75.000000f, 180623, 39.411274f },  { 35.000000f, 146708, 36.143929f } } },
	{ "kodim20.png", { { 100.000000f, 215420, 46.940636f },  { 75.000000f, 133202, 41.009720f },  { 35.000000f, 97653, 37.796291f } } },
	{ "kodim21.png", { { 100.000000f, 248338, 44.904034f },  { 75.000000f, 174636, 39.161892f },  { 35.000000f, 133852, 35.120785f } } },
	{ "kodim22.png", { { 100.000000f, 255892, 43.809906f },  { 75.000000f, 190678, 38.988480f },  { 35.000000f, 154988, 35.720779f } } },
	{ "kodim23.png", { { 100.000000f, 248720, 47.249561f },  { 75.000000f, 152089, 42.600460f },  { 35.000000f, 122300, 39.904251f } } },
	{ "kodim24.png", { { 100.000000f, 248354, 42.026047f },  { 75.000000f, 199200, 38.368095f },  { 35.000000f, 167484, 34.299561f } } },
	{ "white_1x1.png", { { 100.000000f, 142, 100.000000f },  { 75.000000f, 143, 100.000000f },  { 35.000000f, 143, 100.000000f } } },
	{ "wikipedia.png", { { 100.000000f, 312961, 37.812275f },  { 75.000000f, 284885, 37.332611f },  { 35.000000f, 272033, 35.578259f } } },
};
xuastc_ldr_test_file g_xuastc_ldr_test_files_8x8[] =
{
	{ "black_1x1.png", { { 100.000000f, 142, 100.000000f },  { 75.000000f, 143, 100.000000f },  { 35.000000f, 165, 100.000000f } } },
	{ "kodim01.png", { { 100.000000f, 83779, 33.309566f },  { 75.000000f, 80420, 32.587887f },  { 35.000000f, 72837, 30.664528f } } },
	{ "kodim02.png", { { 100.000000f, 78948, 37.575905f },  { 75.000000f, 66157, 36.603615f },  { 35.000000f, 52148, 34.781292f } } },
	{ "kodim03.png", { { 100.000000f, 79072, 39.643196f },  { 75.000000f, 58237, 38.447697f },  { 35.000000f, 46357, 36.269714f } } },
	{ "kodim04.png", { { 100.000000f, 81820, 37.827240f },  { 75.000000f, 66819, 36.693707f },  { 35.000000f, 55164, 34.641445f } } },
	{ "kodim05.png", { { 100.000000f, 86120, 32.391186f },  { 75.000000f, 83973, 31.996687f },  { 35.000000f, 77967, 30.318779f } } },
	{ "kodim06.png", { { 100.000000f, 79931, 34.974609f },  { 75.000000f, 70366, 34.019524f },  { 35.000000f, 60473, 31.840212f } } },
	{ "kodim07.png", { { 100.000000f, 80572, 38.008163f },  { 75.000000f, 65819, 37.418907f },  { 35.000000f, 56113, 35.698071f } } },
	{ "kodim08.png", { { 100.000000f, 86357, 32.204578f },  { 75.000000f, 82115, 31.774721f },  { 35.000000f, 74750, 30.017374f } } },
	{ "kodim09.png", { { 100.000000f, 79114, 39.001942f },  { 75.000000f, 55323, 37.812160f },  { 35.000000f, 44507, 35.904999f } } },
	{ "kodim10.png", { { 100.000000f, 80746, 38.727161f },  { 75.000000f, 61488, 37.642525f },  { 35.000000f, 50944, 35.738865f } } },
	{ "kodim11.png", { { 100.000000f, 80651, 35.241016f },  { 75.000000f, 71323, 34.491600f },  { 35.000000f, 60341, 32.629223f } } },
	{ "kodim12.png", { { 100.000000f, 79059, 39.731026f },  { 75.000000f, 59938, 38.182568f },  { 35.000000f, 46716, 36.092484f } } },
	{ "kodim13.png", { { 100.000000f, 84152, 29.857615f },  { 75.000000f, 83598, 29.438751f },  { 35.000000f, 76250, 27.765663f } } },
	{ "kodim14.png", { { 100.000000f, 83492, 33.807098f },  { 75.000000f, 79677, 33.247635f },  { 35.000000f, 70001, 31.561272f } } },
	{ "kodim15.png", { { 100.000000f, 80871, 37.522633f },  { 75.000000f, 61986, 36.564953f },  { 35.000000f, 49858, 34.628159f } } },
	{ "kodim16.png", { { 100.000000f, 79443, 38.699314f },  { 75.000000f, 66167, 37.031086f },  { 35.000000f, 52992, 34.152779f } } },
	{ "kodim17.png", { { 100.000000f, 81848, 37.315670f },  { 75.000000f, 66899, 36.459930f },  { 35.000000f, 56231, 34.649921f } } },
	{ "kodim18.png", { { 100.000000f, 83670, 33.057159f },  { 75.000000f, 75703, 32.525143f },  { 35.000000f, 65236, 30.779142f } } },
	{ "kodim19.png", { { 100.000000f, 81526, 36.373310f },  { 75.000000f, 67337, 35.331036f },  { 35.000000f, 54702, 32.992935f } } },
	{ "kodim20.png", { { 100.000000f, 72618, 37.624401f },  { 75.000000f, 51695, 36.674084f },  { 35.000000f, 39972, 34.836399f } } },
	{ "kodim21.png", { { 100.000000f, 80582, 34.628559f },  { 75.000000f, 64080, 33.979343f },  { 35.000000f, 51848, 32.170803f } } },
	{ "kodim22.png", { { 100.000000f, 82862, 35.652367f },  { 75.000000f, 71733, 34.821182f },  { 35.000000f, 59345, 32.812557f } } },
	{ "kodim23.png", { { 100.000000f, 82538, 39.766090f },  { 75.000000f, 60236, 38.873787f },  { 35.000000f, 50126, 37.137756f } } },
	{ "kodim24.png", { { 100.000000f, 80989, 32.636196f },  { 75.000000f, 73915, 32.234875f },  { 35.000000f, 65813, 30.555899f } } },
	{ "white_1x1.png", { { 100.000000f, 142, 100.000000f },  { 75.000000f, 143, 100.000000f },  { 35.000000f, 165, 100.000000f } } },
	{ "wikipedia.png", { { 100.000000f, 117021, 29.531021f },  { 75.000000f, 113770, 29.501734f },  { 35.000000f, 114038, 28.681284f } } },
};
xuastc_ldr_test_file g_xuastc_ldr_test_files_10x5[] =
{
	{ "black_1x1.png", { { 100.000000f, 142, 100.000000f },  { 75.000000f, 143, 100.000000f },  { 35.000000f, 165, 100.000000f } } },
	{ "kodim01.png", { { 100.000000f, 106612, 35.093193f },  { 75.000000f, 100956, 33.805824f },  { 35.000000f, 88998, 31.045406f } } },
	{ "kodim02.png", { { 100.000000f, 101204, 38.845272f },  { 75.000000f, 82693, 37.452892f },  { 35.000000f, 65486, 35.177898f } } },
	{ "kodim03.png", { { 100.000000f, 100777, 41.052956f },  { 75.000000f, 71805, 39.293873f },  { 35.000000f, 57599, 36.717518f } } },
	{ "kodim04.png", { { 100.000000f, 103886, 39.155796f },  { 75.000000f, 82797, 37.498299f },  { 35.000000f, 67679, 35.008816f } } },
	{ "kodim05.png", { { 100.000000f, 110129, 33.933754f },  { 75.000000f, 106379, 33.259842f },  { 35.000000f, 97313, 31.038919f } } },
	{ "kodim06.png", { { 100.000000f, 101521, 36.786999f },  { 75.000000f, 85946, 35.188217f },  { 35.000000f, 71936, 32.222454f } } },
	{ "kodim07.png", { { 100.000000f, 103277, 39.452888f },  { 75.000000f, 80566, 38.473969f },  { 35.000000f, 68634, 36.398560f } } },
	{ "kodim08.png", { { 100.000000f, 110250, 33.671345f },  { 75.000000f, 103550, 32.941071f },  { 35.000000f, 93559, 30.663593f } } },
	{ "kodim09.png", { { 100.000000f, 101180, 40.468506f },  { 75.000000f, 67250, 38.696354f },  { 35.000000f, 53140, 36.343884f } } },
	{ "kodim10.png", { { 100.000000f, 103321, 40.069481f },  { 75.000000f, 76475, 38.491287f },  { 35.000000f, 62908, 36.161236f } } },
	{ "kodim11.png", { { 100.000000f, 102876, 36.842335f },  { 75.000000f, 87487, 35.602978f },  { 35.000000f, 73237, 33.156002f } } },
	{ "kodim12.png", { { 100.000000f, 100641, 41.089840f },  { 75.000000f, 71839, 38.864281f },  { 35.000000f, 55977, 36.475822f } } },
	{ "kodim13.png", { { 100.000000f, 107073, 31.713106f },  { 75.000000f, 105638, 30.876333f },  { 35.000000f, 93758, 28.498638f } } },
	{ "kodim14.png", { { 100.000000f, 106323, 35.362900f },  { 75.000000f, 98622, 34.391621f },  { 35.000000f, 84764, 32.162666f } } },
	{ "kodim15.png", { { 100.000000f, 102901, 38.763943f },  { 75.000000f, 76944, 37.395050f },  { 35.000000f, 62789, 35.041191f } } },
	{ "kodim16.png", { { 100.000000f, 100602, 40.534359f },  { 75.000000f, 79525, 37.939178f },  { 35.000000f, 62607, 34.472443f } } },
	{ "kodim17.png", { { 100.000000f, 104651, 38.741337f },  { 75.000000f, 82077, 37.362129f },  { 35.000000f, 68142, 35.048473f } } },
	{ "kodim18.png", { { 100.000000f, 108473, 34.462608f },  { 75.000000f, 97167, 33.611645f },  { 35.000000f, 82827, 31.275265f } } },
	{ "kodim19.png", { { 100.000000f, 105316, 37.825157f },  { 75.000000f, 84366, 36.184822f },  { 35.000000f, 67356, 33.340340f } } },
	{ "kodim20.png", { { 100.000000f, 92521, 39.210712f },  { 75.000000f, 63409, 37.657993f },  { 35.000000f, 47279, 35.237705f } } },
	{ "kodim21.png", { { 100.000000f, 103728, 36.401520f },  { 75.000000f, 79155, 35.169910f },  { 35.000000f, 63434, 32.654602f } } },
	{ "kodim22.png", { { 100.000000f, 106017, 36.980324f },  { 75.000000f, 89478, 35.704029f },  { 35.000000f, 72863, 33.180065f } } },
	{ "kodim23.png", { { 100.000000f, 105006, 40.988728f },  { 75.000000f, 75390, 39.710018f },  { 35.000000f, 62986, 37.645409f } } },
	{ "kodim24.png", { { 100.000000f, 103805, 34.268688f },  { 75.000000f, 94121, 33.582298f },  { 35.000000f, 83187, 31.385031f } } },
	{ "white_1x1.png", { { 100.000000f, 142, 100.000000f },  { 75.000000f, 143, 100.000000f },  { 35.000000f, 165, 100.000000f } } },
	{ "wikipedia.png", { { 100.000000f, 143295, 30.651510f },  { 75.000000f, 132743, 30.613781f },  { 35.000000f, 131796, 29.632595f } } },
};
xuastc_ldr_test_file g_xuastc_ldr_test_files_10x10[] =
{
	{ "black_1x1.png", { { 100.000000f, 164, 100.000000f },  { 75.000000f, 165, 100.000000f },  { 35.000000f, 165, 100.000000f } } },
	{ "kodim01.png", { { 100.000000f, 54065, 30.485075f },  { 75.000000f, 52663, 30.380789f },  { 35.000000f, 48706, 29.505270f } } },
	{ "kodim02.png", { { 100.000000f, 50685, 35.333431f },  { 75.000000f, 44154, 34.910999f },  { 35.000000f, 35984, 33.809536f } } },
	{ "kodim03.png", { { 100.000000f, 51030, 36.932610f },  { 75.000000f, 39804, 36.475719f },  { 35.000000f, 32335, 35.253803f } } },
	{ "kodim04.png", { { 100.000000f, 53093, 35.479843f },  { 75.000000f, 45469, 35.024429f },  { 35.000000f, 38224, 33.743210f } } },
	{ "kodim05.png", { { 100.000000f, 55900, 29.289043f },  { 75.000000f, 55033, 29.278229f },  { 35.000000f, 52631, 28.750999f } } },
	{ "kodim06.png", { { 100.000000f, 51720, 32.052719f },  { 75.000000f, 46785, 31.754616f },  { 35.000000f, 41358, 30.699547f } } },
	{ "kodim07.png", { { 100.000000f, 51819, 35.331829f },  { 75.000000f, 44560, 35.147694f },  { 35.000000f, 38486, 34.392662f } } },
	{ "kodim08.png", { { 100.000000f, 56046, 29.006031f },  { 75.000000f, 54213, 28.960810f },  { 35.000000f, 50541, 28.390377f } } },
	{ "kodim09.png", { { 100.000000f, 51796, 36.186592f },  { 75.000000f, 39056, 35.846539f },  { 35.000000f, 31986, 34.824741f } } },
	{ "kodim10.png", { { 100.000000f, 52587, 35.845722f },  { 75.000000f, 43306, 35.461075f },  { 35.000000f, 36010, 34.523369f } } },
	{ "kodim11.png", { { 100.000000f, 52648, 32.525005f },  { 75.000000f, 48220, 32.338421f },  { 35.000000f, 41382, 31.442305f } } },
	{ "kodim12.png", { { 100.000000f, 50769, 36.995209f },  { 75.000000f, 41133, 36.325695f },  { 35.000000f, 31965, 35.045605f } } },
	{ "kodim13.png", { { 100.000000f, 55065, 27.095766f },  { 75.000000f, 54760, 27.069944f },  { 35.000000f, 51536, 26.443909f } } },
	{ "kodim14.png", { { 100.000000f, 53796, 31.134125f },  { 75.000000f, 52457, 31.031427f },  { 35.000000f, 47413, 30.275051f } } },
	{ "kodim15.png", { { 100.000000f, 52619, 35.244133f },  { 75.000000f, 42501, 34.833012f },  { 35.000000f, 35035, 33.775555f } } },
	{ "kodim16.png", { { 100.000000f, 50415, 35.776474f },  { 75.000000f, 44079, 35.139057f },  { 35.000000f, 36324, 33.197655f } } },
	{ "kodim17.png", { { 100.000000f, 53482, 34.709427f },  { 75.000000f, 45826, 34.413738f },  { 35.000000f, 39140, 33.419102f } } },
	{ "kodim18.png", { { 100.000000f, 54871, 30.369953f },  { 75.000000f, 51209, 30.275175f },  { 35.000000f, 45688, 29.542984f } } },
	{ "kodim19.png", { { 100.000000f, 52440, 33.536354f },  { 75.000000f, 45180, 33.282600f },  { 35.000000f, 37763, 31.943426f } } },
	{ "kodim20.png", { { 100.000000f, 47422, 34.584522f },  { 75.000000f, 36224, 34.384319f },  { 35.000000f, 28491, 33.568432f } } },
	{ "kodim21.png", { { 100.000000f, 52116, 31.748783f },  { 75.000000f, 43899, 31.641369f },  { 35.000000f, 36599, 31.005537f } } },
	{ "kodim22.png", { { 100.000000f, 53549, 33.172020f },  { 75.000000f, 49047, 32.968533f },  { 35.000000f, 41494, 31.916096f } } },
	{ "kodim23.png", { { 100.000000f, 53575, 37.062824f },  { 75.000000f, 42059, 36.774597f },  { 35.000000f, 35488, 35.872334f } } },
	{ "kodim24.png", { { 100.000000f, 52919, 29.789606f },  { 75.000000f, 50388, 29.739738f },  { 35.000000f, 46266, 29.160385f } } },
	{ "white_1x1.png", { { 100.000000f, 164, 100.000000f },  { 75.000000f, 165, 100.000000f },  { 35.000000f, 165, 100.000000f } } },
	{ "wikipedia.png", { { 100.000000f, 88201, 26.940598f },  { 75.000000f, 86581, 26.943069f },  { 35.000000f, 83588, 26.843752f } } },
};
xuastc_ldr_test_file g_xuastc_ldr_test_files_12x12[] =
{
	{ "black_1x1.png", { { 100.000000f, 164, 100.000000f },  { 75.000000f, 165, 100.000000f },  { 35.000000f, 165, 100.000000f } } },
	{ "kodim01.png", { { 100.000000f, 38045, 28.981785f },  { 75.000000f, 37349, 28.957169f },  { 35.000000f, 35453, 28.518946f } } },
	{ "kodim02.png", { { 100.000000f, 35236, 34.128849f },  { 75.000000f, 31887, 33.935192f },  { 35.000000f, 26060, 33.204147f } } },
	{ "kodim03.png", { { 100.000000f, 36085, 35.617325f },  { 75.000000f, 29568, 35.388649f },  { 35.000000f, 24285, 34.539288f } } },
	{ "kodim04.png", { { 100.000000f, 37100, 34.123100f },  { 75.000000f, 33047, 33.948990f },  { 35.000000f, 28060, 33.054077f } } },
	{ "kodim05.png", { { 100.000000f, 38978, 27.659445f },  { 75.000000f, 38988, 27.678192f },  { 35.000000f, 37703, 27.398243f } } },
	{ "kodim06.png", { { 100.000000f, 36343, 30.501385f },  { 75.000000f, 33669, 30.423466f },  { 35.000000f, 29845, 29.648880f } } },
	{ "kodim07.png", { { 100.000000f, 36230, 33.754944f },  { 75.000000f, 32873, 33.702183f },  { 35.000000f, 28960, 33.247444f } } },
	{ "kodim08.png", { { 100.000000f, 38812, 27.246004f },  { 75.000000f, 38301, 27.272354f },  { 35.000000f, 36562, 26.952492f } } },
	{ "kodim09.png", { { 100.000000f, 36088, 34.621696f },  { 75.000000f, 28842, 34.588696f },  { 35.000000f, 24543, 33.904106f } } },
	{ "kodim10.png", { { 100.000000f, 36754, 34.137440f },  { 75.000000f, 31616, 33.991501f },  { 35.000000f, 26934, 33.376545f } } },
	{ "kodim11.png", { { 100.000000f, 37014, 31.120188f },  { 75.000000f, 34925, 31.022480f },  { 35.000000f, 30617, 30.467690f } } },
	{ "kodim12.png", { { 100.000000f, 35831, 35.651443f },  { 75.000000f, 30486, 35.253517f },  { 35.000000f, 24089, 34.244244f } } },
	{ "kodim13.png", { { 100.000000f, 38376, 25.672157f },  { 75.000000f, 38334, 25.683033f },  { 35.000000f, 36828, 25.351559f } } },
	{ "kodim14.png", { { 100.000000f, 37456, 29.650379f },  { 75.000000f, 37120, 29.667528f },  { 35.000000f, 34381, 29.277010f } } },
	{ "kodim15.png", { { 100.000000f, 36852, 33.849926f },  { 75.000000f, 31160, 33.705090f },  { 35.000000f, 26108, 33.025280f } } },
	{ "kodim16.png", { { 100.000000f, 35638, 34.255009f },  { 75.000000f, 32282, 33.970863f },  { 35.000000f, 27153, 32.562401f } } },
	{ "kodim17.png", { { 100.000000f, 37286, 33.292324f },  { 75.000000f, 33841, 33.185707f },  { 35.000000f, 29565, 32.548016f } } },
	{ "kodim18.png", { { 100.000000f, 38059, 29.017542f },  { 75.000000f, 36179, 28.981630f },  { 35.000000f, 33148, 28.582909f } } },
	{ "kodim19.png", { { 100.000000f, 36325, 32.044624f },  { 75.000000f, 32361, 31.941359f },  { 35.000000f, 27537, 31.089781f } } },
	{ "kodim20.png", { { 100.000000f, 33332, 33.160645f },  { 75.000000f, 26577, 33.081669f },  { 35.000000f, 21669, 32.599518f } } },
	{ "kodim21.png", { { 100.000000f, 36205, 30.259378f },  { 75.000000f, 31930, 30.260067f },  { 35.000000f, 27032, 29.870464f } } },
	{ "kodim22.png", { { 100.000000f, 37277, 31.814178f },  { 75.000000f, 35203, 31.734192f },  { 35.000000f, 30087, 31.020870f } } },
	{ "kodim23.png", { { 100.000000f, 37345, 35.562206f },  { 75.000000f, 30935, 35.432030f },  { 35.000000f, 26377, 34.851765f } } },
	{ "kodim24.png", { { 100.000000f, 36557, 28.203001f },  { 75.000000f, 35568, 28.235977f },  { 35.000000f, 33290, 27.978733f } } },
	{ "white_1x1.png", { { 100.000000f, 164, 100.000000f },  { 75.000000f, 165, 100.000000f },  { 35.000000f, 165, 100.000000f } } },
	{ "wikipedia.png", { { 100.000000f, 65515, 25.421085f },  { 75.000000f, 65747, 25.426311f },  { 35.000000f, 65903, 25.383581f } } },
};


static bool test_mode_xuastc_ldr(command_line_params& opts)
{
	uint32_t total_mismatches = 0;

	// Minor differences in how floating point code is optimized can result in slightly different generated files.

	// XUASTC LDR's IDCT is currently float - at low q's and high (>48) dB's tiny differences during decompression are noticeable
	const float XUASTC_PSNR_THRESHOLD = 1.0f;
	const float XUASTC_FILESIZE_THRESHOLD = .045f;

	// Dump mode (-test_xuastc_dump): run the compressor across all block sizes and print the
	// expected-value tables (copy/paste into the code below), then return without validating.
	// Uses g_xuastc_ldr_test_files_6x6 for the shared file list (filenames + DCT q's).
	if (opts.m_xuastc_test_dump)
	{
		const struct { basist::basis_tex_format m_fmt; const char* m_pName; } block_sizes[] =
		{
			{ basist::basis_tex_format::cXUASTC_LDR_4x4, "4x4" },
			{ basist::basis_tex_format::cXUASTC_LDR_5x4, "5x4" },
			{ basist::basis_tex_format::cXUASTC_LDR_6x6, "6x6" },
			{ basist::basis_tex_format::cXUASTC_LDR_8x8, "8x8" },
			{ basist::basis_tex_format::cXUASTC_LDR_10x5, "10x5" },
			{ basist::basis_tex_format::cXUASTC_LDR_10x10, "10x10" },
			{ basist::basis_tex_format::cXUASTC_LDR_12x12, "12x12" },
		};

		const uint32_t effort_level = 8;
		const bool use_srgb_metrics = false; // false = linear (1,1,1,1) weights

		for (uint32_t bs = 0; bs < std::size(block_sizes); bs++)
		{
			fmt_printf("\nxuastc_ldr_test_file g_xuastc_ldr_test_files_{}[] =\n{{\n", block_sizes[bs].m_pName);

			for (uint32_t i = 0; i < std::size(g_xuastc_ldr_test_files_6x6); i++)
			{
				const auto& test_file = g_xuastc_ldr_test_files_6x6[i];

				std::string filename(opts.m_test_file_dir);
				if (filename.size())
					filename.push_back('/');
				filename += std::string(test_file.m_pFilename);

				basisu::vector<image> source_images(1);
				if (!load_png(filename.c_str(), source_images[0]))
				{
					error_printf("Failed loading test image \"%s\"\n", filename.c_str());
					return false;
				}

				uint32_t run_sizes[XUASTC_LDR_TEST_FILE_NUM_RUNS];
				float run_psnrs[XUASTC_LDR_TEST_FILE_NUM_RUNS];

				for (uint32_t run_index = 0; run_index < XUASTC_LDR_TEST_FILE_NUM_RUNS; run_index++)
				{
					const auto& test_run = test_file.m_test_runs[run_index];

					uint32_t flags_and_quality = (opts.m_comp_params.m_multithreading ? cFlagThreaded : 0u) | cFlagPrintStats | cFlagPrintStatus | (use_srgb_metrics ? cFlagSRGB : 0u);
					flags_and_quality |= effort_level;

					float uastc_rdo_quality = (test_run.m_dct_q < 100.0f) ? test_run.m_dct_q : 0.0f;
					size_t data_size = 0;
					image_stats stats;

					void* pData = test_basis_compress(opts, block_sizes[bs].m_fmt, &source_images, nullptr, flags_and_quality, uastc_rdo_quality, &data_size, &stats);
					if (!pData)
					{
						error_printf("basis_compress() failed!\n");
						return false;
					}
					basis_free_data(pData);

					run_sizes[run_index] = (uint32_t)data_size;
					run_psnrs[run_index] = stats.m_basis_rgba_avg_psnr;
				}

				fmt_printf("\t{{ \"{}\", {{", test_file.m_pFilename);
				for (uint32_t run_index = 0; run_index < XUASTC_LDR_TEST_FILE_NUM_RUNS; run_index++)
				{
					fmt_printf(" {{ {}f, {}, {}f }", test_file.m_test_runs[run_index].m_dct_q, run_sizes[run_index], run_psnrs[run_index]);
					if (run_index != (XUASTC_LDR_TEST_FILE_NUM_RUNS - 1))
						fmt_printf(", ");
				}
				fmt_printf(" } },\n");
			}

			fmt_printf("};\n");
		}

		return true;
	}

	const bool use_srgb_metrics = false; // false = linear (1,1,1,1) weights, true = sRGB perceptual (9,11,1,11)
	const uint32_t effort_level = 8;

	// Validate each block size against its stored expected-value table.
	struct block_size_test
	{
		basist::basis_tex_format m_fmt;
		const char* m_pName;
		const xuastc_ldr_test_file* m_pFiles;
		uint32_t m_num_files;
	};

	const block_size_test block_sizes[] =
	{
		{ basist::basis_tex_format::cXUASTC_LDR_4x4, "4x4", g_xuastc_ldr_test_files_4x4, (uint32_t)std::size(g_xuastc_ldr_test_files_4x4) },
		{ basist::basis_tex_format::cXUASTC_LDR_5x4, "5x4", g_xuastc_ldr_test_files_5x4, (uint32_t)std::size(g_xuastc_ldr_test_files_5x4) },
		{ basist::basis_tex_format::cXUASTC_LDR_6x6, "6x6", g_xuastc_ldr_test_files_6x6, (uint32_t)std::size(g_xuastc_ldr_test_files_6x6) },
		{ basist::basis_tex_format::cXUASTC_LDR_8x8, "8x8", g_xuastc_ldr_test_files_8x8, (uint32_t)std::size(g_xuastc_ldr_test_files_8x8) },
		{ basist::basis_tex_format::cXUASTC_LDR_10x5, "10x5", g_xuastc_ldr_test_files_10x5, (uint32_t)std::size(g_xuastc_ldr_test_files_10x5) },
		{ basist::basis_tex_format::cXUASTC_LDR_10x10, "10x10", g_xuastc_ldr_test_files_10x10, (uint32_t)std::size(g_xuastc_ldr_test_files_10x10) },
		{ basist::basis_tex_format::cXUASTC_LDR_12x12, "12x12", g_xuastc_ldr_test_files_12x12, (uint32_t)std::size(g_xuastc_ldr_test_files_12x12) },
	};

	for (uint32_t bs = 0; bs < std::size(block_sizes); bs++)
	{
		const block_size_test& bsize = block_sizes[bs];

		for (uint32_t i = 0; i < bsize.m_num_files; i++)
		{
			const xuastc_ldr_test_file& test_file = bsize.m_pFiles[i];

			std::string filename(opts.m_test_file_dir);
			if (filename.size())
				filename.push_back('/');
			filename += std::string(test_file.m_pFilename);

			basisu::vector<image> source_images(1);
			image& source_image = source_images[0];
			if (!load_png(filename.c_str(), source_image))
			{
				error_printf("Failed loading test image \"%s\"\n", filename.c_str());
				return false;
			}

			printf("Loaded file \"%s\", dimensions %ux%u has alpha: %u\n", filename.c_str(), source_image.get_width(), source_image.get_height(), source_image.has_alpha());

			image_stats stats;

			for (uint32_t run_index = 0; run_index < XUASTC_LDR_TEST_FILE_NUM_RUNS; run_index++)
			{
				const auto& test_run = test_file.m_test_runs[run_index];

				uint32_t flags_and_quality = (opts.m_comp_params.m_multithreading ? cFlagThreaded : 0u) | cFlagPrintStats | cFlagPrintStatus | (use_srgb_metrics ? cFlagSRGB : 0u);
				flags_and_quality |= effort_level;

				float uastc_rdo_quality = (test_run.m_dct_q < 100.0f) ? test_run.m_dct_q : 0.0f;
				size_t data_size = 0;

				fmt_printf("**** Testing XUASTC LDR {}, DCT q {}, effort {}\n", bsize.m_pName, test_run.m_dct_q, effort_level);

				void* pData = test_basis_compress(opts, bsize.m_fmt, &source_images, nullptr, flags_and_quality, uastc_rdo_quality, &data_size, &stats);
				if (!pData)
				{
					error_printf("basis_compress() failed!\n");
					return false;
				}
				basis_free_data(pData);

				fmt_printf("XUASTC Size: {} (expected {}), RGBA PSNR: {3.3} dB (expected {3.3} dB)\n",
					(uint32_t)data_size, test_run.m_comp_size,
					stats.m_basis_rgba_avg_psnr, test_run.m_rgba_psnr);

				float file_size_ratio = fabs((data_size / (float)test_run.m_comp_size) - 1.0f);
				if (file_size_ratio > XUASTC_FILESIZE_THRESHOLD)
				{
					fmt_error_printf("Mismatch: XUASTC LDR {} expected file size {}, but got {} instead!\n", bsize.m_pName, test_run.m_comp_size, (uint32_t)data_size);
					total_mismatches++;
				}

				if (fabs(stats.m_basis_rgba_avg_psnr - test_run.m_rgba_psnr) > XUASTC_PSNR_THRESHOLD)
				{
					fmt_error_printf("Mismatch: XUASTC LDR {} expected RGBA Avg PSNR {}, but got {} instead!\n", bsize.m_pName, test_run.m_rgba_psnr, stats.m_basis_rgba_avg_psnr);
					total_mismatches++;
				}
			}
		}
	}

	printf("Total XUASTC LDR mismatches: %u\n", total_mismatches);

	bool result = true;
	if (total_mismatches)
	{
		error_printf("XUASTC LDR test FAILED\n");
		result = false;
	}
	else
	{
		printf("XUASTC LDR test succeeded\n");
	}

	return result;
}

static bool clbench_mode(command_line_params& opts)
{
	BASISU_NOTE_UNUSED(opts);

	// The benchmark needs OpenCL (basis_benchmark_etc1s_opencl() returns false without it, which isn't "the CPU is faster").
	if (!opencl_is_available())
	{
		error_printf("-clbench: OpenCL isn't available (not compiled in, see -D BASISU_OPENCL=1, or no usable OpenCL device/driver)\n");
		return false;
	}

	bool opencl_failed = false;
	bool use_cl = basis_benchmark_etc1s_opencl(&opencl_failed);
	if (opencl_failed)
	{
		error_printf("-clbench: OpenCL failed\n");
		return false;
	}

	if (use_cl)
		printf("OpenCL ETC1S encoding is faster on this machine\n");
	else
		printf("CPU ETC1S encoding is faster on this machine\n");

	return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// -test_codecs / -test_codecs_gen
//
// Sweeps every supported LDR and HDR codec across a quality x effort grid, driving the basis_compressor DIRECTLY
// (filenames in, m_compute_stats + m_validate_output_data on). The compressor transcodes each result to >=2 formats and
// computes their PSNRs. -test_codecs_gen writes the golden expected values to basisu_tool_test_codecs.inl; -test_codecs
// re-runs the sweep and compares against that table (with build/OS/compiler-divergence tolerances).
// ---------------------------------------------------------------------------------------------------------------------

struct codec_test_case
{
	const char* m_pFilename;
	basist::basis_tex_format m_fmt;
	int m_quality;			// [1,100]
	int m_effort;			// [0,100]
	bool m_hdr;
	uint32_t m_size;		// expected KTX2 size, bytes
	float m_rgb_psnr;		// LDR: native RGB Avg | HDR: native ASTC-HDR log2
	float m_rgba_psnr;		// LDR: native RGBA Avg | HDR: -1 (n/a)
	float m_2nd_psnr;		// LDR: transcoded BC7 RGBA Avg | HDR: transcoded BC6H log2
};

#include "basisu_tool_test_codecs.inl"

// The codec sweep (also used to emit the golden table). Order is LDR codecs first, then HDR.
struct codec_sweep_desc { basist::basis_tex_format m_fmt; const char* m_pEnum_name; bool m_hdr; };
static const codec_sweep_desc g_codec_sweep[] =
{
	{ basist::basis_tex_format::cETC1S,						"cETC1S",						false },
	{ basist::basis_tex_format::cUASTC_LDR_4x4,				"cUASTC_LDR_4x4",				false },
	{ basist::basis_tex_format::cXUBC7,						"cXUBC7",						false },
	{ basist::basis_tex_format::cASTC_LDR_4x4,				"cASTC_LDR_4x4",				false },
	{ basist::basis_tex_format::cASTC_LDR_6x6,				"cASTC_LDR_6x6",				false },
	{ basist::basis_tex_format::cASTC_LDR_10x10,			"cASTC_LDR_10x10",				false },
	{ basist::basis_tex_format::cASTC_LDR_12x12,			"cASTC_LDR_12x12",				false },
	{ basist::basis_tex_format::cXUASTC_LDR_4x4,			"cXUASTC_LDR_4x4",				false },
	{ basist::basis_tex_format::cXUASTC_LDR_6x6,			"cXUASTC_LDR_6x6",				false },
	{ basist::basis_tex_format::cXUASTC_LDR_10x10,			"cXUASTC_LDR_10x10",			false },
	{ basist::basis_tex_format::cXUASTC_LDR_12x12,			"cXUASTC_LDR_12x12",			false },
	{ basist::basis_tex_format::cUASTC_HDR_4x4,				"cUASTC_HDR_4x4",				true },
	{ basist::basis_tex_format::cASTC_HDR_6x6,				"cASTC_HDR_6x6",				true },
	{ basist::basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE,"cUASTC_HDR_6x6_INTERMEDIATE",	true },
};

static const char* g_codec_ldr_test_files[] = { "kodim03.png", "kodim23.png", "kodim18.png", "alpha0.png", "wikipedia.png", "black_1x1.png" };
static const char* g_codec_hdr_test_files[] = { "Desk.exr", "atrium.exr", "yucca.exr", "kodim18.png" }; // kodim18.png is auto-upconverted LDR->linear->100 nit HDR
static const int g_codec_test_qualities[] = { 10, 25, 50, 75, 100 };
static const int g_codec_test_efforts[] = { 0, 3, 6 };

// Case-insensitive token-boundary match: filter matches at the start of pName or immediately after a '_'.
// So "ASTC" matches "ASTC_LDR_4x4" but NOT "XUASTC_LDR_4x4"/"UASTC_HDR_4x4"; "XUASTC" matches all XUASTC sizes; "HDR" matches all *_HDR_*.
static bool codec_name_matches_filter(const char* pName, const std::string& filter)
{
	if (filter.empty())
		return true;
	std::string n(pName), f(filter);
	for (char& c : n) c = (char)toupper((uint8_t)c);
	for (char& c : f) c = (char)toupper((uint8_t)c);
	size_t pos = 0;
	while ((pos = n.find(f, pos)) != std::string::npos)
	{
		if ((pos == 0) || (n[pos - 1] == '_'))
			return true;
		pos++;
	}
	return false;
}

// Short (no leading 'c') enum name for a format, for filtering/reporting.
static const char* codec_short_name(basist::basis_tex_format fmt)
{
	for (const auto& d : g_codec_sweep)
		if (d.m_fmt == fmt)
			return d.m_pEnum_name + 1; // skip leading 'c'
	return "?";
}

// Pull the headline (native) + 2nd-format PSNRs out of an image_stats, per LDR/HDR.
static void codec_extract_psnrs(const basisu::image_stats& s, bool hdr, float& rgb, float& rgba, float& second)
{
	if (hdr)
	{
		rgb = s.m_basis_rgb_avg_astc_hdr_log2_psnr;
		rgba = -1.0f;
		second = s.m_basis_rgb_avg_bc6h_log2_psnr;
	}
	else
	{
		rgb = s.m_basis_rgb_avg_psnr;
		rgba = s.m_basis_rgba_avg_psnr;
		second = s.m_bc7_rgba_avg_psnr;
	}
}

// Run one case via the compressor directly. Returns false on compress failure.
static bool run_codec_test_case(basisu::job_pool& jp, const std::string& dir, const char* pFilename,
	basist::basis_tex_format fmt, [[maybe_unused]] bool hdr, int quality, int effort,
	uint32_t& out_size, basisu::image_stats& out_stats, double& out_time_ms)
{
	out_time_ms = 0.0;

	std::string path(dir);
	if (path.size())
		path.push_back('/');
	path += pFilename;

	basis_compressor_params params;
	params.m_pJob_pool = &jp;
	params.m_multithreading = (jp.get_total_threads() > 1);
	params.m_read_source_images = true;					// let the compressor load the file (and upconvert LDR->HDR when m_hdr is set)
	params.m_source_filenames.push_back(path);
	params.m_create_ktx2_file = true;					// measure the .KTX2 file size
	params.m_write_output_basis_or_ktx2_files = false;	// keep it in memory only
	params.m_compute_stats = true;						// fill image_stats (native + transcoded BC7/BC6H PSNRs)
	params.m_print_stats = false;
	params.m_validate_output_data = true;				// validate the encoded output
	params.m_perceptual = true;							// sRGB-style metrics (held constant for gen + run)
	params.m_status_output = false;
	params.m_debug = false;

	// Sets m_hdr/m_uastc and maps quality[1,100]/effort[0,100] to the codec's low-level knobs.
	if (!params.set_format_mode_and_quality_effort(fmt, quality, effort, true))
		return false;

	interval_timer tm;
	tm.start();

	basis_compressor comp;
	if (!comp.init(params))
		return false;

	if (comp.process() != basis_compressor::cECSuccess)
		return false;

	out_time_ms = tm.get_elapsed_ms();

	out_size = (uint32_t)comp.get_output_ktx2_file().size();

	const basisu::vector<basisu::image_stats>& sv = comp.get_stats();
	if (!sv.size())
		return false;
	out_stats = sv[0];

	return true;
}

// Returns the path prefix to the repo root so -test_codecs works whether run from the repo
// root ("") or the bin/ subdir ("../"). Probes for test_files/kodim03.png.
static std::string codec_test_root_prefix()
{
	FILE* f = fopen_safe("test_files/kodim03.png", "rb");
	if (f) { fclose(f); return ""; }
	f = fopen_safe("../test_files/kodim03.png", "rb");
	if (f) { fclose(f); return "../"; }
	return ""; // fallback: repo-root-relative
}

static bool test_codecs_generate(command_line_params& opts)
{
	const std::string dir = opts.m_test_dir_explicit ? opts.m_test_file_dir : (codec_test_root_prefix() + "test_files");
	const std::string out_path = opts.m_test_codecs_gen_filename.size() ? opts.m_test_codecs_gen_filename : (codec_test_root_prefix() + "basisu_tool_test_codecs.inl");

	fmt_printf("Generating codec test table: dir \"{}\", output \"{}\"", dir, out_path);
	if (opts.m_codec_filter.size())
		fmt_printf(", codec filter \"{}\"", opts.m_codec_filter);
	fmt_printf("\n");

	// Written to a temporary file, which only replaces out_path at the end, if every case compressed and there was at least one: a failed run
	// (or a filter that matches no codec) must not damage the existing table.
	const std::string temp_path = out_path + ".tmp";
	FILE* pFile = fopen_safe(temp_path.c_str(), "wb");
	if (!pFile)
	{
		error_printf("Failed creating output file \"%s\"\n", temp_path.c_str());
		return false;
	}

	fprintf(pFile, "// basisu_tool_test_codecs.inl\n");
	fprintf(pFile, "//\n// AUTO-GENERATED by: basisu -test_codecs_gen [outfile.inl] [-test_dir <dir>] [codec_filter]\n");
	fprintf(pFile, "// Do NOT edit by hand. Regenerate whenever a codec changes its output.\n");
	fprintf(pFile, "//\n// Row: file, basis_tex_format, quality[1,100], effort[0,100], is_hdr, ktx2_size,\n");
	fprintf(pFile, "//      rgb_psnr (LDR native RGB | HDR ASTC-HDR log2), rgba_psnr (LDR native RGBA | HDR -1),\n");
	fprintf(pFile, "//      2nd_psnr (LDR BC7 RGBA | HDR BC6H log2).\n//\n");
	fprintf(pFile, "static const codec_test_case g_codec_test_cases[] =\n{\n");

	basisu::job_pool jp(test_num_threads(opts));

	uint32_t total = 0, fails = 0;

	for (const auto& codec : g_codec_sweep)
	{
		if (!codec_name_matches_filter(codec.m_pEnum_name + 1, opts.m_codec_filter))
			continue;
				
		const char* const* pFiles = codec.m_hdr ? g_codec_hdr_test_files : g_codec_ldr_test_files;
		const uint32_t num_files = codec.m_hdr ? (uint32_t)std::size(g_codec_hdr_test_files) : (uint32_t)std::size(g_codec_ldr_test_files);

		fprintf(pFile, "\t// ---- %s ----\n", codec.m_pEnum_name + 1);

		for (uint32_t fi = 0; fi < num_files; fi++)
		{
			for (int q : g_codec_test_qualities)
			{
				for (int e : g_codec_test_efforts)
				{
					uint32_t size = 0;
					basisu::image_stats stats;
					double elapsed_ms = 0.0;

					if (!run_codec_test_case(jp, dir, pFiles[fi], codec.m_fmt, codec.m_hdr, q, e, size, stats, elapsed_ms))
					{
						fmt_printf("COMPRESS FAILED: {} {} q{} e{}\n", codec.m_pEnum_name + 1, pFiles[fi], q, e);
						fprintf(pFile, "\t// COMPRESS FAILED: { \"%s\", basist::basis_tex_format::%s, %d, %d, %s },\n",
							pFiles[fi], codec.m_pEnum_name, q, e, codec.m_hdr ? "true" : "false");
						fails++;
						total++;
						continue;
					}

					float rgb, rgba, second;
					codec_extract_psnrs(stats, codec.m_hdr, rgb, rgba, second);

					// Progress: print every ~10 runs unless the user passed -quiet/-no_status_output (m_status_output==false).
					if (opts.m_comp_params.m_status_output && ((total % 10) == 0))
						fmt_printf("[{}] {} q{} e{} {}  size {} rgb {}\n", total, codec.m_pEnum_name + 1, q, e, pFiles[fi], size, rgb);

					fprintf(pFile, "\t{ \"%s\", basist::basis_tex_format::%s, %d, %d, %s, %u, %.4ff, %.4ff, %.4ff },\n",
						pFiles[fi], codec.m_pEnum_name, q, e, codec.m_hdr ? "true" : "false", size, rgb, rgba, second);

					total++;
				}
			}
		}
	}

	fprintf(pFile, "};\n");
	const bool write_failed = (ferror(pFile) != 0);
	const bool close_failed = (fclose(pFile) != 0);

	bool ok = false;
	if (write_failed || close_failed)
		error_printf("Failed writing output file \"%s\"\n", temp_path.c_str());
	else if (!total)
		error_printf("No codec matches the filter \"%s\": no cases\n", opts.m_codec_filter.c_str());
	else if (fails)
		error_printf("%u of %u cases failed to compress\n", fails, total);
	else
	{
		std::error_code ec;
		std::filesystem::rename(temp_path, out_path, ec);
		if (ec)
			error_printf("Failed renaming \"%s\" to \"%s\"\n", temp_path.c_str(), out_path.c_str());
		else
			ok = true;
	}

	if (!ok)
	{
		remove(temp_path.c_str());
		error_printf("Codec test table generation FAILED: \"%s\" wasn't written\n", out_path.c_str());
		return false;
	}

	fmt_printf("\nWrote {} cases ({} compress failures) to \"{}\"\n", total, fails, out_path);
	return true;
}

static bool test_codecs_run(command_line_params& opts)
{
	const std::string dir = opts.m_test_dir_explicit ? opts.m_test_file_dir : (codec_test_root_prefix() + "test_files");

#ifdef USE_TIGHTER_TEST_TOLERANCES
	const float PSNR_THRESHOLD = .125f;
	const float XUASTC_PSNR_THRESHOLD = .5f;
#else
	const float PSNR_THRESHOLD = 5.0f;
	const float XUASTC_PSNR_THRESHOLD = 5.0f;	// XUASTC LDR has more cross-build variance (matches test_mode_xuastc_ldr)
#endif
	const float FILESIZE_THRESHOLD = .045f;		// 4.5% relative, matches the other -test modes
	// Tiny outputs (e.g. the XUASTC LDR runs on small alpha test images) jitter by a large RELATIVE amount across
	// builds (MSVC vs clang) for a small absolute byte delta, tripping the 4.5% check spuriously. For golden sizes
	// below this many bytes, relax to a much looser relative threshold so those don't fail the build.
	const uint32_t SMALL_FILESIZE_BYTES = 2048;
	const float SMALL_FILESIZE_THRESHOLD = .50f;	// 50% relative, for golden sizes < SMALL_FILESIZE_BYTES
	const float LDR_SENTINEL_PSNR = 99.0f;		// lossless/degenerate inputs store ~100; don't require an exact match
	const float HDR_SENTINEL_PSNR = 200.0f;

	if (opts.m_codec_filter.size())
		fmt_printf("Codec filter: \"{}\"\n", opts.m_codec_filter);

	basisu::job_pool jp(test_num_threads(opts));

	const uint32_t kNumFmts = (uint32_t)basist::basis_tex_format::cTotalFormats;
	basisu::vector<float> highest_psnr_delta(kNumFmts);
	basisu::vector<float> highest_size_ratio(kNumFmts);
	basisu::vector<uint8_t> fmt_used(kNumFmts);
	basisu::vector<double> codec_total_ms(kNumFmts);	// per-codec compression time accumulators
	basisu::vector<double> codec_max_ms(kNumFmts);
	basisu::vector<uint32_t> codec_count(kNumFmts);
	for (uint32_t i = 0; i < kNumFmts; i++) { highest_psnr_delta[i] = 0.0f; highest_size_ratio[i] = 0.0f; fmt_used[i] = 0; codec_total_ms[i] = 0.0; codec_max_ms[i] = 0.0; codec_count[i] = 0; }

	uint32_t total = 0, tested = 0, mismatches = 0, run_fails = 0, total_skipped = 0;

	for (const codec_test_case& tc : g_codec_test_cases)
	{
		total++;

		if (!codec_name_matches_filter(codec_short_name(tc.m_fmt), opts.m_codec_filter))
			continue;

		if constexpr (sizeof(void*) == sizeof(uint32_t))
		{
			// TODO: disable testing some codecs in 32-bit builds to avoid running out of memory (remove once 32-bit memory issue is addressed)
			if (basist::basis_tex_format_is_xuastc_ldr(tc.m_fmt) || basis_tex_format_is_astc_ldr(tc.m_fmt))
			{
				uint32_t block_width = 0, block_height = 0;
				basist::get_basis_tex_format_block_size(tc.m_fmt, block_width, block_height);
				if ((block_width < 6) || (block_height < 6))
				{
					fmt_warning_printf("Skipping XUASTC/ASTC format with block size {}x{} to avoid running out of memory in 32-bit builds\n", block_width, block_height);
					total_skipped++;
					continue;
				}
			}
		}

		tested++;

		uint32_t size = 0;
		basisu::image_stats stats;
		double elapsed_ms = 0.0;

		if (!run_codec_test_case(jp, dir, tc.m_pFilename, tc.m_fmt, tc.m_hdr, tc.m_quality, tc.m_effort, size, stats, elapsed_ms))
		{
			error_printf("COMPRESS FAILED: %s %s q%d e%d\n", codec_short_name(tc.m_fmt), tc.m_pFilename, tc.m_quality, tc.m_effort);
			run_fails++;
			continue;
		}

		float rgb, rgba, second;
		codec_extract_psnrs(stats, tc.m_hdr, rgb, rgba, second);

		// Progress: print every ~10 runs unless the user passed -quiet/-no_status_output (m_status_output==false).
		if (opts.m_comp_params.m_status_output && ((tested == 1) || ((tested % 10) == 0)))
			printf("  [%u] %-26s %-14s q%d e%d  size=%u rgb=%.2f%s  time=%.1fms\n",
				tested, codec_short_name(tc.m_fmt), tc.m_pFilename, tc.m_quality, tc.m_effort, size, rgb, tc.m_hdr ? " (log2)" : "", elapsed_ms);

		const float psnr_thresh = basist::basis_tex_format_is_xuastc_ldr(tc.m_fmt) ? XUASTC_PSNR_THRESHOLD : PSNR_THRESHOLD;
		const float sentinel = tc.m_hdr ? HDR_SENTINEL_PSNR : LDR_SENTINEL_PSNR;

		const uint32_t fi = (uint32_t)tc.m_fmt;
		fmt_used[fi] = 1;
		codec_total_ms[fi] += elapsed_ms;
		if (elapsed_ms > codec_max_ms[fi]) codec_max_ms[fi] = elapsed_ms;
		codec_count[fi]++;

		// File size: relative ratio.
		if (tc.m_size)
		{
			float ratio = fabsf((float)size / (float)tc.m_size - 1.0f);
			if (ratio > highest_size_ratio[fi]) highest_size_ratio[fi] = ratio;
			// Small golden sizes swing widely in relative terms across builds for a tiny absolute delta, so relax
			// the threshold for them (see SMALL_FILESIZE_BYTES above).
			const float size_thresh = (tc.m_size < SMALL_FILESIZE_BYTES) ? SMALL_FILESIZE_THRESHOLD : FILESIZE_THRESHOLD;
			if (ratio > size_thresh)
			{
				error_printf("SIZE mismatch: %s %s q%d e%d: expected %u, got %u (%.2f%%)\n",
					codec_short_name(tc.m_fmt), tc.m_pFilename, tc.m_quality, tc.m_effort, tc.m_size, size, ratio * 100.0f);
				mismatches++;
			}
		}

		// PSNR comparisons. Sentinel (lossless) values are only required to be "high", not exact.
		struct { const char* m_pName; float m_expected; float m_measured; bool m_active; } checks[3] =
		{
			{ "RGB",  tc.m_rgb_psnr,  rgb,    true },
			{ "RGBA", tc.m_rgba_psnr, rgba,   (!tc.m_hdr) && (tc.m_rgba_psnr >= 0.0f) },
			{ "2nd",  tc.m_2nd_psnr,  second, tc.m_2nd_psnr > 1.0f },	// skip when the 2nd format wasn't computed
		};

		for (const auto& c : checks)
		{
			if (!c.m_active)
				continue;

			if (c.m_expected >= sentinel)
			{
				// Lossless/degenerate: just require the measured value is also very high.
				if (c.m_measured < (sentinel - 20.0f))
				{
					error_printf("%s PSNR mismatch (sentinel): %s %s q%d e%d: expected >=%.1f, got %.3f\n",
						c.m_pName, codec_short_name(tc.m_fmt), tc.m_pFilename, tc.m_quality, tc.m_effort, sentinel - 20.0f, c.m_measured);
					mismatches++;
				}
				continue;
			}

			float delta = fabsf(c.m_measured - c.m_expected);
			if (delta > highest_psnr_delta[fi]) highest_psnr_delta[fi] = delta;
			if ((c.m_measured < 55.0f) && (delta > psnr_thresh)) // ignore if PSNR is already very high
			{
				error_printf("%s PSNR mismatch: %s %s q%d e%d: expected %.3f, got %.3f (delta %.3f > %.3f)\n",
					c.m_pName, codec_short_name(tc.m_fmt), tc.m_pFilename, tc.m_quality, tc.m_effort, c.m_expected, c.m_measured, delta, psnr_thresh);
				mismatches++;
			}
		}
	}

	// Per-codec highest deltas, grouped LDR then HDR (g_codec_sweep order).
	printf("\n---- Highest deltas per codec (PSNR dB / file-size ratio) ----\n");
	for (uint32_t group = 0; group < 2; group++)
	{
		printf("%s:\n", group == 0 ? "LDR" : "HDR");
		for (const auto& d : g_codec_sweep)
		{
			if ((d.m_hdr ? 1u : 0u) != group)
				continue;
			const uint32_t fi = (uint32_t)d.m_fmt;
			if (!fmt_used[fi])
				continue;
			printf("  %-28s  max PSNR delta %.4f dB,  max size ratio %.2f%%\n",
				d.m_pEnum_name + 1, highest_psnr_delta[fi], highest_size_ratio[fi] * 100.0f);
		}
	}

	// Per-codec compression timing (gross-perf-regression signal), grouped LDR then HDR.
	printf("\n---- Per-codec compression time (total / avg / max) ----\n");
	double grand_total_ms = 0.0;
	for (uint32_t group = 0; group < 2; group++)
	{
		printf("%s:\n", group == 0 ? "LDR" : "HDR");
		for (const auto& d : g_codec_sweep)
		{
			if ((d.m_hdr ? 1u : 0u) != group)
				continue;
			const uint32_t fi = (uint32_t)d.m_fmt;
			if (!codec_count[fi])
				continue;
			grand_total_ms += codec_total_ms[fi];
			printf("  %-28s  total %.1f ms,  avg %.1f ms,  max %.1f ms  (%u runs)\n",
				d.m_pEnum_name + 1, codec_total_ms[fi], codec_total_ms[fi] / (double)codec_count[fi], codec_max_ms[fi], codec_count[fi]);
		}
	}
	printf("Grand total compression time: %.1f ms (%.2f s)\n", grand_total_ms, grand_total_ms / 1000.0);

	if (total_skipped != 0)
		fmt_warning_printf("{} encodes had to be skipped to avoid running out of memory in 32-bit builds\n", total_skipped);

	printf("\nCodec test: %u cases in table, %u tested, %u mismatches, %u compress failures\n", total, tested, mismatches, run_fails);

	if ((!tested) && (total_skipped))
		error_printf("All %u matching cases skipped (32-bit)\n", total_skipped);
	else if (!tested)
		error_printf("No cases were tested (codec filter \"%s\")\n", opts.m_codec_filter.c_str());

	if (mismatches || run_fails || !tested)
	{
		error_printf("Codec test FAILED\n");
		return false;
	}
	printf("Codec test succeeded\n");
	return true;
}

static bool test_mode_hdr_4x4_entry(command_line_params& opts)
{
	return test_mode_hdr(opts, basist::basis_tex_format::cUASTC_HDR_4x4, std::size(g_hdr_4x4_test_files), g_hdr_4x4_test_files, 0.0f);
}

static bool test_mode_hdr_6x6_entry(command_line_params& opts)
{
	return test_mode_hdr(opts, basist::basis_tex_format::cASTC_HDR_6x6, std::size(g_hdr_6x6_test_files), g_hdr_6x6_test_files, 0.0f);
}

static bool test_mode_hdr_6x6i_entry(command_line_params& opts)
{
	return test_mode_hdr(opts, basist::basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE, std::size(g_hdr_6x6i_test_files), g_hdr_6x6i_test_files, 0.0f) &&
		test_mode_hdr(opts, basist::basis_tex_format::cUASTC_HDR_6x6_INTERMEDIATE, std::size(g_hdr_6x6i_l_test_files), g_hdr_6x6i_l_test_files, 500.0f);
}

static bool test_mode_metrics(command_line_params& opts)
{
	struct xorshift32_local
	{
		uint32_t s;
		explicit xorshift32_local(uint32_t seed) : s(seed ? seed : 0xA341316Cu) {}
		uint32_t next()
		{
			uint32_t x = s;
			x ^= x << 13;
			x ^= x >> 17;
			x ^= x << 5;
			s = x;
			return x;
		}
		uint32_t range(uint32_t lo, uint32_t hi)
		{
			if (hi <= lo)
				return lo;
			const uint64_t span = (uint64_t)(hi - lo) + 1ULL;
			return lo + (uint32_t)((uint64_t)next() % span);
		}
	};

	auto dbl_bits_local = [](double v) -> uint64_t
	{
		uint64_t b = 0;
		memcpy(&b, &v, sizeof(b));
		return b;
	};

	auto ldr_all_eq = [](const ldr_image_metrics_all& x, const ldr_image_metrics_all& y) -> bool
	{
		return image_metrics_equal_bitwise(x.m_rgb, y.m_rgb) &&
			image_metrics_equal_bitwise(x.m_rgba, y.m_rgba) &&
			image_metrics_equal_bitwise(x.m_rg, y.m_rg) &&
			image_metrics_equal_bitwise(x.m_r, y.m_r) &&
			image_metrics_equal_bitwise(x.m_g, y.m_g) &&
			image_metrics_equal_bitwise(x.m_b, y.m_b) &&
			image_metrics_equal_bitwise(x.m_a, y.m_a) &&
			image_metrics_equal_bitwise(x.m_y709, y.m_y709) &&
			image_metrics_equal_bitwise(x.m_y601, y.m_y601);
	};

	auto probe_fma_contraction = []() -> bool
	{
		static volatile double g_da = 1.0 + 1.0 / 134217728.0, g_db = 1.0 - 1.0 / 134217728.0, g_dc = -1.0;
		static volatile float g_fa = 1.0f + 1.0f / 8388608.0f, g_fb = 1.0f - 1.0f / 8388608.0f, g_fc = -1.0f;
		const double da = g_da, db = g_db, dc = g_dc;
		const float fa = g_fa, fb = g_fb, fc = g_fc;
		return ((fa * fb + fc) != 0.0f) || ((da * db + dc) != 0.0);
	};
	const bool build_has_fma_contract = probe_fma_contraction();

#if (defined(__i386__) && !defined(__SSE2_MATH__)) || (defined(_M_IX86) && (!defined(_M_IX86_FP) || (_M_IX86_FP < 2))) || (defined(FLT_EVAL_METHOD) && (FLT_EVAL_METHOD == 2))
	const bool full_x87_or_fma = true;
	(void)build_has_fma_contract;
#else
	const bool full_x87_or_fma = build_has_fma_contract;
#endif

	auto hvs_chan_close_relaxed = [](const psnr_hvs_chan_metrics& a, const psnr_hvs_chan_metrics& b) -> bool
	{
		auto close_x87 = [](double x, double y) -> bool
		{
			const double d = fabs(x - y);
			const double m = basisu::maximum(fabs(x), fabs(y));
			return d <= (1e-4 + 1e-4 * m);
		};
		return close_x87(a.m_mseh_hvs, b.m_mseh_hvs) && close_x87(a.m_mseh_hvsm, b.m_mseh_hvsm) &&
			close_x87(a.m_psnr_hvs, b.m_psnr_hvs) && close_x87(a.m_psnr_hvsm, b.m_psnr_hvsm);
	};

	auto hvs_chan_eq_oracle = [&](const psnr_hvs_chan_metrics& o, const psnr_hvs_chan_metrics& f) -> bool
	{
		if (psnr_hvs_chan_metrics_equal_bitwise(o, f))
			return true;
		if (full_x87_or_fma)
			return hvs_chan_close_relaxed(o, f);
#if defined(_MSC_VER) && defined(_M_IX86) && defined(_M_IX86_FP) && (_M_IX86_FP >= 2)
		// Default Win32 MSVC x86 (/arch:SSE2): untouched basisu_enc.cpp::vari_4x4_ddof1_times_n returns float
		// in x87 st(0) causing x87 faddp/fdiv intermediates only in m_mseh_hvsm. Require 0-ULP on m_mseh_hvs/m_psnr_hvs!
		if ((dbl_bits_local(o.m_mseh_hvs) != dbl_bits_local(f.m_mseh_hvs)) ||
			(dbl_bits_local(o.m_psnr_hvs) != dbl_bits_local(f.m_psnr_hvs)))
			return false;
		auto close_m = [](double a, double b) -> bool
		{
			const double d = fabs(a - b);
			const double m = basisu::maximum(fabs(a), fabs(b));
			return d <= (1e-8 + 1e-7 * m);
		};
		return close_m(o.m_mseh_hvsm, f.m_mseh_hvsm) && close_m(o.m_psnr_hvsm, f.m_psnr_hvsm);
#else
		(void)dbl_bits_local;
		return false;
#endif
	};

	auto hvs_eq_scalar_vs_simd = [&](const psnr_hvs_metrics& a, const psnr_hvs_metrics& b) -> bool
	{
		if (!full_x87_or_fma)
			return psnr_hvs_metrics_equal_bitwise(a, b);
		if (a.m_valid != b.m_valid)
			return false;
		if (!hvs_chan_close_relaxed(a.m_y_601_8bit, b.m_y_601_8bit) ||
			!hvs_chan_close_relaxed(a.m_y_601_float, b.m_y_601_float) ||
			!hvs_chan_close_relaxed(a.m_rgb, b.m_rgb) ||
			!hvs_chan_close_relaxed(a.m_rgba, b.m_rgba))
			return false;
		for (uint32_t c = 0; c < 4u; ++c)
			if (!hvs_chan_close_relaxed(a.m_chan[c], b.m_chan[c]))
				return false;
		return true;
	};

	auto hvs_eq_oracle = [&](const psnr_hvs_metrics& o, const psnr_hvs_metrics& f) -> bool
	{
		if (o.m_valid != f.m_valid)
			return false;
		if (!hvs_chan_eq_oracle(o.m_y_601_8bit, f.m_y_601_8bit) ||
			!hvs_chan_eq_oracle(o.m_y_601_float, f.m_y_601_float) ||
			!hvs_chan_eq_oracle(o.m_rgb, f.m_rgb) ||
			!hvs_chan_eq_oracle(o.m_rgba, f.m_rgba))
			return false;
		for (uint32_t c = 0; c < 4u; ++c)
			if (!hvs_chan_eq_oracle(o.m_chan[c], f.m_chan[c]))
				return false;
		return true;
	};

	auto init_poisoned = [](image& img, uint32_t w, uint32_t h, uint32_t extra_pitch, xorshift32_local& rng)
	{
		const uint32_t pitch = w + extra_pitch;
		img.resize(w, h, pitch, color_rgba(0xA5, 0x5A, 0xC3, 0x3C));
		if (extra_pitch)
		{
			color_rgba* p = img.get_ptr();
			for (uint32_t y = 0; y < h; ++y)
			{
				for (uint32_t x = w; x < pitch; ++x)
				{
					const uint32_t v = rng.next();
					p[(size_t)y * pitch + x].set((int)(v & 255u), (int)((v >> 8) & 255u), (int)((v >> 16) & 255u), (int)((v >> 24) & 255u));
				}
			}
		}
	};

	// Always validate Fast Scalar; also validate every compiled & CPU-supported SIMD backend when SIMD is enabled.
	std::vector<metrics_simd_backend> backends;
	backends.push_back(metrics_simd_backend::cScalar);
	if (g_use_simd_if_available)
	{
		const metrics_simd_backend simd_list[3] = {
			metrics_simd_backend::cSSE41,
			metrics_simd_backend::cAVX2,
			metrics_simd_backend::cNEON
		};
		for (metrics_simd_backend bk : simd_list)
		{
			if (metrics_is_backend_available(bk))
				backends.push_back(bk);
		}
	}

	const metrics_simd_backend active_bk = metrics_get_active_backend();
	const uint32_t effective_seed = opts.m_test_metrics_seed ? opts.m_test_metrics_seed : 0xA341316Cu;

	printf("\n============================================================\n");
	printf("-test_metrics: self-validating fast LDR PSNR & PSNR-HVS/HVS-M\n");
	printf("  seed=0x%08X  active_backend=%s  simd_enabled=%d  testing %zu backend(s):",
		effective_seed, metrics_backend_name(active_bk), (int)g_use_simd_if_available, backends.size());
	for (metrics_simd_backend bk : backends)
		printf(" %s", metrics_backend_name(bk));
	printf("\n============================================================\n");
	fflush(stdout);

	interval_timer total_tm;
	total_tm.start();

	metrics_reset_simd_dispatch_counters();
	xorshift32_local rng(effective_seed);
	uint32_t total_ldr_checks = 0;
	uint32_t total_hvs_checks = 0;

	auto run_oracle_all = [](const image& a, const image& b, ldr_image_metrics_all& o)
	{
		o.clear();
		o.m_rgb.calc(a, b, 0, 3);
		o.m_rgba.calc(a, b, 0, 4);
		o.m_rg.calc(a, b, 0, 2);
		o.m_r.calc(a, b, 0, 1);
		o.m_g.calc(a, b, 1, 1);
		o.m_b.calc(a, b, 2, 1);
		o.m_a.calc(a, b, 3, 1);
		o.m_y709.calc(a, b, 0, 0);
		o.m_y601.calc(a, b, 0, 0, true, true);
	};

	auto verify_pair = [&](const char* label, const image& a, const image& b, bool do_hvs, bool do_single_combos, job_pool* pPool1, job_pool* pPool2) -> bool
	{
		ldr_image_metrics_all o_ldr;
		run_oracle_all(a, b, o_ldr);
		for (metrics_simd_backend bk : backends)
		{
			ldr_image_metrics_all got;
			if (!calc_ldr_image_metrics_all_fast_ex(a, b, got, bk, nullptr) || !ldr_all_eq(o_ldr, got))
			{
				error_printf("-test_metrics FAIL [%s] LDR fused-all ST mismatch on %s (oracle RGB=%.9g vs got=%.9g)\n",
					label, metrics_backend_name(bk), o_ldr.m_rgb.m_psnr, got.m_rgb.m_psnr);
				return false;
			}
			total_ldr_checks++;

			auto check_ldr_mt_pool = [&](job_pool* pPool, const char* pool_tag) -> bool
			{
				ldr_image_metrics_all got_mt;
				if (!calc_ldr_image_metrics_all_fast_ex(a, b, got_mt, bk, pPool) || !ldr_all_eq(o_ldr, got_mt))
				{
					error_printf("-test_metrics FAIL [%s] LDR fused-all %s mismatch on %s\n", label, pool_tag, metrics_backend_name(bk));
					return false;
				}
				total_ldr_checks++;

				// Also exercise single-channel LDR MT path (RGB and Y601 luma)
				image_metrics got_s_rgb, got_s_y601;
				if (!calc_ldr_image_metrics_fast_ex(a, b, 0, 3, true, false, got_s_rgb, bk, pPool) ||
					!image_metrics_equal_bitwise(o_ldr.m_rgb, got_s_rgb) ||
					!calc_ldr_image_metrics_fast_ex(a, b, 0, 0, true, true, got_s_y601, bk, pPool) ||
					!image_metrics_equal_bitwise(o_ldr.m_y601, got_s_y601))
				{
					error_printf("-test_metrics FAIL [%s] LDR single-channel %s mismatch on %s\n", label, pool_tag, metrics_backend_name(bk));
					return false;
				}
				total_ldr_checks += 2;
				return true;
			};

			if (pPool1 && !check_ldr_mt_pool(pPool1, "MT-pool1"))
				return false;
			if (pPool2 && !check_ldr_mt_pool(pPool2, "MT-pool2"))
				return false;
		}

		if (do_single_combos)
		{
			struct combo_t { uint32_t fc, tc; bool avg, l601; };
			const combo_t combos[] = {
				{ 0, 1, true, false }, { 1, 1, true, false }, { 2, 1, true, false }, { 3, 1, true, false },
				{ 0, 1, false, false }, { 0, 2, true, false }, { 0, 2, false, false }, { 1, 2, true, false },
				{ 2, 2, true, false }, { 2, 2, false, false }, { 0, 3, true, false }, { 0, 3, false, false },
				{ 1, 3, true, false }, { 1, 3, false, false }, { 0, 4, true, false }, { 0, 4, false, false },
				{ 0, 0, true, false }, { 0, 0, true, true }, { 0, 0, false, false }, { 0, 0, false, true },
				{ 1, 0, true, false }, { 3, 0, true, true }
			};
			for (const combo_t& cb : combos)
			{
				image_metrics o_s;
				o_s.calc(a, b, cb.fc, cb.tc, cb.avg, cb.l601);
				for (metrics_simd_backend bk : backends)
				{
					image_metrics got_s;
					if (!calc_ldr_image_metrics_fast_ex(a, b, cb.fc, cb.tc, cb.avg, cb.l601, got_s, bk, nullptr) ||
						!image_metrics_equal_bitwise(o_s, got_s))
					{
						error_printf("-test_metrics FAIL [%s] LDR single(fc=%u tc=%u avg=%d 601=%d) mismatch on %s\n",
							label, cb.fc, cb.tc, (int)cb.avg, (int)cb.l601, metrics_backend_name(bk));
						return false;
					}
					total_ldr_checks++;
				}
			}
		}

		if (do_hvs)
		{
			psnr_hvs_metrics o_hvs;
			if (!psnr_hvs_compute_metrics(a, b, o_hvs))
			{
				error_printf("-test_metrics FAIL [%s] oracle psnr_hvs_compute_metrics returned false\n", label);
				return false;
			}
			psnr_hvs_metrics scalar_hvs;
			bool have_scalar = false;
			for (metrics_simd_backend bk : backends)
			{
				psnr_hvs_metrics got;
				if (!psnr_hvs_compute_metrics_fast_ex(a, b, got, bk, nullptr) || !hvs_eq_oracle(o_hvs, got))
				{
					error_printf("-test_metrics FAIL [%s] HVS ST mismatch vs oracle on %s (oracle RGB=%.12g/%.12g vs got=%.12g/%.12g)\n",
						label, metrics_backend_name(bk),
						o_hvs.m_rgb.m_psnr_hvs, o_hvs.m_rgb.m_psnr_hvsm,
						got.m_rgb.m_psnr_hvs, got.m_rgb.m_psnr_hvsm);
					return false;
				}
				if (bk == metrics_simd_backend::cScalar)
				{
					scalar_hvs = got;
					have_scalar = true;
				}
				else if (have_scalar)
				{
					if (!hvs_eq_scalar_vs_simd(scalar_hvs, got))
					{
						error_printf("-test_metrics FAIL [%s] HVS ST mismatch between Fast Scalar and %s!\n",
							label, metrics_backend_name(bk));
						return false;
					}
				}
				total_hvs_checks++;

				if (pPool1)
				{
					psnr_hvs_metrics got_t1;
					if (!psnr_hvs_compute_metrics_fast_ex(a, b, got_t1, bk, pPool1) || !hvs_eq_oracle(o_hvs, got_t1) ||
						(have_scalar && !hvs_eq_scalar_vs_simd(scalar_hvs, got_t1)))
					{
						error_printf("-test_metrics FAIL [%s] HVS MT-Tier1 mismatch on %s\n", label, metrics_backend_name(bk));
						return false;
					}
					total_hvs_checks++;
				}
				if (pPool2)
				{
					psnr_hvs_metrics got_t2;
					if (!psnr_hvs_compute_metrics_fast_ex(a, b, got_t2, bk, pPool2) || !hvs_eq_oracle(o_hvs, got_t2) ||
						(have_scalar && !hvs_eq_scalar_vs_simd(scalar_hvs, got_t2)))
					{
						error_printf("-test_metrics FAIL [%s] HVS %s mismatch on %s\n",
							label, (pPool2->get_total_threads() > 6u) ? "MT-Tier2" : "MT-Tier1-hi", metrics_backend_name(bk));
						return false;
					}
					total_hvs_checks++;
				}
			}
		}

		return true;
	};

	// Phase 1: Empty/invalid input contracts
	{
		image empty_img, valid_img(8, 8);
		valid_img.set_all(color_rgba(128, 64, 32, 255));
		ldr_image_metrics_all all_m;
		image_metrics single_m;
		psnr_hvs_metrics hvs_m;
		psnr_hvs_chan_metrics hvs_c;
		if (calc_ldr_image_metrics_all_fast(empty_img, valid_img, all_m) ||
			calc_ldr_image_metrics_all_fast(valid_img, empty_img, all_m) ||
			calc_ldr_image_metrics_fast(valid_img, valid_img, 4, 1, true, false, single_m) ||
			calc_ldr_image_metrics_fast(valid_img, valid_img, 2, 3, true, false, single_m) ||
			psnr_hvs_compute_metrics_fast(empty_img, valid_img, hvs_m) ||
			psnr_hvs_compute_chan_fast(valid_img, empty_img, 0, hvs_c) ||
			psnr_hvs_compute_chan_fast(valid_img, valid_img, 4, hvs_c) ||
			psnr_hvs_compute_chan_fast(valid_img, valid_img, -3, hvs_c))
		{
			error_printf("-test_metrics FAIL: invalid/empty input contract returned true!\n");
			return false;
		}
	}
	printf("  [1/5] Empty/invalid input contracts: PASS\n");

	// Phase 2: Boundary + halfway-rounding RGB Y709/Y601/601Y8/601YF sweep
	{
		std::vector<color_rgba> triples;
		const uint8_t bvals[8] = { 0u, 1u, 2u, 127u, 128u, 253u, 254u, 255u };
		for (uint8_t r : bvals)
			for (uint8_t g : bvals)
				for (uint8_t b : bvals)
					triples.push_back(color_rgba((int)r, (int)g, (int)b, 255));

		const float inv255 = 1.0f / 255.0f;
		for (uint32_t r = 0; r < 256u; r += 3u)
		{
			for (uint32_t g = 0; g < 256u; g += 3u)
			{
				for (uint32_t b = 0; b < 256u; b += 3u)
				{
					const float yf = (((16.0f + (65.481f * (float)r) * inv255) + (128.553f * (float)g) * inv255) + (24.966f * (float)b) * inv255);
					const float fr = yf - floorf(yf);
					if (fr >= 0.498f && fr <= 0.502f && triples.size() < 4096u)
						triples.push_back(color_rgba((int)r, (int)g, (int)b, 255));
				}
			}
		}

		const uint32_t side = 64u;
		image a, b;
		init_poisoned(a, side, side, 7u, rng);
		init_poisoned(b, side, side, 13u, rng);
		for (uint32_t i = 0; i < side * side; ++i)
		{
			const color_rgba c = triples[i % triples.size()];
			a(i % side, i / side) = c;
			b(i % side, i / side).set((int)(255u - c.r), (int)((c.g + 13u) & 255u), (int)((c.b ^ 0x5Au) & 255u), 255);
		}
		if (!verify_pair("y601_y709_boundary_halfway", a, b, true, true, nullptr, nullptr))
			return false;
	}
	printf("  [2/5] Y709/Y601 boundary & halfway-rounding sweep: PASS\n");

	// Phase 3: Adversarial edge cases (tight & poisoned pitches, flat/identical/mixed pop==0, strips, mismatched dims, lane localization, 5000x2 SAD flush)
	{
		// Identical & max-diff
		{
			image a(37, 29), b(37, 29);
			a.set_all(color_rgba(0, 0, 0, 0));
			b.set_all(color_rgba(0, 0, 0, 0));
			if (!verify_pair("identical_zero", a, b, true, true, nullptr, nullptr))
				return false;
			b.set_all(color_rgba(255, 255, 255, 255));
			if (!verify_pair("max_diff_0_vs_255", a, b, true, true, nullptr, nullptr))
				return false;
		}

		// Mixed flat (pop==0), identical, flat-vs-textured, textured-vs-textured blocks in same SoA batch
		{
			image a, b;
			init_poisoned(a, 64u, 64u, 5u, rng);
			init_poisoned(b, 64u, 64u, 9u, rng);
			for (uint32_t by = 0; by < 8u; ++by)
			{
				for (uint32_t bx = 0; bx < 8u; ++bx)
				{
					const uint32_t mode = (by * 8u + bx) & 3u;
					for (uint32_t y = 0; y < 8u; ++y)
					{
						for (uint32_t x = 0; x < 8u; ++x)
						{
							const uint32_t px = bx * 8u + x, py = by * 8u + y;
							if (mode == 0u)
							{
								a(px, py).set(100, 100, 100, 255);
								b(px, py).set(120, 80, 140, 255);
							}
							else if (mode == 1u)
							{
								const uint32_t v = (px * 7u + py * 13u) & 255u;
								a(px, py).set((int)v, (int)((v + 30u) & 255u), (int)((v + 90u) & 255u), 255);
								b(px, py) = a(px, py);
							}
							else if (mode == 2u)
							{
								a(px, py).set(50, 50, 50, 255);
								b(px, py).set((int)(((x ^ y) * 30u) & 255u), (int)((x * 33u) & 255u), (int)((y * 31u) & 255u), 255);
							}
							else
							{
								const uint32_t va = rng.next(), vb = rng.next();
								a(px, py).set((int)(va & 255u), (int)((va >> 8) & 255u), (int)((va >> 16) & 255u), (int)((va >> 24) & 255u));
								b(px, py).set((int)(vb & 255u), (int)((vb >> 8) & 255u), (int)((vb >> 16) & 255u), (int)((vb >> 24) & 255u));
							}
						}
					}
				}
			}
			if (!verify_pair("mixed_flat_pop0_batch", a, b, true, true, nullptr, nullptr))
				return false;
		}

		// Non-multiple-of-8 & extreme strips (alternating tight extra_pitch=0 and poisoned pitch)
		const uint32_t dims[][2] = {
			{ 1, 1 }, { 2, 2 }, { 3, 3 }, { 4, 7 }, { 7, 7 }, { 7, 8 }, { 8, 8 }, { 8, 9 },
			{ 9, 1 }, { 9, 13 }, { 15, 17 }, { 16, 3 }, { 17, 7 }, { 31, 33 }, { 63, 2 },
			{ 64, 3 }, { 65, 7 }, { 1, 137 }, { 137, 1 }
		};
		for (size_t di = 0; di < std::size(dims); ++di)
		{
			const uint32_t w = dims[di][0], h = dims[di][1];
			const uint32_t ep_a = (di & 1u) ? rng.range(1u, 19u) : 0u;
			const uint32_t ep_b = (di & 1u) ? rng.range(1u, 19u) : 0u;
			image a, b;
			init_poisoned(a, w, h, ep_a, rng);
			init_poisoned(b, w, h, ep_b, rng);
			for (uint32_t y = 0; y < h; ++y)
				for (uint32_t x = 0; x < w; ++x)
				{
					const uint32_t va = rng.next(), vb = rng.next();
					a(x, y).set((int)(va & 255u), (int)((va >> 8) & 255u), (int)((va >> 16) & 255u), (int)((va >> 24) & 255u));
					b(x, y).set((int)(vb & 255u), (int)((vb >> 8) & 255u), (int)((vb >> 16) & 255u), (int)((vb >> 24) & 255u));
				}
			char lbl[64];
			snprintf(lbl, sizeof(lbl), "edge_%ux%u_%s", w, h, ep_a ? "poison" : "tight");
			if (!verify_pair(lbl, a, b, true, false, nullptr, nullptr))
				return false;
		}

		// Mismatched dimensions (block-padded & cross-mismatched)
		{
			image a, b;
			init_poisoned(a, 61u, 53u, 11u, rng);
			init_poisoned(b, 64u, 56u, 7u, rng);
			for (uint32_t y = 0; y < 53u; ++y)
				for (uint32_t x = 0; x < 61u; ++x)
				{
					const uint32_t va = rng.next(), vb = rng.next();
					a(x, y).set((int)(va & 255u), (int)((va >> 8) & 255u), (int)((va >> 16) & 255u), (int)((va >> 24) & 255u));
					b(x, y).set((int)(vb & 255u), (int)((vb >> 8) & 255u), (int)((vb >> 16) & 255u), (int)((vb >> 24) & 255u));
				}
			if (!verify_pair("mismatch_61x53_vs_64x56", a, b, true, false, nullptr, nullptr) ||
				!verify_pair("mismatch_64x56_vs_61x53", b, a, true, false, nullptr, nullptr))
				return false;
		}

		// Single-pixel lane localization (W=63)
		const uint32_t lane_xs[] = { 0, 1, 15, 16, 31, 32, 47, 48, 62 };
		for (uint32_t px : lane_xs)
		{
			image a(63, 2), b(63, 2);
			a.set_all(color_rgba(0, 0, 0, 0));
			b.set_all(color_rgba(0, 0, 0, 0));
			b(px, 1).set(17, 83, 199, 251);
			char lbl[48];
			snprintf(lbl, sizeof(lbl), "lane_x%u", px);
			if (!verify_pair(lbl, a, b, false, false, nullptr, nullptr))
				return false;
		}

		// 16-bit SAD chunk-flush boundary (5000x2)
		{
			image a, b;
			init_poisoned(a, 5000u, 2u, 17u, rng);
			init_poisoned(b, 5000u, 2u, 23u, rng);
			a.set_all(color_rgba(0, 0, 0, 0));
			b.set_all(color_rgba(255, 255, 255, 255));
			if (!verify_pair("sad_flush_5000x2", a, b, false, true, nullptr, nullptr))
				return false;
		}
	}
	printf("  [3/5] Edge cases, poisoned/tight pitch, strips, mismatches, SAD flush: PASS\n");

	// Phase 4: Randomized synthetic multi-regime sweep (tight & poisoned pitches, ST)
	{
		const uint32_t kNumCases = 20u;
		for (uint32_t ci = 0; ci < kNumCases; ++ci)
		{
			const bool do_hvs = (ci < 12u);
			const uint32_t max_dim = do_hvs ? 193u : 513u;
			const uint32_t wa = rng.range(1u, max_dim);
			const uint32_t ha = rng.range(1u, max_dim);
			const uint32_t wb = (ci % 4u == 0u) ? rng.range(1u, max_dim) : wa;
			const uint32_t hb = (ci % 4u == 0u) ? rng.range(1u, max_dim) : ha;
			const uint32_t epa = (ci & 1u) ? rng.range(1u, 37u) : 0u;
			const uint32_t epb = (ci & 1u) ? rng.range(1u, 37u) : 0u;
			const uint32_t regime = ci % 5u;

			image a, b;
			init_poisoned(a, wa, ha, epa, rng);
			init_poisoned(b, wb, hb, epb, rng);

			for (uint32_t y = 0; y < ha; ++y)
			{
				for (uint32_t x = 0; x < wa; ++x)
				{
					if (regime == 0u) // uniform random
					{
						const uint32_t v = rng.next();
						a(x, y).set((int)(v & 255u), (int)((v >> 8) & 255u), (int)((v >> 16) & 255u), (int)((v >> 24) & 255u));
					}
					else if (regime == 1u) // smooth gradient
					{
						a(x, y).set((int)((x * 255u) / basisu::maximum(1u, wa - 1u)),
							(int)((y * 255u) / basisu::maximum(1u, ha - 1u)),
							(int)(((x + y) * 127u) / basisu::maximum(1u, wa + ha - 2u)), 255);
					}
					else if (regime == 2u) // checkerboard / sharp edges
					{
						const int v = (((x >> 2) ^ (y >> 2)) & 1u) ? 240 : 16;
						a(x, y).set(v, 255 - v, (v * 3) & 255, (x & 1u) ? 255 : 0);
					}
					else if (regime == 3u) // constant with sparse noise
					{
						a(x, y).set(123, 45, 201, 255);
					}
					else // mixed 8x8 blocks
					{
						const uint32_t v = ((x >> 3) * 37u + (y >> 3) * 73u + (x & 7u) * 11u) & 255u;
						a(x, y).set((int)v, (int)((v ^ 0xAAu) & 255u), (int)((255u - v) & 255u), (int)((v * 5u) & 255u));
					}
				}
			}

			for (uint32_t y = 0; y < hb; ++y)
			{
				for (uint32_t x = 0; x < wb; ++x)
				{
					if (x < wa && y < ha && (regime == 1u || regime == 3u))
					{
						color_rgba c = a(x, y);
						if (regime == 1u || (rng.next() & 31u) == 0u)
						{
							const int d = (int)(rng.next() % 19u) - 9;
							c.r = (uint8_t)basisu::clamp<int>((int)c.r + d, 0, 255);
							c.g = (uint8_t)basisu::clamp<int>((int)c.g - d, 0, 255);
							c.b = (uint8_t)basisu::clamp<int>((int)c.b + (d / 2), 0, 255);
						}
						b(x, y) = c;
					}
					else
					{
						const uint32_t v = rng.next();
						b(x, y).set((int)(v & 255u), (int)((v >> 8) & 255u), (int)((v >> 16) & 255u), (int)((v >> 24) & 255u));
					}
				}
			}

			char lbl[64];
			snprintf(lbl, sizeof(lbl), "rand_%u_r%u_%ux%u_vs_%ux%u", ci, regime, wa, ha, wb, hb);
			if (!verify_pair(lbl, a, b, do_hvs, (ci == 0u), nullptr, nullptr))
				return false;
		}
	}
	printf("  [4/5] Randomized synthetic multi-regime sweep (20 shapes): PASS\n");

	// Phase 5: Opt-in Multi-Threaded LDR + HVS Tier-1/Tier-2 parity + maybe_fast verify wrapper + 512x512 benchmark
	{
		// 257x257 = 66,049 pixels >= 65,536-pixel LDR MT threshold, so both LDR MT and HVS MT Tier-1/2 execute!
		image a, b;
		init_poisoned(a, 257u, 257u, 11u, rng);
		init_poisoned(b, 257u, 257u, 7u, rng);
		for (uint32_t y = 0; y < 257u; ++y)
			for (uint32_t x = 0; x < 257u; ++x)
			{
				const uint32_t va = rng.next();
				const int dr = (int)(rng.next() % 15u) - 7;
				const int dg = (int)(rng.next() % 15u) - 7;
				const int db = (int)(rng.next() % 15u) - 7;
				const int r = (int)(va & 255u), g = (int)((va >> 8) & 255u), bl = (int)((va >> 16) & 255u), al = (int)((va >> 24) & 255u);
				a(x, y).set(r, g, bl, al);
				b(x, y).set(basisu::clamp(r + dr, 0, 255), basisu::clamp(g + dg, 0, 255), basisu::clamp(bl + db, 0, 255), al);
			}

		const uint32_t max_t = opts.m_max_threads;
		const bool mt_ran = (bool)opts.m_comp_params.m_multithreading && (max_t > 1u);
		const uint32_t t1 = mt_ran ? basisu::clamp<uint32_t>(max_t, 2u, 4u) : 1u;
		const uint32_t t2 = mt_ran ? basisu::clamp<uint32_t>(max_t, 2u, 8u) : 1u;
		const bool has_tier2 = mt_ran && (t2 > 6u);
		const metrics_simd_dispatch_counters pre_p5 = metrics_get_simd_dispatch_counters();
		if (mt_ran)
		{
			// Run pool1 and pool2 in separate scopes so live thread count never exceeds max_t.
			{
				job_pool pool1(t1);
				if (!verify_pair("mt_tier1_257x257", a, b, true, false, &pool1, nullptr))
					return false;
			}
			if (t2 > t1)
			{
				job_pool pool2(t2);
				if (!verify_pair(has_tier2 ? "mt_tier2_257x257" : "mt_tier1_hi_257x257", a, b, true, false, nullptr, &pool2))
					return false;
			}
		}
		else
		{
			if (!verify_pair("st_257x257", a, b, true, false, nullptr, nullptr))
				return false;
		}

		// Verify Phase 5 itself dispatched every tested backend (not just cumulative Phases 2-4)
		const metrics_simd_dispatch_counters post_p5 = metrics_get_simd_dispatch_counters();
		for (metrics_simd_backend bk : backends)
		{
			uint64_t dl = 0, dh = 0;
			if (bk == metrics_simd_backend::cScalar) { dl = post_p5.m_ldr_scalar - pre_p5.m_ldr_scalar; dh = post_p5.m_hvs_scalar - pre_p5.m_hvs_scalar; }
			if (bk == metrics_simd_backend::cSSE41)  { dl = post_p5.m_ldr_sse41  - pre_p5.m_ldr_sse41;  dh = post_p5.m_hvs_sse41  - pre_p5.m_hvs_sse41; }
			if (bk == metrics_simd_backend::cAVX2)   { dl = post_p5.m_ldr_avx2   - pre_p5.m_ldr_avx2;   dh = post_p5.m_hvs_avx2   - pre_p5.m_hvs_avx2; }
			if (bk == metrics_simd_backend::cNEON)   { dl = post_p5.m_ldr_neon   - pre_p5.m_ldr_neon;   dh = post_p5.m_hvs_neon   - pre_p5.m_hvs_neon; }
			if ((dl == 0) || (dh == 0))
			{
				error_printf("-test_metrics FAIL: Phase 5 dispatch delta zero for backend %s (ldr=%llu hvs=%llu)!\n",
					metrics_backend_name(bk), (unsigned long long)dl, (unsigned long long)dh);
				return false;
			}
		}

		// Verify *_maybe_fast(..., verify=true) wrappers directly
		ldr_image_metrics_all vm_ldr;
		psnr_hvs_metrics vm_hvs;
		if (!calc_ldr_image_metrics_all_maybe_fast(a, b, vm_ldr, 1, true) ||
			!psnr_hvs_compute_metrics_maybe_fast(a, b, vm_hvs, 1, true))
		{
			error_printf("-test_metrics FAIL: *_maybe_fast(verify=true) wrapper failed!\n");
			return false;
		}

		// Check dispatch counters for every tested backend (fail-closed against silent scalar fallback!)
		const metrics_simd_dispatch_counters cnt = metrics_get_simd_dispatch_counters();
		for (metrics_simd_backend bk : backends)
		{
			uint64_t lc = 0, hc = 0;
			if (bk == metrics_simd_backend::cScalar) { lc = cnt.m_ldr_scalar; hc = cnt.m_hvs_scalar; }
			if (bk == metrics_simd_backend::cSSE41)  { lc = cnt.m_ldr_sse41;  hc = cnt.m_hvs_sse41; }
			if (bk == metrics_simd_backend::cAVX2)   { lc = cnt.m_ldr_avx2;   hc = cnt.m_hvs_avx2; }
			if (bk == metrics_simd_backend::cNEON)   { lc = cnt.m_ldr_neon;   hc = cnt.m_hvs_neon; }
			if ((lc == 0) || (hc == 0))
			{
				error_printf("-test_metrics FAIL: dispatch counter zero for backend %s (ldr=%llu hvs=%llu)!\n",
					metrics_backend_name(bk), (unsigned long long)lc, (unsigned long long)hc);
				return false;
			}
		}
		if (!g_use_simd_if_available)
		{
			if (cnt.m_ldr_sse41 || cnt.m_ldr_avx2 || cnt.m_ldr_neon ||
				cnt.m_hvs_sse41 || cnt.m_hvs_avx2 || cnt.m_hvs_neon)
			{
				error_printf("-test_metrics FAIL: SIMD dispatch counters non-zero under -no_simd!\n");
				return false;
			}
		}

		// Quick 512x512 synthetic PSNR + timing readout across Oracle + every tested backend (Scalar, SSE4.1, AVX2, NEON)
		image ba(512, 512), bb(512, 512);
		for (uint32_t y = 0; y < 512u; ++y)
			for (uint32_t x = 0; x < 512u; ++x)
			{
				const int r = (int)((x * 3u + y * 5u) & 255u);
				const int g = (int)((x * 7u + y * 2u) & 255u);
				const int bl = (int)(((x ^ y) * 11u) & 255u);
				ba(x, y).set(r, g, bl, 255);
				bb(x, y).set(basisu::clamp(r + ((int)((x + y) & 7u) - 3), 0, 255),
					basisu::clamp(g - ((int)((x ^ y) & 7u) - 3), 0, 255),
					basisu::clamp(bl + ((int)(x & 3u) - 1), 0, 255), 255);
			}

		interval_timer tm;
		ldr_image_metrics_all o_b;
		psnr_hvs_metrics oh_b;
		tm.start(); run_oracle_all(ba, bb, o_b); const double t_ldr_o = tm.get_elapsed_ms();
		tm.start(); psnr_hvs_compute_metrics(ba, bb, oh_b); const double t_hvs_o = tm.get_elapsed_ms();

		struct bench_row
		{
			const char* name;
			ldr_image_metrics_all ldr;
			psnr_hvs_metrics hvs;
			double t_ldr_ms;
			double t_hvs_ms;
		};
		std::vector<bench_row> rows;
		rows.reserve(backends.size());
		for (metrics_simd_backend bk : backends)
		{
			bench_row row;
			row.name = metrics_backend_name(bk);
			tm.start();
			calc_ldr_image_metrics_all_fast_ex(ba, bb, row.ldr, bk, nullptr);
			row.t_ldr_ms = tm.get_elapsed_ms();

			tm.start();
			psnr_hvs_compute_metrics_fast_ex(ba, bb, row.hvs, bk, nullptr);
			row.t_hvs_ms = tm.get_elapsed_ms();

			if (!ldr_all_eq(o_b, row.ldr) || !hvs_eq_oracle(oh_b, row.hvs))
			{
				error_printf("-test_metrics FAIL: 512x512 benchmark pair mismatch on %s!\n", row.name);
				return false;
			}
			if (!rows.empty())
			{
				if (!hvs_eq_scalar_vs_simd(rows[0].hvs, row.hvs))
				{
					error_printf("-test_metrics FAIL: 512x512 benchmark HVS mismatch between %s and %s!\n", rows[0].name, row.name);
					return false;
				}
			}
			rows.push_back(row);
		}

		printf("  [5/5] %s + verify wrapper + dispatch counters: PASS\n",
			has_tier2 ? "MT LDR + HVS Tier-1/2" : (mt_ran ? "MT LDR + HVS Tier-1" : "ST only (multithreading disabled)"));
		printf("  Dispatch counts: ldr(sc=%llu sse=%llu avx2=%llu neon=%llu) hvs(sc=%llu sse=%llu avx2=%llu neon=%llu)\n",
			(unsigned long long)cnt.m_ldr_scalar, (unsigned long long)cnt.m_ldr_sse41,
			(unsigned long long)cnt.m_ldr_avx2, (unsigned long long)cnt.m_ldr_neon,
			(unsigned long long)cnt.m_hvs_scalar, (unsigned long long)cnt.m_hvs_sse41,
			(unsigned long long)cnt.m_hvs_avx2, (unsigned long long)cnt.m_hvs_neon);
		printf("  512x512 synthetic computed PSNRs & timings:\n");
		printf("    %-8s | LDR: RGB=%.6f RGBA=%.6f Y709=%.6f Y601=%.6f dB (%6.2fms, %5.1fx) | HVS: RGB=%.6f/%.6f Y601F=%.6f/%.6f dB (%6.2fms, %5.1fx)\n",
			"Oracle",
			o_b.m_rgb.m_psnr, o_b.m_rgba.m_psnr, o_b.m_y709.m_psnr, o_b.m_y601.m_psnr, t_ldr_o, 1.0,
			oh_b.m_rgb.m_psnr_hvs, oh_b.m_rgb.m_psnr_hvsm, oh_b.m_y_601_float.m_psnr_hvs, oh_b.m_y_601_float.m_psnr_hvsm, t_hvs_o, 1.0);
		for (const bench_row& row : rows)
		{
			printf("    %-8s | LDR: RGB=%.6f RGBA=%.6f Y709=%.6f Y601=%.6f dB (%6.2fms, %5.1fx) | HVS: RGB=%.6f/%.6f Y601F=%.6f/%.6f dB (%6.2fms, %5.1fx)\n",
				row.name,
				row.ldr.m_rgb.m_psnr, row.ldr.m_rgba.m_psnr, row.ldr.m_y709.m_psnr, row.ldr.m_y601.m_psnr,
				row.t_ldr_ms, row.t_ldr_ms > 0.0 ? t_ldr_o / row.t_ldr_ms : 0.0,
				row.hvs.m_rgb.m_psnr_hvs, row.hvs.m_rgb.m_psnr_hvsm, row.hvs.m_y_601_float.m_psnr_hvs, row.hvs.m_y_601_float.m_psnr_hvsm,
				row.t_hvs_ms, row.t_hvs_ms > 0.0 ? t_hvs_o / row.t_hvs_ms : 0.0);
		}
	}

	printf("-test_metrics PASSED (%u LDR checks, %u HVS checks, %.2f secs)\n",
		total_ldr_checks, total_hvs_checks, total_tm.get_elapsed_secs());
	fflush(stdout);
	return true;
}

static bool test_mode_all(command_line_params& opts)
{
	if (!opts.m_test_dir_explicit)
	{
		opts.m_test_file_dir = codec_test_root_prefix() + "test_files";
		opts.m_test_dir_explicit = true;
	}
	opts.m_xuastc_test_dump = false;
	opts.m_codec_filter.clear();

	struct test_entry
	{
		const char* m_pName;
		bool (*m_pFn)(command_line_params&);
	};

	const test_entry tests[] =
	{
		{ "-test_metrics",  test_mode_metrics },
		{ "-test",          test_mode_ldr },
		{ "-test_xuastc",   test_mode_xuastc_ldr },
		{ "-test_hdr_4x4",  test_mode_hdr_4x4_entry },
		{ "-test_hdr_6x6",  test_mode_hdr_6x6_entry },
		{ "-test_hdr_6x6i", test_mode_hdr_6x6i_entry },
		{ "-test_codecs",   test_codecs_run },
	};

	const uint32_t num_tests = (uint32_t)std::size(tests);
	double elapsed_secs[std::size(tests)] = {};

	interval_timer total_tm;
	total_tm.start();

	printf("\n============================================================\n");
	printf("-test_all: running %u built-in test suites (test_dir=\"%s\")\n", num_tests, opts.m_test_file_dir.c_str());
	printf("============================================================\n");
	fflush(stdout);

	for (uint32_t i = 0; i < num_tests; i++)
	{
		printf("\n============================================================\n");
		printf("-test_all [%u/%u]: START %s\n", i + 1, num_tests, tests[i].m_pName);
		printf("============================================================\n");
		fflush(stdout);

		interval_timer tm;
		tm.start();
		const bool ok = tests[i].m_pFn(opts);
		elapsed_secs[i] = tm.get_elapsed_secs();

		if (!ok)
		{
			error_printf("\n-test_all [%u/%u]: FAILED %s (%.2f secs) -- aborting remaining tests\n",
				i + 1, num_tests, tests[i].m_pName, elapsed_secs[i]);
			return false;
		}

		printf("\n-test_all [%u/%u]: PASSED %s (%.2f secs)\n",
			i + 1, num_tests, tests[i].m_pName, elapsed_secs[i]);
		fflush(stdout);
	}

	const double total_secs = total_tm.get_elapsed_secs();

	printf("\n============================================================\n");
	printf("-test_all SUMMARY: ALL %u TESTS SUCCEEDED\n", num_tests);
	printf("============================================================\n");
	for (uint32_t i = 0; i < num_tests; i++)
		printf("  [%u/%u] %-16s  PASSED  %8.2f secs\n", i + 1, num_tests, tests[i].m_pName, elapsed_secs[i]);
	printf("------------------------------------------------------------\n");
	printf("  %-22s  PASSED  %8.2f secs\n", "TOTAL", total_secs);
	printf("============================================================\n");
	fflush(stdout);

	return true;
}

#ifdef FORCE_SAN_FAILURE
static void force_san_failure()
{
	// Purposely do things that should trigger the address sanitizer
	int arr[5] = { 0, 1, 2, 3, 4 };
	printf("Out of bounds element: %d\n", arr[10]);

	//uint8_t* p = (uint8_t *)malloc(10);
	//p[10] = 99;

	//uint8_t* p = (uint8_t *)malloc(10);
	//free(p);
	//p[0] = 99;
}
#endif // FORCE_SAN_FAILURE

static bool peek_astc_file(const char* pFilename)
{
	fmt_printf("\nExamining .astc file: \"{}\"\n", pFilename);

	vector2D<astc_helpers::astc_block> blocks;
	uint32_t block_width, block_height, image_width, image_height;
	if (!read_astc_file(pFilename, blocks, block_width, block_height, image_width, image_height))
	{
		fmt_error_printf("Failed reading .astc file!\n");
		return false;
	}

	return display_astc_statistics(blocks, block_width, block_height, image_width, image_height, true);
}

static bool xuastc_ldr_decoder_fuzz_test()
{
	basisu::rand rnd;
	rnd.seed(1);

	const uint32_t N = 16;

	interval_timer itm;
	double total_time_a = 0, total_time_b = 0;

	for (uint32_t blk_size_index = 0; blk_size_index < astc_helpers::NUM_ASTC_BLOCK_SIZES; blk_size_index++)
	{
		const uint32_t bw = astc_helpers::g_astc_block_sizes[blk_size_index][0];
		const uint32_t bh = astc_helpers::g_astc_block_sizes[blk_size_index][1];

		fmt_printf("Testing block size {}x{}\n", bw, bh);

		const auto& trial_modes = basist::astc_ldr_t::g_encoder_trial_modes[blk_size_index];

		if (!trial_modes.size())
		{
			assert(0);
			return false;
		}

		for (uint32_t j = 0; j < trial_modes.size(); j++)
		{
			const auto& tm = trial_modes[j];

			astc_helpers::log_astc_block log_blk;
			log_blk.clear();

			const bool test_solid = rnd.irand(0, 63) == 0;

			log_blk.m_grid_width = (uint8_t)tm.m_grid_width;
			log_blk.m_grid_height = (uint8_t)tm.m_grid_height;
			
			log_blk.m_weight_ise_range = (uint8_t)tm.m_weight_ise_range;
			log_blk.m_endpoint_ise_range = (uint8_t)tm.m_endpoint_ise_range;
			
			log_blk.m_dual_plane = tm.m_ccs_index != -1;
			if (tm.m_ccs_index != -1)
				log_blk.m_color_component_selector = (uint8_t)tm.m_ccs_index;

			log_blk.m_num_partitions = (uint8_t)tm.m_num_parts;
			for (uint32_t s = 0; s < tm.m_num_parts; s++)
				log_blk.m_color_endpoint_modes[s] = (uint8_t)tm.m_cem;

			for (uint32_t k = 0; k < N; k++)
			{
				if (log_blk.m_num_partitions > 1)
					log_blk.m_partition_id = (uint16_t)rnd.irand(0, 1023);

				const uint32_t num_cem_endpoint_vals = astc_helpers::get_num_cem_values(tm.m_cem);
				const uint32_t total_cem_endpoint_vals = num_cem_endpoint_vals * log_blk.m_num_partitions;

				for (uint32_t i = 0; i < total_cem_endpoint_vals; i++)
					log_blk.m_endpoints[i] = (uint8_t)rnd.irand(0, astc_helpers::get_ise_levels(log_blk.m_endpoint_ise_range) - 1);

				const uint32_t num_weight_vals = (log_blk.m_dual_plane ? 2 : 1) * log_blk.m_grid_width * log_blk.m_grid_height;
				for (uint32_t i = 0; i < num_weight_vals; i++)
					log_blk.m_weights[i] = (uint8_t)rnd.irand(0, astc_helpers::get_ise_levels(log_blk.m_weight_ise_range) - 1);

				if (test_solid)
				{
					log_blk.clear();
					log_blk.m_solid_color_flag_ldr = true;
					
					uint32_t r = rnd.byte();
					uint32_t g = rnd.byte();
					uint32_t b = rnd.byte();
					uint32_t a = rnd.byte();

					log_blk.m_solid_color[0] = (uint16_t)((r << 8) | r);
					log_blk.m_solid_color[1] = (uint16_t)((g << 8) | g);
					log_blk.m_solid_color[2] = (uint16_t)((b << 8) | b);
					log_blk.m_solid_color[3] = (uint16_t)((a << 8) | a);
				}

				const bool srgb = rnd.bit();

				basist::color32 blk_a[astc_helpers::MAX_BLOCK_PIXELS];
				clear_obj(blk_a);

				itm.start();

				bool status_a = astc_helpers::decode_block(log_blk, blk_a, bw, bh, srgb ? astc_helpers::cDecodeModeSRGB8 : astc_helpers::cDecodeModeLDR8);
				if (!status_a)
				{
					error_printf("astc_helpers::decode_block() failed\n");
					return false;
				}

				total_time_a += itm.get_elapsed_secs();

				basist::color32 blk_b[astc_helpers::MAX_BLOCK_PIXELS];
				clear_obj(blk_b);

				itm.start();

				bool status_b = astc_helpers::decode_block_xuastc_ldr(log_blk, blk_b, bw, bh, srgb ? astc_helpers::cDecodeModeSRGB8 : astc_helpers::cDecodeModeLDR8);
				if (!status_b)
				{
					error_printf("astc_helpers::decode_block() failed\n");
					return false;
				}

				total_time_b += itm.get_elapsed_secs();
				
				for (uint32_t i = 0; i < bw * bh; i++)
				{
					if ((blk_a[i].r != blk_b[i].r) || (blk_a[i].g != blk_b[i].g) || (blk_a[i].b != blk_b[i].b) || (blk_a[i].a != blk_b[i].a))
					{
						error_printf("decode block mismatch\n");
						return false;
					}
				}

			} // k

		} // j

	} // blk_size_index

	printf("ASTC block decoder vs. XUASTC LDR block decoding fuzz test succeeded\n");
	fmt_printf("Total time A: {}, B: {}\n", total_time_a, total_time_b);

	return true;
}

[[maybe_unused]] static inline uint8_t get_601_y(int r, int g, int b)
{
	return (uint8_t)std::round(16.0f + 65.481f * (float)r / 255.0f + 128.553f * (float)g / 255.0f + 24.966f * (float)b / 255.0f);
}

// Calculates a proper average PSNR by converting each PSNR value to MSE, averaging the MSE values, and then converting back to PSNR. 
// This is necessary because PSNR is a logarithmic metric, so you can't just average the PSNR values directly.
float calc_average_psnr(const float* psnr_values, uint32_t count, float lossless_db_thresh)
{
	if (!count)
		return 0.0f;

	float mse_sum = 0.0;
	for (uint32_t i = 0; i < count; i++)
	{
		if (psnr_values[i] >= lossless_db_thresh)
			continue;

		mse_sum += powf(10.0f, -psnr_values[i] / 10.0f);
	}
	
	float mean_mse = mse_sum / (float)count;
	return (mean_mse > 0.0f) ? clamp<float>(-10.0f * log10f(mean_mse), 0.0f, 100.0f) : 100.0f;
}

static float print_psnr_stats(const float_vec &orig_psnrs, float lossless_db_thresh)
{
	const float avg_psnr = calc_average_psnr(orig_psnrs.get_ptr(), orig_psnrs.size_u32(), lossless_db_thresh);
	fmt_printf("  Average (from all MSE's): {3.3} dB\n", avg_psnr);

	uint32_t total_lossless = 0;
	float_vec psnrs;
	for (uint32_t i = 0; i < orig_psnrs.size(); i++)
	{
		if (orig_psnrs[i] >= lossless_db_thresh)
			total_lossless++;
		else
			psnrs.push_back(orig_psnrs[i]);
	}

	fmt_printf("  Total > {3.2} dB (lossless): {}, lossy: {}\n", lossless_db_thresh, total_lossless, psnrs.size_u32());
	fmt_printf("  Lossy-only statistics:\n");

	stats<float> psnrs_stats;
	psnrs_stats.calc(psnrs.size_u32(), psnrs.get_ptr(), 1, true);

	fmt_printf("  Average (of only lossy PSNR's): {3.3} dB\n", psnrs_stats.m_avg);
	fmt_printf("  Std dev: {3.3} dB, Skewness: {3.3} dB\n", psnrs_stats.m_std_dev, psnrs_stats.m_skewness);
	fmt_printf("  Min: {3.3} dB\n", psnrs_stats.m_min);
	fmt_printf("  Median: {3.3} dB at file index: {}\n", psnrs_stats.m_median, psnrs_stats.m_median_index + 1);
	fmt_printf("  Max: {3.3} dB\n", psnrs_stats.m_max);
	fmt_printf("  Avg 5% low: {3.3} dB\n", psnrs_stats.m_five_percent_lo);
	fmt_printf("  Avg 5% high: {3.3} dB\n", psnrs_stats.m_five_percent_hi);

	return avg_psnr;
}

struct benchmark_results
{
	benchmark_results()
	{
		clear();
	}

	void clear()
	{
		clear_obj(*this);
	}

	basist::basis_tex_format m_tex_fmt;
	uint32_t m_effort, m_quality, m_flags;

	uint32_t m_total_images;
	double m_total_time;
	uint64_t m_total_input_texels;
	uint64_t m_total_compressed_size;

	// LDR averages - all calculated from MSE's then converted to PSNR.
	float m_avg_rgba_psnr; 
	float m_avg_luma_709_psnr;
	float m_avg_y_hvs_psnr;
	float m_avg_y_hvsm_psnr;

	// HDR averages: native ASTC HDR + transcoded BC6H, each in linear half-float and log2 space
	// All calculated from MSE's then converted to PSNR.
	float m_avg_astc_hdr_psnr;
	float m_avg_astc_hdr_log2_psnr;
	float m_avg_bc6h_psnr;
	float m_avg_bc6h_log2_psnr;
};

// Parses a -benchmark_single format token (e.g. "XUASTC_LDR_4x4", "XUBC7", "ETC1S", "ASTC_LDR_6x6", "UASTC_LDR_4x4")
// into a basis_tex_format. Matches case-insensitively against basis_get_tex_format_name() with spaces normalized to
// underscores, so every codec the encoder supports (XUASTC LDR 4x4-12x12, XUBC7, ETC1S, ASTC LDR, etc.) is accepted.
// Returns false if no format matches.
static bool parse_benchmark_tex_format(const std::string& s, basist::basis_tex_format& out_fmt)
{
	auto normalize = [](std::string v) -> std::string
	{
		for (char& c : v)
			c = (c == ' ') ? '_' : (char)toupper((uint8_t)c);
		return v;
	};

	const std::string want(normalize(s));

	for (uint32_t i = 0; i < (uint32_t)basist::basis_tex_format::cTotalFormats; i++)
	{
		const basist::basis_tex_format fmt = (basist::basis_tex_format)i;
		if (!basisu::basis_tex_format_is_encodable(fmt))
			continue; // KTX2-read-only formats (BC1-7, BC6H, standard ASTC HDR 4x4-12x12): the encoder can't produce them
		if (normalize(basist::basis_get_tex_format_name(fmt)) == want)
		{
			out_fmt = fmt;
			return true;
		}
	}

	return false;
}

[[maybe_unused]] static bool codec_benchmark(
	const command_line_params& opts, // threading: -no_multithreading, -max_threads (see test_basis_compress())
	const std::string &base_filename, //("<test_images>/photo_png/kodim");
	const uint32_t first_test_file_index,// = 1;
	const uint32_t last_test_file_index,// = 166,
	basist::basis_tex_format tex_fmt, // = basist::basis_tex_format::cXUASTC_LDR_6x6;
	uint32_t effort_level, uint32_t quality_level, uint32_t flags,
	bool srgb_flag, // true = sRGB/perceptual metrics, false = linear
	benchmark_results &results)
{
	results.m_tex_fmt = tex_fmt;
	results.m_effort = effort_level;
	results.m_quality = quality_level;
	results.m_flags = flags;

	fmt_printf("Base filename: {}, first file index: {}, last file index: {}\n", base_filename, first_test_file_index, last_test_file_index);

	fmt_printf("Testing tex fmt: {}, Flags: 0x{X}, Effort: {}, Quality: {}\n", (uint32_t)tex_fmt, flags, effort_level, quality_level);

	const bool is_hdr = basist::basis_tex_format_is_hdr(tex_fmt);

	// sRGB vs. linear metrics only applies to LDR; HDR metrics are always linear half-float / log2, so don't set the
	// sRGB flag or print the metric mode for HDR.
	const bool srgb_metrics = srgb_flag && !is_hdr;
	if (!is_hdr)
		fmt_printf("Using {} metrics\n", srgb_metrics ? "sRGB (perceptual)" : "linear");

	interval_timer tm;
	tm.start();

	// LDR metrics
	float_vec rgba_psnrs, luma_709_psnrs, y_hvs_psnr, y_hvsm_psnr;
	// HDR metrics: native ASTC HDR and transcoded BC6H RGB PSNRs, in linear half-float and log2 space
	float_vec astc_hdr_psnrs, astc_hdr_log2_psnrs, bc6h_psnrs, bc6h_log2_psnrs;

	uint64_t total_compressed_size = 0;
	uint64_t total_input_texels = 0;

	uint32_t flags_and_quality = (opts.m_comp_params.m_multithreading ? cFlagThreaded : 0u) | (srgb_metrics ? cFlagSRGB : 0u) | flags;

	const uint32_t total_test_images = (last_test_file_index - first_test_file_index) + 1;

	for (uint32_t file_index = first_test_file_index; file_index <= last_test_file_index; file_index++)
	{
		// HDR formats benchmark against .exr inputs (loaded as float images); LDR against .png. The LDR sets (e.g.
		// kodimNN.png) use 2-digit zero-padded indices. The default HDR set maps indices 1..6 to the 6 descriptive
		// EXR files in test_files/; custom -benchmark_path prefixes load <prefix>N.exr (unpadded).
		std::string filename(base_filename);
		static const char* const s_default_hdr_files[6] = {
			"yucca.exr", "memorial.exr", "GammaChart2.exr", "Desk.exr", "backyard.exr", "atrium.exr"
		};
		if (is_hdr && !opts.m_benchmark_path_set && (file_index >= 1) && (file_index <= 6))
		{
			filename += s_default_hdr_files[file_index - 1];
		}
		else
		{
			const char* pExt = is_hdr ? ".exr" : ".png";
			if (!is_hdr && (file_index < 10))
				filename += fmt_string("{02}{}", file_index, pExt);
			else
				filename += fmt_string("{}{}", file_index, pExt);
		}

		image orig_img;
		imagef orig_imgf;
		uint32_t width = 0, height = 0;
		bool has_alpha = false;

		if (is_hdr)
		{
			if (!load_image_hdr(filename.c_str(), orig_imgf))
			{
				fmt_error_printf("Failed to load HDR image file {}\n", filename);
				return false;
			}
			width = orig_imgf.get_width();
			height = orig_imgf.get_height();
		}
		else
		{
			if (!load_png(filename, orig_img))
			{
				fmt_error_printf("Failed to load image file {}\n", filename);
				return false;
			}
			width = orig_img.get_width();
			height = orig_img.get_height();
			has_alpha = orig_img.has_alpha();
		}

		fmt_printf("---- Loading image {}, {}x{}, has_alpha: {}\n", filename, width, height, has_alpha);

		size_t data_size = 0;
		basisu::image_stats stats;

		// HDR uses the imagef (float) basis_compress2 overload; LDR uses the 8-bit image overload.
		void* pData;
		if (is_hdr)
		{
			basisu::vector<imagef> source_images_hdr;
			source_images_hdr.push_back(orig_imgf);
			pData = test_basis_compress(opts, tex_fmt, nullptr, &source_images_hdr, flags_and_quality, 0.0f, &data_size, (flags & cFlagPrintStats) ? &stats : nullptr, quality_level, effort_level);
		}
		else
		{
			basisu::vector<image> source_images;
			source_images.push_back(orig_img);
			pData = test_basis_compress(opts, tex_fmt, &source_images, nullptr, flags_and_quality, 0.0f, &data_size, (flags & cFlagPrintStats) ? &stats : nullptr, quality_level, effort_level);
		}

		if (!pData)
		{
			error_printf("basis_compress() failed!\n");
			return false;
		}

		basis_free_data(pData);

		const double bpp = ((double)data_size * 8.0f) / (double)(width * height);

		if (is_hdr)
		{
			// HDR: native ASTC HDR + transcoded BC6H RGB PSNRs, each in linear half-float and log2 space (see image_stats).
			const float astc_hdr_psnr = stats.m_basis_rgb_avg_psnr;
			const float astc_hdr_log2_psnr = stats.m_basis_rgb_avg_astc_hdr_log2_psnr;
			const float bc6h_psnr = stats.m_basis_rgb_avg_bc6h_psnr;
			const float bc6h_log2_psnr = stats.m_basis_rgb_avg_bc6h_log2_psnr;

			fmt_printf("Size: {}, bpp: {}, ASTC HDR RGB PSNR: {3.3} dB (log2: {3.3}), BC6H RGB PSNR: {3.3} dB (log2: {3.3})\n",
				(uint64_t)data_size, bpp, astc_hdr_psnr, astc_hdr_log2_psnr, bc6h_psnr, bc6h_log2_psnr);

			astc_hdr_psnrs.push_back(astc_hdr_psnr);
			astc_hdr_log2_psnrs.push_back(astc_hdr_log2_psnr);
			bc6h_psnrs.push_back(bc6h_psnr);
			bc6h_log2_psnrs.push_back(bc6h_log2_psnr);
		}
		else
		{
			// XUBC7 is a native BC7 codec, so its native RGBA/Luma quality lives in the m_bc7_* stats; the m_basis_* stats
			// for XUBC7 reflect the ASTC LDR 4x4 transcode, not the native output. All other codecs use the m_basis_* stats.
			const bool is_xubc7 = (tex_fmt == basist::basis_tex_format::cXUBC7);
			const float rgba_psnr = is_xubc7 ? stats.m_bc7_rgba_avg_psnr : stats.m_basis_rgba_avg_psnr;
			const float luma_709_psnr = is_xubc7 ? stats.m_bc7_luma_709_psnr : stats.m_basis_luma_709_psnr;
			const psnr_hvs_metrics& hvs = is_xubc7 ? stats.m_hvs_metrics_bc7 : stats.m_hvs_metrics;

			fmt_printf("Size: {}, bpp: {}, RGBA PSNR: {3.3} dB, Luma 709 PSNR: {3.3} dB, Y PSNR-HVS: {3.3} dB, Y PSNR-HVS-M: {3.3} dB\n",
				(uint64_t)data_size,
				bpp,
				rgba_psnr,
				luma_709_psnr,
				hvs.m_y_601_float.m_psnr_hvs,
				hvs.m_y_601_float.m_psnr_hvsm);

			rgba_psnrs.push_back(rgba_psnr);
			luma_709_psnrs.push_back(luma_709_psnr);
			y_hvs_psnr.push_back((float)hvs.m_y_601_float.m_psnr_hvs);
			y_hvsm_psnr.push_back((float)hvs.m_y_601_float.m_psnr_hvsm);
		}

		total_compressed_size += data_size;
		total_input_texels += (uint64_t)width * (uint64_t)height;

	} // file_index

	const double total_time = tm.get_elapsed_secs();
	
	fmt_printf("\n-------------------------\n");
	
	fmt_printf("tex fmt: {}, Flags: 0x{X}, Effort: {}, Quality: {}\n", (uint32_t)tex_fmt, flags_and_quality, effort_level, quality_level);

	fmt_printf("Total time: {3.3} secs, average time per image: {3.3} secs\n", total_time, total_time / (double)total_test_images);

	fmt_printf("Total input texels: {} megapixels, total compressed size: {} mebibytes, average bpp: {3.3}\n", (double)total_input_texels / (1e+6), (double)total_compressed_size / (1024.0f * 1024.0f), ((double)total_compressed_size * 8.0f) / (double)total_input_texels);

	results.m_total_images = total_test_images;
	results.m_total_input_texels = total_input_texels;
	results.m_total_compressed_size = total_compressed_size;
	results.m_total_time = total_time;

	if (is_hdr)
	{
		fmt_printf("\nASTC HDR RGB PSNR:\n");
		results.m_avg_astc_hdr_psnr = print_psnr_stats(astc_hdr_psnrs, 100.0f);

		fmt_printf("\nASTC HDR RGB log2 PSNR:\n");
		results.m_avg_astc_hdr_log2_psnr = print_psnr_stats(astc_hdr_log2_psnrs, 100.0f);

		fmt_printf("\nBC6H RGB PSNR:\n");
		results.m_avg_bc6h_psnr = print_psnr_stats(bc6h_psnrs, 100.0f);

		fmt_printf("\nBC6H RGB log2 PSNR:\n");
		results.m_avg_bc6h_log2_psnr = print_psnr_stats(bc6h_log2_psnrs, 100.0f);
	}
	else
	{
		fmt_printf("\nRGBA PSNR:\n");
		results.m_avg_rgba_psnr = print_psnr_stats(rgba_psnrs, 100.0f);

		fmt_printf("\nLuma 709 PSNR:\n");
		results.m_avg_luma_709_psnr = print_psnr_stats(luma_709_psnrs, 100.0f);

		fmt_printf("\nY PSNR-HVS:\n");
		results.m_avg_y_hvs_psnr = print_psnr_stats(y_hvs_psnr, PSNR_HVS_LOSSLESS_DB);

		fmt_printf("\nY PSNR-HVSM:\n");
		results.m_avg_y_hvsm_psnr = print_psnr_stats(y_hvsm_psnr, PSNR_HVS_LOSSLESS_DB);
	}

	return true;
}

// -benchmark_single <FORMAT> <EFFORT> <QUALITY>: single codec_benchmark() run over a numbered image set.
// LDR loads <prefix>NN.png (zero-padded); HDR loads the 6 default test_files/*.exr images by default, or <prefix>N.exr
// (not padded) when -benchmark_path is set. Defaults: LDR "../test_files/kodim" 1..24, HDR "../test_files/" 1..6 (used
// only when -benchmark_path / -benchmark_range aren't given). Override via -benchmark_path and -benchmark_range MIN MAX.
// LDR metrics are sRGB/perceptual by default (-benchmark_linear selects linear); HDR metrics are always linear half-float / log2.
// -benchmark_xubc7_encoder [0,7] selects the XUBC7 BC7 base encoder (0=bc7f, 1-7=bc7e_scalar level 0-6; XUBC7 only).
// -benchmark_xuastc_profile [0,3] selects the XUASTC LDR entropy syntax/profile (0=full arith, 1=hybrid, 2=full zstd; XUASTC only).
// FORMAT/EFFORT/QUALITY come from the command line. Not in the help text yet.
// Example: basisu -benchmark_single XUBC7 9 100 [-benchmark_path <prefix>] [-benchmark_range 1 24] [-benchmark_linear] [-benchmark_xubc7_encoder 4] [-benchmark_xuastc_profile 2]
// For HDR codecs, if the user didn't explicitly override the image path/range, switch from the LDR kodim default to the
// HDR default set ("../test_files/{yucca,memorial,GammaChart2,Desk,backyard,atrium}.exr", indices 1..6). LDR keeps its existing defaults.
static void apply_hdr_benchmark_image_defaults(command_line_params& opts)
{
	if (!basist::basis_tex_format_is_hdr(opts.m_benchmark_fmt))
		return;
	if (!opts.m_benchmark_path_set)
		opts.m_benchmark_path = "../test_files/";
	if (!opts.m_benchmark_range_set)
	{
		opts.m_benchmark_first = 1;
		opts.m_benchmark_last = 6;
	}
}

// Packs the benchmark flag set (KTX2 + UASTC supercompression + print stats/status + the XUBC7 base encoder and XUASTC
// profile selections) and runs one codec_benchmark() over the configured image set. Shared by -benchmark_single and -benchmark_sweep.
static bool run_one_benchmark(const command_line_params& opts,
	basist::basis_tex_format fmt, uint32_t effort, uint32_t quality, benchmark_results& results)
{
	// XUBC7-only: pack the BC7 base encoder selection into the high flag bits (0=bc7f, 1-7=bc7e_scalar level 0-6); ignored for other formats.
	const uint32_t xubc7_encoder_flags = (opts.m_benchmark_xubc7_encoder & cFlagXUBC7BaseEncoderMask) << cFlagXUBC7BaseEncoderShift;
	// XUASTC-only: pack the LDR entropy syntax/profile (0=full arith, 1=hybrid, 2=full zstd, 3=uncompressed); ignored for other formats.
	const uint32_t xuastc_profile_flags = (opts.m_benchmark_xuastc_profile & cFlagXUASTCLDRSyntaxMask) << cFlagXUASTCLDRSyntaxShift;
	return codec_benchmark(opts, opts.m_benchmark_path, opts.m_benchmark_first, opts.m_benchmark_last,
		fmt, effort, quality,
		cFlagKTX2 | cFlagKTX2UASTCSuperCompression | cFlagPrintStats | cFlagPrintStatus | xubc7_encoder_flags | xuastc_profile_flags,
		!opts.m_benchmark_linear, // sRGB metrics by default; -benchmark_linear selects linear
		results);
}

static bool benchmark_single_mode(command_line_params& opts)
{
	apply_hdr_benchmark_image_defaults(opts);
	benchmark_results bres;
	return run_one_benchmark(opts, opts.m_benchmark_fmt, opts.m_benchmark_effort, opts.m_benchmark_quality, bres);
}

// Maps a square-block-size sweep index [0,5] (0=4x4,1=5x5,2=6x6,3=8x8,4=10x10,5=12x12) to the basis_tex_format in
// base_fmt's family. Only XUASTC LDR and ASTC LDR have selectable block sizes; returns false for any other family.
static bool benchmark_block_index_to_fmt(basist::basis_tex_format base_fmt, uint32_t square_index, basist::basis_tex_format& out_fmt)
{
	typedef basist::basis_tex_format tf;

	const bool is_xuastc = basist::basis_tex_format_is_xuastc_ldr(base_fmt);
	const bool is_astc = basist::basis_tex_format_is_astc_ldr(base_fmt);
	if (!is_xuastc && !is_astc)
		return false;

	switch (square_index)
	{
	case 0: out_fmt = is_xuastc ? tf::cXUASTC_LDR_4x4   : tf::cASTC_LDR_4x4;   return true;
	case 1: out_fmt = is_xuastc ? tf::cXUASTC_LDR_5x5   : tf::cASTC_LDR_5x5;   return true;
	case 2: out_fmt = is_xuastc ? tf::cXUASTC_LDR_6x6   : tf::cASTC_LDR_6x6;   return true;
	case 3: out_fmt = is_xuastc ? tf::cXUASTC_LDR_8x8   : tf::cASTC_LDR_8x8;   return true;
	case 4: out_fmt = is_xuastc ? tf::cXUASTC_LDR_10x10 : tf::cASTC_LDR_10x10; return true;
	case 5: out_fmt = is_xuastc ? tf::cXUASTC_LDR_12x12 : tf::cASTC_LDR_12x12; return true;
	default: return false;
	}
}

// -benchmark_sweep <FORMAT>: sweeps any combination of block size, effort, and quality for one codec, writing a CSV
// (one row per combination) for spreadsheet analysis. Axis ranges (inclusive low/high): -benchmark_sweep_block [0,5]
// (square sizes 4x4..12x12; XUASTC_LDR/ASTC_LDR only - error otherwise; if omitted, FORMAT's own block size is used and
// no block sweep happens), -benchmark_sweep_effort [0,10] (default 3 3), -benchmark_sweep_quality [0,10] (quality =
// clamp(q*10,1,100); default 10 10 => quality 100). Loop order is block (major), then effort, then quality (minor).
// Metrics: LDR = RGBA + Y PSNR-HVS-M; HDR = non-log2 ASTC HDR RGB PSNR. Output CSV via -benchmark_sweep_csv (default
// "benchmark_sweep.csv"). Other -benchmark_* options apply per run.
// Not in the help text yet. Example: basisu -benchmark_sweep XUASTC_LDR_6x6 -benchmark_sweep_block 0 5 -benchmark_sweep_quality 0 10
static bool benchmark_sweep_mode(command_line_params& opts)
{
	apply_hdr_benchmark_image_defaults(opts);

	const basist::basis_tex_format base_fmt = opts.m_benchmark_fmt;
	const bool is_hdr = basist::basis_tex_format_is_hdr(base_fmt);
	const bool block_family = basist::basis_tex_format_is_xuastc_ldr(base_fmt) || basist::basis_tex_format_is_astc_ldr(base_fmt);

	// Build the block-size axis. If -benchmark_sweep_block was given, sweep square block-size indices [lo,hi] within the
	// codec's family. If it was NOT given, default to exactly the codec/block size specified (e.g. XUASTC_LDR_6x6 stays 6x6,
	// ETC1S/XUBC7/HDR stay as-is) - no block sweep.
	basisu::vector<basist::basis_tex_format> block_fmts;
	if (opts.m_benchmark_sweep_block_set)
	{
		if (!block_family)
		{
			fmt_error_printf("-benchmark_sweep_block requires an XUASTC_LDR or ASTC_LDR codec family\n");
			return false;
		}
		uint32_t blo = opts.m_benchmark_sweep_block_lo, bhi = opts.m_benchmark_sweep_block_hi;
		if (blo > bhi) std::swap(blo, bhi);
		for (uint32_t b = blo; b <= bhi; b++)
		{
			basist::basis_tex_format f;
			if (!benchmark_block_index_to_fmt(base_fmt, b, f))
			{
				fmt_error_printf("-benchmark_sweep: invalid block size index {}\n", b);
				return false;
			}
			block_fmts.push_back(f);
		}
	}
	else
	{
		block_fmts.push_back(base_fmt); // default: the exact codec/block size specified
	}

	uint32_t elo = opts.m_benchmark_sweep_effort_lo, ehi = opts.m_benchmark_sweep_effort_hi;
	if (elo > ehi) std::swap(elo, ehi);
	uint32_t qlo = opts.m_benchmark_sweep_quality_lo, qhi = opts.m_benchmark_sweep_quality_hi;
	if (qlo > qhi) std::swap(qlo, qhi);

	const uint32_t num_blocks = (uint32_t)block_fmts.size();
	const uint32_t num_efforts = (ehi - elo) + 1;
	const uint32_t num_qualities = (qhi - qlo) + 1;

	// Announce the actual sweep up front. With -benchmark_sweep_block the block axis sweeps square sizes within the codec's
	// family (XUASTC/ASTC only; everything else is fixed 4x4); without it, the codec's own block size is used.
	fmt_printf("Benchmark sweep: codec {}, {} block size(s), effort {}..{}, quality(x10) {}..{}, {} runs total\n",
		basist::basis_get_tex_format_name(base_fmt), num_blocks, elo, ehi, qlo, qhi, num_blocks * num_efforts * num_qualities);
	for (uint32_t bi = 0; bi < num_blocks; bi++)
	{
		uint32_t bw = 0, bh = 0;
		basist::get_basis_tex_format_block_size(block_fmts[bi], bw, bh);
		fmt_printf("  block[{}]: {} ({}x{})\n", bi, basist::basis_get_tex_format_name(block_fmts[bi]), bw, bh);
	}

	// Open the CSV up front so a bad path fails before the (potentially long) sweep runs.
	FILE* pFile = fopen(opts.m_benchmark_sweep_csv.c_str(), "w");
	if (!pFile)
	{
		fmt_error_printf("Failed to open output CSV file \"{}\" for writing!\n", opts.m_benchmark_sweep_csv);
		return false;
	}

	if (is_hdr)
	{
		// HDR metrics are always linear half-float / log2 (sRGB vs linear doesn't apply), so no metrics field.
		fmt_fprintf(pFile, "// codec: {}, images: {}N.exr indices {}..{}\n",
			basist::basis_get_tex_format_name(base_fmt), opts.m_benchmark_path, opts.m_benchmark_first, opts.m_benchmark_last);
		fmt_fprintf(pFile, "// fmt, block, effort, quality, bitrate, astc_hdr_rgb_psnr\n");
	}
	else
	{
		fmt_fprintf(pFile, "// codec: {}, metrics: {}, images: {}NN.png indices {}..{}\n",
			basist::basis_get_tex_format_name(base_fmt), opts.m_benchmark_linear ? "linear" : "sRGB (perceptual)",
			opts.m_benchmark_path, opts.m_benchmark_first, opts.m_benchmark_last);
		fmt_fprintf(pFile, "// fmt, block, effort, quality, bitrate, rgba_psnr, y_hvsm_psnr\n");
	}

	// Run all combinations, storing results in a 3D [block][effort][quality] array, then write the CSV (one row per
	// combination; loop order block major, then effort, then quality).
	basisu::vector<basisu::vector<basisu::vector<benchmark_results>>> results;
	results.resize(num_blocks);

	for (uint32_t bi = 0; bi < num_blocks; bi++)
	{
		results[bi].resize(num_efforts);
		for (uint32_t ei = 0; ei < num_efforts; ei++)
		{
			results[bi][ei].resize(num_qualities);
			for (uint32_t qi = 0; qi < num_qualities; qi++)
			{
				const uint32_t effort = elo + ei;
				const uint32_t quality = (uint32_t)clamp<int>((int)(qlo + qi) * 10, 1, 100);

				if (!run_one_benchmark(opts, block_fmts[bi], effort, quality, results[bi][ei][qi]))
				{
					fclose(pFile);
					return false;
				}
			}
		}
	}

	for (uint32_t bi = 0; bi < num_blocks; bi++)
	{
		for (uint32_t ei = 0; ei < num_efforts; ei++)
		{
			for (uint32_t qi = 0; qi < num_qualities; qi++)
			{
				const benchmark_results& r = results[bi][ei][qi];

				uint32_t bw = 0, bh = 0;
				basist::get_basis_tex_format_block_size(r.m_tex_fmt, bw, bh);
				const double bitrate = (double)r.m_total_compressed_size * 8.0 / (double)r.m_total_input_texels;

				if (is_hdr)
					fmt_fprintf(pFile, "{}, {}x{}, {}, {}, {3.4}, {3.4}\n",
						basist::basis_get_tex_format_name(r.m_tex_fmt), bw, bh, r.m_effort, r.m_quality, bitrate, r.m_avg_astc_hdr_psnr);
				else
					fmt_fprintf(pFile, "{}, {}x{}, {}, {}, {3.4}, {3.4}, {3.4}\n",
						basist::basis_get_tex_format_name(r.m_tex_fmt), bw, bh, r.m_effort, r.m_quality, bitrate, r.m_avg_rgba_psnr, r.m_avg_y_hvsm_psnr);
			}
		}
	}

	fclose(pFile);

	fmt_printf("Wrote benchmark sweep CSV \"{}\"\n", opts.m_benchmark_sweep_csv);
	return true;
}

// -rt_encode: encodes an LDR image with basist::basisu_rt_encode_image() (real-time raster -> GPU 4x4 block encoding, see basisu_transcoder.h), writes the
// .ktx (or, BC formats only, .dds) file and prints per channel PSNR (decoded with unpack_block()) and the speed. -rt_threads N also encodes with an
// N thread job pool (rt_encode_params::m_allow_job_pool) and checks that the output is byte-identical to the serial output.
struct rt_tool_format
{
	const char* m_pName;
	basist::transcoder_texture_format m_fmt;	// etc1x2: cTFETC1_RGB
	bool m_etc1x2;
};

static const rt_tool_format g_rt_tool_formats[] =
{
	{ "bc1", basist::transcoder_texture_format::cTFBC1_RGB, false }, { "bc2", basist::transcoder_texture_format::cTFBC2_RGBA, false },
	{ "bc3", basist::transcoder_texture_format::cTFBC3_RGBA, false },
	{ "bc4", basist::transcoder_texture_format::cTFBC4_R, false }, { "bc5", basist::transcoder_texture_format::cTFBC5_RG, false },
	{ "bc7", basist::transcoder_texture_format::cTFBC7_RGBA, false }, { "etc1", basist::transcoder_texture_format::cTFETC1_RGB, false },
	{ "etc1x2", basist::transcoder_texture_format::cTFETC1_RGB, true }, { "etc2_rgb", basist::transcoder_texture_format::cTFETC2_RGB, false },
	{ "etc2_rgba", basist::transcoder_texture_format::cTFETC2_RGBA, false }, { "astc4x4", basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, false },
	{ "eac_r11", basist::transcoder_texture_format::cTFETC2_EAC_R11, false }, { "eac_rg11", basist::transcoder_texture_format::cTFETC2_EAC_RG11, false },
};

// Parses a 4 character [rgba] / [0123] swizzle (the -swizzle option's syntax).
static bool rt_tool_parse_swizzle(const char* pSwizzle, uint8_t* pDst)
{
	if (strlen(pSwizzle) != 4)
		return false;
	for (int i = 0; i < 4; ++i)
	{
		const char c = (char)tolower((unsigned char)pSwizzle[i]);
		if ((c == 'r') || (c == '0')) pDst[i] = 0;
		else if ((c == 'g') || (c == '1')) pDst[i] = 1;
		else if ((c == 'b') || (c == '2')) pDst[i] = 2;
		else if ((c == 'a') || (c == '3')) pDst[i] = 3;
		else return false;
	}
	return true;
}

static bool rt_encode_tool(int argc, const char* argv[], int rt_encode_arg_index)
{
	const char* pUsage = "Usage: basisu -rt_encode -rt_format <bc1|bc2|bc3|bc4|bc5|bc7|etc1|etc1x2|etc2_rgb|etc2_rgba|astc4x4|eac_r11|eac_rg11> [-swizzle rgba]\n"
		"  [-rt_comps 1-4] [-rt_hq] [-rt_no_full_etc2] [-rt_exact_opaque_alpha] [-rt_threads N] [-output_file out.ktx|out.dds] input_image\n"
		"  -rt_exact_opaque_alpha: BC7: opaque blocks decode alpha 255 exactly (rt_encode_params::m_bc7_exact_opaque_alpha)\n";
	const rt_tool_format* pFmt = nullptr;
	basist::rt_encode_params params;
	uint32_t comps = 0, threads = 0;
	std::string in_filename, out_filename;

	for (int i = rt_encode_arg_index + 1; i < argc; i++)
	{
		const char* pArg = argv[i];
		const bool has_arg = (i + 1) < argc;
		if ((opt_match(pArg, "-rt_format")) && (has_arg))
		{
			const char* pName = argv[++i];
			pFmt = nullptr;	// a later -rt_format must not keep an earlier valid one when its own name is bad
			for (const rt_tool_format& f : g_rt_tool_formats)
				if (!strcasecmp(pName, f.m_pName))
					pFmt = &f;
			if (!pFmt)
			{
				fmt_error_printf("Unknown -rt_format \"{}\"\n{}", pName, pUsage);
				return false;
			}
		}
		else if ((opt_match(pArg, "-swizzle")) && (has_arg))
		{
			if (!rt_tool_parse_swizzle(argv[++i], params.m_swizzle))
			{
				fmt_error_printf("Swizzle requires exactly 4 characters, each one of [rgba] or [0123]\n");
				return false;
			}
		}
		else if ((opt_match(pArg, "-rt_comps")) && (has_arg))
		{
			std::string err;
			int v;
			if (!parse_opt_int(pArg, argv[++i], 1, 4, v, err))
			{
				fmt_error_printf("{}\n", err);
				return false;
			}
			comps = (uint32_t)v;
		}
		else if (opt_match(pArg, "-rt_hq"))
			params.set_high_quality(true);
		else if (opt_match(pArg, "-rt_no_full_etc2"))
			params.m_full_etc2 = false;
		else if (opt_match(pArg, "-rt_exact_opaque_alpha"))
			params.m_bc7_exact_opaque_alpha = true;
		else if ((opt_match(pArg, "-rt_threads")) && (has_arg))
		{
			std::string err;
			int v;
			if (!parse_opt_int(pArg, argv[++i], 1, 256, v, err))
			{
				fmt_error_printf("{}\n", err);
				return false;
			}
			threads = (uint32_t)v;
		}
		else if ((opt_match(pArg, {"-output_file", "-out_file"})) && (has_arg))
			out_filename = argv[++i];
		else if (opt_match(pArg, {"-no_simd", "-no_sse"}))
		{
			if (g_use_simd_if_available)
			{
				fmt_error_printf("{} was not applied before library initialization (place it earlier on the command line).\n", pArg);
				return false;
			}
			continue; // already applied before basisu_encoder_init() by prescan_init_options()
		}
		else if (strcmp(pArg, "--") == 0)
		{
			if ((i + 2 != argc) || in_filename.size() || (argv[i + 1][0] == '\0'))
			{
				fmt_error_printf("Expected a single input filename after \"--\"\n{}", pUsage);
				return false;
			}
			in_filename = argv[++i];
			break;
		}
		else if ((pArg[0] != '\0') && (pArg[0] != '-') && (!in_filename.size()))
			in_filename = pArg;
		else
		{
			fmt_error_printf("Unknown or incomplete -rt_encode option \"{}\"\n{}", pArg, pUsage);
			return false;
		}
	}
	if ((!pFmt) || (!in_filename.size()))
	{
		fmt_error_printf("{}", pUsage);
		return false;
	}
	if (!basist::basisu_rt_encode_is_format_supported(pFmt->m_fmt))
	{
		fmt_error_printf("-rt_format {} isn't supported by this build of the transcoder\n", pFmt->m_pName);
		return false;
	}
	if ((params.m_bc7_exact_opaque_alpha) && (pFmt->m_fmt != basist::transcoder_texture_format::cTFBC7_RGBA))
	{
		fmt_error_printf("-rt_exact_opaque_alpha is only for -rt_format bc7\n");
		return false;
	}

	// The output file(s), checked before encoding: .ktx (any target) or .dds (BC formats only, write_dds_file()).
	if (!out_filename.size())
	{
		std::string base;
		if (!string_get_filename(in_filename.c_str(), base))
			base = "out";
		string_remove_extension(base);
		out_filename = base + std::string("_rt_") + pFmt->m_pName + ".ktx";
	}
	const std::string out_ext = string_tolower(string_get_extension(out_filename));
	const bool is_bc = (pFmt->m_fmt == basist::transcoder_texture_format::cTFBC1_RGB) || (pFmt->m_fmt == basist::transcoder_texture_format::cTFBC2_RGBA) ||
		(pFmt->m_fmt == basist::transcoder_texture_format::cTFBC3_RGBA) || (pFmt->m_fmt == basist::transcoder_texture_format::cTFBC4_R) ||
		(pFmt->m_fmt == basist::transcoder_texture_format::cTFBC5_RG) || (pFmt->m_fmt == basist::transcoder_texture_format::cTFBC7_RGBA);
	if ((out_ext != "ktx") && ((out_ext != "dds") || (!is_bc)))
	{
		fmt_error_printf("-output_file must end in .ktx (or, for the BC formats, .dds): \"{}\"\n", out_filename);
		return false;
	}
	std::string rgb_filename = out_filename, a_filename;
	if (pFmt->m_etc1x2)
	{
		// Two files: <name>_rgb.ktx and <name>_a.ktx (the extension was checked above, so the last '.' is in the file name).
		const size_t dot = out_filename.find_last_of('.');
		rgb_filename = out_filename.substr(0, dot) + "_rgb" + out_filename.substr(dot);
		a_filename = out_filename.substr(0, dot) + "_a" + out_filename.substr(dot);
	}
	if ((!check_output_not_input(rgb_filename, in_filename)) || ((a_filename.size()) && (!check_output_not_input(a_filename, in_filename))))
		return false;

	image src;
	if (!load_image(in_filename.c_str(), src))
	{
		fmt_error_printf("Failed loading image \"{}\"\n", in_filename);
		return false;
	}
	const uint32_t w = src.get_width(), h = src.get_height();
	if (!comps)
		comps = src.has_alpha() ? 4 : 3;

	// The raster: the image's first comps channels as the API takes them (1 = R as gray, 2 = R + A, 3 = RGB, 4 = RGBA).
	static const uint8_t s_chans[5][4] = { { 0 }, { 0 }, { 0, 3 }, { 0, 1, 2 }, { 0, 1, 2, 3 } };
	uint8_vec raster((size_t)w * h * comps);
	for (uint32_t y = 0; y < h; y++)
		for (uint32_t x = 0; x < w; x++)
			for (uint32_t c = 0; c < comps; c++)
				raster[((size_t)y * w + x) * comps + c] = src(x, y)[s_chans[comps][c]];

	// What the encoder sees: the documented expansion and swizzle (for the PSNR).
	uint8_t swz[4];
	basist::rt_encode_resolve_swizzle(params, comps, pFmt->m_fmt, swz);
	image expanded(w, h);
	for (uint32_t y = 0; y < h; y++)
		for (uint32_t x = 0; x < w; x++)
		{
			const uint8_t* p = &raster[((size_t)y * w + x) * comps];
			uint8_t rgba[4];
			switch (comps)
			{
			case 1: rgba[0] = rgba[1] = rgba[2] = p[0]; rgba[3] = 255; break;
			case 2: rgba[0] = rgba[1] = rgba[2] = p[0]; rgba[3] = p[1]; break;
			case 3: rgba[0] = p[0]; rgba[1] = p[1]; rgba[2] = p[2]; rgba[3] = 255; break;
			default: memcpy(rgba, p, 4); break;
			}
			expanded(x, y).set(rgba[swz[0]], rgba[swz[1]], rgba[swz[2]], rgba[swz[3]]);
		}

	const texture_format tex_fmt = basist::basis_get_basisu_texture_format(pFmt->m_fmt);
	gpu_image out(tex_fmt, w, h), out_a;
	if (pFmt->m_etc1x2)
		out_a.init(tex_fmt, w, h);

	auto encode = [&](gpu_image& g, gpu_image& ga, const basist::rt_encode_params& p) -> bool
	{
		if (pFmt->m_etc1x2)
			return basist::basisu_rt_encode_image_etc1_rgb_a(raster.data(), w, h, comps, 0, g.get_ptr(), g.get_total_blocks(), ga.get_ptr(), ga.get_total_blocks(), p);
		return basist::basisu_rt_encode_image(raster.data(), w, h, comps, 0, g.get_ptr(), g.get_total_blocks(), pFmt->m_fmt, p);
	};

	// One warm-up encode, then the timed one (the best of 3).
	if (!encode(out, out_a, params))
	{
		fmt_error_printf("basisu_rt_encode_image() failed\n");
		return false;
	}
	interval_timer tm;
	double secs = 1e30;
	for (uint32_t r = 0; r < 3; r++)
	{
		tm.start();
		encode(out, out_a, params);
		secs = basisu::minimum(secs, tm.get_elapsed_secs());
	}
	const bool all_default =
		(params.m_swizzle[0] == basist::cRTSwizzleDefault) && (params.m_swizzle[1] == basist::cRTSwizzleDefault) &&
		(params.m_swizzle[2] == basist::cRTSwizzleDefault) && (params.m_swizzle[3] == basist::cRTSwizzleDefault);
	char swz_str[16];
	if (all_default)
		strcpy(swz_str, "default");
	else
	{
		swz_str[0] = "rgba"[swz[0]]; swz_str[1] = "rgba"[swz[1]];
		swz_str[2] = "rgba"[swz[2]]; swz_str[3] = "rgba"[swz[3]];
		swz_str[4] = '\0';
	}
	fmt_printf("-rt_encode: {} {}x{}, {} component(s), swizzle {}, {}{}{}{}: {3.3} ms, {3.2} Mpix/s (serial)\n", in_filename, w, h, comps,
		swz_str,
		pFmt->m_pName, (params.m_bc1_flags != 0) ? " hq" : "", params.m_full_etc2 ? "" : " no_full_etc2", params.m_bc7_exact_opaque_alpha ? " exact_opaque_alpha" : "", secs * 1000.0, (secs > 0) ? ((double)w * h / secs / 1e6) : 0.0);

	// The decoded texels vs. what the encoder saw, over the packed channels.
	image dec, dec_a;
	if ((!out.unpack(dec, false)) || ((pFmt->m_etc1x2) && (!out_a.unpack(dec_a, false))))
	{
		fmt_error_printf("unpack failed\n");
		return false;
	}
	struct chan { const char* m_pName; uint32_t m_src, m_dec; bool m_alpha_plane; };
	basisu::vector<chan> chans;
	switch (pFmt->m_fmt)
	{
	case basist::transcoder_texture_format::cTFBC4_R: case basist::transcoder_texture_format::cTFETC2_EAC_R11:
		chans.push_back({ "out R", 0, 0, false }); break;
	case basist::transcoder_texture_format::cTFBC5_RG: case basist::transcoder_texture_format::cTFETC2_EAC_RG11:
		chans.push_back({ "out R", 0, 0, false }); chans.push_back({ "out G", 1, 1, false }); break;
	case basist::transcoder_texture_format::cTFBC1_RGB: case basist::transcoder_texture_format::cTFETC1_RGB: case basist::transcoder_texture_format::cTFETC2_RGB:
		chans.push_back({ "out R", 0, 0, false }); chans.push_back({ "out G", 1, 1, false }); chans.push_back({ "out B", 2, 2, false });
		if (pFmt->m_etc1x2)
			chans.push_back({ "out A (the A plane)", 3, 1, true });
		break;
	default:
		chans.push_back({ "out R", 0, 0, false }); chans.push_back({ "out G", 1, 1, false }); chans.push_back({ "out B", 2, 2, false }); chans.push_back({ "out A", 3, 3, false }); break;
	}
	double total_sse = 0;
	for (const chan& c : chans)
	{
		double sse = 0;
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++)
			{
				const int d = (int)expanded(x, y)[c.m_src] - (int)(c.m_alpha_plane ? dec_a(x, y)[c.m_dec] : dec(x, y)[c.m_dec]);
				sse += (double)(d * d);
			}
		total_sse += sse;
		const double psnr = sse ? (10.0 * log10(255.0 * 255.0 * (double)w * h / sse)) : 99.0;
		fmt_printf("  {} PSNR: {3.2} dB\n", c.m_pName, psnr);
	}
	fmt_printf("  Packed channels PSNR: {3.2} dB\n", total_sse ? (10.0 * log10(255.0 * 255.0 * (double)w * h * chans.size() / total_sse)) : 99.0);

	if (threads)
	{
#if defined(__wasi__) && !BASISU_WASI_THREADS
		if (threads > 1)
			threads = 1;
#endif
		job_pool jp(threads);
		transcoder_job_pool_adapter adapter(jp);
		gpu_image t(tex_fmt, w, h), ta;
		if (pFmt->m_etc1x2)
			ta.init(tex_fmt, w, h);
		basist::rt_encode_params tp = params;
		tp.m_allow_job_pool = true;
		bool ok = true;
		double tsecs = 1e30;
		{
			transcoder_job_pool_scope scope(&adapter);
			for (uint32_t r = 0; r < 4; r++)
			{
				tm.start();
				ok = encode(t, ta, tp) && ok;
				if (r)
					tsecs = basisu::minimum(tsecs, tm.get_elapsed_secs());
			}
		}
		if (!ok)
		{
			fmt_error_printf("The threaded basisu_rt_encode_image() failed\n");
			return false;
		}
		const bool same = (!memcmp(t.get_ptr(), out.get_ptr(), out.get_size_in_bytes())) && ((!pFmt->m_etc1x2) || (!memcmp(ta.get_ptr(), out_a.get_ptr(), out_a.get_size_in_bytes())));
		// rt_encode splits only images of BASISU_RT_ENCODE_MIN_THREADED_BLOCKS+ blocks and 2+ bands of BASISU_RT_ENCODE_MIN_BLOCKS_PER_BAND blocks (whole block
		// rows), and only with 2+ threads.
		const uint64_t nbx = (w + 3) / 4, nby = (h + 3) / 4, min_threaded_blocks = (uint64_t)(BASISU_RT_ENCODE_MIN_THREADED_BLOCKS);
		const bool split = (threads > 1) && ((nbx * nby) > BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS) && ((nbx * nby) >= min_threaded_blocks) &&
			(basisu::minimum<uint64_t>(((uint64_t)BASISU_RT_ENCODE_MIN_BLOCKS_PER_BAND + nbx - 1) / nbx, nby) < nby);
		fmt_printf("  {} threads: {3.3} ms, {3.2} Mpix/s, x{3.2} vs serial, output {}{}\n", threads, tsecs * 1000.0, (tsecs > 0) ? ((double)w * h / tsecs / 1e6) : 0.0,
			(tsecs > 0) ? (secs / tsecs) : 0.0, same ? "byte-identical to serial" : "DIFFERS FROM SERIAL", split ? "" : " (too small to split into bands: encoded serially)");
		if (!same)
			return false;
	}

	if (pFmt->m_etc1x2)
	{
		if ((!write_compressed_texture_file(rgb_filename.c_str(), out, false)) || (!write_compressed_texture_file(a_filename.c_str(), out_a, false)))
		{
			fmt_error_printf("Failed writing \"{}\" / \"{}\"\n", rgb_filename, a_filename);
			return false;
		}
		fmt_printf("Wrote \"{}\" and \"{}\"\n", rgb_filename, a_filename);
	}
	else
	{
		if (!write_compressed_texture_file(out_filename.c_str(), out, false))
		{
			fmt_error_printf("Failed writing \"{}\"\n", out_filename);
			return false;
		}
		fmt_printf("Wrote \"{}\"\n", out_filename);
	}
	return true;
}

// -test_dds: standalone test harness for the basist::dds_transcoder DX9/DX10 DDS reader+transcoder.
// For development only: not a user-facing option, so it's deliberately left out of the help text.
// LDR DDS files only: it checks the LDR targets against an RGBA32 decode, which a BC6H (HDR) file doesn't have, so it rejects those.
// Usage: basisu -test_dds <file.dds> [output_prefix]
// Generate inputs with the existing exporter, e.g.:
//   basisu -ktx2 -uastc <img>.png ; basisu -file <img>.ktx2 -export_dds   (or BC7/array/cubemap variants)
static bool test_dds(const command_line_params& opts)
{
	if ((opts.m_input_filenames.size() < 1) || (opts.m_input_filenames.size() > 2))
	{
		fmt_error_printf("Usage: basisu -test_dds <file.dds> [output_prefix]\n");
		return false;
	}

	const char* pFilename = opts.m_input_filenames[0].c_str();
	const std::string out_prefix = (opts.m_input_filenames.size() >= 2) ? opts.m_input_filenames[1] : std::string("dds_test");

	uint8_vec file_data;
	if (!read_file_to_vec(pFilename, file_data))
	{
		fmt_error_printf("Failed reading file \"{}\"\n", pFilename);
		return false;
	}
	fmt_printf("Read {} bytes from \"{}\"\n", file_data.size_u32(), pFilename);

	basist::dds_transcoder dds;
	if (!dds.init(file_data.data(), file_data.size_u32()))
	{
		fmt_error_printf("dds_transcoder::init() failed (unsupported or malformed DDS)\n");
		return false;
	}
	if (!dds.start_transcoding())
	{
		fmt_error_printf("dds_transcoder::start_transcoding() failed\n");
		return false;
	}

	// This harness checks the LDR targets against an RGBA32 decode, which an HDR (BC6H) source doesn't have.
	if (dds.is_hdr())
	{
		fmt_error_printf("-test_dds only covers LDR DDS files; this is an HDR (BC6H) file -- use -validate or -unpack (which writes .EXR files) instead\n");
		return false;
	}

	const uint32_t levels = dds.get_levels();
	const uint32_t eff_layers = dds.get_layers() ? dds.get_layers() : 1;
	const uint32_t faces = dds.get_faces();
	const basist::transcoder_texture_format contained = dds.get_format();

	fmt_printf("DDS: {}x{}, levels: {}, layers: {} ({}), faces: {} ({})\n",
		dds.get_width(), dds.get_height(), levels, dds.get_layers(), dds.get_layers() ? "array" : "non-array",
		faces, dds.get_is_cubemap() ? "cubemap" : "2D");
	fmt_printf("Contained format: {} (enum {}), has_alpha: {}, sRGB: {}\n",
		basist::basis_get_format_name(contained), (int)contained, (uint32_t)dds.get_has_alpha(), dds.is_srgb() ? 1 : 0);

	// Exercise is_transcode_format_supported() (PVRTC1 depends on pow2 dims; cTFBC6H/PVRTC2 are unsupported).
	{
		const bool pow2 = is_pow2(dds.get_width()) && is_pow2(dds.get_height());
		const basist::transcoder_texture_format probe[] = {
			basist::transcoder_texture_format::cTFBC7_RGBA, basist::transcoder_texture_format::cTFASTC_4x4_RGBA,
			basist::transcoder_texture_format::cTFRGBA32, basist::transcoder_texture_format::cTFPVRTC1_4_RGB,
			basist::transcoder_texture_format::cTFBC6H, basist::transcoder_texture_format::cTFPVRTC2_4_RGB,
			basist::transcoder_texture_format::cTFETC2_RGB
		};
		fmt_printf("is_transcode_format_supported (pow2 dims: {}):\n", pow2 ? 1 : 0);
		for (basist::transcoder_texture_format f : probe)
			fmt_printf("  {}: {}\n", basist::basis_get_format_name(f), dds.is_transcode_format_supported(f) ? "yes" : "no");
	}

	// Dump per-image info.
	for (uint32_t layer = 0; layer < eff_layers; layer++)
		for (uint32_t face = 0; face < faces; face++)
			for (uint32_t level = 0; level < levels; level++)
			{
				basist::ktx2_image_level_info li;
				if (!dds.get_image_level_info(li, level, layer, face))
				{
					fmt_error_printf("get_image_level_info failed at A{} F{} M{}\n", layer, face, level);
					return false;
				}
				fmt_printf("  A{} F{} M{}: {}x{} ({}x{} blocks, {} total)\n",
					layer, face, level, li.m_orig_width, li.m_orig_height, li.m_num_blocks_x, li.m_num_blocks_y, li.m_total_blocks);
			}

	// Decode every image to RGBA32 and save as PNG (visual verification).
	uint32_t png_count = 0;
	for (uint32_t layer = 0; layer < eff_layers; layer++)
	{
		for (uint32_t face = 0; face < faces; face++)
		{
			for (uint32_t level = 0; level < levels; level++)
			{
				basist::ktx2_image_level_info li;
				dds.get_image_level_info(li, level, layer, face);

				image img(li.m_orig_width, li.m_orig_height);
				if (!dds.transcode_image_level(level, layer, face, img.get_ptr(), img.get_total_pixels(),
					basist::transcoder_texture_format::cTFRGBA32, 0, img.get_width(), img.get_height()))
				{
					fmt_error_printf("transcode to RGBA32 failed at A{} F{} M{}\n", layer, face, level);
					return false;
				}

				char fn[512];
				snprintf(fn, sizeof(fn), "%s_A%u_F%u_M%u.png", out_prefix.c_str(), layer, face, level);
				if (!save_png(fn, img))
				{
					fmt_error_printf("save_png failed for \"{}\"\n", fn);
					return false;
				}
				png_count++;
			}
		}
	}
	fmt_printf("Wrote {} decoded RGBA32 PNG(s) (prefix \"{}\")\n", png_count, out_prefix.c_str());

	// Reference RGBA32 decode of the base image, for round-trip PSNR of re-encoded targets.
	basist::ktx2_image_level_info base_li;
	dds.get_image_level_info(base_li, 0, 0, 0);
	image ref_img(base_li.m_orig_width, base_li.m_orig_height);
	dds.transcode_image_level(0, 0, 0, ref_img.get_ptr(), ref_img.get_total_pixels(),
		basist::transcoder_texture_format::cTFRGBA32, 0, ref_img.get_width(), ref_img.get_height());

	// Exercise every supported re-encode target on the base image.
	struct target_row { basist::transcoder_texture_format fmt; basisu::texture_format unpack_fmt; bool can_unpack; };
	const target_row targets[] =
	{
		{ basist::transcoder_texture_format::cTFBC1_RGB,       basisu::texture_format::cBC1, true },
		{ basist::transcoder_texture_format::cTFBC3_RGBA,      basisu::texture_format::cBC3, true },
		{ basist::transcoder_texture_format::cTFBC4_R,         basisu::texture_format::cBC4, true },
		{ basist::transcoder_texture_format::cTFBC5_RG,        basisu::texture_format::cBC5, true },
		{ basist::transcoder_texture_format::cTFBC7_RGBA,      basisu::texture_format::cBC7, true },
		{ basist::transcoder_texture_format::cTFETC1_RGB,      basisu::texture_format::cInvalidTextureFormat, false },
		{ basist::transcoder_texture_format::cTFETC2_RGBA,     basisu::texture_format::cInvalidTextureFormat, false },
		{ basist::transcoder_texture_format::cTFETC2_RGB,      basisu::texture_format::cETC2_RGB, true },
		{ basist::transcoder_texture_format::cTFASTC_4x4_RGBA, basisu::texture_format::cInvalidTextureFormat, false },
		{ basist::transcoder_texture_format::cTFPVRTC1_4_RGB,  basisu::texture_format::cInvalidTextureFormat, false },
		{ basist::transcoder_texture_format::cTFRGB565,        basisu::texture_format::cInvalidTextureFormat, false },
		{ basist::transcoder_texture_format::cTFBGR565,        basisu::texture_format::cInvalidTextureFormat, false },
		{ basist::transcoder_texture_format::cTFRGBA4444,      basisu::texture_format::cInvalidTextureFormat, false },
	};

	// For the re-encode tests use a 4x4-grid sized image (covers compressed targets cleanly).
	const uint32_t grid_blocks_x = (base_li.m_orig_width + 3) / 4;
	const uint32_t grid_blocks_y = (base_li.m_orig_height + 3) / 4;

	for (const target_row& t : targets)
	{
		const bool uncompressed = basist::basis_transcoder_format_is_uncompressed(t.fmt);
		const bool is_pvrtc1 = (t.fmt == basist::transcoder_texture_format::cTFPVRTC1_4_RGB) || (t.fmt == basist::transcoder_texture_format::cTFPVRTC1_4_RGBA);

		if (is_pvrtc1 && (!is_pow2(base_li.m_orig_width) || !is_pow2(base_li.m_orig_height)))
		{
			fmt_printf("  {}: skipped (PVRTC1 needs power-of-2 dims)\n", basist::basis_get_format_name(t.fmt));
			continue;
		}

		const uint32_t bytes_per = basist::basis_get_bytes_per_block_or_pixel(t.fmt);
		uint32_t buf_units, byte_size;
		if (uncompressed)
		{
			buf_units = base_li.m_orig_width * base_li.m_orig_height;
			byte_size = buf_units * bytes_per;
		}
		else
		{
			buf_units = grid_blocks_x * grid_blocks_y;
			byte_size = buf_units * bytes_per;
		}

		uint8_vec out_buf(byte_size);
		const uint32_t row_pitch = uncompressed ? base_li.m_orig_width : 0;
		const uint32_t rows = uncompressed ? base_li.m_orig_height : 0;

		if (!dds.transcode_image_level(0, 0, 0, out_buf.data(), buf_units, t.fmt, 0, row_pitch, rows))
		{
			fmt_error_printf("  {}: transcode FAILED\n", basist::basis_get_format_name(t.fmt));
			return false;
		}

		// Round-trip PSNR for the formats we can unpack directly (BC1-7, ETC2 RGB; ETC2 RGB is opaque, so its RGBA PSNR is low on a source with alpha).
		if (t.can_unpack)
		{
			image rt(grid_blocks_x * 4, grid_blocks_y * 4);
			for (uint32_t by = 0; by < grid_blocks_y; by++)
				for (uint32_t bx = 0; bx < grid_blocks_x; bx++)
				{
					// Default all texels to (0,0,0,255) like gpu_image::unpack(): BC4/BC5 only write R / RG.
					color_rgba pixels[16];
					for (uint32_t i = 0; i < 16; i++)
						pixels[i] = g_black_color;
					unpack_block(t.unpack_fmt, out_buf.data() + (by * grid_blocks_x + bx) * bytes_per, pixels, false);
					for (uint32_t y = 0; y < 4; y++)
						for (uint32_t x = 0; x < 4; x++)
							rt.set_clipped(bx * 4 + x, by * 4 + y, pixels[y * 4 + x]);
				}

			ldr_image_metrics_all m_all;
			if (!calc_ldr_image_metrics_all_maybe_fast(ref_img, rt, m_all))
				return false;
			fmt_printf("  {}: OK {} bytes, RGB PSNR {}, RGBA PSNR {}\n",
				basist::basis_get_format_name(t.fmt), byte_size, m_all.m_rgb.m_psnr, m_all.m_rgba.m_psnr);
		}
		else
		{
			fmt_printf("  {}: OK {} bytes\n", basist::basis_get_format_name(t.fmt), byte_size);
		}
	}

	fmt_printf("-test_dds: success\n");
	return true;
}

// ---- -test_dds_overwrite: transcoder output-buffer SANITY (overrun) test ----
// This is a SEPARATE test from -test_dds, and a different kind of test: it does NOT check "did we get the right
// pixels?" -- it checks "did dds_transcoder::transcode_image_level() ever write past the buffer I declared, and does
// it correctly REJECT bogus arguments?". For every .dds under the given root (default: the BASISU_DDS_TEST_FILES environment variable), for every
// (level,layer,face) and every supported output format (compressed AND uncompressed), we transcode into a
// basisu::vector<uint8_t> that is deliberately LARGER than required and pre-filled with the 0xDEADBEEF byte pattern,
// then verify the bytes at/after the declared buffer size are still pristine (nothing was overwritten). We exercise
// the optional output_row_pitch / output_rows overrides -- expand AND shrink for uncompressed targets (e.g. a 4x4 DDS
// unpacked into a clipped 3x3 region), expand-only for compressed -- plus a battery of must-reject argument errors
// (undersize buffer, shrunken compressed pitch, PVRTC1 non-tight pitch, out-of-range level/layer/face, null output).
// A rejected call must also leave the buffer entirely pristine. Intended to be run against a DEBUG build, and a Release build for the
// must-reject calls (they are caller errors, which assert in Debug builds, so a Debug build skips them).
// For development only: not a user-facing option, so it's deliberately left out of the help text.
// Usage: basisu -test_dds_overwrite [root_dir_or_file]   (or omit it and set BASISU_DDS_TEST_FILES)
static const uint8_t s_deadbeef[4] = { 0xEF, 0xBE, 0xAD, 0xDE }; // little-endian 0xDEADBEEF

static void fill_deadbeef(uint8_vec& buf)
{
	for (size_t i = 0; i < buf.size(); i++)
		buf[i] = s_deadbeef[i & 3];
}

struct dds_file_entry { std::string m_path; uint64_t m_size; };

// Returns the index of the first byte in [start,end) that is no longer the 0xDEADBEEF pattern, or SIZE_MAX if clean.
static size_t check_deadbeef(const uint8_vec& buf, size_t start, size_t end)
{
	for (size_t i = start; i < end; i++)
		if (buf[i] != s_deadbeef[i & 3])
			return i;
	return SIZE_MAX;
}

static bool test_dds_overwrite(const command_line_params& opts)
{
	if (opts.m_input_filenames.size() > 1)
	{
		fmt_error_printf("Usage: basisu -test_dds_overwrite [root_dir_or_file]\n");
		return false;
	}

	std::string root;
	if (opts.m_input_filenames.size() == 1)
		root = opts.m_input_filenames[0];
	else
	{
#ifdef _MSC_VER
		// MSVC deprecates getenv() (C4996).
		char* pEnv = nullptr;
		size_t env_len = 0;
		if ((_dupenv_s(&pEnv, &env_len, "BASISU_DDS_TEST_FILES") == 0) && (pEnv))
			root = pEnv;
		free(pEnv);
#else
		const char* pEnv = getenv("BASISU_DDS_TEST_FILES");
		if (pEnv)
			root = pEnv;
#endif
	}

	if (root.empty())
	{
		fmt_error_printf("-test_dds_overwrite: no root: pass a directory or .dds file, or set BASISU_DDS_TEST_FILES\n");
		return false;
	}

	// Gather every .dds file under root (recursively) via C++17 std::filesystem; allow a single file too.
	std::vector<dds_file_entry> dds_files;
	{
		std::error_code ec;
		const std::filesystem::path root_path(root);
		const std::filesystem::file_status st = std::filesystem::status(root_path, ec);
		if (ec || !std::filesystem::exists(st))
		{
			fmt_error_printf("Root path \"{}\" does not exist\n", root.c_str());
			return false;
		}
		if (std::filesystem::is_directory(st))
		{
			for (std::filesystem::recursive_directory_iterator it(root_path, std::filesystem::directory_options::skip_permission_denied, ec), end; it != end; it.increment(ec))
			{
				if (ec) { ec.clear(); continue; }
				std::error_code fec;
				if (!it->is_regular_file(fec))
					continue;
				std::string ext = it->path().extension().string();
				for (char& c : ext) c = (char)tolower((unsigned char)c);
				if (ext == ".dds")
				{
					const uintmax_t sz = it->file_size(fec);
					dds_files.push_back({ it->path().string(), fec ? 0ull : (uint64_t)sz });
				}
			}
		}
		else
		{
			dds_files.push_back({ root, 0 }); // explicit single file: size 0 => never skipped by the cap below
		}
	}

	if (dds_files.empty())
	{
		fmt_error_printf("No .dds files found under \"{}\"\n", root.c_str());
		return false;
	}
	basisu::sort(dds_files.begin(), dds_files.end(), [](const dds_file_entry& a, const dds_file_entry& b) { return a.m_path < b.m_path; });
	fmt_printf("-test_dds_overwrite: found {} .dds file(s) under \"{}\"\n", (uint64_t)dds_files.size(), root.c_str());

	uint64_t total_calls = 0, total_succeeded_calls = 0, total_overwrite_failures = 0, total_expectation_mismatches = 0, total_other_failures = 0;
	uint32_t files_skipped = 0;

	const size_t GUARD_BYTES = 1024; // sentinel margin past the declared buffer to catch overruns

	enum call_kind { KIND_PROBE, KIND_POSITIVE, KIND_MUST_REJECT };

	// The must-reject calls are caller errors, which assert in Debug builds (by design): only run them in Release builds.
#ifdef NDEBUG
	const bool run_must_reject = true;
#else
	const bool run_must_reject = false;
	fmt_printf("-test_dds_overwrite: Debug build: skipping the must-reject (caller error) calls, which assert in Debug builds. Run a Release build to test them.\n");
#endif

	// A Debug re-encode of an enormous file (e.g. a multi-hundred-MB BC7 texture array) to every output format x
	// pitch/rows combo is impractical; skip files past this cap. Bounds behavior doesn't depend on image size.
	const uint64_t MAX_FILE_BYTES = 64ull * 1024 * 1024;

	for (const dds_file_entry& fe : dds_files)
	{
		const std::string& fn = fe.m_path;
		if (fe.m_size > MAX_FILE_BYTES)
		{
			fmt_printf("  SKIP (too large for Debug test, {} MB): \"{}\"\n", (uint64_t)(fe.m_size / (1024 * 1024)), fn.c_str());
			files_skipped++;
			continue;
		}

		uint8_vec file_data;
		if (!read_file_to_vec(fn.c_str(), file_data))
		{
			fmt_error_printf("  *** READ FAILED: \"{}\" ***\n", fn.c_str());
			total_other_failures++;
			continue;
		}

		basist::dds_transcoder dds;
		if (!dds.init(file_data.data(), file_data.size_u32()) || !dds.start_transcoding())
		{
			// The corpus may legitimately contain DDS variants this transcoder doesn't accept -- not a test failure.
			fmt_printf("  SKIP (init failed): \"{}\"\n", fn.c_str());
			files_skipped++;
			continue;
		}

		const uint32_t levels = dds.get_levels();
		const uint32_t eff_layers = dds.get_layers() ? dds.get_layers() : 1;
		const uint32_t faces = dds.get_faces();

		uint64_t file_calls = 0, file_fail = 0;

		// One transcode into a guarded, sentinel-filled buffer. Verifies: (1) nothing written at/after the declared
		// size; (2) a rejected call wrote nothing anywhere; (3) the success/failure expectation. Returns the result.
		auto run_one = [&](uint32_t lvl, uint32_t lyr, uint32_t fc,
			basist::transcoder_texture_format f, uint32_t bytes_per,
			uint32_t buf_units, uint32_t P, uint32_t R,
			call_kind kind, bool path_active, const char* desc) -> bool
		{
			total_calls++; file_calls++;
			const size_t declared_bytes = (size_t)buf_units * bytes_per;
			uint8_vec buf(declared_bytes + GUARD_BYTES);
			fill_deadbeef(buf);

			const bool ok = dds.transcode_image_level(lvl, lyr, fc, buf.data(), buf_units, f, 0, P, R);
			total_succeeded_calls += ok;

			// (1) CORE CHECK: the transcoder may never touch a byte at/after the declared buffer size.
			const size_t bad_guard = check_deadbeef(buf, declared_bytes, buf.size());
			if (bad_guard != SIZE_MAX)
			{
				fmt_error_printf("  *** OVERWRITE PAST BUFFER: {} | {} [{}] L{} A{} F{} P={} R={} units={} -> wrote +{} bytes past declared {} ***\n",
					fn.c_str(), basist::basis_get_format_name(f), desc, lvl, lyr, fc, P, R, buf_units,
					(uint64_t)(bad_guard - declared_bytes), (uint64_t)declared_bytes);
				total_overwrite_failures++; file_fail++;
			}

			// (2) A rejected transcode must not have written ANYTHING into the buffer.
			if (!ok)
			{
				const size_t bad_any = check_deadbeef(buf, 0, buf.size());
				if (bad_any != SIZE_MAX)
				{
					fmt_error_printf("  *** REJECTED CALL WROTE TO BUFFER: {} | {} [{}] L{} A{} F{} P={} R={} at byte {} ***\n",
						fn.c_str(), basist::basis_get_format_name(f), desc, lvl, lyr, fc, P, R, (uint64_t)bad_any);
					total_overwrite_failures++; file_fail++;
				}
			}

			// (3) Expectation. A must-reject call that succeeds, or a should-succeed call (when the path is active)
			// that fails, is a mismatch. The PROBE kind only establishes whether the path is active (no expectation).
			if ((kind == KIND_MUST_REJECT) && ok)
			{
				fmt_error_printf("  *** EXPECTED REJECTION BUT SUCCEEDED: {} | {} [{}] L{} A{} F{} P={} R={} units={} ***\n",
					fn.c_str(), basist::basis_get_format_name(f), desc, lvl, lyr, fc, P, R, buf_units);
				total_expectation_mismatches++; file_fail++;
			}
			else if ((kind == KIND_POSITIVE) && path_active && !ok)
			{
				fmt_error_printf("  *** EXPECTED SUCCESS BUT FAILED: {} | {} [{}] L{} A{} F{} P={} R={} units={} ***\n",
					fn.c_str(), basist::basis_get_format_name(f), desc, lvl, lyr, fc, P, R, buf_units);
				total_expectation_mismatches++; file_fail++;
			}
			return ok;
		};

		for (uint32_t lyr = 0; lyr < eff_layers; lyr++)
		for (uint32_t fc = 0; fc < faces; fc++)
		for (uint32_t lvl = 0; lvl < levels; lvl++)
		{
			basist::ktx2_image_level_info li;
			if (!dds.get_image_level_info(li, lvl, lyr, fc))
			{
				fmt_error_printf("  get_image_level_info failed L{} A{} F{} in \"{}\"\n", lvl, lyr, fc, fn.c_str());
				total_other_failures++; file_fail++;
				continue;
			}
			const uint32_t W = li.m_orig_width, H = li.m_orig_height;
			// DDS blocks are always 4x4; the output 4x4-block grid is ceil(dim/4) regardless of source kind.
			const uint32_t nbx = (W + 3) / 4, nby = (H + 3) / 4;

			for (int fi = 0; fi < (int)basist::transcoder_texture_format::cTFTotalTextureFormats; fi++)
			{
				const basist::transcoder_texture_format f = (basist::transcoder_texture_format)fi;
				if (!dds.is_transcode_format_supported(f))
					continue;

				const bool uncompressed = basist::basis_transcoder_format_is_uncompressed(f);
				const bool is_pvrtc = (f == basist::transcoder_texture_format::cTFPVRTC1_4_RGB) ||
				                      (f == basist::transcoder_texture_format::cTFPVRTC1_4_RGBA);
				const uint32_t bytes_per = basist::basis_get_bytes_per_block_or_pixel(f);

				// Declared output units for a given (pitch,rows) per the transcode contract:
				//   uncompressed: (pitch?:width) * (rows?:height) pixels;  compressed: (pitch?:num_blocks_x) * num_blocks_y blocks.
				auto declared_units = [&](uint32_t P, uint32_t R) -> uint32_t
				{
					if (uncompressed)
						return (P ? P : W) * (R ? R : H);
					return (P ? P : nbx) * nby;
				};

				// PROBE the default pitch/rows: is this format's transcode path active for this source+build?
				// (A decode->repack target returns false in a build without BASISD_SUPPORT_XUASTC; don't flag that.)
				const uint32_t du_default = declared_units(0, 0);
				const bool path_active = run_one(lvl, lyr, fc, f, bytes_per, du_default, 0, 0, KIND_PROBE, false, "default");

				// ---- Positive combos (should succeed whenever the path is active) ----
				struct PR { uint32_t P, R; const char* desc; };
				std::vector<PR> pos;
				if (uncompressed)
				{
					pos.push_back({ W + 5, 0,     "expand-pitch" });
					pos.push_back({ W + 5, H + 3, "expand-pitch+rows" });
					pos.push_back({ 0,     H + 3, "expand-rows" });
					if (W >= 2) { pos.push_back({ W - 1, 0, "shrink-pitch-1" }); pos.push_back({ (W + 1) / 2, 0, "shrink-pitch-half" }); }
					if (H >= 2) { pos.push_back({ 0, H - 1, "shrink-rows-1" }); pos.push_back({ 0, (H + 1) / 2, "shrink-rows-half" }); }
					if ((W >= 3) && (H >= 3)) pos.push_back({ 3, 3, "clip-to-3x3" });
				}
				else if (!is_pvrtc)
				{
					pos.push_back({ nbx + 2, 0, "expand-pitch" });
				}
				for (const PR& c : pos)
					run_one(lvl, lyr, fc, f, bytes_per, declared_units(c.P, c.R), c.P, c.R, KIND_POSITIVE, path_active, c.desc);

				// ---- Must-reject combos ----
				if (!run_must_reject)
					continue;
				if (du_default >= 1) // buffer one unit too small for the default extent
					run_one(lvl, lyr, fc, f, bytes_per, du_default - 1, 0, 0, KIND_MUST_REJECT, false, "undersize-buffer");
				if (is_pvrtc) // PVRTC1 is whole-image: any non-tight pitch must be rejected
					run_one(lvl, lyr, fc, f, bytes_per, declared_units(0, 0), nbx + 2, 0, KIND_MUST_REJECT, false, "pvrtc-nontight-pitch");
				else if (!uncompressed && (nbx >= 2)) // compressed pitch < num_blocks_x would drop blocks (generous buffer, so only the pitch is bad)
					run_one(lvl, lyr, fc, f, bytes_per, nbx * nby, nbx - 1, 0, KIND_MUST_REJECT, false, "compressed-shrink-pitch");
			} // fmt

			// ---- Per-(level,layer,face) must-reject: out-of-range indices & null output (format-independent) ----
			if (run_must_reject)
			{
				const basist::transcoder_texture_format f = basist::transcoder_texture_format::cTFRGBA32;
				const uint32_t bytes_per = basist::basis_get_bytes_per_block_or_pixel(f);
				const uint32_t du = W * H;
				run_one(levels,    lyr,        fc,    f, bytes_per, du, 0, 0, KIND_MUST_REJECT, false, "bad-level");
				run_one(lvl,       eff_layers, fc,    f, bytes_per, du, 0, 0, KIND_MUST_REJECT, false, "bad-layer");
				run_one(lvl,       lyr,        faces, f, bytes_per, du, 0, 0, KIND_MUST_REJECT, false, "bad-face");

				total_calls++; file_calls++;
				if (dds.transcode_image_level(lvl, lyr, fc, nullptr, du, f, 0, 0, 0))
				{
					fmt_error_printf("  *** EXPECTED REJECTION (null output) BUT SUCCEEDED: {} L{} A{} F{} ***\n", fn.c_str(), lvl, lyr, fc);
					total_expectation_mismatches++; file_fail++;
				}
			}
		} // level/layer/face

		if (file_fail)
			fmt_error_printf("  {} : {} call(s), {} FAILURE(s)\n", fn.c_str(), (uint64_t)file_calls, (uint64_t)file_fail);
		else
			fmt_printf("  {} : {} calls OK\n", fn.c_str(), (uint64_t)file_calls);
		fflush(stdout); // stream per-file progress (stdout is block-buffered when redirected)
	} // file

	fmt_printf("\n-test_dds_overwrite summary: {} call(s) across {} file(s) ({} skipped)\n",
		(uint64_t)total_calls, (uint64_t)dds_files.size(), files_skipped);
	fmt_printf("  buffer-overwrite failures: {}\n", (uint64_t)total_overwrite_failures);
	fmt_printf("  expectation mismatches:    {}\n", (uint64_t)total_expectation_mismatches);

	fmt_printf("  other failures:            {}\n", (uint64_t)total_other_failures);

	// A run whose files were all skipped, or whose calls all failed, checked nothing.
	if (!total_succeeded_calls)
		fmt_error_printf("  *** NO TRANSCODE CALL SUCCEEDED: nothing was tested ***\n");

	const bool success = (total_overwrite_failures == 0) && (total_expectation_mismatches == 0) && (total_other_failures == 0) && (total_succeeded_calls != 0);
	fmt_printf("-test_dds_overwrite: {}\n", success ? "SUCCESS" : "*** FAILED ***");
	return success;
}

// Maps an -export_dds format string to a transcoder_texture_format. Accepts the
// DirectX BC formats DDS supports plus uncompressed 32-bit RGBA. Case-insensitive.
static bool parse_export_dds_format(const std::string& s, basist::transcoder_texture_format& fmt)
{
	typedef basist::transcoder_texture_format tf;

	if (strcasecmp(s.c_str(), "BC1") == 0)
		fmt = tf::cTFBC1_RGB;
	else if (strcasecmp(s.c_str(), "BC3") == 0)
		fmt = tf::cTFBC3_RGBA;
	else if (strcasecmp(s.c_str(), "BC4") == 0)
		fmt = tf::cTFBC4_R;
	else if (strcasecmp(s.c_str(), "BC5") == 0)
		fmt = tf::cTFBC5_RG;
	else if (strcasecmp(s.c_str(), "BC6H") == 0)
		fmt = tf::cTFBC6H;
	else if (strcasecmp(s.c_str(), "BC7") == 0)
		fmt = tf::cTFBC7_RGBA;
	else if (strcasecmp(s.c_str(), "RGBA32") == 0)
		fmt = tf::cTFRGBA32;
	else
		return false;

	return true;
}

// Writes a basic DX10 .dds file from source image(s). Uses basis_compressor in process_source_images()
// mode to load/mipmap/lay-out the slices, then packs them to the requested format (see basisu_tex_pack.*).
static bool dds_mode(command_line_params& opts)
{
	if (!opts.m_input_filenames.size())
	{
		error_printf("-dds: no input image file(s) specified (use -file or list them on the command line)\n");
		return false;
	}

	// -alpha_file isn't wired into -dds yet (dds_mode() only passes the colour files), so it would be silently ignored. Refuse it until it is
	// (FT-DDS-ALPHA-FILE-1). basisu_pack does support it.
	if (opts.m_input_alpha_filenames.size())
	{
		error_printf("-alpha_file is currently unsupported with -dds (use basisu_pack, or merge the alpha into the source image)\n");
		return false;
	}

	dds_export_params dds_params;
	if (!opts.m_dds_format.size())
	{
		// No -dds_format given: default to bc7 (a reasonable general-purpose default), but warn.
		warning_printf("-dds: no -dds_format specified; defaulting to BC7\n");
		dds_params.m_format = cDDSFmtBC7;
	}
	else if (!parse_dds_output_format(opts.m_dds_format.c_str(), dds_params.m_format))
	{
		error_printf("-dds: invalid -dds_format \"%s\". Valid: BC1 BC2 BC3 BC4 BC5 BC7 A8R8G8B8 A8B8G8R8 R8 R8G8 R5G6B5 A1R5G5B5 A4R4G4B4 B5G6R5 R4G4B4A4 BC6H\n", opts.m_dds_format.c_str());
		return false;
	}

	// -separate_rg_to_color_alpha swizzles to RRRG to move Y from G into A for 4-channel RGBA formats; on 2-channel RG
	// formats (which store R and G directly with no alpha channel) that would pack (R, R) and discard Y. Warn and keep
	// original (R, G) unless the user passed an explicit -swizzle after it.
	if (opts.m_separate_rg_active && ((dds_params.m_format == cDDSFmtBC5) || (dds_params.m_format == cDDSFmtR8G8)))
	{
		opts.m_comp_params.m_swizzle[0] = 0;
		opts.m_comp_params.m_swizzle[1] = 1;
		opts.m_comp_params.m_swizzle[2] = 2;
		opts.m_comp_params.m_swizzle[3] = 3;
		warning_printf("Ignoring -separate_rg_to_color_alpha for 2-channel format %s (keeping original R and G directly to preserve both channels; use -swizzle to override)\n",
			get_dds_output_format_string(dds_params.m_format));
	}

	// Apply optional BC7 packer overrides (only meaningful for -dds_format bc7).
	if (opts.m_dds_bc7_encoder != cDDSBC7Encoder_Default)
		dds_params.m_bc7_encoder = opts.m_dds_bc7_encoder;
	if (opts.m_dds_bc7f_level >= 0)
		dds_params.m_bc7f_level = opts.m_dds_bc7f_level;
	if (opts.m_dds_bc7e_scalar_level >= 0)
		dds_params.m_bc7e_scalar_level = opts.m_dds_bc7e_scalar_level;
	// -bc7_exact_opaque_alpha: bc7f (ORs cPackBC7FlagExactOpaqueAlpha) and bc7e_scalar (m_opaque_settings.m_exact_opaque_alpha). BC7 only.
	dds_params.m_bc7_exact_opaque_alpha = opts.m_dds_bc7_exact_opaque_alpha;
	if ((opts.m_dds_bc7_exact_opaque_alpha) && (dds_params.m_format != cDDSFmtBC7))
		warning_printf("-bc7_exact_opaque_alpha is ignored: it only applies to -dds_format BC7 output\n");
	// -xubc7_exact_opaque_alpha only reaches the XUBC7 prep compressor below, which never packs BC7 blocks here: point at the -dds option.
	if ((opts.m_comp_params.m_xubc7_exact_opaque_alpha) && (!opts.m_dds_bc7_exact_opaque_alpha))
	{
		if (dds_params.m_format == cDDSFmtBC7)
			warning_printf("-xubc7_exact_opaque_alpha has no effect with -dds; for exact opaque alpha in BC7 .DDS output use -bc7_exact_opaque_alpha\n");
		else
			warning_printf("-xubc7_exact_opaque_alpha has no effect with -dds (exact opaque alpha only exists for -dds_format BC7, via -bc7_exact_opaque_alpha)\n");
	}

	// Only 2D, 2D arrays, and cubemaps/cubemap arrays are supported. Reject volume/video (we always write a
	// 2D-dimension DX10 header), rather than silently producing a mislabeled 2D-array file.
	const basist::basis_texture_type tex_type = opts.m_comp_params.m_tex_type;
	if ((tex_type != basist::cBASISTexType2D) && (tex_type != basist::cBASISTexType2DArray) && (tex_type != basist::cBASISTexTypeCubemapArray))
	{
		error_printf("-dds: -tex_type %u is not supported; use 2d, 2darray, or cubemap.\n", (uint32_t)tex_type);
		return false;
	}

	// BC6H is the only HDR output format: it uses the HDR prep path below (LDR inputs are upconverted to HDR like
	// an HDR .KTX2 encode). The other formats use the LDR prep path, so reject an HDR request up front rather than
	// silently down-converting it.
	const bool hdr_output = dds_output_format_is_hdr(dds_params.m_format);
	if (opts.m_comp_params.m_hdr && !hdr_output)
	{
		error_printf("-dds: HDR output needs -dds_format BC6H (the other formats are LDR only).\n");
		return false;
	}

	// Likewise for HDR source files (.exr/.hdr, or a half/float .dds file, decided like the compressor's DDS loader and basisu_pack): the LDR
	// prep path (spoofed XUBC7) can't take them, so say why up front.
	if (!hdr_output)
	{
		for (uint32_t i = 0; i < opts.m_input_filenames.size(); i++)
		{
			const char* pFn = opts.m_input_filenames[i].c_str();
			bool dds_hdr = false;
			const bool is_dds = (strcasecmp(string_get_extension(opts.m_input_filenames[i]).c_str(), "dds") == 0);
			if (is_image_filename_hdr(pFn) || (is_dds && peek_dds_is_hdr(pFn, dds_hdr) && dds_hdr))
			{
				error_printf("-dds: HDR source image \"%s\" needs -dds_format BC6H (the other formats are LDR only).\n", opts.m_input_filenames[i].c_str());
				return false;
			}
		}
	}

	// Thread pool size, same approach as compress_mode().
	uint32_t num_threads = 1;
	if (opts.m_comp_params.m_multithreading)
	{
		num_threads = get_num_hardware_threads();
		if (num_threads < 1)
			num_threads = 1;
		if (num_threads > opts.m_max_threads)
			num_threads = opts.m_max_threads;
	}
	job_pool jpool(num_threads);

	// Run the compressor in source-images-only mode: it loads the images, generates mipmaps, and lays out the
	// cubemap/array slices, but does NOT encode. We inherit the relevant CLI options (mip/cubemap/array,
	// sRGB/linear, swizzle, resample, y_flip, ...) from m_comp_params.
	basis_compressor_params params = opts.m_comp_params;
	params.m_pJob_pool = &jpool;
	params.m_read_source_images = true;
	params.m_source_filenames = opts.m_input_filenames;
	params.m_write_output_basis_or_ktx2_files = false;

	// Spoof the format to XUBC7 so the LDR prep path runs (keeps RGBA together, 4x4 block layout), or to UASTC HDR
	// 4x4 for BC6H so the HDR prep path runs (4x4 block layout, HDR slices), and enable the KTX2 constraint check
	// (all images same resolution + same mip count == the DDS array/cubemap constraints).
	params.set_format_mode(hdr_output ? basist::basis_tex_format::cUASTC_HDR_4x4 : basist::basis_tex_format::cXUBC7);
	params.m_create_ktx2_file = true;

	// Output filename: -output_file if given, else <first_input_base>.dds (honoring -output_path).
	std::string output_filename;
	if (opts.m_output_filename.size())
	{
		output_filename = opts.m_output_filename;
	}
	else
	{
		std::string base;
		string_get_filename(opts.m_input_filenames[0].c_str(), base);
		string_remove_extension(base);
		output_filename = base + ".dds";

		if (opts.m_output_path.size())
			string_combine_path(output_filename, opts.m_output_path.c_str(), output_filename.c_str());
	}

	if (!check_output_not_input(output_filename, opts.m_input_filenames))
		return false;

	basis_compressor comp;
	if (!comp.init(params))
	{
		error_printf("-dds: basis_compressor::init() failed\n");
		return false;
	}

	basis_compressor::error_code ec = comp.process_source_images();
	if (ec != basis_compressor::cECSuccess)
	{
		error_printf("-dds: failed loading/preparing source images (error code %u)\n", (uint32_t)ec);
		return false;
	}

	uint32_t width = 0, height = 0, levels = 0, layers = 0, faces = 0;
	uint8_vec dds_data;
	std::string err;
	if (!build_dds(dds_data, comp, dds_params, err, &width, &height, &levels, &layers, &faces))
	{
		error_printf("-dds: %s\n", err.c_str());
		return false;
	}

	if (!write_vec_to_file(output_filename.c_str(), dds_data))
	{
		error_printf("-dds: failed writing output file \"%s\"\n", output_filename.c_str());
		return false;
	}

	// Report the variant actually written: sRGB only when the format has an sRGB DXGI variant AND it was requested.
	// Gated on status output so -quiet / -no_status_output silences it.
	const bool wrote_srgb = comp.get_params().m_ktx2_and_basis_srgb_transfer_function && dds_output_format_has_srgb_variant(dds_params.m_format);
	if (opts.m_comp_params.m_status_output)
		printf("Wrote DDS file \"%s\": %u bytes, format %s %s%s, %ux%u, %u level(s), %u layer(s), %u face(s)\n",
			output_filename.c_str(), dds_data.size_u32(), get_dds_output_format_string(dds_params.m_format),
			hdr_output ? "(UF16)" : (wrote_srgb ? "(sRGB)" : "(UNORM)"),
			((dds_params.m_format == cDDSFmtBC7) && dds_params.m_bc7_exact_opaque_alpha) ? " exact opaque alpha" : "",
			width, height, levels, layers, faces);

	return true;
}

// -export_dds <FORMAT>: transcodes each input .ktx2 file to FORMAT and writes a
// .DDS file (all mip levels/array layers/cubemap faces). FORMAT is one of
// BC1 BC3 BC4 BC5 BC6H BC7 RGBA32.
static bool export_dds_mode(command_line_params& opts)
{
	if (!opts.m_input_filenames.size())
	{
		error_printf("-export_dds: no input .ktx2 file(s) specified (use -file)\n");
		return false;
	}

	basist::transcoder_texture_format fmt;
	if (!parse_export_dds_format(opts.m_export_dds_format, fmt))
	{
		error_printf("-export_dds: invalid format \"%s\". Valid formats: BC1 BC3 BC4 BC5 BC6H BC7 RGBA32\n", opts.m_export_dds_format.c_str());
		return false;
	}

	if ((opts.m_output_filename.size()) && (opts.m_input_filenames.size() > 1))
		warning_printf("-output_file is ignored with multiple inputs; using <base>_<FORMAT>.dds names\n");

	// Output name: -output_file (single input only), else <base>_<FORMAT>.dds.
	// -output_path sets the directory.
	auto get_output_filename = [&opts](const std::string& input_filename) -> std::string
	{
		std::string output_filename;
		if ((opts.m_output_filename.size()) && (opts.m_input_filenames.size() == 1))
		{
			output_filename = opts.m_output_filename;
		}
		else
		{
			std::string base;
			string_get_filename(input_filename.c_str(), base);
			string_remove_extension(base);
			output_filename = string_format("%s_%s.dds", base.c_str(), opts.m_export_dds_format.c_str());

			if (opts.m_output_path.size())
				string_combine_path(output_filename, opts.m_output_path.c_str(), output_filename.c_str());
		}
		return output_filename;
	};

	// Never overwrite an input, checked before anything is written.
	{
		const file_registry input_set(opts.m_input_filenames);
		for (size_t file_index = 0; file_index < opts.m_input_filenames.size(); file_index++)
			if (!basisu::check_output_not_input(get_output_filename(opts.m_input_filenames[file_index]), input_set, opts.m_input_filenames))
				return false;
	}

	uint32_t num_succeeded = 0;

	// Per-file errors skip-and-continue so one bad file doesn't abandon the batch.
	for (size_t file_index = 0; file_index < opts.m_input_filenames.size(); file_index++)
	{
		const std::string& input_filename = opts.m_input_filenames[file_index];

		std::string ext(string_get_extension(input_filename));
		if (strcasecmp(ext.c_str(), "ktx2") != 0)
		{
			error_printf("-export_dds: input file \"%s\" is not a .ktx2 file, skipping\n", input_filename.c_str());
			continue;
		}

		uint8_vec ktx2_file_data;
		if (!read_file_to_vec(input_filename.c_str(), ktx2_file_data))
		{
			error_printf("Failed reading input file \"%s\", skipping\n", input_filename.c_str());
			continue;
		}

		basist::ktx2_transcoder dec;
		if (!dec.init(ktx2_file_data.data(), ktx2_file_data.size_u32()))
		{
			error_printf("Failed parsing KTX2 file \"%s\", skipping\n", input_filename.c_str());
			continue;
		}

		uint8_vec dds_data;
		// -1 = auto sRGB; decode flags and -transcode_channels from the same options -unpack uses (deblocking, HQ, etc.).
		const transcode_channels chans = get_transcode_channels_from_options(opts);
		std::string chan_msg;
		if (transcode_channels_unavailable(chans, fmt, dec.is_etc1s(), dec.get_has_alpha() != 0, chan_msg))
		{
			error_printf("Failed exporting \"%s\" to a %s DDS file: %s, skipping\n", input_filename.c_str(), opts.m_export_dds_format.c_str(), chan_msg.c_str());
			continue;
		}
		if (!transcode_ktx2_to_dds(dec, fmt, dds_data, -1, get_transcode_flags_from_options(opts), chans.m_c0, chans.m_c1))
		{
			error_printf("Failed exporting \"%s\" to a %s DDS file, skipping\n", input_filename.c_str(), opts.m_export_dds_format.c_str());
			continue;
		}

		const std::string output_filename(get_output_filename(input_filename));

		if (!write_vec_to_file(output_filename.c_str(), dds_data))
		{
			error_printf("Failed writing output DDS file \"%s\", skipping\n", output_filename.c_str());
			continue;
		}

		printf("Wrote DDS file \"%s\": %u bytes, format %s, %ux%u, %u level(s), %u layer(s), %u face(s)\n",
			output_filename.c_str(), dds_data.size_u32(), opts.m_export_dds_format.c_str(),
			dec.get_width(), dec.get_height(), dec.get_levels(), maximum<uint32_t>(1, dec.get_layers()), dec.get_faces());

		num_succeeded++;
	}

	// Skip-and-continue above, but the run succeeds only if every input did.
	return num_succeeded == opts.m_input_filenames.size();
}

// Maps an -export_ktx format string to a transcoder_texture_format. Compressed
// formats only (the KTX1 writer doesn't do uncompressed yet). Case-insensitive.
static bool parse_export_ktx_format(const std::string& s, basist::transcoder_texture_format& fmt)
{
	typedef basist::transcoder_texture_format tf;

	static const struct { const char* pName; tf fmt; } s_map[] =
	{
		{ "BC1", tf::cTFBC1_RGB }, { "BC3", tf::cTFBC3_RGBA }, { "BC4", tf::cTFBC4_R }, { "BC5", tf::cTFBC5_RG },
		{ "BC6H", tf::cTFBC6H }, { "BC7", tf::cTFBC7_RGBA },
		// "ETC2" = ETC2 RGBA (EAC alpha + color, 16 bytes), as everywhere else; use ETC2_RGB for the opaque 8-byte format.
		{ "ETC1", tf::cTFETC1_RGB }, { "ETC2", tf::cTFETC2_RGBA }, { "ETC2_RGBA", tf::cTFETC2_RGBA }, { "ETC2_RGB", tf::cTFETC2_RGB },
		{ "EAC_R11", tf::cTFETC2_EAC_R11 }, { "EAC_RG11", tf::cTFETC2_EAC_RG11 },
		{ "PVRTC1", tf::cTFPVRTC1_4_RGBA }, { "PVRTC1_RGBA", tf::cTFPVRTC1_4_RGBA }, { "PVRTC1_RGB", tf::cTFPVRTC1_4_RGB },
		{ "PVRTC2", tf::cTFPVRTC2_4_RGBA }, { "PVRTC2_RGBA", tf::cTFPVRTC2_4_RGBA }, { "PVRTC2_RGB", tf::cTFPVRTC2_4_RGB },
		{ "ASTC", tf::cTFASTC_LDR_4x4_RGBA }, { "ASTC_4x4", tf::cTFASTC_LDR_4x4_RGBA },
		{ "ASTC_5x4", tf::cTFASTC_LDR_5x4_RGBA }, { "ASTC_5x5", tf::cTFASTC_LDR_5x5_RGBA },
		{ "ASTC_6x5", tf::cTFASTC_LDR_6x5_RGBA }, { "ASTC_6x6", tf::cTFASTC_LDR_6x6_RGBA },
		{ "ASTC_8x5", tf::cTFASTC_LDR_8x5_RGBA }, { "ASTC_8x6", tf::cTFASTC_LDR_8x6_RGBA },
		{ "ASTC_10x5", tf::cTFASTC_LDR_10x5_RGBA }, { "ASTC_10x6", tf::cTFASTC_LDR_10x6_RGBA },
		{ "ASTC_8x8", tf::cTFASTC_LDR_8x8_RGBA }, { "ASTC_10x8", tf::cTFASTC_LDR_10x8_RGBA },
		{ "ASTC_10x10", tf::cTFASTC_LDR_10x10_RGBA }, { "ASTC_12x10", tf::cTFASTC_LDR_12x10_RGBA },
		{ "ASTC_12x12", tf::cTFASTC_LDR_12x12_RGBA },
		{ "ASTC_HDR_4x4", tf::cTFASTC_HDR_4x4_RGBA }, { "ASTC_HDR_6x6", tf::cTFASTC_HDR_6x6_RGBA },
		// Standard ASTC HDR 5x4-12x12: a block copy, only from a standard ASTC HDR .KTX2 of the same block size.
		{ "ASTC_HDR_5x4", tf::cTFASTC_HDR_5x4_RGBA }, { "ASTC_HDR_5x5", tf::cTFASTC_HDR_5x5_RGBA },
		{ "ASTC_HDR_6x5", tf::cTFASTC_HDR_6x5_RGBA },
		{ "ASTC_HDR_8x5", tf::cTFASTC_HDR_8x5_RGBA }, { "ASTC_HDR_8x6", tf::cTFASTC_HDR_8x6_RGBA },
		{ "ASTC_HDR_10x5", tf::cTFASTC_HDR_10x5_RGBA }, { "ASTC_HDR_10x6", tf::cTFASTC_HDR_10x6_RGBA },
		{ "ASTC_HDR_8x8", tf::cTFASTC_HDR_8x8_RGBA }, { "ASTC_HDR_10x8", tf::cTFASTC_HDR_10x8_RGBA },
		{ "ASTC_HDR_10x10", tf::cTFASTC_HDR_10x10_RGBA }, { "ASTC_HDR_12x10", tf::cTFASTC_HDR_12x10_RGBA },
		{ "ASTC_HDR_12x12", tf::cTFASTC_HDR_12x12_RGBA },
	};

	for (uint32_t i = 0; i < (uint32_t)std::size(s_map); i++)
	{
		if (strcasecmp(s.c_str(), s_map[i].pName) == 0)
		{
			fmt = s_map[i].fmt;
			return true;
		}
	}

	return false;
}

// -export_ktx <FORMAT>: transcodes each input .ktx2 file to a compressed KTX1 (.ktx)
// file (all mip levels/array layers/cubemap faces). Compressed formats only.
static bool export_ktx_mode(command_line_params& opts)
{
	if (!opts.m_input_filenames.size())
	{
		error_printf("-export_ktx: no input .ktx2 file(s) specified (use -file)\n");
		return false;
	}

	basist::transcoder_texture_format fmt;
	if (!parse_export_ktx_format(opts.m_export_ktx_format, fmt))
	{
		error_printf("-export_ktx: invalid/unsupported format \"%s\". Valid: BC1 BC3 BC4 BC5 BC6H BC7 ETC1 ETC2_RGB ETC2_RGBA ETC2 (= ETC2_RGBA) EAC_R11 EAC_RG11 PVRTC1[_RGB] PVRTC2[_RGB] ASTC ASTC_<WxH> ASTC_HDR_<WxH>\n", opts.m_export_ktx_format.c_str());
		return false;
	}

	if ((opts.m_output_filename.size()) && (opts.m_input_filenames.size() > 1))
		warning_printf("-output_file is ignored with multiple inputs; using <base>_<FORMAT>.ktx names\n");

	// Output name: -output_file (single input only), else <base>_<FORMAT>.ktx.
	// -output_path sets the directory.
	auto get_output_filename = [&opts](const std::string& input_filename) -> std::string
	{
		std::string output_filename;
		if ((opts.m_output_filename.size()) && (opts.m_input_filenames.size() == 1))
		{
			output_filename = opts.m_output_filename;
		}
		else
		{
			std::string base;
			string_get_filename(input_filename.c_str(), base);
			string_remove_extension(base);
			output_filename = string_format("%s_%s.ktx", base.c_str(), opts.m_export_ktx_format.c_str());

			if (opts.m_output_path.size())
				string_combine_path(output_filename, opts.m_output_path.c_str(), output_filename.c_str());
		}
		return output_filename;
	};

	// Never overwrite an input, checked before anything is written.
	{
		const file_registry input_set(opts.m_input_filenames);
		for (size_t file_index = 0; file_index < opts.m_input_filenames.size(); file_index++)
			if (!basisu::check_output_not_input(get_output_filename(opts.m_input_filenames[file_index]), input_set, opts.m_input_filenames))
				return false;
	}

	uint32_t num_succeeded = 0;

	// Per-file errors skip-and-continue so one bad file doesn't abandon the batch.
	for (size_t file_index = 0; file_index < opts.m_input_filenames.size(); file_index++)
	{
		const std::string& input_filename = opts.m_input_filenames[file_index];

		std::string ext(string_get_extension(input_filename));
		if (strcasecmp(ext.c_str(), "ktx2") != 0)
		{
			error_printf("-export_ktx: input file \"%s\" is not a .ktx2 file, skipping\n", input_filename.c_str());
			continue;
		}

		uint8_vec ktx2_file_data;
		if (!read_file_to_vec(input_filename.c_str(), ktx2_file_data))
		{
			error_printf("Failed reading input file \"%s\", skipping\n", input_filename.c_str());
			continue;
		}

		basist::ktx2_transcoder dec;
		if (!dec.init(ktx2_file_data.data(), ktx2_file_data.size_u32()))
		{
			error_printf("Failed parsing KTX2 file \"%s\", skipping\n", input_filename.c_str());
			continue;
		}

		uint8_vec ktx_data;
		// -1 = auto sRGB; decode flags and -transcode_channels from the same options -unpack uses (deblocking, HQ, etc.).
		const transcode_channels chans = get_transcode_channels_from_options(opts);
		std::string chan_msg;
		if (transcode_channels_unavailable(chans, fmt, dec.is_etc1s(), dec.get_has_alpha() != 0, chan_msg))
		{
			error_printf("Failed exporting \"%s\" to a %s KTX file: %s, skipping\n", input_filename.c_str(), opts.m_export_ktx_format.c_str(), chan_msg.c_str());
			continue;
		}
		if (!transcode_ktx2_to_ktx(dec, fmt, ktx_data, -1, get_transcode_flags_from_options(opts), chans.m_c0, chans.m_c1))
		{
			error_printf("Failed exporting \"%s\" to a %s KTX file, skipping\n", input_filename.c_str(), opts.m_export_ktx_format.c_str());
			continue;
		}

		const std::string output_filename(get_output_filename(input_filename));

		if (!write_vec_to_file(output_filename.c_str(), ktx_data))
		{
			error_printf("Failed writing output KTX file \"%s\", skipping\n", output_filename.c_str());
			continue;
		}

		printf("Wrote KTX file \"%s\": %u bytes, format %s, %ux%u, %u level(s), %u layer(s), %u face(s)\n",
			output_filename.c_str(), ktx_data.size_u32(), opts.m_export_ktx_format.c_str(),
			dec.get_width(), dec.get_height(), dec.get_levels(), maximum<uint32_t>(1, dec.get_layers()), dec.get_faces());

		num_succeeded++;
	}

	// Skip-and-continue above, but the run succeeds only if every input did.
	return num_succeeded == opts.m_input_filenames.size();
}

// --tinydds_info <file(s)>: prints high-level header info for each input .DDS file (via tinydds)
// (header only, no pixel decode) -- a quick sanity check for exported DDS files.
static bool tinydds_info_mode(command_line_params& opts)
{
	if (!opts.m_input_filenames.size())
	{
		error_printf("--tinydds_info: no input .DDS file(s) specified (use -file)\n");
		return false;
	}

	uint32_t num_ok = 0;
	for (size_t i = 0; i < opts.m_input_filenames.size(); i++)
	{
		if (i)
			printf("\n");
		if (print_dds_info(opts.m_input_filenames[i].c_str()))
			num_ok++;
	}

	// Every input must succeed (a bad file is reported, the rest are still printed).
	return num_ok == opts.m_input_filenames.size();
}

// --ktx_info <file(s)>: prints the KTX1 (.ktx) header fields for each input file
// (header only, no key/value or image data) -- a quick sanity check for exports.
static bool ktx_info_mode(command_line_params& opts)
{
	if (!opts.m_input_filenames.size())
	{
		error_printf("--ktx_info: no input .ktx file(s) specified (use -file)\n");
		return false;
	}

	uint32_t num_ok = 0;
	for (size_t i = 0; i < opts.m_input_filenames.size(); i++)
	{
		if (i)
			printf("\n");
		if (print_ktx_info(opts.m_input_filenames[i].c_str()))
			num_ok++;
	}

	// Every input must succeed (a bad file is reported, the rest are still printed).
	return num_ok == opts.m_input_filenames.size();
}

// -output_file / -output_path, checked once the mode is known: says when one of them is ignored (warnings, stdout), and fails up front -- before
// any encoding or transcoding -- if the -output_path directory the mode would write to doesn't exist.
static bool check_output_file_and_path(const command_line_params& opts)
{
	const tool_mode mode = opts.m_mode;

	// The modes that write to -output_file (the -export_* modes only with a single input; with several they say so themselves).
	const bool export_mode = (mode == cExportDDS) || (mode == cExportKTX);
	const bool mode_uses_output_file = (mode == cDefault) || (mode == cCompress) || (mode == cDDS) || (mode == cCombineImages) ||
		(export_mode && (opts.m_input_filenames.size() <= 1));
	// The modes that write files into -output_path (when -output_file doesn't name the output).
	const bool mode_uses_output_path = (mode == cDefault) || (mode == cCompress) || (mode == cDDS) || (mode == cCombineImages) || export_mode ||
		(mode == cUnpack) || (mode == cTonemapImage) || (mode == cCompare) || (mode == cGenRandomASTC);

	bool output_file_used = false;
	if (opts.m_output_filename.size())
	{
		if (mode_uses_output_file)
			output_file_used = true;
		else if (export_mode)
		{
			// Several inputs: the -export_* modes print their own warning.
		}
		else if (mode == cUnpack)
			warning_printf("-output_file \"%s\" is ignored: -unpack writes several files named after the input (use -output_path to choose their directory)\n", opts.m_output_filename.c_str());
		else if ((mode == cValidate) || (mode == cInfo))
			warning_printf("-output_file \"%s\" is ignored: %s doesn't write output files\n", opts.m_output_filename.c_str(), (mode == cValidate) ? "-validate" : "-info");
		else
			warning_printf("-output_file \"%s\" is ignored: only compression, -dds, -export_dds, -export_ktx and -combine write to -output_file\n", opts.m_output_filename.c_str());
	}

	if (opts.m_output_path.size())
	{
		if (output_file_used)
		{
			// As basisu_pack/basisu_unpack: -output_file wins over -output_path.
			warning_printf("-output_path \"%s\" is ignored because -output_file is given; writing \"%s\" (put the directory in the -output_file path instead)\n",
				opts.m_output_path.c_str(), opts.m_output_filename.c_str());
		}
		else if (mode_uses_output_path)
		{
			if (!check_output_path_dir(opts.m_output_path))
				return false;
		}
		else
		{
			warning_printf("-output_path \"%s\" is ignored in this mode\n", opts.m_output_path.c_str());
		}
	}

	return true;
}

// Read-only pre-scan for ONLY the flags that must be known before basisu_encoder_init():
//   - -no_simd / -no_sse: disable all optional SIMD before encoder/transcoder/fpng2 init
//   - -opencl_serialize: serialize OpenCL calls during init
//   - -opencl / -clbench: initialize OpenCL in basisu_encoder_init()
// Does NOT modify or strip argv (in the real parser, -no_simd/-no_sse succeeds if already applied
// and fails closed if SIMD is still allowed, while -opencl_serialize is accepted as a no-op),
// avoiding any duplicate option-arity table or token-shifting hazards.
static void prescan_init_options(
	int argc, const char** argv,
	bool& use_opencl, bool& opencl_force_serialization, bool& no_simd_flag,
	int& rt_encode_arg_index)
{
	use_opencl = false;
	opencl_force_serialization = false;
	no_simd_flag = false;
	rt_encode_arg_index = -1;
	if ((argc <= 0) || !argv)
		return;

	bool has_help_flag = false;
	bool checked_first_cmd = false;

	for (int i = 1; i < argc; i++)
	{
		const char* pArg = argv[i];
		if (strcmp(pArg, "--") == 0)
			break;

		// Identify -rt_encode even if preceded by -no_simd / -no_sse.
		if (!checked_first_cmd && !opt_match(pArg, { "-no_simd", "-no_sse" }))
		{
			checked_first_cmd = true;
			if (opt_match(pArg, "-rt_encode"))
				rt_encode_arg_index = i;
		}

		// Skip the filename/path argument of the common file/dir flags so literal paths like "-no_simd" don't trip init flags.
		if (opt_match(pArg, { "-file", "-alpha_file", "-output_file", "-out_file", "-output_path", "-out_path" }))
		{
			if (i + 1 < argc)
				i++;
			continue;
		}

		if (opt_match(pArg, { "-help", "-h", "-help_all", "-help-all" }) || (strcmp(pArg, "-?") == 0))
			has_help_flag = true;
		else if (opt_match(pArg, { "-no_simd", "-no_sse" }))
			no_simd_flag = true;
		else if (opt_match(pArg, "-opencl_serialize"))
			opencl_force_serialization = true;
		else if (opt_match(pArg, { "-opencl", "-clbench" }))
			use_opencl = true;
	}

	// Don't initialize OpenCL (or emit OpenCL warnings) when only printing help or invoking -rt_encode.
	if (has_help_flag || (rt_encode_arg_index >= 1))
		use_opencl = false;
}

static int main_internal(int argc, const char** argv)
{
	printf("Basis Universal LDR/HDR GPU Texture Supercompression System v" BASISU_TOOL_VERSION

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

#ifdef FORCE_SAN_FAILURE
	force_san_failure();
#endif

	//interval_timer tm;
	//tm.start();

	// Read-only pre-scan for ONLY the options needed before basisu_encoder_init() (without modifying argv).
	// Full command-line parsing deliberately happens after basisu_encoder_init().
	bool use_opencl = false;
	bool opencl_force_serialization = false;
	bool no_simd_flag = false;
	int rt_encode_arg_index = -1;
	prescan_init_options(argc, argv, use_opencl, opencl_force_serialization, no_simd_flag, rt_encode_arg_index);

#if !BASISU_SUPPORT_OPENCL
	if (use_opencl)
	{
		warning_printf("-opencl specified, but OpenCL support was not defined or enabled at compile time! With cmake, use -D BASISU_OPENCL=1. Falling back to CPU compression.\n");
	}
#endif

	// -no_simd (alias -no_sse) disables all optional SIMD code paths in both the encoder and the transcoder (see basisu_encoder_init()).
	basisu_encoder_init(use_opencl, opencl_force_serialization, !no_simd_flag);

	// Real-time raster -> GPU block encoding has its own dedicated option namespace (-rt_format, -rt_hq, -rt_threads, etc.).
	if (rt_encode_arg_index >= 1)
	{
		return rt_encode_tool(argc, argv, rt_encode_arg_index) ? EXIT_SUCCESS : EXIT_FAILURE;
	}

	//printf("Encoder and transcoder libraries initialized in %3.3f ms\n", tm.get_elapsed_ms());
		
	if ((argc <= 1) || !argv)
	{
		print_usage_short();
		return EXIT_FAILURE;
	}
		
	command_line_params opts;

#if defined(__wasi__) && !BASISU_WASI_THREADS
	opts.m_comp_params.m_multithreading = false;
#endif

	if (!opts.parse(argc, argv))
	{
		//print_usage_short();
		return EXIT_FAILURE;
	}

	if (opts.m_exit_early)
		return opts.m_exit_code;

#if BASISU_SUPPORT_SSE
	printf("Using SSE 4.1: %u, Transcoder SIMD: %s, Multithreading: %u, Zstandard support: %u, OpenCL: %u\n", g_cpu_supports_sse41, basist::basisu_transcoder_get_simd_kind(), (uint32_t)opts.m_comp_params.m_multithreading, basist::basisu_transcoder_supports_ktx2_zstd(), opencl_is_available());
#else
	printf("No SSE, Transcoder SIMD: %s, Multithreading: %u, Zstandard support: %u, OpenCL: %u\n", basist::basisu_transcoder_get_simd_kind(), (uint32_t)opts.m_comp_params.m_multithreading, basist::basisu_transcoder_supports_ktx2_zstd(), opencl_is_available());
#endif
		
	// Skip @listing_file expansion for developer/low-level modes whose positional args are raw paths/prefixes.
	if ((opts.m_mode != cTestDDS) && (opts.m_mode != cTestDDSOverwrite) && (opts.m_mode != cDevAstcFuzz))
	{
		if (!opts.process_listing_files())
			return EXIT_FAILURE;
	}

	if (opts.m_mode == cDefault)
	{
		for (size_t i = 0; i < opts.m_input_filenames.size(); i++)
		{
			std::string ext(string_get_extension(opts.m_input_filenames[i]));
			if ((strcasecmp(ext.c_str(), "basis") == 0) || (strcasecmp(ext.c_str(), "ktx") == 0) || (strcasecmp(ext.c_str(), "ktx2") == 0))
			{
				// If they haven't specified any modes, and they give us a .basis/.ktx2 file, then assume they want to unpack it.
				// NOTE: a bare .dds is intentionally NOT auto-unpacked -- it is a valid compressor SOURCE image
				// (read_uncompressed_dds_file). To unpack a .dds use -unpack, or -info for header info.
				opts.m_mode = cUnpack;
				break;
			}
		}
	}

	// Note: -info/-validate/-unpack all flow through unpack_and_validate_mode(), which sniffs each input's
	// magic per-file (KTX2 / DDS / KTX1 / .basis) and routes it to the right handler -- so a mixed-type input
	// list (e.g. a .ktx2 and a .dds on one command line) works without any extension-based mode rerouting.

	bool status = false;

	if (!check_output_file_and_path(opts))
		return EXIT_FAILURE;

	// -bc7_exact_opaque_alpha is a -dds option (BC7 .DDS output): say so when it would be ignored, naming the option the user most likely meant.
	if ((opts.m_dds_bc7_exact_opaque_alpha) && (opts.m_mode != cDDS))
	{
		const bool compressing = (opts.m_mode == cDefault) || (opts.m_mode == cCompress);
		if (compressing && basis_tex_format_is_xubc7(opts.m_comp_params.get_format_mode()))
			warning_printf("-bc7_exact_opaque_alpha is ignored: it only applies to -dds BC7 output; for XUBC7 use -xubc7_exact_opaque_alpha\n");
		else
			warning_printf("-bc7_exact_opaque_alpha is ignored: it only applies to -dds BC7 output (when transcoding to BC7, use -bc7_exact_opaque_alpha_transcoding)\n");
	}

	switch (opts.m_mode)
	{
	case cDefault:
	case cCompress:
		status = compress_mode(opts);
		break;
	case cValidate:
	case cInfo:
	case cUnpack:
		status = unpack_and_validate_mode(opts);
		break;
	case cCompare:
		status = compare_mode(opts);
		break;
	case cCompareHVS:
		status = compare_hvs_mode(opts);
		break;
	case cHDRCompare:
		status = hdr_compare_mode(opts);
		break;
	case cImageDumpStats:
		status = image_stats_mode(opts);
		break;
	case cVersion:
		status = true; // We printed the version at the beginning of main_internal
		break;
	case cBench:
		status = bench_mode(opts);
		break;
	case cCompSize:
		status = compsize_mode(opts);
		break;
	case cTestLDR:
		status = test_mode_ldr(opts);
		break;
	case cTestXUASTCLDR:
		status = test_mode_xuastc_ldr(opts);
		break;
	case cTestCodecs:
		status = test_codecs_run(opts);
		break;
	case cTestCodecsGen:
		status = test_codecs_generate(opts);
		break;
	case cTestHDR_4x4:
		status = test_mode_hdr(opts, basist::basis_tex_format::cUASTC_HDR_4x4, std::size(g_hdr_4x4_test_files), g_hdr_4x4_test_files, 0.0f);
		break;
	case cTestHDR_6x6:
		status = test_mode_hdr(opts, basist::basis_tex_format::cASTC_HDR_6x6, std::size(g_hdr_6x6_test_files), g_hdr_6x6_test_files, 0.0f);
		break;
	case cTestHDR_6x6i:
		status = test_mode_hdr_6x6i_entry(opts);
		break;
	case cTestMetrics:
		status = test_mode_metrics(opts);
		break;
	case cTestDeterminism:
	{
		if (opts.m_comp_params.m_allow_non_deterministic)
		{
			error_printf("-test_determinism validates deterministic backends only; -allow_non_deterministic cannot be combined with -test_determinism.\n");
			status = false;
			break;
		}
		if (!opts.m_explicit_debug)
			enable_debug_printf(false);
		const bool det_verbose = opts.m_test_determinism_verbose || opts.m_verbose_flag || opts.m_explicit_debug;
		status = basisu_run_determinism_test(nullptr, det_verbose, test_num_threads(opts));
		break;
	}
	case cTestDeterminismRegen:
	{
		if (opts.m_comp_params.m_allow_non_deterministic)
		{
			error_printf("-test_determinism_regen validates deterministic backends only; -allow_non_deterministic cannot be combined with -test_determinism_regen.\n");
			status = false;
			break;
		}
		if (!opts.m_explicit_debug)
			enable_debug_printf(false);
		const bool det_verbose = opts.m_test_determinism_verbose || opts.m_verbose_flag || opts.m_explicit_debug;
		std::string out_path = opts.m_test_determinism_regen_filename;
		if (out_path.empty())
		{
			const char* candidates[] = {
				"basisu_determinism_goldens.inl",
				"../basisu_determinism_goldens.inl",
				"../../basisu_determinism_goldens.inl"
			};
			for (const char* pCand : candidates)
			{
				std::error_code ec;
				if (std::filesystem::is_regular_file(pCand, ec) && !ec)
				{
					out_path = pCand;
					break;
				}
			}
			if (out_path.empty())
			{
				error_printf("-test_determinism_regen FAILED: could not locate existing \"basisu_determinism_goldens.inl\" in \".\", \"..\", or \"../..\".\n"
					"  Pass an explicit output path (e.g., `-test_determinism_regen /path/to/basisu_determinism_goldens.inl`).\n");
				status = false;
				break;
			}
		}
		status = basisu_run_determinism_test(out_path.c_str(), det_verbose, test_num_threads(opts));
		break;
	}
	case cTestAll:
		status = test_mode_all(opts);
		break;
	case cCLBench:
		status = clbench_mode(opts);
		break;
	case cSplitImage:
		status = split_image_mode(opts);
		break;
	case cCombineImages:
		status = combine_images_mode(opts);
		break;
	case cExtractChannel:
		status = extract_channel_mode(opts);
		break;
	case cExtractSwizzle:
		status = extract_swizzle_mode(opts);
		break;
	case cExtractRegion:
		status = extract_region_mode(opts);
		break;
	case cTonemapImage:
		status = tonemap_image_mode(opts);
		break;
	case cDDS:
		status = dds_mode(opts);
		break;
	case cExportDDS:
		status = export_dds_mode(opts);
		break;
	case cExportKTX:
		status = export_ktx_mode(opts);
		break;
	case cTinyDDSInfo:
		status = tinydds_info_mode(opts);
		break;
	case cKTXInfo:
		status = ktx_info_mode(opts);
		break;
	case cBenchmarkSingle:
		status = benchmark_single_mode(opts);
		break;
	case cBenchmarkSweep:
		status = benchmark_sweep_mode(opts);
		break;
	case cGenRandomASTC:
		status = run_gen_random_astc_mode(opts.m_gen_random_astc, opts.m_output_path, opts.m_comp_params.m_ktx2_and_basis_srgb_transfer_function);
		break;
	case cPeekASTC:
		if (opts.m_input_filenames.size() != 1)
		{
			fmt_error_printf("Requires filename argument of .astc file\n");
			status = false;
		}
		else
		{
			status = peek_astc_file(opts.m_input_filenames[0].c_str());
		}
		break;
	// Developer/low-level only (intentionally omitted from help text):
	case cDevAstcFuzz:
		if (!opts.m_input_filenames.empty())
		{
			fmt_error_printf("-dev_astc_fuzz does not take input filenames\n");
			status = false;
		}
		else
		{
			status = xuastc_ldr_decoder_fuzz_test();
		}
		break;
	case cTestDDS:
		status = test_dds(opts);
		break;
	case cTestDDSOverwrite:
		status = test_dds_overwrite(opts);
		break;
	default:
		assert(0);
		break;
	}

	return status ? EXIT_SUCCESS : EXIT_FAILURE;
}

//-----------------------------------------------------------------------------------

#if CLEAR_WIN32_CONSOLE
void clear_console() 
{
	//if (!IsDebuggerPresent())
	//	return;

	HANDLE hConsole = GetStdHandle(STD_OUTPUT_HANDLE);
	CONSOLE_SCREEN_BUFFER_INFO csbi;
	DWORD consoleSize, charsWritten;
	COORD topLeft = { 0, 0 };

	// Get console screen buffer info
	GetConsoleScreenBufferInfo(hConsole, &csbi);
	consoleSize = csbi.dwSize.X * csbi.dwSize.Y;

	// Fill the entire screen with spaces
	FillConsoleOutputCharacter(hConsole, ' ', consoleSize, topLeft, &charsWritten);

	// Set the cursor at the top left corner
	SetConsoleCursorPosition(hConsole, topLeft);
}
#endif

//-----------------------------------------------------------------------------------

// Attempt to detect AddressSanitizer (ASan) across compilers - only used for debug 
// output purposes.
#ifndef DETECT_ASAN_H
#define DETECT_ASAN_H

// Start with ASAN disabled
#undef USING_ASAN

#if defined(__wasi__)
    #define USING_ASAN 0
#else
    // --- Clang / Apple Clang: use __has_feature ---
    #if defined(__has_feature)
    #  if __has_feature(address_sanitizer)
    #    define USING_ASAN 1
    #  endif
    #endif

    // --- GCC: __SANITIZE_ADDRESS__ ---
    #if defined(__SANITIZE_ADDRESS__)
    #  define USING_ASAN 1
    #endif
#endif // #if defined(__wasi__)

// If still undefined, ensure USING_ASAN is cleanly defined to 0
#ifndef USING_ASAN
#  define USING_ASAN 0
#endif

#endif // DETECT_ASAN_H

//-----------------------------------------------------------------------------------

int main(int argc, const char** argv)
{
#ifdef _WIN32
	SetConsoleOutputCP(CP_UTF8);
#endif

#if CLEAR_WIN32_CONSOLE
	clear_console();
	fmt_printf("{}\n", argv[0]);
#endif

	basisu_print_debug_build_banner(); // first line of Debug builds: "DEBUG build (assertions enabled)" (encoder/basisu_debug_build.h)
#if USING_ASAN
	printf("Address sanitizer enabled\n");
#endif
					
	int status = EXIT_FAILURE;

#if BASISU_CATCH_EXCEPTIONS
	try
	{
		 status = main_internal(argc, argv);
	}
	catch (const std::exception &exc)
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
