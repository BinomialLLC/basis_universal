// basisu_pack_tool.cpp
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
// basisu_pack: packs source images into standard (non-supercompressed) GPU texture formats and writes them to standard
// containers: .ktx2 (the default), .ktx (KTX1), .dds and .astc (ASTC formats only, one file per 2D image). Not every
// format fits every container; pack() checks that. .pvr (PVR v3) is reserved: -container accepts it so the CLI stays
// stable, but the container isn't implemented yet and pack() rejects it. The .pvr container and removing "basisu -dds" aren't done yet.
//
// The source side reuses basis_compressor: it loads the images, applies the source-prep options (swizzle, resample,
// y flip, ...), generates or loads mipmaps, upconverts LDR to HDR for HDR outputs, and lays out the cubemap/array
// slices. For most formats it runs in process_source_images() mode (exactly like "basisu -dds") and never encodes;
// this tool then packs those slices with its own encoders (the real-time BC, BC6H, ETC/EAC and PVRTC1 encoders, or
// bc7e_scalar for BC7 with -bc7e_scalar; -astc_rt for ASTC 4x4, -astc_hdr_4x4_encoder rt for ASTC HDR 4x4) or
// converts them to the uncompressed formats. The other ASTC paths (ASTC LDR 4x4-12x12, ASTC HDR 4x4 and 6x6) run
// basis_compressor's own ASTC encoders (process(), into an uncompressed in-memory KTX2) and lift its blocks. Then the
// tool writes the container. Option names and semantics follow the basisu tool wherever they overlap.
#define _CRT_SECURE_NO_WARNINGS (1)

#include "transcoder/basisu.h"
#include "transcoder/basisu_transcoder.h"
#include "encoder/basisu_enc.h"
#include "encoder/basisu_metrics_fast.h"
#include "encoder/basisu_debug_build.h"
#include "encoder/basisu_comp.h"
#include "encoder/basisu_resampler_filters.h"
#include "encoder/basisu_tex_pack.h"
#include "encoder/basisu_tex_pack_containers.h"
#if BASISD_SUPPORT_KTX2_ZSTD
	#if defined(BASISU_ZSTD_HEADER)
		#include BASISU_ZSTD_HEADER
	#elif BASISD_USE_EXTERNAL_ZSTD
		#include <zstd.h>
	#else
		#include "zstd/zstd.h"
	#endif
	#if !defined(ZSTD_VERSION_NUMBER) || (ZSTD_VERSION_NUMBER < 10400)
		#error "Basis Universal requires Zstd 1.4.0 or later (ZSTD_VERSION_NUMBER >= 10400)"
	#endif
#endif

#include <initializer_list>
#include <map>
#include <string>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

using namespace basisu;

// Set BASISU_CATCH_EXCEPTIONS to 1 to have main() catch exceptions (same switch as basisu_tool.cpp).
#ifndef BASISU_CATCH_EXCEPTIONS
	#define BASISU_CATCH_EXCEPTIONS 0
#endif

// Keep in sync with BASISU_TOOL_VERSION in basisu_tool.cpp (both tools ship together).
#define BASISU_PACK_TOOL_VERSION "3.00.00"

//-----------------------------------------------------------------------------------
// Output containers. DDS, KTX, KTX2 and ASTC are implemented; PVR is accepted by the parser (so the CLI is stable) but
// isn't implemented yet, and pack() rejects it.

enum pack_container
{
	cPackContainerInvalid = -1,
	cPackContainerDDS,
	cPackContainerKTX,
	cPackContainerKTX2,
	cPackContainerASTC,
	cPackContainerPVR,
	cPackContainerTotal
};

struct pack_container_info
{
	const char* m_pName;
	const char* m_pExt;
	const char* m_pLabel;
	bool m_implemented;
};

static const pack_container_info g_containers[] =
{
	{ "dds",  ".dds",  "DDS",  true },
	{ "ktx",  ".ktx",  "KTX",  true },
	{ "ktx2", ".ktx2", "KTX2", true },
	{ "astc", ".astc", "ASTC", true },
	{ "pvr",  ".pvr",  "PVR",  false }
};
static_assert(std::size(g_containers) == (size_t)cPackContainerTotal, "g_containers out of sync with pack_container");

static pack_container parse_container(const char* pName)
{
	if (pName[0] == '.')
		pName++;
	for (uint32_t i = 0; i < (uint32_t)std::size(g_containers); i++)
		if (strcasecmp(pName, g_containers[i].m_pName) == 0)
			return (pack_container)i;
	return cPackContainerInvalid;
}

static bool container_is_implemented(pack_container c)
{
	return ((uint32_t)c < (uint32_t)std::size(g_containers)) && g_containers[c].m_implemented;
}

//-----------------------------------------------------------------------------------
// Option matching, copied from basisu_tool.cpp so both tools accept the same spellings: case-insensitive, and the
// canonical "-name" also matches "--name".

static inline bool opt_match(const char* pArg, const char* pName)
{
	if (strcasecmp(pArg, pName) == 0)
		return true;
	if ((pArg[0] == '-') && (pArg[1] == '-') && (pName[0] == '-') && (strcasecmp(pArg + 1, pName) == 0))
		return true;
	return false;
}

//-----------------------------------------------------------------------------------
// Parsed command line state.

struct pack_options
{
	basis_compressor_params m_comp_params;

	basisu::vector<std::string> m_input_filenames;
	basisu::vector<std::string> m_input_alpha_filenames;

	std::string m_multifile_printf;
	uint32_t m_multifile_first = 0;
	uint32_t m_multifile_num = 0;

	std::string m_output_filename;
	std::string m_output_path;

	std::string m_format_token;							// -format / -dds_format (empty = default bc7, with a warning, like basisu -dds)
	pack_container m_container = cPackContainerInvalid;	// -container (invalid = not given; resolved later)

	dds_export_params m_dds_params;						// encoder knobs and the header sRGB hint (m_format is filled in later)

	uint32_t m_max_threads = 1024;
	int m_quality_level = -1;							// -quality [1,100]
	int m_effort_level = -1;							// -effort [0,10]

	bool m_ktx2_zstd = true;							// -ktx2_no_zstandard (KTX2 container, P2)
	int m_ktx2_zstd_level = 6;							// -ktx2_zstandard_level (KTX2 container, P2)

	int m_mip_srgb_override = -1;						// -mip_srgb (1) / -mip_linear (0): wins over -srgb/-linear/-photo/-normal_map in any order
	bool m_unpack_png = false;							// -unpack_png: write each decoded subresource as .png (LDR) / .exr (HDR)
	bool m_zstd_size_stats = true;						// -no_zstd_stats / -no_size_stats: skip Zstd compressibility & bits/texel stats

	bool m_dev_ktx1_legacy_writer = false;				// -dev_ktx1_legacy_writer: write KTX1 through create_ktx_texture_file() (test oracle)
	bool m_dev_encode_time = false;						// -dev_encode_time: print ONLY ENCODE_MS: X.XXX to stdout (pure pack_texture() time; offline ASTC includes Stage 1 decode/mipgen/KTX2 build)

	bool m_explicit_srgb_preset = false;				// -srgb/-photo were given explicitly (for the "HDR is always linear" note)

	bool m_ensure_div4_replicate_given = false;			// -ensure_divisible_by_4_replicate (only one of the three may be given)
	bool m_ensure_div4_resize_given = false;			// -ensure_divisible_by_4_resize
	bool m_ensure_div4_point_given = false;				// -ensure_divisible_by_4_point
	bool m_separate_rg_active = false;					// -separate_rg_to_color_alpha active (cleared by an explicit -swizzle)

	// Explicit option / preset-overwrite tracking for ignored-option warnings (so presets like -normal_map never false-positive).
	bool m_weights_explicit = false;
	uint32_t m_weights_explicit_vals[4] = { 1, 1, 1, 1 };
	std::string m_weights_overwritten_by;
	bool m_astc_sharpen_explicit = false;
	std::string m_astc_sharpen_overwritten_by;
	std::string m_astc_deblocking_overwritten_by;
	bool m_multifile_first_given = false;
	bool m_multifile_num_given = false;
	bool m_etc2_hq_explicit = false;
	bool m_eac_hq_explicit = false;
	bool m_etc_fast_given = false;
	bool m_hdr_6x6_no_gaussian_given = false;
	bool m_hdr_6x6_gaussian1_given = false;
	bool m_hdr_6x6_gaussian2_given = false;
	bool m_hdr_6x6_extra_pats_overwritten = false;
	bool m_hdr_6x6_bf_pats_overwritten = false;
	bool m_hdr_6x6_comp_levels_overwritten = false;
	bool m_astc_hdr_4x4_rt_opt_given = false;			// any -astc_hdr_rt_* option was given

	// Parameter key -> the option that last set it, for the -debug dump ("default" if absent).
	std::map<std::string, std::string> m_sources;

	// Where the input filenames came from, for the -debug dump: e.g. "-file + positional + @listfile".
	std::string m_input_sources;

	void note_input_source(const char* pName, const char* pFilename)
	{
		const char* pSrc = (pFilename && (pFilename[0] == '@')) ? "@listfile" : pName;
		if (std::string(" + " + m_input_sources + " + ").find(std::string(" + ") + pSrc + " + ") != std::string::npos)
			return;
		if (m_input_sources.size())
			m_input_sources += " + ";
		m_input_sources += pSrc;
	}

	pack_options()
	{
		// Same tool defaults as basisu's command_line_params constructor.
		m_comp_params.m_uastc_hdr_4x4_options.set_quality_level(uastc_hdr_4x4_codec_options::cDefaultLevel);
		m_comp_params.m_perceptual = true;
		m_comp_params.m_ktx2_and_basis_srgb_transfer_function = true;
	}

	const char* source_of(const char* pKey) const
	{
		auto it = m_sources.find(pKey);
		return (it == m_sources.end()) ? "default" : it->second.c_str();
	}
};

//-----------------------------------------------------------------------------------
// The option table. Each entry: names (canonical first, then aliases), number of following arguments, the parameter
// keys it sets (comma separated; used only by the -debug dump to say where each value came from), and the handler.

typedef bool (*pack_opt_handler)(pack_options& o, const char* pOpt, const char* const* pArgs, std::string& err);

struct pack_opt_def
{
	const char* m_names[5];	// canonical name first, then aliases; unused entries are nullptr
	uint32_t m_num_args;
	const char* m_pKeys;
	pack_opt_handler m_handler;
};

#define PACK_OPT_HANDLER [](pack_options& o, const char* pOpt, const char* const* a, std::string& err) -> bool

static void set_srgb_source_data(pack_options& o, bool srgb, const char* pPreset)
{
	// Same as basisu's -srgb/-linear presets: the source data's colorspace (error metrics, mip filtering, the
	// default header hint) and the matching LDR channel weights.
	o.m_comp_params.set_srgb_options(srgb);
	o.m_comp_params.set_ldr_srgb_channel_weights(srgb);
	if (o.m_weights_explicit)
		o.m_weights_overwritten_by = pPreset;
}

static const pack_opt_def g_pack_opts[] =
{
	// ---- Inputs
	{ { "-file" }, 1, "inputs", PACK_OPT_HANDLER { (void)pOpt; (void)err; o.m_input_filenames.push_back(a[0]); o.note_input_source("-file", a[0]); return true; } },
	{ { "-alpha_file" }, 1, "alpha_inputs", PACK_OPT_HANDLER { (void)pOpt; (void)err; o.m_input_alpha_filenames.push_back(a[0]); return true; } },
	{ { "-multifile_printf" }, 1, "inputs", PACK_OPT_HANDLER { (void)pOpt; (void)err; o.m_multifile_printf = a[0]; o.note_input_source("-multifile_printf", nullptr); return true; } },
	{ { "-multifile_first" }, 1, "inputs", PACK_OPT_HANDLER { int v; if (!parse_opt_int(pOpt, a[0], 0, INT32_MAX, v, err)) return false; o.m_multifile_first = (uint32_t)v; o.m_multifile_first_given = true; return true; } },
	{ { "-multifile_num" }, 1, "inputs", PACK_OPT_HANDLER { int v; if (!parse_opt_int(pOpt, a[0], 1, 65536, v, err)) return false; o.m_multifile_num = (uint32_t)v; o.m_multifile_num_given = true; return true; } },

	// ---- Output
	{ { "-format", "-dds_format" }, 1, "format", PACK_OPT_HANDLER { (void)pOpt; (void)err; o.m_format_token = a[0]; return true; } },
	{ { "-container" }, 1, "container", PACK_OPT_HANDLER {
		o.m_container = parse_container(a[0]);
		if (o.m_container == cPackContainerInvalid) { err = string_format("%s: unknown container \"%s\" (valid: dds ktx ktx2 astc pvr)", pOpt, a[0]); return false; }
		return true; } },
	{ { "-dds" }, 0, "container", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_container = cPackContainerDDS; return true; } },
	{ { "-ktx" }, 0, "container", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_container = cPackContainerKTX; return true; } },
	// (In basisu, -ktx2 means "write a .ktx2 file" too, so it keeps that meaning here.)
	{ { "-ktx2" }, 0, "container", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_container = cPackContainerKTX2; return true; } },
	{ { "-astc" }, 0, "container", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_container = cPackContainerASTC; return true; } },
	{ { "-dev_ktx1_legacy_writer" }, 0, "dev_ktx1_legacy_writer", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_dev_ktx1_legacy_writer = true; return true; } },
	{ { "-dev_encode_time" }, 0, "dev_encode_time,status_output,zstd_size_stats", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_dev_encode_time = true; o.m_comp_params.m_status_output = false; o.m_zstd_size_stats = false; return true; } },
	{ { "-output_file", "-out_file" }, 1, "output_file", PACK_OPT_HANDLER { (void)pOpt; (void)err; o.m_output_filename = a[0]; return true; } },
	{ { "-output_path", "-out_path" }, 1, "output_path", PACK_OPT_HANDLER { (void)pOpt; (void)err; o.m_output_path = a[0]; return true; } },
	{ { "-out_srgb" }, 0, "srgb_hint", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_dds_params.m_srgb_hint = cDDSSRGBHint_SRGB; return true; } },
	{ { "-out_linear" }, 0, "srgb_hint", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_dds_params.m_srgb_hint = cDDSSRGBHint_Linear; return true; } },
	{ { "-ktx2_no_zstandard" }, 0, "ktx2_zstd", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_ktx2_zstd = false; return true; } },
	{ { "-ktx2_zstandard_level" }, 1, "ktx2_zstd_level", PACK_OPT_HANDLER { return parse_opt_int(pOpt, a[0], 1, 22, o.m_ktx2_zstd_level, err); } },

	// ---- Source prep (same names and semantics as basisu)
	{ { "-tex_type" }, 1, "tex_type", PACK_OPT_HANDLER {
		if (strcasecmp(a[0], "2d") == 0) o.m_comp_params.m_tex_type = basist::cBASISTexType2D;
		else if (strcasecmp(a[0], "2darray") == 0) o.m_comp_params.m_tex_type = basist::cBASISTexType2DArray;
		else if (strcasecmp(a[0], "cubemap") == 0) o.m_comp_params.m_tex_type = basist::cBASISTexTypeCubemapArray;
		else { err = string_format("%s: \"%s\" is not supported (valid: 2d 2darray cubemap)", pOpt, a[0]); return false; }
		return true; } },
	{ { "-cubemap" }, 0, "tex_type", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_tex_type = basist::cBASISTexTypeCubemapArray; return true; } },
	// Deliberate difference from basisu: there -tex_array only turns off per-file (individual) compression and leaves the type
	// alone; basisu_pack always makes one texture from all inputs, so it means "2D array" here (plan section 5).
	{ { "-tex_array", "-texarray" }, 0, "tex_type", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_tex_type = basist::cBASISTexType2DArray; return true; } },
	{ { "-y_flip" }, 0, "y_flip", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_y_flip = true; return true; } },
	{ { "-swizzle" }, 1, "swizzle", PACK_OPT_HANDLER {
		if (strlen(a[0]) != 4) { err = string_format("%s requires exactly 4 characters (each one of [rgba] or [0123])", pOpt); return false; }
		uint8_t sw[4];
		for (uint32_t i = 0; i < 4; i++)
		{
			const int c = tolower((uint8_t)a[0][i]);
			if ((c == 'r') || (c == '0')) sw[i] = 0;
			else if ((c == 'g') || (c == '1')) sw[i] = 1;
			else if ((c == 'b') || (c == '2')) sw[i] = 2;
			else if ((c == 'a') || (c == '3')) sw[i] = 3;
			else { err = string_format("%s characters must be one of [rgba] or [0123]", pOpt); return false; }
		}
		memcpy(o.m_comp_params.m_swizzle, sw, 4);
		o.m_separate_rg_active = false;
		return true; } },
	{ { "-separate_rg_to_color_alpha", "-seperate_rg_to_color_alpha" }, 0, "swizzle", PACK_OPT_HANDLER {
		(void)pOpt; (void)a; (void)err;
		o.m_comp_params.m_swizzle[0] = 0; o.m_comp_params.m_swizzle[1] = 0; o.m_comp_params.m_swizzle[2] = 0; o.m_comp_params.m_swizzle[3] = 1;
		o.m_separate_rg_active = true;
		return true; } },
	{ { "-resample" }, 2, "resample", PACK_OPT_HANDLER {
		int w, h;
		if (!parse_opt_int(pOpt, a[0], 1, 16384, w, err) || !parse_opt_int(pOpt, a[1], 1, 16384, h, err)) return false;
		o.m_comp_params.m_resample_width = w; o.m_comp_params.m_resample_height = h;
		return true; } },
	{ { "-resample_factor" }, 1, "resample_factor", PACK_OPT_HANDLER { float f; if (!parse_opt_float(pOpt, a[0], 0.00125f, 100.0f, f, err)) return false; o.m_comp_params.m_resample_factor = f; return true; } },
	{ { "-resample_filter" }, 1, "resample_filter", PACK_OPT_HANDLER {
		if (find_resample_filter(a[0]) < 0) { err = string_format("%s: unknown filter \"%s\" (supported: %s)", pOpt, a[0], get_resample_filter_names().c_str()); return false; }
		o.m_comp_params.m_resample_filter = a[0]; return true; } },
	{ { "-resample_filter_scale" }, 1, "resample_filter_scale", PACK_OPT_HANDLER { float f; if (!parse_opt_float(pOpt, a[0], 0.000125f, 4.0f, f, err)) return false; o.m_comp_params.m_resample_filter_scale = f; return true; } },
	{ { "-ensure_divisible_by_4_replicate" }, 0, "ensure_div4_mode", PACK_OPT_HANDLER {
		(void)pOpt; (void)a; (void)err; o.m_comp_params.m_ensure_div4_mode = ensure_div4_mode::cReplicate; o.m_ensure_div4_replicate_given = true; return true; } },
	{ { "-ensure_divisible_by_4_resize" }, 0, "ensure_div4_mode", PACK_OPT_HANDLER {
		(void)pOpt; (void)a; (void)err; o.m_comp_params.m_ensure_div4_mode = ensure_div4_mode::cResize; o.m_ensure_div4_resize_given = true; return true; } },
	{ { "-ensure_divisible_by_4_point" }, 0, "ensure_div4_mode", PACK_OPT_HANDLER {
		(void)pOpt; (void)a; (void)err; o.m_comp_params.m_ensure_div4_mode = ensure_div4_mode::cPointResample; o.m_ensure_div4_point_given = true; return true; } },
	{ { "-renorm" }, 0, "renorm", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_renormalize = true; return true; } },
	{ { "-no_alpha" }, 0, "check_for_alpha", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_check_for_alpha = false; return true; } },
	{ { "-force_alpha" }, 0, "force_alpha", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_force_alpha = true; return true; } },

	// ---- Source data colorspace (presets as in basisu; the header label is -out_srgb/-out_linear)
	{ { "-srgb", "-ts" }, 0, "perceptual,srgb_transfer,mip_srgb,channel_weights", PACK_OPT_HANDLER { (void)a; (void)err; set_srgb_source_data(o, true, pOpt); o.m_explicit_srgb_preset = true; return true; } },
	{ { "-photo" }, 0, "perceptual,srgb_transfer,mip_srgb,channel_weights,astc_sharpen,astc_deblocking", PACK_OPT_HANDLER {
		(void)a; (void)err; set_srgb_source_data(o, true, pOpt); o.m_explicit_srgb_preset = true;
		// As basisu's -photo: no sharpening, deblocking on the largest blocks (ASTC LDR encoder only).
		if (o.m_astc_sharpen_explicit && (o.m_comp_params.m_xuastc_ldr_sharpen_mode != (int)xuastc_ldr_sharpen_mode::cDisabled))
			o.m_astc_sharpen_overwritten_by = pOpt;
		if ((strcmp(o.source_of("astc_deblocking_explicit"), "default") != 0) &&
			(o.m_comp_params.m_xuastc_ldr_deblocking_mode != (int)xuastc_ldr_deblocking_mode::cUseSCDAndFilteringOnlyLargestBlocks))
			o.m_astc_deblocking_overwritten_by = pOpt;
		o.m_comp_params.m_xuastc_ldr_sharpen_mode = (int)xuastc_ldr_sharpen_mode::cDisabled;
		o.m_comp_params.m_xuastc_ldr_deblocking_mode = (int)xuastc_ldr_deblocking_mode::cUseSCDAndFilteringOnlyLargestBlocks;
		return true; } },
	{ { "-linear", "-tl" }, 0, "perceptual,srgb_transfer,mip_srgb,channel_weights", PACK_OPT_HANDLER { (void)a; (void)err; set_srgb_source_data(o, false, pOpt); o.m_explicit_srgb_preset = false; return true; } },
	{ { "-normal_map", "-texture" }, 0, "perceptual,srgb_transfer,mip_srgb,channel_weights,astc_sharpen,astc_deblocking", PACK_OPT_HANDLER {
		(void)a; (void)err; set_srgb_source_data(o, false, pOpt); o.m_explicit_srgb_preset = false;
		// As basisu's -normal_map/-texture: no sharpening or deblocking (ASTC LDR encoder only).
		if (o.m_astc_sharpen_explicit && (o.m_comp_params.m_xuastc_ldr_sharpen_mode != (int)xuastc_ldr_sharpen_mode::cDisabled))
			o.m_astc_sharpen_overwritten_by = pOpt;
		if ((strcmp(o.source_of("astc_deblocking_explicit"), "default") != 0) &&
			(o.m_comp_params.m_xuastc_ldr_deblocking_mode != (int)xuastc_ldr_deblocking_mode::cDisabled))
			o.m_astc_deblocking_overwritten_by = pOpt;
		o.m_comp_params.m_xuastc_ldr_sharpen_mode = (int)xuastc_ldr_sharpen_mode::cDisabled;
		o.m_comp_params.m_xuastc_ldr_deblocking_mode = (int)xuastc_ldr_deblocking_mode::cDisabled;
		return true; } },

	// ---- LDR->HDR upconversion (HDR outputs)
	{ { "-hdr_ldr_no_srgb_to_linear", "-hdr_ldr_upconversion_no_srgb_to_linear" }, 0, "hdr_upconv_srgb_to_linear", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_ldr_hdr_upconversion_srgb_to_linear = false; return true; } },
	{ { "-hdr_ldr_upconversion_black_bias" }, 1, "hdr_upconv_black_bias", PACK_OPT_HANDLER { float f; if (!parse_opt_float(pOpt, a[0], 0.0f, 1.0f, f, err)) return false; o.m_comp_params.m_ldr_hdr_upconversion_black_bias = f; return true; } },
	{ { "-hdr_ldr_upconversion_nit_multiplier" }, 1, "hdr_upconv_nit_multiplier", PACK_OPT_HANDLER { float f; if (!parse_opt_float(pOpt, a[0], 0.0f, basist::MAX_HALF_FLOAT, f, err)) return false; o.m_comp_params.m_ldr_hdr_upconversion_nit_multiplier = f; return true; } },

	// ---- Mipmaps
	{ { "-mipmap" }, 0, "mip_gen", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_mip_gen = true; return true; } },
	{ { "-mip_scale" }, 1, "mip_scale", PACK_OPT_HANDLER { float f; if (!parse_opt_float(pOpt, a[0], 0.000125f, 4.0f, f, err)) return false; o.m_comp_params.m_mip_scale = f; return true; } },
	// Filter names are checked here, even when unused (as basisu does).
	{ { "-mip_filter" }, 1, "mip_filter", PACK_OPT_HANDLER {
		if (find_resample_filter(a[0]) < 0) { err = string_format("%s: unknown filter \"%s\" (supported: %s)", pOpt, a[0], get_resample_filter_names().c_str()); return false; }
		o.m_comp_params.m_mip_filter = a[0]; return true; } },
	{ { "-mip_renorm" }, 0, "mip_renorm", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_mip_renormalize = true; return true; } },
	{ { "-mip_clamp" }, 0, "mip_wrapping", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_mip_wrapping = false; return true; } },
	{ { "-mip_wrap" }, 0, "mip_wrapping", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_mip_wrapping = true; return true; } },
	{ { "-mip_fast" }, 0, "mip_fast", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_mip_fast = true; return true; } },
	{ { "-mip_slow" }, 0, "mip_fast", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_mip_fast = false; return true; } },
	{ { "-mip_smallest" }, 1, "mip_smallest", PACK_OPT_HANDLER { int v; if (!parse_opt_int(pOpt, a[0], 1, 16384, v, err)) return false; o.m_comp_params.m_mip_smallest_dimension = v; return true; } },
	{ { "-mip_srgb" }, 0, "mip_srgb", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_mip_srgb_override = 1; o.m_comp_params.m_mip_srgb = true; return true; } },
	{ { "-mip_linear" }, 0, "mip_srgb", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_mip_srgb_override = 0; o.m_comp_params.m_mip_srgb = false; return true; } },

	// ---- Threads, status, effort/quality
	{ { "-no_multithreading", "-no_threading", "-no_threads" }, 0, "multithreading", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_multithreading = false; return true; } },
	{ { "-max_threads" }, 1, "max_threads", PACK_OPT_HANDLER { int v; if (!parse_opt_int(pOpt, a[0], 1, 1024, v, err)) return false; o.m_max_threads = (uint32_t)v; return true; } },
	{ { "-no_simd", "-no_sse" }, 0, "simd", PACK_OPT_HANDLER { (void)o; (void)pOpt; (void)a; (void)err; return true; } },	// handled before basisu_encoder_init() in main_internal()
	{ { "-no_status_output", "-quiet" }, 0, "status_output", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_status_output = false; return true; } },
	{ { "-debug" }, 0, "debug", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_debug = true; enable_debug_printf(true); return true; } },
	{ { "-verbose" }, 0, "debug,stats", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_debug = true; enable_debug_printf(true); o.m_comp_params.m_compute_stats = true; return true; } },
	{ { "-stats", "-image_stats" }, 0, "stats", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_compute_stats = true; return true; } },
	{ { "-unpack_png" }, 0, "unpack_png", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_unpack_png = true; return true; } },
	{ { "-no_stats" }, 0, "stats", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_compute_stats = false; return true; } },
	{ { "-fast_metrics" }, 0, "fast_metrics", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_use_fast_metrics = 1; basisu_set_use_fast_metrics(true); return true; } },
	{ { "-no_fast_metrics" }, 0, "fast_metrics", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_use_fast_metrics = 0; basisu_set_use_fast_metrics(false); return true; } },
	{ { "-verify_fast_metrics" }, 0, "verify_fast_metrics", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_verify_fast_metrics = true; return true; } },
	{ { "-no_zstd_stats", "-no_size_stats" }, 0, "zstd_size_stats", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_zstd_size_stats = false; return true; } },
	{ { "-quality" }, 1, "quality", PACK_OPT_HANDLER { return parse_opt_int(pOpt, a[0], 1, 100, o.m_quality_level, err); } },
	{ { "-effort" }, 1, "effort", PACK_OPT_HANDLER { return parse_opt_int(pOpt, a[0], 0, 10, o.m_effort_level, err); } },

	// ---- BC1 (and BC2/BC3's color half)
	{ { "-bc1_quality" }, 1, "bc1_quality", PACK_OPT_HANDLER { int v; if (!parse_opt_int(pOpt, a[0], 0, 2, v, err)) return false; o.m_dds_params.m_bc1_flags = (uint32_t)v; return true; } },

	// ---- BC7 (the -dds_bc7* spellings are the old basisu -dds names)
	{ { "-bc7f", "-dds_bc7f" }, 0, "bc7_encoder", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_dds_params.m_bc7_encoder = cDDSBC7Encoder_BC7F; return true; } },
	{ { "-bc7e_scalar", "-bc7e", "-dds_bc7e_scalar", "-dds_bc7e" }, 0, "bc7_encoder", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_dds_params.m_bc7_encoder = cDDSBC7Encoder_BC7E_Scalar; return true; } },
	{ { "-bc7f_level", "-dds_bc7f_level" }, 1, "bc7_encoder,bc7f_level", PACK_OPT_HANDLER {
		if (!parse_opt_int(pOpt, a[0], 0, 2, o.m_dds_params.m_bc7f_level, err)) return false;
		o.m_dds_params.m_bc7_encoder = cDDSBC7Encoder_BC7F; return true; } },
	{ { "-bc7e_scalar_level", "-bc7e_level", "-dds_bc7e_scalar_level", "-dds_bc7e_level" }, 1, "bc7_encoder,bc7e_scalar_level", PACK_OPT_HANDLER {
		if (!parse_opt_int(pOpt, a[0], 0, 6, o.m_dds_params.m_bc7e_scalar_level, err)) return false;
		o.m_dds_params.m_bc7_encoder = cDDSBC7Encoder_BC7E_Scalar; return true; } },
	{ { "-bc7f_flags" }, 1, "bc7_encoder,bc7f_flags", PACK_OPT_HANDLER {
		uint32_t v;
		if (!parse_opt_uint32(pOpt, a[0], 0, UINT32_MAX, v, err, 16)) return false;
		o.m_dds_params.m_bc7f_flags = (int64_t)v;
		o.m_dds_params.m_bc7_encoder = cDDSBC7Encoder_BC7F; return true; } },
	{ { "-bc7_exact_opaque_alpha" }, 0, "bc7_exact_opaque_alpha", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_dds_params.m_bc7_exact_opaque_alpha = true; return true; } },

	// ---- ASTC LDR. basis_compressor's encoder takes basisu's own ASTC/XUASTC options (same names and meanings); -astc_rt is the
	// real-time bc7f->ASTC 4x4 encoder (testing).
	{ { "-astc_rt" }, 0, "astc_rt", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_dds_params.m_astc_rt = true; return true; } },
	{ { "-astc_rt_bc7f_flags" }, 1, "astc_rt,astc_rt_bc7f_flags", PACK_OPT_HANDLER {
		uint32_t v;
		if (!parse_opt_uint32(pOpt, a[0], 0, UINT32_MAX, v, err, 16)) return false;
		o.m_dds_params.m_astc_rt_bc7f_flags = (uint32_t)v;
		o.m_dds_params.m_astc_rt = true; return true; } },
	// -lrdo: the LRDO level; here it drives the LZ-RDO stage of basis_compressor's plain ASTC LDR encoder (rewrites blocks so the file compresses
	// smaller with Zstd/Deflate), in every container. Ignored with a warning with -astc_rt; no effect on other formats (like the other format options).
	{ { "-lrdo" }, 1, "lrdo", PACK_OPT_HANDLER { int v; if (!parse_opt_int(pOpt, a[0], 0, 100, v, err)) return false; o.m_comp_params.m_lrdo_level = v; return true; } },
	{ { "-xuastc_use_auto_comp", "-xuastc_ldr_use_auto_comp" }, 0, "astc_comp", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_astc_comp_selection = (int)xuastc_ldr_astc_comp_selection::cAuto; return true; } },
	{ { "-xuastc_use_basisu", "-xuastc_ldr_use_basisu" }, 0, "astc_comp", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_astc_comp_selection = (int)xuastc_ldr_astc_comp_selection::cBasisU; return true; } },
	{ { "-xuastc_use_astcg", "-xuastc_ldr_use_astcg" }, 0, "astc_comp", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_astc_comp_selection = (int)xuastc_ldr_astc_comp_selection::cASTCG; return true; } },
	{ { "-xuastc_use_astcf", "-xuastc_ldr_use_astcf" }, 0, "astc_comp", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_astc_comp_selection = (int)xuastc_ldr_astc_comp_selection::cASTCF; return true; } },
	{ { "-xuastc_merge_astcg", "-xuastc_ldr_merge_astcg" }, 0, "astc_comp", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_astc_comp_selection = (int)xuastc_ldr_astc_comp_selection::cBasisU_and_ASTCG; return true; } },
	{ { "-xuastc_merge_astcf", "-xuastc_ldr_merge_astcf" }, 0, "astc_comp", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_astc_comp_selection = (int)xuastc_ldr_astc_comp_selection::cBasisU_and_ASTCF; return true; } },
	{ { "-xuastc_merge_all", "-xuastc_ldr_merge_all" }, 0, "astc_comp", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_astc_comp_selection = (int)xuastc_ldr_astc_comp_selection::cUseAll; return true; } },
	{ { "-xuastc_use_astcf_astcg", "-xuastc_ldr_use_astcf_astcg" }, 0, "astc_comp", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_astc_comp_selection = (int)xuastc_ldr_astc_comp_selection::cASTCF_and_ASTCG; return true; } },
	{ { "-xuastc_use_auto_basisu_astcf", "-xuastc_ldr_use_auto_basisu_astcf" }, 0, "astc_comp", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_astc_comp_selection = (int)xuastc_ldr_astc_comp_selection::cAutoBasisUOrASTCF; return true; } },
	{ { "-xuastc_blurring", "-xuastc_ldr_blurring" }, 0, "astc_blurring", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_blurring = true; return true; } },
	{ { "-xuastc_no_blurring", "-xuastc_ldr_no_blurring" }, 0, "astc_blurring", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_blurring = false; return true; } },
	{ { "-xuastc_no_deblocking", "-xuastc_ldr_no_deblocking" }, 0, "astc_deblocking,astc_deblocking_explicit", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_deblocking_mode = (int)xuastc_ldr_deblocking_mode::cDisabled; o.m_astc_deblocking_overwritten_by.clear(); return true; } },
	{ { "-xuastc_deblocking_largest", "-xuastc_ldr_deblocking_largest" }, 0, "astc_deblocking,astc_deblocking_explicit", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_deblocking_mode = (int)xuastc_ldr_deblocking_mode::cUseSCDAndFilteringOnlyLargestBlocks; o.m_astc_deblocking_overwritten_by.clear(); return true; } },
	{ { "-xuastc_deblocking_all", "-xuastc_ldr_deblocking_all" }, 0, "astc_deblocking,astc_deblocking_explicit", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_deblocking_mode = (int)xuastc_ldr_deblocking_mode::cUseSCDAndFilteringAllBlockSizes; o.m_astc_deblocking_overwritten_by.clear(); return true; } },
	{ { "-xuastc_deblocking_scd_no_filtering", "-xuastc_ldr_deblocking_scd_no_filtering" }, 0, "astc_deblocking,astc_deblocking_explicit", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_deblocking_mode = (int)xuastc_ldr_deblocking_mode::cUseSCDNoFiltering; o.m_astc_deblocking_overwritten_by.clear(); return true; } },
	{ { "-xuastc_deblocking_no_scd_filtering_largest", "-xuastc_ldr_deblocking_no_scd_filtering_largest" }, 0, "astc_deblocking,astc_deblocking_explicit", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_deblocking_mode = (int)xuastc_ldr_deblocking_mode::cNoSCDButEnableFilteringOnLargestBlocks; o.m_astc_deblocking_overwritten_by.clear(); return true; } },
	{ { "-xuastc_deblocking_no_scd_filtering_all", "-xuastc_ldr_deblocking_no_scd_filtering_all" }, 0, "astc_deblocking,astc_deblocking_explicit", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_deblocking_mode = (int)xuastc_ldr_deblocking_mode::cNoSCDButEnableFilteringOnAllBlocks; o.m_astc_deblocking_overwritten_by.clear(); return true; } },
	{ { "-xuastc_deblocking_num_passes", "-xuastc_ldr_deblocking_num_passes" }, 1, "astc_deblocking_passes", PACK_OPT_HANDLER { int v; if (!parse_opt_int(pOpt, a[0], 2, 256, v, err)) return false; o.m_comp_params.m_xuastc_ldr_num_deblocking_passes = v; return true; } },
	{ { "-xuastc_sharpen", "-xuastc_ldr_sharpen" }, 1, "astc_sharpen,astc_sharpen_explicit", PACK_OPT_HANDLER {
		float f;
		// The encoder's amount range is 0-10 (m_xuastc_ldr_sharpen_amount clamps to it); reject anything else instead of silently clamping.
		if (!parse_opt_float(pOpt, a[0], 0.0f, astc_ldr::SHARPEN_AMOUNT_MAX, f, err)) return false;
		// Same as basisu: 0 disables; otherwise sharpening at every block size.
		o.m_comp_params.m_xuastc_ldr_sharpen_amount = f;
		o.m_comp_params.m_xuastc_ldr_sharpen_mode = (f <= 0.0f) ? (int)xuastc_ldr_sharpen_mode::cDisabled : (int)xuastc_ldr_sharpen_mode::cAllBlockSizes;
		o.m_astc_sharpen_explicit = true; o.m_astc_sharpen_overwritten_by.clear();
		return true; } },
	{ { "-xuastc_no_sharpen", "-xuastc_ldr_no_sharpen" }, 0, "astc_sharpen,astc_sharpen_explicit", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_sharpen_mode = (int)xuastc_ldr_sharpen_mode::cDisabled; o.m_astc_sharpen_explicit = true; o.m_astc_sharpen_overwritten_by.clear(); return true; } },
	{ { "-xuastc_sharpen_sigma", "-xuastc_ldr_sharpen_sigma" }, 1, "astc_sharpen_sigma", PACK_OPT_HANDLER {
		float f;
		if (!parse_opt_float(pOpt, a[0], astc_ldr::SHARPEN_SIGMA_MIN, astc_ldr::SHARPEN_SIGMA_MAX, f, err)) return false;
		o.m_comp_params.m_xuastc_ldr_sharpen_sigma = f;
		return true; } },
	{ { "-weights", "-xuastc_weights", "-xuastc_ldr_weights" }, 4, "channel_weights", PACK_OPT_HANDLER {
		for (uint32_t i = 0; i < 4; i++)
		{
			float f;
			if (!parse_opt_float(pOpt, a[i], 1.0f, 256.0f, f, err)) return false;
			o.m_comp_params.m_ldr_channel_weights[i] = (uint32_t)f;
			o.m_weights_explicit_vals[i] = (uint32_t)f;
		}
		o.m_weights_explicit = true; o.m_weights_overwritten_by.clear();
		return true; } },
	{ { "-xuastc_heavy_subset_usage", "-xuastc_ldr_heavy_subset_usage" }, 0, "astc_heavy_subsets", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_heavy_subset_usage = true; return true; } },
	{ { "-xuastc_no_heavy_subset_usage", "-xuastc_ldr_no_heavy_subset_usage" }, 0, "astc_heavy_subsets", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_heavy_subset_usage = false; return true; } },
	{ { "-xuastc_no_self_validate", "-xuastc_ldr_no_self_validate" }, 0, "astc_self_validate", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_self_validate = false; return true; } },
	{ { "-xs" }, 0, "astc_subsets", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_force_disable_subsets = true; return true; } },
	{ { "-xsu" }, 0, "astc_subsets", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_force_disable_subsets = false; return true; } },
	{ { "-xp" }, 0, "astc_dual_plane", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_force_disable_rgb_dual_plane = true; return true; } },
	{ { "-xpu" }, 0, "astc_dual_plane", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_xuastc_ldr_force_disable_rgb_dual_plane = false; return true; } },
	{ { "-xuastc_debug_block" }, 2, "astc_debug_block", PACK_OPT_HANDLER {
		int x, y;
		if (!parse_opt_int(pOpt, a[0], 0, 4096, x, err) || !parse_opt_int(pOpt, a[1], 0, 4096, y, err)) return false;
		o.m_comp_params.m_xuastc_ldr_debug_block_x = x; o.m_comp_params.m_xuastc_ldr_debug_block_y = y; return true; } },

	// ---- ETC1/ETC2/EAC: the transcoder's real-time encoders (high quality and full ETC2 by default).
	{ { "-etc2_hq" }, 1, "etc2_hq", PACK_OPT_HANDLER { int v; if (!parse_opt_int(pOpt, a[0], 0, 1, v, err)) return false; o.m_dds_params.m_etc2_high_quality = (v != 0); o.m_etc2_hq_explicit = true; return true; } },
	{ { "-eac_hq" }, 1, "eac_hq", PACK_OPT_HANDLER { int v; if (!parse_opt_int(pOpt, a[0], 0, 1, v, err)) return false; o.m_dds_params.m_eac_high_quality = (v != 0); o.m_eac_hq_explicit = true; return true; } },
	{ { "-etc2_no_full" }, 0, "etc2_full", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_dds_params.m_full_etc2 = false; return true; } },
	{ { "-etc_fast" }, 0, "etc2_hq,eac_hq", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_dds_params.m_etc2_high_quality = false; o.m_dds_params.m_eac_high_quality = false; o.m_etc_fast_given = true; return true; } },

	// ---- ASTC HDR 4x4 / 6x6: basis_compressor's encoders take basisu's own HDR options (same names and meanings). -astc_hdr_4x4_encoder rt
	// selects the transcoder's real-time ASTC HDR 4x4 encoder instead (with its -astc_hdr_rt_* settings).
	{ { "-uastc_level" }, 1, "uastc_level", PACK_OPT_HANDLER { int v; if (!parse_opt_int(pOpt, a[0], 0, 4, v, err)) return false; o.m_comp_params.m_uastc_hdr_4x4_options.set_quality_level(v); return true; } },
	{ { "-hdr_uber_mode" }, 0, "hdr_uber_mode", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_uastc_hdr_4x4_options.m_allow_uber_mode = true; return true; } },
	{ { "-hdr_ultra_quant" }, 0, "hdr_ultra_quant", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_uastc_hdr_4x4_options.m_ultra_quant = true; return true; } },
	{ { "-hdr_favor_astc" }, 0, "hdr_favor_astc", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_hdr_favor_astc = true; return true; } },
	{ { "-lambda" }, 1, "hdr_6x6_lambda", PACK_OPT_HANDLER { float f; if (!parse_opt_float(pOpt, a[0], 0.0f, 1e9f, f, err)) return false; o.m_comp_params.m_astc_hdr_6x6_options.m_lambda = f; return true; } },
	{ { "-hdr_6x6_level" }, 1, "hdr_6x6_level", PACK_OPT_HANDLER {
		int v; if (!parse_opt_int(pOpt, a[0], 0, (int)astc_6x6_hdr::ASTC_HDR_6X6_MAX_USER_COMP_LEVEL, v, err)) return false;
		auto& h6 = o.m_comp_params.m_astc_hdr_6x6_options;
		const uint32_t prev_lo = h6.m_master_comp_level, prev_hi = h6.m_highest_comp_level;
		h6.set_user_level(v);
		if (strcmp(o.source_of("hdr_6x6_extra_pats"), "default") != 0)
			o.m_hdr_6x6_extra_pats_overwritten = !h6.m_extra_patterns_flag;
		if (strcmp(o.source_of("hdr_6x6_brute_force_pats"), "default") != 0)
			o.m_hdr_6x6_bf_pats_overwritten = !h6.m_brute_force_partition_matching;
		if (strcmp(o.source_of("hdr_6x6_comp_levels"), "default") != 0)
			o.m_hdr_6x6_comp_levels_overwritten = (h6.m_master_comp_level != prev_lo) || (h6.m_highest_comp_level != prev_hi);
		return true; } },
	{ { "-hdr_6x6_jnd" }, 1, "hdr_6x6_jnd", PACK_OPT_HANDLER {
		float f; if (!parse_opt_float(pOpt, a[0], 0.0f, 1e9f, f, err)) return false;
		o.m_comp_params.m_astc_hdr_6x6_options.m_jnd_optimization = true; o.m_comp_params.m_astc_hdr_6x6_options.m_jnd_delta_itp_thresh = f; return true; } },
	{ { "-hdr_6x6_extra_pats" }, 0, "hdr_6x6_extra_pats", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_astc_hdr_6x6_options.m_extra_patterns_flag = true; o.m_hdr_6x6_extra_pats_overwritten = false; return true; } },
	{ { "-hdr_6x6_brute_force_pats" }, 0, "hdr_6x6_brute_force_pats", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_astc_hdr_6x6_options.m_brute_force_partition_matching = true; o.m_hdr_6x6_bf_pats_overwritten = false; return true; } },
	{ { "-hdr_6x6_comp_levels" }, 2, "hdr_6x6_comp_levels", PACK_OPT_HANDLER {
		int lo, hi;
		if (!parse_opt_int(pOpt, a[0], 0, (int)astc_6x6_hdr::ASTC_HDR_6X6_MAX_COMP_LEVEL, lo, err) || !parse_opt_int(pOpt, a[1], 0, (int)astc_6x6_hdr::ASTC_HDR_6X6_MAX_COMP_LEVEL, hi, err)) return false;
		o.m_comp_params.m_astc_hdr_6x6_options.m_master_comp_level = minimum(lo, hi);
		o.m_comp_params.m_astc_hdr_6x6_options.m_highest_comp_level = maximum(lo, hi);
		o.m_hdr_6x6_comp_levels_overwritten = false;
		return true; } },
	{ { "-hdr_6x6_no_gaussian" }, 0, "hdr_6x6_gaussian", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_astc_hdr_6x6_options.m_gaussian1_fallback = false; o.m_comp_params.m_astc_hdr_6x6_options.m_gaussian2_fallback = false; o.m_hdr_6x6_no_gaussian_given = true; return true; } },
	{ { "-hdr_6x6_gaussian1" }, 1, "hdr_6x6_gaussian", PACK_OPT_HANDLER { float f; if (!parse_opt_float(pOpt, a[0], 0.01f, 100.0f, f, err)) return false; o.m_comp_params.m_astc_hdr_6x6_options.m_gaussian1_strength = f; o.m_hdr_6x6_gaussian1_given = true; return true; } },
	{ { "-hdr_6x6_gaussian2" }, 1, "hdr_6x6_gaussian", PACK_OPT_HANDLER { float f; if (!parse_opt_float(pOpt, a[0], 0.01f, 100.0f, f, err)) return false; o.m_comp_params.m_astc_hdr_6x6_options.m_gaussian2_strength = f; o.m_hdr_6x6_gaussian2_given = true; return true; } },
	{ { "-rec_2020" }, 0, "rec_2020", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_comp_params.m_astc_hdr_6x6_options.m_rec2020_bt2100_color_gamut = true; return true; } },
	{ { "-astc_hdr_4x4_encoder" }, 1, "astc_hdr_4x4_encoder", PACK_OPT_HANDLER {
		if (strcasecmp(a[0], "lib") == 0) o.m_dds_params.m_astc_hdr_4x4_rt = false;
		else if (strcasecmp(a[0], "rt") == 0) o.m_dds_params.m_astc_hdr_4x4_rt = true;
		else { err = string_format("%s: expected lib or rt, got \"%s\"", pOpt, a[0]); return false; }
		return true; } },
	{ { "-astc_hdr_rt_ls_passes" }, 1, "astc_hdr_rt,astc_hdr_rt_ls_passes", PACK_OPT_HANDLER { int v; if (!parse_opt_int(pOpt, a[0], 0, 16, v, err)) return false; o.m_dds_params.m_astc_hdr_rt_ls_passes = (uint32_t)v; o.m_astc_hdr_4x4_rt_opt_given = true; return true; } },
	{ { "-astc_hdr_rt_log_bias" }, 1, "astc_hdr_rt,astc_hdr_rt_log_bias", PACK_OPT_HANDLER { float f; if (!parse_opt_float(pOpt, a[0], 1e-6f, 1e6f, f, err)) return false; o.m_dds_params.m_astc_hdr_rt_log_bias = f; o.m_astc_hdr_4x4_rt_opt_given = true; return true; } },
	{ { "-astc_hdr_rt_weights" }, 3, "astc_hdr_rt,astc_hdr_rt_weights", PACK_OPT_HANDLER {
		for (uint32_t i = 0; i < 3; i++) { float f; if (!parse_opt_float(pOpt, a[i], 0.0f, 1e6f, f, err)) return false; o.m_dds_params.m_astc_hdr_rt_weights[i] = f; }
		o.m_astc_hdr_4x4_rt_opt_given = true; return true; } },
	{ { "-astc_hdr_rt_no_refine" }, 0, "astc_hdr_rt,astc_hdr_rt_no_refine", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_dds_params.m_astc_hdr_rt_refine_weights = false; o.m_astc_hdr_4x4_rt_opt_given = true; return true; } },
	{ { "-astc_hdr_rt_full_submode" }, 0, "astc_hdr_rt,astc_hdr_rt_full_submode", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_dds_params.m_astc_hdr_rt_full_submode_search = true; o.m_astc_hdr_4x4_rt_opt_given = true; return true; } },

	// ---- BC6H (real-time encoder)
	{ { "-bc6h_diff_modes" }, 1, "bc6h_diff_modes", PACK_OPT_HANDLER { int v; if (!parse_opt_int(pOpt, a[0], 0, 9, v, err)) return false; o.m_dds_params.m_bc6h_num_diff_endpoint_modes = (uint32_t)v; return true; } },
	{ { "-bc6h_2subset_pats" }, 1, "bc6h_2subset_pats", PACK_OPT_HANDLER { int v; if (!parse_opt_int(pOpt, a[0], 0, 32, v, err)) return false; o.m_dds_params.m_bc6h_max_2subset_pats = (uint32_t)v; return true; } },
	{ { "-bc6h_no_hq_ls" }, 0, "bc6h_hq_ls", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_dds_params.m_bc6h_hq_ls = false; return true; } },
	{ { "-bc6h_brute_force_w4" }, 0, "bc6h_brute_force_w4", PACK_OPT_HANDLER { (void)pOpt; (void)a; (void)err; o.m_dds_params.m_bc6h_brute_force_weight4 = true; return true; } },
};

#undef PACK_OPT_HANDLER

// basisu options (and option prefixes) that select supercompressed formats, supercompression RDO, or other basisu modes.
// basisu_pack writes standard formats only, so these are rejected with a specific message instead of "unrecognized".
static const char* const g_rejected_exact[] =
{
	"-etc1s", "-xubc7", "-q", "-comp_level", "-max_endpoints", "-max_selectors", "-no_selector_rdo", "-no_endpoint_rdo",
	"-basis", "-unpack", "-info", "-validate", "-compare", "-compare_hdr", "-rt_encode", "-xy", "-xyd",
	"-individual", "-parallel", "-userdata0", "-userdata1", "-framerate"
};

static const char* const g_rejected_prefixes[] =
{
	"-uastc", "-ldr_", "-astc_ldr_", "-xuastc", "-hdr", "-ktx2_animdata", "-export_", "-xs", "-xd", "-etc1s_"
};

// basisu's XUASTC aliases of -lrdo: still rejected (basisu_pack has no aliases for it), but the error points to -lrdo.
static bool is_basisu_lrdo_alias(const char* pArg)
{
	static const char* const s_aliases[] = { "-xuastc_rdo", "-xuastc_rdo_level", "-xuastc_ldr_rdo", "-xuastc_ldr_rdo_level" };
	for (const char* pName : s_aliases)
		if (opt_match(pArg, pName))
			return true;
	return false;
}

static bool is_rejected_basisu_option(const char* pArg)
{
	const char* pName = ((pArg[0] == '-') && (pArg[1] == '-')) ? (pArg + 1) : pArg;

	for (const char* pRej : g_rejected_exact)
		if (strcasecmp(pName, pRej) == 0)
			return true;

	for (const char* pPrefix : g_rejected_prefixes)
	{
		const size_t n = strlen(pPrefix);
		if (strlen(pName) < n)
			continue;
		const std::string head(pName, n);
		if (strcasecmp(head.c_str(), pPrefix) == 0)
			return true;
	}

	return false;
}

//-----------------------------------------------------------------------------------
// @listfile and -multifile_printf expansion (ported from basisu_tool.cpp).

static bool load_listing_file(const std::string& f, basisu::vector<std::string>& filenames, bool status_output)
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

	if (status_output)
		printf("Successfully read %u filename(s) from listing file \"%s\"\n", lines.size_u32(), filename.c_str());

	return true;
}

static bool expand_listing_files(basisu::vector<std::string>& names, bool status_output)
{
	basisu::vector<std::string> new_names;
	for (uint32_t i = 0; i < names.size(); i++)
	{
		if (names[i].size() && (names[i][0] == '@'))
		{
			if (!load_listing_file(names[i], new_names, status_output))
				return false;
		}
		else
			new_names.push_back(names[i]);
	}
	new_names.swap(names);
	return true;
}

// The -multifile_printf string is the format string of snprintf() with one uint32_t argument (the file index). Accepts
// any text, "%%" escapes, and exactly one integer conversion; anything else would be undefined behavior.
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

static bool expand_multifile(pack_options& o)
{
	if (!o.m_multifile_printf.size())
		return true;

	if (!o.m_multifile_num)
	{
		error_printf("-multifile_printf specified, but not -multifile_num\n");
		return false;
	}

	std::string fmt(o.m_multifile_printf);
	// Same MSVC debugger workaround as basisu: '!' stands in for '%'.
	size_t x = fmt.find_first_of('!');
	if (x != std::string::npos)
		fmt[x] = '%';

	if (!is_valid_multifile_printf(fmt))
	{
		error_printf("Invalid -multifile_printf string \"%s\": it must contain exactly one integer conversion (%%u, %%d, %%i, %%x or %%X, with optional flags '-+ 0', a width and a precision of up to 3 digits each), and '%%%%' for a literal '%%'\n", fmt.c_str());
		return false;
	}

	for (uint32_t i = o.m_multifile_first; i < o.m_multifile_first + o.m_multifile_num; i++)
	{
		char buf[1024];
		const int n = snprintf(buf, sizeof(buf), fmt.c_str(), i);
		if ((n < 0) || (n >= (int)sizeof(buf)))
		{
			error_printf("-multifile_printf: expanded filename is too long (must be < %u characters)\n", (uint32_t)sizeof(buf));
			return false;
		}

		if (buf[0])
			o.m_input_filenames.push_back(buf);
	}

	return true;
}

//-----------------------------------------------------------------------------------

// peek_dds_is_hdr() (is a .dds file half/float RGBA, as the compressor's DDS loader decides) is in basisu_enc.cpp, shared with basisu -dds.

#include "basisu_pack_tool_help.h"

static void print_help_chunks(const char* const* pChunks)
{
	if (!pChunks)
		return;
	for (const char* const* p = pChunks; *p; ++p)
		fputs(*p, stdout);
}

static void print_help_topics(FILE* out)
{
	fprintf(out, "\nDetailed help: basisu_pack -help <topic>  (also -h, --help, -?, -help_all)\n");
	for (size_t i = 0; i < g_basisu_pack_help_topic_count; i++)
		fprintf(out, "  %-10s %s\n", g_basisu_pack_help_topics[i].m_name, g_basisu_pack_help_topics[i].m_summary);
	fprintf(out, "  %-10s %s\n", "all", "Print the complete reference manual (same as -help_all)");
	fflush(out);
}

static void print_usage_short()
{
	printf("\nUsage: basisu_pack [options] <file> [<file> ...]\n");
	print_help_chunks(g_basisu_pack_help_short_chunks);
	print_help_topics(stdout);
}

static void print_usage_all()
{
	printf("\nUsage: basisu_pack [options] <file> [<file> ...]\n");
	for (size_t i = 0; i < g_basisu_pack_help_topic_count; i++)
	{
		printf("\n");
		print_help_chunks(g_basisu_pack_help_topics[i].m_chunks);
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

	for (size_t i = 0; i < g_basisu_pack_help_topic_count; i++)
	{
		if (help_topic_matches(g_basisu_pack_help_topics[i], pTopic))
		{
			printf("\n");
			print_help_chunks(g_basisu_pack_help_topics[i].m_chunks);
			return true;
		}
	}

	error_printf("Unknown help topic \"%s\".\n", pTopic);
	print_help_topics(stderr);
	return false;
}

static void record_sources(pack_options& o, const char* pKeys, const char* pOpt)
{
	std::string keys(pKeys);
	size_t start = 0;
	while (start <= keys.size())
	{
		size_t end = keys.find(',', start);
		if (end == std::string::npos)
			end = keys.size();
		if (end > start)
			o.m_sources[keys.substr(start, end - start)] = pOpt;
		start = end + 1;
	}
}

// Returns 1 on success, 0 on error, -1 if the tool should exit successfully now (-help/-version).
static int parse_command_line(int argc, const char** argv, pack_options& o)
{
	int arg_index = 1;
	while (arg_index < argc)
	{
		const char* pArg = argv[arg_index];
		const int num_remaining_args = argc - (arg_index + 1);

		if (opt_match(pArg, "-help_all") || opt_match(pArg, "-help-all"))
		{
			print_usage_all();
			return -1;
		}
		if (opt_match(pArg, "-help") || opt_match(pArg, "-h") || (strcmp(pArg, "-?") == 0))
		{
			if ((num_remaining_args >= 1) && is_help_topic_token(argv[arg_index + 1]))
			{
				if (!handle_help_topic(argv[arg_index + 1]))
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
			// Positional source filename (or @listfile), so shell globbing works.
			o.m_input_filenames.push_back(pArg);
			o.note_input_source("positional", pArg);
			arg_index++;
			continue;
		}

		const pack_opt_def* pDef = nullptr;
		for (const pack_opt_def& def : g_pack_opts)
		{
			for (const char* pName : def.m_names)
			{
				if (pName && opt_match(pArg, pName))
				{
					pDef = &def;
					break;
				}
			}
			if (pDef)
				break;
		}

		if (!pDef)
		{
			if (is_basisu_lrdo_alias(pArg))
				error_printf("\"%s\" is basisu's XUASTC name for the LRDO level; basisu_pack spells it -lrdo (plain ASTC LDR's LZ-RDO level)\n", pArg);
			else if (is_rejected_basisu_option(pArg))
				error_printf("\"%s\" is a basisu supercompression or mode option; basisu_pack writes standard GPU formats (use -format)\n", pArg);
			else
				error_printf("Unrecognized command line option: %s\n", pArg);
			return 0;
		}

		if (num_remaining_args < (int)pDef->m_num_args)
		{
			error_printf("Expected %u value(s) to follow %s!\n", pDef->m_num_args, pArg);
			return 0;
		}

		std::string err;
		if (!pDef->m_handler(o, pArg, argv + arg_index + 1, err))
		{
			error_printf("%s\n", err.c_str());
			return 0;
		}

		record_sources(o, pDef->m_pKeys, pArg);

		arg_index += 1 + (int)pDef->m_num_args;
	}

	// All three set m_ensure_div4_mode, so only one may be given (checked before any file is touched).
	if (((int)o.m_ensure_div4_replicate_given + (int)o.m_ensure_div4_resize_given + (int)o.m_ensure_div4_point_given) > 1)
	{
		if (o.m_ensure_div4_replicate_given && o.m_ensure_div4_resize_given && o.m_ensure_div4_point_given)
			error_printf("-ensure_divisible_by_4_replicate, -ensure_divisible_by_4_resize, and -ensure_divisible_by_4_point can't be used together: give only one of them\n");
		else if (o.m_ensure_div4_replicate_given && o.m_ensure_div4_resize_given)
			error_printf("-ensure_divisible_by_4_replicate and -ensure_divisible_by_4_resize can't be used together: give only one of them\n");
		else if (o.m_ensure_div4_replicate_given && o.m_ensure_div4_point_given)
			error_printf("-ensure_divisible_by_4_replicate and -ensure_divisible_by_4_point can't be used together: give only one of them\n");
		else
			error_printf("-ensure_divisible_by_4_resize and -ensure_divisible_by_4_point can't be used together: give only one of them\n");
		return 0;
	}

	// Runs after the whole command line is parsed, so -quiet works wherever it appears.
	const bool status_output = o.m_comp_params.m_status_output;
	if (!expand_listing_files(o.m_input_filenames, status_output) || !expand_listing_files(o.m_input_alpha_filenames, status_output))
		return 0;

	if (!expand_multifile(o))
		return 0;

	// Mip filtering colorspace: -mip_srgb/-mip_linear are overrides and win wherever they appear on the command line (a later
	// -srgb/-linear/-photo/-normal_map doesn't undo them); otherwise mips are filtered in the source data's colorspace, as in basisu.
	if (o.m_mip_srgb_override >= 0)
		o.m_comp_params.m_mip_srgb = (o.m_mip_srgb_override != 0);
	else if (!o.m_comp_params.m_mip_srgb.was_changed())
		o.m_comp_params.m_mip_srgb = (bool)o.m_comp_params.m_perceptual;

	return 1;
}

//-----------------------------------------------------------------------------------

static const char* tex_type_string(basist::basis_texture_type t)
{
	switch (t)
	{
	case basist::cBASISTexType2D: return "2d";
	case basist::cBASISTexType2DArray: return "2darray";
	case basist::cBASISTexTypeCubemapArray: return "cubemap";
	case basist::cBASISTexTypeVideoFrames: return "video";
	case basist::cBASISTexTypeVolume: return "3d";
	default: break;
	}
	return "?";
}

static const char* srgb_hint_string(dds_srgb_hint h)
{
	return (h == cDDSSRGBHint_SRGB) ? "sRGB (-out_srgb)" : ((h == cDDSSRGBHint_Linear) ? "UNORM/linear (-out_linear)" : "follow the source data setting");
}

// -debug: print every resolved parameter and where it came from. (The owner wants this to be complete: when adding an
// option, add its value here too.)
// The Zstd level for basis_compressor_params::m_lz_rdo_zstd_level (plain ASTC LDR -lrdo): our own KTX2 writer's level when it writes Zstd-supercompressed
// .ktx2 (write_ktx2_from_packed(), -ktx2_zstandard_level), else -1. basis_compressor's in-memory KTX2 must stay uncompressed (pack_texture_from_comp_ktx2()),
// so at -1 its rule picks level 6 (no Zstd in the output: the user may compress it later).
static int get_lz_rdo_zstd_level(const pack_options& o, pack_container container)
{
	return ((container == cPackContainerKTX2) && o.m_ktx2_zstd) ? o.m_ktx2_zstd_level : -1;
}

static void dump_resolved_params(const pack_options& o, const dds_export_params& dp, pack_container container, const char* pContainer_source,
	const std::string& output_filename, bool hdr_output, uint32_t num_threads)
{
	const basis_compressor_params& p = o.m_comp_params;
	const char* pFmt = get_dds_output_format_string(dp.m_format);

	fmt_debug_printf("basisu_pack: resolved parameters [source]\n");

	fmt_debug_printf(" Inputs ({}) [{}]:\n", o.m_input_filenames.size_u32(), o.m_input_sources.size() ? o.m_input_sources.c_str() : "none");
	for (uint32_t i = 0; i < o.m_input_filenames.size(); i++)
		fmt_debug_printf("  {}: \"{}\"\n", i, o.m_input_filenames[i]);
	fmt_debug_printf(" Alpha inputs ({}) [{}]:\n", o.m_input_alpha_filenames.size_u32(), o.source_of("alpha_inputs"));
	for (uint32_t i = 0; i < o.m_input_alpha_filenames.size(); i++)
		fmt_debug_printf("  {}: \"{}\"\n", i, o.m_input_alpha_filenames[i]);

	fmt_debug_printf(" Output:\n");
	fmt_debug_printf("  format: {} ({}) [{}]\n", pFmt, hdr_output ? "HDR" : "LDR", o.m_format_token.size() ? o.source_of("format") : "default, with warning");
	fmt_debug_printf("  container: {} [{}]\n", g_containers[container].m_pName, pContainer_source);
	fmt_debug_printf("  output file: \"{}\" [{}]\n", output_filename, o.m_output_filename.size() ? o.source_of("output_file") : "derived from the first input");
	fmt_debug_printf("  output path: \"{}\" [{}]\n", o.m_output_path, o.source_of("output_path"));
	const char* pResolved = "UNORM (format has no sRGB variant)";
	if (hdr_output)
		pResolved = "linear (HDR data is always linear)";
	else if (pack_format_has_srgb_variant(dp.m_format))
	{
		const bool srgb = (dp.m_srgb_hint == cDDSSRGBHint_FollowComp) ? (bool)p.m_ktx2_and_basis_srgb_transfer_function : (dp.m_srgb_hint == cDDSSRGBHint_SRGB);
		pResolved = srgb ? "sRGB" : "UNORM";
	}
	fmt_debug_printf("  header sRGB hint: {} [{}]; resolves to: {}\n", srgb_hint_string(dp.m_srgb_hint), o.source_of("srgb_hint"), pResolved);
	fmt_debug_printf("  ktx2 zstd: {} level {} [{}, {}] (KTX2 container only)\n", o.m_ktx2_zstd, o.m_ktx2_zstd_level, o.source_of("ktx2_zstd"), o.source_of("ktx2_zstd_level"));

	fmt_debug_printf(" Source prep:\n");
	fmt_debug_printf("  tex_type: {} [{}]\n", tex_type_string(p.m_tex_type), o.source_of("tex_type"));
	fmt_debug_printf("  prep mode: {}\n", hdr_output ? "UASTC HDR 4x4 (HDR slices; LDR inputs upconverted)" : "XUBC7 (LDR slices)");
	fmt_debug_printf("  y_flip: {} [{}]\n", (bool)p.m_y_flip, o.source_of("y_flip"));
	std::string swz;
	for (uint32_t i = 0; i < 4; i++)
		swz += "rgba"[p.m_swizzle[i] & 3];
	fmt_debug_printf("  swizzle: {} [{}]\n", swz, o.source_of("swizzle"));
	fmt_debug_printf("  resample: {}x{} [{}], resample_factor: {} [{}]\n", (int)p.m_resample_width, (int)p.m_resample_height, o.source_of("resample"),
		(float)p.m_resample_factor, o.source_of("resample_factor"));
	fmt_debug_printf("  resample_filter: \"{}\" [{}], resample_filter_scale: {} [{}] (edges clamped, or per mip_wrapping with ensure_div4_mode resize; HDR always tent)\n", p.m_resample_filter, o.source_of("resample_filter"),
		(float)p.m_resample_filter_scale, o.source_of("resample_filter_scale"));
	{
		const ensure_div4_mode m = p.m_ensure_div4_mode;
		const char* pMode = (m == ensure_div4_mode::cReplicate) ? "replicate" :
			((m == ensure_div4_mode::cResize) ? (p.m_mip_wrapping ? "resize (resample_filter, wrapped: mip_wrapping; HDR always tent)" : "resize (resample_filter, clamped: mip_wrapping off; HDR always tent)") :
			((m == ensure_div4_mode::cPointResample) ? "point" : "none"));
		fmt_debug_printf("  ensure_div4_mode: {} [{}]\n", pMode, o.source_of("ensure_div4_mode"));
	}
	fmt_debug_printf("  renorm: {} [{}]\n", (bool)p.m_renormalize, o.source_of("renorm"));
	fmt_debug_printf("  check_for_alpha: {} [{}], force_alpha: {} [{}]\n", (bool)p.m_check_for_alpha, o.source_of("check_for_alpha"), (bool)p.m_force_alpha, o.source_of("force_alpha"));
	fmt_debug_printf("  source data sRGB (perceptual): {} [{}]\n", (bool)p.m_perceptual, o.source_of("perceptual"));
	fmt_debug_printf("  sRGB transfer function flag: {} [{}]\n", (bool)p.m_ktx2_and_basis_srgb_transfer_function, o.source_of("srgb_transfer"));
	fmt_debug_printf("  LDR channel weights: {} {} {} {} [{}]\n", p.m_ldr_channel_weights[0], p.m_ldr_channel_weights[1], p.m_ldr_channel_weights[2], p.m_ldr_channel_weights[3],
		o.source_of("channel_weights"));
	fmt_debug_printf("  HDR upconversion: sRGB->linear: {} [{}], black bias: {} [{}], nit multiplier: {} [{}] (0 = 100 nits)\n",
		(bool)p.m_ldr_hdr_upconversion_srgb_to_linear, o.source_of("hdr_upconv_srgb_to_linear"),
		(float)p.m_ldr_hdr_upconversion_black_bias, o.source_of("hdr_upconv_black_bias"),
		(float)p.m_ldr_hdr_upconversion_nit_multiplier, o.source_of("hdr_upconv_nit_multiplier"));

	fmt_debug_printf(" Mipmaps:\n");
	fmt_debug_printf("  mip_gen: {} [{}]\n", (bool)p.m_mip_gen, o.source_of("mip_gen"));
	fmt_debug_printf("  mip_filter: \"{}\" [{}], mip_scale: {} [{}]\n", p.m_mip_filter, o.source_of("mip_filter"), (float)p.m_mip_scale, o.source_of("mip_scale"));
	fmt_debug_printf("  mip_srgb: {} [{}]\n", (bool)p.m_mip_srgb, (o.m_mip_srgb_override >= 0) ? "-mip_srgb/-mip_linear override" :
		(p.m_mip_srgb.was_changed() ? o.source_of("mip_srgb") : "follows the source data setting"));
	fmt_debug_printf("  mip_renorm: {} [{}], mip_wrapping: {} [{}], mip_fast: {} [{}], mip_smallest: {} [{}]\n",
		(bool)p.m_mip_renormalize, o.source_of("mip_renorm"), (bool)p.m_mip_wrapping, o.source_of("mip_wrapping"),
		(bool)p.m_mip_fast, o.source_of("mip_fast"), (int)p.m_mip_smallest_dimension, o.source_of("mip_smallest"));

	fmt_debug_printf(" Encoders:\n");
	fmt_debug_printf("  quality: {} [{}], effort: {} [{}] (-1 = the codec's default; effort: ASTC LDR and HDR; quality: ASTC HDR 6x6 only)\n", o.m_quality_level, o.source_of("quality"), o.m_effort_level, o.source_of("effort"));
	fmt_debug_printf("  bc1 quality (encode_bc1 flags): {} [{}]\n", dp.m_bc1_flags, o.source_of("bc1_quality"));
	fmt_debug_printf("  bc7 encoder: {} [{}]\n", (dp.m_bc7_encoder == cDDSBC7Encoder_BC7E_Scalar) ? "bc7e_scalar" : "bc7f", o.source_of("bc7_encoder"));
	fmt_debug_printf("  bc7f level: {} [{}], bc7f flags: {} [{}], exact opaque alpha: {} [{}]\n", dp.m_bc7f_level, o.source_of("bc7f_level"),
		(dp.m_bc7f_flags >= 0) ? string_format("0x%X", (uint32_t)dp.m_bc7f_flags) : std::string("from the level"), o.source_of("bc7f_flags"),
		dp.m_bc7_exact_opaque_alpha, o.source_of("bc7_exact_opaque_alpha"));
	fmt_debug_printf("  bc7e_scalar level: {} [{}]\n", dp.m_bc7e_scalar_level, o.source_of("bc7e_scalar_level"));
	fmt_debug_printf("  bc6h: diff modes: {} [{}], 2-subset patterns: {} [{}], hq_ls: {} [{}], brute force weight4: {} [{}]\n",
		dp.m_bc6h_num_diff_endpoint_modes, o.source_of("bc6h_diff_modes"), dp.m_bc6h_max_2subset_pats, o.source_of("bc6h_2subset_pats"),
		dp.m_bc6h_hq_ls, o.source_of("bc6h_hq_ls"), dp.m_bc6h_brute_force_weight4, o.source_of("bc6h_brute_force_w4"));
	if (dds_output_format_is_hdr(dp.m_format))
	{
		fmt_debug_printf("  HDR data limits (basisu's HDR prep): alpha is 1.0, negatives/NaN/Inf become 0, values above 65216 are rescaled (KTX2 records the scale in KTXmapRange)\n");
		if (dp.m_format == cDDSFmtASTC_HDR_4x4)
		{
			fmt_debug_printf("  astc hdr 4x4 encoder: {} [{}]\n", dp.m_astc_hdr_4x4_rt ? "real-time (astc_hdr_4x4_rt)" : "basis_compressor UASTC HDR 4x4", o.source_of("astc_hdr_4x4_encoder"));
			if (dp.m_astc_hdr_4x4_rt)
				fmt_debug_printf("  astc hdr rt: ls passes {}, log bias {}, weights {} {} {}, refine weights {}, full submode search {} [{}]\n",
					dp.m_astc_hdr_rt_ls_passes, dp.m_astc_hdr_rt_log_bias, dp.m_astc_hdr_rt_weights[0], dp.m_astc_hdr_rt_weights[1], dp.m_astc_hdr_rt_weights[2],
					dp.m_astc_hdr_rt_refine_weights, dp.m_astc_hdr_rt_full_submode_search, o.source_of("astc_hdr_rt"));
			else
				fmt_debug_printf("  uastc hdr 4x4: level {} [{}], uber mode {} [{}], ultra quant {} [{}], favor astc {} [{}]\n",
					(int)p.m_uastc_hdr_4x4_options.m_level, o.source_of("uastc_level"), (bool)p.m_uastc_hdr_4x4_options.m_allow_uber_mode, o.source_of("hdr_uber_mode"),
					(bool)p.m_uastc_hdr_4x4_options.m_ultra_quant, o.source_of("hdr_ultra_quant"), (bool)p.m_hdr_favor_astc, o.source_of("hdr_favor_astc"));
		}
		if (dp.m_format == cDDSFmtASTC_HDR_6x6)
		{
			const astc_6x6_hdr::astc_hdr_6x6_global_config& c = p.m_astc_hdr_6x6_options;
			fmt_debug_printf("  astc hdr 6x6: lambda {} [{}], comp levels {}-{} [{}, {}], jnd {} ({}) [{}], extra patterns {} [{}], brute force patterns {} [{}]\n",
				c.m_lambda, o.source_of("hdr_6x6_lambda"), c.m_master_comp_level, c.m_highest_comp_level, o.source_of("hdr_6x6_level"), o.source_of("hdr_6x6_comp_levels"),
				c.m_jnd_optimization, c.m_jnd_delta_itp_thresh, o.source_of("hdr_6x6_jnd"), c.m_extra_patterns_flag, o.source_of("hdr_6x6_extra_pats"),
				c.m_brute_force_partition_matching, o.source_of("hdr_6x6_brute_force_pats"));
			fmt_debug_printf("  astc hdr 6x6: gaussian fallbacks {}/{}, strengths {}/{} [{}], rec 2020 {} [{}]\n", c.m_gaussian1_fallback, c.m_gaussian2_fallback,
				c.m_gaussian1_strength, c.m_gaussian2_strength, o.source_of("hdr_6x6_gaussian"), c.m_rec2020_bt2100_color_gamut, o.source_of("rec_2020"));
		}
	}
	if (dds_output_format_is_pvrtc1(dp.m_format))
		fmt_debug_printf("  pvrtc1 encoder: real-time (basist::encode_pvrtc1); power-of-2 dims; levels below 8x8 are tiled to the 2x2 block minimum\n");
	if (dds_output_format_is_etc(dp.m_format))
	{
		fmt_debug_printf("  etc encoder: real-time (etc1f / etc2f / EAC)\n");
		fmt_debug_printf("  etc rt: etc2 high quality: {} [{}], eac high quality: {} [{}], full etc2: {} [{}]{}\n",
				dp.m_etc2_high_quality, o.source_of("etc2_hq"), dp.m_eac_high_quality, o.source_of("eac_hq"), dp.m_full_etc2, o.source_of("etc2_full"),
				(dp.m_format == cDDSFmtEAC_RG11) ? ", RG11 packs source R,G" : "");
	}
	if (dds_output_format_is_astc(dp.m_format) && !dds_output_format_is_astc_hdr(dp.m_format))
	{
		static const char* const s_comp_names[] = { "auto", "basisu", "astcg", "astcf", "basisu+astcg", "basisu+astcf", "all", "astcf+astcg", "auto_basisu_astcf" };
		static_assert(std::size(s_comp_names) == (size_t)xuastc_ldr_astc_comp_selection::cTotal, "s_comp_names out of sync with xuastc_ldr_astc_comp_selection");
		const int cs = (int)p.m_xuastc_ldr_astc_comp_selection;
		fmt_debug_printf("  astc encoder: {} [{}]\n", dp.m_astc_rt ? "real-time bc7f->ASTC 4x4 (-astc_rt)" : "basis_compressor ASTC LDR", o.source_of("astc_rt"));
		if (dp.m_astc_rt)
		{
			fmt_debug_printf("  astc_rt bc7f flags: {} [{}] (0 = the encoder's default set)\n", string_format("0x%X", dp.m_astc_rt_bc7f_flags), o.source_of("astc_rt_bc7f_flags"));
			fmt_debug_printf("  lrdo (LZ-RDO) level: {} [{}] (ignored with -astc_rt)\n", (int)p.m_lrdo_level, o.source_of("lrdo"));
		}
		else
		{
			const int model_level = get_lz_rdo_zstd_level(o, container);
			// (-1: basis_compressor's rule picks the model level; the encoder's own -debug output prints the level it used)
			fmt_debug_printf("  lrdo (LZ-RDO) level: {} [{}] (0 = off), Zstd model level: {} ({})\n", (int)p.m_lrdo_level, o.source_of("lrdo"),
				model_level, (model_level >= 0) ? "the .ktx2 Zstd level" : "basis_compressor rule; no Zstd in this output");
			fmt_debug_printf("  astc decode profile: {} (from the source data setting; see 'sRGB transfer function flag')\n", (bool)p.m_ktx2_and_basis_srgb_transfer_function ? "sRGB" : "linear");
			fmt_debug_printf("  astc component encoder selection: {} [{}]\n", ((cs >= 0) && ((size_t)cs < std::size(s_comp_names))) ? s_comp_names[cs] : "?", o.source_of("astc_comp"));
			fmt_debug_printf("  astc blurring: {} [{}], heavy subset usage: {} [{}], self validate: {} [{}]\n", (bool)p.m_xuastc_ldr_blurring, o.source_of("astc_blurring"),
				(bool)p.m_xuastc_ldr_heavy_subset_usage, o.source_of("astc_heavy_subsets"), (bool)p.m_xuastc_ldr_self_validate, o.source_of("astc_self_validate"));
			fmt_debug_printf("  astc deblocking mode: {} [{}], deblocking passes: {} [{}]\n", (int)p.m_xuastc_ldr_deblocking_mode, o.source_of("astc_deblocking"),
				(int)p.m_xuastc_ldr_num_deblocking_passes, o.source_of("astc_deblocking_passes"));
			fmt_debug_printf("  astc sharpen mode: {}, amount: {} [{}], sigma: {} [{}]\n", (int)p.m_xuastc_ldr_sharpen_mode, (float)p.m_xuastc_ldr_sharpen_amount, o.source_of("astc_sharpen"), (float)p.m_xuastc_ldr_sharpen_sigma, o.source_of("astc_sharpen_sigma"));
			fmt_debug_printf("  astc force-disable subsets: {} [{}], force-disable RGB dual plane: {} [{}]\n", (bool)p.m_xuastc_ldr_force_disable_subsets, o.source_of("astc_subsets"),
				(bool)p.m_xuastc_ldr_force_disable_rgb_dual_plane, o.source_of("astc_dual_plane"));
			fmt_debug_printf("  astc debug block: {},{} [{}]\n", (int)p.m_xuastc_ldr_debug_block_x, (int)p.m_xuastc_ldr_debug_block_y, o.source_of("astc_debug_block"));
			fmt_debug_printf("  (the compressor prints its full resolved ASTC LDR configuration during the encode)\n");
		}
	}

	fmt_debug_printf(" Misc:\n");
	fmt_debug_printf("  threads: {} (multithreading: {} [{}], max_threads: {} [{}])\n", num_threads, (bool)p.m_multithreading, o.source_of("multithreading"),
		o.m_max_threads, o.source_of("max_threads"));
#if BASISU_SUPPORT_SSE
	fmt_debug_printf("  SIMD: {} (encoder SSE 4.1: {}, transcoder: {}) [{}]\n", g_use_simd_if_available ? "allowed" : "disabled",
		(uint32_t)g_cpu_supports_sse41, basist::basisu_transcoder_get_simd_kind(), o.source_of("simd"));
#else
	fmt_debug_printf("  SIMD: {} (transcoder: {}) [{}]\n", g_use_simd_if_available ? "allowed" : "disabled",
		basist::basisu_transcoder_get_simd_kind(), o.source_of("simd"));
#endif
	fmt_debug_printf("  status output: {} [{}], debug: {} [{}], stats: {} [{}]\n", (bool)p.m_status_output, o.source_of("status_output"),
		(bool)p.m_debug, o.source_of("debug"), (bool)p.m_compute_stats, o.source_of("stats"));
	fmt_debug_printf("  unpack_png: {} [{}], zstd size stats: {} [{}]\n", o.m_unpack_png, o.source_of("unpack_png"),
		o.m_zstd_size_stats, o.source_of("zstd_size_stats"));
	fmt_debug_printf("  KTX1 legacy writer (test oracle): {} [{}]\n", o.m_dev_ktx1_legacy_writer, o.source_of("dev_ktx1_legacy_writer"));
	fmt_debug_printf("  dev encode time: {} [{}]\n", o.m_dev_encode_time, o.source_of("dev_encode_time"));
}

//-----------------------------------------------------------------------------------

// Which source channels a format stores (for its stats): first channel and count, and whether it stores alpha.
static void get_stats_channels(dds_output_format fmt, uint32_t& first_chan, uint32_t& num_chans, bool& has_alpha)
{
	first_chan = 0;
	switch (fmt)
	{
	case cDDSFmtBC4: case cDDSFmtEAC_R11: case cDDSFmtR8:
		num_chans = 1; has_alpha = false; return;
	case cDDSFmtBC5: case cDDSFmtEAC_RG11: case cDDSFmtR8G8:
		num_chans = 2; has_alpha = false; return;
	case cDDSFmtBC1: case cDDSFmtETC1: case cDDSFmtETC2_RGB: case cDDSFmtR5G6B5: case cDDSFmtB5G6R5: case cDDSFmtPVRTC1_RGB:
		num_chans = 3; has_alpha = false; return;
	default:
		num_chans = dds_output_format_is_hdr(fmt) ? 3 : 4;
		has_alpha = !dds_output_format_is_hdr(fmt);
		return;
	}
}

static void print_psnr_line(const char* pLabel, const image_metrics& em)
{
	if (em.m_psnr >= 99.0f)
		fmt_printf("  {} Max: {3.3} Mean: {3.3} RMS: {3.3} PSNR: lossless\n", pLabel, em.m_max, em.m_mean, em.m_rms);
	else
		fmt_printf("  {} Max: {3.3} Mean: {3.3} RMS: {3.3} PSNR: {2.3} dB\n", pLabel, em.m_max, em.m_mean, em.m_rms, em.m_psnr);
}

// -unpack_png's file name for a subresource.
static std::string unpack_png_name(const std::string& png_base, uint32_t level, uint32_t face, uint32_t layer, bool hdr)
{
	return string_format("%s_unpacked_level_%u_face_%u_layer_%04u.%s", png_base.c_str(), level, face, layer, hdr ? "exr" : "png");
}

// -stats / -unpack_png: decodes every subresource of the packed texture with the library's decoders and compares it with the prepared
// slice it was packed from (after resampling, mipmapping, swizzling and HDR prep, so this measures the encoder alone), using basisu's
// image_metrics. LDR: per channel, the stored channels together, and luma (709); HDR: per channel and RGB in half float space (as basisu
// -stats), and log2 RGB. Ends with a summary over all subresources.
static bool print_pack_stats(const pack_options& o, const basis_compressor& comp, const packed_texture& tex, bool astc_srgb_profile, const std::string& png_base)
{
	const bool print = o.m_comp_params.m_compute_stats != 0;
	const dds_output_format fmt = tex.m_format;
	const bool hdr = dds_output_format_is_hdr(fmt);
	const bool verify_fast = print && !hdr && ((bool)o.m_comp_params.m_verify_fast_metrics || basisu_get_verify_fast_metrics());
	uint32_t verify_ldr_checks = 0;

	if (print && hdr && ((bool)o.m_comp_params.m_verify_fast_metrics || basisu_get_verify_fast_metrics()))
		warning_printf("-verify_fast_metrics only applies to LDR metrics (ignored for HDR).\n");

	std::string err;
	basisu::vector<int> slice_map;
	if (print && !get_packed_slice_map(tex, comp, slice_map, err))
	{
		error_printf("-stats: %s\n", err.c_str());
		return false;
	}

	uint32_t first_chan, num_chans;
	bool has_alpha;
	get_stats_channels(fmt, first_chan, num_chans, has_alpha);
	const uint32_t main_chans = has_alpha ? 3 : num_chans;		// the "main" PSNR: RGB for color formats, else the stored channels
	static const char* const s_chan_names = "RGBA";

	if (print)
	{
		fmt_printf("\nQuality stats: {} decoded with basisu's decoders vs. the prepared source images", get_dds_output_format_string(fmt));
		if (dds_output_format_is_astc(fmt) && !dds_output_format_is_astc_hdr(fmt))
			fmt_printf(" (ASTC {} decode profile, as encoded)", astc_srgb_profile ? "sRGB" : "linear");
		if (!hdr)
			fmt_printf(" [{}]", basisu_metrics_engine_tag(comp.get_params().m_use_fast_metrics));
		fmt_printf("\n{}\n", hdr ? "HDR: errors in half float space, and in log2 space (as basisu -stats)." :
			"PSNR on the stored 8-bit values. Channels the format doesn't store aren't measured.");
	}

	double sum_main = 0.0, min_main = 1e+30;
	uint32_t num_subres = 0, worst_level = 0, worst_layer = 0, worst_face = 0;

	image ldr;
	imagef hdrf;
	for (uint32_t layer = 0; layer < tex.m_layers; layer++)
	{
		for (uint32_t face = 0; face < tex.m_faces; face++)
		{
			for (uint32_t level = 0; level < tex.m_levels; level++)
			{
				if (!unpack_packed_subresource(tex, layer, face, level, astc_srgb_profile, ldr, hdrf, err))
				{
					error_printf("-stats: level %u, layer %u, face %u: %s\n", level, layer, face, err.c_str());
					return false;
				}

				if (print)
				{
					const int slice_index = slice_map[tex.get_index(layer, face, level)];
					const uint32_t w = tex.get_level_width(level), h = tex.get_level_height(level);

					fmt_printf("Level {} ({}x{})", level, w, h);
					if (tex.m_layers > 1)
						fmt_printf(", layer {}", layer);
					if (tex.m_faces > 1)
						fmt_printf(", face {}", face);
					fmt_printf(":\n");

					image_metrics em;
					double main_psnr = 0.0;
					if (hdr)
					{
						const imagef& ref = comp.get_slice_images_hdr()[slice_index];
						for (uint32_t c = 0; c < 3; c++)
						{
							em.calc_half(ref, hdrf, c, 1, true);
							printf("  %c:   ", s_chan_names[c]);
							em.print_hp();
						}
						em.calc_half(ref, hdrf, 0, 3, true);
						main_psnr = em.m_psnr;
						fmt_printf("  RGB: ");
						em.print_hp();
						em.calc(ref, hdrf, 0, 3, true, true);
						fmt_printf("  Log2 RGB: ");
						em.print_hp();
					}
					else
					{
						const image& ref = comp.get_slice_images()[slice_index];
						const int use_fast_ovr = comp.get_params().m_use_fast_metrics;
						// When verify_fast is enabled, always run the full fused-all LDR verification
						// (RGB, RGBA, RG, R, G, B, A, Y709, Y601) so PASSED never reports partial checks
						// even on 1-channel formats like BC4/EAC_R11/R8.
						if (num_chans > 1 || verify_fast)
						{
							ldr_image_metrics_all all_m;
							if (!calc_ldr_image_metrics_all_maybe_fast(ref, ldr, all_m, use_fast_ovr, verify_fast))
							{
								if (verify_fast)
								{
									error_printf("Fast metrics verification FAILED (level %u, layer %u, face %u, backend=%s)!\n", level, layer, face, metrics_backend_name(metrics_get_active_backend()));
									return false;
								}
							}
							else if (verify_fast)
								verify_ldr_checks++;
							const image_metrics& main_m = (first_chan == 0 && main_chans == 3) ? all_m.m_rgb :
								((first_chan == 0 && main_chans == 2) ? all_m.m_rg :
								((first_chan == 0 && main_chans == 4) ? all_m.m_rgba : all_m.m_r));
							main_psnr = main_m.m_psnr;
							print_psnr_line(has_alpha ? "RGB: " : ((num_chans == 1) ? "R:   " : ((num_chans == 2) ? "RG:  " : "RGB: ")), main_m);
							if (num_chans > 1)
							{
								if (has_alpha)
									print_psnr_line("RGBA:", all_m.m_rgba);
								const image_metrics* pChans[4] = { &all_m.m_r, &all_m.m_g, &all_m.m_b, &all_m.m_a };
								for (uint32_t c = 0; c < num_chans; c++)
								{
									const char lbl[6] = { s_chan_names[c], ':', ' ', ' ', ' ', 0 };
									print_psnr_line(lbl, *pChans[c]);
								}
								if (num_chans >= 3)
									print_psnr_line("Y709:", all_m.m_y709);
							}
						}
						else
						{
							calc_ldr_image_metrics_maybe_fast(ref, ldr, first_chan, main_chans, true, false, em, use_fast_ovr, false);
							main_psnr = em.m_psnr;
							print_psnr_line(has_alpha ? "RGB: " : ((num_chans == 1) ? "R:   " : ((num_chans == 2) ? "RG:  " : "RGB: ")), em);
						}
					}

					sum_main += main_psnr;
					num_subres++;
					if (main_psnr < min_main)
					{
						min_main = main_psnr;
						worst_level = level;
						worst_layer = layer;
						worst_face = face;
					}
				}

				if (o.m_unpack_png)
				{
					// (main() checked every name against the inputs before this.)
					const std::string fn = unpack_png_name(png_base, level, face, layer, hdr);
					const bool ok = hdr ? write_exr(fn.c_str(), hdrf, 3, 0) : save_png(fn, ldr);
					if (!ok)
					{
						error_printf("-unpack_png: failed writing \"%s\"\n", fn.c_str());
						return false;
					}
					if (o.m_comp_params.m_status_output)
						printf("Wrote \"%s\"\n", fn.c_str());
				}
			}
		}
	}

	if (print && num_subres)
	{
		const char* pWhat = hdr ? "RGB (half)" : (has_alpha ? "RGB" : ((num_chans == 1) ? "R" : ((num_chans == 2) ? "RG" : "RGB")));
		// image_metrics reports an exact match as 100 dB (LDR) or 1000 dB (HDR half float).
		const double lossless_db = hdr ? 999.0 : 99.0;
		if (min_main >= lossless_db)
			fmt_printf("Summary ({} subresource(s)): {} lossless (every subresource decodes exactly to its source)\n\n", num_subres, pWhat);
		else
			fmt_printf("Summary ({} subresource(s)): {} PSNR average {3.3} dB, worst {3.3} dB (level {}, layer {}, face {})\n\n",
				num_subres, pWhat, sum_main / num_subres, min_main, worst_level, worst_layer, worst_face);
	}
	if (verify_fast && verify_ldr_checks && o.m_comp_params.m_status_output)
	{
		printf("Fast metrics verification PASSED (backend=%s, %u LDR check(s)).\n",
			metrics_backend_name(metrics_get_active_backend()), verify_ldr_checks);
	}
	return true;
}

static void print_output_size_stats(const pack_options& o, const packed_texture& tex, pack_container container, const uint8_vec& file_bytes);

// Warn about CLI options and option combinations that are silently ignored or overwritten for the resolved format/container/inputs.
// Purely diagnostic (never modifies options); carefully skips preset-driven fields (e.g. -normal_map, -photo, -srgb, -linear) so
// presets never trigger false warnings.
static void warn_ignored_options(const pack_options& o, const dds_export_params& dp, pack_container container,
	bool hdr_output, bool all_hdr_inputs, bool is_astc_hdr, bool astc_encode)
{
	auto given = [&](const char* pKey) -> bool { return strcmp(o.source_of(pKey), "default") != 0; };
	auto append_opt = [](std::string& dst, const char* pName)
	{
		if (!pName || !pName[0])
			return;
		if (dst.size())
			dst += ", ";
		dst += pName;
	};

	const char* pFmt = get_dds_output_format_string(dp.m_format);
	const char* pCont = g_containers[container].m_pName;
	const bool is_astc_ldr_comp = astc_encode && !is_astc_hdr;

	// ---- Container options
	if (given("ktx2_zstd") && (container != cPackContainerKTX2))
		warning_printf("-ktx2_no_zstandard is ignored for %s output (KTX2 only)\n", pCont);

	if (given("ktx2_zstd_level"))
	{
#if BASISD_SUPPORT_KTX2_ZSTD
		const bool stats_uses_zstd = (bool)o.m_comp_params.m_status_output && o.m_zstd_size_stats;
#else
		const bool stats_uses_zstd = false;
#endif
		if (container != cPackContainerKTX2)
		{
			if (stats_uses_zstd)
				warning_printf("-ktx2_zstandard_level %d does not affect the written %s file (only used for the informational Zstd size-stats printout)\n", o.m_ktx2_zstd_level, pCont);
			else
				warning_printf("-ktx2_zstandard_level %d is ignored for %s output (KTX2 only)\n", o.m_ktx2_zstd_level, pCont);
		}
		else if (!o.m_ktx2_zstd)
		{
			if (stats_uses_zstd)
				warning_printf("-ktx2_zstandard_level %d does not affect the written uncompressed .ktx2 file because -ktx2_no_zstandard is set (only used for the informational Zstd size-stats printout)\n", o.m_ktx2_zstd_level);
			else
				warning_printf("-ktx2_zstandard_level %d is ignored because -ktx2_no_zstandard is set\n", o.m_ktx2_zstd_level);
		}
	}

	if (o.m_dev_ktx1_legacy_writer && (container != cPackContainerKTX))
		warning_printf("-dev_ktx1_legacy_writer is ignored for %s output (KTX1 only)\n", pCont);

	// ---- Multifile / Threading / Extra -alpha_file
	if (o.m_multifile_printf.empty() && (o.m_multifile_first_given || o.m_multifile_num_given))
	{
		std::string opts;
		if (o.m_multifile_first_given) append_opt(opts, "-multifile_first");
		if (o.m_multifile_num_given) append_opt(opts, "-multifile_num");
		warning_printf("%s ignored without -multifile_printf\n", opts.c_str());
	}

	if (given("max_threads") && !o.m_comp_params.m_multithreading && (o.m_max_threads > 1))
		warning_printf("-max_threads %u is ignored because -no_multithreading is set\n", o.m_max_threads);

	if (o.m_input_alpha_filenames.size() > o.m_input_filenames.size())
		warning_printf("%u extra -alpha_file argument(s) ignored (only %u input image(s))\n",
			(uint32_t)(o.m_input_alpha_filenames.size() - o.m_input_filenames.size()), o.m_input_filenames.size_u32());

	// ---- Resampling & Mipmaps
	if (given("resample") && given("resample_factor"))
		warning_printf("Both -resample and -resample_factor were given; -resample wins and -resample_factor is ignored\n");

	const bool any_resample = given("resample") || given("resample_factor") || o.m_ensure_div4_resize_given;
	if (!any_resample)
	{
		if (given("resample_filter"))
			warning_printf("-resample_filter has no effect without -resample, -resample_factor, or -ensure_divisible_by_4_resize\n");
		if (given("resample_filter_scale"))
			warning_printf("-resample_filter_scale has no effect without -resample, -resample_factor, or -ensure_divisible_by_4_resize\n");
	}

	if (!o.m_comp_params.m_mip_gen)
	{
		std::string mip_opts;
		if (given("mip_filter")) append_opt(mip_opts, o.source_of("mip_filter"));
		if (given("mip_scale")) append_opt(mip_opts, o.source_of("mip_scale"));
		if (given("mip_renorm")) append_opt(mip_opts, o.source_of("mip_renorm"));
		if (given("mip_fast")) append_opt(mip_opts, o.source_of("mip_fast"));
		if (given("mip_smallest")) append_opt(mip_opts, o.source_of("mip_smallest"));
		if (o.m_mip_srgb_override >= 0) append_opt(mip_opts, (o.m_mip_srgb_override > 0) ? "-mip_srgb" : "-mip_linear");
		if (mip_opts.size())
			warning_printf("Mipmap option(s) ignored without -mipmap: %s\n", mip_opts.c_str());
		if (given("mip_wrapping") && !o.m_ensure_div4_resize_given)
			warning_printf("%s has no effect without -mipmap or -ensure_divisible_by_4_resize\n", o.source_of("mip_wrapping"));
	}
	else if (hdr_output)
	{
		if (given("mip_filter"))
			warning_printf("-mip_filter is ignored for HDR formats (HDR mipmaps always use a box filter)\n");
		if (o.m_mip_srgb_override >= 0)
			warning_printf("%s is ignored for HDR formats (HDR mipmaps are always filtered in linear float)\n", (o.m_mip_srgb_override > 0) ? "-mip_srgb" : "-mip_linear");
		if (given("mip_renorm"))
			warning_printf("-mip_renorm is ignored for HDR formats\n");
	}

	if (hdr_output && given("renorm"))
		warning_printf("-renorm is ignored for HDR formats (LDR only)\n");

	// ---- Alpha & Swizzle
	uint32_t first_chan = 0, num_chans = 4;
	bool fmt_has_alpha = true;
	get_stats_channels(dp.m_format, first_chan, num_chans, fmt_has_alpha);

	if (hdr_output)
	{
		if (given("check_for_alpha"))
			warning_printf("-no_alpha is ignored for HDR format %s (HDR has no alpha)\n", pFmt);
		if (given("force_alpha"))
			warning_printf("-force_alpha is ignored for HDR format %s (HDR has no alpha)\n", pFmt);
		if (o.m_separate_rg_active)
			warning_printf("-separate_rg_to_color_alpha puts G in alpha, which HDR output always sets to 1.0 (G will be lost)\n");
		else if (given("swizzle") && (o.m_comp_params.m_swizzle[3] != 3))
			warning_printf("-swizzle's 4th (alpha) channel is ignored for HDR formats (HDR alpha is always 1.0)\n");
	}
	else
	{
		if (given("check_for_alpha"))
		{
			if (given("force_alpha"))
				warning_printf("-force_alpha overrides -no_alpha (-no_alpha is ignored)\n");
			else if (o.m_comp_params.m_swizzle[3] != 3)
				warning_printf("-no_alpha is ignored because %s writes to the alpha channel\n", o.source_of("swizzle"));
			else if (o.m_input_alpha_filenames.size())
			{
				const bool swizzle_reads_alpha_to_rgb = (o.m_comp_params.m_swizzle[0] == 3) || (o.m_comp_params.m_swizzle[1] == 3) || (o.m_comp_params.m_swizzle[2] == 3);
				if (!swizzle_reads_alpha_to_rgb)
					warning_printf("-alpha_file is ignored because -no_alpha forces alpha to 255\n");
			}
		}
		if (given("force_alpha") && !fmt_has_alpha)
			warning_printf("-force_alpha is ignored for format %s (format has no alpha channel)\n", pFmt);
		if (o.m_separate_rg_active && !fmt_has_alpha)
			warning_printf("-separate_rg_to_color_alpha puts G in alpha, which format %s does not store (G will be lost)\n", pFmt);
	}

	// ---- HDR upconversion options
	{
		std::string upconv_opts;
		if (given("hdr_upconv_srgb_to_linear")) append_opt(upconv_opts, o.source_of("hdr_upconv_srgb_to_linear"));
		if (given("hdr_upconv_black_bias")) append_opt(upconv_opts, o.source_of("hdr_upconv_black_bias"));
		if (given("hdr_upconv_nit_multiplier")) append_opt(upconv_opts, o.source_of("hdr_upconv_nit_multiplier"));
		if (upconv_opts.size())
		{
			if (!hdr_output)
				warning_printf("HDR upconversion option(s) ignored for LDR format %s: %s\n", pFmt, upconv_opts.c_str());
			else if (all_hdr_inputs)
				warning_printf("HDR upconversion option(s) ignored because all inputs are already HDR: %s\n", upconv_opts.c_str());
			else if (given("hdr_upconv_black_bias") && (o.m_comp_params.m_ldr_hdr_upconversion_black_bias > 0.0f) && !o.m_comp_params.m_ldr_hdr_upconversion_srgb_to_linear)
				warning_printf("-hdr_ldr_upconversion_black_bias is ignored when -hdr_ldr_no_srgb_to_linear is set\n");
		}
	}

	// ---- Explicit -weights & preset-overwrite warnings
	const bool bc7_uses_bc7e = (dp.m_format == cDDSFmtBC7) && (dp.m_bc7_encoder == cDDSBC7Encoder_BC7E_Scalar);
	if (o.m_weights_explicit)
	{
		if (bc7_uses_bc7e && o.m_comp_params.m_perceptual)
			warning_printf("-weights is ignored by -bc7e_scalar in sRGB/perceptual mode (pass -linear, plus -out_srgb if you still want an sRGB header)\n");
		else if (!is_astc_ldr_comp && !bc7_uses_bc7e)
		{
			if (dp.m_astc_rt)
				warning_printf("-weights is ignored with -astc_rt (only used by ASTC LDR and -bc7e_scalar -linear)\n");
			else
				warning_printf("-weights is ignored for format %s (only used by ASTC LDR and -bc7e_scalar -linear)\n", pFmt);
		}
		else if (o.m_weights_overwritten_by.size() &&
			(memcmp(o.m_comp_params.m_ldr_channel_weights, o.m_weights_explicit_vals, sizeof(o.m_weights_explicit_vals)) != 0))
			warning_printf("-weights was overwritten by a later %s preset (pass -weights after %s to keep custom weights)\n",
				o.m_weights_overwritten_by.c_str(), o.m_weights_overwritten_by.c_str());
	}

	// ---- BC1 options
	if (given("bc1_quality") && (dp.m_format != cDDSFmtBC1) && (dp.m_format != cDDSFmtBC2) && (dp.m_format != cDDSFmtBC3))
		warning_printf("-bc1_quality is ignored for format %s (only applies to BC1, BC2, and BC3)\n", pFmt);

	// ---- BC7 options
	if (dp.m_format != cDDSFmtBC7)
	{
		std::string bc7_opts;
		if (given("bc7_encoder")) append_opt(bc7_opts, o.source_of("bc7_encoder"));
		if (given("bc7f_level") && (strcmp(o.source_of("bc7f_level"), o.source_of("bc7_encoder")) != 0)) append_opt(bc7_opts, o.source_of("bc7f_level"));
		if (given("bc7f_flags") && (strcmp(o.source_of("bc7f_flags"), o.source_of("bc7_encoder")) != 0)) append_opt(bc7_opts, o.source_of("bc7f_flags"));
		if (given("bc7e_scalar_level") && (strcmp(o.source_of("bc7e_scalar_level"), o.source_of("bc7_encoder")) != 0)) append_opt(bc7_opts, o.source_of("bc7e_scalar_level"));
		if (given("bc7_exact_opaque_alpha")) append_opt(bc7_opts, o.source_of("bc7_exact_opaque_alpha"));
		if (bc7_opts.size())
			warning_printf("BC7 option(s) ignored for format %s: %s\n", pFmt, bc7_opts.c_str());
	}
	else
	{
		if (dp.m_bc7_encoder == cDDSBC7Encoder_BC7E_Scalar)
		{
			if (given("bc7f_level"))
				warning_printf("%s is ignored because BC7 encoder is bc7e_scalar\n", o.source_of("bc7f_level"));
			if (given("bc7f_flags"))
				warning_printf("-bc7f_flags is ignored because BC7 encoder is bc7e_scalar\n");
		}
		else
		{
			if (given("bc7e_scalar_level"))
				warning_printf("%s is ignored because BC7 encoder is bc7f\n", o.source_of("bc7e_scalar_level"));
			if (given("bc7f_flags") && given("bc7f_level"))
				warning_printf("-bc7f_flags overrides %s (%s is ignored)\n", o.source_of("bc7f_level"), o.source_of("bc7f_level"));
		}
	}

	// ---- BC6H options
	if (dp.m_format != cDDSFmtBC6H)
	{
		std::string bc6h_opts;
		if (given("bc6h_diff_modes")) append_opt(bc6h_opts, o.source_of("bc6h_diff_modes"));
		if (given("bc6h_2subset_pats")) append_opt(bc6h_opts, o.source_of("bc6h_2subset_pats"));
		if (given("bc6h_hq_ls")) append_opt(bc6h_opts, o.source_of("bc6h_hq_ls"));
		if (given("bc6h_brute_force_w4")) append_opt(bc6h_opts, o.source_of("bc6h_brute_force_w4"));
		if (bc6h_opts.size())
			warning_printf("BC6H option(s) ignored for format %s: %s\n", pFmt, bc6h_opts.c_str());
	}
	else if (given("bc6h_diff_modes") && (dp.m_bc6h_max_2subset_pats == 0))
		warning_printf("-bc6h_diff_modes is ignored when -bc6h_2subset_pats is 0\n");

	// ---- ETC / EAC options
	if (!dds_output_format_is_etc(dp.m_format) || (dp.m_format == cDDSFmtETC1))
	{
		std::string etc_opts;
		if (o.m_etc2_hq_explicit) append_opt(etc_opts, "-etc2_hq");
		if (o.m_eac_hq_explicit) append_opt(etc_opts, "-eac_hq");
		if (given("etc2_full")) append_opt(etc_opts, "-etc2_no_full");
		if (o.m_etc_fast_given) append_opt(etc_opts, "-etc_fast");
		if (etc_opts.size())
		{
			if (dp.m_format == cDDSFmtETC1)
				warning_printf("ETC/EAC option(s) ignored for format etc1 (ETC1 has no quality settings): %s\n", etc_opts.c_str());
			else
				warning_printf("ETC/EAC option(s) ignored for format %s: %s\n", pFmt, etc_opts.c_str());
		}
	}
	else
	{
		if ((dp.m_format == cDDSFmtEAC_R11) || (dp.m_format == cDDSFmtEAC_RG11))
		{
			if (o.m_etc2_hq_explicit)
				warning_printf("-etc2_hq is ignored for format %s (only applies to ETC2_RGB and ETC2_RGBA)\n", pFmt);
			if (given("etc2_full"))
				warning_printf("-etc2_no_full is ignored for format %s (only applies to ETC2_RGB and ETC2_RGBA)\n", pFmt);
		}
		else if (dp.m_format == cDDSFmtETC2_RGB)
		{
			if (o.m_eac_hq_explicit)
				warning_printf("-eac_hq is ignored for format etc2_rgb (only applies to ETC2_RGBA, EAC_R11, and EAC_RG11)\n");
		}
		if (((dp.m_format == cDDSFmtETC2_RGB) || (dp.m_format == cDDSFmtETC2_RGBA)) && !dp.m_full_etc2 && o.m_etc2_hq_explicit)
			warning_printf("-etc2_hq is ignored when -etc2_no_full is set (plain ETC1 blocks have no HQ mode)\n");
	}

	// ---- ASTC LDR explicit options (presets like -photo/-normal_map are NOT flagged here)
	if (!is_astc_ldr_comp)
	{
		std::string astc_opts;
		if (given("astc_comp")) append_opt(astc_opts, o.source_of("astc_comp"));
		if (given("astc_blurring")) append_opt(astc_opts, o.source_of("astc_blurring"));
		if (given("astc_deblocking_explicit")) append_opt(astc_opts, o.source_of("astc_deblocking_explicit"));
		if (given("astc_deblocking_passes")) append_opt(astc_opts, o.source_of("astc_deblocking_passes"));
		if (o.m_astc_sharpen_explicit) append_opt(astc_opts, o.source_of("astc_sharpen_explicit"));
		if (given("astc_sharpen_sigma")) append_opt(astc_opts, o.source_of("astc_sharpen_sigma"));
		if (given("astc_heavy_subsets")) append_opt(astc_opts, o.source_of("astc_heavy_subsets"));
		if (given("astc_self_validate")) append_opt(astc_opts, o.source_of("astc_self_validate"));
		if (given("astc_subsets")) append_opt(astc_opts, o.source_of("astc_subsets"));
		if (given("astc_dual_plane")) append_opt(astc_opts, o.source_of("astc_dual_plane"));
		if (given("astc_debug_block")) append_opt(astc_opts, o.source_of("astc_debug_block"));
		if (astc_opts.size())
		{
			if (dp.m_astc_rt)
				warning_printf("ASTC LDR option(s) ignored with -astc_rt: %s\n", astc_opts.c_str());
			else
				warning_printf("ASTC LDR option(s) ignored for format %s: %s\n", pFmt, astc_opts.c_str());
		}
	}
	else
	{
		if (o.m_astc_sharpen_overwritten_by.size())
			warning_printf("%s was overwritten by a later %s preset (pass it after %s)\n",
				o.source_of("astc_sharpen_explicit"), o.m_astc_sharpen_overwritten_by.c_str(), o.m_astc_sharpen_overwritten_by.c_str());
		if (o.m_astc_deblocking_overwritten_by.size())
			warning_printf("%s was overwritten by a later %s preset (pass it after %s)\n",
				o.source_of("astc_deblocking_explicit"), o.m_astc_deblocking_overwritten_by.c_str(), o.m_astc_deblocking_overwritten_by.c_str());
		if (given("astc_sharpen_sigma") && (o.m_comp_params.m_xuastc_ldr_sharpen_mode == (int)xuastc_ldr_sharpen_mode::cDisabled))
			warning_printf("-xuastc_sharpen_sigma is ignored because sharpening is disabled (use -xuastc_sharpen <amount>)\n");
		if (given("astc_deblocking_passes"))
		{
			int eff_mode = (int)o.m_comp_params.m_xuastc_ldr_deblocking_mode;
			const bool deblock_auto = !given("astc_deblocking_explicit");
			if (((container == cPackContainerASTC) || (container == cPackContainerKTX)) && deblock_auto &&
				(eff_mode == (int)xuastc_ldr_deblocking_mode::cUseSCDAndFilteringOnlyLargestBlocks))
				eff_mode = (int)xuastc_ldr_deblocking_mode::cDisabled;

			uint32_t bw = 4, bh = 4;
			dds_output_format_block_dims(dp.m_format, bw, bh);
			const uint32_t texels = bw * bh;
			// Mirrors basis_compressor's SCD activation rule (basisu_comp.cpp).
			const bool largest_enables_scd = (texels >= basist::BASISU_DEBLOCKING_BLOCK_SIZE_THRESHOLD) ||
				((texels >= 40) && (texels <= 64) && ((int)o.m_comp_params.m_lrdo_level > 20));
			const bool scd_on = (eff_mode == (int)xuastc_ldr_deblocking_mode::cUseSCDAndFilteringAllBlockSizes) ||
				(eff_mode == (int)xuastc_ldr_deblocking_mode::cUseSCDNoFiltering) ||
				((eff_mode == (int)xuastc_ldr_deblocking_mode::cUseSCDAndFilteringOnlyLargestBlocks) && largest_enables_scd);
			if (!scd_on)
				warning_printf("-xuastc_deblocking_num_passes is ignored because SCD deblocking is disabled for this format/mode\n");
		}
	}

	// ---- ASTC HDR 4x4 options
	auto append_astc_hdr_rt_opts = [&](std::string& dst)
	{
		if (given("astc_hdr_rt_ls_passes")) append_opt(dst, "-astc_hdr_rt_ls_passes");
		if (given("astc_hdr_rt_log_bias")) append_opt(dst, "-astc_hdr_rt_log_bias");
		if (given("astc_hdr_rt_weights")) append_opt(dst, "-astc_hdr_rt_weights");
		if (given("astc_hdr_rt_no_refine")) append_opt(dst, "-astc_hdr_rt_no_refine");
		if (given("astc_hdr_rt_full_submode")) append_opt(dst, "-astc_hdr_rt_full_submode");
	};
	if (dp.m_format != cDDSFmtASTC_HDR_4x4)
	{
		std::string h4_opts;
		if (given("uastc_level")) append_opt(h4_opts, o.source_of("uastc_level"));
		if (given("hdr_uber_mode")) append_opt(h4_opts, o.source_of("hdr_uber_mode"));
		if (given("hdr_ultra_quant")) append_opt(h4_opts, o.source_of("hdr_ultra_quant"));
		if (given("hdr_favor_astc")) append_opt(h4_opts, o.source_of("hdr_favor_astc"));
		if (given("astc_hdr_4x4_encoder")) append_opt(h4_opts, o.source_of("astc_hdr_4x4_encoder"));
		if (o.m_astc_hdr_4x4_rt_opt_given) append_astc_hdr_rt_opts(h4_opts);
		if (h4_opts.size())
			warning_printf("ASTC_HDR_4x4 option(s) ignored for format %s: %s\n", pFmt, h4_opts.c_str());
	}
	else if (dp.m_astc_hdr_4x4_rt)
	{
		std::string lib_opts;
		if (given("uastc_level")) append_opt(lib_opts, o.source_of("uastc_level"));
		if (given("hdr_uber_mode")) append_opt(lib_opts, o.source_of("hdr_uber_mode"));
		if (given("hdr_ultra_quant")) append_opt(lib_opts, o.source_of("hdr_ultra_quant"));
		if (given("hdr_favor_astc")) append_opt(lib_opts, o.source_of("hdr_favor_astc"));
		if (lib_opts.size())
			warning_printf("ASTC_HDR_4x4 lib-encoder option(s) ignored with -astc_hdr_4x4_encoder rt: %s\n", lib_opts.c_str());
	}
	else if (o.m_astc_hdr_4x4_rt_opt_given)
	{
		std::string rt_opts;
		append_astc_hdr_rt_opts(rt_opts);
		warning_printf("%s ignored unless -astc_hdr_4x4_encoder rt is set\n", rt_opts.c_str());
	}

	// ---- ASTC HDR 6x6 options
	if (dp.m_format != cDDSFmtASTC_HDR_6x6)
	{
		std::string h6_opts;
		if (given("hdr_6x6_lambda")) append_opt(h6_opts, o.source_of("hdr_6x6_lambda"));
		if (given("hdr_6x6_level")) append_opt(h6_opts, o.source_of("hdr_6x6_level"));
		if (given("hdr_6x6_jnd")) append_opt(h6_opts, o.source_of("hdr_6x6_jnd"));
		if (given("hdr_6x6_extra_pats")) append_opt(h6_opts, o.source_of("hdr_6x6_extra_pats"));
		if (given("hdr_6x6_brute_force_pats")) append_opt(h6_opts, o.source_of("hdr_6x6_brute_force_pats"));
		if (given("hdr_6x6_comp_levels")) append_opt(h6_opts, o.source_of("hdr_6x6_comp_levels"));
		if (o.m_hdr_6x6_no_gaussian_given) append_opt(h6_opts, "-hdr_6x6_no_gaussian");
		if (o.m_hdr_6x6_gaussian1_given) append_opt(h6_opts, "-hdr_6x6_gaussian1");
		if (o.m_hdr_6x6_gaussian2_given) append_opt(h6_opts, "-hdr_6x6_gaussian2");
		if (given("rec_2020")) append_opt(h6_opts, o.source_of("rec_2020"));
		if (h6_opts.size())
			warning_printf("ASTC_HDR_6x6 option(s) ignored for format %s: %s\n", pFmt, h6_opts.c_str());
	}
	else
	{
		if (o.m_effort_level == -1)
		{
			std::string clobbered;
			if (o.m_hdr_6x6_extra_pats_overwritten) append_opt(clobbered, "-hdr_6x6_extra_pats");
			if (o.m_hdr_6x6_bf_pats_overwritten) append_opt(clobbered, "-hdr_6x6_brute_force_pats");
			if (o.m_hdr_6x6_comp_levels_overwritten) append_opt(clobbered, "-hdr_6x6_comp_levels");
			if (clobbered.size())
				warning_printf("-hdr_6x6_level overwrote earlier %s (pass them after -hdr_6x6_level)\n", clobbered.c_str());
		}
		if (given("hdr_6x6_jnd"))
		{
			const bool effective_lambda_nonzero = (o.m_quality_level >= 0) ? (o.m_quality_level < 100) : (o.m_comp_params.m_astc_hdr_6x6_options.m_lambda > 0.0f);
			if (!effective_lambda_nonzero)
				warning_printf("-hdr_6x6_jnd has no effect when lambda is 0 (use -lambda > 0 or -quality < 100)\n");
		}
		if (o.m_hdr_6x6_no_gaussian_given && (o.m_hdr_6x6_gaussian1_given || o.m_hdr_6x6_gaussian2_given))
		{
			std::string g_opts;
			if (o.m_hdr_6x6_gaussian1_given) append_opt(g_opts, "-hdr_6x6_gaussian1");
			if (o.m_hdr_6x6_gaussian2_given) append_opt(g_opts, "-hdr_6x6_gaussian2");
			warning_printf("%s ignored because -hdr_6x6_no_gaussian disables Gaussian fallbacks\n", g_opts.c_str());
		}
	}
}

static bool pack(pack_options& o)
{
	interval_timer total_tm;
	total_tm.start();

	if (!o.m_input_filenames.size())
	{
		error_printf("No input image file(s) specified (use -file or list them on the command line)\n");
		return false;
	}

	// ---- Output format
	dds_export_params dp = o.m_dds_params;
	// ---- Container: -container/-ktx2/-dds/-ktx/-astc, else the -output_file extension, else KTX2.
	pack_container container = o.m_container;
	const char* pContainer_source = o.source_of("container");
	if (container == cPackContainerInvalid)
	{
		container = cPackContainerKTX2;
		pContainer_source = "default";
		if (o.m_output_filename.size())
		{
			std::string ext(string_get_extension(o.m_output_filename));
			const pack_container c = ext.size() ? parse_container(ext.c_str()) : cPackContainerInvalid;
			if (c != cPackContainerInvalid)
			{
				container = c;
				pContainer_source = "from the -output_file extension";
			}
			else if (ext.size())
				warning_printf("-output_file extension \".%s\" isn't a texture container (.ktx2 .ktx .dds .astc); writing KTX2 data (use -container to pick another)\n", ext.c_str());
			else
				warning_printf("-output_file \"%s\" has no extension; writing KTX2 data (use -container to pick another)\n", o.m_output_filename.c_str());
		}
	}
	else if (o.m_output_filename.size())
	{
		std::string ext(string_get_extension(o.m_output_filename));
		const pack_container c = ext.size() ? parse_container(ext.c_str()) : cPackContainerInvalid;
		if ((c != cPackContainerInvalid) && (c != container))
			warning_printf("-output_file extension \".%s\" doesn't match -container %s; writing %s data anyway\n", ext.c_str(), g_containers[container].m_pName, g_containers[container].m_pName);
	}

	if (!container_is_implemented(container))
	{
		error_printf("The %s container isn't implemented yet in this build of basisu_pack; use -container ktx2, ktx, dds or astc\n", g_containers[container].m_pName);
		return false;
	}

	if (!o.m_format_token.size())
	{
		if (container == cPackContainerASTC)
		{
			warning_printf("no -format specified for .astc container; defaulting to ASTC_4x4\n");
			dp.m_format = cDDSFmtASTC_4x4;
		}
		else
		{
			warning_printf("no -format specified; defaulting to BC7\n");
			dp.m_format = cDDSFmtBC7;
		}
	}
	else
	{
		// Friendlier names for the uncompressed formats (the plan's tokens), mapped to the DDS writer's.
		// parse_dds_output_format() itself takes RGBA8, RGB565, BGR565 and RGBA4444.
		std::string tok(o.m_format_token);
		if (strcasecmp(tok.c_str(), "bgra8") == 0) tok = "a8r8g8b8";
		else if (strcasecmp(tok.c_str(), "rg8") == 0) tok = "r8g8";

		if (!parse_dds_output_format(tok.c_str(), dp.m_format))
		{
			// The valid names come from the format table, so new formats show up here automatically.
			// ASTC LDR block sizes are listed by the number of texels in a block (the table is in Vulkan order).
			basisu::vector<int> order;
			for (int i = 0; i < (int)cDDSFmtTotal; i++)
			{
				const dds_output_format f = (dds_output_format)i;
				if (!dds_output_format_is_astc(f) || dds_output_format_is_astc_hdr(f))
				{
					order.push_back(i);
					continue;
				}
				if ((i > 0) && dds_output_format_is_astc((dds_output_format)(i - 1)) && !dds_output_format_is_astc_hdr((dds_output_format)(i - 1)))
					continue;	// the whole ASTC LDR run is added at its first entry
				basisu::vector<int> astc;
				for (int j = i; (j < (int)cDDSFmtTotal) && dds_output_format_is_astc((dds_output_format)j) && !dds_output_format_is_astc_hdr((dds_output_format)j); j++)
					astc.push_back(j);
				basisu::sort(astc.begin(), astc.end(), [](int a, int b) {
					uint32_t aw, ah, bw, bh;
					dds_output_format_block_dims((dds_output_format)a, aw, ah);
					dds_output_format_block_dims((dds_output_format)b, bw, bh);
					const uint32_t aa = aw * ah, ba = bw * bh;
					return (aa < ba) || ((aa == ba) && (a < b)); });
				for (int j : astc)
					order.push_back(j);
			}

			std::string valid;
			for (int i : order)
			{
				std::string name(get_dds_output_format_string((dds_output_format)i));
				for (size_t j = 0; j < name.size(); j++)
				{
					const bool astc_x = (name[j] == 'x') && j && isdigit((uint8_t)name[j - 1]);	// keep ASTC's "4x4"
					if (!astc_x)
						name[j] = (char)toupper((uint8_t)name[j]);
				}
				valid += " " + name;
			}
			error_printf("Invalid -format \"%s\". Valid:%s (aliases: RGBA8 = A8B8G8R8, BGRA8 = A8R8G8B8, RG8 = R8G8, RGB565 = R5G6B5, BGR565 = B5G6R5, RGBA4444 = R4G4B4A4)\n", o.m_format_token.c_str(), valid.c_str());
			return false;
		}
	}

	std::string err;
	if (!validate_dds_export_params(dp, err))
	{
		error_printf("%s\n", err.c_str());
		return false;
	}

	const bool hdr_output = dds_output_format_is_hdr(dp.m_format);

	// -separate_rg_to_color_alpha swizzles to RRRG to move Y from G into A for 4-channel RGBA formats; on 2-channel RG
	// formats (which store R and G directly with no alpha channel) that would pack (R, R) and discard Y. Warn and keep
	// original (R, G) unless the user passed an explicit -swizzle after it.
	if (o.m_separate_rg_active && ((dp.m_format == cDDSFmtBC5) || (dp.m_format == cDDSFmtEAC_RG11) || (dp.m_format == cDDSFmtR8G8)))
	{
		o.m_comp_params.m_swizzle[0] = 0;
		o.m_comp_params.m_swizzle[1] = 1;
		o.m_comp_params.m_swizzle[2] = 2;
		o.m_comp_params.m_swizzle[3] = 3;
		o.m_separate_rg_active = false;
		o.m_sources["swizzle"] = "default (-separate_rg_to_color_alpha ignored)";
		warning_printf("Ignoring -separate_rg_to_color_alpha for 2-channel format %s (keeping original R and G directly to preserve both channels; use -swizzle to override)\n",
			get_dds_output_format_string(dp.m_format));
	}

	// HDR has no alpha (always 1.0, by design), and basis_compressor would drop the alpha files without a message: refuse them.
	if (hdr_output && o.m_input_alpha_filenames.size())
	{
		error_printf("-alpha_file isn't supported for HDR output (HDR has no alpha)\n");
		return false;
	}

	const bool is_astc = dds_output_format_is_astc(dp.m_format);
	const bool is_astc_hdr = dds_output_format_is_astc_hdr(dp.m_format);
	const bool astc_encode = is_astc && !(is_astc_hdr ? dp.m_astc_hdr_4x4_rt : dp.m_astc_rt);	// basis_compressor's ASTC encoders
	if (dp.m_astc_hdr_4x4_rt && (dp.m_format != cDDSFmtASTC_HDR_4x4))
	{
		error_printf("-astc_hdr_4x4_encoder rt (the real-time ASTC HDR encoder) only does -format ASTC_HDR_4x4\n");
		return false;
	}
	if (dp.m_astc_rt && (dp.m_format != cDDSFmtASTC_4x4))
	{
		error_printf("-astc_rt (the real-time bc7f->ASTC encoder) only does -format ASTC_4x4\n");
		return false;
	}
	if ((container == cPackContainerDDS) && !dds_output_format_is_dds_writable(dp.m_format))
	{
		error_printf("Format %s can't be written to DDS; use -container ktx or ktx2%s\n", get_dds_output_format_string(dp.m_format), is_astc ? " (or astc)" : "");
		return false;
	}
	if ((container == cPackContainerASTC) && !is_astc)
	{
		error_printf("The .astc container holds ASTC formats only (format %s); use -container dds, ktx or ktx2\n", get_dds_output_format_string(dp.m_format));
		return false;
	}
	if ((container == cPackContainerKTX2) && !ktx2_supports_format(dp.m_format))
	{
		error_printf("Format %s can't be written to KTX2; use -container dds or ktx\n", get_dds_output_format_string(dp.m_format));
		return false;
	}

	// ---- Header sRGB hint checks (see the plan's behavior matrix).
	if (dp.m_srgb_hint == cDDSSRGBHint_SRGB)
	{
		if (hdr_output)
		{
			error_printf("-out_srgb: HDR format %s is always linear\n", get_dds_output_format_string(dp.m_format));
			return false;
		}
		if (!pack_format_has_srgb_variant(dp.m_format))
		{
			error_printf("-out_srgb: format %s has no sRGB variant\n", get_dds_output_format_string(dp.m_format));
			return false;
		}
	}

	// ASTC: the blocks are encoded for the source data's decode profile (-srgb/-linear); a different header label is allowed (an expert
	// choice) but warned about. The .astc container has no label at all.
	if (is_astc && !is_astc_hdr)
	{
		const bool profile_srgb = o.m_comp_params.m_ktx2_and_basis_srgb_transfer_function;
		if (container == cPackContainerASTC)
		{
			if (dp.m_srgb_hint != cDDSSRGBHint_FollowComp)
				warning_printf("-out_srgb/-out_linear have no effect on .astc files (the format has no sRGB field)\n");
		}
		else if ((dp.m_srgb_hint == cDDSSRGBHint_SRGB) && !profile_srgb && astc_encode)
			warning_printf("-out_srgb labels the file sRGB, but the ASTC blocks were encoded for the linear decode profile (-linear)\n");
		else if ((dp.m_srgb_hint == cDDSSRGBHint_Linear) && profile_srgb && astc_encode)
			warning_printf("-out_linear labels the file UNORM, but the ASTC blocks were encoded for the sRGB decode profile (-srgb)\n");
		else if (dp.m_astc_rt && ((dp.m_srgb_hint == cDDSSRGBHint_SRGB) || ((dp.m_srgb_hint == cDDSSRGBHint_FollowComp) && profile_srgb)))
			warning_printf("-astc_rt always encodes ASTC blocks for the linear ASTC decode profile; this sRGB file will be decoded with the sRGB profile (a slight difference)\n");
	}

	// -lrdo drives the LZ-RDO stage of basis_compressor's ASTC LDR encoder only; warn whenever a non-zero level is given for any other format/encoder.
	if (o.m_comp_params.m_lrdo_level > 0)
	{
		if (dp.m_astc_rt)
			warning_printf("-lrdo %i is ignored with -astc_rt (the real-time ASTC 4x4 encoder has no LZ-RDO stage)\n", (int)o.m_comp_params.m_lrdo_level);
		else if (!is_astc || is_astc_hdr)
			warning_printf("-lrdo %i is ignored for format %s (LZ-RDO is only supported for ASTC LDR formats)\n", (int)o.m_comp_params.m_lrdo_level, get_dds_output_format_string(dp.m_format));
	}

	// -effort and -quality are generic top-level knobs used only by basis_compressor's ASTC encoders (astc_encode); warn if given for formats that ignore them.
	// (-quality is only forwarded to set_format_mode_and_quality_effort() for ASTC_HDR_6x6, so this warning is the single source for all other formats.)
	if ((o.m_effort_level != -1) && !astc_encode)
	{
		if (dp.m_astc_rt)
			warning_printf("-effort %i is ignored with -astc_rt (the real-time ASTC 4x4 encoder has no effort setting)\n", o.m_effort_level);
		else if (dp.m_astc_hdr_4x4_rt)
			warning_printf("-effort %i is ignored with -astc_hdr_4x4_encoder rt (the real-time ASTC HDR 4x4 encoder has no effort setting)\n", o.m_effort_level);
		else if (dp.m_format == cDDSFmtBC7)
			warning_printf("-effort %i is ignored for format bc7 (use -bc7f_level or -bc7e_level instead)\n", o.m_effort_level);
		else
			warning_printf("-effort %i is ignored for format %s (only supported for ASTC LDR and ASTC HDR formats)\n", o.m_effort_level, get_dds_output_format_string(dp.m_format));
	}
	if ((o.m_quality_level != -1) && (dp.m_format != cDDSFmtASTC_HDR_6x6))
		warning_printf("-quality %i is ignored for format %s (only supported for ASTC_HDR_6x6)\n", o.m_quality_level, get_dds_output_format_string(dp.m_format));

	// -effort sets the ASTC HDR encoders' level settings itself (basis_compressor's set_format_mode_and_quality_effort()), overriding
	// -uastc_level (ASTC HDR 4x4) and -hdr_6x6_level / -hdr_6x6_comp_levels / -hdr_6x6_extra_pats / -hdr_6x6_brute_force_pats (ASTC HDR 6x6) whatever the order.
	if (o.m_effort_level != -1)
	{
		auto given = [&](const char* pKey) { return strcmp(o.source_of(pKey), "default") != 0; };
		if ((dp.m_format == cDDSFmtASTC_HDR_4x4) && !dp.m_astc_hdr_4x4_rt && given("uastc_level"))
			warning_printf("-effort overrides -uastc_level for ASTC_HDR_4x4 (the -uastc_level value is ignored); give only one of them\n");
		if (dp.m_format == cDDSFmtASTC_HDR_6x6)
		{
			std::string overridden;
			auto add_ov = [&](const char* pName) { if (overridden.size()) overridden += ", "; overridden += pName; };
			if (given("hdr_6x6_level")) add_ov("-hdr_6x6_level");
			if (given("hdr_6x6_comp_levels")) add_ov("-hdr_6x6_comp_levels");
			if (given("hdr_6x6_extra_pats")) add_ov("-hdr_6x6_extra_pats");
			if (given("hdr_6x6_brute_force_pats")) add_ov("-hdr_6x6_brute_force_pats");
			if (overridden.size())
				warning_printf("-effort overrides %s for ASTC_HDR_6x6 (ignored); give only one of them\n", overridden.c_str());
		}
	}

	// Likewise -quality sets ASTC HDR 6x6's rate-distortion lambda, overriding -lambda whatever the order.
	if ((o.m_quality_level != -1) && (dp.m_format == cDDSFmtASTC_HDR_6x6) && (strcmp(o.source_of("hdr_6x6_lambda"), "default") != 0))
		warning_printf("-quality overrides -lambda for ASTC_HDR_6x6 (the -lambda value is ignored); give only one of them\n");

	// ETC1 has an sRGB label only in KTX2 (VK_FORMAT_ETC2_R8G8B8_SRGB); GL's ETC1_RGB8_OES has no sRGB variant.
	const bool etc1_ktx1 = (dp.m_format == cDDSFmtETC1) && (container == cPackContainerKTX);
	if (etc1_ktx1)
	{
		if (dp.m_srgb_hint == cDDSSRGBHint_SRGB)
		{
			error_printf("-out_srgb: ETC1 has no sRGB variant in KTX1 (GL_ETC1_RGB8_OES); use KTX2 or ETC2_RGB\n");
			return false;
		}
		if ((dp.m_srgb_hint == cDDSSRGBHint_FollowComp) && o.m_comp_params.m_ktx2_and_basis_srgb_transfer_function)
			warning_printf("ETC1 has no sRGB variant in KTX1; writing GL_ETC1_RGB8_OES (texel data is unchanged regardless)\n");
	}

	// ---- Texture type
	const basist::basis_texture_type tex_type = o.m_comp_params.m_tex_type;
	if ((tex_type != basist::cBASISTexType2D) && (tex_type != basist::cBASISTexType2DArray) && (tex_type != basist::cBASISTexTypeCubemapArray))
	{
		error_printf("Texture type %s isn't supported; use 2d, 2darray, or cubemap\n", tex_type_string(tex_type));
		return false;
	}

	// ---- HDR vs LDR sources. .exr/.hdr are HDR; a .dds is HDR if it holds half or float RGBA (the compressor's DDS loader decides the
	// same way). basis_compressor can't upconvert LDR .dds files, and can't take half/float .dds files for an LDR format.
	bool any_hdr_input = false;
	bool all_hdr_inputs = !o.m_input_filenames.empty();
	for (uint32_t i = 0; i < o.m_input_filenames.size(); i++)
	{
		const std::string& fn = o.m_input_filenames[i];
		bool is_hdr = is_image_filename_hdr(fn.c_str());
		const bool is_dds = (strcasecmp(string_get_extension(fn).c_str(), "dds") == 0);
		bool dds_hdr = false;
		if (is_dds && peek_dds_is_hdr(fn.c_str(), dds_hdr))
			is_hdr = dds_hdr;

		if (is_hdr)
		{
			any_hdr_input = true;
			if (!hdr_output)
			{
				error_printf("HDR source image \"%s\" needs an HDR -format (BC6H, ASTC_HDR_4x4, ASTC_HDR_6x6, RGBA16F, RGB16F, RGBA32F, RGB32F, RGB9E5); "
					"format %s is LDR only\n", fn.c_str(), get_dds_output_format_string(dp.m_format));
				return false;
			}
		}
		else
		{
			all_hdr_inputs = false;
			if (is_dds && hdr_output)
			{
				error_printf("LDR .dds source \"%s\" can't be upconverted to HDR format %s (basis_compressor upconverts PNG/TGA/JPG/QOI/WebP, not LDR .dds). "
					"Either extract it to PNG first (e.g. texconv -ft png) and pack that (upconversion options apply; the .dds mip levels are lost, "
					"-mipmap regenerates them), or convert it to a half float .dds (e.g. texconv -f R16G16B16A16_FLOAT) and pack that as HDR "
					"(keeps its mips; texconv does the sRGB->linear conversion)\n", fn.c_str(), get_dds_output_format_string(dp.m_format));
				return false;
			}
		}
	}

	if (hdr_output && any_hdr_input && o.m_explicit_srgb_preset)
	{
		// basis_compressor's UASTC HDR 4x4 encoder (ASTC_HDR_4x4's default) reads m_perceptual for its error weighting; the others don't.
		if ((dp.m_format == cDDSFmtASTC_HDR_4x4) && !dp.m_astc_hdr_4x4_rt)
			warning_printf("HDR data is always linear; -srgb/-photo/-ts only select the ASTC HDR 4x4 encoder's perceptual error weighting\n");
		else
			warning_printf("-srgb/-photo/-ts have no effect here: HDR data is always linear\n");
	}

	warn_ignored_options(o, dp, container, hdr_output, all_hdr_inputs, is_astc_hdr, astc_encode);

	// ---- Thread pool (same as basisu)
	uint32_t num_threads = 1;
	if (o.m_comp_params.m_multithreading)
	{
		num_threads = get_num_hardware_threads();
		if (num_threads < 1)
			num_threads = 1;
		if (num_threads > o.m_max_threads)
			num_threads = o.m_max_threads;
	}

	// ---- Output filename: -output_file, else <first_input_base>.<container ext> (honoring -output_path).
	std::string output_filename;
	if (o.m_output_filename.size())
	{
		output_filename = o.m_output_filename;
		if (o.m_output_path.size())
			warning_printf("-output_path \"%s\" is ignored because -output_file is given; writing \"%s\" (put the directory in the -output_file path instead)\n",
				o.m_output_path.c_str(), output_filename.c_str());
		if ((container == cPackContainerASTC) && (strcasecmp(string_get_extension(output_filename).c_str(), "astc") != 0))
		{
			error_printf("-output_file for the .astc container must end in .astc (it's the base name of the per-image files)\n");
			return false;
		}
	}
	else
	{
		std::string base;
		string_get_filename(o.m_input_filenames[0].c_str(), base);
		string_remove_extension(base);
		output_filename = base + g_containers[container].m_pExt;

		if (o.m_output_path.size())
		{
			// Up front, not as a write error after the encode.
			if (!check_output_path_dir(o.m_output_path))
				return false;
			string_combine_path(output_filename, o.m_output_path.c_str(), output_filename.c_str());
		}
	}

	// Never overwrite an input (source or alpha image) with the output or an -unpack_png file, as basisu (fail open).
	basisu::vector<std::string> all_inputs(o.m_input_filenames);
	all_inputs.append(o.m_input_alpha_filenames);
	const file_registry input_reg(all_inputs);
	if (!check_output_not_input(output_filename, input_reg, all_inputs))
		return false;

	if (o.m_comp_params.m_debug)
		dump_resolved_params(o, dp, container, pContainer_source, output_filename, hdr_output, num_threads);

	job_pool jpool(num_threads);

	// ---- Stage 1: load and prepare the source images. For most formats this is exactly what basisu -dds does: the
	// compressor only loads, preps, generates mips and lays out the slices (process_source_images()); it never encodes.
	// The format mode is spoofed to pick the prep path: XUBC7 for LDR outputs (RGBA kept together, 4x4 block padding),
	// UASTC HDR 4x4 for HDR outputs (HDR slices, LDR inputs upconverted). The exception is ASTC without -astc_rt or
	// -astc_hdr_4x4_encoder rt (astc_encode): the compressor runs in the real ASTC mode and process() also encodes (see
	// below). m_create_ktx2_file enables the KTX2 uniformity checks (every image the same size and mip count), which are
	// also the DDS array/cubemap constraints; on the ASTC path it also makes process() write the in-memory KTX2.
	basis_compressor_params params = o.m_comp_params;
	params.m_compute_stats = false;		// basisu_pack computes its own stats from the packed texture (print_pack_stats())
	params.m_verify_fast_metrics = false;	// verified in print_pack_stats() (avoids false-positive/duplicate warning from Stage 1 comp.process())
	params.m_pJob_pool = &jpool;
	params.m_read_source_images = true;
	params.m_source_filenames = o.m_input_filenames;
	params.m_source_alpha_filenames = o.m_input_alpha_filenames;
	params.m_write_output_basis_or_ktx2_files = false;

	bool deblock_auto_off = false;	// .astc/.ktx output in the auto deblocking mode: deblocking turned off (see below)
	if (astc_encode)
	{
		// ASTC LDR (plan Q13): basis_compressor encodes in its own cASTC_LDR_WxH mode with basisu's options (effort, quality, weights,
		// the ASTC/XUASTC knobs, the decode profile from -srgb/-linear) into an uncompressed in-memory KTX2; its blocks are lifted below.
		const basist::basis_tex_format astc_mode = (basist::basis_tex_format)dds_output_format_to_astc_ldr_mode(dp.m_format);
		const int astc_quality = (dp.m_format == cDDSFmtASTC_HDR_6x6) ? o.m_quality_level : -1;
		if ((astc_quality != -1) || (o.m_effort_level != -1))
			params.set_format_mode_and_quality_effort(astc_mode, astc_quality, o.m_effort_level, false);
		else
			params.set_format_mode(astc_mode);
		params.m_ktx2_uastc_supercompression = basist::KTX2_SS_NONE;

		// -lrdo (m_lrdo_level) stays for ASTC LDR: basis_compressor's plain ASTC LZ-RDO stage. ASTC HDR has none. Its rate model assumes the Zstd
		// level we'll write the .ktx2 with (m_lz_rdo_zstd_level), as this in-memory KTX2 is uncompressed; other outputs keep -1 (model level 6).
		if (is_astc_hdr)
			params.m_lrdo_level = 0;
		else
			params.m_lz_rdo_zstd_level = get_lz_rdo_zstd_level(o, container);

		// .astc can't carry the DeblockFilterID key, and basisu_pack doesn't write it to .ktx (KTX1), so nothing will ever apply the deblocking filter to
		// them. TODO: KTX1 supports key/value data, so .ktx could carry the key; not now (owner 2026-11-24: unexpected keys could upset some readers). In the default
		// (auto) deblocking mode, encode them without deblocking (owner decision 2026-11-24). An explicit -xuastc_*deblocking* option still applies.
		// Explicit = any -xuastc_*deblocking* option given anywhere on the command line (its own "astc_deblocking_explicit" source key, so the
		// option's spelling and its order vs. presets like -photo don't matter).
		const bool deblock_auto = (std::string(o.source_of("astc_deblocking_explicit")) == "default");
		if (((container == cPackContainerASTC) || (container == cPackContainerKTX)) && (!is_astc_hdr) && deblock_auto &&
			(params.m_xuastc_ldr_deblocking_mode == (int)xuastc_ldr_deblocking_mode::cUseSCDAndFilteringOnlyLargestBlocks))
		{
			params.m_xuastc_ldr_deblocking_mode = (int)xuastc_ldr_deblocking_mode::cDisabled;
			// Only report it (status hint) when the .ktx2 default rule would have turned deblocking on here: >= 80 texels (10x8+), or 40-64
			// texels (8x5-8x8) at -lrdo > 20 (basis_compressor's rule, basisu_comp.cpp).
			const uint32_t texels = basist::basis_tex_format_get_block_width(astc_mode) * basist::basis_tex_format_get_block_height(astc_mode);
			deblock_auto_off = (texels >= 80) || ((texels >= 40) && (texels <= 64) && ((int)params.m_lrdo_level > 20));
			debug_printf("basisu_pack: .%s output gets no deblocking key: deblocking off (auto mode)\n", g_containers[container].m_pName);
		}
	}
	else
	{
		const basist::basis_tex_format prep_mode = hdr_output ? basist::basis_tex_format::cUASTC_HDR_4x4 : basist::basis_tex_format::cXUBC7;
		// -quality/-effort aren't passed to the spoofed prep mode (it only printed codec warnings, e.g. "UASTC HDR 4x4 doesn't have a
		// quality parameter"); none of these encoders use them.
		params.set_format_mode(prep_mode);
		params.m_lrdo_level = 0;	// -lrdo: ASTC LDR only (see the -astc_rt warning); the prep mode never encodes, so this only keeps it inert
	}
	params.m_create_ktx2_file = true;

	debug_printf("basisu_pack: stage 1: loading and preparing %u source image(s)\n", o.m_input_filenames.size_u32());
	interval_timer tm;
	tm.start();

	basis_compressor comp;
	if (!comp.init(params))
	{
		error_printf("basis_compressor::init() failed\n");
		return false;
	}

	basis_compressor::error_code ec = astc_encode ? comp.process() : comp.process_source_images();
	if (ec != basis_compressor::cECSuccess)
	{
		error_printf(astc_encode ? (is_astc_hdr ? "ASTC HDR encode failed (basis_compressor error code %u)\n" : "ASTC LDR encode failed (basis_compressor error code %u)\n") : "Failed loading/preparing source images (error code %u)\n", (uint32_t)ec);
		return false;
	}

	const double stage1_secs = tm.get_elapsed_secs();
	debug_printf("basisu_pack: stage 1 done in %3.3f secs: %u slice(s)%s, any alpha: %u, HDR scale: %f%s\n", stage1_secs,
		hdr_output ? comp.get_slice_images_hdr().size_u32() : comp.get_slice_images().size_u32(), hdr_output ? " (HDR)" : "",
		(uint32_t)comp.get_any_source_image_has_alpha(), comp.get_hdr_image_scale(), comp.get_upconverted_any_ldr_images() ? " (LDR inputs upconverted)" : "");

	if (hdr_output && (container != cPackContainerKTX2) && (comp.get_hdr_image_scale() != 1.0f))
		warning_printf("the HDR data was scaled by 1/%f to fit half float; the %s container can't record the scale (use .ktx2)\n", comp.get_hdr_image_scale(), g_containers[container].m_pName);

	// ---- Stage 2: pack the slices and build the container.
	debug_printf("basisu_pack: stage 2: packing %s into a %s container\n", get_dds_output_format_string(dp.m_format), g_containers[container].m_pName);
	tm.start();

	// Pack once (identical payload for every container), then write the container.
	packed_texture tex;
	if (!(astc_encode ? pack_texture_from_comp_ktx2(tex, comp, dp, err) : pack_texture(tex, comp, dp, err, g_containers[container].m_pLabel)))
	{
		error_printf("%s\n", err.c_str());
		return false;
	}
	const double pack_secs = tm.get_elapsed_secs();
	const double compress_secs = astc_encode ? stage1_secs : pack_secs;

	// ASTC LDR (basis_compressor's encoder): say whether the blocks were encoded for the deblocking filter, so the user knows (owner request
	// 2026-11-24). The compressor decides per block size / -lrdo / mode; its in-memory KTX2's DeblockFilterID key (tex.m_deblock_filter_id)
	// records whether it encoded for the filter. -xuastc_deblocking_scd_no_filtering is SCD without the filter (no key).
	if (astc_encode && (!is_astc_hdr) && o.m_comp_params.m_status_output)
	{
		const int mode = params.m_xuastc_ldr_deblocking_mode;
		const bool filter = tex.m_deblock_filter_id.size() != 0;
		const bool no_scd = (mode == (int)xuastc_ldr_deblocking_mode::cNoSCDButEnableFilteringOnLargestBlocks) ||
			(mode == (int)xuastc_ldr_deblocking_mode::cNoSCDButEnableFilteringOnAllBlocks);
		const char* pWhere = (container == cPackContainerKTX2) ? "the .ktx2 file gets a DeblockFilterID key" :
			"this file has no deblocking key: your renderer must apply the filter";
		if (mode == (int)xuastc_ldr_deblocking_mode::cUseSCDNoFiltering)
			printf("ASTC LDR deblocking-aware encoding: SCD only (block edges smoothed by the encoder, no deblocking filter)\n");
		else if (filter && no_scd)
		{
			if (container == cPackContainerKTX2)
				printf("ASTC LDR deblocking-aware encoding: off (no SCD), but marked for the deblocking filter; %s\n", pWhere);
			else
				printf("ASTC LDR deblocking-aware encoding: off (no SCD; the filter mark only exists in .ktx2 files)\n");
		}
		else if (filter)
			printf("ASTC LDR deblocking-aware encoding: ON (encoded for the deblocking filter; %s)\n", pWhere);
		else
			printf("ASTC LDR deblocking-aware encoding: off%s\n", deblock_auto_off ?
				" (.astc/.ktx default; -xuastc_deblocking_largest or -xuastc_deblocking_all turn it on)" : "");
	}

	// -unpack_png: every file name is checked against the inputs before any is written or decoded (the names are known once the texture is packed).
	std::string png_base(output_filename);
	string_remove_extension(png_base);
	if (o.m_unpack_png)
	{
		for (uint32_t layer = 0; layer < tex.m_layers; layer++)
			for (uint32_t face = 0; face < tex.m_faces; face++)
				for (uint32_t level = 0; level < tex.m_levels; level++)
					if (!check_output_not_input(unpack_png_name(png_base, level, face, layer, dds_output_format_is_hdr(tex.m_format)), input_reg, all_inputs))
						return false;
	}

	// -stats / -unpack_png: decode every subresource and compare it with the slice it was packed from.
	if (o.m_comp_params.m_compute_stats || o.m_unpack_png)
	{
		// ASTC LDR decode profile = the one the encoder used: basis_compressor's ASTC LDR encoder follows the source setting
		// (-srgb/-linear); the real-time bc7f->ASTC encoder (-astc_rt) targets the linear profile. The header label doesn't matter here.
		const bool astc_srgb_profile = (dds_output_format_is_astc(dp.m_format) && !dds_output_format_is_astc_hdr(dp.m_format) && !dp.m_astc_rt) ?
			(bool)params.m_ktx2_and_basis_srgb_transfer_function : false;
		if (!print_pack_stats(o, comp, tex, astc_srgb_profile, png_base))
			return false;
	}

	const uint32_t width = tex.m_width, height = tex.m_height, levels = tex.m_levels, layers = tex.m_layers, faces = tex.m_faces;
	uint8_vec file_data;
	bool write_ok = false;
	switch (container)
	{
	case cPackContainerDDS:
		write_ok = write_dds_from_packed(file_data, tex, err);
		break;
	case cPackContainerKTX:
		write_ok = o.m_dev_ktx1_legacy_writer ? write_ktx1_from_packed_legacy(file_data, tex, err) : write_ktx1_from_packed(file_data, tex, err);
		break;
	case cPackContainerKTX2:
	{
		ktx2_write_params kp;
		kp.m_zstd = o.m_ktx2_zstd;
		kp.m_zstd_level = o.m_ktx2_zstd_level;
		kp.m_writer = "basisu_pack v" BASISU_PACK_TOOL_VERSION;
		kp.m_y_flipped = o.m_comp_params.m_y_flip;
		// A Y flipped cubemap gets no KTXorientation key (KTX2 faces must be "rd"): the same warning as basis_compressor::create_ktx2_file(),
		// which already printed it when stage 1 ran comp.process() for basis_compressor's ASTC encoders (its in-memory KTX2).
		if (kp.m_y_flipped && tex.is_cubemap() && !astc_encode)
			warning_printf("Y flip: KTX2 cubemap faces must have a top-left origin (KTXorientation \"rd\"), so no KTXorientation key was written\n");
		write_ok = write_ktx2_from_packed(file_data, tex, kp, err);
		break;
	}
	case cPackContainerASTC:
	{
		std::string base(output_filename);
		string_remove_extension(base);
		basisu::vector<std::string> files;
		if (!write_astc_files_from_packed(tex, base, files, err))
		{
			error_printf("%s\n", err.c_str());
			return false;
		}
		if (o.m_dev_encode_time)
			printf("ENCODE_MS: %.3f\n", compress_secs * 1000.0);
		const double total_secs = total_tm.get_elapsed_secs();
		if (o.m_comp_params.m_status_output)
		{
			printf("Wrote %u .astc file(s) (format %s, %ux%u, %u level(s), %u layer(s), %u face(s)):\n", files.size_u32(), get_dds_output_format_string(dp.m_format),
				tex.m_width, tex.m_height, tex.m_levels, tex.m_layers, tex.m_faces);
			for (uint32_t i = 0; i < files.size(); i++)
				printf("  \"%s\"\n", files[i].c_str());
			printf("Compression time: %.3f secs (total: %.3f secs)\n", compress_secs, total_secs);
			if (o.m_zstd_size_stats)
			{
				uint8_vec combined;
				bool read_ok = true;
				for (uint32_t i = 0; i < files.size(); i++)
				{
					uint8_vec tmp;
					if (!read_file_to_vec(files[i].c_str(), tmp))
					{
						read_ok = false;
						break;
					}
					combined.append(tmp);
				}
				if (read_ok)
					print_output_size_stats(o, tex, container, combined);
			}
		}
		debug_printf("basisu_pack: total time %3.3f secs\n", total_tm.get_elapsed_secs());
		return true;
	}
	default:
		err = "internal error: unhandled container";
		break;
	}
	if (!write_ok)
	{
		error_printf("%s\n", err.c_str());
		return false;
	}

	debug_printf("basisu_pack: stage 2 done in %3.3f secs: %u bytes\n", tm.get_elapsed_secs(), file_data.size_u32());

	// ---- Stage 3: write the file.
	debug_printf("basisu_pack: stage 3: writing \"%s\"\n", output_filename.c_str());
	if (!write_vec_to_file(output_filename.c_str(), file_data))
	{
		error_printf("Failed writing output file \"%s\"\n", output_filename.c_str());
		return false;
	}

	if (o.m_dev_encode_time)
		printf("ENCODE_MS: %.3f\n", compress_secs * 1000.0);

	const double total_secs = total_tm.get_elapsed_secs();
	const bool wrote_srgb = tex.m_srgb && !etc1_ktx1;
	if (o.m_comp_params.m_status_output)
	{
		printf("Wrote %s file \"%s\": %u bytes, format %s %s, %ux%u, %u level(s), %u layer(s), %u face(s)\n",
			g_containers[container].m_pName, output_filename.c_str(), file_data.size_u32(), get_dds_output_format_string(dp.m_format),
			hdr_output ? ((dp.m_format == cDDSFmtBC6H) ? "(HDR, unsigned)" : "(HDR, linear)") : (wrote_srgb ? "(sRGB)" : "(UNORM)"),
			width, height, levels, layers, faces);
		printf("Compression time: %.3f secs (total: %.3f secs)\n", compress_secs, total_secs);
		print_output_size_stats(o, tex, container, file_data);
	}

	debug_printf("basisu_pack: total time %3.3f secs\n", total_tm.get_elapsed_secs());

	return true;
}

// Print raw and Zstd-compressed output size in bits/texel across every subresource (all mip levels, array layers, and cubemap faces),
// counting the actual physical block-aligned texels stored in the output file. Skipped completely when -quiet or -no_zstd_stats is set.
static void print_output_size_stats(const pack_options& o, const packed_texture& tex, pack_container container, const uint8_vec& file_bytes)
{
	if ((!o.m_comp_params.m_status_output) || (!o.m_zstd_size_stats))
		return;

	uint32_t bw = 1, bh = 1;
	dds_output_format_block_dims(tex.m_format, bw, bh);
	const bool is_pvrtc1 = dds_output_format_is_pvrtc1(tex.m_format);

	uint64_t total_texels = 0;
	uint64_t logical_texels = 0;
	for (uint32_t level = 0; level < tex.m_levels; level++)
	{
		const uint32_t lw = tex.get_level_width(level);
		const uint32_t lh = tex.get_level_height(level);
		logical_texels += (uint64_t)lw * (uint64_t)lh;

		uint32_t phys_w = 0, phys_h = 0;
		if (is_pvrtc1)
		{
			// PVRTC1 stores a minimum 2x2 block grid (8x8 texels) per subresource (matches pack_slice_pvrtc1()).
			phys_w = maximum<uint32_t>(lw, 8);
			phys_h = maximum<uint32_t>(lh, 8);
		}
		else
		{
			phys_w = ((lw + bw - 1) / bw) * bw;
			phys_h = ((lh + bh - 1) / bh) * bh;
		}
		total_texels += (uint64_t)phys_w * (uint64_t)phys_h;
	}
	const uint64_t num_slices = (uint64_t)tex.m_layers * (uint64_t)tex.m_faces;
	total_texels *= num_slices;
	logical_texels *= num_slices;
	if (!total_texels)
		return;

	std::string texel_desc = string_format("%llu texels", (unsigned long long)total_texels);
	if (total_texels != logical_texels)
		texel_desc += string_format(" (%llu logical)", (unsigned long long)logical_texels);

	const uint64_t file_size = (uint64_t)file_bytes.size();
	const double file_bpt = (8.0 * (double)file_size) / (double)total_texels;

	auto format_size_delta = [](uint64_t comp_bytes, uint64_t orig_bytes) -> std::string
	{
		if (!orig_bytes)
			return "0.0% smaller";
		if (comp_bytes <= orig_bytes)
		{
			const double pct = 100.0 * (1.0 - ((double)comp_bytes / (double)orig_bytes));
			return string_format("%.1f%% smaller", pct);
		}
		const double pct = 100.0 * (((double)comp_bytes / (double)orig_bytes) - 1.0);
		return string_format("%.1f%% larger", pct);
	};

	if ((container == cPackContainerKTX2) && o.m_ktx2_zstd)
	{
		uint64_t raw_payload_bytes = 0;
		for (const uint8_vec& sub : tex.m_subresources)
			raw_payload_bytes += (uint64_t)sub.size();
		const double raw_bpt = (8.0 * (double)raw_payload_bytes) / (double)total_texels;
		const std::string delta_str = format_size_delta(file_size, raw_payload_bytes);
		printf("Output size: %llu bytes (%.3f bits/texel, Zstd level %d, %s; raw payload: %llu bytes, %.3f bits/texel) across %s\n",
			(unsigned long long)file_size, file_bpt, o.m_ktx2_zstd_level, delta_str.c_str(),
			(unsigned long long)raw_payload_bytes, raw_bpt, texel_desc.c_str());
		return;
	}

#if BASISD_SUPPORT_KTX2_ZSTD
	if (file_size)
	{
		const size_t bound = ZSTD_compressBound(file_bytes.size());
		uint8_vec zstd_buf;
		zstd_buf.resize(bound);
		const size_t zret = ZSTD_compress(zstd_buf.data(), zstd_buf.size(), file_bytes.data(), file_bytes.size(), o.m_ktx2_zstd_level);
		if (!ZSTD_isError(zret))
		{
			const uint64_t zbytes = (uint64_t)zret;
			const double zstd_bpt = (8.0 * (double)zbytes) / (double)total_texels;
			const std::string delta_str = format_size_delta(zbytes, file_size);
			printf("Output size: %llu bytes (%.3f bits/texel), Zstd level %d: %llu bytes (%.3f bits/texel, %s) across %s\n",
				(unsigned long long)file_size, file_bpt, o.m_ktx2_zstd_level,
				(unsigned long long)zbytes, zstd_bpt, delta_str.c_str(), texel_desc.c_str());
			return;
		}
	}
#endif

	printf("Output size: %llu bytes (%.3f bits/texel) across %s\n",
		(unsigned long long)file_size, file_bpt, texel_desc.c_str());
}

//-----------------------------------------------------------------------------------

// Pre-scan argv for -no_simd / -no_sse (and -dev_encode_time banner suppression) before basisu_encoder_init() (same as basisu_tool.cpp).
// Walks g_pack_opts so option arguments (e.g. -file -no_simd) aren't mistaken for the flag, and stops at "--", -help, or -version.
static void prescan_early_flags(int argc, const char** argv, bool& no_simd, bool& dev_encode_time)
{
	no_simd = false;
	dev_encode_time = false;
	for (int i = 1; i < argc; )
	{
		const char* pArg = argv[i];
		if ((strcmp(pArg, "--") == 0) || opt_match(pArg, "-help_all") || opt_match(pArg, "-help-all") || opt_match(pArg, "-help") || opt_match(pArg, "-h") || (strcmp(pArg, "-?") == 0) || opt_match(pArg, "-version"))
		{
			if (strcmp(pArg, "--") != 0)
				dev_encode_time = false;
			break;
		}
		if (opt_match(pArg, "-no_simd") || opt_match(pArg, "-no_sse"))
			no_simd = true;
		else if (opt_match(pArg, "-dev_encode_time"))
			dev_encode_time = true;
		if (pArg[0] == '-')
		{
			uint32_t num_args = 0;
			bool found = false;
			for (const pack_opt_def& def : g_pack_opts)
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
}

static int main_internal(int argc, const char** argv)
{
	// -no_simd (alias -no_sse) disables all optional SIMD code paths in both the encoder and the transcoder (see basisu_encoder_init()).
	bool no_simd_flag = false;
	bool dev_encode_time_flag = false;
	prescan_early_flags(argc, argv, no_simd_flag, dev_encode_time_flag);

	if (!dev_encode_time_flag)
	{
		printf("Basis Universal GPU Texture Packer (basisu_pack) v" BASISU_PACK_TOOL_VERSION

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
	}

	basisu_encoder_init(false, false, !no_simd_flag);

	if (argc < 2)
	{
		print_usage_short();
		return EXIT_FAILURE;
	}

	pack_options o;
	const int parse_status = parse_command_line(argc, argv, o);
	if (parse_status < 0)
		return EXIT_SUCCESS;
	if (!parse_status)
		return EXIT_FAILURE;

	if ((o.m_comp_params.m_verify_fast_metrics || basisu_get_verify_fast_metrics()) &&
		!o.m_comp_params.m_compute_stats)
		warning_printf("-verify_fast_metrics specified without -stats; metrics verification will not run.\n");

	return pack(o) ? EXIT_SUCCESS : EXIT_FAILURE;
}

// Address sanitizer detection, for the startup note (same as basisu_tool.cpp).
#undef BASISU_PACK_USING_ASAN
#if !defined(__wasi__)
	#if defined(__has_feature)
		#if __has_feature(address_sanitizer)
			#define BASISU_PACK_USING_ASAN 1
		#endif
	#endif
	#if defined(__SANITIZE_ADDRESS__)	// gcc, MSVC /fsanitize=address
		#undef BASISU_PACK_USING_ASAN
		#define BASISU_PACK_USING_ASAN 1
	#endif
#endif
#ifndef BASISU_PACK_USING_ASAN
	#define BASISU_PACK_USING_ASAN 0
#endif

int main(int argc, const char** argv)
{
#ifdef _WIN32
	// Paths and messages are UTF-8 (basisu.manifest sets the process code page to UTF-8 on Windows 10 1903+).
	SetConsoleOutputCP(CP_UTF8);
#endif

	// Build notes, as basisu prints them: so a Debug or sanitizer build is never mistaken for a Release one.
	basisu_print_debug_build_banner(); // first line of Debug builds: "DEBUG build (assertions enabled)" (encoder/basisu_debug_build.h)
#if BASISU_PACK_USING_ASAN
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
