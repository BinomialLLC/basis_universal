// File: basisu_tool_gen_astc.h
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
#pragma once

#include "encoder/basisu_astc_ldr_common.h"
#include <string>

namespace basisu
{
	struct gen_random_astc_options
	{
		std::string m_output_prefix;
		uint32_t m_block_width = 4;
		uint32_t m_block_height = 4;
		uint32_t m_blocks_x = 64;
		uint32_t m_blocks_y = 64;
		uint64_t m_seed = 1;

		astc_ldr::random_log_astc_block_params m_params;

		// Explicit constraint tracking flags (for clean contradiction detection & intuitive void-extent suppression)
		bool m_single_plane_only = false;
		bool m_dual_plane_only = false;
		bool m_no_void_extent = false;
		bool m_void_extent_only = false;
		bool m_no_suboptimal = false;
		bool m_suboptimal_only = false;
		bool m_no_mixed_cems = false;
		bool m_mixed_cems_only = false;
		bool m_explicit_non_void_filter = false;
	};

	// Parses -gen_random_astc* CLI options (also accepts -astc_blk_size as alias for -gen_random_astc_blk).
	// Returns true if pArg was recognized (setting out_parse_error on invalid syntax/values, and out_enable_mode when -gen_random_astc is seen).
	bool parse_gen_random_astc_option(
		const char** arg_v,
		const char* pArg,
		int arg_index,
		int num_remaining_args,
		int& arg_count,
		gen_random_astc_options& opts,
		bool& out_enable_mode,
		bool& out_parse_error);

	// Executes -gen_random_astc mode: generates blocks, writes <prefix>.astc + <prefix>.png (+ <prefix>.exr for HDR/mixed),
	// verifies 100% pack/unpack/decode validity, and prints a coverage histogram.
	bool run_gen_random_astc_mode(
		const gen_random_astc_options& opts,
		const std::string& output_path,
		bool srgb_decode_mode);
} // namespace basisu
