// File: at_util.cpp - basisu_api_test: group util, small encoder library helpers (basisu_enc.h).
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

//
// basisu::is_valid_utf8(): strict RFC 3629 / Unicode well-formed UTF-8. Hand-picked valid and invalid strings, truncation at every position,
// a prefix check (the bytes after len would complete the sequence: it must not look at them), and a cross-check against a simple
// reference decoder (decode, then reject non-shortest forms, surrogates and > U+10FFFF) over every 1 and 2 byte string, the 3 and 4 byte
// strings over a set of interesting bytes, every code point's encoding, and seeded random strings. --full: every 3 byte string too.
// basisu::listing_file_text_to_utf8() (@list files): listing_text: UTF-8 BOM handling (one leading BOM absorbed, any other U+FEFF an error)
// and the error per encoding problem; listing_utf16: UTF-16 listing files (and utf16_to_utf8()). Case ids: util/utf8/<name>.
//
// basisu::get_file_id() / get_path_key() / is_same_file() / file_registry / get_path_status() (fail open: no ID / an empty key on any failure,
// never "same" unless sure), on the tracked test_files: other spellings of one file ("./", "sub/../", a case alias on Windows) are the same file
// with the same path key, another file isn't, a missing file has no ID but a key (two spellings of it match), invalid UTF-8 and an embedded NUL
// give neither; a directory has an ID; the registry finds owners by ID, or by key for entries without an ID, and keeps the first.
// registry_entries: an entry with an ID matches by ID only (equal keys with different IDs are different files), one without by key; switching
// a key entry to its ID keeps its owner. zero_id: get_file_id() never returns an all-zero ID and the registry treats one as no ID.
// path_status_unknown: cUnknown, never cMissing, when it can't be told (Windows: invalid UTF-8; POSIX: an unsearchable parent). A hard link (made
// in the temp directory, fixed names, reused across runs) is the same file and found by ID. Cases needing test_files skip without them.
// Case ids: util/file_id/<name>.
//
// basisu::parse_int_strict() / parse_uint_strict() / parse_float_strict() / parse_opt_*() (the tools' strict number parsing): the grammar
// (whitespace, signs, leading zeros, hex for base 16, no hex floats/inf/nan), every boundary (INT64, UINT64, INT32/UINT32 via the wrappers,
// FLT_MAX, denormals and underflow), the messages, val untouched on failure; differential: on every accepted string of a seeded random corpus
// the value is atoi()'s / bit-identical to (float)atof() and atof() (the tools' old parsers). Case ids: util/numparse/<name>.
//
// basisu::rand (cross-STL deterministic PRNG): bounds and edge cases (irand INT_MIN..INT_MAX, l==h, frand (-FLT_MAX, FLT_MAX), 1-ULP and
// subnormal intervals, iprob(0/100), gaussian(mean, 0)), seed() resetting cached gaussian spare, mean/variance sanity, and deterministic
// 10k-draw golden checksums across urand32/irand/frand/gaussian. Case ids: util/rand/<name>.
//
// basisu::sort / basisu::partial_sort: edge sizes, sequential 0..65 + large sizes, randomized sizes/distributions via basisu::rand,
// adversarial patterns (sorted, reverse, all-equal, binary, few-unique, pipe-organ, sawtooth, Musser median-of-3 killer checking O(N log N)
// heapsort fallback), move-only std::unique_ptr<int>, std::string, vector::sort()/vector_sort(), partial_sort k-matrix, and cross-OS
// tied-key deterministic permutation golden digest. Case id: util/basisu_sort.
//
// basisu::det_*f / det_narrow_f32 (cross-libm deterministic binary32 transcendentals): exact bit-pattern values (including N=12 cos
// 0x3EC3EEFB and 1888-nit forwardPQ 0x3F444B20 -> 0x3F5236DF, det_exp2f vs det_powf(2, x), typed_sqrt), special-value edges,
// 10k-input FNV-1a golden checksums across all 10 helpers, and out-of-line Win32 x86 ST(0) precision-seal checks. Case ids: util/det_math/<name>.
//
// UASTC pack flag clamping & mask invariants (encode_uastc, uastc_rdo / uastc_recompute_hints, ASTC HDR 6x6 4-bit user effort levels).
// Case id: util/uastc_pack_flags_clamping.
//
// UASTC RDO m_max_allowed_rms_increase_ratio clamping ([1.0, 100.0]), Debug assert boundary at 1.0f, and no-RMS-increase invariant (Issue #213).
// Case id: util/uastc_rdo_rms_increase_ratio.
//
// etc1_optimizer::init() 64-bit integer pixel color summation (avoids float32 running-sum drift past 2^24 / stall past 2^32, Issue #476).
// Case id: util/etc1_optimizer_large_cluster_avg.
#include "api_test.h"
#include "../encoder/basisu_astc_ldr_common.h"
#include "../encoder/basisu_astc_ldr_gencode.h"
#include "../encoder/basisu_etc.h"
#include "../transcoder/basisu_astc_helpers.h"
#if BASISD_SUPPORT_KTX2_ZSTD
	#if defined(BASISU_ZSTD_HEADER)
		#include BASISU_ZSTD_HEADER
	#elif BASISD_USE_EXTERNAL_ZSTD
		#include <zstd.h>
	#else
		#include "../zstd/zstd.h"
	#endif
	#if !defined(ZSTD_VERSION_NUMBER) || (ZSTD_VERSION_NUMBER < 10400)
		#error "Basis Universal requires Zstd 1.4.0 or later (ZSTD_VERSION_NUMBER >= 10400)"
	#endif
#endif
#include <memory>
#include <random>
#include <cfloat>
#include <climits>
#include <cmath>
#include <ctime>
#include <string.h>
#include <stdlib.h>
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
#include <sys/stat.h>
#endif

namespace at
{
	// Reference: decodes by the lead byte's bit pattern, then checks the code point (shortest form, not a surrogate, <= U+10FFFF).
	static bool ref_utf8(const uint8_t* p, size_t len)
	{
		static const uint32_t s_min_cp[4] = { 0, 0x80, 0x800, 0x10000 };
		size_t i = 0;
		while (i < len)
		{
			const uint8_t b = p[i];
			uint32_t n, cp;
			if (b < 0x80) { n = 0; cp = b; }
			else if ((b & 0xE0) == 0xC0) { n = 1; cp = b & 0x1F; }
			else if ((b & 0xF0) == 0xE0) { n = 2; cp = b & 0x0F; }
			else if ((b & 0xF8) == 0xF0) { n = 3; cp = b & 0x07; }
			else
				return false;
			if (n > len - i - 1)
				return false;
			for (uint32_t k = 1; k <= n; k++)
			{
				if ((p[i + k] & 0xC0) != 0x80)
					return false;
				cp = (cp << 6) | (p[i + k] & 0x3F);
			}
			if ((cp < s_min_cp[n]) || (cp > 0x10FFFF) || ((cp >= 0xD800) && (cp <= 0xDFFF)))
				return false;
			i += n + 1;
		}
		return true;
	}

	static std::string encode_cp(uint32_t cp)
	{
		std::string s;
		if (cp < 0x80)
			s += (char)cp;
		else if (cp < 0x800)
		{
			s += (char)(0xC0 | (cp >> 6));
			s += (char)(0x80 | (cp & 0x3F));
		}
		else if (cp < 0x10000)
		{
			s += (char)(0xE0 | (cp >> 12));
			s += (char)(0x80 | ((cp >> 6) & 0x3F));
			s += (char)(0x80 | (cp & 0x3F));
		}
		else
		{
			s += (char)(0xF0 | (cp >> 18));
			s += (char)(0x80 | ((cp >> 12) & 0x3F));
			s += (char)(0x80 | ((cp >> 6) & 0x3F));
			s += (char)(0x80 | (cp & 0x3F));
		}
		return s;
	}

	// The bytes are copied into an exactly sized heap block, so a read past len is a heap overflow (visible to ASan/the Debug heap).
	static bool utf8_exact(const uint8_t* p, size_t len)
	{
		if (!len)
			return basisu::is_valid_utf8(nullptr, 0);
		std::unique_ptr<char[]> buf(new char[len]);
		memcpy(buf.get(), p, len);
		return basisu::is_valid_utf8(buf.get(), len);
	}

	static void utf8_expect(const std::string& s, bool expected, const char* pWhat)
	{
		const bool got = utf8_exact(reinterpret_cast<const uint8_t*>(s.data()), s.size());
		if ((got != expected) || (basisu::is_valid_utf8(s) != expected))
		{
			std::string hex;
			for (char c : s)
				hex += basisu::string_format("%02X ", (uint8_t)c);
			case_fail("%s: is_valid_utf8(%s) = %d, expected %d", pWhat, hex.c_str(), (int)got, (int)expected);
		}
	}

	// UTF-16 code units -> bytes, with a BOM first (unless no_bom).
	static std::string utf16_bytes(std::initializer_list<uint32_t> units, bool big_endian, bool no_bom = false)
	{
		std::string b;
		if (!no_bom)
			b = big_endian ? std::string("\xFE\xFF", 2) : std::string("\xFF\xFE", 2);
		for (uint32_t u : units)
		{
			const char hi = (char)(u >> 8), lo = (char)(u & 0xFF);
			b += big_endian ? hi : lo;
			b += big_endian ? lo : hi;
		}
		return b;
	}

	static const uint8_t s_interesting[] = { 0x00, 0x01, 0x41, 0x7F, 0x80, 0x81, 0x8F, 0x90, 0x9F, 0xA0, 0xBF, 0xC0, 0xC1, 0xC2, 0xDF, 0xE0,
		0xE1, 0xEC, 0xED, 0xEE, 0xEF, 0xF0, 0xF1, 0xF3, 0xF4, 0xF5, 0xF7, 0xF8, 0xFB, 0xFC, 0xFE, 0xFF };
	static const uint32_t NUM_INTERESTING = (uint32_t)(sizeof(s_interesting) / sizeof(s_interesting[0]));

	// Cross-checks one buffer against the reference; returns false (and fails the case, up to 10 lines) on a mismatch.
	static bool utf8_cross(const uint8_t* p, size_t len, uint32_t& mismatches)
	{
		const bool got = basisu::is_valid_utf8(reinterpret_cast<const char*>(p), len);
		if (got == ref_utf8(p, len))
			return true;
		if (++mismatches <= 10)
		{
			std::string hex;
			for (size_t i = 0; i < len; i++)
				hex += basisu::string_format("%02X ", p[i]);
			case_fail("is_valid_utf8(%s) = %d, the reference decoder says %d", hex.c_str(), (int)got, (int)!got);
		}
		return false;
	}

	static void expect_same(const std::string& a, const std::string& b, bool expected)
	{
		if (basisu::is_same_file(a, b) != expected)
			case_fail("is_same_file(\"%s\", \"%s\") != %d", a.c_str(), b.c_str(), (int)expected);
	}

	static void expect_no_id(const std::string& name, const char* pWhat)
	{
		basisu::file_id id;
		if (basisu::get_file_id(name, id))
			case_fail("%s: get_file_id() succeeded", pWhat);
	}

	// The temp directory, '/' terminated ("" = the current directory).
	static std::string temp_dir()
	{
#ifdef _WIN32
		char buf[MAX_PATH + 1] = {};
		const DWORD n = GetTempPathA(MAX_PATH, buf);
		return ((n) && (n <= MAX_PATH)) ? std::string(buf, n) : std::string();
#else
		const char* pDir = getenv("TMPDIR");
		if ((!pDir) || (!pDir[0]))
			pDir = "/tmp";
		return std::string(pDir) + "/";
#endif
	}

	static bool make_hard_link(const std::string& existing, const std::string& link)
	{
#ifdef _WIN32
		return CreateHardLinkA(link.c_str(), existing.c_str(), nullptr) != 0;
#else
		return ::link(existing.c_str(), link.c_str()) == 0;
#endif
	}

	// case_begin() for a case that needs the tracked test_files: without them the case is skipped (and ended) and this returns false.
	static bool case_begin_with_files(const char* pId, const std::string& dir)
	{
		if (!case_begin("%s", pId))
			return false;
		if (dir.size())
			return true;
		case_skip("test_files not found");
		case_end();
		return false;
	}

	static void check_file_id()
	{
		const std::string dir = test_files_dir();
		const std::string a = dir + "/kodim01.png", b = dir + "/kodim02.png";

		if (case_begin("util/file_id/spellings"))
		{
			basisu::file_id id;
			if (!dir.size())
				case_skip("test_files not found");
			else if (!basisu::get_file_id(a, id))
				case_fail("get_file_id(\"%s\") failed", a.c_str());
			else
			{
				expect_same(a, a, true);
				expect_same(a, dir + "/./kodim01.png", true);
				expect_same(a, dir + "/../test_files/kodim01.png", true);
				expect_same(a, dir + "//kodim01.png", true);
				expect_same(a, b, false);
#ifdef _WIN32
				expect_same(a, dir + "/KODIM01.PNG", true);
				expect_same(a, dir + "\\kodim01.png", true);
#endif
				basisu::file_id id2;
				if ((!basisu::get_file_id(dir + "/./kodim01.png", id2)) || (id2 != id) || (id2 < id) || (id < id2) ||
					(basisu::file_id_hasher()(id) != basisu::file_id_hasher()(id2)))
					case_fail("file_id ==, <, hash disagree for one file");
			}
			case_end();
		}

		if (case_begin_with_files("util/file_id/fail_open", dir))
		{
			expect_no_id("", "empty name");
			expect_no_id(dir + "/no_such_file_xyz.png", "missing file");
			expect_no_id(dir + "/no_such_dir_xyz/kodim01.png", "missing directory");
			expect_no_id(dir + "/kodim01.png/x", "a file used as a directory");
			expect_no_id(dir + "/caf\xE9.png", "invalid UTF-8");
			expect_no_id(dir + "/\xED\xA0\x80.png", "UTF-8 surrogate");
			expect_no_id(a + std::string(1, '\0') + "x", "embedded NUL");
			expect_same(a, dir + "/no_such_file_xyz.png", false);
			expect_same(dir + "/no_such_file_xyz.png", a, false);
			// No IDs and no keys: never the same.
			expect_same("", "", false);
			expect_same(a + std::string(1, '\0'), a + std::string(1, '\0'), false);
#ifdef _WIN32
			expect_same(dir + "/caf\xE9.png", dir + "/caf\xE9.png", false);
#endif
			// Neither exists: the path keys decide.
			expect_same(dir + "/no_such_file_xyz.png", dir + "/./no_such_file_xyz.png", true);
			expect_same(dir + "/no_such_file_xyz.png", dir + "/no_such_file_xyz2.png", false);
			case_end();
		}

		// get_path_key(): absolute, normalized, the same for every spelling of a file, existing or not; empty on failure.
		if (case_begin_with_files("util/file_id/path_key", dir))
		{
			const std::string ka = basisu::get_path_key(a), km = basisu::get_path_key(dir + "/no_such_file_xyz.png");
			if ((!ka.size()) || (!km.size()))
				case_fail("get_path_key() of an existing / missing file is empty");
			const std::string same_a[] = { dir + "/./kodim01.png", dir + "/../test_files/kodim01.png", dir + "//kodim01.png",
#ifdef _WIN32
				dir + "/KODIM01.PNG", dir + "\\kodim01.png",
#endif
			};
			for (const std::string& n : same_a)
				if (basisu::get_path_key(n) != ka)
					case_fail("get_path_key(\"%s\") = \"%s\" != \"%s\"", n.c_str(), basisu::get_path_key(n).c_str(), ka.c_str());
			if (basisu::get_path_key(dir + "/x/../no_such_file_xyz.png") != km)
				case_fail("get_path_key() of a missing file differs by spelling");
			if (basisu::get_path_key(b) == ka)
				case_fail("two files have the same path key");
#ifdef _WIN32
			const bool abs = (ka.size() > 2) && (ka[1] == ':');
#else
			const bool abs = (ka.size()) && (ka[0] == '/');
#endif
			if (!abs)
				case_fail("get_path_key(\"%s\") = \"%s\" isn't absolute", a.c_str(), ka.c_str());
			if ((basisu::get_path_key("").size()) || (basisu::get_path_key(a + std::string(1, '\0') + "x").size()))
				case_fail("get_path_key() of an empty name / a name with a NUL isn't empty");
#ifdef _WIN32
			if (basisu::get_path_key(dir + "/caf\xE9.png").size())
				case_fail("get_path_key() of invalid UTF-8 isn't empty (Windows)");
#endif
			case_end();
		}

		// file_registry: owners found by path key (any spelling, existing or not) or file ID; the first owner of a key/ID is kept; -1 otherwise.
		if (case_begin_with_files("util/file_id/registry", dir))
		{
			basisu::vector<std::string> names;
			names.push_back(a);
			names.push_back(b);
			names.push_back(dir + "/no_such_file_xyz.png");
			names.push_back(a);		// a duplicate: owner 0 is kept
			basisu::file_registry reg(names);
			struct { std::string m_name; int m_owner; } tests[] =
			{
				{ a, 0 }, { dir + "/./kodim01.png", 0 }, { b, 1 }, { dir + "/../test_files/kodim02.png", 1 },
				{ dir + "/no_such_file_xyz.png", 2 }, { dir + "/x/../no_such_file_xyz.png", 2 }, { dir + "/no_such_file_xyz2.png", -1 },
				{ dir + "/kodim03.png", -1 }, { "", -1 },
#ifdef _WIN32
				{ dir + "/KODIM02.PNG", 1 },
#endif
			};
			for (const auto& t : tests)
				if (reg.find(t.m_name) != t.m_owner)
					case_fail("file_registry::find(\"%s\") = %d, expected %d", t.m_name.c_str(), reg.find(t.m_name), t.m_owner);
			reg.add(b, 7);
			if (reg.find(b) != 1)
				case_fail("file_registry: a second add() replaced the first owner");
			basisu::file_registry empty_reg;
			if (empty_reg.find(a) != -1)
				case_fail("an empty file_registry found a file");
			case_end();
		}

		if (case_begin("util/file_id/path_status"))
		{
			if (!dir.size())
				case_skip("test_files not found");
			else
			{
				struct { std::string m_path; basisu::path_status m_expected; } tests[] =
				{
					{ dir, basisu::path_status::cDirectory },
					{ dir + "/", basisu::path_status::cDirectory },
					{ ".", basisu::path_status::cDirectory },
					{ a, basisu::path_status::cNotDirectory },
					{ dir + "/no_such_dir_xyz", basisu::path_status::cMissing },
					{ dir + "/no_such_dir_xyz/sub", basisu::path_status::cMissing },
					{ "", basisu::path_status::cMissing },
#ifdef _WIN32
					{ dir + "/caf\xE9", basisu::path_status::cUnknown },	// invalid UTF-8: unknown, never "missing"
#endif
				};
				for (const auto& t : tests)
					if (basisu::get_path_status(t.m_path) != t.m_expected)
						case_fail("get_path_status(\"%s\") = %d, expected %d", t.m_path.c_str(), (int)basisu::get_path_status(t.m_path), (int)t.m_expected);
				basisu::file_id id;
				if (!basisu::get_file_id(dir, id))
					case_fail("get_file_id() of a directory failed");
				if (basisu::is_same_file(dir, a))
					case_fail("a directory is the same file as a file in it");
			}
			case_end();
		}

		// file_registry entries with and without IDs (add_entry()/find_entry(), so the cases the OS rarely produces can be made): an entry with an
		// ID is matched by ID only, so a path key match can't override IDs that differ (e.g. a case-sensitive Windows folder); an entry without an
		// ID is matched by key; re-adding with an ID switches the entry to it; the first owner is kept. No test_files needed.
		if (case_begin("util/file_id/registry_entries"))
		{
			const basisu::file_id id1 = { 1, 2, 0 }, id2 = { 1, 3, 0 }, id3 = { 2, 2, 0 };
			basisu::file_registry reg;
			reg.add_entry("K", &id1, 0);
			reg.add_entry("M", nullptr, 1);
			reg.add_entry("K", &id1, 9);		// keeps owner 0
			struct { const char* m_pKey; const basisu::file_id* m_pId; int m_owner; const char* m_pWhat; } tests[] =
			{
				{ "K", &id1, 0, "same ID" },
				{ "", &id1, 0, "same ID, no key" },
				{ "K", &id2, -1, "same key, different IDs (S1)" },
				{ "K", &id3, -1, "same key and index, different device" },
				{ "K", nullptr, -1, "same key, only the entry has an ID (one exists, the other doesn't)" },
				{ "M", nullptr, 1, "same key, neither has an ID" },
				{ "M", &id2, 1, "same key, the entry had no ID (registered before it existed)" },
				{ "X", nullptr, -1, "another key" },
				{ "", nullptr, -1, "nothing" },
			};
			for (const auto& t : tests)
				if (reg.find_entry(t.m_pKey, t.m_pId) != t.m_owner)
					case_fail("file_registry::find_entry(): %s: %d, expected %d", t.m_pWhat, reg.find_entry(t.m_pKey, t.m_pId), t.m_owner);
			// Written now: re-adding M with its ID matches it by ID only.
			reg.add_entry("M", &id2, 1);
			if ((reg.find_entry("", &id2) != 1) || (reg.find_entry("M", nullptr) != -1) || (reg.find_entry("M", &id3) != -1))
				case_fail("file_registry: re-adding an entry with its ID didn't switch it to the ID");
			// A key entry switched to its ID by another owner keeps the first owner.
			const basisu::file_id id4 = { 3, 4, 5 };
			reg.add_entry("N", nullptr, 2);
			reg.add_entry("N", &id4, 8);
			if ((reg.find_entry("", &id4) != 2) || (reg.find_entry("N", nullptr) != -1))
				case_fail("file_registry: switching a key entry to its ID by another owner: owner %d, expected 2", reg.find_entry("", &id4));
			case_end();
		}

		// S2: get_file_id() never returns an all-zero ID (it's "no ID": some file systems report 0 for every file), and the registry never
		// matches files through one: entries added with one are key entries, and finding with one only matches keys.
		if (case_begin_with_files("util/file_id/zero_id", dir))
		{
			basisu::file_id id;
			if ((!basisu::get_file_id(a, id)) || (id.is_zero()) || ((!id.m_index) && (!id.m_index_hi)))
				case_fail("get_file_id(\"%s\") failed or returned an all-zero ID", a.c_str());
			const basisu::file_id zero = { 7, 0, 0 }, zero2 = { 8, 0, 0 };
			if (!zero.is_zero())
				case_fail("file_id::is_zero() is wrong");
			basisu::file_registry reg;
			reg.add_entry("K", &zero, 0);
			reg.add_entry("L", &zero, 1);
			if ((reg.find_entry("", &zero) != -1) || (reg.find_entry("", &zero2) != -1) || (reg.find_entry("X", &zero) != -1))
				case_fail("file_registry matched files through an all-zero ID");
			if ((reg.find_entry("K", nullptr) != 0) || (reg.find_entry("L", &zero) != 1))
				case_fail("file_registry: an entry with an all-zero ID isn't a key entry");
			case_end();
		}

		// cUnknown: get_path_status() can't tell (Windows: invalid UTF-8; POSIX: a parent without search permission), so it never says "missing".
		if (case_begin("util/file_id/path_status_unknown"))
		{
#ifdef _WIN32
			if (basisu::get_path_status(temp_dir() + "caf\xE9") != basisu::path_status::cUnknown)
				case_fail("get_path_status() of invalid UTF-8 isn't cUnknown");
#else
			const std::string np = temp_dir() + "basisu_api_test_noperm";
			mkdir(np.c_str(), 0700);	// reused across runs (nothing is deleted)
			if ((geteuid() == 0) || (chmod(np.c_str(), 0) != 0))
				case_skip("can't make an unsearchable directory (root, or chmod failed)");
			else
			{
				const basisu::path_status st = basisu::get_path_status(np + "/sub");
				chmod(np.c_str(), 0700);
				if (st != basisu::path_status::cUnknown)
					case_fail("get_path_status() under an unsearchable directory = %d, expected cUnknown", (int)st);
			}
#endif
			case_end();
		}

		// A hard link (fixed names in the temp directory, created once and reused: nothing is deleted).
		if (case_begin("util/file_id/hard_link"))
		{
			const std::string t = temp_dir() + "basisu_api_test_file_id.bin", l = temp_dir() + "basisu_api_test_file_id_link.bin";
			// Run-unique content: reading it back through the link proves the link is real, independently of the code under test.
			std::random_device rd;
			const uint32_t r = rd() ^ (uint32_t)time(nullptr) ^ ((uint32_t)clock() * 2654435761u);
			const uint8_t data[8] = { 'b', 'u', 'h', 'l', (uint8_t)r, (uint8_t)(r >> 8), (uint8_t)(r >> 16), (uint8_t)(r >> 24) };
			if (!basisu::write_data_to_file(t.c_str(), data, sizeof(data)))
				case_skip("can't write the temp file");
			else
			{
				// Whether the link exists is decided by reading the content back through it (not by the code under test).
				auto read_back = [&]() { basisu::uint8_vec back; return (basisu::read_file_to_vec(l.c_str(), back)) && (back.size() == sizeof(data)) && (!memcmp(back.data(), data, sizeof(data))); };
				bool linked = read_back(), made = false;
				if (!linked)
				{
					made = make_hard_link(t, l);
					linked = made && read_back();
				}
				if ((!made) && (!linked))
					case_skip("can't create a hard link in the temp directory, or the temp link exists but isn't a link to the temp file (left from something else)");
				else if (!basisu::is_same_file(t, l))
					case_fail("is_same_file() of a hard link (%s, content read back: %d) is false", made ? "just made" : "reused", (int)linked);
				else
				{
					// Rewriting the file through one name keeps the link (same inode / file ID).
					if ((!basisu::write_data_to_file(l.c_str(), data, sizeof(data))) || (!basisu::is_same_file(t, l)))
						case_fail("the hard link isn't the same file after rewriting it");
					expect_same(l, a, false);

					// The registry finds the link by file ID (its path key differs); adding a name again after writing records its ID.
					basisu::file_registry reg;
					reg.add(t, 3);
					if (reg.find(l) != 3)
						case_fail("file_registry::find() of a hard link = %d, expected 3", reg.find(l));
				}
			}
			case_end();
		}
	}

	// A random string from the number grammars' pieces (and some junk), for the differential checks.
	static std::string numparse_random_string(std::mt19937& rng)
	{
		static const char* const s_ws[] = { "", "", "", " ", "\t", " \n", "\v\f\r " };
		static const char* const s_tails[] = { "", "", "", "", "", ".", ".5", "e3", "e-3", "E+2", "x", " ", "e", "e+", "0x1p3", "abc", "%", ",5", "\xC3\xA9" };
		std::string s = s_ws[rng() % 7];
		const uint32_t sign = rng() % 5;
		if (sign == 1) s += '-';
		else if (sign == 2) s += '+';
		const uint32_t kind = rng() % 4;
		const uint32_t zeros = (rng() % 4 == 0) ? (rng() % 30) : 0;
		s.append(zeros, '0');
		const uint32_t len = (kind == 0) ? (1 + rng() % 25) : (rng() % 12);
		for (uint32_t i = 0; i < len; i++)
			s += (char)('0' + rng() % 10);
		if (kind >= 2)
		{
			s += '.';
			for (uint32_t i = rng() % 12; i; i--)
				s += (char)('0' + rng() % 10);
		}
		if ((kind >= 1) && (rng() % 3 == 0))
		{
			s += (rng() & 1) ? 'e' : 'E';
			const uint32_t es = rng() % 3;
			if (es == 1) s += '-';
			else if (es == 2) s += '+';
			for (uint32_t i = 1 + rng() % 3; i; i--)
				s += (char)('0' + rng() % 10);
		}
		if (rng() % 8 == 0)
			s += s_tails[rng() % (sizeof(s_tails) / sizeof(s_tails[0]))];
		return s;
	}

	// Strict CLI number parsing (basisu::parse_*_strict(), parse_opt_*()): the grammar, every boundary, the messages, val untouched on failure,
	// and the differential check: every string the int/float parsers accept gives exactly atoi()'s value / bit-identical (float)atof() / atof().
	static void check_numparse()
	{
		if (case_begin("util/numparse/int"))
		{
			struct { const char* m_pStr; bool m_ok; int64_t m_val; } tests[] =
			{
				{ "0", true, 0 }, { "5", true, 5 }, { "-5", true, -5 }, { "+5", true, 5 }, { "007", true, 7 }, { "-0", true, 0 }, { " 5", true, 5 },
				{ "\t\n\v\f\r 42", true, 42 }, { "9223372036854775807", true, INT64_MAX }, { "-9223372036854775808", true, INT64_MIN },
				{ "0000000000000000000000000000000000000012", true, 12 },
				{ "", false, 0 }, { " ", false, 0 }, { "-", false, 0 }, { "+", false, 0 }, { "+-5", false, 0 }, { "--5", false, 0 }, { "5 ", false, 0 },
				{ "5\n", false, 0 }, { "5abc", false, 0 }, { "abc", false, 0 }, { "5.0", false, 0 }, { "5.", false, 0 }, { "1e3", false, 0 },
				{ "0x10", false, 0 }, { "50%", false, 0 }, { "9223372036854775808", false, 0 }, { "-9223372036854775809", false, 0 },
				{ "18446744073709551616", false, 0 }, { "99999999999999999999999999999999999999999", false, 0 }, { "\xC3\xA9", false, 0 }, { " -", false, 0 },
				{ "1 2", false, 0 }, { "\x80" "5", false, 0 },
			};
			for (const auto& t : tests)
			{
				int64_t v = 12345;
				const bool ok = basisu::parse_int_strict(t.m_pStr, INT64_MIN, INT64_MAX, v);
				if ((ok != t.m_ok) || (ok && (v != t.m_val)) || (!ok && (v != 12345)))
					case_fail("parse_int_strict(\"%s\") = %d, %lld", t.m_pStr, (int)ok, (long long)v);
			}
			int64_t v = 0;
			if (basisu::parse_int_strict("5", 6, 10, v) || basisu::parse_int_strict("11", 6, 10, v) || !basisu::parse_int_strict("10", 6, 10, v) || (v != 10))
				case_fail("parse_int_strict() range check");
			case_end();
		}

		if (case_begin("util/numparse/uint"))
		{
			struct { const char* m_pStr; uint32_t m_base; bool m_ok; uint64_t m_val; } tests[] =
			{
				{ "0", 10, true, 0 }, { "+7", 10, true, 7 }, { " 007", 10, true, 7 }, { "18446744073709551615", 10, true, UINT64_MAX },
				{ "18446744073709551616", 10, false, 0 }, { "-0", 10, false, 0 }, { "-1", 10, false, 0 }, { " -1", 10, false, 0 }, { "+-1", 10, false, 0 },
				{ "0x10", 10, false, 0 }, { "ff", 10, false, 0 }, { "1 ", 10, false, 0 },
				{ "ff", 16, true, 255 }, { "FF", 16, true, 255 }, { "0xFF", 16, true, 255 }, { "0Xff", 16, true, 255 }, { "+0x1", 16, true, 1 }, { " 10", 16, true, 16 },
				{ "FFFFFFFFFFFFFFFF", 16, true, UINT64_MAX }, { "10000000000000000", 16, false, 0 }, { "0x", 16, false, 0 }, { "-0", 16, false, 0 },
				{ "-0x1", 16, false, 0 }, { "0xg", 16, false, 0 }, { "", 16, false, 0 }, { "0x0x1", 16, false, 0 },
			};
			for (const auto& t : tests)
			{
				uint64_t v = 12345;
				const bool ok = basisu::parse_uint_strict(t.m_pStr, 0, UINT64_MAX, v, t.m_base);
				if ((ok != t.m_ok) || (ok && (v != t.m_val)) || (!ok && (v != 12345)))
					case_fail("parse_uint_strict(\"%s\", base %u) = %d, %llu", t.m_pStr, t.m_base, (int)ok, (unsigned long long)v);
			}
			case_end();
		}

		if (case_begin("util/numparse/float"))
		{
			struct { const char* m_pStr; bool m_ok; double m_val; } tests[] =
			{
				{ "0", true, 0.0 }, { "2", true, 2.0 }, { "2.", true, 2.0 }, { ".5", true, 0.5 }, { "-.5", true, -0.5 }, { "+1E-3", true, 1e-3 },
				{ "1e3", true, 1000.0 }, { " 1.25", true, 1.25 }, { "007.5", true, 7.5 }, { "1e-310", true, 1e-310 }, { "4.9e-324", true, 4.9e-324 },
				{ "1e-400", true, 0.0 }, { "1e308", true, 1e308 }, { "1.7976931348623157e308", true, DBL_MAX },
				{ "", false, 0 }, { ".", false, 0 }, { "-", false, 0 }, { "e3", false, 0 }, { "1e", false, 0 }, { "1e+", false, 0 }, { "1.5 ", false, 0 },
				{ "1,5", false, 0 }, { "0x1p3", false, 0 }, { "0x10", false, 0 }, { "inf", false, 0 }, { "-inf", false, 0 }, { "infinity", false, 0 },
				{ "nan", false, 0 }, { "NAN", false, 0 }, { "1e400", false, 0 }, { "-1e400", false, 0 }, { "1..5", false, 0 }, { "1.5.", false, 0 },
				{ "50%", false, 0 }, { "--1", false, 0 }, { "\xC3\xA9", false, 0 },
			};
			for (const auto& t : tests)
			{
				double v = 12345.0;
				const bool ok = basisu::parse_float_strict(t.m_pStr, -DBL_MAX, DBL_MAX, v);
				if ((ok != t.m_ok) || (ok && (v != t.m_val)) || (!ok && (v != 12345.0)))
					case_fail("parse_float_strict(\"%s\") = %d, %.17g", t.m_pStr, (int)ok, v);
			}
			double v = 1.0;
			if ((!basisu::parse_float_strict("-0", -1.0, 1.0, v)) || (v != 0.0) || (!std::signbit(v)))
				case_fail("parse_float_strict(\"-0\") isn't -0.0");
			if (basisu::parse_float_strict("1.5", 2.0, 3.0, v) || basisu::parse_float_strict("3.5", 2.0, 3.0, v))
				case_fail("parse_float_strict() range check");
			case_end();
		}

		// The option wrappers: ranges, the messages (no range for the type's whole range), float range checks on the rounded float.
		if (case_begin("util/numparse/opt"))
		{
			std::string err;
			int i = 77;
			if (!basisu::parse_opt_int("-q", "2147483647", INT_MIN, INT_MAX, i, err) || (i != INT_MAX) || !basisu::parse_opt_int("-q", "-2147483648", INT_MIN, INT_MAX, i, err) || (i != INT_MIN))
				case_fail("parse_opt_int() INT_MIN/INT_MAX");
			i = 77;
			if (basisu::parse_opt_int("-q", "2147483648", INT_MIN, INT_MAX, i, err) || (i != 77) || (err != "-q: expected an integer, got \"2147483648\""))
				case_fail("parse_opt_int() overflow: \"%s\"", err.c_str());
			if (basisu::parse_opt_int("-quality", "0", 1, 100, i, err) || (i != 77) || (err != "-quality: expected an integer in [1,100], got \"0\""))
				case_fail("parse_opt_int() range message: \"%s\"", err.c_str());
			uint32_t u = 77;
			if (!basisu::parse_opt_uint32("-u", "4294967295", 0, UINT32_MAX, u, err) || (u != UINT32_MAX))
				case_fail("parse_opt_uint32() UINT32_MAX");
			u = 77;
			if (basisu::parse_opt_uint32("-u", "4294967296", 0, UINT32_MAX, u, err) || (u != 77) || (err != "-u: expected a non-negative integer, got \"4294967296\""))
				case_fail("parse_opt_uint32() overflow: \"%s\"", err.c_str());
			if (basisu::parse_opt_uint32("-u", "-1", 0, UINT32_MAX, u, err) || basisu::parse_opt_uint32("-u", "-0", 0, UINT32_MAX, u, err) || (u != 77))
				case_fail("parse_opt_uint32() accepted a '-'");
			if (basisu::parse_opt_uint32("-u", "0", 1, 9, u, err) || (err != "-u: expected an integer in [1,9], got \"0\""))
				case_fail("parse_opt_uint32() range message: \"%s\"", err.c_str());
			if (!basisu::parse_opt_uint32("-f", "0xFFFFFFFF", 0, UINT32_MAX, u, err, 16) || (u != UINT32_MAX) || !basisu::parse_opt_uint32("-f", "1F", 0, UINT32_MAX, u, err, 16) || (u != 31))
				case_fail("parse_opt_uint32() hex");
			if (basisu::parse_opt_uint32("-f", "100000000", 0, UINT32_MAX, u, err, 16) || (err != "-f: expected a hex value, got \"100000000\""))
				case_fail("parse_opt_uint32() hex overflow: \"%s\"", err.c_str());
			float f = 77.0f;
			if (!basisu::parse_opt_float("-x", "3.4028234e38", -FLT_MAX, FLT_MAX, f, err) || (f != FLT_MAX))
				case_fail("parse_opt_float() FLT_MAX");
			// Values that round to +/-FLT_MAX are accepted: FLT_MAX as printed by %.9g, and just under FLT_MAX + half an ulp (2^103).
			// FLT_MAX + 2^103 itself is a tie that rounds to infinity: rejected.
			if (!basisu::parse_opt_float("-x", "3.40282347e+38", -FLT_MAX, FLT_MAX, f, err) || (f != FLT_MAX) ||
				!basisu::parse_opt_float("-x", "-3.40282347e+38", -FLT_MAX, FLT_MAX, f, err) || (f != -FLT_MAX) ||
				!basisu::parse_opt_float("-x", "3.4028235677973362e+38", -FLT_MAX, FLT_MAX, f, err) || (f != FLT_MAX))
				case_fail("parse_opt_float() values that round to FLT_MAX: \"%s\"", err.c_str());
			if (basisu::parse_opt_float("-x", "3.4028235677973366e+38", -FLT_MAX, FLT_MAX, f, err))
				case_fail("parse_opt_float() FLT_MAX + half an ulp must be rejected");
			f = 77.0f;
			if (basisu::parse_opt_float("-x", "3.4e39", -FLT_MAX, FLT_MAX, f, err) || basisu::parse_opt_float("-x", "-3.4e39", -FLT_MAX, FLT_MAX, f, err) || (f != 77.0f) ||
				(err != "-x: expected a number, got \"-3.4e39\""))
				case_fail("parse_opt_float() |v| > FLT_MAX: \"%s\"", err.c_str());
			// basisu checks the stored (float) value: 100.000001 rounds to 100.0f, inside [0.01,100].
			if (!basisu::parse_opt_float("-g", "100.000001", 0.01f, 100.0f, f, err) || (f != 100.0f))
				case_fail("parse_opt_float() range on the rounded float");
			if (basisu::parse_opt_float("-g", "100.01", 0.01f, 100.0f, f, err) || (err != "-g: expected a number in [0.01,100], got \"100.01\""))
				case_fail("parse_opt_float() range message: \"%s\"", err.c_str());
			if (!basisu::parse_opt_float("-x", "1e-50", -FLT_MAX, FLT_MAX, f, err) || (f != 0.0f) || !basisu::parse_opt_float("-x", "1e-40", -FLT_MAX, FLT_MAX, f, err) || (f != (float)1e-40))
				case_fail("parse_opt_float() float underflow / denormal");
#ifdef NDEBUG
			// Caller errors (Release: the debug assert is compiled out): false, val untouched.
			int64_t v64 = 5;
			uint64_t u64 = 5;
			double d = 5.0;
			if (basisu::parse_int_strict(nullptr, 0, 1, v64) || basisu::parse_int_strict("1", 2, 1, v64) || basisu::parse_uint_strict("1", 0, 1, u64, 8) ||
				basisu::parse_float_strict("1", 2.0, 1.0, d) || basisu::parse_opt_int("-q", nullptr, 0, 1, i, err) || (v64 != 5) || (u64 != 5) || (d != 5.0))
				case_fail("a caller error didn't return false");
#endif
			case_end();
		}

		// Differential: the values never change for input that's accepted (the old code used atoi()/atof()).
		if (case_begin("util/numparse/differential"))
		{
			std::mt19937 rng(7);
			const uint32_t num = g_opts.full() ? 4000000 : 400000;
			uint32_t int_ok = 0, flt_ok = 0, bad = 0;
			static const char* const s_extra[] = { "-0", "+0", "0.0", "-0.0", "3.4028234e38", "3.4028235e38", "-3.4028234e38", "1.17549435e-38", "1.4e-45",
				"7e-46", "1e-310", "2147483647", "-2147483648", "100.000001", ".1", "0.1", "16777217", "1e10", "4294967295" };
			for (uint32_t t = 0; t < num + (uint32_t)(sizeof(s_extra) / sizeof(s_extra[0])); t++)
			{
				const std::string s = (t < num) ? numparse_random_string(rng) : std::string(s_extra[t - num]);
				std::string err;
				int iv;
				if (basisu::parse_opt_int("-x", s.c_str(), INT_MIN, INT_MAX, iv, err))
				{
					int_ok++;
					if ((iv != atoi(s.c_str())) && (++bad <= 10))
						case_fail("parse_opt_int(\"%s\") = %d, atoi() = %d", s.c_str(), iv, atoi(s.c_str()));
				}
				float fv;
				if (basisu::parse_opt_float("-x", s.c_str(), -FLT_MAX, FLT_MAX, fv, err))
				{
					flt_ok++;
					const float ref = (float)atof(s.c_str());
					if ((memcmp(&fv, &ref, sizeof(float)) != 0) && (++bad <= 10))
						case_fail("parse_opt_float(\"%s\") = %.9g, (float)atof() = %.9g", s.c_str(), fv, ref);
				}
				double dv;
				if (basisu::parse_float_strict(s.c_str(), -DBL_MAX, DBL_MAX, dv))
				{
					const double ref = atof(s.c_str());
					if ((memcmp(&dv, &ref, sizeof(double)) != 0) && (++bad <= 10))
						case_fail("parse_float_strict(\"%s\") = %.17g, atof() = %.17g", s.c_str(), dv, ref);
				}
			}
			if ((int_ok < num / 20) || (flt_ok < num / 10))
				case_fail("too few accepted strings: %u ints, %u floats of %u", int_ok, flt_ok, num);
			vlog("util/numparse/differential: %u strings, %u ints and %u floats accepted, %u differences\n", num, int_ok, flt_ok, bad);
			case_end();
		}
	}

	static uint32_t float_to_u32(float f)
	{
		uint32_t u = 0;
		memcpy(&u, &f, sizeof(u));
		return u;
	}

	static uint64_t fnv1a_u32(uint64_t h, uint32_t v)
	{
		h ^= (uint64_t)(v & 0xFFu); h *= 1099511628211ULL;
		h ^= (uint64_t)((v >> 8) & 0xFFu); h *= 1099511628211ULL;
		h ^= (uint64_t)((v >> 16) & 0xFFu); h *= 1099511628211ULL;
		h ^= (uint64_t)((v >> 24) & 0xFFu); h *= 1099511628211ULL;
		return h;
	}

	static void check_rand()
	{
		if (case_begin("util/rand/bounds"))
		{
			basisu::rand r(0x13572468u);

			// irand l == h edge cases
			const int eq_vals[] = { 0, 1, -1, 42, INT_MIN, INT_MAX };
			for (int v : eq_vals)
			{
				if (r.irand(v, v) != v)
					case_fail("irand(%d, %d) != %d", v, v, v);
			}

			// irand full 32-bit range INT_MIN..INT_MAX
			int min_full = INT_MAX, max_full = INT_MIN;
			for (int i = 0; i < 4096; i++)
			{
				const int v = r.irand(INT_MIN, INT_MAX);
				if (v < min_full) min_full = v;
				if (v > max_full) max_full = v;
			}
			if ((min_full > -1000000000) || (max_full < 1000000000))
				case_fail("irand(INT_MIN, INT_MAX) range suspicious: [%d, %d]", min_full, max_full);

			// irand near-full range INT_MIN..INT_MAX-1 (range = 0xFFFFFFFF, scaling = 1)
			for (int i = 0; i < 1024; i++)
			{
				const int v = r.irand(INT_MIN, INT_MAX - 1);
				if (v == INT_MAX)
					case_fail("irand(INT_MIN, INT_MAX - 1) returned INT_MAX");
			}

			// irand small range [-7, 13]: all values in bounds and all hit
			uint32_t hit_mask = 0;
			for (int i = 0; i < 4096; i++)
			{
				const int v = r.irand(-7, 13);
				if ((v < -7) || (v > 13))
					case_fail("irand(-7, 13) out of bounds: %d", v);
				else
					hit_mask |= (1u << (uint32_t)(v + 7));
			}
			if (hit_mask != ((1u << 21) - 1u))
				case_fail("irand(-7, 13) missed values: mask=0x%X", hit_mask);

			// irand(0, 1), bit(), byte()
			uint32_t c0 = 0, c1 = 0, b_true = 0, b_false = 0;
			uint8_t min_byte = 255, max_byte = 0;
			for (int i = 0; i < 1024; i++)
			{
				const int v = r.irand(0, 1);
				if ((v != 0) && (v != 1)) case_fail("irand(0, 1) returned %d", v);
				if (v == 0) c0++; else c1++;
				if (r.bit()) b_true++; else b_false++;
				const uint8_t by = r.byte();
				if (by < min_byte) min_byte = by;
				if (by > max_byte) max_byte = by;
			}
			if (!c0 || !c1 || !b_true || !b_false || (min_byte > 10) || (max_byte < 245))
				case_fail("irand(0,1)/bit/byte distribution degenerate");

			// iprob(0), iprob(100), iprob(50)
			uint32_t p50 = 0;
			for (int i = 0; i < 1000; i++)
			{
				if (r.iprob(0))
				{
					case_fail("iprob(0) returned true");
					break;
				}
				if (!r.iprob(100))
				{
					case_fail("iprob(100) returned false");
					break;
				}
				if (r.iprob(50))
					p50++;
			}
			if ((p50 < 400) || (p50 > 600))
				case_fail("iprob(50) out of sanity range: %u/1000", p50);

			// frand l == h
			const float feq[] = { 0.0f, -0.0f, 1.0f, -1.0f, -FLT_MAX, FLT_MAX, FLT_TRUE_MIN };
			for (float v : feq)
			{
				if (r.frand(v, v) != v)
					case_fail("frand(%g, %g) != %g", (double)v, (double)v, (double)v);
			}

			// frand(-FLT_MAX, FLT_MAX) and (-2e38f, 2e38f): must not overflow to inf/NaN
			float fmin_w = FLT_MAX, fmax_w = -FLT_MAX;
			for (int i = 0; i < 4096; i++)
			{
				const float x = r.frand(-FLT_MAX, FLT_MAX);
				if (!std::isfinite(x) || (x < -FLT_MAX) || (x >= FLT_MAX))
				{
					case_fail("frand(-FLT_MAX, FLT_MAX) invalid: %g", (double)x);
					break;
				}
				if (x < fmin_w) fmin_w = x;
				if (x > fmax_w) fmax_w = x;

				const float y = r.frand(-2e38f, 2e38f);
				if (!std::isfinite(y) || (y < -2e38f) || (y >= 2e38f))
				{
					case_fail("frand(-2e38f, 2e38f) invalid: %g", (double)y);
					break;
				}
			}
			if ((fmin_w > -1e38f) || (fmax_w < 1e38f))
				case_fail("frand(-FLT_MAX, FLT_MAX) coverage suspicious: [%g, %g]", (double)fmin_w, (double)fmax_w);

			// frand 1-ULP wide intervals
			const float below_one = std::nextafterf(1.0f, 0.0f);
			const float above_neg_one = std::nextafterf(-1.0f, 0.0f);
			for (int i = 0; i < 1024; i++)
			{
				const float a = r.frand(below_one, 1.0f);
				if (a != below_one)
				{
					case_fail("frand(nextafterf(1,0), 1) returned %a (expected %a)", (double)a, (double)below_one);
					break;
				}
				const float b = r.frand(-1.0f, above_neg_one);
				if (b != -1.0f)
				{
					case_fail("frand(-1, nextafterf(-1,0)) returned %a (expected -1)", (double)b);
					break;
				}
			}

			// frand subnormal intervals
			for (int i = 0; i < 1024; i++)
			{
				const float s0 = r.frand(0.0f, FLT_TRUE_MIN);
				if (s0 != 0.0f)
				{
					case_fail("frand(0, FLT_TRUE_MIN) returned %a", (double)s0);
					break;
				}
				const float s1 = r.frand(-FLT_TRUE_MIN, FLT_TRUE_MIN);
				if (!std::isfinite(s1) || (s1 < -FLT_TRUE_MIN) || (s1 >= FLT_TRUE_MIN))
				{
					case_fail("frand(-FLT_TRUE_MIN, FLT_TRUE_MIN) out of range: %a", (double)s1);
					break;
				}
				const float s2 = r.frand(0.0f, 4.0f * FLT_TRUE_MIN);
				if (!std::isfinite(s2) || (s2 < 0.0f) || (s2 >= 4.0f * FLT_TRUE_MIN))
				{
					case_fail("frand(0, 4*FLT_TRUE_MIN) out of range: %a", (double)s2);
					break;
				}
			}

			// frand standard intervals
			for (int i = 0; i < 4096; i++)
			{
				const float u = r.frand(0.0f, 1.0f);
				if (!std::isfinite(u) || (u < 0.0f) || (u >= 1.0f))
				{
					case_fail("frand(0, 1) out of range: %g", (double)u);
					break;
				}
				const float v = r.frand(-10.0f, 25.0f);
				if (!std::isfinite(v) || (v < -10.0f) || (v >= 25.0f))
				{
					case_fail("frand(-10, 25) out of range: %g", (double)v);
					break;
				}
			}

			// gaussian(mean, 0.0f) and finiteness
			for (int i = 0; i < 128; i++)
			{
				const float g0 = r.gaussian(3.25f, 0.0f);
				if (g0 != 3.25f)
				{
					case_fail("gaussian(3.25, 0) returned %g", (double)g0);
					break;
				}
			}
			for (int i = 0; i < 4096; i++)
			{
				const float g = r.gaussian(0.0f, 1.0f);
				if (!std::isfinite(g))
				{
					case_fail("gaussian(0, 1) returned non-finite %g", (double)g);
					break;
				}
			}
			case_end();
		}

		if (case_begin("util/rand/seed_reset"))
		{
			// Explicit ctor rand(s) must match default ctor + seed(s)
			basisu::rand r_ctor(0xCAFEBABEu);
			basisu::rand r_seed;
			r_seed.seed(0xCAFEBABEu);
			for (int i = 0; i < 64; i++)
			{
				if (r_ctor.urand32() != r_seed.urand32())
				{
					case_fail("rand(s) != seed(s) on urand32[%d]", i);
					break;
				}
				if (float_to_u32(r_ctor.gaussian(0.0f, 1.0f)) != float_to_u32(r_seed.gaussian(0.0f, 1.0f)))
				{
					case_fail("rand(s) != seed(s) on gaussian[%d]", i);
					break;
				}
			}

			// seed() must discard any cached gaussian spare value (m_has_spare)
			basisu::rand r_dirty(0x11111111u);
			(void)r_dirty.gaussian(0.0f, 1.0f); // populates m_spare / sets m_has_spare = true
			r_dirty.seed(0x22222222u);

			basisu::rand r_fresh(0x22222222u);
			for (int i = 0; i < 16; i++)
			{
				const float a = r_dirty.gaussian(0.0f, 1.0f);
				const float b = r_fresh.gaussian(0.0f, 1.0f);
				if (float_to_u32(a) != float_to_u32(b))
				{
					case_fail("seed() did not reset gaussian spare at draw %d: 0x%08X != 0x%08X", i, float_to_u32(a), float_to_u32(b));
					break;
				}
			}
			case_end();
		}

		if (case_begin("util/rand/stats"))
		{
			auto chi2_zscore = [](double chi2, uint32_t df) -> double
			{
				// Wilson-Hilferty normal approximation to chi^2(df)
				const double k = (double)df;
				const double c = 2.0 / (9.0 * k);
				return (cbrt(chi2 / k) - (1.0 - c)) / sqrt(c);
			};

			basisu::rand r(0x12345678u);
			const int N = 50000;

			// 1. Uniform float [0, 1): mean = 0.5, var = 1/12, 100-bin Pearson chi-squared
			basisu::running_stat st_f;
			uint32_t f_bins[100] = { 0 };
			for (int i = 0; i < N; i++)
			{
				const float x = r.frand(0.0f, 1.0f);
				st_f.push((double)x);
				uint32_t bi = (uint32_t)(x * 100.0f);
				if (bi >= 100u) bi = 99u;
				f_bins[bi]++;
			}
			double f_chi2 = 0.0;
			const double f_exp = (double)N / 100.0;
			for (int b = 0; b < 100; b++)
			{
				const double d = (double)f_bins[b] - f_exp;
				f_chi2 += (d * d) / f_exp;
			}
			const double f_z = chi2_zscore(f_chi2, 99u);
			if ((fabs(st_f.get_mean() - 0.5) > 0.01) || (fabs(st_f.get_variance() - (1.0 / 12.0)) > 0.005) || (fabs(f_z) > 4.0))
				case_fail("frand(0,1) stats failed: mean=%.5f var=%.5f chi2=%.2f z=%.2f", st_f.get_mean(), st_f.get_variance(), f_chi2, f_z);

			// 2. Uniform int [0, k-1]: Pearson chi-squared across power-of-2, prime, and composite ranges
			const uint32_t ks[] = { 2, 3, 7, 16, 36, 97, 100, 1000 };
			for (uint32_t k : ks)
			{
				basisu::vector<uint32_t> hist(k);
				for (int i = 0; i < N; i++)
				{
					const int v = r.irand(0, (int)k - 1);
					if ((v >= 0) && (v < (int)k))
						hist[(uint32_t)v]++;
				}
				const double exp_c = (double)N / (double)k;
				double chi2 = 0.0;
				for (uint32_t b = 0; b < k; b++)
				{
					const double d = (double)hist[b] - exp_c;
					chi2 += (d * d) / exp_c;
				}
				const double z = chi2_zscore(chi2, k - 1u);
				if (fabs(z) > 4.0)
					case_fail("irand(0,%u) chi2=%.2f df=%u z=%.2f", k - 1u, chi2, k - 1u, z);
			}

			// 3. urand32() per-bit frequency across all 32 bit positions
			uint32_t bit_counts[32] = { 0 };
			for (int i = 0; i < N; i++)
			{
				const uint32_t v = r.urand32();
				for (uint32_t b = 0; b < 32; b++)
					bit_counts[b] += (v >> b) & 1u;
			}
			const double bit_sd = sqrt(0.25 * (double)N);
			for (uint32_t b = 0; b < 32; b++)
			{
				const double z = ((double)bit_counts[b] - 0.5 * (double)N) / bit_sd;
				if (fabs(z) > 4.0)
					case_fail("urand32 bit %u freq bias: count=%u z=%.2f", b, bit_counts[b], z);
			}

			// 4. bit() non-overlapping pair chi-squared + Wald-Wolfowitz runs test
			uint32_t pair_hist[4] = { 0, 0, 0, 0 };
			uint32_t runs = 1;
			bool prev = r.bit();
			for (int i = 1; i < N; i++)
			{
				const bool cur = r.bit();
				if (cur != prev) runs++;
				if ((i & 1) == 1)
					pair_hist[((uint32_t)prev << 1) | (uint32_t)cur]++;
				prev = cur;
			}
			const double pair_exp = (double)(N / 2) * 0.25;
			double pair_chi2 = 0.0;
			for (int p = 0; p < 4; p++)
			{
				const double d = (double)pair_hist[p] - pair_exp;
				pair_chi2 += (d * d) / pair_exp;
			}
			const double pair_z = chi2_zscore(pair_chi2, 3u);
			const double runs_z = ((double)runs - (0.5 * (double)N + 0.5)) / sqrt(0.25 * (double)(N - 1));
			if ((fabs(pair_z) > 4.0) || (fabs(runs_z) > 4.0))
				case_fail("bit() stats failed: pair_chi2=%.2f (z=%.2f) runs_z=%.2f", pair_chi2, pair_z, runs_z);

			// 5. byte() 256-bin Pearson chi-squared
			uint32_t byte_hist[256] = { 0 };
			for (int i = 0; i < N; i++)
				byte_hist[r.byte()]++;
			const double byte_exp = (double)N / 256.0;
			double byte_chi2 = 0.0;
			for (int b = 0; b < 256; b++)
			{
				const double d = (double)byte_hist[b] - byte_exp;
				byte_chi2 += (d * d) / byte_exp;
			}
			const double byte_z = chi2_zscore(byte_chi2, 255u);
			if (fabs(byte_z) > 4.0)
				case_fail("byte() chi2=%.2f z=%.2f", byte_chi2, byte_z);

			// 6. Gaussian N(2.5, 1.75): mean, stddev, skewness, excess kurtosis, quantiles, & 20-bin chi-squared
			double m1 = 0.0, m2 = 0.0, m3 = 0.0, m4 = 0.0;
			uint32_t q1 = 0, q2 = 0, q3 = 0;
			uint32_t g_bins[20] = { 0 };
			for (int i = 0; i < N; i++)
			{
				const double v = (double)r.gaussian(2.5f, 1.75f);
				const double z = (v - 2.5) / 1.75; // standardized N(0,1)
				const double az = fabs(z);
				if (az <= 1.0) q1++;
				if (az <= 2.0) q2++;
				if (az <= 3.0) q3++;
				const double z2 = z * z;
				m1 += z;
				m2 += z2;
				m3 += z2 * z;
				m4 += z2 * z2;
				// Exact CDF Phi(z) = 0.5 * erfc(-z / sqrt(2)) maps N(0,1) uniformly onto [0,1)
				const double cdf = 0.5 * std::erfc(-z * 0.70710678118654752440);
				int bi = (int)(cdf * 20.0);
				if (bi < 0) bi = 0;
				if (bi >= 20) bi = 19;
				g_bins[bi]++;
			}
			const double z_mean = m1 / (double)N;
			const double z_var = m2 / (double)N - z_mean * z_mean;
			const double z_sd = sqrt(z_var);
			const double skew = (m3 / (double)N - 3.0 * z_mean * z_var - z_mean * z_mean * z_mean) / (z_var * z_sd);
			const double ex_kurt = (m4 / (double)N - 4.0 * z_mean * (m3 / (double)N) + 6.0 * z_mean * z_mean * (m2 / (double)N) - 3.0 * z_mean * z_mean * z_mean * z_mean) / (z_var * z_var) - 3.0;
			const double f1 = (double)q1 / (double)N, f2 = (double)q2 / (double)N, f3 = (double)q3 / (double)N;
			const double g_exp = (double)N / 20.0;
			double g_chi2 = 0.0;
			for (int b = 0; b < 20; b++)
			{
				const double d = (double)g_bins[b] - g_exp;
				g_chi2 += (d * d) / g_exp;
			}
			const double g_z = chi2_zscore(g_chi2, 19u);
			if ((fabs(z_mean) > 0.03) || (fabs(z_sd - 1.0) > 0.03) || (fabs(skew) > 0.06) || (fabs(ex_kurt) > 0.12) ||
				(fabs(f1 - 0.682689) > 0.015) || (fabs(f2 - 0.954500) > 0.010) || (fabs(f3 - 0.997300) > 0.005) || (fabs(g_z) > 4.0))
				case_fail("gaussian(2.5,1.75) stats failed: z_mean=%.5f z_sd=%.5f skew=%.5f ex_kurt=%.5f chi2=%.2f (z=%.2f)",
					z_mean, z_sd, skew, ex_kurt, g_chi2, g_z);

			case_end();
		}

		if (case_begin("util/rand/golden"))
		{
			basisu::rand r(0x5EED1234u);

			uint64_t h_u32 = 14695981039346656037ULL;
			for (int i = 0; i < 10000; i++)
				h_u32 = fnv1a_u32(h_u32, r.urand32());

			uint64_t h_irand = 14695981039346656037ULL;
			for (int i = 0; i < 10000; i++)
				h_irand = fnv1a_u32(h_irand, (uint32_t)r.irand(-1000, 1000));
			for (int i = 0; i < 1000; i++)
				h_irand = fnv1a_u32(h_irand, (uint32_t)r.irand(INT_MIN, INT_MAX));

			uint64_t h_frand = 14695981039346656037ULL;
			for (int i = 0; i < 10000; i++)
				h_frand = fnv1a_u32(h_frand, float_to_u32(r.frand(-10.0f, 25.0f)));
			for (int i = 0; i < 1000; i++)
				h_frand = fnv1a_u32(h_frand, float_to_u32(r.frand(-FLT_MAX, FLT_MAX)));

			uint64_t h_gauss = 14695981039346656037ULL;
			for (int i = 0; i < 10000; i++)
				h_gauss = fnv1a_u32(h_gauss, float_to_u32(r.gaussian(0.0f, 1.0f)));
			for (int i = 0; i < 1000; i++)
				h_gauss = fnv1a_u32(h_gauss, float_to_u32(r.gaussian(-3.5f, 2.25f)));

			const uint64_t exp_u32 = 0x96F40C1C74FEF53AULL;
			const uint64_t exp_irand = 0xABD55BBD10A05E20ULL;
			const uint64_t exp_frand = 0x1AB9C416F19C84E4ULL;
			const uint64_t exp_gauss = 0x8EF6BF7ACF9189CBULL;

			if (h_u32 != exp_u32)
				case_fail("urand32 golden mismatch: got 0x%016llX expected 0x%016llX", (unsigned long long)h_u32, (unsigned long long)exp_u32);
			if (h_irand != exp_irand)
				case_fail("irand golden mismatch: got 0x%016llX expected 0x%016llX", (unsigned long long)h_irand, (unsigned long long)exp_irand);
			if (h_frand != exp_frand)
				case_fail("frand golden mismatch: got 0x%016llX expected 0x%016llX", (unsigned long long)h_frand, (unsigned long long)exp_frand);
			if (h_gauss != exp_gauss)
			{
				if (fp_variant())
					case_expected_diff("gaussian golden differs under %s: got 0x%016llX expected 0x%016llX", fp_variant(), (unsigned long long)h_gauss, (unsigned long long)exp_gauss);
				else
					case_fail("gaussian golden mismatch: got 0x%016llX expected 0x%016llX", (unsigned long long)h_gauss, (unsigned long long)exp_gauss);
			}

			case_end();
		}
	}

	static void ref_merge_sort_ints(std::vector<int>& v)
	{
		const size_t n = v.size();
		if (n <= 1)
			return;
		std::vector<int> tmp(n);
		for (size_t width = 1; width < n; width <<= 1)
		{
			for (size_t i = 0; i < n; i += (width << 1))
			{
				const size_t mid = (i + width < n) ? (i + width) : n;
				const size_t end = (i + (width << 1) < n) ? (i + (width << 1)) : n;
				size_t l = i, r = mid, o = i;
				while ((l < mid) && (r < end))
					tmp[o++] = (v[r] < v[l]) ? v[r++] : v[l++];
				while (l < mid) tmp[o++] = v[l++];
				while (r < end) tmp[o++] = v[r++];
			}
			v.swap(tmp);
		}
	}

#if !BASISU_USE_STD_SORT
	namespace sort_proxy_test
	{
		struct consuming_proxy
		{
			int* m_p;
			bool m_alive;
			explicit consuming_proxy(int* p) : m_p(p), m_alive(true) {}
			consuming_proxy(const consuming_proxy& o) : m_p(o.m_p), m_alive(o.m_alive) { BASIST_ASSERT(o.m_alive); }
			consuming_proxy(consuming_proxy&& o) noexcept : m_p(o.m_p), m_alive(o.m_alive) { BASIST_ASSERT(o.m_alive); o.m_alive = false; }
			consuming_proxy& operator=(int v) { BASIST_ASSERT(m_alive); *m_p = v; return *this; }
			consuming_proxy& operator=(const consuming_proxy& o) { BASIST_ASSERT(m_alive && o.m_alive); *m_p = *o.m_p; return *this; }
			operator int() const { BASIST_ASSERT(m_alive); return *m_p; }
			friend void swap(consuming_proxy a, consuming_proxy b) noexcept { int t = *a.m_p; *a.m_p = *b.m_p; *b.m_p = t; }
		};

		struct consuming_iter
		{
			using iterator_category = std::random_access_iterator_tag;
			using value_type = int;
			using difference_type = std::ptrdiff_t;
			using pointer = int*;
			using reference = consuming_proxy;
			int* m_p;
			consuming_proxy operator*() const { return consuming_proxy(m_p); }
			consuming_iter& operator++() { ++m_p; return *this; }
			consuming_iter& operator--() { --m_p; return *this; }
			consuming_iter operator+(difference_type d) const { return { m_p + d }; }
			consuming_iter operator-(difference_type d) const { return { m_p - d }; }
			difference_type operator-(consuming_iter o) const { return m_p - o.m_p; }
			bool operator==(consuming_iter o) const { return m_p == o.m_p; }
			bool operator!=(consuming_iter o) const { return m_p != o.m_p; }
			bool operator<(consuming_iter o) const { return m_p < o.m_p; }
			bool operator<=(consuming_iter o) const { return m_p <= o.m_p; }
			bool operator>=(consuming_iter o) const { return m_p >= o.m_p; }
		};

		struct by_value_comp
		{
			bool operator()(consuming_proxy a, consuming_proxy b) const { return static_cast<int>(a) < static_cast<int>(b); }
			bool operator()(int a, consuming_proxy b) const { return a < static_cast<int>(b); }
			bool operator()(consuming_proxy a, int b) const { return static_cast<int>(a) < b; }
			bool operator()(int a, int b) const { return a < b; }
		};
	} // namespace sort_proxy_test
#endif

	static void check_basisu_sort()
	{
		if (!case_begin("util/basisu_sort"))
			return;

		auto verify_full_sort = [](const std::vector<int>& orig, const char* label) -> bool
		{
			std::vector<int> got = orig;
			std::vector<int> ref = orig;
			ref_merge_sort_ints(ref);
			basisu::sort(got.begin(), got.end());
			if (got != ref)
			{
				case_fail("basisu::sort mismatch on %s (n=%zu)", label, orig.size());
				return false;
			}
			return true;
		};

		auto verify_partial = [](const std::vector<int>& orig, size_t k, const char* label) -> bool
		{
			const size_t n = orig.size();
			std::vector<int> got = orig;
			std::vector<int> ref = orig;
			ref_merge_sort_ints(ref);

			basisu::partial_sort(got.begin(), got.begin() + (ptrdiff_t)k, got.end());
			for (size_t i = 0; i < k; i++)
			{
				if (got[i] != ref[i])
				{
					case_fail("basisu::partial_sort prefix mismatch on %s (n=%zu k=%zu at i=%zu: got %d exp %d)", label, n, k, i, got[i], ref[i]);
					return false;
				}
			}
			if (k > 0)
			{
				for (size_t i = k; i < n; i++)
				{
					if (got[i] < got[k - 1])
					{
						case_fail("basisu::partial_sort tail violation on %s (n=%zu k=%zu at i=%zu: %d < %d)", label, n, k, i, got[i], got[k - 1]);
						return false;
					}
				}
			}
			std::vector<int> full_check = got;
			ref_merge_sort_ints(full_check);
			if (full_check != ref)
			{
				case_fail("basisu::partial_sort multiset corrupted on %s (n=%zu k=%zu)", label, n, k);
				return false;
			}
			return true;
		};

		auto fill_pattern = [](std::vector<int>& v, size_t n, int pat, basisu::rand& r)
		{
			v.resize(n);
			switch (pat)
			{
			case 0: // uniform random
				for (size_t i = 0; i < n; i++) v[i] = r.irand(-1000000, 1000000);
				break;
			case 1: // already sorted
				for (size_t i = 0; i < n; i++) v[i] = (int)i;
				break;
			case 2: // reverse sorted
				for (size_t i = 0; i < n; i++) v[i] = (int)(n - 1 - i);
				break;
			case 3: // all equal
				for (size_t i = 0; i < n; i++) v[i] = 42;
				break;
			case 4: // binary 0/1 (50/50)
				for (size_t i = 0; i < n; i++) v[i] = r.irand(0, 1);
				break;
			case 5: // binary 0/1 skewed (95/5)
				for (size_t i = 0; i < n; i++) v[i] = r.iprob(5) ? 1 : 0;
				break;
			case 6: // few unique (mod 5)
				for (size_t i = 0; i < n; i++) v[i] = r.irand(0, 4);
				break;
			case 7: // pipe-organ
				for (size_t i = 0; i < n; i++) v[i] = (i < (n >> 1)) ? (int)i : (int)(n - 1 - i);
				break;
			default: // sawtooth
				for (size_t i = 0; i < n; i++) v[i] = (int)(i % 17);
				break;
			}
		};

		basisu::rand rng(0x50A7BEEFu);

		// 1. Nullptr empty range safety & small exhaustive permutations (n = 0..3)
		basisu::sort((int*)nullptr, (int*)nullptr);
		basisu::partial_sort((int*)nullptr, (int*)nullptr, (int*)nullptr);
		{
			const int perms3[6][3] = { {0,1,2}, {0,2,1}, {1,0,2}, {1,2,0}, {2,0,1}, {2,1,0} };
			for (int p = 0; p < 6; p++)
			{
				std::vector<int> v(perms3[p], perms3[p] + 3);
				if (!verify_full_sort(v, "perm3")) { case_end(); return; }
				for (size_t k = 0; k <= 3; k++)
					if (!verify_partial(v, k, "perm3")) { case_end(); return; }
			}
		}

		// 2. Sequential sizes 0..65 + key boundary/large sizes across all 9 distributions
		static const char* s_pat_names[9] = { "rand", "sorted", "reverse", "all_equal", "bin50", "bin95", "mod5", "pipe_organ", "sawtooth" };
		std::vector<size_t> fixed_sizes;
		for (size_t n = 0; n <= 65; n++) fixed_sizes.push_back(n);
		const size_t extra_sizes[] = { 100, 255, 256, 513, 1024, 4096 };
		for (size_t n : extra_sizes) fixed_sizes.push_back(n);

		std::vector<int> buf;
		for (size_t n : fixed_sizes)
		{
			for (int pat = 0; pat < 9; pat++)
			{
				fill_pattern(buf, n, pat, rng);
				if (!verify_full_sort(buf, s_pat_names[pat])) { case_end(); return; }
			}
		}

		// 3. partial_sort boundary k-matrix across representative sizes & distributions
		const size_t ps_sizes[] = { 0, 1, 2, 3, 15, 16, 17, 32, 100, 1024 };
		const int ps_pats[] = { 0, 2, 3, 6 };
		for (size_t n : ps_sizes)
		{
			const size_t ks[] = { 0, 1, 2, 7, 16, 17, n / 2, (n > 0) ? (n - 1) : 0, n };
			for (int pat : ps_pats)
			{
				fill_pattern(buf, n, pat, rng);
				for (size_t k : ks)
				{
					if (k > n) continue;
					if (!verify_partial(buf, k, s_pat_names[pat])) { case_end(); return; }
				}
			}
		}

		// 4. Randomized sizes & distributions fuzz (250 trials, n in [0..2048])
		for (int trial = 0; trial < 250; trial++)
		{
			const size_t n = (size_t)rng.irand(0, 2048);
			const int pat = rng.irand(0, 8);
			fill_pattern(buf, n, pat, rng);
			if (!verify_full_sort(buf, "fuzz")) { case_end(); return; }

			const size_t k = (n > 0) ? (size_t)rng.irand(0, (int)n) : 0;
			if (!verify_partial(buf, k, "fuzz_partial")) { case_end(); return; }
		}

		// 5. Musser median-of-3 killer input: forces depth_limit == 0 -> heapsort fallback, must stay O(N log N)
		const size_t killer_ns[] = { 2048, 8192 };
		for (size_t n : killer_ns)
		{
			const size_t m = n >> 1;
			std::vector<int> killer(n);
			for (size_t i = 0; i < (m >> 1); i++)
			{
				killer[2 * i] = (int)(2 * i + 1);
				killer[2 * i + 1] = (int)(m + 2 * i + 1);
			}
			for (size_t i = 0; i < m; i++)
				killer[m + i] = (int)(2 * (i + 1));

			std::vector<int> ref = killer;
			ref_merge_sort_ints(ref);

			uint64_t comp_count = 0;
			basisu::sort(killer.begin(), killer.end(), [&comp_count](int a, int b) {
				++comp_count;
				return a < b;
			});

			if (killer != ref)
			{
				case_fail("median-of-3 killer sort mismatch (n=%zu)", n);
				case_end();
				return;
			}
			// O(N log N) upper bound: pure quicksort without heapsort fallback takes > n^2 / 8 comparisons (~8.4M for n=8192).
			const uint64_t max_comps = (uint64_t)n * (uint64_t)(basisu::floor_log2i((uint32_t)n) + 1u) * 32ULL;
			if (comp_count > max_comps)
			{
				case_fail("median-of-3 killer exceeded O(N log N) bound (n=%zu comps=%llu limit=%llu)",
					n, (unsigned long long)comp_count, (unsigned long long)max_comps);
				case_end();
				return;
			}
		}

		// 6. Move-only type (std::unique_ptr<int>) for both basisu::sort and basisu::partial_sort
		{
			const size_t mo_sizes[] = { 0, 1, 2, 15, 16, 17, 64, 512 };
			auto uptr_less = [](const std::unique_ptr<int>& a, const std::unique_ptr<int>& b) { return *a < *b; };
			for (size_t n : mo_sizes)
			{
				std::vector<int> ref(n);
				std::vector<std::unique_ptr<int>> ptrs;
				ptrs.reserve(n);
				for (size_t i = 0; i < n; i++)
				{
					ref[i] = rng.irand(-500, 500);
					ptrs.push_back(std::unique_ptr<int>(new int(ref[i])));
				}
				ref_merge_sort_ints(ref);
				basisu::sort(ptrs.begin(), ptrs.end(), uptr_less);
				for (size_t i = 0; i < n; i++)
				{
					if (!ptrs[i] || (*ptrs[i] != ref[i]))
					{
						case_fail("move-only sort failed (n=%zu i=%zu)", n, i);
						case_end();
						return;
					}
				}
			}

			// Move-only partial_sort
			const size_t n = 512, k = 100;
			std::vector<int> ref(n);
			std::vector<std::unique_ptr<int>> ptrs;
			ptrs.reserve(n);
			for (size_t i = 0; i < n; i++)
			{
				ref[i] = rng.irand(-500, 500);
				ptrs.push_back(std::unique_ptr<int>(new int(ref[i])));
			}
			ref_merge_sort_ints(ref);
			basisu::partial_sort(ptrs.begin(), ptrs.begin() + (ptrdiff_t)k, ptrs.end(), uptr_less);
			for (size_t i = 0; i < n; i++)
			{
				if (!ptrs[i])
				{
					case_fail("move-only partial_sort produced null ptr at i=%zu", i);
					case_end();
					return;
				}
			}
			for (size_t i = 0; i < k; i++)
			{
				if (*ptrs[i] != ref[i])
				{
					case_fail("move-only partial_sort prefix mismatch at i=%zu", i);
					case_end();
					return;
				}
			}
			for (size_t i = k; i < n; i++)
			{
				if (*ptrs[i] < *ptrs[k - 1])
				{
					case_fail("move-only partial_sort tail violation at i=%zu", i);
					case_end();
					return;
				}
			}
		}

		// 7. Non-trivial std::string, custom descending comparator, basisu::vector::sort() & vector_sort()
		{
			std::vector<std::string> strs = { "zebra", "alpha", "middle", "alpha", "", "a", "aa", "b", "z", "m", "k", "c", "d", "e", "f", "g", "h", "i", "j", "l" };
			basisu::sort(strs.begin(), strs.end());
			for (size_t i = 1; i < strs.size(); i++)
			{
				if (strs[i] < strs[i - 1])
				{
					case_fail("std::string sort failed at i=%zu", i);
					case_end();
					return;
				}
			}

			basisu::vector<int> bv;
			for (int i = 0; i < 97; i++) bv.push_back(rng.irand(-100, 100));
			basisu::vector<int> bv2 = bv;
			bv.sort();
			basisu::vector_sort(bv2);
			for (size_t i = 0; i < bv.size(); i++)
			{
				if ((bv[i] != bv2[i]) || ((i > 0) && (bv[i] < bv[i - 1])))
				{
					case_fail("basisu::vector::sort / vector_sort failed at i=%zu", i);
					case_end();
					return;
				}
			}

			// Custom descending comparator for sort and partial_sort
			std::vector<int> desc(128);
			for (size_t i = 0; i < desc.size(); i++) desc[i] = rng.irand(-50, 50);
			std::vector<int> desc_p = desc;
			auto gt = [](int a, int b) { return a > b; };
			basisu::sort(desc.begin(), desc.end(), gt);
			basisu::partial_sort(desc_p.begin(), desc_p.begin() + 25, desc_p.end(), gt);
			for (size_t i = 0; i < 25; i++)
			{
				if (desc_p[i] != desc[i])
				{
					case_fail("descending partial_sort mismatch at i=%zu", i);
					case_end();
					return;
				}
			}
			for (size_t i = 25; i < desc_p.size(); i++)
			{
				if (desc_p[i] > desc_p[24])
				{
					case_fail("descending partial_sort tail violation at i=%zu", i);
					case_end();
					return;
				}
			}
		}

		// 8. Cross-OS / cross-STL tied-key deterministic permutation golden digest
		{
			struct tied_rec { int key; uint32_t id; };
			auto key_only_less = [](const tied_rec& a, const tied_rec& b) { return a.key < b.key; };

			basisu::rand trng(0xC0FFEE42u);
			uint64_t h = 14695981039346656037ULL;

			const size_t tied_ns[] = { 16, 17, 100, 1024 };
			for (size_t n : tied_ns)
			{
				std::vector<tied_rec> v(n);
				for (size_t i = 0; i < n; i++)
				{
					v[i].key = trng.irand(0, 7);
					v[i].id = (uint32_t)i;
				}
				basisu::sort(v.begin(), v.end(), key_only_less);
				for (size_t i = 0; i < n; i++)
				{
					if ((i > 0) && (v[i].key < v[i - 1].key))
					{
						case_fail("tied_rec sort key order violated (n=%zu i=%zu)", n, i);
						case_end();
						return;
					}
					h = fnv1a_u32(h, (uint32_t)v[i].key);
					h = fnv1a_u32(h, v[i].id);
				}
			}

			const size_t ps_tied[2][2] = { { 257, 37 }, { 1024, 100 } };
			for (int c = 0; c < 2; c++)
			{
				const size_t n = ps_tied[c][0], k = ps_tied[c][1];
				std::vector<tied_rec> v(n);
				for (size_t i = 0; i < n; i++)
				{
					v[i].key = trng.irand(0, 7);
					v[i].id = (uint32_t)i;
				}
				basisu::partial_sort(v.begin(), v.begin() + (ptrdiff_t)k, v.end(), key_only_less);
				for (size_t i = 0; i < n; i++)
				{
					if ((i > 0) && (i < k) && (v[i].key < v[i - 1].key))
					{
						case_fail("tied_rec partial_sort prefix order violated (n=%zu k=%zu i=%zu)", n, k, i);
						case_end();
						return;
					}
					if ((i >= k) && (v[i].key < v[k - 1].key))
					{
						case_fail("tied_rec partial_sort tail order violated (n=%zu k=%zu i=%zu)", n, k, i);
						case_end();
						return;
					}
					h = fnv1a_u32(h, (uint32_t)v[i].key);
					h = fnv1a_u32(h, v[i].id);
				}
			}

#if !BASISU_USE_STD_SORT
			const uint64_t exp_tied_digest = 0x6103D9DCA5733D37ULL;
			if (h != exp_tied_digest)
				case_fail("tied-key deterministic permutation digest mismatch: got 0x%016llX expected 0x%016llX",
					(unsigned long long)h, (unsigned long long)exp_tied_digest);
#else
			BASISU_NOTE_UNUSED(h);
#endif
		}

		// 9. Proxy-reference iterator support (std::vector<bool> — materializes value_t & uses std::iter_swap)
		{
			std::vector<bool> vb2{ true, false };
			basisu::sort(vb2.begin(), vb2.end());
			if (vb2[0] || !vb2[1])
				case_fail("std::vector<bool> sort(2) failed");

			std::vector<bool> vb(64);
			size_t ones = 0;
			for (size_t i = 0; i < vb.size(); i++)
			{
				const bool bit = ((i * 37u + 11u) % 3u) != 0u;
				vb[i] = bit;
				if (bit) ones++;
			}
			basisu::sort(vb.begin(), vb.end());
			for (size_t i = 0; i < vb.size(); i++)
			{
				const bool expected = (i >= (vb.size() - ones));
				if (vb[i] != expected)
				{
					case_fail("std::vector<bool> sort(64) mismatch at %zu", i);
					break;
				}
			}

			std::vector<bool> vbp(130);
			size_t vbp_ones = 0;
			for (size_t i = 0; i < vbp.size(); i++)
			{
				const bool bit = ((i * 53u + 7u) % 2u) != 0u;
				vbp[i] = bit;
				if (bit) vbp_ones++;
			}
			const size_t vbp_zeros = vbp.size() - vbp_ones;
			// k > vbp_zeros forces mixed false/true in prefix [0..k) and exercises non-trivial sort_heap swaps
			const size_t vbp_k = vbp_zeros + 15u;
			basisu::partial_sort(vbp.begin(), vbp.begin() + (ptrdiff_t)vbp_k, vbp.end());
			size_t after_ones = 0;
			for (size_t i = 0; i < vbp.size(); i++)
			{
				if (vbp[i]) after_ones++;
				if ((i < vbp_k) && (vbp[i] != (i >= vbp_zeros)))
				{
					case_fail("std::vector<bool> partial_sort(130, %zu) prefix mismatch at %zu", vbp_k, i);
					break;
				}
			}
			if (after_ones != vbp_ones)
				case_fail("std::vector<bool> partial_sort popcount changed: %zu != %zu", after_ones, vbp_ones);
		}

		// 10. Move-only comparator (works in both custom mode and BASISU_USE_STD_SORT=1 via std::ref)
		{
			struct move_only_less
			{
				std::unique_ptr<int> tag;
				explicit move_only_less(int t) : tag(new int(t)) {}
				move_only_less(move_only_less&&) = default;
				move_only_less& operator=(move_only_less&&) = default;
				move_only_less(const move_only_less&) = delete;
				move_only_less& operator=(const move_only_less&) = delete;
				bool operator()(int a, int b) const { return a < b; }
			};

			std::vector<int> vm = { 9, 2, 7, 1, 5, 3, 8, 4, 6, 0 };
			basisu::partial_sort(vm.begin(), vm.begin() + 4, vm.end(), move_only_less(1));
			if ((vm[0] != 0) || (vm[1] != 1) || (vm[2] != 2) || (vm[3] != 3))
				case_fail("move-only comparator partial_sort(k=4) failed");

			basisu::partial_sort(vm.begin(), vm.end(), vm.end(), move_only_less(2));
			for (int i = 0; i < 10; i++)
				if (vm[(size_t)i] != i)
					case_fail("move-only comparator partial_sort(k=n) failed at %d", i);

			std::vector<int> vm2 = { 4, 8, 1, 9, 0, 7, 2, 6, 3, 5 };
			basisu::sort(vm2.begin(), vm2.end(), move_only_less(3));
			for (int i = 0; i < 10; i++)
				if (vm2[(size_t)i] != i)
					case_fail("move-only comparator sort() failed at %d", i);
		}

#if !BASISU_USE_STD_SORT
		// 11. Non-trivially-copyable move-consuming rvalue proxy (verifies Debug asymmetry check never double-moves)
		{
			using namespace sort_proxy_test;
			static_assert(!std::is_trivially_copyable<consuming_proxy>::value, "consuming_proxy must be non-trivially-copyable");

			std::vector<int> vp = { 19, 3, 14, 7, 0, 18, 5, 11, 2, 16, 8, 12, 1, 15, 6, 17, 4, 13, 9, 10 };
			basisu::sort(consuming_iter{ vp.data() }, consuming_iter{ vp.data() + vp.size() }, by_value_comp{});
			for (int i = 0; i < 20; i++)
				if (vp[(size_t)i] != i)
					case_fail("consuming_proxy sort(N=20) failed at %d", i);

			std::vector<int> vp2 = { 9, 1, 8, 2, 7, 3, 6, 4, 5, 0, 11, 10 };
			basisu::partial_sort(consuming_iter{ vp2.data() }, consuming_iter{ vp2.data() + 5 }, consuming_iter{ vp2.data() + vp2.size() }, by_value_comp{});
			for (int i = 0; i < 5; i++)
				if (vp2[(size_t)i] != i)
					case_fail("consuming_proxy partial_sort(12, 5) failed at %d", i);
		}
#endif

		case_end();
	}

#if defined(_MSC_VER)
#define AT_DET_MATH_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define AT_DET_MATH_NOINLINE __attribute__((noinline))
#else
#define AT_DET_MATH_NOINLINE
#endif

	static AT_DET_MATH_NOINLINE float det_math_ool_log2f(float x) { return basisu::det_log2f(x); }
	static AT_DET_MATH_NOINLINE float det_math_ool_powf(float x, float y) { return basisu::det_powf(x, y); }
	static AT_DET_MATH_NOINLINE float det_math_ool_cosf(float x) { return basisu::det_cosf(x); }
	static AT_DET_MATH_NOINLINE float det_math_ool_narrow(double x) { return basisu::det_narrow_f32(x); }

#undef AT_DET_MATH_NOINLINE

	static void check_det_math()
	{
		if (case_begin("util/det_math/values"))
		{
			auto check_bits = [](const char* label, float got, uint32_t exp_bits)
			{
				const uint32_t got_bits = float_to_u32(got);
				if (got_bits != exp_bits)
					case_fail("%s bit mismatch: got 0x%08X expected 0x%08X", label, got_bits, exp_bits);
			};

			// Known cross-libm diverging inputs:
			// 1) N=12 DCT cosine angle 4.375 * pi (raw cosf: 0x3EC3EEFB on UCRT/msun/musl vs 0x3EC3EEFC on glibc/libSystem/Bionic)
			const float pi_f = 3.14159265358979323846f;
			check_bits("det_cosf(4.375*pi)", basisu::det_cosf(4.375f * pi_f), 0x3EC3EEFBu);

			// 2) ASTC HDR 6x6 forwardPQ at bf = 1888 nits (raw UCRT powf diverges 1 ULP on num -> 65 ULP on N)
			const float pq_L = 1888.0f * (1.0f / 10000.0f);
			const float pq_num = basisu::det_powf(pq_L, 0.1593017578125f);
			check_bits("forwardPQ num (1888 nits)", pq_num, 0x3F444B20u);
			const float pq_N = basisu::det_powf((0.8359375f + 18.8515625f * pq_num) / (1.0f + 18.6875f * pq_num), 78.84375f);
			check_bits("forwardPQ N (1888 nits)", pq_N, 0x3F5236DFu);

			// Spot checks for all 10 det_*f helpers
			check_bits("det_expf(1.234567f)", basisu::det_expf(1.234567f), 0x405BF602u);
			check_bits("det_exp2f(-3.456789f)", basisu::det_exp2f(-3.456789f), 0x3DBA85EEu);
			check_bits("det_logf(2.7182817f)", basisu::det_logf(2.7182817f), 0x3F7FFFFFu);
			check_bits("det_log2f(31337.0f)", basisu::det_log2f(31337.0f), 0x416EF822u);
			check_bits("det_log10f(255/sqrt(13.75))", basisu::det_log10f(255.0f / sqrtf(13.75f)), 0x3FEB2F8Fu);
			check_bits("det_sinf(4.375*pi)", basisu::det_sinf(4.375f * pi_f), 0x3F6C8364u);
			check_bits("det_acosf(0.61803398f)", basisu::det_acosf(0.61803398f), 0x3F67910Au);
			check_bits("det_atan2f(-0.731f, 0.419f)", basisu::det_atan2f(-0.731f, 0.419f), 0xBF86710Fu);

			// det_exp2f(x) == det_powf(2.0f, x) over 1,024 samples in [-126, 127]
			basisu::rand r(0xE2F01024u);
			for (int i = 0; i < 1024; i++)
			{
				const float x = r.frand(-126.0f, 127.0f);
				const uint32_t a = float_to_u32(basisu::det_exp2f(x));
				const uint32_t b = float_to_u32(basisu::det_powf(2.0f, x));
				if (a != b)
				{
					case_fail("det_exp2f != det_powf(2, x) at i=%d x=%.9g: 0x%08X vs 0x%08X", i, (double)x, a, b);
					break;
				}
			}

			// typed_sqrt<T> / vec<N, T> dispatch sanity for float, double, long double, int
			const basisu::vec<3, float> vf(3.0f, 4.0f, 0.0f);
			const basisu::vec<3, double> vd(3.0, 4.0, 0.0);
			const basisu::vec<3, long double> vld(3.0L, 4.0L, 0.0L);
			const basisu::vec<2, int> vi(3, 4);
			if ((vf.length() != 5.0f) || (vd.length() != 5.0) || (vld.length() != 5.0L) || (vi.length() != 5))
				case_fail("typed_sqrt/vec::length mismatch");
			if ((vf.distance(basisu::vec<3, float>(0.0f, 0.0f, 0.0f)) != 5.0f) ||
				(basisu::vec<2, int>::component_sqrt(basisu::vec<2, int>(9, 16))[1] != 4))
				case_fail("typed_sqrt/vec::distance or component_sqrt mismatch");

			case_end();
		}

		if (case_begin("util/det_math/edges"))
		{
			auto check_bits = [](const char* label, float got, uint32_t exp_bits)
			{
				const uint32_t got_bits = float_to_u32(got);
				if (got_bits != exp_bits)
					case_fail("%s bit mismatch: got 0x%08X expected 0x%08X", label, got_bits, exp_bits);
			};

			const uint32_t pos_zero = 0x00000000u;
			const uint32_t neg_zero = 0x80000000u;
			const uint32_t pos_one  = 0x3F800000u;
			const uint32_t pos_inf  = 0x7F800000u;
			const uint32_t neg_inf  = 0xFF800000u;
			const float f_neg_zero  = -0.0f;
			const float f_pos_inf   = std::numeric_limits<float>::infinity();
			const float f_qnan      = std::numeric_limits<float>::quiet_NaN();
			const float f_denorm    = std::numeric_limits<float>::denorm_min();

			// -0.0f sign preservation & identities
			check_bits("det_sinf(-0.0f)", basisu::det_sinf(f_neg_zero), neg_zero);
			check_bits("det_atan2f(-0.0f, 1.0f)", basisu::det_atan2f(f_neg_zero, 1.0f), neg_zero);
			check_bits("det_atan2f(0.0f, -1.0f)", basisu::det_atan2f(0.0f, -1.0f), 0x40490FDBu);
			check_bits("det_atan2f(-0.0f, -1.0f)", basisu::det_atan2f(f_neg_zero, -1.0f), 0xC0490FDBu);
			check_bits("det_acosf(1.0f)", basisu::det_acosf(1.0f), pos_zero);
			check_bits("det_acosf(-1.0f)", basisu::det_acosf(-1.0f), 0x40490FDBu);
			check_bits("det_powf(-0.0f, 3.0f)", basisu::det_powf(f_neg_zero, 3.0f), neg_zero);
			check_bits("det_powf(-2.0f, 3.0f)", basisu::det_powf(-2.0f, 3.0f), float_to_u32(-8.0f));
			check_bits("det_powf(0.0f, 0.0f)", basisu::det_powf(0.0f, 0.0f), pos_one);
			check_bits("det_exp2f(-0.0f)", basisu::det_exp2f(f_neg_zero), pos_one);
			check_bits("det_expf(-0.0f)", basisu::det_expf(f_neg_zero), pos_one);
			check_bits("det_cosf(-0.0f)", basisu::det_cosf(f_neg_zero), pos_one);

			// Overflow, underflow, poles, Inf
			check_bits("det_expf(89.0f)", basisu::det_expf(89.0f), pos_inf);
			check_bits("det_expf(-104.0f)", basisu::det_expf(-104.0f), pos_zero);
			check_bits("det_exp2f(128.0f)", basisu::det_exp2f(128.0f), pos_inf);
			check_bits("det_exp2f(-150.0f)", basisu::det_exp2f(-150.0f), pos_zero);
			check_bits("det_logf(0.0f)", basisu::det_logf(0.0f), neg_inf);
			check_bits("det_logf(-0.0f)", basisu::det_logf(f_neg_zero), neg_inf);
			check_bits("det_log2f(0.0f)", basisu::det_log2f(0.0f), neg_inf);
			check_bits("det_log10f(0.0f)", basisu::det_log10f(0.0f), neg_inf);
			check_bits("det_logf(+Inf)", basisu::det_logf(f_pos_inf), pos_inf);
			check_bits("det_powf(0.0f, -1.0f)", basisu::det_powf(0.0f, -1.0f), pos_inf);
			check_bits("det_powf(-0.0f, -3.0f)", basisu::det_powf(f_neg_zero, -3.0f), neg_inf);

			// Subnormals & FLT_MIN
			check_bits("det_log2f(FLT_MIN)", basisu::det_log2f(FLT_MIN), float_to_u32(-126.0f));
			check_bits("det_log2f(denorm_min)", basisu::det_log2f(f_denorm), float_to_u32(-149.0f));
			check_bits("det_exp2f(-149.0f)", basisu::det_exp2f(-149.0f), float_to_u32(f_denorm));
			check_bits("det_sinf(denorm_min)", basisu::det_sinf(f_denorm), float_to_u32(f_denorm));

			// Out-of-domain & NaN propagation
			if (!std::isnan(basisu::det_acosf(1.5f)) || !std::isnan(basisu::det_acosf(-1.5f)) ||
				!std::isnan(basisu::det_logf(-1.0f)) || !std::isnan(basisu::det_log2f(-1.0f)) ||
				!std::isnan(basisu::det_log10f(-1.0f)) || !std::isnan(basisu::det_powf(-2.0f, 0.5f)) ||
				!std::isnan(basisu::det_sinf(f_pos_inf)) || !std::isnan(basisu::det_cosf(f_pos_inf)) ||
				!std::isnan(basisu::det_expf(f_qnan)) || !std::isnan(basisu::det_sinf(f_qnan)) ||
				!std::isnan(basisu::det_atan2f(f_qnan, 1.0f)))
				case_fail("out-of-domain or qNaN input failed to return NaN");

			case_end();
		}

		if (case_begin("util/det_math/golden"))
		{
			basisu::rand r(0xDE70AA71u);
			const int N = 10000;
			uint64_t h_pow = 14695981039346656037ULL, h_exp = h_pow, h_exp2 = h_pow, h_log = h_pow, h_log2 = h_pow;
			uint64_t h_log10 = h_pow, h_sin = h_pow, h_cos = h_pow, h_acos = h_pow, h_atan2 = h_pow;

			for (int i = 0; i < N; i++)
			{
				const float px = r.frand(1e-4f, 100.0f);
				const float py = r.frand(-4.0f, 4.0f);
				h_pow = fnv1a_u32(h_pow, float_to_u32(basisu::det_powf(px, py)));
				h_exp = fnv1a_u32(h_exp, float_to_u32(basisu::det_expf(r.frand(-80.0f, 80.0f))));
				h_exp2 = fnv1a_u32(h_exp2, float_to_u32(basisu::det_exp2f(r.frand(-120.0f, 120.0f))));
				const float lx = r.frand(1e-6f, 65536.0f);
				h_log = fnv1a_u32(h_log, float_to_u32(basisu::det_logf(lx)));
				h_log2 = fnv1a_u32(h_log2, float_to_u32(basisu::det_log2f(lx)));
				h_log10 = fnv1a_u32(h_log10, float_to_u32(basisu::det_log10f(lx)));
				const float ang = r.frand(-100.0f, 100.0f);
				h_sin = fnv1a_u32(h_sin, float_to_u32(basisu::det_sinf(ang)));
				h_cos = fnv1a_u32(h_cos, float_to_u32(basisu::det_cosf(ang)));
				h_acos = fnv1a_u32(h_acos, float_to_u32(basisu::det_acosf(r.frand(-1.0f, 1.0f))));
				const float ay = r.frand(-50.0f, 50.0f);
				const float ax = r.frand(-50.0f, 50.0f);
				h_atan2 = fnv1a_u32(h_atan2, float_to_u32(basisu::det_atan2f(ay, ax)));
			}

			struct { const char* name; uint64_t got; uint64_t exp; } checks[10] =
			{
				{ "det_powf",   h_pow,   0x6675C5019E79E2AFULL },
				{ "det_expf",   h_exp,   0xEAD930DFCC3F145EULL },
				{ "det_exp2f",  h_exp2,  0x6C48C6C43E91C958ULL },
				{ "det_logf",   h_log,   0xA388CE9820B365EFULL },
				{ "det_log2f",  h_log2,  0x442D80E2D26991D9ULL },
				{ "det_log10f", h_log10, 0x96E49CBB05674E17ULL },
				{ "det_sinf",   h_sin,   0x9C9587378C0FEFCAULL },
				{ "det_cosf",   h_cos,   0x9EEF2380EF35FED2ULL },
				{ "det_acosf",  h_acos,  0xC2A316620348C720ULL },
				{ "det_atan2f", h_atan2, 0x4EC948E08DE875B7ULL }
			};

			for (int i = 0; i < 10; i++)
			{
				if (checks[i].got != checks[i].exp)
					case_fail("%s 10k golden mismatch: got 0x%016llX expected 0x%016llX",
						checks[i].name, (unsigned long long)checks[i].got, (unsigned long long)checks[i].exp);
			}

			case_end();
		}

		if (case_begin("util/det_math/x86_st0"))
		{
			// Out-of-line calls followed immediately by + 1.0f; compares bit-for-bit against volatile-sealed references
			// to catch Win32 MSVC x86 ST(0) extended-precision leakage across double->float boundaries.
			basisu::rand r(0x570B1750u);
			for (int i = 0; i < 512; i++)
			{
				const float lx = r.frand(0.5f, 1000.0f);
				const float a1 = det_math_ool_log2f(lx) + 1.0f;
				volatile float ref1_v = basisu::det_log2f(lx);
				volatile float sum1_v = ref1_v + 1.0f;
				if (float_to_u32(a1) != float_to_u32(sum1_v))
				{
					case_fail("x86_st0 det_log2f mismatch at i=%d: 0x%08X vs 0x%08X", i, float_to_u32(a1), float_to_u32(sum1_v));
					break;
				}

				const float px = r.frand(0.1f, 5.0f), py = r.frand(-2.0f, 2.0f);
				const float a2 = det_math_ool_powf(px, py) + 1.0f;
				volatile float ref2_v = basisu::det_powf(px, py);
				volatile float sum2_v = ref2_v + 1.0f;
				if (float_to_u32(a2) != float_to_u32(sum2_v))
				{
					case_fail("x86_st0 det_powf mismatch at i=%d: 0x%08X vs 0x%08X", i, float_to_u32(a2), float_to_u32(sum2_v));
					break;
				}

				const float cx = r.frand(-20.0f, 20.0f);
				const float a3 = det_math_ool_cosf(cx) + 1.0f;
				volatile float ref3_v = basisu::det_cosf(cx);
				volatile float sum3_v = ref3_v + 1.0f;
				if (float_to_u32(a3) != float_to_u32(sum3_v))
				{
					case_fail("x86_st0 det_cosf mismatch at i=%d: 0x%08X vs 0x%08X", i, float_to_u32(a3), float_to_u32(sum3_v));
					break;
				}

				// Deterministic tie-straddling doubles strictly above 2^-24 but <= 0.5 ULP_f32(2^-24) == 2^-48:
				// sealed float(dx) rounds-to-even down to 2^-24 (so + 1.0f rounds-to-even to 1.0f == 0x3F800000),
				// while unsealed 53-bit x87 ST(0) dx + 1.0 rounds up to 0x3F800001 on every iteration.
				const double dx = std::ldexp(1.0, -24) + static_cast<double>((i & 3) + 1) * std::ldexp(1.0, -50);
				const float a4_ool = det_math_ool_narrow(dx) + 1.0f;
				const float a4_inl = basisu::det_narrow_f32(dx) + 1.0f;
				volatile float ref4_v = static_cast<float>(dx);
				volatile float sum4_v = ref4_v + 1.0f;
				if ((float_to_u32(a4_ool) != 0x3F800000u) || (float_to_u32(a4_inl) != 0x3F800000u) || (float_to_u32(sum4_v) != 0x3F800000u))
				{
					case_fail("x86_st0 det_narrow_f32 mismatch at i=%d: ool=0x%08X inl=0x%08X ref=0x%08X",
						i, float_to_u32(a4_ool), float_to_u32(a4_inl), float_to_u32(sum4_v));
					break;
				}
			}

			case_end();
		}
	}

	void check_util()
	{
		check_numparse();
		check_rand();
		check_basisu_sort();
		check_det_math();

		if (case_begin("util/utf8/valid"))
		{
			utf8_expect("", true, "empty");
			if (!basisu::is_valid_utf8(nullptr, 0))
				case_fail("is_valid_utf8(nullptr, 0) must be true (empty)");
			utf8_expect("hello.png", true, "ASCII");
			utf8_expect(std::string("a\0b", 3), true, "embedded NUL (U+0000)");
			utf8_expect(std::string(1, '\0'), true, "single NUL");
			utf8_expect("\x7F", true, "U+007F");
			utf8_expect("\xC2\x80", true, "U+0080");
			utf8_expect("caf\xC3\xA9.png", true, "cafe (2-byte)");
			utf8_expect("\xDF\xBF", true, "U+07FF");
			utf8_expect("\xE0\xA0\x80", true, "U+0800");
			utf8_expect("\xE6\x97\xA5\xE6\x9C\xAC.ktx2", true, "CJK (3-byte)");
			utf8_expect("\xED\x9F\xBF", true, "U+D7FF");
			utf8_expect("\xEE\x80\x80", true, "U+E000");
			utf8_expect("\xEF\xBB\xBF", true, "BOM U+FEFF");
			utf8_expect("\xEF\xBF\xBF", true, "U+FFFF");
			utf8_expect("\xF0\x90\x80\x80", true, "U+10000");
			utf8_expect("\xF0\x9F\x98\x80", true, "emoji (4-byte)");
			utf8_expect("\xF4\x8F\xBF\xBF", true, "U+10FFFF");
			case_end();
		}

		if (case_begin("util/utf8/invalid"))
		{
			if (basisu::is_valid_utf8(nullptr, 1))
				case_fail("is_valid_utf8(nullptr, 1) must be false");
			utf8_expect("caf\xE9.png", false, "Latin-1 cafe");
			utf8_expect("\x80", false, "stray continuation 80");
			utf8_expect("a\xBF" "b", false, "stray continuation BF");
			utf8_expect("\xC0\x80", false, "overlong C0 (NUL)");
			utf8_expect("\xC1\xBF", false, "overlong C1");
			utf8_expect("\xE0\x80\x80", false, "overlong E0 80");
			utf8_expect("\xE0\x9F\xBF", false, "overlong E0 9F");
			utf8_expect("\xF0\x80\x80\x80", false, "overlong F0 80");
			utf8_expect("\xF0\x8F\xBF\xBF", false, "overlong F0 8F");
			utf8_expect("\xED\xA0\x80", false, "surrogate U+D800");
			utf8_expect("\xED\xBF\xBF", false, "surrogate U+DFFF");
			utf8_expect("\xED\xA0\xBD\xED\xB8\x80", false, "CESU-8 surrogate pair");
			utf8_expect("\xF4\x90\x80\x80", false, "U+110000");
			utf8_expect("\xF4\xBF\xBF\xBF", false, "F4 BF");
			for (uint32_t b = 0xF5; b <= 0xFF; b++)
				utf8_expect(std::string(1, (char)b) + "\x80\x80\x80", false, "F5-FF lead");
			utf8_expect("\xF8\x88\x80\x80\x80", false, "5-byte form");
			utf8_expect("\xFC\x84\x80\x80\x80\x80", false, "6-byte form");
			utf8_expect("\xC2" "A", false, "bad continuation (2-byte)");
			utf8_expect("\xE1\x80" "A", false, "bad continuation (3-byte, 3rd)");
			utf8_expect("\xF1\x80\x80\xC0", false, "bad continuation (4-byte, 4th)");
			case_end();
		}

		// listing_file_text_to_utf8() on UTF-8 text: one UTF-8 BOM (only at the start) is absorbed, any other U+FEFF is an error naming the line;
		// UTF-16 BOMs are converted; UTF-32 BOMs, NUL bytes and invalid UTF-8 are errors naming the encoding or the line. m_ofs: where the
		// returned text starts in m_text.
		if (case_begin("util/utf8/listing_text"))
		{
			struct { std::string m_text; bool m_ok; size_t m_ofs; const char* m_pErr; } tests[] =
			{
				{ "", true, 0, "" },
				{ "a.png\r\nb.png\n", true, 0, "" },
				{ "\xEF\xBB\xBF", true, 3, "" },
				{ "\xEF\xBB\xBF" "caf\xC3\xA9.png\n", true, 3, "" },
				{ "a.png\n\xEF\xBB\xBF" "b.png\n", false, 0, "has a misplaced byte order mark (U+FEFF) on line 2" },
				{ "a\xEF\xBB\xBF" ".png\n", false, 0, "has a misplaced byte order mark (U+FEFF) on line 1" },
				{ "\xEF\xBB\xBF" "a.png\r\nb\xEF\xBB\xBF\n", false, 0, "has a misplaced byte order mark (U+FEFF) on line 2" },
				{ "\xEF\xBB\xBF\xEF\xBB\xBF" "a\n", false, 0, "has a misplaced byte order mark (U+FEFF) on line 1" },		// a second BOM
				{ "\xEF\xBB", false, 0, "isn't valid UTF-8 (line 1)" },
				{ std::string("\xFF\xFE\0\0" "a\0\0\0", 8), false, 0, "is UTF-32 LE (byte order mark FF FE 00 00)" },
				{ std::string("\0\0\xFE\xFF\0\0\0a", 8), false, 0, "is UTF-32 BE (byte order mark 00 00 FE FF)" },
				{ std::string("a\0.\0p\0\n\0", 8), false, 0, "contains NUL bytes (line 1;" },
				{ std::string("a.png\n\nb\0", 9), false, 0, "contains NUL bytes (line 3;" },
				{ "a.png\n\n# x\ncaf\xE9.png\n", false, 0, "isn't valid UTF-8 (line 4)" },
				{ "\xEF\xBB\xBF" "a\r\n\xED\xA0\x80\r\n", false, 0, "isn't valid UTF-8 (line 2)" },
				{ "a\n\xE6\x97", false, 0, "isn't valid UTF-8 (line 2)" },
			};
			for (const auto& t : tests)
			{
				std::string text = "junk", err;
				const bool ok = basisu::listing_file_text_to_utf8(reinterpret_cast<const uint8_t*>(t.m_text.data()), t.m_text.size(), text, err);
				if ((ok != t.m_ok) || ((ok) && ((text != t.m_text.substr(t.m_ofs)) || (err.size()))) || ((!ok) && (!strstr(err.c_str(), t.m_pErr))))
					case_fail("listing_file_text_to_utf8(%u bytes) = %d, %u bytes of text, \"%s\"; expected %d, text from ofs %u, \"%s\"", (uint32_t)t.m_text.size(), (int)ok,
						(uint32_t)text.size(), err.c_str(), (int)t.m_ok, (uint32_t)t.m_ofs, t.m_pErr);
			}
			std::string text = "junk", err;
			if ((!basisu::listing_file_text_to_utf8(nullptr, 0, text, err)) || (text.size()))
				case_fail("listing_file_text_to_utf8(nullptr, 0) must be true, empty text");
			if (basisu::listing_file_text_to_utf8(nullptr, 1, text, err))
				case_fail("listing_file_text_to_utf8(nullptr, 1) must be false");
			case_end();
		}

		// listing_file_text_to_utf8() / utf16_to_utf8(): UTF-16 with a BOM (LE FF FE, BE FE FF) is converted to UTF-8 and then handled like UTF-8;
		// surrogate pairs combine, unpaired ones, an odd byte count and U+0000 are errors naming the line; UTF-32 and BOM-less UTF-16 stay refused.
		if (case_begin("util/utf8/listing_utf16"))
		{
			struct { std::string m_bytes; bool m_ok; std::string m_text; const char* m_pErr; const char* m_pWhat; } tests[] =
			{
				{ "", true, "", "", "empty file" },
				{ utf16_bytes({}, false), true, "", "", "LE BOM only" },
				{ utf16_bytes({}, true), true, "", "", "BE BOM only" },
				{ utf16_bytes({ 'a', '.', 'p', 'n', 'g', '\r', '\n', 'b', '\n' }, false), true, "a.png\r\nb\n", "", "LE, CRLF" },
				{ utf16_bytes({ 'a', '.', 'p', 'n', 'g', '\r', '\n', 'b', '\n' }, true), true, "a.png\r\nb\n", "", "BE, CRLF" },
				{ utf16_bytes({ 'c', 'a', 'f', 0xE9, 0x65E5, '\n' }, false), true, "caf\xC3\xA9\xE6\x97\xA5\n", "", "LE, 2 and 3 byte UTF-8" },
				{ utf16_bytes({ 0xD83D, 0xDE00, '.', 'p', 'n', 'g' }, false), true, "\xF0\x9F\x98\x80.png", "", "LE, a surrogate pair (emoji)" },
				{ utf16_bytes({ 0xDBFF, 0xDFFF }, true), true, "\xF4\x8F\xBF\xBF", "", "BE, U+10FFFF" },
				{ utf16_bytes({ 'a', '\n', 0xFEFF, 'b' }, false), false, "", "misplaced byte order mark (U+FEFF) on line 2", "a U+FEFF at the start of a later line" },
				{ utf16_bytes({ 'a', 0xFEFF, 'b' }, true), false, "", "misplaced byte order mark (U+FEFF) on line 1", "BE, a U+FEFF mid-name" },
				{ utf16_bytes({ 0xFEFF, 'a', '\n' }, false), false, "", "misplaced byte order mark (U+FEFF) on line 1", "LE, a second BOM (iconv of UTF-8 with a BOM)" },
				{ utf16_bytes({ 0xFEFF, 'a' }, true), false, "", "misplaced byte order mark (U+FEFF) on line 1", "BE, a second BOM" },
				{ std::string("\xFF\xFE" "a\0\n\0", 6), true, "a\n", "", "LE, from raw bytes" },
				{ std::string("\xFE\xFF\0a\0\n", 6), true, "a\n", "", "BE, from raw bytes" },
				{ utf16_bytes({ 'a', '\n', 0xD83D, 'b' }, false), false, "", "line 2: an unpaired high surrogate", "a high surrogate without a low one" },
				{ utf16_bytes({ 'a', 0xD83D }, false), false, "", "line 1: an unpaired high surrogate", "a high surrogate at the end" },
				{ utf16_bytes({ '\n', '\n', 0xDE00 }, true), false, "", "line 3: an unpaired low surrogate", "a lone low surrogate" },
				{ utf16_bytes({ 'a', '\n', 0 }, false), false, "", "contains NUL characters (line 2)", "U+0000" },
				{ utf16_bytes({ 'a' }, false) + std::string(1, 'b'), false, "", "odd number of bytes", "an odd byte count" },
				{ std::string("\xFF\xFE\0\0" "a\0\0\0", 8), false, "", "is UTF-32 LE", "UTF-32 LE" },
				{ std::string("\0\0\xFE\xFF\0\0\0a", 8), false, "", "is UTF-32 BE", "UTF-32 BE" },
				{ utf16_bytes({ 'a', '\n' }, false, true), false, "", "contains NUL bytes (line 1;", "UTF-16 LE without a BOM" },
				{ "\xEF\xBB\xBF" "a\n", true, "a\n", "", "UTF-8 with a BOM" },
				{ "caf\xE9\n", false, "", "isn't valid UTF-8 (line 1)", "Latin-1" },
			};
			for (const auto& t : tests)
			{
				std::string text, err;
				const bool ok = basisu::listing_file_text_to_utf8(reinterpret_cast<const uint8_t*>(t.m_bytes.data()), t.m_bytes.size(), text, err);
				if ((ok != t.m_ok) || ((ok) && (text != t.m_text)) || ((!ok) && (!strstr(err.c_str(), t.m_pErr))))
					case_fail("listing_file_text_to_utf8(): %s: ok %d, err \"%s\"", t.m_pWhat, (int)ok, err.c_str());
			}
			// Every BMP code point (no surrogates or U+0000) and every surrogate pair round-trips against encode_cp().
			uint32_t bad = 0;
			for (uint32_t cp = 1; cp <= 0x10FFFF; cp++)
			{
				if ((cp >= 0xD800) && (cp <= 0xDFFF))
					continue;
				const std::string b = (cp < 0x10000) ? utf16_bytes({ cp }, (cp & 1) != 0, true) :
					utf16_bytes({ 0xD800 + ((cp - 0x10000) >> 10), 0xDC00 + ((cp - 0x10000) & 0x3FF) }, (cp & 1) != 0, true);
				std::string out, err;
				if ((!basisu::utf16_to_utf8(reinterpret_cast<const uint8_t*>(b.data()), b.size(), (cp & 1) != 0, out, err)) || (out != encode_cp(cp)))
				{
					if (++bad <= 10)
						case_fail("utf16_to_utf8() of U+%04X failed or differs", cp);
				}
			}
			case_end();
		}

		// Truncation at every position of each multi-byte sequence, at the end and in the middle of a string. The prefix check passes the
		// whole sequence's buffer with a smaller len: is_valid_utf8() must stop at len (the bytes after it would complete the sequence).
		if (case_begin("util/utf8/truncated"))
		{
			static const char* s_seqs[] = { "\xC3\xA9", "\xE6\x97\xA5", "\xEF\xBB\xBF", "\xF0\x9F\x98\x80", "\xF4\x8F\xBF\xBF" };
			for (const char* pSeq : s_seqs)
			{
				const size_t n = strlen(pSeq);
				for (size_t k = 1; k < n; k++)
				{
					const std::string part(pSeq, k);
					utf8_expect(part, false, "truncated at the end");
					utf8_expect("x" + part, false, "truncated at the end after ASCII");
					utf8_expect(part + "x", false, "truncated, then ASCII");
					utf8_expect(part + pSeq, false, "truncated, then a full sequence");
					if (basisu::is_valid_utf8(pSeq, k))
						case_fail("is_valid_utf8() of a %u byte prefix of a %u byte sequence read past len", (uint32_t)k, (uint32_t)n);
				}
				utf8_expect(std::string(pSeq) + pSeq, true, "two full sequences");
			}
			case_end();
		}

		// Every code point's shortest encoding is valid exactly when it's a scalar value (not a surrogate, <= U+10FFFF), alone and after ASCII.
		if (case_begin("util/utf8/every_code_point"))
		{
			uint32_t bad = 0;
			for (uint32_t cp = 0; cp <= 0x10FFFF; cp++)
			{
				const std::string s = "a" + encode_cp(cp);
				const bool expected = (cp < 0xD800) || (cp > 0xDFFF);
				if ((basisu::is_valid_utf8(s.data() + 1, s.size() - 1) != expected) || (basisu::is_valid_utf8(s) != expected))
				{
					if (++bad <= 10)
						case_fail("U+%04X: is_valid_utf8() != %d", cp, (int)expected);
				}
			}
			case_end();
		}

		// Cross-check against the reference decoder: every 1 and 2 byte string, every 3 and 4 byte string over s_interesting (--full: every
		// 3 byte string).
		if (case_begin("util/utf8/exhaustive"))
		{
			uint32_t mismatches = 0;
			uint8_t b[4];
			for (uint32_t i = 0; i < 0x10000; i++)
			{
				b[0] = (uint8_t)i;
				b[1] = (uint8_t)(i >> 8);
				utf8_cross(b, 1, mismatches);
				utf8_cross(b, 2, mismatches);
			}
			if (g_opts.full())
			{
				for (uint32_t i = 0; i < 0x1000000; i++)
				{
					b[0] = (uint8_t)(i >> 16);
					b[1] = (uint8_t)(i >> 8);
					b[2] = (uint8_t)i;
					utf8_cross(b, 3, mismatches);
				}
			}
			for (uint32_t i0 = 0; i0 < NUM_INTERESTING; i0++)
				for (uint32_t i1 = 0; i1 < NUM_INTERESTING; i1++)
					for (uint32_t i2 = 0; i2 < NUM_INTERESTING; i2++)
					{
						b[0] = s_interesting[i0];
						b[1] = s_interesting[i1];
						b[2] = s_interesting[i2];
						utf8_cross(b, 3, mismatches);
						for (uint32_t i3 = 0; i3 < NUM_INTERESTING; i3++)
						{
							b[3] = s_interesting[i3];
							utf8_cross(b, 4, mismatches);
						}
					}
			vlog("util/utf8/exhaustive: %u mismatches\n", mismatches);
			case_end();
		}

		// Seeded random strings of 0-24 bytes, half the bytes from s_interesting, each in an exactly sized heap block.
		if (case_begin("util/utf8/random"))
		{
			std::mt19937 rng(1);
			uint32_t mismatches = 0;
			const uint32_t num = g_opts.full() ? 2000000 : 200000;
			std::vector<uint8_t> s;
			for (uint32_t t = 0; t < num; t++)
			{
				const uint32_t len = rng() % 25;
				s.resize(len);
				for (uint32_t i = 0; i < len; i++)
				{
					const uint32_t r = rng();
					s[i] = (r & 256) ? s_interesting[(r >> 9) % NUM_INTERESTING] : (uint8_t)r;
				}
				const bool got = utf8_exact(s.data(), len);
				if (got != ref_utf8(s.data(), len))
				{
					if (++mismatches <= 10)
						case_fail("random string %u (len %u): is_valid_utf8() = %d, the reference decoder says %d", t, len, (int)got, (int)!got);
				}
			}
			case_end();
		}

		check_file_id();

		// util/random_astc_gen: sample all 14 ASTC block sizes in both cRandomASTCModeXUASTCLDR and cRandomASTCModeFullLDR,
		// verifying determinism across two seeded sampler instances, legal astc_helpers::unpack_block()+decode_block() on
		// every block, and hitting solid / multi-partition / dual-plane strata.
		if (case_begin("util/random_astc_gen"))
		{
			static const uint32_t s_astc_sizes[14][2] = {
				{ 4u, 4u }, { 5u, 4u }, { 5u, 5u }, { 6u, 5u }, { 6u, 6u }, { 8u, 5u }, { 8u, 6u },
				{ 8u, 8u }, { 10u, 5u }, { 10u, 6u }, { 10u, 8u }, { 10u, 10u }, { 12u, 10u }, { 12u, 12u }
			};
			static const struct { basisu::astc_ldr::random_log_astc_block_mode mode; const char* name; bool needs_xuastc; } s_modes[2] = {
				{ basisu::astc_ldr::cRandomASTCModeFullLDR, "FullLDR", false },
				{ basisu::astc_ldr::cRandomASTCModeXUASTCLDR, "XUASTCLDR", true }
			};
			const uint64_t samples_per_size = g_opts.full() ? 96ULL : 48ULL;
			for (uint32_t mi = 0; (mi < 2u) && (!case_failed()); mi++)
			{
#if !BASISD_SUPPORT_XUASTC
				if (s_modes[mi].needs_xuastc)
					continue;
#endif
				uint64_t solid_cnt = 0, multi_part_cnt = 0, dual_plane_cnt = 0, diff_seed_cnt = 0;
				basisu::astc_ldr::random_log_astc_block_params p;
				p.m_mode = s_modes[mi].mode;

				for (uint32_t si = 0; (si < 14u) && (!case_failed()); si++)
				{
					const uint32_t bw = s_astc_sizes[si][0], bh = s_astc_sizes[si][1];
					basisu::astc_ldr::random_astc_block_sampler s1, s2;
					if (!s1.init(bw, bh, p) || !s2.init(bw, bh, p) || (s1.get_num_ldr_strata() == 0u))
					{
						case_fail("util/random_astc_gen: sampler.init(%s, %ux%u) failed", s_modes[mi].name, bw, bh);
						break;
					}
					const uint64_t seedA = 0xA57C0001ULL + (uint64_t)si * 7919ULL + (uint64_t)mi * 104729ULL;
					const uint64_t seedB = seedA ^ 0x9E3779B97F4A7C15ULL;
					uint8_t rgba[12 * 12 * 4];

					for (uint64_t idx = 0; (idx < samples_per_size) && (!case_failed()); idx++)
					{
						astc_helpers::log_astc_block log1, log2, unpacked;
						astc_helpers::astc_block phys1, phys2;
						if (!s1.generate_packed(idx, seedA, log1, phys1) || !s2.generate_packed(idx, seedA, log2, phys2))
						{
							case_fail("util/random_astc_gen: generate_packed(%s, %ux%u, %llu) failed", s_modes[mi].name, bw, bh, (unsigned long long)idx);
							break;
						}
						if ((memcmp(&phys1, &phys2, sizeof(phys1)) != 0) ||
							(log1.m_solid_color_flag_ldr != log2.m_solid_color_flag_ldr) ||
							(log1.m_num_partitions != log2.m_num_partitions) ||
							(log1.m_dual_plane != log2.m_dual_plane) ||
							(log1.m_grid_width != log2.m_grid_width) ||
							(log1.m_grid_height != log2.m_grid_height) ||
							(log1.m_partition_id != log2.m_partition_id))
						{
							case_fail("util/random_astc_gen: non-deterministic output for (%s, %ux%u, %llu)", s_modes[mi].name, bw, bh, (unsigned long long)idx);
							break;
						}
						if (!astc_helpers::unpack_block(&phys1, unpacked, bw, bh) || unpacked.m_error_flag || unpacked.m_solid_color_flag_hdr)
						{
							case_fail("util/random_astc_gen: unpack_block failed for (%s, %ux%u, %llu)", s_modes[mi].name, bw, bh, (unsigned long long)idx);
							break;
						}
						if ((s_modes[mi].mode == basisu::astc_ldr::cRandomASTCModeXUASTCLDR) && !astc_helpers::is_block_xuastc_ldr(unpacked))
						{
							case_fail("util/random_astc_gen: XUASTCLDR block failed is_block_xuastc_ldr (%ux%u, %llu)", bw, bh, (unsigned long long)idx);
							break;
						}
						if (!astc_helpers::decode_block(unpacked, rgba, bw, bh, astc_helpers::cDecodeModeSRGB8))
						{
							case_fail("util/random_astc_gen: decode_block failed for (%s, %ux%u, %llu)", s_modes[mi].name, bw, bh, (unsigned long long)idx);
							break;
						}
						if (unpacked.m_solid_color_flag_ldr) solid_cnt++;
						if (!unpacked.m_solid_color_flag_ldr && (unpacked.m_num_partitions >= 2u)) multi_part_cnt++;
						if (!unpacked.m_solid_color_flag_ldr && unpacked.m_dual_plane) dual_plane_cnt++;

						if (idx == 0u)
						{
							astc_helpers::log_astc_block logB;
							astc_helpers::astc_block physB;
							if (!s1.generate_packed(idx, seedB, logB, physB))
							{
								case_fail("util/random_astc_gen: generate_packed(%s, %ux%u, seedB) failed", s_modes[mi].name, bw, bh);
								break;
							}
							if (memcmp(&phys1, &physB, sizeof(phys1)) != 0)
								diff_seed_cnt++;
						}
					}
				}
				if (!case_failed() && ((solid_cnt == 0u) || (multi_part_cnt == 0u) || (dual_plane_cnt == 0u) || (diff_seed_cnt == 0u)))
				{
					case_fail("util/random_astc_gen (%s): missing expected strata/variance (solid=%llu multi_part=%llu dual_plane=%llu diff_seed=%llu)",
						s_modes[mi].name, (unsigned long long)solid_cnt, (unsigned long long)multi_part_cnt,
						(unsigned long long)dual_plane_cnt, (unsigned long long)diff_seed_cnt);
				}
				vlog("  util/random_astc_gen (%s): solid=%llu multi_part=%llu dual_plane=%llu\n",
					s_modes[mi].name, (unsigned long long)solid_cnt, (unsigned long long)multi_part_cnt, (unsigned long long)dual_plane_cnt);
			}
			case_end();
		}

		// util/xuastc_sharpen_smoke: minimal fast non-crash/sanitizer smoke test for linear-luminance Gaussian unsharp mask.
		if (case_begin("util/xuastc_sharpen_smoke"))
		{
#if BASISD_SUPPORT_XUASTC
			basisu::image img(32u, 32u);
			for (uint32_t y = 0; y < 32u; y++)
				for (uint32_t x = 0; x < 32u; x++)
				{
					const uint8_t edge = (((x >> 2) ^ (y >> 2)) & 1u) ? 210u : 45u;
					img(x, y).set(edge, (uint8_t)(x * 8u), (uint8_t)(y * 8u), 255u);
				}
			basisu::job_pool jp(1);
			basisu::basis_compressor_params cp;
			cp.set_format_mode_and_quality_effort(basis_tex_format::cXUASTC_LDR_4x4, 100, 0);
			cp.m_xuastc_ldr_sharpen_mode = (int)basisu::xuastc_ldr_sharpen_mode::cAllBlockSizes;
			cp.m_xuastc_ldr_sharpen_amount = 1.5f;
			cp.m_xuastc_ldr_sharpen_sigma = 1.25f;
			cp.m_create_ktx2_file = true;
			cp.m_status_output = false;
			cp.m_multithreading = false;
			cp.m_pJob_pool = &jp;
			cp.m_source_images.push_back(img);
			basisu::basis_compressor comp;
			if (!comp.init(cp) || (comp.process() != basisu::basis_compressor::cECSuccess))
				case_fail("util/xuastc_sharpen_smoke: XUASTC LDR encode with unsharp mask failed");
			else
			{
				const basisu::uint8_vec& ktx2 = comp.get_output_ktx2_file();
				basist::ktx2_transcoder kt;
				std::vector<uint8_t> rgba(32u * 32u * 4u, 0xA5);
				if (ktx2.empty() || !kt.init(ktx2.data(), ktx2.size_u32()) || !kt.start_transcoding() ||
					!kt.transcode_image_level(0, 0, 0, rgba.data(), 32u * 32u, transcoder_texture_format::cTFRGBA32))
					case_fail("util/xuastc_sharpen_smoke: KTX2 output failed to transcode cleanly");
			}
#else
			case_skip("BASISD_SUPPORT_XUASTC=0");
#endif
			case_end();
		}

		// util/zstd_dctx_reuse: verify linked Zstd version (>= 1.4.0), ZSTD_DCtx reuse across empty/small/medium/corrupt/skippable
		// frames, and ST vs MT parity on a striped XUASTC LDR Full Zstd level with mixed <2048 and >=2048 side streams.
		if (case_begin("util/zstd_dctx_reuse"))
		{
			const unsigned zver = ZSTD_versionNumber();
			if (zver < 10400u)
				case_fail("util/zstd_dctx_reuse: ZSTD_versionNumber()=%u < 10400", zver);

			ZSTD_DCtx* pDCtx = ZSTD_createDCtx();
			if (!pDCtx)
			{
				case_fail("util/zstd_dctx_reuse: ZSTD_createDCtx() returned nullptr");
			}
			else
			{
				auto compress_vec = [](const std::vector<uint8_t>& src, std::vector<uint8_t>& dst) -> bool {
					dst.resize(ZSTD_compressBound(src.size()));
					uint8_t dummy = 0;
					const size_t r = ZSTD_compress(dst.data(), dst.size(), src.empty() ? &dummy : src.data(), src.size(), 3);
					if (ZSTD_isError(r))
						return false;
					dst.resize(r);
					return true;
				};

				std::vector<uint8_t> empty_src, small_src(137), med_src(5000);
				for (size_t i = 0; i < small_src.size(); i++)
					small_src[i] = (uint8_t)((i * 37u + 11u) & 0xFFu);
				for (size_t i = 0; i < med_src.size(); i++)
					med_src[i] = (uint8_t)(((i >> 2) ^ (i * 13u)) & 0xFFu);

				std::vector<uint8_t> empty_comp, small_comp, med_comp;
				if (!compress_vec(empty_src, empty_comp) || !compress_vec(small_src, small_comp) || !compress_vec(med_src, med_comp))
				{
					case_fail("util/zstd_dctx_reuse: ZSTD_compress failed");
				}
				else
				{
					// 1. 0-byte empty frame with non-null dummy dst
					uint8_t dummy = 0x5A;
					const size_t r0 = ZSTD_decompressDCtx(pDCtx, &dummy, 0, empty_comp.data(), empty_comp.size());
					if (ZSTD_isError(r0) || (r0 != 0) || (dummy != 0x5A))
						case_fail("util/zstd_dctx_reuse: empty frame decode failed (r=%zu, dummy=0x%02X)", r0, (unsigned)dummy);

					// 2. Small frame
					std::vector<uint8_t> out(small_src.size(), 0xA5);
					const size_t r1 = ZSTD_decompressDCtx(pDCtx, out.data(), out.size(), small_comp.data(), small_comp.size());
					if (ZSTD_isError(r1) || (r1 != small_src.size()) || (out != small_src))
						case_fail("util/zstd_dctx_reuse: small frame decode mismatch");

					// 3. Corrupt/truncated frame must fail cleanly
					std::vector<uint8_t> bad = med_comp;
					bad.resize(bad.size() / 2);
					if (bad.size() > 6)
						bad[bad.size() - 3] ^= 0xFFu;
					std::vector<uint8_t> out_med(med_src.size(), 0xA5);
					const size_t r_bad = ZSTD_decompressDCtx(pDCtx, out_med.data(), out_med.size(), bad.data(), bad.size());
					if (!ZSTD_isError(r_bad))
						case_fail("util/zstd_dctx_reuse: corrupt frame unexpectedly succeeded");

					// 4. Immediate reuse of same DCtx after error must decode valid medium frame cleanly
					std::fill(out_med.begin(), out_med.end(), (uint8_t)0xA5);
					const size_t r2 = ZSTD_decompressDCtx(pDCtx, out_med.data(), out_med.size(), med_comp.data(), med_comp.size());
					if (ZSTD_isError(r2) || (r2 != med_src.size()) || (out_med != med_src))
						case_fail("util/zstd_dctx_reuse: post-error reuse decode failed");

					// 5. Skippable frame (magic 0x184D2A50, payload size 0) with 0-byte dst followed by valid frame
					const uint8_t skip_frame[8] = { 0x50, 0x2A, 0x4D, 0x18, 0x00, 0x00, 0x00, 0x00 };
					const size_t r_skip = ZSTD_decompressDCtx(pDCtx, &dummy, 0, skip_frame, sizeof(skip_frame));
					if (ZSTD_isError(r_skip) || (r_skip != 0) || (dummy != 0x5A))
						case_fail("util/zstd_dctx_reuse: skippable frame decode failed (r=%zu, dummy=0x%02X)", r_skip, (unsigned)dummy);

					std::fill(out.begin(), out.end(), (uint8_t)0xA5);
					const size_t r3 = ZSTD_decompressDCtx(pDCtx, out.data(), out.size(), small_comp.data(), small_comp.size());
					if (ZSTD_isError(r3) || (r3 != small_src.size()) || (out != small_src))
						case_fail("util/zstd_dctx_reuse: post-skippable reuse decode failed");
				}
				(void)ZSTD_freeDCtx(pDCtx);
			}

#if BASISD_SUPPORT_XUASTC
			// 6. Striped XUASTC LDR Full Zstd (256x256 4x4, 4 stripes -> mixed <2048 and >=2048 side streams): ST == MT parity
			basisu::image img(256u, 256u);
			for (uint32_t y = 0; y < 256u; y++)
				for (uint32_t x = 0; x < 256u; x++)
					img(x, y).set((uint8_t)((x * 3u + y) & 0xFFu), (uint8_t)((y * 5u ^ x) & 0xFFu), (uint8_t)(((x ^ y) * 7u) & 0xFFu), 255u);

			basisu::job_pool jp(4);
			basisu::basis_compressor_params cp;
			cp.set_format_mode_and_quality_effort(basis_tex_format::cXUASTC_LDR_4x4, 75, 0);
			cp.m_xuastc_ldr_syntax = (int)basist::astc_ldr_t::xuastc_ldr_syntax::cFullZStd;
			cp.m_xuastc_ldr_force_stripes = 4;
			cp.m_create_ktx2_file = true;
			cp.m_status_output = false;
			cp.m_multithreading = true;
			cp.m_pJob_pool = &jp;
			cp.m_source_images.push_back(img);
			basisu::basis_compressor comp;
			if (!comp.init(cp) || (comp.process() != basisu::basis_compressor::cECSuccess))
			{
				case_fail("util/zstd_dctx_reuse: striped XUASTC encode failed");
			}
			else
			{
				const basisu::uint8_vec& ktx2 = comp.get_output_ktx2_file();
				basist::ktx2_transcoder kt;
				const uint32_t total_blocks = (256u / 4u) * (256u / 4u);
				std::vector<uint8_t> st_out(total_blocks * 16u, 0xA5), mt_out(total_blocks * 16u, 0x5A);
				counting_pool pool_adapter(jp);
				if (ktx2.empty() || !kt.init(ktx2.data(), ktx2.size_u32()) || !kt.start_transcoding())
				{
					case_fail("util/zstd_dctx_reuse: striped XUASTC init failed");
				}
				else
				{
					// Verify the striped level genuinely contains both small (<2048 B) and big (>=2048 B) Zstd side streams.
					{
						const auto& lvls = kt.get_level_index();
						const uint64_t lvl_ofs = lvls.empty() ? 0u : lvls[0].m_byte_offset.get_uint64();
						const uint64_t lvl_len64 = lvls.empty() ? 0u : lvls[0].m_byte_length.get_uint64();
						constexpr uint32_t kNumSideSections = basist::astc_ldr_t::XUASTC_LDR_FULL_ZSTD_NUM_SIDE_SECTIONS;
						if (lvls.empty() || (lvl_ofs + lvl_len64 > ktx2.size()) || (lvl_len64 < 3u + kNumSideSections * 4u))
						{
							case_fail("util/zstd_dctx_reuse: invalid striped XUASTC KTX2 level index");
						}
						else
						{
							const uint8_t* pLvl = ktx2.data() + (size_t)lvl_ofs;
							const size_t lvl_len = (size_t)lvl_len64;
							auto rd32 = [](const uint8_t* p) -> uint32_t {
								return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
							};
							size_t total_sides = 0;
							for (uint32_t k = 0; k < kNumSideSections; k++)
								total_sides += rd32(pLvl + 3u + k * 4u);
							bool has_small = false, has_big = false;
							if ((pLvl[0] == basist::astc_ldr_t::XUASTC_LDR_STRIPED_ZSTD_SYNTAX) && (total_sides <= lvl_len))
							{
								size_t cur_ofs = lvl_len - total_sides;
								for (uint32_t k = 0; k < kNumSideSections; k++)
								{
									const uint32_t slen = rd32(pLvl + 3u + k * 4u);
									if ((k != 14u) && (slen > 0u))
									{
										const unsigned long long fcs = ZSTD_getFrameContentSize(pLvl + cur_ofs, slen);
										if ((fcs != ZSTD_CONTENTSIZE_ERROR) && (fcs != ZSTD_CONTENTSIZE_UNKNOWN))
										{
											if ((fcs > 0u) && (fcs < 2048u)) has_small = true;
											if (fcs >= 2048u) has_big = true;
										}
									}
									cur_ofs += slen;
								}
							}
							if (!has_small || !has_big)
								case_fail("util/zstd_dctx_reuse: striped XUASTC fixture is not mixed (<2048=%d, >=2048=%d)", (int)has_small, (int)has_big);
						}
					}

					basist::transcoder_job_pool* pPrev_pool = basist::basisu_transcoder_get_job_pool();
					basist::basisu_transcoder_set_job_pool(&pool_adapter);

					pool_adapter.m_tasks.store(0);
					if (!kt.transcode_image_level(0, 0, 0, st_out.data(), total_blocks, transcoder_texture_format::cTFASTC_4x4_RGBA, 0))
						case_fail("util/zstd_dctx_reuse: ST transcode failed");
					else if (pool_adapter.m_tasks.load() != 0)
						case_fail("util/zstd_dctx_reuse: ST transcode unexpectedly queued %llu tasks", (unsigned long long)pool_adapter.m_tasks.load());

					pool_adapter.m_tasks.store(0);
					const bool mt_ok = kt.transcode_image_level(0, 0, 0, mt_out.data(), total_blocks, transcoder_texture_format::cTFASTC_4x4_RGBA, basist::cDecodeFlagsAllowJobPool);
					const uint64_t mt_tasks = pool_adapter.m_tasks.load();
					basist::basisu_transcoder_set_job_pool(pPrev_pool);

					if (!mt_ok)
						case_fail("util/zstd_dctx_reuse: MT transcode failed");
					else if (st_out != mt_out)
						case_fail("util/zstd_dctx_reuse: ST vs MT striped XUASTC output mismatch");
					else if (mt_tasks < 4u)
						case_fail("util/zstd_dctx_reuse: MT transcode queued too few tasks (%llu)", (unsigned long long)mt_tasks);
#if (BASISU_XUASTC_LDR_MIN_PARALLEL_ZSTD_FRAME_BYTES) <= 2048
					else if (mt_tasks <= 4u)
						case_fail("util/zstd_dctx_reuse: expected parallel Zstd phase tasks in addition to 4 stripes (got %llu)", (unsigned long long)mt_tasks);
#endif
				}

				// 7. XUBC7 (128x128): exercises serial zstd_dctx_guard across small Zstd blobs, ST == MT parity, and deterministic corrupt rejection
				basisu::image ximg(128u, 128u);
				for (uint32_t y = 0; y < 128u; y++)
					for (uint32_t x = 0; x < 128u; x++)
						ximg(x, y).set((uint8_t)((x * 5u + y * 3u) & 0xFFu), (uint8_t)((y * 7u ^ x) & 0xFFu), (uint8_t)(((x + y) * 11u) & 0xFFu), 255u);
				basisu::basis_compressor_params xcp;
				xcp.set_format_mode_and_quality_effort(basis_tex_format::cXUBC7, 75, 0);
				xcp.m_create_ktx2_file = true;
				xcp.m_status_output = false;
				xcp.m_multithreading = true;
				xcp.m_pJob_pool = &jp;
				xcp.m_source_images.push_back(ximg);
				basisu::basis_compressor xcomp;
				if (!xcomp.init(xcp) || (xcomp.process() != basisu::basis_compressor::cECSuccess))
				{
					case_fail("util/zstd_dctx_reuse: XUBC7 encode failed");
				}
				else
				{
					const basisu::uint8_vec& xktx2 = xcomp.get_output_ktx2_file();
					basist::ktx2_transcoder xkt;
					const uint32_t xblocks = (128u / 4u) * (128u / 4u);
					std::vector<uint8_t> xst(xblocks * 16u, 0xA5), xmt(xblocks * 16u, 0x5A);
					if (xktx2.empty() || !xkt.init(xktx2.data(), xktx2.size_u32()) || !xkt.start_transcoding())
					{
						case_fail("util/zstd_dctx_reuse: XUBC7 init failed");
					}
					else
					{
						if (!xkt.transcode_image_level(0, 0, 0, xst.data(), xblocks, transcoder_texture_format::cTFBC7_RGBA, 0))
							case_fail("util/zstd_dctx_reuse: XUBC7 ST transcode failed");

						basist::transcoder_job_pool* pPrev_pool = basist::basisu_transcoder_get_job_pool();
						basist::basisu_transcoder_set_job_pool(&pool_adapter);
						const bool xmt_ok = xkt.transcode_image_level(0, 0, 0, xmt.data(), xblocks, transcoder_texture_format::cTFBC7_RGBA, basist::cDecodeFlagsAllowJobPool);
						basist::basisu_transcoder_set_job_pool(pPrev_pool);

						if (!xmt_ok || (xst != xmt))
							case_fail("util/zstd_dctx_reuse: XUBC7 MT transcode failed or mismatched ST");

						// Deterministically corrupt the XUBC7 level header/payload bytes (keeping KTX2 header intact so init/start_transcoding must succeed)
						const auto& xlvls = xkt.get_level_index();
						const uint64_t xlvl_ofs = xlvls.empty() ? 0u : xlvls[0].m_byte_offset.get_uint64();
						if (xlvls.empty() || (xlvl_ofs + 16u > xktx2.size()))
						{
							case_fail("util/zstd_dctx_reuse: invalid XUBC7 level index");
						}
						else
						{
							basisu::uint8_vec xbad = xktx2;
							memset(xbad.data() + (size_t)xlvl_ofs, 0xFF, 16u);
							basist::ktx2_transcoder xkt_bad;
							if (!xkt_bad.init(xbad.data(), xbad.size_u32()) || !xkt_bad.start_transcoding())
							{
								case_fail("util/zstd_dctx_reuse: corrupt XUBC7 unexpectedly failed KTX2 init/start");
							}
							else
							{
								if (xkt_bad.transcode_image_level(0, 0, 0, xst.data(), xblocks, transcoder_texture_format::cTFBC7_RGBA, 0))
									case_fail("util/zstd_dctx_reuse: corrupt XUBC7 ST unexpectedly succeeded");
								basist::transcoder_job_pool* pPrev2 = basist::basisu_transcoder_get_job_pool();
								basist::basisu_transcoder_set_job_pool(&pool_adapter);
								const bool bad_mt = xkt_bad.transcode_image_level(0, 0, 0, xmt.data(), xblocks, transcoder_texture_format::cTFBC7_RGBA, basist::cDecodeFlagsAllowJobPool);
								basist::basisu_transcoder_set_job_pool(pPrev2);
								if (bad_mt)
									case_fail("util/zstd_dctx_reuse: corrupt XUBC7 MT unexpectedly succeeded");
							}
						}
					}
				}

				// 8. XUBC7 (512x512 smooth wave gradient, q=100): exercises >=32768 B parallel Zstd blobs + ST == MT parity + counting_pool task proof
				{
					basisu::image xbig(512u, 512u);
					for (uint32_t y = 0; y < 512u; y++)
					{
						for (uint32_t x = 0; x < 512u; x++)
						{
							const float fx = (float)x * 0.04f, fy = (float)y * 0.035f;
							const uint32_t r = (uint32_t)(127.5f + 100.0f * sinf(fx) * cosf(fy * 0.7f) + 20.0f * sinf(fx * 3.1f + fy));
							const uint32_t g = (uint32_t)(127.5f + 95.0f * cosf(fx * 0.8f + fy * 0.5f) + 25.0f * cosf(fy * 2.7f));
							const uint32_t b = (uint32_t)(127.5f + 90.0f * sinf(fx * 0.6f - fy * 0.9f) + 25.0f * sinf(fx * 2.3f - fy * 1.9f));
							xbig(x, y).set((uint8_t)basisu::clamp<int>((int)r, 0, 255), (uint8_t)basisu::clamp<int>((int)g, 0, 255), (uint8_t)basisu::clamp<int>((int)b, 0, 255), 255u);
						}
					}
					basisu::basis_compressor_params xbcp;
					xbcp.set_format_mode_and_quality_effort(basis_tex_format::cXUBC7, 100, 0);
					xbcp.m_create_ktx2_file = true;
					xbcp.m_status_output = false;
					xbcp.m_multithreading = true;
					xbcp.m_pJob_pool = &jp;
					xbcp.m_source_images.push_back(xbig);
					basisu::basis_compressor xbcomp;
					if (!xbcomp.init(xbcp) || (xbcomp.process() != basisu::basis_compressor::cECSuccess))
					{
						case_fail("util/zstd_dctx_reuse: large XUBC7 encode failed");
					}
					else
					{
						const basisu::uint8_vec& xbktx2 = xbcomp.get_output_ktx2_file();
						basist::ktx2_transcoder xbkt;
						const uint32_t xbblocks = (512u / 4u) * (512u / 4u);
						std::vector<uint8_t> xbst(xbblocks * 16u, 0xA5), xbmt(xbblocks * 16u, 0x5A);
						if (xbktx2.empty() || !xbkt.init(xbktx2.data(), xbktx2.size_u32()) || !xbkt.start_transcoding())
						{
							case_fail("util/zstd_dctx_reuse: large XUBC7 init failed");
						}
						else
						{
							basist::transcoder_job_pool* pPrev_pool = basist::basisu_transcoder_get_job_pool();
							basist::basisu_transcoder_set_job_pool(&pool_adapter);

							pool_adapter.m_tasks.store(0);
							if (!xbkt.transcode_image_level(0, 0, 0, xbst.data(), xbblocks, transcoder_texture_format::cTFBC7_RGBA, 0))
								case_fail("util/zstd_dctx_reuse: large XUBC7 ST transcode failed");
							else if (pool_adapter.m_tasks.load() != 0)
								case_fail("util/zstd_dctx_reuse: large XUBC7 ST unexpectedly queued %llu tasks", (unsigned long long)pool_adapter.m_tasks.load());

							pool_adapter.m_tasks.store(0);
							const bool xbmt_ok = xbkt.transcode_image_level(0, 0, 0, xbmt.data(), xbblocks, transcoder_texture_format::cTFBC7_RGBA, basist::cDecodeFlagsAllowJobPool);
							const uint64_t xbmt_tasks = pool_adapter.m_tasks.load();
							basist::basisu_transcoder_set_job_pool(pPrev_pool);

							if (!xbmt_ok || (xbst != xbmt))
								case_fail("util/zstd_dctx_reuse: large XUBC7 MT failed or mismatched ST");
#if (BASISU_XUBC7_MIN_PARALLEL_ZSTD_BLOB_BYTES) <= 32768
							else
							{
								const uint32_t xb_stripes = xbkt.get_image_level_num_stripes(0, 0, 0);
								if (xb_stripes < 2u)
									case_fail("util/zstd_dctx_reuse: large XUBC7 unexpectedly had %u stripes", xb_stripes);
								else if (xbmt_tasks <= xb_stripes)
									case_fail("util/zstd_dctx_reuse: expected parallel XUBC7 Zstd tasks in addition to %u stripes (got %llu)", xb_stripes, (unsigned long long)xbmt_tasks);
							}
#endif
						}
					}
				}
			}
#endif
			case_end();
		}

#if BASISD_SUPPORT_XUASTC
		if (case_begin("util/xuastc_side_arena"))
		{
			using namespace basist::astc_ldr_t;

			// Helper: read/write little-endian u32 in a byte buffer
			auto read_u32 = [](const std::vector<uint8_t>& b, size_t ofs) -> uint32_t {
				return (uint32_t)b[ofs] | ((uint32_t)b[ofs + 1] << 8) | ((uint32_t)b[ofs + 2] << 16) | ((uint32_t)b[ofs + 3] << 24);
			};
			auto write_u32 = [](std::vector<uint8_t>& b, size_t ofs, uint32_t v) {
				b[ofs] = (uint8_t)(v & 0xFFu);
				b[ofs + 1] = (uint8_t)((v >> 8) & 0xFFu);
				b[ofs + 2] = (uint8_t)((v >> 16) & 0xFFu);
				b[ofs + 3] = (uint8_t)((v >> 24) & 0xFFu);
			};

			// Helper: decode a raw XUASTC LDR level blob (ST or MT via global job pool) and capture logical ASTC blocks
			struct block_capture
			{
				uint32_t m_nbx = 0, m_nby = 0;
				std::vector<astc_helpers::log_astc_block> m_blocks;
			};
			auto init_cb = [](uint32_t nbx, uint32_t nby, uint32_t, uint32_t, bool, float, bool, uint32_t, void* pData) -> bool {
				block_capture* pCap = (block_capture*)pData;
				pCap->m_nbx = nbx;
				pCap->m_nby = nby;
				pCap->m_blocks.assign((size_t)nbx * nby, astc_helpers::log_astc_block{});
				return true;
			};
			auto block_cb = [](uint32_t bx, uint32_t by, const astc_helpers::log_astc_block& blk, uint32_t, uint32_t, void* pData) -> bool {
				block_capture* pCap = (block_capture*)pData;
				if ((bx >= pCap->m_nbx) || (by >= pCap->m_nby))
					return false;
				pCap->m_blocks[(size_t)by * pCap->m_nbx + bx] = blk;
				return true;
			};
			auto decode_blob = [&](const std::vector<uint8_t>& blob, bool allow_parallel, block_capture& cap) -> bool {
				cap = block_capture{};
				uint32_t bw = 0, bh = 0, w = 0, h = 0;
				bool has_alpha = false, srgb = false;
				return xuastc_ldr_decompress_image_allow_parallel(
					blob.data(), blob.size(), bw, bh, w, h, has_alpha, srgb, false,
					init_cb, &cap, block_cb, &cap, allow_parallel);
			};
			auto blocks_equal = [](const block_capture& a, const block_capture& b) -> bool {
				return (a.m_nbx == b.m_nbx) && (a.m_nby == b.m_nby) && (a.m_blocks.size() == b.m_blocks.size()) &&
					(a.m_blocks.empty() || (memcmp(a.m_blocks.data(), b.m_blocks.data(), a.m_blocks.size() * sizeof(astc_helpers::log_astc_block)) == 0));
			};

			// Helper: encode an image to an XUASTC LDR level-0 raw blob via .basis
			basisu::job_pool jp(4);
			basisu::transcoder_job_pool_adapter pool_adapter(jp);
			auto encode_level = [&](const basisu::image& img, xuastc_ldr_syntax syntax, uint32_t force_stripes, bool legacy_compat, int quality, std::vector<uint8_t>& out_blob) -> bool {
				basisu::basis_compressor_params cp;
				cp.set_format_mode_and_quality_effort(basis_tex_format::cXUASTC_LDR_4x4, quality, 0);
				cp.m_xuastc_ldr_syntax = (int)syntax;
				if (legacy_compat)
				{
					cp.m_xuastc_ldr_max_stripes = 0;
					cp.m_xuastc_ldr_model_priming = false;
				}
				else
				{
					cp.m_xuastc_ldr_force_stripes = force_stripes;
				}
				cp.m_create_ktx2_file = false;
				cp.m_status_output = false;
				cp.m_multithreading = true;
				cp.m_pJob_pool = &jp;
				cp.m_source_images.push_back(img);
				basisu::basis_compressor comp;
				if (!comp.init(cp) || (comp.process() != basisu::basis_compressor::cECSuccess))
					return false;
				const basisu::uint8_vec& bf = comp.get_output_basis_file();
				basist::basisu_transcoder dec;
				basist::basisu_image_level_info li;
				if (bf.empty() || !dec.get_image_level_info(bf.data(), bf.size_u32(), li, 0, 0))
					return false;
				if (((uint64_t)li.m_rgb_file_ofs + li.m_rgb_file_len) > bf.size())
					return false;
				out_blob.assign(bf.data() + li.m_rgb_file_ofs, bf.data() + li.m_rgb_file_ofs + li.m_rgb_file_len);
				return true;
			};

			// Helper: splice side section k in legacy hybrid (1), legacy full Zstd (2), striped hybrid (4), or striped full Zstd (5)
			auto splice_side_section = [&](const std::vector<uint8_t>& src, uint32_t target_k, const std::vector<uint8_t>& payload, std::vector<uint8_t>& dst) -> bool {
				if (src.empty())
					return false;
				const uint8_t syn = src[0];
				if ((syn == (uint8_t)xuastc_ldr_syntax::cHybridArithZStd) || (syn == (uint8_t)xuastc_ldr_syntax::cFullZStd))
				{
					const uint32_t num_side = (syn == (uint8_t)xuastc_ldr_syntax::cHybridArithZStd) ? XUASTC_LDR_HYBRID_NUM_SIDE_SECTIONS : XUASTC_LDR_FULL_ZSTD_NUM_SIDE_SECTIONS;
					const size_t hdr_size = (syn == (uint8_t)xuastc_ldr_syntax::cHybridArithZStd) ? sizeof(xuastc_ldr_arith_header) : sizeof(xuastc_ldr_full_zstd_header);
					if ((target_k >= num_side) || (src.size() < hdr_size))
						return false;
					size_t pos = hdr_size + read_u32(src, 1);
					for (uint32_t k = 0; k < target_k; k++)
						pos += read_u32(src, 1 + 4 * (1 + k));
					const uint32_t old_len = read_u32(src, 1 + 4 * (1 + target_k));
					if ((pos + old_len) > src.size())
						return false;
					dst.clear();
					dst.insert(dst.end(), src.begin(), src.begin() + pos);
					dst.insert(dst.end(), payload.begin(), payload.end());
					dst.insert(dst.end(), src.begin() + pos + old_len, src.end());
					write_u32(dst, 1 + 4 * (1 + target_k), (uint32_t)payload.size());
					return true;
				}
				if ((syn == XUASTC_LDR_STRIPED_HYBRID_SYNTAX) || (syn == XUASTC_LDR_STRIPED_ZSTD_SYNTAX))
				{
					const bool is_zstd = (syn == XUASTC_LDR_STRIPED_ZSTD_SYNTAX);
					const size_t hdr_bytes = is_zstd ? 3u : 4u;
					const uint32_t num_side = is_zstd ? XUASTC_LDR_FULL_ZSTD_NUM_SIDE_SECTIONS : XUASTC_LDR_HYBRID_NUM_SIDE_SECTIONS;
					if ((target_k >= num_side) || (src.size() < hdr_bytes + num_side * 4u))
						return false;
					const uint32_t num_stripes = src[2];
					if (num_stripes < 2)
						return false;
					const size_t side_lens_ofs = hdr_bytes;
					uint32_t side_len[XUASTC_LDR_STRIPED_MAX_SIDE_SECTIONS];
					for (uint32_t k = 0; k < num_side; k++)
						side_len[k] = read_u32(src, side_lens_ofs + k * 4u);
					const size_t stripe_tbl_ofs = side_lens_ofs + num_side * 4u;
					size_t total_primary = 0;
					for (uint32_t s = 0; s < num_stripes; s++)
						total_primary += read_u32(src, stripe_tbl_ofs + s * sizeof(xuastc_ldr_stripe_desc));
					const size_t ofs_tbl_start = stripe_tbl_ofs + num_stripes * sizeof(xuastc_ldr_stripe_desc);
					size_t total_sides = 0;
					for (uint32_t k = 0; k < num_side; k++)
						total_sides += side_len[k];
					const size_t primary_start = src.size() - total_sides - total_primary;
					const size_t side_data_start = src.size() - total_sides;
					if ((primary_start < ofs_tbl_start) || (side_data_start > src.size()))
						return false;
					size_t target_ofs = side_data_start;
					for (uint32_t k = 0; k < target_k; k++)
						target_ofs += side_len[k];

					// Build updated offset table: syntax 4 has fixed u32 offsets (unchanged when splicing 0-byte output);
					// syntax 5 has varint counts only for non-empty side sections (insert 0x00 per stripe when turning empty -> non-empty).
					std::vector<uint8_t> new_ofs_tbl;
					if (!is_zstd || (side_len[target_k] != 0) || payload.empty())
					{
						if (is_zstd && (side_len[target_k] != 0) && payload.empty())
							return false; // not needed by tests
						new_ofs_tbl.assign(src.begin() + ofs_tbl_start, src.begin() + primary_start);
					}
					else
					{
						size_t p = ofs_tbl_start;
						for (uint32_t s = 0; s < (num_stripes - 1); s++)
						{
							for (uint32_t k = 0; k < num_side; k++)
							{
								if (k == target_k)
								{
									new_ofs_tbl.push_back(0x00u); // 0 bytes for this stripe
									continue;
								}
								if (!side_len[k])
									continue;
								for (uint32_t b = 0; b < 5; b++)
								{
									if (p >= primary_start)
										return false;
									const uint8_t byte = src[p++];
									new_ofs_tbl.push_back(byte);
									if ((byte & 0x80u) == 0)
										break;
								}
							}
						}
						if (p != primary_start)
							return false;
					}

					dst.clear();
					dst.insert(dst.end(), src.begin(), src.begin() + ofs_tbl_start);
					dst.insert(dst.end(), new_ofs_tbl.begin(), new_ofs_tbl.end());
					dst.insert(dst.end(), src.begin() + primary_start, src.begin() + target_ofs);
					dst.insert(dst.end(), payload.begin(), payload.end());
					dst.insert(dst.end(), src.begin() + target_ofs + side_len[target_k], src.end());
					write_u32(dst, side_lens_ofs + target_k * 4u, (uint32_t)payload.size());
					return true;
				}
				return false;
			};

			// Build standard & hostile Zstd test payloads
			uint8_t dummy_src = 0;
			std::vector<uint8_t> empty_zstd(ZSTD_compressBound(0));
			const size_t empty_zstd_len = ZSTD_compress(empty_zstd.data(), empty_zstd.size(), &dummy_src, 0, 1);
			if (ZSTD_isError(empty_zstd_len))
				case_fail("util/xuastc_side_arena: ZSTD_compress(0) failed");
			empty_zstd.resize(empty_zstd_len);

			const std::vector<uint8_t> skippable_0 = { 0x50, 0x2A, 0x4D, 0x18, 0x00, 0x00, 0x00, 0x00 };

			std::vector<uint8_t> sample_32(32, 0x3Cu);
			std::vector<uint8_t> nonempty_zstd(ZSTD_compressBound(sample_32.size()));
			const size_t nonempty_zstd_len = ZSTD_compress(nonempty_zstd.data(), nonempty_zstd.size(), sample_32.data(), sample_32.size(), 1);
			if (ZSTD_isError(nonempty_zstd_len))
				case_fail("util/xuastc_side_arena: ZSTD_compress(32) failed");
			nonempty_zstd.resize(nonempty_zstd_len);

			std::vector<uint8_t> skip_plus_nonempty = skippable_0;
			skip_plus_nonempty.insert(skip_plus_nonempty.end(), nonempty_zstd.begin(), nonempty_zstd.end());

			std::vector<uint8_t> empty_plus_nonempty = empty_zstd;
			empty_plus_nonempty.insert(empty_plus_nonempty.end(), nonempty_zstd.begin(), nonempty_zstd.end());

			std::vector<uint8_t> corrupt_zero = empty_zstd;
			if (!corrupt_zero.empty())
				corrupt_zero.back() ^= 0xFFu;

			// Valid RFC 8878 streaming Zstd frame with unknown content size (FHD=0x00, Window_Desc=0x00, last raw block size 0)
			const std::vector<uint8_t> unknown_fcs_frame = { 0x28, 0xB5, 0x2F, 0xFD, 0x00, 0x00, 0x01, 0x00, 0x00 };

			// Build a minimal RFC 8878 frame header declaring an arbitrary 64-bit Frame_Content_Size (Single_Segment=1, FCS_Field_Size=3 -> 8B FCS)
			auto make_fcs_hdr = [](uint64_t fcs) -> std::vector<uint8_t> {
				std::vector<uint8_t> v = { 0x28, 0xB5, 0x2F, 0xFD, 0xE0 };
				for (uint32_t i = 0; i < 8; i++)
					v.push_back((uint8_t)((fcs >> (i * 8u)) & 0xFFu));
				v.push_back(0x01); v.push_back(0x00); v.push_back(0x00);
				return v;
			};

			if ((ZSTD_getFrameContentSize(empty_zstd.data(), empty_zstd.size()) != 0) ||
				(ZSTD_getFrameContentSize(skippable_0.data(), skippable_0.size()) != 0) ||
				(ZSTD_getFrameContentSize(skip_plus_nonempty.data(), skip_plus_nonempty.size()) != 0) ||
				(ZSTD_getFrameContentSize(empty_plus_nonempty.data(), empty_plus_nonempty.size()) != 0) ||
				(ZSTD_getFrameContentSize(unknown_fcs_frame.data(), unknown_fcs_frame.size()) != ZSTD_CONTENTSIZE_UNKNOWN))
			{
				case_fail("util/xuastc_side_arena: ZSTD_getFrameContentSize precondition mismatch");
			}

			basist::transcoder_job_pool* const pPrev_pool = basist::basisu_transcoder_get_job_pool();
			basist::basisu_transcoder_set_job_pool(&pool_adapter);

			// (A) Solid-only hybrid (legacy syntax 1 + striped syntax 4): all 8 Zstd side sections empty (total_arena_bytes == 0)
			basisu::image solid_img(128u, 128u);
			solid_img.set_all(basisu::color_rgba(42, 128, 200, 255));
			std::vector<uint8_t> solid_leg_hyb, solid_str_hyb, solid_leg_zstd, solid_str_zstd;
			if (!encode_level(solid_img, xuastc_ldr_syntax::cHybridArithZStd, 1, true, 75, solid_leg_hyb) ||
				!encode_level(solid_img, xuastc_ldr_syntax::cHybridArithZStd, 4, false, 75, solid_str_hyb) ||
				!encode_level(solid_img, xuastc_ldr_syntax::cFullZStd, 1, true, 75, solid_leg_zstd) ||
				!encode_level(solid_img, xuastc_ldr_syntax::cFullZStd, 4, false, 75, solid_str_zstd))
			{
				case_fail("util/xuastc_side_arena: failed encoding solid test fixtures");
			}
			else
			{
				if ((solid_leg_hyb[0] != (uint8_t)xuastc_ldr_syntax::cHybridArithZStd) ||
					(solid_str_hyb[0] != XUASTC_LDR_STRIPED_HYBRID_SYNTAX) ||
					(solid_leg_zstd[0] != (uint8_t)xuastc_ldr_syntax::cFullZStd) ||
					(solid_str_zstd[0] != XUASTC_LDR_STRIPED_ZSTD_SYNTAX))
				{
					case_fail("util/xuastc_side_arena: unexpected syntax bytes (%u, %u, %u, %u)",
						solid_leg_hyb[0], solid_str_hyb[0], solid_leg_zstd[0], solid_str_zstd[0]);
				}

				// Verify solid hybrid really has 0-length Zstd side sections
				for (uint32_t k = 0; k < XUASTC_LDR_HYBRID_NUM_SIDE_SECTIONS; k++)
				{
					if (k == 4) continue; // sign is raw
					if ((read_u32(solid_leg_hyb, 1 + 4 * (1 + k)) != 0) || (read_u32(solid_str_hyb, 4 + 4 * k) != 0))
						case_fail("util/xuastc_side_arena: expected empty hybrid Zstd side %u on solid image", k);
				}

				// (B) 0-byte & hostile multi-frame Zstd side sections across all 4 container types (ST & MT)
				const std::pair<const char*, const std::vector<uint8_t>*> four_containers[4] = {
					{ "leg_hyb", &solid_leg_hyb },
					{ "str_hyb", &solid_str_hyb },
					{ "leg_zstd", &solid_leg_zstd },
					{ "str_zstd", &solid_str_zstd }
				};
				for (uint32_t ci = 0; ci < 4; ci++)
				{
					const char* label = four_containers[ci].first;
					const std::vector<uint8_t>& base = *four_containers[ci].second;
					const bool is_full_zstd = (ci >= 2);
					// Pick weight8 (k=8 for hybrid, k=18 for full Zstd) — empty on solid images
					const uint32_t target_k = is_full_zstd ? (XUASTC_LDR_FULL_ZSTD_NUM_SIDE_SECTIONS - 1u) : (XUASTC_LDR_HYBRID_NUM_SIDE_SECTIONS - 1u);

					block_capture ref_st, ref_mt;
					if (!decode_blob(base, false, ref_st) || !decode_blob(base, true, ref_mt) || !blocks_equal(ref_st, ref_mt))
						case_fail("util/xuastc_side_arena: %s baseline ST/MT decode failed", label);

					// 1 & 2: Valid 0-byte Zstd frame and valid 8-byte skippable-only frame -> must SUCCEED bit-identically
					const std::pair<const char*, const std::vector<uint8_t>*> valid_zeros[2] = {
						{ "empty_zstd", &empty_zstd },
						{ "skippable_0", &skippable_0 }
					};
					for (uint32_t vi = 0; vi < 2; vi++)
					{
						std::vector<uint8_t> mut;
						block_capture got_st, got_mt;
						if (!splice_side_section(base, target_k, *valid_zeros[vi].second, mut))
							case_fail("util/xuastc_side_arena: %s splice %s failed", label, valid_zeros[vi].first);
						else if (!decode_blob(mut, false, got_st) || !decode_blob(mut, true, got_mt) || !blocks_equal(ref_st, got_st) || !blocks_equal(ref_st, got_mt))
							case_fail("util/xuastc_side_arena: %s %s decode failed or mismatched", label, valid_zeros[vi].first);
					}

					// 3..6: Hostile frames (skippable+payload, 0-byte+payload, corrupt 0-byte, unknown FCS) -> must FAIL
					const std::pair<const char*, const std::vector<uint8_t>*> bad_frames[4] = {
						{ "skip_plus_nonempty", &skip_plus_nonempty },
						{ "empty_plus_nonempty", &empty_plus_nonempty },
						{ "corrupt_zero", &corrupt_zero },
						{ "unknown_fcs", &unknown_fcs_frame }
					};
					for (uint32_t bi = 0; bi < 4; bi++)
					{
						std::vector<uint8_t> mut;
						block_capture dummy_cap;
						if (!splice_side_section(base, target_k, *bad_frames[bi].second, mut))
							case_fail("util/xuastc_side_arena: %s splice %s failed", label, bad_frames[bi].first);
						else if (decode_blob(mut, false, dummy_cap) || decode_blob(mut, true, dummy_cap))
							case_fail("util/xuastc_side_arena: %s %s unexpectedly succeeded", label, bad_frames[bi].first);
					}
				}
			}

			// (C) 1-big + 1-small (plus 0-byte small section) MT partitioning on striped full Zstd
			// 192x64 alternating solid 4x4 blocks -> mode=768B (<2048 small), solid=2304B (>=2048 big), rest empty
			basisu::image alt_img(192u, 64u);
			for (uint32_t by = 0; by < 16u; by++)
			{
				for (uint32_t bx = 0; bx < 48u; bx++)
				{
					const basisu::color_rgba c = ((bx ^ by) & 1u) ? basisu::color_rgba(200, 40, 10, 255) : basisu::color_rgba(10, 90, 220, 255);
					for (uint32_t py = 0; py < 4u; py++)
						for (uint32_t px = 0; px < 4u; px++)
							alt_img(bx * 4u + px, by * 4u + py) = c;
				}
			}
			std::vector<uint8_t> alt_str_zstd;
			if (!encode_level(alt_img, xuastc_ldr_syntax::cFullZStd, 4, false, 75, alt_str_zstd) || (alt_str_zstd[0] != XUASTC_LDR_STRIPED_ZSTD_SYNTAX))
			{
				case_fail("util/xuastc_side_arena: alternating solid striped full Zstd encode failed");
			}
			else
			{
				block_capture ref_st, ref_mt;
				if (!decode_blob(alt_str_zstd, false, ref_st) || !decode_blob(alt_str_zstd, true, ref_mt) || !blocks_equal(ref_st, ref_mt))
					case_fail("util/xuastc_side_arena: 1-big+1-small ST/MT decode failed");
				std::vector<uint8_t> alt_with_zero, alt_with_bad;
				block_capture got_mt, bad_cap;
				if (!splice_side_section(alt_str_zstd, XUASTC_LDR_FULL_ZSTD_NUM_SIDE_SECTIONS - 1u, empty_zstd, alt_with_zero) ||
					!decode_blob(alt_with_zero, true, got_mt) || !blocks_equal(ref_st, got_mt))
					case_fail("util/xuastc_side_arena: 1-big+small(0-byte) MT decode failed");
				if (!splice_side_section(alt_str_zstd, XUASTC_LDR_FULL_ZSTD_NUM_SIDE_SECTIONS - 1u, skip_plus_nonempty, alt_with_bad) ||
					decode_blob(alt_with_bad, true, bad_cap))
					case_fail("util/xuastc_side_arena: 1-big+small(skip+payload) unexpectedly succeeded");
			}

			// (D) Mid-batch MT failure abort (32x loop with 4 threads, corrupting 1 big section and separately 1 small section)
			basisu::image noisy_img(256u, 256u);
			for (uint32_t y = 0; y < 256u; y++)
				for (uint32_t x = 0; x < 256u; x++)
					noisy_img(x, y).set((uint8_t)((x * 3u + y) & 0xFFu), (uint8_t)((y * 5u ^ x) & 0xFFu), (uint8_t)(((x ^ y) * 7u) & 0xFFu), 255u);
			std::vector<uint8_t> noisy_str_zstd;
			if (!encode_level(noisy_img, xuastc_ldr_syntax::cFullZStd, 4, false, 75, noisy_str_zstd) || (noisy_str_zstd[0] != XUASTC_LDR_STRIPED_ZSTD_SYNTAX))
			{
				case_fail("util/xuastc_side_arena: noisy 256x256 striped full Zstd encode failed");
			}
			else
			{
				// Find one big section (uncomp >= 2048) and one small non-empty section (0 < uncomp < 2048)
				uint32_t big_k = UINT32_MAX, small_k = UINT32_MAX;
				size_t total_sides = 0;
				for (uint32_t k = 0; k < XUASTC_LDR_FULL_ZSTD_NUM_SIDE_SECTIONS; k++)
					total_sides += read_u32(noisy_str_zstd, 3 + k * 4u);
				size_t cur_ofs = noisy_str_zstd.size() - total_sides;
				for (uint32_t k = 0; k < XUASTC_LDR_FULL_ZSTD_NUM_SIDE_SECTIONS; k++)
				{
					const uint32_t slen = read_u32(noisy_str_zstd, 3 + k * 4u);
					if ((k != 14u) && (slen > 0)) // skip raw sign (k=14)
					{
						const uint64_t fcs = ZSTD_getFrameContentSize(noisy_str_zstd.data() + cur_ofs, slen);
						if ((fcs >= 2048u) && (big_k == UINT32_MAX)) big_k = k;
						if ((fcs > 0u) && (fcs < 2048u) && (small_k == UINT32_MAX)) small_k = k;
					}
					cur_ofs += slen;
				}
				if ((big_k == UINT32_MAX) || (small_k == UINT32_MAX))
				{
					case_fail("util/xuastc_side_arena: could not locate both big and small sections");
				}
				else
				{
					const uint32_t targets[2] = { big_k, small_k };
					for (uint32_t ti = 0; ti < 2; ti++)
					{
						std::vector<uint8_t> mut = noisy_str_zstd;
						size_t ofs = noisy_str_zstd.size() - total_sides;
						for (uint32_t k = 0; k < targets[ti]; k++)
							ofs += read_u32(noisy_str_zstd, 3 + k * 4u);
						const uint32_t slen = read_u32(noisy_str_zstd, 3 + targets[ti] * 4u);
						// Deterministically truncate the chosen Zstd section by 4 bytes (keeping its frame header & ZSTD_getFrameContentSize() valid)
						// so decompression is guaranteed to fail inside zstd_decompress_into() in both ST and parallel MT batches.
						if (slen <= 8u)
						{
							case_fail("util/xuastc_side_arena: target section %u too short to truncate (%u)", targets[ti], slen);
							break;
						}
						write_u32(mut, 3u + targets[ti] * 4u, slen - 4u);
						mut.erase(mut.begin() + (ptrdiff_t)(ofs + slen - 4u), mut.begin() + (ptrdiff_t)(ofs + slen));
						{
							block_capture cap_st;
							if (decode_blob(mut, false, cap_st))
								case_fail("util/xuastc_side_arena: truncated section %u unexpectedly succeeded in ST", targets[ti]);
						}
						for (uint32_t iter = 0; iter < 32u; iter++)
						{
							block_capture cap;
							if (decode_blob(mut, true, cap))
							{
								case_fail("util/xuastc_side_arena: truncated mid-batch section %u succeeded on iter %u", targets[ti], iter);
								break;
							}
						}
					}
				}
			}

			// (E) Cap & overflow boundaries (FT-ZSTD-CONTENT-BOUND-1, > INT32_MAX, and 18 * INT32_MAX = 36 GiB cap)
			auto make_full_zstd_raw_bits = [](uint32_t w, uint32_t h) -> std::vector<uint8_t> {
				basisu::bitwise_coder bc;
				bc.init(64);
				bc.put_bits(FULL_ZSTD_HEADER_MARKER, FULL_ZSTD_HEADER_MARKER_BITS);
				bc.put_bits(0, 4); // 4x4 block size index
				bc.put_bits(0, 1); // srgb
				bc.put_bits(w, 16);
				bc.put_bits(h, 16);
				bc.put_bits(0, 1); // has_alpha
				bc.put_bits(0, 1); // use_dct
				bc.put_bits(FINAL_SYNC_MARKER, FINAL_SYNC_MARKER_BITS);
				bc.flush();
				const basisu::uint8_vec& bytes = bc.get_bytes();
				return std::vector<uint8_t>(bytes.begin(), bytes.end());
			};
			auto build_synthetic_full_zstd = [&](uint32_t w, uint32_t h, const std::vector<uint8_t> sides[XUASTC_LDR_FULL_ZSTD_NUM_SIDE_SECTIONS]) -> std::vector<uint8_t> {
				const std::vector<uint8_t> rb = make_full_zstd_raw_bits(w, h);
				std::vector<uint8_t> out(sizeof(xuastc_ldr_full_zstd_header), 0);
				out[0] = (uint8_t)xuastc_ldr_syntax::cFullZStd;
				write_u32(out, 1, (uint32_t)rb.size());
				for (uint32_t k = 0; k < XUASTC_LDR_FULL_ZSTD_NUM_SIDE_SECTIONS; k++)
					write_u32(out, 1 + 4 * (1 + k), (uint32_t)sides[k].size());
				out.insert(out.end(), rb.begin(), rb.end());
				for (uint32_t k = 0; k < XUASTC_LDR_FULL_ZSTD_NUM_SIDE_SECTIONS; k++)
					out.insert(out.end(), sides[k].begin(), sides[k].end());
				return out;
			};

			{
				// E1: 1-block 4x4 claiming 2048 B (> 1 * 1024 FT-ZSTD-CONTENT-BOUND-1)
				std::vector<uint8_t> sides[XUASTC_LDR_FULL_ZSTD_NUM_SIDE_SECTIONS];
				sides[0] = make_fcs_hdr(2048ULL);
				block_capture cap;
				if (decode_blob(build_synthetic_full_zstd(4, 4, sides), false, cap))
					case_fail("util/xuastc_side_arena: 1-block 2048B bound violation unexpectedly succeeded");
			}
			{
				// E2: 65535x65535 claiming INT32_MAX + 1 in section 0 (must fail 64-bit > INT32_MAX guard without uint32 truncation)
				std::vector<uint8_t> sides[XUASTC_LDR_FULL_ZSTD_NUM_SIDE_SECTIONS];
				sides[0] = make_fcs_hdr((uint64_t)INT32_MAX + 1ULL);
				block_capture cap;
				if (decode_blob(build_synthetic_full_zstd(65535, 65535, sides), false, cap))
					case_fail("util/xuastc_side_arena: INT32_MAX+1 section unexpectedly succeeded");
			}
			{
				// E3: 65535x65535 with all 18 Zstd sections claiming INT32_MAX (36 GiB total -> instant rejection by 16 GiB arena cap on 64-bit, or INT32_MAX total cap in xuastc_ldr_check_side_content_sizes on 32-bit)
				std::vector<uint8_t> sides[XUASTC_LDR_FULL_ZSTD_NUM_SIDE_SECTIONS];
				const std::vector<uint8_t> max_hdr = make_fcs_hdr((uint64_t)INT32_MAX);
				for (uint32_t k = 0; k < XUASTC_LDR_FULL_ZSTD_NUM_SIDE_SECTIONS; k++)
					if (k != 14u) sides[k] = max_hdr;
				block_capture cap;
				if (decode_blob(build_synthetic_full_zstd(65535, 65535, sides), false, cap))
					case_fail("util/xuastc_side_arena: 36 GiB arena cap violation unexpectedly succeeded");
			}

			// (F) Legacy full Zstd width == 0 / height == 0 regression test (prevents memset(nullptr, 0, 0) UB)
			{
				std::vector<uint8_t> sides[XUASTC_LDR_FULL_ZSTD_NUM_SIDE_SECTIONS];
				sides[0] = empty_zstd;
				block_capture cap;
				if (decode_blob(build_synthetic_full_zstd(0, 4, sides), false, cap))
					case_fail("util/xuastc_side_arena: width==0,height==4 full Zstd unexpectedly succeeded");
				if (decode_blob(build_synthetic_full_zstd(4, 0, sides), false, cap))
					case_fail("util/xuastc_side_arena: width==4,height==0 full Zstd unexpectedly succeeded");
			}

			basist::basisu_transcoder_set_job_pool(pPrev_pool);
			case_end();
		}
#endif

		if (case_begin("util/transcoder_init_tables"))
		{
			std::string err;
			if (!transcoder_internal_verify_init_tables(err))
				case_fail("util/transcoder_init_tables: %s", err.c_str());
			case_end();
		}

		// Regression test for ETC1S Huffman single-symbol OOB fix (transcoder/basisu_transcoder_internal.h):
		// A single used symbol with code_size > cHuffmanFastLookupBits creates an incomplete prefix tree;
		// every allocated node must have both branches (even m_tree.size()) and decode every 16-bit bit pattern
		// without reading past m_tree.
		if (case_begin("util/huffman_single_sym"))
		{
			static const uint32_t s_sizes[] = { 1, 2, 3, 16, 256 };
			for (uint32_t total_syms : s_sizes)
			{
				uint32_t syms_to_test[2] = { 0, total_syms - 1 };
				uint32_t num_syms_to_test = (total_syms > 1) ? 2 : 1;
				for (uint32_t si = 0; si < num_syms_to_test; si++)
				{
					const uint32_t sym = syms_to_test[si];
					std::vector<uint8_t> code_sizes(total_syms, 0);
					for (uint32_t code_size = 1; code_size <= basisu::cHuffmanMaxSupportedCodeSize; code_size++)
					{
						code_sizes[sym] = (uint8_t)code_size;
						basist::huffman_decoding_table dtab;
						if (!dtab.init(total_syms, code_sizes.data()))
						{
							case_fail("util/huffman_single_sym: init failed (total_syms=%u sym=%u code_size=%u)", total_syms, sym, code_size);
							continue;
						}
						if ((dtab.get_tree().size() & 1U) != 0)
						{
							case_fail("util/huffman_single_sym: odd m_tree size %zu (total_syms=%u sym=%u code_size=%u)",
								dtab.get_tree().size(), total_syms, sym, code_size);
							continue;
						}
						const uint32_t code_mask = (1U << code_size) - 1U;
						bool pat_ok = true;
						for (uint32_t pat = 0; pat < 65536U; pat++)
						{
							uint8_t buf[4] = { (uint8_t)(pat & 0xFFU), (uint8_t)((pat >> 8) & 0xFFU), 0, 0 };
							basist::bitwise_decoder dec;
							dec.init(buf, sizeof(buf));
							const uint32_t decoded = dec.decode_huffman(dtab);
							const uint32_t expected = ((pat & code_mask) == 0U) ? sym : 0U;
							if (decoded != expected)
							{
								case_fail("util/huffman_single_sym: mismatch total_syms=%u sym=%u code_size=%u pat=0x%04x got=%u expected=%u",
									total_syms, sym, code_size, pat, decoded, expected);
								pat_ok = false;
								break;
							}
						}
						if (!pat_ok)
							break;
					}
				}
			}
			case_end();
		}

		if (case_begin("util/uastc_pack_flags_clamping"))
		{
			// Verify every remaining cPackUASTC* option bit is disjoint from cPackUASTCLevelMask (bits 0..3),
			// and that all UASTC LDR 4x4 levels and ASTC HDR 6x6 user effort levels fit inside cPackUASTCLevelMask (0xF).
			static_assert((basisu::cPackUASTCETC1FasterHints & basisu::cPackUASTCLevelMask) == 0, "cPackUASTCETC1FasterHints overlaps cPackUASTCLevelMask");
			static_assert((basisu::cPackUASTCETC1FastestHints & basisu::cPackUASTCLevelMask) == 0, "cPackUASTCETC1FastestHints overlaps cPackUASTCLevelMask");
			static_assert((basisu::cPackUASTCETC1DisableFlipAndIndividual & basisu::cPackUASTCLevelMask) == 0, "cPackUASTCETC1DisableFlipAndIndividual overlaps cPackUASTCLevelMask");
			static_assert((basisu::cPackUASTCFavorSimplerModes & basisu::cPackUASTCLevelMask) == 0, "cPackUASTCFavorSimplerModes overlaps cPackUASTCLevelMask");
			static_assert(basisu::cPackUASTCLevelVerySlow <= basisu::cPackUASTCLevelMask, "cPackUASTCLevelVerySlow exceeds cPackUASTCLevelMask");
			static_assert(basisu::cPackUASTCLevelMask >= ::astc_6x6_hdr::ASTC_HDR_6X6_MAX_USER_COMP_LEVEL, "cPackUASTCLevelMask too narrow for ASTC HDR 6x6 user effort levels");
			static_assert(basisu::cPackUASTCLevelMask == 0xF, "cPackUASTCLevelMask must stay 0xF (4 bits)");

			// 1. encode_uastc(): every out-of-range nibble 5..15 must clamp to cPackUASTCLevelVerySlow (4) bit-for-bit,
			// never wrapping around (e.g. 8 & 7 == 0 == cPackUASTCLevelFastest); reserved bit 4 (16) must be ignored;
			// remaining option flags (e.g. cPackUASTCFavorSimplerModes, cPackUASTCETC1FasterHints) must combine cleanly.
			basisu::color_rgba block_a[16], block_b[16];
			for (uint32_t y = 0; y < 4; y++)
			{
				for (uint32_t x = 0; x < 4; x++)
				{
					const uint32_t i = y * 4 + x;
					block_a[i].set(
						(uint8_t)(20 + x * 60 + y * 15),
						(uint8_t)(230 - y * 55 + x * 7),
						(uint8_t)(((x ^ y) * 73) & 255),
						(uint8_t)(40 + x * 45 + y * 25));
					block_b[i].set(
						(uint8_t)(250 - x * 50 - y * 20),
						(uint8_t)(30 + y * 55 + ((x & 1) ? 40 : 0)),
						(uint8_t)(100 + x * 35 - y * 20),
						255);
				}
			}

			const basisu::color_rgba* test_blocks[2] = { block_a, block_b };
			bool any_diff_from_fastest = false;
			for (uint32_t bi = 0; bi < 2; bi++)
			{
				basist::uastc_block out_vs{}, out_def{}, out_fast{};
				basisu::encode_uastc(reinterpret_cast<const uint8_t*>(test_blocks[bi]), out_vs, basisu::cPackUASTCLevelVerySlow);
				basisu::encode_uastc(reinterpret_cast<const uint8_t*>(test_blocks[bi]), out_def, basisu::cPackUASTCLevelDefault);
				basisu::encode_uastc(reinterpret_cast<const uint8_t*>(test_blocks[bi]), out_fast, basisu::cPackUASTCLevelFastest);

				for (uint32_t lvl = 5; lvl <= 15; lvl++)
				{
					basist::uastc_block out_lvl{};
					basisu::encode_uastc(reinterpret_cast<const uint8_t*>(test_blocks[bi]), out_lvl, lvl);
					if (memcmp(&out_lvl, &out_vs, sizeof(out_vs)) != 0)
						case_fail("encode_uastc(block %u, flags=%u) did not match cPackUASTCLevelVerySlow bit-for-bit", bi, lvl);
				}

				// Reserved bit 4 (16, former cPackUASTCFavorBC7Error) must have no effect.
				basist::uastc_block out_16{}, out_def_16{};
				basisu::encode_uastc(reinterpret_cast<const uint8_t*>(test_blocks[bi]), out_16, 16);
				basisu::encode_uastc(reinterpret_cast<const uint8_t*>(test_blocks[bi]), out_def_16, basisu::cPackUASTCLevelDefault | 16);
				if (memcmp(&out_16, &out_fast, sizeof(out_fast)) != 0)
					case_fail("encode_uastc(block %u, flags=16) did not match cPackUASTCLevelFastest bit-for-bit", bi);
				if (memcmp(&out_def_16, &out_def, sizeof(out_def)) != 0)
					case_fail("encode_uastc(block %u, flags=Default|16) did not match cPackUASTCLevelDefault bit-for-bit", bi);

				// Out-of-range level combined with remaining option bits must match VerySlow | option bit-for-bit.
				const uint32_t opt_combo[2] = { basisu::cPackUASTCFavorSimplerModes, basisu::cPackUASTCETC1FasterHints };
				for (uint32_t opt : opt_combo)
				{
					basist::uastc_block out_vs_opt{}, out_8_opt{};
					basisu::encode_uastc(reinterpret_cast<const uint8_t*>(test_blocks[bi]), out_vs_opt, basisu::cPackUASTCLevelVerySlow | opt);
					basisu::encode_uastc(reinterpret_cast<const uint8_t*>(test_blocks[bi]), out_8_opt, 8 | opt);
					if (memcmp(&out_8_opt, &out_vs_opt, sizeof(out_vs_opt)) != 0)
						case_fail("encode_uastc(block %u, flags=8|0x%X) did not match VerySlow|0x%X bit-for-bit", bi, opt, opt);
				}

				if (memcmp(&out_vs, &out_fast, sizeof(out_vs)) != 0)
					any_diff_from_fastest = true;
			}
			if (!any_diff_from_fastest)
				case_fail("encode_uastc test blocks did not distinguish VerySlow from Fastest");

			// 2. uastc_rdo() (and uastc_recompute_hints()): out-of-range level bits 5, 8, and 15 must match VerySlow bit-for-bit.
			// Include low-contrast blocks (subset channel range <= 51) so compute_etc1_hints()'s
			// `(level == cPackUASTCLevelVerySlow) ? 8 : ...` branch is genuinely exercised and distinguishes clamped VerySlow from Slower/unclamped.
			const uint32_t kNumRdoBlocks = 24;
			basisu::vector<basisu::color_rgba> rdo_pixels(kNumRdoBlocks * 16);
			basisu::vector<basist::uastc_block> orig_blocks(kNumRdoBlocks);
			for (uint32_t b = 0; b < kNumRdoBlocks; b++)
			{
				for (uint32_t p = 0; p < 16; p++)
				{
					const uint32_t x = p & 3, y = p >> 2;
					if (b < 8)
					{
						// High-contrast slightly perturbed copies with varying alpha.
						const int delta = (int)(b & 3) * 2 - 3;
						const int r = basisu::clamp<int>((int)(30 + x * 52 + y * 12) + delta, 0, 255);
						const int g = basisu::clamp<int>((int)(210 - y * 48 + x * 8) - delta, 0, 255);
						const int bl = basisu::clamp<int>((int)(60 + x * 32 + y * 36) + ((b & 1) ? 3 : -2), 0, 255);
						const int a = basisu::clamp<int>((int)(90 + x * 36 + y * 18) + (int)(b * 2), 0, 255);
						rdo_pixels[b * 16 + p].set(r, g, bl, a);
					}
					else
					{
						// Low-contrast subtle gradients (channel span <= 24, so subset range <= 51 in compute_etc1_hints()).
						const int grp = (int)((b - 8) & 3);
						const int var = (int)((b - 8) >> 2);
						const int base_r = 96 + grp * 12;
						const int base_g = 128 - grp * 8;
						const int base_b = 112 + grp * 6;
						const int step_r = (int)(x * 4 + y * 2) + ((var & 1) ? 1 : 0);
						const int step_g = (int)(y * 5 - x * 2) + ((var & 2) ? 2 : 0);
						const int step_b = (int)((x ^ y) * 3) + var;
						rdo_pixels[b * 16 + p].set(
							basisu::clamp<int>(base_r + step_r, 0, 255),
							basisu::clamp<int>(base_g + step_g, 0, 255),
							basisu::clamp<int>(base_b + step_b, 0, 255),
							255);
					}
				}
				basisu::encode_uastc(reinterpret_cast<const uint8_t*>(&rdo_pixels[b * 16]), orig_blocks[b], basisu::cPackUASTCLevelDefault);
			}

			basisu::uastc_rdo_params rdo_params;
			rdo_params.m_lambda = 8.0f;
			rdo_params.m_max_allowed_rms_increase_ratio = 20.0f;
			rdo_params.m_skip_block_rms_thresh = 32.0f;
			rdo_params.m_smooth_block_max_error_scale = 1.0f;

			basisu::vector<basist::uastc_block> rdo_vs = orig_blocks;
			basisu::vector<basist::uastc_block> rdo_5 = orig_blocks;
			basisu::vector<basist::uastc_block> rdo_8 = orig_blocks;
			basisu::vector<basist::uastc_block> rdo_15 = orig_blocks;
			basisu::vector<basist::uastc_block> rdo_slower = orig_blocks;
			basisu::vector<basist::uastc_block> rdo_fast = orig_blocks;

			if (!basisu::uastc_rdo(kNumRdoBlocks, rdo_vs.data(), rdo_pixels.data(), rdo_params, basisu::cPackUASTCLevelVerySlow))
				case_fail("uastc_rdo(cPackUASTCLevelVerySlow) failed");
			if (!basisu::uastc_rdo(kNumRdoBlocks, rdo_5.data(), rdo_pixels.data(), rdo_params, 5))
				case_fail("uastc_rdo(flags=5) failed");
			if (!basisu::uastc_rdo(kNumRdoBlocks, rdo_8.data(), rdo_pixels.data(), rdo_params, 8))
				case_fail("uastc_rdo(flags=8) failed");
			if (!basisu::uastc_rdo(kNumRdoBlocks, rdo_15.data(), rdo_pixels.data(), rdo_params, 15))
				case_fail("uastc_rdo(flags=15) failed");
			if (!basisu::uastc_rdo(kNumRdoBlocks, rdo_slower.data(), rdo_pixels.data(), rdo_params, basisu::cPackUASTCLevelSlower))
				case_fail("uastc_rdo(cPackUASTCLevelSlower) failed");
			if (!basisu::uastc_rdo(kNumRdoBlocks, rdo_fast.data(), rdo_pixels.data(), rdo_params, basisu::cPackUASTCLevelFastest))
				case_fail("uastc_rdo(cPackUASTCLevelFastest) failed");

			if (memcmp(rdo_vs.data(), orig_blocks.data(), kNumRdoBlocks * sizeof(basist::uastc_block)) == 0)
				case_fail("uastc_rdo() did not modify any block (uastc_recompute_hints() not exercised)");
			if (memcmp(rdo_5.data(), rdo_vs.data(), kNumRdoBlocks * sizeof(basist::uastc_block)) != 0)
				case_fail("uastc_rdo(flags=5) did not match cPackUASTCLevelVerySlow bit-for-bit");
			if (memcmp(rdo_8.data(), rdo_vs.data(), kNumRdoBlocks * sizeof(basist::uastc_block)) != 0)
				case_fail("uastc_rdo(flags=8) did not match cPackUASTCLevelVerySlow bit-for-bit");
			if (memcmp(rdo_15.data(), rdo_vs.data(), kNumRdoBlocks * sizeof(basist::uastc_block)) != 0)
				case_fail("uastc_rdo(flags=15) did not match cPackUASTCLevelVerySlow bit-for-bit");
			if (memcmp(rdo_vs.data(), rdo_fast.data(), kNumRdoBlocks * sizeof(basist::uastc_block)) == 0)
				case_fail("uastc_rdo() output did not distinguish VerySlow from Fastest hints");
			if (memcmp(rdo_vs.data() + 8, rdo_slower.data() + 8, (kNumRdoBlocks - 8) * sizeof(basist::uastc_block)) == 0)
				case_fail("uastc_rdo() low-contrast blocks did not distinguish VerySlow from Slower ETC1 hints");

			// 3. Regression guard: basis_compress() with ASTC HDR 6x6 user effort levels 0, 8, and 12
			// (verifies bit 3 of cPackUASTCLevelMask = 0xF reaches set_user_level() and does not alias level 8 to 0).
			basisu::vector<basisu::imagef> hdr_imgs(1);
			hdr_imgs[0].resize(12, 12);
			for (uint32_t y = 0; y < 12; y++)
			{
				for (uint32_t x = 0; x < 12; x++)
				{
					hdr_imgs[0](x, y).set(
						0.05f + 3.5f * (float)x / 11.0f + 0.4f * (float)((x * 3 + y * 5) & 7),
						0.10f + 2.0f * (float)y / 11.0f + 0.25f * (float)((x ^ y) & 3),
						0.25f + 0.75f * (float)((x + y * 2) & 7) / 7.0f,
						1.0f);
				}
			}
			const uint32_t hdr_levels[3] = { 0, 8, 12 };
			basisu::uint8_vec hdr_bytes[3];
			for (uint32_t li = 0; li < 3; li++)
			{
				const uint32_t lvl = hdr_levels[li];
				size_t comp_size = 0;
				void* pComp = basisu::basis_compress(
					basist::basis_tex_format::cASTC_HDR_6x6,
					hdr_imgs,
					(uint64_t)(basisu::cFlagKTX2 | lvl),
					0.0f,
					&comp_size);
				if ((!pComp) || (!comp_size))
				{
					case_fail("basis_compress(cASTC_HDR_6x6, level=%u) failed", lvl);
				}
				else
				{
					hdr_bytes[li].assign(static_cast<const uint8_t*>(pComp), static_cast<const uint8_t*>(pComp) + comp_size);
					basist::ktx2_transcoder ktx2;
					if (!ktx2.init(pComp, (uint32_t)comp_size))
						case_fail("basis_compress(cASTC_HDR_6x6, level=%u): ktx2_transcoder::init() failed", lvl);
					else if ((ktx2.get_width() != 12) || (ktx2.get_height() != 12))
						case_fail("basis_compress(cASTC_HDR_6x6, level=%u): unexpected dimensions %ux%u", lvl, ktx2.get_width(), ktx2.get_height());
					basisu::basis_free_data(pComp);
				}
			}
			if ((hdr_bytes[0].size() == hdr_bytes[1].size()) && !hdr_bytes[0].empty() &&
				(memcmp(hdr_bytes[0].data(), hdr_bytes[1].data(), hdr_bytes[0].size()) == 0))
			{
				case_fail("basis_compress(cASTC_HDR_6x6, level=8) matched level=0 bit-for-bit (bit 3 of cPackUASTCLevelMask dropped?)");
			}

			// 4. basis_compressor end-to-end UASTC LDR 4x4 clamping guard: level 8 must match VerySlow (4) bit-for-bit.
			{
				basisu::vector<basisu::image> ldr_imgs(1);
				ldr_imgs[0].resize(8, 8);
				for (uint32_t y = 0; y < 8; y++)
				{
					for (uint32_t x = 0; x < 8; x++)
					{
						const basisu::color_rgba& src = ((x < 4) ? block_a : block_b)[(y & 3) * 4 + (x & 3)];
						ldr_imgs[0](x, y) = src;
					}
				}
				size_t sz_vs = 0, sz_8 = 0;
				void* p_vs = basisu::basis_compress(
					basist::basis_tex_format::cUASTC_LDR_4x4,
					ldr_imgs,
					(uint64_t)(basisu::cFlagKTX2 | basisu::cPackUASTCLevelVerySlow),
					0.0f,
					&sz_vs);
				void* p_8 = basisu::basis_compress(
					basist::basis_tex_format::cUASTC_LDR_4x4,
					ldr_imgs,
					(uint64_t)(basisu::cFlagKTX2 | 8u),
					0.0f,
					&sz_8);
				if ((!p_vs) || (!sz_vs) || (!p_8) || (!sz_8))
					case_fail("basis_compress(cUASTC_LDR_4x4) failed for VerySlow or level=8");
				else if ((sz_vs != sz_8) || (memcmp(p_vs, p_8, sz_vs) != 0))
					case_fail("basis_compress(cUASTC_LDR_4x4, level=8) did not match cPackUASTCLevelVerySlow bit-for-bit");
				if (p_vs) basisu::basis_free_data(p_vs);
				if (p_8) basisu::basis_free_data(p_8);
			}
			case_end();
		}

		// Issue #213: basis_compressor_params::m_rdo_uastc_ldr_4x4_max_allowed_rms_increase_ratio clamps to [1.0f, 100.0f]
		// and uastc_rdo() accepts 1.0f cleanly in Debug builds without asserting or increasing block RMS error.
		if (case_begin("util/uastc_rdo_rms_increase_ratio"))
		{
			// 1. Parameter clamping contract on basis_compressor_params.
			{
				basisu::basis_compressor_params p;
				if ((float)p.m_rdo_uastc_ldr_4x4_max_allowed_rms_increase_ratio != basisu::UASTC_RDO_DEFAULT_MAX_ALLOWED_RMS_INCREASE_RATIO)
					case_fail("default m_rdo_uastc_ldr_4x4_max_allowed_rms_increase_ratio was %g (expected %g)",
						(float)p.m_rdo_uastc_ldr_4x4_max_allowed_rms_increase_ratio, basisu::UASTC_RDO_DEFAULT_MAX_ALLOWED_RMS_INCREASE_RATIO);

				const float low_inputs[4] = { -5.0f, 0.0f, 0.01f, 0.5f };
				for (float v : low_inputs)
				{
					p.m_rdo_uastc_ldr_4x4_max_allowed_rms_increase_ratio = v;
					if ((float)p.m_rdo_uastc_ldr_4x4_max_allowed_rms_increase_ratio != 1.0f)
						case_fail("m_rdo_uastc_ldr_4x4_max_allowed_rms_increase_ratio=%g clamped to %g (expected 1.0)",
							v, (float)p.m_rdo_uastc_ldr_4x4_max_allowed_rms_increase_ratio);
				}

				const float valid_inputs[4] = { 1.0f, 1.05f, 10.0f, 100.0f };
				for (float v : valid_inputs)
				{
					p.m_rdo_uastc_ldr_4x4_max_allowed_rms_increase_ratio = v;
					if ((float)p.m_rdo_uastc_ldr_4x4_max_allowed_rms_increase_ratio != v)
						case_fail("m_rdo_uastc_ldr_4x4_max_allowed_rms_increase_ratio=%g stored %g",
							v, (float)p.m_rdo_uastc_ldr_4x4_max_allowed_rms_increase_ratio);
				}

				const float high_inputs[2] = { 100.5f, 500.0f };
				for (float v : high_inputs)
				{
					p.m_rdo_uastc_ldr_4x4_max_allowed_rms_increase_ratio = v;
					if ((float)p.m_rdo_uastc_ldr_4x4_max_allowed_rms_increase_ratio != 100.0f)
						case_fail("m_rdo_uastc_ldr_4x4_max_allowed_rms_increase_ratio=%g clamped to %g (expected 100.0)",
							v, (float)p.m_rdo_uastc_ldr_4x4_max_allowed_rms_increase_ratio);
				}
			}

			// 2. Direct uastc_rdo() at m_max_allowed_rms_increase_ratio == 1.0f:
			//    includes solid blocks (cur_rms_err == 0.0f) and varied RGBA/gradient blocks.
			auto compute_combined_rms = [](const basist::uastc_block& blk, const basisu::color_rgba* pPixels, float& out_rms) -> bool
			{
				basisu::color_rgba dec_uastc[16];
				if (!basist::unpack_uastc(blk, reinterpret_cast<basist::color32*>(dec_uastc), false))
					return false;
				basist::bc7_block bc7_blk;
				if (!basist::transcode_uastc_to_bc7(blk, &bc7_blk))
					return false;
				basisu::color_rgba dec_bc7[16];
				if (!basisu::unpack_block(basisu::texture_format::cBC7, &bc7_blk, dec_bc7, false))
					return false;
				uint64_t uastc_err = 0, bc7_err = 0;
				for (uint32_t i = 0; i < 16; i++)
				{
					uastc_err += basisu::color_distance(false, pPixels[i], dec_uastc[i], true);
					bc7_err += basisu::color_distance(false, pPixels[i], dec_bc7[i], true);
				}
				const uint64_t err = (uastc_err + bc7_err) / 2;
				out_rms = sqrtf((float)err * (1.0f / 64.0f));
				return true;
			};

			const uint32_t kNumBlocks = 16;
			basisu::vector<basisu::color_rgba> pixels(kNumBlocks * 16);
			basisu::vector<basist::uastc_block> orig_blocks(kNumBlocks);
			basisu::vector<float> orig_rms(kNumBlocks, 0.0f);
			for (uint32_t b = 0; b < kNumBlocks; b++)
			{
				for (uint32_t p = 0; p < 16; p++)
				{
					const uint32_t x = p & 3, y = p >> 2;
					if (b < 2)
					{
						// Solid color blocks (cur_rms_err == 0.0f).
						pixels[b * 16 + p].set((uint8_t)(40 + b * 120), (uint8_t)(80 + b * 90), (uint8_t)(160 - b * 60), 255);
					}
					else if (b < 8)
					{
						// Repeating subtle gradient blocks with slight variation.
						const int d = (int)(b & 3) - 1;
						pixels[b * 16 + p].set(
							basisu::clamp<int>(100 + (int)(x * 8 + y * 4) + d, 0, 255),
							basisu::clamp<int>(140 - (int)(y * 7 - x * 3) - d, 0, 255),
							basisu::clamp<int>(120 + (int)((x ^ y) * 5), 0, 255),
							255);
					}
					else
					{
						// High-contrast RGBA blocks.
						const int d = (int)((b - 8) & 3) * 2 - 3;
						pixels[b * 16 + p].set(
							basisu::clamp<int>(25 + (int)(x * 55 + y * 14) + d, 0, 255),
							basisu::clamp<int>(220 - (int)(y * 50 + x * 9) - d, 0, 255),
							basisu::clamp<int>(50 + (int)(x * 34 + y * 30), 0, 255),
							basisu::clamp<int>(100 + (int)(x * 32 + y * 20), 0, 255));
					}
				}
				basisu::encode_uastc(reinterpret_cast<const uint8_t*>(&pixels[b * 16]), orig_blocks[b], basisu::cPackUASTCLevelDefault);
				if (!compute_combined_rms(orig_blocks[b], &pixels[b * 16], orig_rms[b]))
					case_fail("failed to decode initial UASTC block %u", b);
			}

			for (int refine = 0; refine < 2; refine++)
			{
				basisu::uastc_rdo_params rdo_params;
				rdo_params.m_lambda = 4.0f;
				rdo_params.m_max_allowed_rms_increase_ratio = 1.0f;
				rdo_params.m_skip_block_rms_thresh = 32.0f;
				rdo_params.m_smooth_block_max_error_scale = 1.0f;
				rdo_params.m_endpoint_refinement = (refine != 0);

				basisu::vector<basist::uastc_block> rdo_blocks = orig_blocks;
				if (!basisu::uastc_rdo(kNumBlocks, rdo_blocks.data(), pixels.data(), rdo_params, basisu::cPackUASTCLevelDefault))
					case_fail("uastc_rdo(ratio=1.0, refine=%d) failed", refine);

				for (uint32_t b = 0; b < kNumBlocks; b++)
				{
					float after_rms = 0.0f;
					if (!compute_combined_rms(rdo_blocks[b], &pixels[b * 16], after_rms))
						case_fail("uastc_rdo(ratio=1.0, refine=%d) produced invalid block %u", refine, b);
					else if (!rdo_params.m_endpoint_refinement && (after_rms > orig_rms[b]))
						case_fail("uastc_rdo(ratio=1.0, refine=0) increased block %u RMS error from %g to %g", b, orig_rms[b], after_rms);
				}
			}

			// 3. End-to-end basis_compressor with UASTC RDO and ratio < 1.0f (clamped to 1.0f), 1.0f, 10.0f, 100.0f, and > 100.0f (clamped to 100.0f).
			auto run_uastc_rdo_compress = [&](float ratio, basisu::uint8_vec& out_ktx2) -> bool
			{
				basisu::job_pool jpool(1);
				basisu::basis_compressor_params params;
				params.m_pJob_pool = &jpool;
				params.set_format_mode(basist::basis_tex_format::cUASTC_LDR_4x4);
				params.m_pack_uastc_ldr_4x4_flags = basisu::cPackUASTCLevelDefault;
				params.m_rdo_uastc_ldr_4x4 = true;
				params.m_rdo_uastc_ldr_4x4_quality_scalar = 2.0f;
				params.m_rdo_uastc_ldr_4x4_max_allowed_rms_increase_ratio = ratio;
				params.m_create_ktx2_file = true;
				params.m_ktx2_uastc_supercompression = basist::KTX2_SS_NONE;
				params.m_status_output = false;
				params.m_source_images.resize(1);
				params.m_source_images[0].resize(16, 16);
				for (uint32_t by = 0; by < 4; by++)
				{
					for (uint32_t bx = 0; bx < 4; bx++)
					{
						const uint32_t b = by * 4 + bx;
						for (uint32_t y = 0; y < 4; y++)
							for (uint32_t x = 0; x < 4; x++)
								params.m_source_images[0](bx * 4 + x, by * 4 + y) = pixels[b * 16 + y * 4 + x];
					}
				}

				basisu::basis_compressor comp;
				if (!comp.init(params))
					return false;
				if (comp.process() != basisu::basis_compressor::cECSuccess)
					return false;

				out_ktx2 = comp.get_output_ktx2_file();
				if (out_ktx2.empty())
					return false;

				basist::ktx2_transcoder ktx2;
				if (!ktx2.init(out_ktx2.data(), (uint32_t)out_ktx2.size()))
					return false;
				if (!ktx2.start_transcoding())
					return false;
				basisu::vector<uint8_t> rgba(16 * 16 * 4);
				if (!ktx2.transcode_image_level(0, 0, 0, rgba.data(), 16 * 16, basist::transcoder_texture_format::cTFRGBA32))
					return false;
				return true;
			};

			basisu::uint8_vec ktx_001, ktx_050, ktx_100, ktx_10, ktx_max, ktx_over;
			if (!run_uastc_rdo_compress(0.01f, ktx_001))
				case_fail("basis_compressor(UASTC RDO, ratio=0.01) failed");
			if (!run_uastc_rdo_compress(0.5f, ktx_050))
				case_fail("basis_compressor(UASTC RDO, ratio=0.5) failed");
			if (!run_uastc_rdo_compress(1.0f, ktx_100))
				case_fail("basis_compressor(UASTC RDO, ratio=1.0) failed");
			if (!run_uastc_rdo_compress(10.0f, ktx_10))
				case_fail("basis_compressor(UASTC RDO, ratio=10.0) failed");
			if (!run_uastc_rdo_compress(100.0f, ktx_max))
				case_fail("basis_compressor(UASTC RDO, ratio=100.0) failed");
			if (!run_uastc_rdo_compress(250.0f, ktx_over))
				case_fail("basis_compressor(UASTC RDO, ratio=250.0) failed");

			if ((ktx_001.size() != ktx_100.size()) || (!ktx_100.empty() && memcmp(ktx_001.data(), ktx_100.data(), ktx_100.size()) != 0))
				case_fail("basis_compressor(UASTC RDO, ratio=0.01) did not match ratio=1.0 bit-for-bit");
			if ((ktx_050.size() != ktx_100.size()) || (!ktx_100.empty() && memcmp(ktx_050.data(), ktx_100.data(), ktx_100.size()) != 0))
				case_fail("basis_compressor(UASTC RDO, ratio=0.5) did not match ratio=1.0 bit-for-bit");
			if ((ktx_over.size() != ktx_max.size()) || (!ktx_max.empty() && memcmp(ktx_over.data(), ktx_max.data(), ktx_max.size()) != 0))
				case_fail("basis_compressor(UASTC RDO, ratio=250.0) did not match ratio=100.0 bit-for-bit");

			case_end();
		}

		// Issue #476: etc1_optimizer::init() must accumulate pixel RGB sums in 64-bit integers so large clusters
		// (sum > 2^24) do not suffer float32 running-sum precision drift or stall past 2^32.
		if (case_begin("util/etc1_optimizer_large_cluster_avg"))
		{
			const uint32_t kNumPixels = 400000; // ~6.8 MB peak in etc1_optimizer (fast in Debug and ASan/UBSan); sum > 2^24.
			basisu::vector<basisu::color_rgba> pixels(kNumPixels);
			basisu::vector<uint8_t> selectors(kNumPixels);
			basisu::etc1_optimizer opt;

			auto run_opt = [&](bool use_color4, bool refinement, basisu::etc1_optimizer::results& res) -> bool
			{
				static const int s_zero_delta[1] = { 0 };
				basisu::etc1_optimizer::params p;
				p.m_num_src_pixels = kNumPixels;
				p.m_pSrc_pixels = pixels.data();
				p.m_use_color4 = use_color4;
				p.m_cluster_fit = false;
				p.m_refinement = refinement;
				p.m_quality = basisu::cETCQualityMedium;
				p.m_perceptual = false;
				p.m_pScan_deltas = s_zero_delta;
				p.m_scan_delta_size = 1;

				res.clear();
				res.m_n = kNumPixels;
				res.m_pSelectors = selectors.data();
				opt.init(p, res);
				return opt.compute();
			};

			// 1. 5-bit base color (limit=31): (127, 210, 251) -> exact quantized (15, 26, 31).
			//    A float32 running sum drifts to (127.67, 208.80, 250.33) -> (16, 25, 30) on all 3 channels.
			for (uint32_t i = 0; i < kNumPixels; i++)
				pixels[i].set(127, 210, 251, 255);
			{
				basisu::etc1_optimizer::results res;
				if (!run_opt(false, false, res))
					case_fail("5-bit etc1_optimizer::compute() failed");
				else if ((res.m_block_color_unscaled.r != 15) || (res.m_block_color_unscaled.g != 26) || (res.m_block_color_unscaled.b != 31) || res.m_block_color4 || (res.m_n != kNumPixels))
					case_fail("5-bit quantized average got (%u,%u,%u) color4=%d n=%u (expected (15,26,31) color4=0 n=%u)",
						res.m_block_color_unscaled.r, res.m_block_color_unscaled.g, res.m_block_color_unscaled.b, (int)res.m_block_color4, res.m_n, kNumPixels);
			}

			// 2. 4-bit base color (limit=15): (127, 196, 246) -> exact quantized (7, 12, 14).
			//    A float32 running sum drifts to (127.67, 195.42, 247.32) -> (8, 11, 15) on all 3 channels.
			for (uint32_t i = 0; i < kNumPixels; i++)
				pixels[i].set(127, 196, 246, 255);
			{
				basisu::etc1_optimizer::results res;
				if (!run_opt(true, false, res))
					case_fail("4-bit etc1_optimizer::compute() failed");
				else if ((res.m_block_color_unscaled.r != 7) || (res.m_block_color_unscaled.g != 12) || (res.m_block_color_unscaled.b != 14) || !res.m_block_color4 || (res.m_n != kNumPixels))
					case_fail("4-bit quantized average got (%u,%u,%u) color4=%d n=%u (expected (7,12,14) color4=1 n=%u)",
						res.m_block_color_unscaled.r, res.m_block_color_unscaled.g, res.m_block_color_unscaled.b, (int)res.m_block_color4, res.m_n, kNumPixels);
			}

			// 3. Order-independent exact average on mixed cluster: 200k*(255,255,255) + 200k*(247,247,247) -> exact avg 251 -> base5 (31,31,31) with 0 error.
			for (uint32_t i = 0; i < kNumPixels / 2; i++)
				pixels[i].set(255, 255, 255, 255);
			for (uint32_t i = kNumPixels / 2; i < kNumPixels; i++)
				pixels[i].set(247, 247, 247, 255);
			basisu::etc1_optimizer::results res_a;
			if (!run_opt(false, true, res_a))
				case_fail("mixed cluster (order A) etc1_optimizer::compute() failed");

			for (uint32_t i = 0; i < kNumPixels / 2; i++)
				pixels[i].set(247, 247, 247, 255);
			for (uint32_t i = kNumPixels / 2; i < kNumPixels; i++)
				pixels[i].set(255, 255, 255, 255);
			basisu::etc1_optimizer::results res_b;
			if (!run_opt(false, true, res_b))
				case_fail("mixed cluster (order B) etc1_optimizer::compute() failed");

			if ((res_a.m_error != 0) || (res_b.m_error != 0) ||
				(res_a.m_block_color_unscaled.r != 31) || (res_a.m_block_color_unscaled.g != 31) || (res_a.m_block_color_unscaled.b != 31) ||
				(res_b.m_block_color_unscaled.r != 31) || (res_b.m_block_color_unscaled.g != 31) || (res_b.m_block_color_unscaled.b != 31) ||
				(res_a.m_block_inten_table != res_b.m_block_inten_table))
			{
				case_fail("mixed cluster expected (31,31,31) err=0 in both orders; got A=(%u,%u,%u) tbl=%u err=%llu, B=(%u,%u,%u) tbl=%u err=%llu",
					res_a.m_block_color_unscaled.r, res_a.m_block_color_unscaled.g, res_a.m_block_color_unscaled.b, res_a.m_block_inten_table, (unsigned long long)res_a.m_error,
					res_b.m_block_color_unscaled.r, res_b.m_block_color_unscaled.g, res_b.m_block_color_unscaled.b, res_b.m_block_inten_table, (unsigned long long)res_b.m_error);
			}

			// 4. Defensive check on etc1_optimizer::results default init, clear(), null-pointer operator=, and self-assignment.
			{
				basisu::etc1_optimizer::results r_empty;
				if ((r_empty.m_error != 0) || (r_empty.m_n != 0) || (r_empty.m_pSelectors != nullptr) || r_empty.m_block_color4)
					case_fail("default-constructed etc1_optimizer::results was not zero-initialized");

				uint8_t dst_sel[4] = { 1, 2, 3, 4 };
				basisu::etc1_optimizer::results r_dst;
				r_dst.m_n = 4;
				r_dst.m_pSelectors = dst_sel;

				basisu::etc1_optimizer::results r_null_src;
				r_null_src.m_n = 4; // non-zero count with null pointer must not dereference or call memmove
				r_null_src.m_pSelectors = nullptr;
				r_null_src.m_error = 42;
				r_dst = r_null_src;
				if ((r_dst.m_error != 42) || (dst_sel[0] != 1) || (dst_sel[3] != 4))
					case_fail("results::operator= with null rhs.m_pSelectors misbehaved");

				r_null_src = r_dst; // null destination pointer must not dereference
				r_dst = *(&r_dst);  // self-assignment must be a no-op

				uint8_t src_sel[4] = { 9, 8, 7, 6 };
				basisu::etc1_optimizer::results r_src;
				r_src.m_n = 4;
				r_src.m_pSelectors = src_sel;
				r_src.m_error = 7;
				r_dst = r_src;
				if ((r_dst.m_error != 7) || (dst_sel[0] != 9) || (dst_sel[3] != 6))
					case_fail("results::operator= valid selector copy failed");
			}

			case_end();
		}

#if BASISU_ASTCG_ENABLE_SELF_TESTS
		if (case_begin("util/astcg/simd_parity"))
		{
			if (!basisu::astcg::run_simd_parity_self_tests())
				case_fail("astcg::run_simd_parity_self_tests() returned false");
			case_end();
		}
		if (case_begin("util/astcg/angular_align"))
		{
			if (!basisu::astcg::run_angular_align_self_tests())
				case_fail("astcg::run_angular_align_self_tests() returned false");
			case_end();
		}
		if (case_begin("util/astcg/robustness"))
		{
			if (!basisu::astcg::run_robustness_self_tests())
				case_fail("astcg::run_robustness_self_tests() returned false");
			case_end();
		}
#endif
	}
}
