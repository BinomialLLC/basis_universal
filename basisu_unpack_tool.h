// basisu_unpack_tool.h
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
// basisu_unpack's shared declarations: the tool (basisu_unpack_tool.cpp), its devel commands (basisu_unpack_devel.cpp), the devel fuzzers
// (basisu_unpack_fuzz.cpp) and the self test (basisu_unpack_test*.cpp) are one program.
#pragma once

#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS (1)
#endif

#include "transcoder/basisu.h"
#include "encoder/basisu_enc.h"
#include "encoder/basisu_gpu_texture.h"
#include "encoder/basisu_tex_unpack.h"
#include "encoder/basisu_tex_pack.h"
#include "encoder/basisu_tex_pack_containers.h"
#include "transcoder/basisu_astc_helpers.h"
#include "transcoder/basisu_transcoder.h"
#include "transcoder/basisu_transcoder_internal.h"

#define MINIZ_HEADER_FILE_ONLY
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "encoder/basisu_miniz.h"

// The in-repo QOI codec (compiled in basisu_enc.cpp): declarations, for the self test's QOI checks.
#include "encoder/3rdparty/qoi.h"

#include "encoder/basisu_comp.h"

#include <math.h>
#include <stdarg.h>
#include <string>
#include <memory>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <functional>
#include <sys/types.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

using namespace basisu;

static inline uint32_t rd_le32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

// Option matching (basisu's): case-insensitive, and "--name" matches "-name".
static inline bool opt_match(const char* pArg, const char* pName)
{
	if (strcasecmp(pArg, pName) == 0)
		return true;
	if ((pArg[0] == '-') && (pArg[1] == '-') && (pName[0] == '-') && (strcasecmp(pArg + 1, pName) == 0))
		return true;
	return false;
}

inline const char* yes_no(bool b) { return b ? "yes" : "no"; }

// Text from a file (key names, KTXswizzle, metadata strings, notes and warnings quoting them) made safe for a terminal: bytes outside 32-126 and
// the backslash are printed as \xNN, so a crafted file can't send control or escape sequences (U3 review S6).
inline std::string escape_text(const char* p, size_t n)
{
	std::string s;
	for (size_t i = 0; i < n; i++)
	{
		const uint8_t c = (uint8_t)p[i];
		if ((c >= 32) && (c < 127) && (c != '\\'))
			s.push_back((char)c);
		else
			s += string_format("\\x%02X", c);
	}
	return s;
}
inline std::string escape_text(const std::string& s) { return escape_text(s.data(), s.size()); }
inline std::string escape_text(const char* p) { return p ? escape_text(p, strlen(p)) : std::string(); }

// ---- The command line (basisu_unpack_tool.cpp)
void print_usage();
int run_unpack_cli(int argc, const char** argv);		// the whole command line, in process (the self test calls it); returns the exit code

// ---- Devel commands (basisu_unpack_devel.cpp; undocumented, used by the rtenc_scripts suites)
struct reader_cli_options
{
	std::string m_output_path;
	bool m_verbose = false;
	bool m_debug = false;
	bool m_quiet = false;		// -quiet / -no_status_output: no status output (warnings still print, on stdout)
	int m_astc_srgb = -1;		// -astc_srgb / -astc_linear: the ASTC LDR decode profile (-1: the file's label)
	uint32_t m_max_kvd_bytes = 0;	// -max_kvd_bytes (0: the library default)
	bool m_dump_kvd = false;	// -dump_kvd

	// texture_unpacker options (U2b devel commands)
	bool m_no_transcoder = false;	// -no_transcoder
	int m_transcode_channel0 = -1, m_transcode_channel1 = -1;	// -transcode_channels
	uint32_t m_decode_flags = 0;	// -transcode_no_deblocking, -transcode_force_deblocking, -higher_quality_transcoding, -etc1s_hq_chroma_filtering, ...
	bool m_no_map_range = false;	// -no_map_range
	int m_astc_hdr = -1;			// -astc_hdr / -astc_ldr
	uint32_t m_max_threads = 1;		// -max_threads <n>, -no_multithreading
	unpack_format m_etcpak_dds_format = unpack_format::cInvalid;	// -etcpak_dds_format <etc1|etc2_rgb|etc2_r|etc2_rgba|etc2_rg> (plan section 30)
};

void print_metadata_list(const metadata_list& list, const char* pIndent);
void print_color_info(const texture_color_info& c, texture_container container);
void print_reader_info(texture_file_reader& r, const reader_cli_options& o);
bool reader_decode_image(texture_file_reader& r, uint32_t index, unpacked_image& img, std::string& err, int astc_srgb = -1);
bool reader_load(const char* pFilename, texture_file_reader& r, const reader_cli_options& o);
std::string reader_out_base(const char* pFilename, const reader_cli_options& o);
bool reader_info_cmd(const char* pFilename, const reader_cli_options& o);
bool write_f32_image(const std::string& fn, const unpacked_image& img);
bool reader_dump_cmd(const char* pFilename, const reader_cli_options& o);
bool to_f32_cmd(const char* pIn, const char* pOut);
unpack_params make_unpack_params(const reader_cli_options& o);
void print_unpacker_notes(const texture_unpacker& u);
bool unpacker_load(const char* pFilename, texture_unpacker& u, const reader_cli_options& o);
const char* unpacked_kind_name(unpacked_kind k);
void print_unpacker_info(texture_unpacker& u, const reader_cli_options& o);
bool unpacker_info_cmd(const char* pFilename, const reader_cli_options& o);
bool unpacker_dump_cmd(const char* pFilename, const reader_cli_options& o);
bool out_to_f32_cmd(const char* pIn, const char* pOut);
bool golden_hashes_cmd();

// The shared warning printing helpers, for texture_file_reader and texture_unpacker alike.
// Every warning goes to stdout through basisu's warning_printf() and prints even with -quiet / -no_status_output (they hide status
// output only); stderr is for errors only.
// A file read with a workaround for another tool's non-standard or malformed output (plan sections 27 and 30) gets its warning as soon
// as the file is loaded (or rejected): print_workaround_warnings(). print_other_warnings() prints the rest.
template<typename T>
inline void print_workaround_warnings(const T& r)
{
	for (uint32_t i = 0; i < r.get_warnings().size(); i++)
		if (r.is_workaround_warning(i))
			warning_printf("%s\n", escape_text(r.get_warnings()[i]).c_str());
}

template<typename T>
inline void print_other_warnings(const T& r)
{
	for (uint32_t i = 0; i < r.get_warnings().size(); i++)
		if (!r.is_workaround_warning(i))
			warning_printf("%s\n", escape_text(r.get_warnings()[i]).c_str());
}

// Key/value lines (texture_file_reader and texture_unpacker have the same calls).
template<typename T>
inline void print_key_values(const T& r, const char* pIndent = "")
{
	if (!r.get_num_key_values())
		return;
	printf("%sKey/values (%u):\n", pIndent, r.get_num_key_values());
	for (uint32_t k = 0; k < r.get_num_key_values(); k++)
	{
		const texture_key_value kv = r.get_key_value(k);
		// Text if printable (with an optional terminating NUL), else hex. Keys print at most 256 characters, escaped (escape_text()).
		bool text = true;
		for (uint32_t i = 0; i < kv.m_value_size; i++)
		{
			const uint8_t ch = kv.m_pValue[i];
			if (!((ch >= 32) && (ch < 127)) && !((ch == 0) && (i + 1 == kv.m_value_size)))
				text = false;
		}
		if (text)
			printf("%s  %s = \"%s\"\n", pIndent, escape_text(kv.m_pKey, strnlen(kv.m_pKey, 256)).c_str(), escape_text((const char*)kv.m_pValue,
				kv.m_value_size - ((kv.m_value_size && !kv.m_pValue[kv.m_value_size - 1]) ? 1 : 0)).c_str());
		else
		{
			printf("%s  %s = %u bytes:", pIndent, escape_text(kv.m_pKey, strnlen(kv.m_pKey, 256)).c_str(), kv.m_value_size);
			for (uint32_t i = 0; i < minimum<uint32_t>(kv.m_value_size, 64); i++)
				printf(" %02X", kv.m_pValue[i]);
			printf("%s\n", (kv.m_value_size > 64) ? " ..." : "");
		}
	}
}

// -dump_kvd (plan section 28.2): each key/value's raw value bytes, exactly as stored, to <base>_key<N>.txt (N = the entry's index, decimal from
// 0). No text from the file is in the name. quiet: no "Wrote" lines (status output). pCheck (optional):
// called with each file name before it's written; false (with an error message) refuses it and fails the dump (the CLI's output collision check).
template<typename T>
inline bool dump_key_values(const T& r, const std::string& base, bool quiet, const std::function<bool(const std::string&, std::string&)>* pCheck = nullptr)
{
	for (uint32_t k = 0; k < r.get_num_key_values(); k++)
	{
		const texture_key_value kv = r.get_key_value(k);
		const std::string fn = string_format("%s_key%u.txt", base.c_str(), k);
		std::string err;
		if (pCheck && !(*pCheck)(fn, err))
		{
			error_printf("%s\n", err.c_str());
			return false;
		}
		if (!write_data_to_file(fn.c_str(), kv.m_pValue, kv.m_value_size))
		{
			error_printf("Failed writing \"%s\"\n", fn.c_str());
			return false;
		}
		if (!quiet)
			printf("Wrote \"%s\" (%u bytes)\n", fn.c_str(), kv.m_value_size);
	}
	return true;
}

// ---- Fuzzing (basisu_unpack_fuzz.cpp) and the self test (basisu_unpack_test.cpp)
bool reader_fuzz(uint32_t seed, uint32_t iterations, const basisu::vector<std::string>& filenames, bool kv_only, bool use_unpacker);
bool run_self_test();
