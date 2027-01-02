// File: basisu_tool_gen_astc.cpp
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
// Dedicated CLI tool mode (-gen_random_astc) that generates a 100% valid, packable random
// ASTC or XUASTC .astc texture + decoded .png (and .exr for HDR/mixed) using
// basisu::astc_ldr::random_astc_block_sampler.
// Keep exception-free and RTTI-free (WASI builds compile with -fno-exceptions -fno-rtti).

#include "basisu_tool_gen_astc.h"
#include "encoder/basisu_comp.h"
#include "encoder/basisu_gpu_texture.h"
#include "encoder/basisu_enc.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <cerrno>
#include <algorithm>

namespace basisu
{
	static bool str_eq_ci(const char* a, const char* b)
	{
		while (*a && *b)
		{
			unsigned char ca = (unsigned char)*a++;
			unsigned char cb = (unsigned char)*b++;
			if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca - 'A' + 'a');
			if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb - 'A' + 'a');
			if (ca != cb) return false;
		}
		return (*a == '\0') && (*b == '\0');
	}

	static bool opt_eq_ci(const char* pArg, const char* opt_single_dash)
	{
		if (!pArg || !opt_single_dash)
			return false;
		// P1-2: accept both -opt and --opt (matching basisu_tool.cpp::opt_match)
		if ((pArg[0] == '-') && (pArg[1] == '-') && (pArg[2] != '\0') && (pArg[2] != '-'))
			pArg++;
		return str_eq_ci(pArg, opt_single_dash);
	}

	static bool parse_u64_strict(const char* pStr, uint64_t& out_val, bool allow_hex)
	{
		// P1-3: reject leading whitespace, signs, and implicit octal (only decimal, or explicit 0x/0X when allow_hex).
		if (!pStr || !pStr[0])
			return false;
		if (pStr[0] < '0' || pStr[0] > '9')
			return false;

		int base = 10;
		const char* pDigits = pStr;
		if (allow_hex && pStr[0] == '0' && (pStr[1] == 'x' || pStr[1] == 'X'))
		{
			base = 16;
			pDigits = pStr + 2;
			if (!pDigits[0])
				return false;
		}
		for (const char* q = pDigits; *q; q++)
		{
			const bool is_dec = (*q >= '0' && *q <= '9');
			const bool is_hex = is_dec || (*q >= 'a' && *q <= 'f') || (*q >= 'A' && *q <= 'F');
			if (base == 10 ? !is_dec : !is_hex)
				return false;
		}

		char* pEnd = nullptr;
		errno = 0;
		unsigned long long v = strtoull(pDigits, &pEnd, base);
		if (errno != 0 || !pEnd || *pEnd != '\0')
			return false;
		out_val = (uint64_t)v;
		return true;
	}

	static bool parse_u32_strict(const char* pStr, uint32_t& out_val)
	{
		uint64_t v = 0;
		if (!parse_u64_strict(pStr, v, false) || v > UINT32_MAX)
			return false;
		out_val = (uint32_t)v;
		return true;
	}

	// Parses "WxH" (e.g. "6x6", "64x64")
	static bool parse_wxh(const char* pStr, uint32_t& out_w, uint32_t& out_h)
	{
		if (!pStr)
			return false;
		const char* px = strchr(pStr, 'x');
		if (!px)
			px = strchr(pStr, 'X');
		if (!px || px == pStr || px[1] == '\0')
			return false;

		std::string sw(pStr, (size_t)(px - pStr));
		std::string sh(px + 1);
		return parse_u32_strict(sw.c_str(), out_w) && parse_u32_strict(sh.c_str(), out_h);
	}

	// Parses "N" or "MIN-MAX"
	static bool parse_u32_range(const char* pStr, uint32_t& out_lo, uint32_t& out_hi)
	{
		if (!pStr || !pStr[0])
			return false;
		const char* pd = strchr(pStr, '-');
		if (!pd)
		{
			uint32_t v = 0;
			if (!parse_u32_strict(pStr, v))
				return false;
			out_lo = out_hi = v;
			return true;
		}
		if (pd == pStr || pd[1] == '\0')
			return false;
		std::string slo(pStr, (size_t)(pd - pStr));
		std::string shi(pd + 1);
		return parse_u32_strict(slo.c_str(), out_lo) && parse_u32_strict(shi.c_str(), out_hi) && (out_lo <= out_hi);
	}

	// Parses comma-separated list of integers or ranges (e.g. "0,1,4-6,12") into a bitmask of bits [0..max_bit].
	static bool parse_bitmask_list(const char* pStr, uint32_t max_bit, uint32_t& out_mask)
	{
		if (!pStr || !pStr[0])
			return false;
		uint32_t mask = 0;
		const char* p = pStr;
		while (*p)
		{
			const char* comma = strchr(p, ',');
			std::string tok = comma ? std::string(p, (size_t)(comma - p)) : std::string(p);
			uint32_t lo = 0, hi = 0;
			if (!parse_u32_range(tok.c_str(), lo, hi) || hi > max_bit)
				return false;
			for (uint32_t v = lo; v <= hi; v++)
				mask |= (1u << v);
			if (!comma)
				break;
			p = comma + 1;
			if (!*p)
				return false;
		}
		out_mask = mask;
		return mask != 0u;
	}

	// Parses "<MINW-MAXW>x<MINH-MAXH>" or "<W>x<H>"
	static bool parse_grid_bounds(const char* pStr, uint32_t& min_w, uint32_t& max_w, uint32_t& min_h, uint32_t& max_h)
	{
		if (!pStr)
			return false;
		const char* px = strchr(pStr, 'x');
		if (!px)
			px = strchr(pStr, 'X');
		if (!px || px == pStr || px[1] == '\0')
			return false;
		std::string sw(pStr, (size_t)(px - pStr));
		std::string sh(px + 1);
		return parse_u32_range(sw.c_str(), min_w, max_w) && parse_u32_range(sh.c_str(), min_h, max_h);
	}

	bool parse_gen_random_astc_option(
		const char** arg_v,
		const char* pArg,
		int arg_index,
		int num_remaining_args,
		int& arg_count,
		gen_random_astc_options& opts,
		bool& out_enable_mode,
		bool& out_parse_error)
	{
		auto need_arg = [&](const char* opt_name) -> bool
		{
			if (num_remaining_args < 1)
			{
				error_printf("Not enough parameters for option %s\n", opt_name);
				out_parse_error = true;
				return false;
			}
			return true;
		};

		if (opt_eq_ci(pArg, "-gen_random_astc"))
		{
			if (!need_arg(pArg)) return true;
			opts.m_output_prefix = arg_v[arg_index + 1];
			out_enable_mode = true;
			arg_count++;
			return true;
		}
		if (opt_eq_ci(pArg, "-gen_random_astc_mode"))
		{
			if (!need_arg(pArg)) return true;
			const char* m = arg_v[arg_index + 1];
			if (str_eq_ci(m, "astc_ldr") || str_eq_ci(m, "astc") || str_eq_ci(m, "ldr"))
				opts.m_params.m_mode = astc_ldr::cRandomASTCModeFullLDR;
			else if (str_eq_ci(m, "xuastc_ldr") || str_eq_ci(m, "xuastc"))
				opts.m_params.m_mode = astc_ldr::cRandomASTCModeXUASTCLDR;
			else if (str_eq_ci(m, "astc_hdr") || str_eq_ci(m, "hdr"))
				opts.m_params.m_mode = astc_ldr::cRandomASTCModeFullHDR;
			else if (str_eq_ci(m, "astc_mixed") || str_eq_ci(m, "mixed"))
				opts.m_params.m_mode = astc_ldr::cRandomASTCModeFullMixed;
			else
			{
				error_printf("Invalid -gen_random_astc_mode \"%s\" (expected astc_ldr, xuastc_ldr, astc_hdr, or astc_mixed)\n", m);
				out_parse_error = true;
				return true;
			}
			arg_count++;
			return true;
		}
		if (opt_eq_ci(pArg, "-gen_random_astc_blk") || opt_eq_ci(pArg, "-astc_blk_size"))
		{
			if (!need_arg(pArg)) return true;
			uint32_t bw = 0, bh = 0;
			if (!parse_wxh(arg_v[arg_index + 1], bw, bh) || !astc_helpers::is_valid_block_size(bw, bh))
			{
				error_printf("Invalid ASTC block size \"%s\" for %s (valid: 4x4, 5x4, 5x5, 6x5, 6x6, 8x5, 8x6, 10x5, 10x6, 8x8, 10x8, 10x10, 12x10, 12x12)\n",
					arg_v[arg_index + 1], pArg);
				out_parse_error = true;
				return true;
			}
			opts.m_block_width = bw;
			opts.m_block_height = bh;
			arg_count++;
			return true;
		}
		if (opt_eq_ci(pArg, "-gen_random_astc_blocks"))
		{
			if (!need_arg(pArg)) return true;
			uint32_t bx = 0, by = 0;
			if (!parse_wxh(arg_v[arg_index + 1], bx, by) || (bx == 0u) || (by == 0u))
			{
				error_printf("Invalid block grid dimensions \"%s\" for %s (expected BxH, e.g. 64x64)\n", arg_v[arg_index + 1], pArg);
				out_parse_error = true;
				return true;
			}
			opts.m_blocks_x = bx;
			opts.m_blocks_y = by;
			arg_count++;
			return true;
		}
		if (opt_eq_ci(pArg, "-gen_random_astc_seed"))
		{
			if (!need_arg(pArg)) return true;
			if (!parse_u64_strict(arg_v[arg_index + 1], opts.m_seed, true))
			{
				error_printf("Invalid 64-bit unsigned seed \"%s\" for %s\n", arg_v[arg_index + 1], pArg);
				out_parse_error = true;
				return true;
			}
			arg_count++;
			return true;
		}
		if (opt_eq_ci(pArg, "-gen_random_astc_hdr_pct"))
		{
			if (!need_arg(pArg)) return true;
			uint32_t pct = 0;
			if (!parse_u32_strict(arg_v[arg_index + 1], pct) || (pct > 100u))
			{
				error_printf("Invalid -gen_random_astc_hdr_pct \"%s\" (expected 0..100)\n", arg_v[arg_index + 1]);
				out_parse_error = true;
				return true;
			}
			opts.m_params.m_hdr_pct = pct;
			arg_count++;
			return true;
		}
		if (opt_eq_ci(pArg, "-gen_random_astc_forbid_hdr_nan_inf_neg"))
		{
			opts.m_params.m_forbid_hdr_nan_inf_neg = true;
			return true;
		}
		if (opt_eq_ci(pArg, "-gen_random_astc_allow_hdr_nan_inf_neg"))
		{
			opts.m_params.m_forbid_hdr_nan_inf_neg = false;
			return true;
		}
		if (opt_eq_ci(pArg, "-gen_random_astc_parts"))
		{
			if (!need_arg(pArg)) return true;
			uint32_t lo = 0, hi = 0;
			if (!parse_u32_range(arg_v[arg_index + 1], lo, hi) || (lo < 1u) || (hi > 4u))
			{
				error_printf("Invalid -gen_random_astc_parts \"%s\" (expected N or MIN-MAX in [1..4])\n", arg_v[arg_index + 1]);
				out_parse_error = true;
				return true;
			}
			opts.m_params.m_min_partitions = lo;
			opts.m_params.m_max_partitions = hi;
			if (lo >= 2u)
				opts.m_explicit_non_void_filter = true;
			arg_count++;
			return true;
		}
		if (opt_eq_ci(pArg, "-gen_random_astc_single_plane_only"))
		{
			opts.m_single_plane_only = true;
			opts.m_params.m_allow_single_plane = true;
			opts.m_params.m_allow_dual_plane = false;
			return true;
		}
		if (opt_eq_ci(pArg, "-gen_random_astc_dual_plane_only"))
		{
			opts.m_dual_plane_only = true;
			opts.m_params.m_allow_single_plane = false;
			opts.m_params.m_allow_dual_plane = true;
			opts.m_explicit_non_void_filter = true;
			return true;
		}
		if (opt_eq_ci(pArg, "-gen_random_astc_ccs"))
		{
			if (!need_arg(pArg)) return true;
			uint32_t mask = 0;
			if (!parse_bitmask_list(arg_v[arg_index + 1], 3u, mask))
			{
				error_printf("Invalid -gen_random_astc_ccs \"%s\" (expected comma list/ranges in 0..3, e.g. 3 or 0,1,2)\n", arg_v[arg_index + 1]);
				out_parse_error = true;
				return true;
			}
			opts.m_params.m_allowed_ccs_mask = mask;
			opts.m_explicit_non_void_filter = true;
			arg_count++;
			return true;
		}
		if (opt_eq_ci(pArg, "-gen_random_astc_no_void_extent"))
		{
			opts.m_no_void_extent = true;
			opts.m_params.m_allow_void_extent = false;
			return true;
		}
		if (opt_eq_ci(pArg, "-gen_random_astc_void_extent_only"))
		{
			opts.m_void_extent_only = true;
			opts.m_params.m_only_void_extent = true;
			return true;
		}
		if (opt_eq_ci(pArg, "-gen_random_astc_cems"))
		{
			if (!need_arg(pArg)) return true;
			uint32_t mask = 0;
			if (!parse_bitmask_list(arg_v[arg_index + 1], 15u, mask))
			{
				error_printf("Invalid -gen_random_astc_cems \"%s\" (expected comma list/ranges in 0..15, e.g. 0,1,4,5 or 8,12)\n", arg_v[arg_index + 1]);
				out_parse_error = true;
				return true;
			}
			opts.m_params.m_allowed_cem_mask = mask;
			opts.m_explicit_non_void_filter = true;
			arg_count++;
			return true;
		}
		if (opt_eq_ci(pArg, "-gen_random_astc_no_optimal"))
		{
			opts.m_params.m_allow_homogeneous_optimal = false;
			return true;
		}
		if (opt_eq_ci(pArg, "-gen_random_astc_no_suboptimal"))
		{
			opts.m_no_suboptimal = true;
			opts.m_params.m_allow_suboptimal_cem = false;
			return true;
		}
		if (opt_eq_ci(pArg, "-gen_random_astc_suboptimal_only"))
		{
			opts.m_suboptimal_only = true;
			opts.m_explicit_non_void_filter = true;
			return true;
		}
		if (opt_eq_ci(pArg, "-gen_random_astc_no_mixed_cems"))
		{
			opts.m_no_mixed_cems = true;
			opts.m_params.m_allow_heterogeneous_cems = false;
			return true;
		}
		if (opt_eq_ci(pArg, "-gen_random_astc_mixed_cems_only"))
		{
			opts.m_mixed_cems_only = true;
			opts.m_explicit_non_void_filter = true;
			return true;
		}
		if (opt_eq_ci(pArg, "-gen_random_astc_weight_ise"))
		{
			if (!need_arg(pArg)) return true;
			uint32_t mask = 0;
			if (!parse_bitmask_list(arg_v[arg_index + 1], 11u, mask))
			{
				error_printf("Invalid -gen_random_astc_weight_ise \"%s\" (expected N, MIN-MAX, or comma list in 0..11)\n", arg_v[arg_index + 1]);
				out_parse_error = true;
				return true;
			}
			opts.m_params.m_allowed_weight_ise_mask = mask;
			opts.m_explicit_non_void_filter = true;
			arg_count++;
			return true;
		}
		if (opt_eq_ci(pArg, "-gen_random_astc_grid"))
		{
			if (!need_arg(pArg)) return true;
			uint32_t min_w = 2, max_w = 12, min_h = 2, max_h = 12;
			if (!parse_grid_bounds(arg_v[arg_index + 1], min_w, max_w, min_h, max_h) ||
				(min_w < 2u) || (max_w > 12u) || (min_h < 2u) || (max_h > 12u))
			{
				error_printf("Invalid -gen_random_astc_grid \"%s\" (expected <MINW-MAXW>x<MINH-MAXH> or <W>x<H> in [2..12])\n", arg_v[arg_index + 1]);
				out_parse_error = true;
				return true;
			}
			opts.m_params.m_min_grid_width = min_w;
			opts.m_params.m_max_grid_width = max_w;
			opts.m_params.m_min_grid_height = min_h;
			opts.m_params.m_max_grid_height = max_h;
			opts.m_explicit_non_void_filter = true;
			arg_count++;
			return true;
		}

		return false;
	}

	static inline uint8_t hdr_float_to_srgb_preview_u8(float x)
	{
		// P1-9: clamp non-finite and negative values before Reinhard tone-mapping so -1.0f never divides by 0.
		if (!std::isfinite(x) || x <= 0.0f)
			return 0u;
		const float mapped = x / (1.0f + x);
		const float srgb = (mapped <= 0.0031308f) ? (12.92f * mapped) : (1.055f * powf(mapped, 1.0f / 2.4f) - 0.055f);
		const int iv = (int)floorf(clamp<float>(srgb, 0.0f, 1.0f) * 255.0f + 0.5f);
		return (uint8_t)clamp<int>(iv, 0, 255);
	}

	static inline uint8_t hdr_alpha_to_u8(float a)
	{
		if (!std::isfinite(a) || a <= 0.0f)
			return 0u;
		if (a >= 1.0f)
			return 255u;
		return (uint8_t)clamp<int>((int)floorf(a * 255.0f + 0.5f), 0, 255);
	}

	static const char* random_mode_name(astc_ldr::random_log_astc_block_mode m)
	{
		switch (m)
		{
		case astc_ldr::cRandomASTCModeFullLDR:   return "astc_ldr";
		case astc_ldr::cRandomASTCModeXUASTCLDR: return "xuastc_ldr";
		case astc_ldr::cRandomASTCModeFullHDR:   return "astc_hdr";
		case astc_ldr::cRandomASTCModeFullMixed: return "astc_mixed";
		default: return "unknown";
		}
	}

	bool run_gen_random_astc_mode(
		const gen_random_astc_options& opts_in,
		const std::string& output_path,
		bool srgb_decode_mode)
	{
		if (opts_in.m_output_prefix.empty())
		{
			error_printf("-gen_random_astc requires an output prefix or .astc filename\n");
			return false;
		}

		// Validate mutually contradictory CLI constraints up front.
		if (opts_in.m_single_plane_only && opts_in.m_dual_plane_only)
		{
			error_printf("-gen_random_astc: cannot combine -gen_random_astc_single_plane_only and -gen_random_astc_dual_plane_only\n");
			return false;
		}
		if (opts_in.m_no_void_extent && opts_in.m_void_extent_only)
		{
			error_printf("-gen_random_astc: cannot combine -gen_random_astc_no_void_extent and -gen_random_astc_void_extent_only\n");
			return false;
		}
		if (opts_in.m_suboptimal_only && opts_in.m_mixed_cems_only)
		{
			error_printf("-gen_random_astc: cannot combine -gen_random_astc_suboptimal_only and -gen_random_astc_mixed_cems_only\n");
			return false;
		}
		if (opts_in.m_no_suboptimal && opts_in.m_suboptimal_only)
		{
			error_printf("-gen_random_astc: cannot combine -gen_random_astc_no_suboptimal and -gen_random_astc_suboptimal_only\n");
			return false;
		}
		if (opts_in.m_no_mixed_cems && opts_in.m_mixed_cems_only)
		{
			error_printf("-gen_random_astc: cannot combine -gen_random_astc_no_mixed_cems and -gen_random_astc_mixed_cems_only\n");
			return false;
		}
		if (opts_in.m_void_extent_only && opts_in.m_explicit_non_void_filter)
		{
			error_printf("-gen_random_astc: -gen_random_astc_void_extent_only cannot be combined with non-void-extent filters (parts>=2, dual-plane, CCS, CEMs, suboptimal/mixed, weight ISE, or grid)\n");
			return false;
		}

		astc_ldr::random_log_astc_block_params params = opts_in.m_params;

		// P1-8: Apply intuitive CLI narrowing semantics for *_only & explicit non-void filters.
		if (opts_in.m_suboptimal_only)
		{
			params.m_min_partitions = std::max<uint32_t>(params.m_min_partitions, 2u);
			params.m_allow_homogeneous_optimal = false;
			params.m_allow_heterogeneous_cems = false;
			params.m_allow_suboptimal_cem = true;
			params.m_allow_void_extent = false;
		}
		if (opts_in.m_mixed_cems_only)
		{
			params.m_min_partitions = std::max<uint32_t>(params.m_min_partitions, 2u);
			params.m_allow_homogeneous_optimal = false;
			params.m_allow_suboptimal_cem = false;
			params.m_allow_heterogeneous_cems = true;
			params.m_allow_void_extent = false;
		}
		if (opts_in.m_explicit_non_void_filter && !opts_in.m_void_extent_only)
		{
			params.m_allow_void_extent = false;
		}

		const uint32_t bw = opts_in.m_block_width;
		const uint32_t bh = opts_in.m_block_height;
		const uint32_t bx = opts_in.m_blocks_x;
		const uint32_t by = opts_in.m_blocks_y;

		if (!astc_helpers::is_valid_block_size(bw, bh))
		{
			error_printf("-gen_random_astc: invalid block size %ux%u\n", bw, bh);
			return false;
		}

		const uint64_t pixel_w64 = (uint64_t)bx * (uint64_t)bw;
		const uint64_t pixel_h64 = (uint64_t)by * (uint64_t)bh;
		if ((pixel_w64 == 0ull) || (pixel_h64 == 0ull) ||
			(pixel_w64 > (uint64_t)BASISU_MAX_IMAGE_DIMENSION) ||
			(pixel_h64 > (uint64_t)BASISU_MAX_IMAGE_DIMENSION))
		{
			error_printf("-gen_random_astc: resulting image %llux%llu exceeds max image dimension %u\n",
				(unsigned long long)pixel_w64, (unsigned long long)pixel_h64, (uint32_t)BASISU_MAX_IMAGE_DIMENSION);
			return false;
		}

		const uint32_t pixel_w = (uint32_t)pixel_w64;
		const uint32_t pixel_h = (uint32_t)pixel_h64;

		astc_ldr::random_astc_block_sampler sampler;
		if (!sampler.init(bw, bh, params))
		{
			error_printf("-gen_random_astc: no valid packable ASTC/XUASTC configurations match the requested mode (%s), block size (%ux%u), and constraints!\n",
				random_mode_name(params.m_mode), bw, bh);
			return false;
		}

		// Compose output prefix (strip trailing .astc if present; reject empty basename; prepend -output_path if no dir/drive sep)
		std::string prefix = opts_in.m_output_prefix;
		if (prefix.size() >= 5u && str_eq_ci(prefix.c_str() + prefix.size() - 5u, ".astc"))
			prefix.resize(prefix.size() - 5u);
		if (prefix.empty() || prefix.back() == '/' || prefix.back() == '\\' || prefix.back() == ':')
		{
			error_printf("-gen_random_astc: output prefix \"%s\" has an empty filename\n", opts_in.m_output_prefix.c_str());
			return false;
		}

		if (!output_path.empty() && (prefix.find('/') == std::string::npos) && (prefix.find('\\') == std::string::npos) && (prefix.find(':') == std::string::npos))
		{
			std::string dir = output_path;
			if (!dir.empty() && dir.back() != '/' && dir.back() != '\\')
				dir.push_back('/');
			prefix = dir + prefix;
		}

		const std::string astc_filename = prefix + ".astc";
		const std::string png_filename  = prefix + ".png";
		const std::string exr_filename  = prefix + ".exr";

		const bool is_hdr_mode = (params.m_mode == astc_ldr::cRandomASTCModeFullHDR) || (params.m_mode == astc_ldr::cRandomASTCModeFullMixed);
		const astc_helpers::decode_mode ldr_dec_mode = srgb_decode_mode ? astc_helpers::cDecodeModeSRGB8 : astc_helpers::cDecodeModeLDR8;

		const uint64_t total_blocks = (uint64_t)bx * (uint64_t)by;
		basisu::vector<astc_helpers::astc_block> phys_blocks((size_t)total_blocks);

		image out_png(pixel_w, pixel_h);
		imagef out_exr;
		if (is_hdr_mode)
			out_exr.resize(pixel_w, pixel_h);

		// Coverage counters
		uint64_t cnt_void_ldr = 0, cnt_void_hdr = 0;
		uint64_t cnt_parts[5] = { 0 };
		uint64_t cnt_sp = 0, cnt_dp = 0;
		uint64_t cnt_ccs[4] = { 0 };
		uint64_t cnt_opt = 0, cnt_subopt = 0, cnt_hetero = 0, cnt_mixed_ldr_hdr = 0;
		uint64_t cnt_cem[16] = { 0 };
		uint64_t cnt_w_ise[12] = { 0 };
		uint64_t cnt_e_ise[21] = { 0 };
		bool grid_seen[13][13];
		memset(grid_seen, 0, sizeof(grid_seen));

		uint8_t blk_rgba8[astc_helpers::MAX_BLOCK_PIXELS * 4];
		basist::half_float blk_half[astc_helpers::MAX_BLOCK_PIXELS * 4];

		for (uint32_t by_i = 0; by_i < by; by_i++)
		{
			for (uint32_t bx_i = 0; bx_i < bx; bx_i++)
			{
				const uint64_t idx = (uint64_t)by_i * (uint64_t)bx + (uint64_t)bx_i;
				astc_helpers::log_astc_block log_blk;
				astc_helpers::astc_block phys_blk;

				if (!sampler.generate_packed(idx, opts_in.m_seed, log_blk, phys_blk, nullptr))
				{
					error_printf("-gen_random_astc: hard gate rejected generated block #%llu (seed=%llu)\n",
						(unsigned long long)idx, (unsigned long long)opts_in.m_seed);
					return false;
				}

				phys_blocks[(size_t)idx] = phys_blk;

				// Accumulate coverage statistics
				if (log_blk.m_solid_color_flag_ldr)
				{
					cnt_void_ldr++;
				}
				else if (log_blk.m_solid_color_flag_hdr)
				{
					cnt_void_hdr++;
				}
				else
				{
					cnt_parts[log_blk.m_num_partitions]++;
					if (log_blk.m_dual_plane)
					{
						cnt_dp++;
						cnt_ccs[log_blk.m_color_component_selector & 3u]++;
					}
					else
					{
						cnt_sp++;
					}

					cnt_w_ise[log_blk.m_weight_ise_range]++;
					cnt_e_ise[log_blk.m_endpoint_ise_range]++;
					grid_seen[log_blk.m_grid_width][log_blk.m_grid_height] = true;

					bool all_eq = true, any_ldr = false, any_hdr = false;
					for (uint32_t p = 0; p < log_blk.m_num_partitions; p++)
					{
						const uint8_t c = log_blk.m_color_endpoint_modes[p];
						cnt_cem[c]++;
						if (c != log_blk.m_color_endpoint_modes[0]) all_eq = false;
						if (astc_helpers::is_cem_ldr(c)) any_ldr = true; else any_hdr = true;
					}

					if (log_blk.m_num_partitions >= 2u)
					{
						if (!all_eq)
						{
							cnt_hetero++;
							if (any_ldr && any_hdr)
								cnt_mixed_ldr_hdr++;
						}
						else if (log_blk.m_uses_suboptimal_cem_encoding)
						{
							cnt_subopt++;
						}
						else
						{
							cnt_opt++;
						}
					}
				}

				// Decode block for .png (and .exr if HDR/mixed)
				if (!is_hdr_mode)
				{
					if (!astc_helpers::decode_block(log_blk, blk_rgba8, bw, bh, ldr_dec_mode))
					{
						error_printf("-gen_random_astc: decode_block(LDR) failed on block #%llu\n", (unsigned long long)idx);
						return false;
					}
					for (uint32_t y = 0; y < bh; y++)
					{
						for (uint32_t x = 0; x < bw; x++)
						{
							const uint8_t* pPx = blk_rgba8 + ((size_t)y * bw + x) * 4u;
							out_png(bx_i * bw + x, by_i * bh + y).set(pPx[0], pPx[1], pPx[2], pPx[3]);
						}
					}
				}
				else
				{
					if (!astc_helpers::decode_block(log_blk, blk_half, bw, bh, astc_helpers::cDecodeModeHDR16))
					{
						error_printf("-gen_random_astc: decode_block(HDR16) failed on block #%llu\n", (unsigned long long)idx);
						return false;
					}
					for (uint32_t y = 0; y < bh; y++)
					{
						for (uint32_t x = 0; x < bw; x++)
						{
							const basist::half_float* pH = blk_half + ((size_t)y * bw + x) * 4u;
							const float r = basist::half_to_float(pH[0]);
							const float g = basist::half_to_float(pH[1]);
							const float b = basist::half_to_float(pH[2]);
							const float a = basist::half_to_float(pH[3]);
							out_exr(bx_i * bw + x, by_i * bh + y).set(r, g, b, a);
							out_png(bx_i * bw + x, by_i * bh + y).set(
								hdr_float_to_srgb_preview_u8(r),
								hdr_float_to_srgb_preview_u8(g),
								hdr_float_to_srgb_preview_u8(b),
								hdr_alpha_to_u8(a));
						}
					}
				}
			}
		}

		// Write .astc file (pixel dimensions pixel_w x pixel_h!)
		if (!write_astc_file(astc_filename.c_str(), phys_blocks.data(), bw, bh, pixel_w, pixel_h))
		{
			error_printf("-gen_random_astc: failed writing \"%s\"\n", astc_filename.c_str());
			return false;
		}
		printf("Wrote .ASTC file \"%s\" (%ux%u pixels, %ux%u blocks of %ux%u, mode=%s, seed=%llu)\n",
			astc_filename.c_str(), pixel_w, pixel_h, bx, by, bw, bh,
			random_mode_name(params.m_mode), (unsigned long long)opts_in.m_seed);

		if (!save_png(png_filename, out_png))
		{
			error_printf("-gen_random_astc: failed writing \"%s\"\n", png_filename.c_str());
			return false;
		}
		printf("Wrote .PNG file  \"%s\" (%s)\n", png_filename.c_str(),
			is_hdr_mode ? "Reinhard sRGB preview" : (srgb_decode_mode ? "cDecodeModeSRGB8" : "cDecodeModeLDR8"));

		if (is_hdr_mode)
		{
			// P1-9 & P2-3: write 4-channel linear FP16 HALF EXR so HDR alpha CEMs (14/15) & void-extent alpha are preserved.
			if (!write_exr(exr_filename.c_str(), out_exr, 4, WRITE_EXR_LINEAR_HINT))
			{
				error_printf("-gen_random_astc: failed writing \"%s\"\n", exr_filename.c_str());
				return false;
			}
			printf("Wrote .EXR file  \"%s\" (4-channel linear FP16 HALF RGBA)\n", exr_filename.c_str());
		}

		// Print concise coverage summary
		uint32_t distinct_grids = 0;
		for (uint32_t gw = 2; gw <= 12; gw++)
			for (uint32_t gh = 2; gh <= 12; gh++)
				if (grid_seen[gw][gh]) distinct_grids++;

		printf("Coverage (%llu blocks, 0 failures):\n", (unsigned long long)total_blocks);
		printf("  Void-extent: LDR=%llu, HDR=%llu | Planes: SP=%llu, DP=%llu (CCS: %llu/%llu/%llu/%llu)\n",
			(unsigned long long)cnt_void_ldr, (unsigned long long)cnt_void_hdr,
			(unsigned long long)cnt_sp, (unsigned long long)cnt_dp,
			(unsigned long long)cnt_ccs[0], (unsigned long long)cnt_ccs[1], (unsigned long long)cnt_ccs[2], (unsigned long long)cnt_ccs[3]);
		printf("  Subsets: 1p=%llu, 2p=%llu, 3p=%llu, 4p=%llu | Multi-part CEM: opt=%llu, subopt=%llu, hetero=%llu (mixed LDR+HDR=%llu)\n",
			(unsigned long long)cnt_parts[1], (unsigned long long)cnt_parts[2], (unsigned long long)cnt_parts[3], (unsigned long long)cnt_parts[4],
			(unsigned long long)cnt_opt, (unsigned long long)cnt_subopt, (unsigned long long)cnt_hetero, (unsigned long long)cnt_mixed_ldr_hdr);
		printf("  Distinct grids hit: %u | CEMs[0..15]:", distinct_grids);
		for (uint32_t c = 0; c < 16u; c++)
			if (cnt_cem[c]) printf(" %u:%llu", c, (unsigned long long)cnt_cem[c]);
		printf("\n  Weight BISE[0..11]:");
		for (uint32_t w = 0; w < 12u; w++)
			if (cnt_w_ise[w]) printf(" %u:%llu", w, (unsigned long long)cnt_w_ise[w]);
		printf("\n  Endpoint BISE[4..20]:");
		for (uint32_t e = 4u; e <= 20u; e++)
			if (cnt_e_ise[e]) printf(" %u:%llu", e, (unsigned long long)cnt_e_ise[e]);
		printf("\n");

		return true;
	}
} // namespace basisu
