// basisu_unpack_test.cpp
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
// basisu_unpack self test (-test): the check harness, shared reference conversions and run_self_test(), which runs every group.
#include "basisu_unpack_test.h"

#include <chrono>

//-----------------------------------------------------------------------------------
// Self test (-test). Every check is counted; failures print (the first 40 per group) and make the exit code 1.

uint32_t g_test_checks, g_test_failures, g_group_checks, g_group_failures;
const char* g_pTest_group = "";
static std::string g_test_not_run;

void test_begin_group(const char* pName)
{
	g_pTest_group = pName;
	g_group_checks = 0;
	g_group_failures = 0;
}

void test_end_group(const char* pNote)
{
	printf("  %-34s %7u checks, %u failed%s%s\n", g_pTest_group, g_group_checks, g_group_failures, pNote ? "  " : "", pNote ? pNote : "");
}

void test_not_run(const char* pWhat)
{
	if (g_test_not_run.size())
		g_test_not_run += "; ";
	g_test_not_run += pWhat;
}

void check(bool cond, const char* pFmt, ...)
{
	g_test_checks++;
	g_group_checks++;
	if (cond)
		return;
	g_test_failures++;
	g_group_failures++;
	if (g_group_failures <= 40)
	{
		printf("    FAIL [%s]: ", g_pTest_group);
		va_list args;
		va_start(args, pFmt);
		vprintf(pFmt, args);
		va_end(args);
		printf("\n");
	}
}

// Decodes with default options except the ones given.
bool test_decode(unpack_format fmt, const void* pData, size_t size, uint32_t w, uint32_t h, unpacked_image& img, int astc_hdr,
	bool astc_srgb, const uncompressed_layout* pLayout, uint32_t pitch)
{
	unpack_decode_options opts;
	opts.m_astc_hdr = astc_hdr;
	opts.m_astc_srgb = astc_srgb;
	std::string err;
	const bool ok = unpack_image_data(fmt, pLayout, pData, size, w, h, pitch, opts, img, err);
	if (!ok)
		printf("    (decode of %s %ux%u failed: %s)\n", get_unpack_format_name(fmt), w, h, err.c_str());
	return ok;
}

// Reference conversions, written independently of the library's (they use ldexp, not bit tricks).
float ref_half_to_float(uint32_t hbits)
{
	const uint32_t s = (hbits >> 15) & 1, e = (hbits >> 10) & 31, m = hbits & 1023;
	double v;
	if (e == 0)
		v = ldexp((double)m, -24);
	else if (e == 31)
		v = m ? NAN : INFINITY;
	else
		v = ldexp(1.0 + m / 1024.0, (int)e - 15);
	return (float)(s ? -v : v);
}

float ref_small_float(uint32_t v, uint32_t mant_bits)
{
	const uint32_t e = v >> mant_bits, m = v & ((1u << mant_bits) - 1);
	if (e == 0)
		return (float)ldexp((double)m, -14 - (int)mant_bits);
	if (e == 31)
		return m ? NAN : INFINITY;
	return (float)ldexp(1.0 + (double)m / (double)(1u << mant_bits), (int)e - 15);
}

uint32_t ref_unorm(uint32_t v, uint32_t bits, uint32_t out_max)
{
	const double max_in = (double)((1u << bits) - 1);
	return (uint32_t)floor((double)v * out_max / max_in + 0.5);
}

// n-bit UNORM to 8 bits by bit replication (written here independently of the library's).
uint32_t ref_replicate8(uint32_t v, uint32_t n)
{
	uint32_t rep = 0, filled = 0;
	while (filled < 8)
	{
		rep = (rep << n) | v;
		filled += n;
	}
	return rep >> (filled - 8);
}

bool same_float(float a, float b)
{
	if ((a != a) && (b != b))
		return true;
	return a == b;
}

// For computed results (KTXmapRange's v * scale + offset): equal within 4 ULPs. x87 builds (-m32) keep excess precision in the library's
// multiply-add and in the expected value's, so the two can differ in the last bits (expected x87 output differences, not failures).
uint32_t g_near_float_count;

std::string get_test_unique_tag()
{
	static uint32_t s_counter;
#if defined(_WIN32)
	const unsigned long pid = (unsigned long)GetCurrentProcessId();
#elif defined(__wasi__)
	const unsigned long pid = 0;
#else
	const unsigned long pid = (unsigned long)getpid();
#endif
	const unsigned long long t = (unsigned long long)std::chrono::high_resolution_clock::now().time_since_epoch().count();
	return string_format("%lu_%llx_%u", pid, t, s_counter++);
}

bool near_float(float a, float b)
{
	if (same_float(a, b))
		return true;
	if ((a != a) || (b != b))
		return false;
	const double d = fabs((double)a - (double)b), m = maximum(fabs((double)a), fabs((double)b));
	if (d > m * (4.0 * 1.1920928955078125e-07) + 1e-37)
		return false;
	// Not equal but within 4 ULPs: an expected x87/FMA difference, counted and reported in the group's note (not a failure).
	g_near_float_count++;
	return true;
}

// ---- Uncompressed layouts ----------------------------------------------------------------------------------------------------------------------

bool run_self_test()
{
	printf("basisu_unpack self test\n");
	interval_timer tm;
	tm.start();

	g_test_checks = 0;
	g_test_failures = 0;
	g_test_not_run.clear();

	// One generator, a fixed seed: every run checks the same blocks.
	basisu::rand rng(0x5EED1234);

	test_uncompressed(rng);
	test_bc4_bc5_snorm();
	test_eac(rng);
	test_etc2_a1(rng);
	test_atc_and_bc1(rng);
	test_dispatch_vs_gpu_image(rng);
	test_invalid_blocks(rng);
	test_astc_agreement(rng);
	test_png_writer(rng);
#if BASISU_SUPPORT_FPNG
	test_save_policy(rng);
#else
	test_not_run("output policy PNG tests (BASISU_SUPPORT_FPNG=0)");
#endif
	test_bc6h_mode11(rng);
	test_small_and_validation(rng);
	test_pvrtc1_2bpp();
	test_golden_hashes();
	test_readers(rng);
	test_reader_hardening();
	test_unpacker_routing(rng);
	test_unpacker_rewrap(rng);
	test_unpacker_basis(rng);
	test_unpacker_map_range(rng);
	test_unpacker_hardening(rng);
	test_nonstandard_dds(rng);
#if BASISU_SUPPORT_FPNG
	test_cli(rng);
#else
	test_not_run("command line PNG tests (BASISU_SUPPORT_FPNG=0)");
#endif
	test_unpacker_astc_hdr_4x4();
	test_unpacker_astc_hdr_wxh();
	test_unpacker_astc_hdr_alpha();

	printf("Self test %s: %u checks, %u failed%s%s (%3.3f secs)\n", g_test_failures ? "FAILED" : "passed", g_test_checks, g_test_failures,
		g_test_not_run.size() ? "; NOT RUN: " : "", g_test_not_run.c_str(), tm.get_elapsed_secs());
	return g_test_failures == 0;
}
