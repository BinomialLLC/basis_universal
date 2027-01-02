// File: api_test_main.cpp - basisu_api_test: command line, cases, groups, reporting, exit code.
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

// Prints one FAIL line per failure (plus a repro line per failed case), one DIFF line per expected output difference (x87/FMA builds, see
// case_expected_diff()), one GROUP line per group, then "SUMMARY cases=N passed=N failed=N skipped=N expected_diffs=N time=Ns".
// The last line of a run is SUCCESS (exit code 0) or FAILURE (exit code 1 or 2); a usage error, --list or an abort prints no verdict.
// Exit code: 0 pass, 1 a check failed, 2 usage or setup error (incl. a run where no case passed, e.g. a filter that matches nothing).
#include "api_test.h"
#include "../encoder/basisu_debug_build.h"
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <map>
#include <mutex>
#include <atomic>
#include <float.h>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <unistd.h>
#include <limits.h>
#if defined(__APPLE__)
#include <mach-o/dyld.h>		// _NSGetExecutablePath (self_exe)
#elif defined(__FreeBSD__)
#include <sys/types.h>
#include <sys/sysctl.h>			// KERN_PROC_PATHNAME (self_exe)
#endif
#endif

static const char* g_usage =
	"Usage: basisu_api_test [--quick | --full | --extended] [--group <name>[,<name>...]] [--filter <substring>] [--case <id>] [--seed N]\n"
	"                       [--golden <file>] [--golden-write <file>] [--golden-dump <dir> [--golden-ref <dir>]] [--ktx2-files <dir>] [--list] [-v|--v|--verbose] [-q|--q|--quiet]\n"
	"  --quick (default)     the quick tier (seconds in Release on a fast box)\n"
	"  --full                more inputs, targets and layouts, header field mutants, the low-level classes on every\n"
	"                        target, and the goldens of the tracked test_files (about a minute in Release)\n"
	"  --extended            --full plus the nightly heavy parts: about 20,000 seeded mutants of 128x128 files (every image, several\n"
	"                        targets, determinism), misuse on every input, more layouts (a few minutes in Release; Debug much longer)\n"
	"  --group a,b           run only these groups: open supported quality thread layout quiet misuse capi stale corrupt ll etc1\n"
	"                        rtenc bc7 astc4x4 astclrdo mips resample levelcount div4 div4resize orient ktx2bc astchdr4x4 astchdr\n"
	"                        util metrics kvdstrict ktx2strict kvdwrite locale simd channels etc1sdef image hdrimage golden\n"
	"  --filter s            run only the cases whose id contains s\n"
	"  --case id             run only the case with exactly this id (ids: --list)\n"
	"  --seed N              seed of the corrupt/<input>/mut_<k> mutants, decimal (default 1)\n"
	"  --ktx2-files dir      the KTX2 test files (not in the repo; default: $BASISU_KTX2_TEST_FILES): group ktx2bc compares each\n"
	"                        BC file with its DDS twin, group astchdr4x4 checks dir/astc_hdr_4x4/, astchdr checks dir/astc_hdr_allsizes/.\n"
	"                        Without a dir each makes one skipped case; a dir without the files is a failure.\n"
	"  --golden f            the goldens file (default: api_test_goldens.txt in test_files/, which is searched for in ., .. and\n"
	"                        <exe dir>/..; the tracked files are always read from there)\n"
	"  --golden-write f      write the goldens file from this run (without etc2f: keeping the rows that still match) (implies --full;\n"
	"                        no --list or filter; nothing is written unless every other check passed)\n"
	"  --golden-dump d       also write d/golden_psnr.txt (every golden row's PSNR per level/layer/face, and the bc7 identity presets')\n"
	"                        and the tracked files' RGBA32 images, for api_test/compare_golden_dumps.py (implies --full)\n"
	"  --golden-ref r        with --golden-dump: measure against the reference build's RGBA32 images in r (its --golden-dump dir)\n"
	"  --list                print the case ids, run nothing\n"
	"  -v, --v, --verbose    verbose: CASE lines, measured values\n"
	"  -q, --q, --quiet      quiet: omit the startup notice banner\n"
	"Exit code: 0 pass, 1 a check failed, 2 usage or setup error (incl. no case passed, or a selected group made no case).\n"
	"A run's last line is SUCCESS (exit code 0; with skipped cases, \"SUCCESS (N skipped: <group> n, ...)\") or FAILURE (exit code 1 or 2).\n";

namespace at
{
	options g_opts;

	struct group_stats
	{
		uint32_t m_cases = 0, m_failed = 0, m_skipped = 0, m_diffs = 0;
		double m_secs = 0;
	};

	static std::string g_case, g_group;
	static std::atomic<bool> g_case_failed{ false };
	static std::mutex g_case_fail_mutex;
	static bool g_case_skipped, g_case_diff, g_setup_failed;
	static uint32_t g_passed, g_failed, g_skipped, g_expected_diffs;
	static basisu::interval_timer g_case_tm;
	static std::vector<std::string> g_group_order;
	static std::map<std::string, group_stats> g_groups;

	static std::string vformat(const char* pFmt, va_list args)
	{
		char buf[1024];
		vsnprintf(buf, sizeof(buf), pFmt, args);
		return buf;
	}

	bool group_enabled(const char* pGroup)
	{
		if ((g_opts.m_groups.size()) && (g_opts.m_groups.find(std::string(",") + pGroup + ",") == std::string::npos))
			return false;
		return (!g_opts.m_case.size()) || (g_opts.m_case.compare(0, strlen(pGroup) + 1, std::string(pGroup) + "/") == 0);
	}

	bool case_begin(const char* pFmt, ...)
	{
		va_list args;
		va_start(args, pFmt);
		const std::string id = vformat(pFmt, args);
		va_end(args);

		const std::string group = id.substr(0, id.find('/'));
		if ((!group_enabled(group.c_str())) || ((g_opts.m_case.size()) && (id != g_opts.m_case)))
			return false;
		if ((g_opts.m_filter.size()) && (!strstr(id.c_str(), g_opts.m_filter.c_str())))
			return false;

		if (g_opts.m_list)
		{
			printf("%s\n", id.c_str());
			return false;
		}

		// A caller-error record from outside any case (setup code) is a failure too.
		for (const caller_error_record& r : take_caller_errors())
			setup_fail("caller-error assert at %s:%d in %s() outside a case (before %s)", r.m_file.c_str(), r.m_line, r.m_func.c_str(), id.c_str());

		g_case = id;
		g_group = group;
		g_case_failed.store(false, std::memory_order_relaxed);
		g_case_skipped = false;
		g_case_diff = false;
		g_case_tm.start();

		// Flushed, so the last line names the case if an assert or crash ends the run.
		if (g_opts.m_verbose)
		{
			printf("CASE %s\n", id.c_str());
			fflush(stdout);
		}
		return true;
	}

	bool case_failed() { return g_case_failed.load(std::memory_order_relaxed); }

	void case_fail(const char* pFmt, ...)
	{
		va_list args;
		va_start(args, pFmt);
		const std::string msg = vformat(pFmt, args);
		va_end(args);
		std::lock_guard<std::mutex> lock(g_case_fail_mutex);
		printf("FAIL %s: %s\n", g_case.c_str(), msg.c_str());
		fflush(stdout);
		g_case_failed.store(true, std::memory_order_relaxed);
	}

#if (defined(__i386__) && !defined(__SSE2_MATH__)) || (defined(_M_IX86) && (!defined(_M_IX86_FP) || (_M_IX86_FP < 2))) || (defined(FLT_EVAL_METHOD) && (FLT_EVAL_METHOD == 2))
#define AT_FP_X87 1
#else
#define AT_FP_X87 0
	// The FMA contraction probe: a * b + c with a * b = 1 - 2^-54, which rounds to 1.0 before the add (result 0) unless the multiply-add is fused
	// (result -2^-54 for double, -2^-46 for float). The inputs are volatile, so the compiler can't fold it; it's compiled with this file's flags (in the test's builds, the
	// same as the library's).
	static volatile double g_fma_a = 1.0 + 1.0 / 134217728.0, g_fma_b = 1.0 - 1.0 / 134217728.0, g_fma_c = -1.0;
	static volatile float g_fma_fa = 1.0f + 1.0f / 8388608.0f, g_fma_fb = 1.0f - 1.0f / 8388608.0f, g_fma_fc = -1.0f;
	static double fma_probe_f64()
	{
		const double a = g_fma_a, b = g_fma_b, c = g_fma_c;
		return a * b + c;
	}
	static float fma_probe_f32()
	{
		const float a = g_fma_fa, b = g_fma_fb, c = g_fma_fc;
		return a * b + c;
	}
#endif

	bool fma_contraction_detected(float* pF32, double* pF64)
	{
#if AT_FP_X87
		if (pF32) *pF32 = 0.0f;
		if (pF64) *pF64 = 0.0;
		return false;
#else
		const float rf = fma_probe_f32();
		const double rd = fma_probe_f64();
		if (pF32) *pF32 = rf;
		if (pF64) *pF64 = rd;
		return (rf != 0.0f) || (rd != 0.0);
#endif
	}

	const char* fp_variant()
	{
#if AT_FP_X87
		return "x87";
#else
		static const bool s_fma = fma_contraction_detected();
		return s_fma ? "fma" : nullptr;
#endif
	}

	void case_expected_diff(const char* pFmt, ...)
	{
		va_list args;
		va_start(args, pFmt);
		const std::string msg = vformat(pFmt, args);
		va_end(args);
		if (!fp_variant())
		{
			case_fail("%s", msg.c_str());
			return;
		}
		printf("DIFF (expected, %s) %s: %s\n", fp_variant(), g_case.c_str(), msg.c_str());
		fflush(stdout);
		g_case_diff = true;
	}

	void case_skip(const char* pWhy)
	{
		printf("SKIP %s: %s\n", g_case.c_str(), pWhy);
		fflush(stdout);
		g_case_skipped = true;
	}

	// ---- The assert hook (at_assert_hook.h): caller-error records, and failed invariants.
	static std::mutex g_records_mutex;
	static std::vector<caller_error_record> g_records;

	static const char* base_name(const char* pPath)
	{
		const char* p = pPath;
		for (const char* q = pPath; *q; q++)
			if ((*q == '/') || (*q == '\\'))
				p = q + 1;
		return p;
	}

	void caller_error(const char* pFile, int line, const char* pFunc)
	{
		std::lock_guard<std::mutex> lock(g_records_mutex);
		g_records.push_back({ base_name(pFile), line, pFunc });
	}

	[[noreturn]] void assert_failed(const char* pExpr, const char* pFile, int line)
	{
		printf("ASSERT FAILED %s at %s:%d in case %s\n", pExpr, base_name(pFile), line, g_case.size() ? g_case.c_str() : "(none)");
		fflush(stdout);
		abort();
	}

	bool caller_errors_pending()
	{
		std::lock_guard<std::mutex> lock(g_records_mutex);
		return !g_records.empty();
	}

	std::vector<caller_error_record> take_caller_errors()
	{
		std::lock_guard<std::mutex> lock(g_records_mutex);
		std::vector<caller_error_record> r;
		r.swap(g_records);
		return r;
	}

	// True if s is one of the '|' separated names in pList.
	static bool in_list(const char* pList, const std::string& s)
	{
		return (std::string("|") + pList + "|").find("|" + s + "|") != std::string::npos;
	}

	void expect_caller_error(const char* pFile, const char* pFunc, uint32_t min_count, uint32_t max_count)
	{
		const std::vector<caller_error_record> r = take_caller_errors();
		std::string list;
		for (const caller_error_record& e : r)
			list += " " + e.m_func + "() " + e.m_file + ":" + std::to_string(e.m_line);
		if (g_release)
		{
			// Release: the asserts are compiled out, there can't be a record.
			if (r.size())
				case_fail("caller-error records in a Release build:%s", list.c_str());
		}
		else if ((r.size() < min_count) || (r.size() > max_count) ||
			((r.size()) && ((!in_list(pFile, r[0].m_file)) || (!in_list(pFunc, r[0].m_func)))))
			case_fail("expected %u..%u caller-error record(s), the first in %s() in %s, got %u:%s", min_count, max_count, pFunc, pFile, (uint32_t)r.size(), list.c_str());
		else
			vlog("  caller-error records:%s\n", list.c_str());
	}

	void case_end()
	{
		// Every case but the misuse calls (which take their records with expect_caller_error()) must end without a caller-error record.
		for (const caller_error_record& r : take_caller_errors())
			case_fail("caller-error assert at %s:%d in %s() (a caller error reached from a valid call or from file data)", r.m_file.c_str(), r.m_line, r.m_func.c_str());

		if (!g_groups.count(g_group))
			g_group_order.push_back(g_group);
		group_stats& gs = g_groups[g_group];
		gs.m_cases++;
		gs.m_secs += g_case_tm.get_elapsed_secs();

		if (g_case_failed.load(std::memory_order_relaxed))
		{
			g_failed++;
			gs.m_failed++;
			// The options that change a case: the tier, the mutant seed, the goldens file and the KTX2 test files dir.
			printf("  repro: basisu_api_test%s", g_opts.extended() ? " --extended" : (g_opts.full() ? " --full" : ""));
			if (g_opts.m_seed != 1)
				printf(" --seed %u", g_opts.m_seed);
			if (g_opts.m_golden.size())
				printf(" --golden %s", g_opts.m_golden.c_str());
			if (g_opts.m_ktx2_files.size())
				printf(" --ktx2-files %s", g_opts.m_ktx2_files.c_str());
			printf(" --case %s\n", g_case.c_str());
		}
		else if (g_case_skipped)
		{
			g_skipped++;
			gs.m_skipped++;
		}
		else
		{
			g_passed++;
			g_expected_diffs += g_case_diff ? 1 : 0;
			gs.m_diffs += g_case_diff ? 1 : 0;
		}
		g_case.clear();
	}

	void setup_fail(const char* pFmt, ...)
	{
		va_list args;
		va_start(args, pFmt);
		printf("FAIL setup: %s\n", vformat(pFmt, args).c_str());
		va_end(args);
		g_setup_failed = true;
	}

	void vlog(const char* pFmt, ...)
	{
		if (!g_opts.m_verbose)
			return;
		va_list args;
		va_start(args, pFmt);
		vprintf(pFmt, args);
		va_end(args);
	}

	uint32_t total_failed() { return g_failed + (g_setup_failed ? 1 : 0); }

	uint64_t fnv1a64(const void* p, size_t n, uint64_t h)
	{
		for (size_t i = 0; i < n; i++)
			h = (h ^ static_cast<const uint8_t*>(p)[i]) * 0x100000001B3ull;
		return h;
	}

	// This executable's path, or "" if it can't be found (test_files_dir() then only searches . and ..).
	std::string self_exe()
	{
#ifdef _WIN32
		char buf[MAX_PATH * 4] = {};
		GetModuleFileNameA(nullptr, buf, sizeof(buf) - 1);
		return buf;
#elif defined(__APPLE__)
		// _NSGetExecutablePath may return a path with symlinks or ./.. in it: realpath() cleans it up (the raw path if that fails).
		uint32_t size = 0;
		_NSGetExecutablePath(nullptr, &size);	// sets size (including the terminator)
		if (!size)
			return std::string();
		std::vector<char> raw(size + 1, 0);
		if (_NSGetExecutablePath(raw.data(), &size) != 0)
			return std::string();
		char resolved[PATH_MAX] = {};
		return realpath(raw.data(), resolved) ? std::string(resolved) : std::string(raw.data());
#elif defined(__FreeBSD__)
		// /proc is usually not mounted on FreeBSD.
		int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1 };
		char buf[PATH_MAX + 1] = {};
		size_t len = sizeof(buf) - 1;
		if (sysctl(mib, 4, buf, &len, nullptr, 0) != 0)
			return std::string();
		return std::string(buf);
#else
		char buf[4096] = {};
		const ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
		return (n > 0) ? std::string(buf, (size_t)n) : std::string();
#endif
	}

} // namespace at

using namespace at;

static int usage()
{
	printf("%s", g_usage);
	return 2;
}

int main(int argc, char** argv)
{
	basisu_print_debug_build_banner(); // first line of Debug builds: "DEBUG build (assertions enabled)" (encoder/basisu_debug_build.h)

	static const char* s_groups[] = { "open", "supported", "quality", "thread", "layout", "quiet", "misuse", "capi", "stale", "corrupt", "ll", "etc1", "rtenc", "bc7", "astc4x4", "astclrdo", "mips", "resample", "levelcount", "kvdstrict", "ktx2strict", "kvdwrite", "locale", "simd", "div4", "div4resize", "orient", "ktx2bc", "astchdr4x4", "astchdr", "channels", "etc1sdef", "image", "hdrimage", "util", "metrics", "golden" };

	for (int i = 1; i < argc; i++)
	{
		const bool has_arg = (i + 1 < argc);
		if (!strcmp(argv[i], "--quick"))
			g_opts.m_tier = basisu::maximum(g_opts.m_tier, tier::cQuick);
		else if (!strcmp(argv[i], "--full"))
			g_opts.m_tier = basisu::maximum(g_opts.m_tier, tier::cFull);
		else if (!strcmp(argv[i], "--extended"))
			g_opts.m_tier = tier::cExtended;
		else if (!strcmp(argv[i], "--list"))
			g_opts.m_list = true;
		else if ((!strcmp(argv[i], "-v")) || (!strcmp(argv[i], "--v")) || (!strcmp(argv[i], "--verbose")))
			g_opts.m_verbose = true;
		else if ((!strcmp(argv[i], "-q")) || (!strcmp(argv[i], "--q")) || (!strcmp(argv[i], "--quiet")))
			g_opts.m_quiet = true;
		else if ((!strcmp(argv[i], "--filter")) && (has_arg))
			g_opts.m_filter = argv[++i];
		else if ((!strcmp(argv[i], "--case")) && (has_arg))
			g_opts.m_case = argv[++i];
		else if ((!strcmp(argv[i], "--seed")) && (has_arg))
		{
			// Strictly decimal (no sign, hex, octal-looking leading 0 or junk), at most 32 bits.
			const std::string s = argv[++i];
			if ((!s.size()) || (s.size() > 10) || (s.find_first_not_of("0123456789") != std::string::npos) || ((s.size() > 1) && (s[0] == '0')) ||
				(strtoull(s.c_str(), nullptr, 10) > 0xFFFFFFFFull))
				return usage();
			g_opts.m_seed = (uint32_t)strtoull(s.c_str(), nullptr, 10);
		}
		else if ((!strcmp(argv[i], "--golden")) && (has_arg))
			g_opts.m_golden = argv[++i];
		else if ((!strcmp(argv[i], "--golden-write")) && (has_arg))
		{
			g_opts.m_golden = argv[++i];
			g_opts.m_golden_write = true;
			g_opts.m_tier = basisu::maximum(g_opts.m_tier, tier::cFull);
		}
		else if ((!strcmp(argv[i], "--golden-dump")) && (has_arg))
		{
			g_opts.m_golden_dump = argv[++i];
			g_opts.m_tier = basisu::maximum(g_opts.m_tier, tier::cFull); // the goldens only run with --full
		}
		else if ((!strcmp(argv[i], "--golden-ref")) && (has_arg))
			g_opts.m_golden_ref = argv[++i];
		else if ((!strcmp(argv[i], "--ktx2-files")) && (has_arg))
			g_opts.m_ktx2_files = argv[++i];
		else if ((!strcmp(argv[i], "--group")) && (has_arg))
		{
			g_opts.m_groups = std::string(",") + argv[++i] + ",";
			// Every name must be a group.
			std::string rest = g_opts.m_groups;
			for (const char* pName : s_groups)
				for (size_t p; (p = rest.find(std::string(",") + pName + ",")) != std::string::npos; )
					rest.erase(p, strlen(pName) + 1);
			if (rest != ",")
				return usage();
		}
		else
			return usage();
	}
	if ((g_opts.m_golden_write) && ((g_opts.m_list) || (g_opts.m_filter.size()) || (g_opts.m_groups.size()) || (g_opts.m_case.size())))
		return usage();
	if ((g_opts.m_golden_ref.size()) && (!g_opts.m_golden_dump.size()))
		return usage();
	// The goldens come from the reference float math: an x87/FMA build's outputs (expected differences) must never be written as goldens.
	if ((g_opts.m_golden_write) && (fp_variant()))
	{
		printf("--golden-write: this is an %s build; write the goldens with a reference build (SSE/x64 without FMA contraction)\nFAILURE\n", fp_variant());
		return 2;
	}

	basisu::interval_timer tm;
	tm.start();

	basisu::basisu_encoder_init();

	// The test's own transcoder build (at_transcoder.cpp) must be configured like the library's, or it tests something else.
	if (own_transcoder_config_fingerprint() != basisu::get_lib_transcoder_config_fingerprint())
		setup_fail("the test's transcoder build (config fingerprint %016llx) doesn't match the library's (%016llx): compile both with the same definitions",
			(unsigned long long)own_transcoder_config_fingerprint(), (unsigned long long)basisu::get_lib_transcoder_config_fingerprint());

	if (!g_opts.m_list)
	{
		printf("basisu_api_test: mode %s, %s build, %u-bit, transcoder SIMD %s, fp_variant %s, filter \"%s\"\n", g_opts.extended() ? "extended" : (g_opts.full() ? "full" : "quick"),
			g_release ? "Release" : "Debug", (uint32_t)(sizeof(void*) * 8), basist::basisu_transcoder_is_simd_available() ? "available" : "off",
			fp_variant() ? fp_variant() : "reference", g_opts.m_filter.c_str());
		printf("basisu_api_test: transcoder SIMD in use: %s\n", basist::basisu_transcoder_get_simd_kind());
		if (!g_release)
			printf("Debug build: caller-error asserts are recorded by the assert hook (at_assert_hook.h), each misuse case expects its own\n");
		if (!g_opts.m_quiet)
		{
			printf("\n");
			printf("================================================================================\n");
			printf("NOTICE: Intentional negative, misuse, and corrupt-input tests ahead!\n");
			printf("You WILL see ERROR and warning messages that look like failures while this\n");
			printf("suite runs -- that is expected and part of the tests. Do not panic; wait for\n");
			printf("the final SUMMARY and SUCCESS / FAILURE verdict at the end.\n");
			printf("(Pass -q / --quiet to suppress this notice.)\n");
			printf("================================================================================\n");
			printf("\n");
			fflush(stdout);
		}
	}

	build_inputs();

	check_supported();
	check_quality();
	check_threading();
	check_layout();
	check_quiet_queries();
	check_misuse();
	check_stale_state();
	check_corrupt();
	check_lowlevel();
	check_etc1_valid();
	check_rt_encode();
	check_bc7_opaque();
	check_mips();
	check_resample();
	check_level_count();
	check_kvd_strict();
	check_ktx2_strict();
	check_kvd_write();
	check_locale();
	check_simd();
	check_div4();
	check_div4resize();
	check_orient();
	check_astc4x4();
	check_astc_lrdo();
	check_ktx2_bc();
	check_ktx2_astc_hdr();
	check_ktx2_astc_hdr_wxh();
	check_channels();
	check_etc1s_defaults();
	check_image();
	check_hdr_image();
	check_util();
	check_metrics();
	check_golden();	// last: --golden-write needs every other check to have passed
	golden_dump_write();

	// Fail closed: a caller-error record after the last case (from setup code) is a setup error too.
	for (const caller_error_record& r : take_caller_errors())
		setup_fail("caller-error assert at %s:%d in %s() outside a case (after the last case)", r.m_file.c_str(), r.m_line, r.m_func.c_str());

	if (g_opts.m_list)
		return 0;

	// Fail closed per group: every group the run selects (--group, or all of them without --group/--filter/--case; golden: --full only) must
	// have made some case, else the run is a setup error (exit code 2).
	for (const char* pName : s_groups)
	{
		const bool selected = g_opts.m_groups.size() ? (g_opts.m_groups.find(std::string(",") + pName + ",") != std::string::npos) :
			((!g_opts.m_filter.size()) && (!g_opts.m_case.size()) && ((g_opts.full()) || (strcmp(pName, "golden"))));
		if ((selected) && (!g_groups.count(pName)))
			setup_fail("group %s made no case", pName);
	}

	report_etc1_valid();
	for (const std::string& name : g_group_order)
	{
		const group_stats& gs = g_groups[name];
		printf("GROUP %s cases=%u failed=%u skipped=%u expected_diffs=%u ms=%u\n", name.c_str(), gs.m_cases, gs.m_failed, gs.m_skipped, gs.m_diffs, (uint32_t)(gs.m_secs * 1000.0 + .5));
	}

	const uint32_t cases = g_passed + g_failed + g_skipped;
	printf("SUMMARY cases=%u passed=%u failed=%u skipped=%u expected_diffs=%u time=%.1fs\n", cases, g_passed, g_failed, g_skipped, g_expected_diffs, tm.get_elapsed_secs());
	if (g_expected_diffs)
		printf("%u case(s) passed with expected %s output differences (DIFF lines): check their quality against a reference build (--golden-dump)\n", g_expected_diffs, fp_variant());

	// Fail closed: a setup error is exit code 2; a failed check is exit code 1 (even if 0 cases passed, e.g. --case <failing_case>);
	// a run that checked nothing (e.g. a filter that matches no case) is exit code 2.
	if (g_setup_failed)
	{
		printf("Setup error\nFAILURE\n");
		return 2;
	}
	if (g_failed)
	{
		printf("FAILURE\n");
		return 1;
	}
	if (!g_passed)
	{
		printf("No case passed\nFAILURE\n");
		return 2;
	}
	// The verdict names what didn't run (the reasons are in the SKIP lines).
	std::string skips;
	for (const std::string& name : g_group_order)
		if (g_groups[name].m_skipped)
			skips += (skips.size() ? ", " : "") + name + " " + std::to_string(g_groups[name].m_skipped);
	if (g_skipped)
		printf("SUCCESS (%u skipped: %s)\n", g_skipped, skips.c_str());
	else
		printf("SUCCESS\n");
	return 0;
}

// The library's own BASIST_ASSERT_CALLER_ERROR() must stay assert(0) (transcoder/basisu.h): this file sees the default, the hook only replaces
// it in the test's own transcoder build. assert is redefined to make the expansion checkable at compile time.
#undef assert
#define assert(e) at_default_caller_error_probe_##e
static const int at_default_caller_error_probe_0 = 1;
static_assert(BASIST_ASSERT_CALLER_ERROR() == 1, "transcoder/basisu.h: the default BASIST_ASSERT_CALLER_ERROR() must be assert(0)");
