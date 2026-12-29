// basisu_image_tool.cpp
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
// basisu_image: transcodes .jpg/.jpeg/.jfif, .png, .webp, .qoi, .tga, .bmp, .gif and (if compiled in) .jxl images to GPU texture formats with the transcoder's optional image
// input (basist::image_transcoder, transcoder/basisu_image_transcoder.inl: Wuffs, or libjpeg/libjpeg-turbo for JPEG, libjxl for JPEG XL, plus the
// real-time encoders),
// and writes them with the encoder library's container writers (the same ones basisu_pack uses): .ktx2 (default), .ktx, .dds, .astc.
// The 16-bit outputs (RGB565, BGR565, RGBA4444, the transcoder's layouts) are rearranged losslessly by those writers where a container
// needs it, on every level (rearrange_packed_uncompressed_for_container()); the tool never touches the transcoded bytes.
// -info describes the images instead. Option names follow basisu_pack and basisu_unpack.
// Needs BASISD_SUPPORT_IMAGE_DECODER_WUFFS (CMake: BASISU_IMAGE_DECODER_WUFFS=ON); BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG and _LIBJXL are optional.
#define _CRT_SECURE_NO_WARNINGS (1)

#include "transcoder/basisu.h"
#include "transcoder/basisu_transcoder.h"
#include "encoder/basisu_enc.h"
#include "encoder/basisu_debug_build.h"
#include "encoder/basisu_tex_pack.h"
#include "encoder/basisu_tex_pack_containers.h"

#include <memory>
#include <string>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#if !BASISD_SUPPORT_IMAGE_DECODER_WUFFS
#error "basisu_image needs BASISD_SUPPORT_IMAGE_DECODER_WUFFS=1 (CMake: -DBASISU_IMAGE_DECODER_WUFFS=ON)"
#endif

#if BASISD_SUPPORT_IMAGE_INPUT
// parse_opt_swizzle() (encoder/basisu_enc.cpp, which can't see this enum) writes the literals 4 / 5 for -swizzle's '0' / '1'.
static_assert((basist::cImageSwizzleZero == 4) && (basist::cImageSwizzleOne == 5), "parse_opt_swizzle()'s constants must equal cImageSwizzleZero/One");
#endif

using namespace basisu;

// Keep in sync with BASISU_TOOL_VERSION in basisu_tool.cpp (the tools ship together).
#define BASISU_IMAGE_TOOL_VERSION "3.00.00"

//-----------------------------------------------------------------------------------
// Output formats: the transcoder's image input targets, by basisu_pack's -format names (the 16-bit ones by the transcoder's names, as the
// webgl/basisu_image page). Every one maps to a dds_output_format (the writers' format) whose layout is the transcoder format's; the
// writers rearrange B5G6R5 / R4G4B4A4 losslessly for the containers that need it (rearrange_packed_uncompressed_for_container()).

struct image_out_format
{
	const char* m_pName;			// basisu_pack's -format name (output file names use it in lower case)
	dds_output_format m_pack_fmt;
	basist::transcoder_texture_format m_tf;
};

static const image_out_format g_formats[] =
{
	{ "BC1", cDDSFmtBC1, basist::transcoder_texture_format::cTFBC1_RGB },
	{ "BC2", cDDSFmtBC2, basist::transcoder_texture_format::cTFBC2_RGBA },
	{ "BC3", cDDSFmtBC3, basist::transcoder_texture_format::cTFBC3_RGBA },
	{ "BC4", cDDSFmtBC4, basist::transcoder_texture_format::cTFBC4_R },
	{ "BC5", cDDSFmtBC5, basist::transcoder_texture_format::cTFBC5_RG },
	{ "BC7", cDDSFmtBC7, basist::transcoder_texture_format::cTFBC7_RGBA },
	{ "ASTC_4x4", cDDSFmtASTC_4x4, basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA },
	{ "ETC1", cDDSFmtETC1, basist::transcoder_texture_format::cTFETC1_RGB },
	{ "ETC2_RGB", cDDSFmtETC2_RGB, basist::transcoder_texture_format::cTFETC2_RGB },
	{ "ETC2_RGBA", cDDSFmtETC2_RGBA, basist::transcoder_texture_format::cTFETC2_RGBA },
	{ "EAC_R11", cDDSFmtEAC_R11, basist::transcoder_texture_format::cTFETC2_EAC_R11 },
	{ "EAC_RG11", cDDSFmtEAC_RG11, basist::transcoder_texture_format::cTFETC2_EAC_RG11 },
	{ "PVRTC1_RGB", cDDSFmtPVRTC1_RGB, basist::transcoder_texture_format::cTFPVRTC1_4_RGB },
	{ "PVRTC1_RGBA", cDDSFmtPVRTC1_RGBA, basist::transcoder_texture_format::cTFPVRTC1_4_RGBA },
	{ "RGBA8", cDDSFmtA8B8G8R8, basist::transcoder_texture_format::cTFRGBA32 },
	{ "RGB565", cDDSFmtR5G6B5, basist::transcoder_texture_format::cTFRGB565 },
	{ "BGR565", cDDSFmtB5G6R5, basist::transcoder_texture_format::cTFBGR565 },
	{ "RGBA4444", cDDSFmtR4G4B4A4, basist::transcoder_texture_format::cTFRGBA4444 },
};
const uint32_t NUM_FORMATS = (uint32_t)(sizeof(g_formats) / sizeof(g_formats[0]));

// Finds a -format name (any case; also the DDS-style names basisu_pack accepts, e.g. A8B8G8R8, R5G6B5, and A4R4G4B4 as an alias
// of RGBA4444, unlike basisu_pack's own A4R4G4B4 format). -1 if it isn't one of ours.
static int find_format(const char* pName)
{
	// parse_dds_output_format() takes the transcoder names (RGBA8, RGB565, ...) itself; only A4R4G4B4 is remapped here.
	const char* pTok = (strcasecmp(pName, "a4r4g4b4") == 0) ? "r4g4b4a4" : pName;

	dds_output_format f;
	if (!parse_dds_output_format(pTok, f))
		return -1;
	for (uint32_t i = 0; i < NUM_FORMATS; i++)
		if (g_formats[i].m_pack_fmt == f)
			return (int)i;
	return -1;
}

static std::string lower(const char* p)
{
	std::string s(p);
	for (char& c : s)
		c = (char)tolower((uint8_t)c);
	return s;
}

//-----------------------------------------------------------------------------------
// Containers (basisu_pack's names; .pvr isn't implemented there either, so it's rejected here).

enum image_container { cContainerInvalid = -1, cContainerKTX2, cContainerDDS, cContainerKTX, cContainerASTC };

static const char* g_container_names[] = { "ktx2", "dds", "ktx", "astc" };

static const char* container_name(image_container c)
{
	return ((uint32_t)c < 4) ? g_container_names[c] : "?";
}

static image_container parse_container(const char* pName)
{
	if (pName[0] == '.')
		pName++;
	for (uint32_t i = 0; i < 4; i++)
		if (strcasecmp(pName, g_container_names[i]) == 0)
			return (image_container)i;
	return cContainerInvalid;
}

// Can the container hold the format? (The writers' own rules: DDS needs a DXGI format, .astc is ASTC only; .ktx and .ktx2 hold every
// basisu_image format, including RGB565 / BGR565 / RGBA4444.)
static bool container_holds(image_container c, dds_output_format f)
{
	switch (c)
	{
	case cContainerKTX2: return ktx2_supports_format(f);
	case cContainerDDS: return dds_output_format_is_dds_writable(f);
	case cContainerKTX: return true;
	case cContainerASTC: return dds_output_format_is_astc(f);
	default: break;
	}
	return false;
}

//-----------------------------------------------------------------------------------
// Option matching, as basisu_pack/basisu_unpack: case-insensitive, and "--name" matches "-name".

static inline bool opt_match(const char* pArg, const char* pName)
{
	if (strcasecmp(pArg, pName) == 0)
		return true;
	if ((pArg[0] == '-') && (pArg[1] == '-') && (pName[0] == '-') && (strcasecmp(pArg + 1, pName) == 0))
		return true;
	return false;
}

struct image_cli_options
{
	basisu::vector<std::string> m_inputs;
	basisu::vector<uint8_t> m_input_positional;		// only positional names expand as @listfiles
	basisu::vector<std::string> m_listfiles;			// the @listfiles read (never overwritten either)
	std::string m_output_path, m_output_file;
	bool m_info = false;
	basisu::vector<int> m_formats;					// -format (indices into g_formats); empty = every format
	image_container m_container = cContainerInvalid;	// -container (invalid = not given)
	bool m_ktx2_zstd = true;
	int m_ktx2_zstd_level = 6;
	bool m_ktx2_no_zstd_given = false;
	bool m_ktx2_zstd_level_given = false;
	int m_srgb = -1;								// -srgb 1 / -linear 0: the output's sRGB/UNORM label; -1 (default): the image's (image_info::m_is_srgb)
	uint32_t m_decode_flags = 0;
	bool m_full_etc2_explicit = false;
	bool m_swizzle_given = false;
	int m_swizzle[4] = { basist::cImageSwizzleDefault, basist::cImageSwizzleDefault, basist::cImageSwizzleDefault, basist::cImageSwizzleDefault };	// -swizzle
	bool m_y_flip = false;							// -y_flip
	bool m_via_rgba32 = false;						// -via_rgba32: decode to RGBA32 first, then transcode from raw pixels (image_transcoder::init_rgba32())
	basist::jpeg_decoder m_jpeg_decoder = basist::jpeg_decoder::cAuto;
	basist::libjpeg_decode_method m_libjpeg_method = basist::libjpeg_decode_method::cAuto;
	bool m_multithreading = true;
	uint32_t m_max_threads = 1024;
	bool m_max_threads_given = false;
	bool m_no_simd = false;								// -no_simd / -no_sse (applied before basisu_encoder_init(); recorded here for -debug)

	// The mipmap chain (image_transcoder::transcode_mip_chain()): -mipmap, or a divisible-by-4 option alone (a one-level chain).
	bool m_mipmap = false;
	uint32_t m_mip_smallest = 1;						// -mip_smallest (basisu's rule)
	uint32_t m_mip_max_levels = 0;						// -mip_max_levels (0: no limit)
	int m_mip_srgb = -1;								// the sRGB mask: -mip_srgb 7 / -mip_linear 0 (shortcuts); -1: follow the label (linear with -mip_renorm)
	int m_mip_srgb_channels = -1;						// -mip_srgb_channels <letters>: the general form (0-15); conflicts with a different -mip_srgb/-mip_linear
	bool m_mip_renorm = false;							// -mip_renorm
	basist::image_mip_filter m_mip_filter = basist::image_mip_filter::cBox;	// -mip_filter box|cr4
	basist::image_mip0_div4_mode m_div4 = basist::image_mip0_div4_mode::cNone;	// -ensure_divisible_by_4_replicate / _point
	bool m_div4_replicate_given = false, m_div4_point_given = false;	// both: an error
	bool m_mip_opts_given = false;						// any -mip_* option (warned about without -mipmap)

	bool chain() const { return m_mipmap || (m_div4 != basist::image_mip0_div4_mode::cNone); }

	// The output's sRGB label: -srgb/-linear, else the image's own flag.
	bool label_srgb(bool image_srgb) const { return (m_srgb >= 0) ? (m_srgb != 0) : image_srgb; }

	basist::image_mip_params mip_params(basist::transcoder_texture_format tf, uint32_t flags, bool image_srgb) const
	{
		basist::image_mip_params p;
		p.m_fmt = tf;
		p.m_decode_flags = flags;
		for (uint32_t i = 0; i < 4; i++)
			p.m_swizzle[i] = m_swizzle[i];
		p.m_y_flip = m_y_flip;
		p.m_div4_mode = m_div4;
		if (m_mipmap)
		{
			p.m_smallest_dimension = m_mip_smallest;
			p.m_max_levels = m_mip_max_levels;
			p.m_fixup = m_mip_renorm ? basist::image_mip_fixup::cNormalizeXYZ : basist::image_mip_fixup::cNone;
			p.m_filter = m_mip_filter;
			// -mip_srgb / -mip_linear; by default as basisu, the -srgb/-linear label, except that -mip_renorm (normal maps) defaults to linear.
			if (m_mip_srgb_channels >= 0)
				p.m_srgb_mask = (uint32_t)m_mip_srgb_channels;
			else if (m_mip_srgb >= 0)
				p.m_srgb_mask = (uint32_t)m_mip_srgb;
			else
				p.m_srgb_mask = (label_srgb(image_srgb) && !m_mip_renorm) ? (uint32_t)basist::cImageMipSRGBMaskRGB : (uint32_t)basist::cImageMipSRGBMaskNone;
		}
		else
			p.m_max_levels = 1;
		return p;
	}
	bool m_quiet = false, m_verbose = false, m_verbose_explicit = false, m_debug = false;
};

typedef bool (*image_opt_handler)(image_cli_options& o, const char* pOpt, const char* const* pArgs, std::string& err);

struct image_opt_def
{
	const char* m_names[4];		// canonical first, then aliases
	uint32_t m_num_args;
	image_opt_handler m_handler;
};

#define IMAGE_OPT [](image_cli_options& o, const char* pOpt, const char* const* a, std::string& err) -> bool
#define IMAGE_UNUSED (void)o; (void)pOpt; (void)a; (void)err

static bool set_container(image_cli_options& o, const char* pOpt, const char* pName, std::string& err)
{
	const image_container c = parse_container(pName);
	if (c == cContainerInvalid)
	{
		err = string_format("%s: expected ktx2, dds, ktx or astc, got \"%s\"", pOpt, pName);
		return false;
	}
	o.m_container = c;
	return true;
}

static const image_opt_def g_image_opts[] =
{
	// ---- Inputs and outputs
	{ { "-file" }, 1, IMAGE_OPT { IMAGE_UNUSED; o.m_inputs.push_back(a[0]); o.m_input_positional.push_back(0); return true; } },
	{ { "-output_path", "-out_path" }, 1, IMAGE_OPT { IMAGE_UNUSED; o.m_output_path = a[0]; return true; } },
	{ { "-output_file", "-out_file" }, 1, IMAGE_OPT { IMAGE_UNUSED; o.m_output_file = a[0]; return true; } },
	{ { "-info" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_info = true; return true; } },
	{ { "-format", "-dds_format" }, 1, IMAGE_OPT {
		const int f = find_format(a[0]);
		if (f < 0)
		{
			err = string_format("%s: \"%s\" isn't a format basisu_image can write (see -help formats)", pOpt, a[0]);
			return false;
		}
		bool dup = false;
		for (int x : o.m_formats)
			dup = dup || (x == f);
		if (!dup)
			o.m_formats.push_back(f);
		return true; } },
	{ { "-container" }, 1, IMAGE_OPT { return set_container(o, pOpt, a[0], err); } },
	{ { "-ktx2" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_container = cContainerKTX2; return true; } },
	{ { "-dds" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_container = cContainerDDS; return true; } },
	{ { "-ktx" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_container = cContainerKTX; return true; } },
	{ { "-astc" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_container = cContainerASTC; return true; } },
	{ { "-ktx2_no_zstandard" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_ktx2_zstd = false; o.m_ktx2_no_zstd_given = true; return true; } },
	{ { "-ktx2_zstandard_level" }, 1, IMAGE_OPT { if (!parse_opt_int(pOpt, a[0], 1, 22, o.m_ktx2_zstd_level, err)) return false; o.m_ktx2_zstd_level_given = true; return true; } },

	// ---- Color label
	{ { "-srgb", "-ts" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_srgb = 1; return true; } },
	{ { "-linear", "-tl" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_srgb = 0; return true; } },

	// ---- Decoding and encoding
	{ { "-jpeg_decoder" }, 1, IMAGE_OPT {
		if (!strcasecmp(a[0], "auto")) o.m_jpeg_decoder = basist::jpeg_decoder::cAuto;
		else if (!strcasecmp(a[0], "wuffs")) o.m_jpeg_decoder = basist::jpeg_decoder::cWuffs;
		else if (!strcasecmp(a[0], "libjpeg")) o.m_jpeg_decoder = basist::jpeg_decoder::cLibJPEG;
		else { err = string_format("%s: expected auto, wuffs or libjpeg, got \"%s\"", pOpt, a[0]); return false; }
		if (!basist::is_image_input_supported(basist::image_format::cJPEG, o.m_jpeg_decoder))
		{
			err = string_format("%s %s: that JPEG decoder isn't compiled into this build", pOpt, a[0]);
			return false;
		}
		return true; } },
	{ { "-libjpeg_method" }, 1, IMAGE_OPT {
		if (!strcasecmp(a[0], "auto")) o.m_libjpeg_method = basist::libjpeg_decode_method::cAuto;
		else if (!strcasecmp(a[0], "streaming")) o.m_libjpeg_method = basist::libjpeg_decode_method::cStreaming;
		else if (!strcasecmp(a[0], "groups")) o.m_libjpeg_method = basist::libjpeg_decode_method::cGroups;
		else { err = string_format("%s: expected auto, streaming or groups, got \"%s\"", pOpt, a[0]); return false; }
		return true; } },
	{ { "-higher_quality_transcoding" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_decode_flags |= basist::cDecodeFlagsHighQuality; return true; } },
	{ { "-no_full_etc2_transcoding" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_decode_flags |= basist::cDecodeFlagsNoFullETC2Encoder; o.m_full_etc2_explicit = true; return true; } },
	{ { "-full_etc2_transcoding" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_decode_flags &= ~(uint32_t)basist::cDecodeFlagsNoFullETC2Encoder; o.m_full_etc2_explicit = true; return true; } },
	{ { "-bc7_exact_opaque_alpha_transcoding" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_decode_flags |= basist::cDecodeFlagsBC7ExactOpaqueAlpha; return true; } },
	{ { "-swizzle" }, 1, IMAGE_OPT { if (!parse_opt_swizzle(pOpt, a[0], o.m_swizzle, err)) return false; o.m_swizzle_given = true; return true; } },
	{ { "-y_flip" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_y_flip = true; return true; } },
	{ { "-via_rgba32" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_via_rgba32 = true; return true; } },

	// ---- Mipmaps (basisu's option names)
	{ { "-mipmap" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_mipmap = true; return true; } },
	{ { "-mip_smallest" }, 1, IMAGE_OPT { (void)o; int v; if (!parse_opt_int(pOpt, a[0], 1, 16384, v, err)) return false; o.m_mip_smallest = (uint32_t)v; o.m_mip_opts_given = true; return true; } },
	{ { "-mip_max_levels" }, 1, IMAGE_OPT { (void)o; int v; if (!parse_opt_int(pOpt, a[0], 0, (int)basist::cImageMaxMipLevels, v, err)) return false; o.m_mip_max_levels = (uint32_t)v; o.m_mip_opts_given = true; return true; } },
	{ { "-mip_srgb" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_mip_srgb = (int)basist::cImageMipSRGBMaskRGB; o.m_mip_opts_given = true; return true; } },
	{ { "-mip_linear" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_mip_srgb = (int)basist::cImageMipSRGBMaskNone; o.m_mip_opts_given = true; return true; } },
	{ { "-mip_srgb_channels" }, 1, IMAGE_OPT {
		// Letters r, g, b, a (the channels after -swizzle; any subset, any order), or none.
		int mask = 0;
		if (strcasecmp(a[0], "none"))
		{
			static const char s_letters[] = "rgba";
			for (const char* p = a[0]; *p; p++)
			{
				const char* pL = strchr(s_letters, tolower((unsigned char)*p));
				const int bit = pL ? (1 << (int)(pL - s_letters)) : 0;
				if ((!bit) || (mask & bit))
				{
					err = string_format("%s: expected letters r, g, b, a (each at most once) or none, got \"%s\"", pOpt, a[0]);
					return false;
				}
				mask |= bit;
			}
			if (!mask)
			{
				err = string_format("%s: expected letters r, g, b, a or none, got \"%s\"", pOpt, a[0]);
				return false;
			}
		}
		o.m_mip_srgb_channels = mask;
		o.m_mip_opts_given = true;
		return true; } },
	{ { "-mip_renorm" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_mip_renorm = true; o.m_mip_opts_given = true; return true; } },
	{ { "-mip_filter" }, 1, IMAGE_OPT {
		if (!strcasecmp(a[0], "box")) o.m_mip_filter = basist::image_mip_filter::cBox;
		else if (!strcasecmp(a[0], "cr4")) o.m_mip_filter = basist::image_mip_filter::cCR4;
		else { err = string_format("%s: expected box or cr4, got \"%s\"", pOpt, a[0]); return false; }
		o.m_mip_opts_given = true;
		return true; } },
	{ { "-ensure_divisible_by_4_replicate" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_div4 = basist::image_mip0_div4_mode::cReplicate; o.m_div4_replicate_given = true; return true; } },
	{ { "-ensure_divisible_by_4_point" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_div4 = basist::image_mip0_div4_mode::cPointResample; o.m_div4_point_given = true; return true; } },

	// ---- Threads and status
	{ { "-max_threads" }, 1, IMAGE_OPT { (void)o; int v; if (!parse_opt_int(pOpt, a[0], 1, 1024, v, err)) return false; o.m_max_threads = (uint32_t)v; o.m_max_threads_given = true; return true; } },
	{ { "-no_multithreading", "-no_threading", "-no_threads" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_multithreading = false; return true; } },
	{ { "-no_simd", "-no_sse" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_no_simd = true; return true; } },	// handled before basisu_encoder_init() in main_internal()
	{ { "-no_status_output", "-quiet" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_quiet = true; return true; } },
	{ { "-verbose" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_verbose = true; o.m_verbose_explicit = true; return true; } },
	{ { "-debug" }, 0, IMAGE_OPT { IMAGE_UNUSED; o.m_debug = true; o.m_verbose = true; return true; } },
};

#undef IMAGE_OPT
#undef IMAGE_UNUSED

#include "basisu_image_tool_help.h"

static void print_help_chunks(const char* const* pChunks)
{
	if (!pChunks)
		return;
	for (const char* const* p = pChunks; *p; ++p)
		fputs(*p, stdout);
}

static void print_help_topics(FILE* out)
{
	fprintf(out, "\nDetailed help: basisu_image -help <topic>  (also -h, --help, -?, -help_all)\n");
	for (size_t i = 0; i < g_basisu_image_help_topic_count; i++)
		fprintf(out, "  %-10s %s\n", g_basisu_image_help_topics[i].m_name, g_basisu_image_help_topics[i].m_summary);
	fprintf(out, "  %-10s %s\n", "all", "Print the complete reference manual (same as -help_all)");
	fflush(out);
}

static void print_usage_short()
{
	printf("\nUsage: basisu_image [options] <file> [<file> ...]\n");
	print_help_chunks(g_basisu_image_help_short_chunks);
	print_help_topics(stdout);
}

static void print_usage_all()
{
	printf("\nUsage: basisu_image [options] <file> [<file> ...]\n");
	printf("Project & wiki: https://github.com/BinomialLLC/basis_universal/wiki\n");
	for (size_t i = 0; i < g_basisu_image_help_topic_count; i++)
	{
		printf("\n");
		print_help_chunks(g_basisu_image_help_topics[i].m_chunks);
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

	for (size_t i = 0; i < g_basisu_image_help_topic_count; i++)
	{
		if (help_topic_matches(g_basisu_image_help_topics[i], pTopic))
		{
			printf("\n");
			print_help_chunks(g_basisu_image_help_topics[i].m_chunks);
			return true;
		}
	}

	error_printf("Unknown help topic \"%s\".\n", pTopic);
	print_help_topics(stderr);
	return false;
}

// @listfile expansion (read_text_file_lines(), shared with the other tools).
static bool load_listing_file(const std::string& f, basisu::vector<std::string>& filenames, bool quiet)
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
static int parse_cli(int argc, const char** argv, image_cli_options& o)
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
				return handle_help_topic(argv[i + 1]) ? -1 : 0;
			print_usage_short();
			return -1;
		}
		if (opt_match(pArg, "-version"))
			return -1;

		if (pArg[0] != '-')
		{
			o.m_inputs.push_back(pArg);
			o.m_input_positional.push_back(1);
			i++;
			continue;
		}

		const image_opt_def* pDef = nullptr;
		for (const image_opt_def& def : g_image_opts)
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

	// Expand @listfiles (positional names only).
	basisu::vector<std::string> inputs;
	for (uint32_t i = 0; i < o.m_inputs.size(); i++)
	{
		if (o.m_input_positional[i] && (o.m_inputs[i].size() > 1) && (o.m_inputs[i][0] == '@'))
		{
			if (!load_listing_file(o.m_inputs[i], inputs, o.m_quiet))
				return 0;
			o.m_listfiles.push_back(std::string(o.m_inputs[i].c_str() + 1));
		}
		else
			inputs.push_back(o.m_inputs[i]);
	}
	o.m_inputs.swap(inputs);

	return 1;
}

// The input format from the file's extension (the encoder's loader uses the same names). The file itself is never inspected.
static bool format_from_extension(const std::string& filename, basist::image_format& fmt)
{
	const std::string ext = lower(string_get_extension(filename).c_str());
	if ((ext == "jpg") || (ext == "jpeg") || (ext == "jfif"))
		fmt = basist::image_format::cJPEG;
	else if (ext == "png")
		fmt = basist::image_format::cPNG;
	else if (ext == "webp")
		fmt = basist::image_format::cWebP;
	else if (ext == "jxl")
		fmt = basist::image_format::cJXL;
	else if (ext == "qoi")
		fmt = basist::image_format::cQOI;
	else if (ext == "tga")
		fmt = basist::image_format::cTGA;
	else if (ext == "bmp")
		fmt = basist::image_format::cBMP;
	else if (ext == "gif")
		fmt = basist::image_format::cGIF;
	else
		return false;
	return true;
}

static const char* image_format_name(basist::image_format fmt)
{
	switch (fmt)
	{
	case basist::image_format::cJPEG: return "JPEG";
	case basist::image_format::cPNG: return "PNG";
	case basist::image_format::cWebP: return "WebP";
	case basist::image_format::cJXL: return "JPEG XL";
	case basist::image_format::cQOI: return "QOI";
	case basist::image_format::cTGA: return "TGA";
	case basist::image_format::cBMP: return "BMP";
	case basist::image_format::cGIF: return "GIF";
	case basist::image_format::cRGBA32: return "RGBA32";
	default: break;
	}
	return "?";
}

static const char* libjpeg_method_name(basist::libjpeg_decode_method m)
{
	switch (m)
	{
	case basist::libjpeg_decode_method::cStreaming: return "streaming";
	case basist::libjpeg_decode_method::cGroups: return "groups";
	default: break;
	}
	return "auto";
}

static const char* decoder_name(basist::jpeg_decoder dec)
{
	switch (dec)
	{
	case basist::jpeg_decoder::cWuffs: return "Wuffs";
	case basist::jpeg_decoder::cLibJPEG: return "libjpeg/libjpeg-turbo";
	case basist::jpeg_decoder::cLibJXL: return "libjxl";
	case basist::jpeg_decoder::cNone: return "none";
	default: break;
	}
	return "auto";
}

//-----------------------------------------------------------------------------------
// One input: read, describe or transcode to every requested format, write.

struct planned_output
{
	uint32_t m_format;			// index into g_formats
	std::string m_filename;		// the file written (for .astc: the single image's <base>.astc)
	std::string m_base;			// the name without the extension (.astc writer)
	basisu::vector<std::string> m_files;	// every file written (.astc with a mip chain: one per level)
};

struct planned_input
{
	std::string m_filename;
	basist::image_format m_fmt = basist::image_format::cInvalid;
	basisu::uint8_vec m_data;
	basist::image_info m_info;
	basisu::vector<planned_output> m_outputs;
	bool m_ok = false;
};

static image_container resolve_container(const image_cli_options& o)
{
	if (o.m_container != cContainerInvalid)
		return o.m_container;
	if (!o.m_info && o.m_output_file.size())
	{
		const image_container c = parse_container(lower(string_get_extension(o.m_output_file).c_str()).c_str());
		if (c != cContainerInvalid)
			return c;
	}
	return cContainerKTX2;
}

static void print_info(const planned_input& in)
{
	const basist::image_info& info = in.m_info;
	printf("%s: %s, %ux%u, %u component%s (%s), %s, decoder %s\n", in.m_filename.c_str(), image_format_name(info.m_format), info.m_width, info.m_height,
		info.m_num_comps, (info.m_num_comps == 1) ? "" : "s",
		(info.m_num_comps == 1) ? "gray" : ((info.m_num_comps == 2) ? "gray + alpha" : ((info.m_num_comps == 3) ? "RGB" : "RGB + alpha")),
		info.m_is_hdr ? "HDR (not supported yet)" : (info.m_is_srgb ? "sRGB" : "linear"), decoder_name(info.m_decoder));
	if (info.m_alpha_premultiplied)
		printf("%s: alpha is premultiplied (passed through as stored)\n", in.m_filename.c_str());
}

// -info with -mipmap or a divisible-by-4 option: the chain from get_mip_chain_info() (arithmetic only, no decode): the level sizes, and per explicit
// -format each level's bytes.
static void print_chain_info(const image_cli_options& o, const basist::image_transcoder& xc)
{
	basist::image_mip_chain_info info;
	if (!xc.get_mip_chain_info(o.mip_params(basist::transcoder_texture_format::cTFRGBA32, 0, xc.is_srgb()), info))
		return;
	printf("  mip chain: %u level%s:", info.m_total_levels, (info.m_total_levels == 1) ? "" : "s");
	for (uint32_t k = 0; k < info.m_total_levels; k++)
		printf(" %ux%u", info.m_levels[k].m_width, info.m_levels[k].m_height);
	printf("\n");
	if (o.m_mipmap)
		printf("  mip sRGB mask: %u\n", o.mip_params(basist::transcoder_texture_format::cTFRGBA32, 0, xc.is_srgb()).m_srgb_mask);
	for (int fi : o.m_formats)
	{
		const image_out_format& f = g_formats[fi];
		basist::image_mip_chain_info fi_info;
		if (!xc.get_mip_chain_info(o.mip_params(f.m_tf, 0, xc.is_srgb()), fi_info))
		{
			printf("  %s: not available (PVRTC1 needs power-of-2 dimensions)\n", f.m_pName);
			continue;
		}
		printf("  %s: %llu bytes, levels:", f.m_pName, (unsigned long long)fi_info.m_total_size_in_bytes);
		for (uint32_t k = 0; k < fi_info.m_total_levels; k++)
			printf(" %u", fi_info.m_levels[k].m_size_in_bytes);
		printf("\n");
	}
}

static bool write_packed(const image_cli_options& o, const planned_input& in, const planned_output& out, image_container container, const packed_texture& tex, std::string& written_desc);

// Whether the written file actually carries an sRGB label (for the messages; tex.m_srgb, which the writers take, is set as before).
// As the container writers: KTX2 has an sRGB vkFormat for every format with an sRGB variant; DDS only where there's an sRGB DXGI format;
// KTX1 has no sRGB ETC1 (GL_ETC1_RGB8_OES); .astc files have no color space field.
static bool output_has_srgb_label(bool srgb, dds_output_format fmt, image_container container)
{
	if (!srgb || !pack_format_has_srgb_variant(fmt))
		return false;
	switch (container)
	{
	case cContainerDDS: return dds_output_format_has_srgb_variant(fmt);
	case cContainerKTX: return fmt != cDDSFmtETC1;
	case cContainerASTC: return false;
	default: return true;
	}
}
static bool write_chain(const image_cli_options& o, const planned_input& in, const planned_output& out, image_container container, const basist::image_transcoder& xc,
	const basist::image_transcoder& file_xc);

// Transcodes one output (from xc) and writes it. file_xc: the file's transcoder, the source of the alpha label (the same object as xc, except
// with -via_rgba32, where xc holds the decoded raw pixels, whose has_alpha is exact, and file_xc the file, whose has_alpha is the decoder's
// conservative report: the file's label keeps the output identical to the direct path). Returns false (with the error printed) on failure.
static bool write_one(const image_cli_options& o, const planned_input& in, const planned_output& out, image_container container, const basist::image_transcoder& xc,
	const basist::image_transcoder& file_xc)
{
	const image_out_format& f = g_formats[out.m_format];
	if (o.chain())
		return write_chain(o, in, out, container, xc, file_xc);
	const uint32_t width = in.m_info.m_width, height = in.m_info.m_height;
	const uint32_t nbx = (width + 3) / 4, nby = (height + 3) / 4;
	const bool pvrtc1 = dds_output_format_is_pvrtc1(f.m_pack_fmt);
	const bool uncompressed = basist::basis_transcoder_format_is_uncompressed(f.m_tf);
	const uint32_t unit_bytes = basist::basis_get_bytes_per_block_or_pixel(f.m_tf);

	// Checked before transcoding (so a Debug build never asserts on a user's file); the inputs were checked when planned (HDR JPEG XL fails there).
	if (!xc.is_transcode_format_supported(f.m_tf))
	{
		error_printf("%s: %s isn't supported for this image\n", in.m_filename.c_str(), f.m_pName);
		return false;
	}

	// Uncompressed: width * height pixels. Block formats: the blocks; PVRTC1: at least 2x2 blocks, as the writers store it (the transcoder
	// fills the minimum with pvrtc1_4_tile_small_level()).
	uint64_t units = uncompressed ? ((uint64_t)width * height) : (pvrtc1 ? ((uint64_t)maximum<uint32_t>(nbx, 2) * maximum<uint32_t>(nby, 2)) : ((uint64_t)nbx * nby));
	if ((units > UINT32_MAX) || ((units * unit_bytes) > (uint64_t)SIZE_MAX))
	{
		error_printf("%s: the %s output is too large\n", in.m_filename.c_str(), f.m_pName);
		return false;
	}

	// As basisu_pack.
	if (pvrtc1 && (width != height))
		warning_printf("%ux%u PVRTC1 texture isn't square; some (mostly older or software) PVRTC1 implementations only accept square textures\n", width, height);

	packed_texture tex;
	tex.m_format = f.m_pack_fmt;
	tex.m_width = width;
	tex.m_height = height;
	tex.m_levels = 1;
	tex.m_layers = 1;
	tex.m_faces = 1;
	tex.m_srgb = o.label_srgb(xc.is_srgb()) && pack_format_has_srgb_variant(f.m_pack_fmt);
	// The swizzled image's alpha (only the KTX2 DFD of ASTC LDR output reads it); -info describes the file.
	tex.m_has_alpha = file_xc.get_swizzled_has_alpha(o.m_swizzle[0], o.m_swizzle[1], o.m_swizzle[2], o.m_swizzle[3]);
	tex.m_subresources.resize(1);

	uint8_vec& data = tex.m_subresources[0];
	if (!data.try_resize((size_t)(units * unit_bytes)))
	{
		error_printf("%s: out of memory\n", in.m_filename.c_str());
		return false;
	}

	uint32_t flags = o.m_decode_flags;
	if (basist::basisu_transcoder_get_job_pool())
		flags |= basist::cDecodeFlagsAllowJobPool;

	interval_timer tm;
	tm.start();
	if (!xc.transcode_image_level(data.data(), (uint32_t)units, f.m_tf, flags, 0, 0, o.m_swizzle[0], o.m_swizzle[1], o.m_swizzle[2], o.m_swizzle[3], o.m_libjpeg_method, o.m_y_flip))
	{
		error_printf("%s: transcoding to %s failed\n", in.m_filename.c_str(), f.m_pName);
		return false;
	}
	const double transcode_secs = tm.get_elapsed_secs();

	std::string written_desc;
	if (!write_packed(o, in, out, container, tex, written_desc))
		return false;

	if (!o.m_quiet)
		printf("Wrote %s (%s, %ux%u%s)%s\n", written_desc.c_str(), f.m_pName, width, height, output_has_srgb_label(tex.m_srgb, f.m_pack_fmt, container) ? ", sRGB" : "",
			o.m_verbose ? string_format(" in %.3f secs", transcode_secs).c_str() : "");
	return true;
}

// Writes tex (every level) to out's file in the container. written_desc: the file(s) actually written (.astc: one file per level, as the writer
// names them). Returns false (with the error printed) on failure.
static bool write_packed(const image_cli_options& o, const planned_input& in, const planned_output& out, image_container container, const packed_texture& tex, std::string& written_desc)
{
	written_desc = out.m_filename;
	std::string err;
	uint8_vec file_data;
	bool status = false;
	// Low-priority TODO (owner: unlikely to be used): premultiplied JPEG XL texels are passed through as stored, but no writer sets the label:
	// KTX2: DFD flags KHR_DF_FLAG_ALPHA_PREMULTIPLIED (1), KTX2 spec 3.10.3; DDS: DX10 miscFlags2 & 7 = DDS_ALPHA_MODE_PREMULTIPLIED (2), our
	// writer writes 0 (unknown). Hence the premultiplied warning in main().
	switch (container)
	{
	case cContainerDDS:
		status = write_dds_from_packed(file_data, tex, err);
		break;
	case cContainerKTX:
		status = write_ktx1_from_packed(file_data, tex, err);
		break;
	case cContainerKTX2:
	{
		ktx2_write_params kp;
		kp.m_zstd = o.m_ktx2_zstd;
		kp.m_zstd_level = o.m_ktx2_zstd_level;
		kp.m_writer = "basisu_image";
		kp.m_y_flipped = o.m_y_flip;	// KTXorientation "ru" (never a cubemap here)
		status = write_ktx2_from_packed(file_data, tex, kp, err);
		break;
	}
	case cContainerASTC:
	{
		basisu::vector<std::string> written;
		status = write_astc_files_from_packed(tex, out.m_base, written, err);
		if (!status)
		{
			error_printf("%s: %s\n", in.m_filename.c_str(), err.c_str());
			return false;
		}
		written_desc.clear();
		for (uint32_t i = 0; i < written.size(); i++)
			written_desc += (i ? ", " : "") + written[i];
		break;
	}
	default:
		break;
	}

	if (!status)
	{
		error_printf("%s: writing %s failed: %s\n", in.m_filename.c_str(), out.m_filename.c_str(), err.c_str());
		return false;
	}

	if (container != cContainerASTC)
	{
		if (!write_vec_to_file(out.m_filename.c_str(), file_data))
		{
			error_printf("Failed writing \"%s\"\n", out.m_filename.c_str());
			return false;
		}
	}

	// -y_flip: only .ktx2 records the orientation (KTXorientation "ru"); for the others a -debug note (stdout), nothing otherwise.
	if (o.m_debug && o.m_y_flip && (container != cContainerKTX2))
		printf("Note: %s: orientation not recorded in this container (rows are stored flipped)\n", written_desc.c_str());
	return true;
}

// -mipmap / -ensure_divisible_by_4_*: the whole chain in one transcode_mip_chain() call (one decode), every level a subresource.
static bool write_chain(const image_cli_options& o, const planned_input& in, const planned_output& out, image_container container, const basist::image_transcoder& xc,
	const basist::image_transcoder& file_xc)
{
	const image_out_format& f = g_formats[out.m_format];

	uint32_t flags = o.m_decode_flags;
	if (basist::basisu_transcoder_get_job_pool())
		flags |= basist::cDecodeFlagsAllowJobPool;

	const basist::image_mip_params p = o.mip_params(f.m_tf, flags, xc.is_srgb());
	basist::image_mip_chain_info info;
	if (!xc.get_mip_chain_info(p, info))
	{
		error_printf("%s: the %s mip chain isn't available (PVRTC1 needs power-of-2 dimensions)\n", in.m_filename.c_str(), f.m_pName);
		return false;
	}
	const uint32_t width = info.m_levels[0].m_width, height = info.m_levels[0].m_height;

	// As basisu_pack.
	if (dds_output_format_is_pvrtc1(f.m_pack_fmt) && (width != height))
		warning_printf("%ux%u PVRTC1 texture isn't square; some (mostly older or software) PVRTC1 implementations only accept square textures\n", width, height);

	packed_texture tex;
	tex.m_format = f.m_pack_fmt;
	tex.m_width = width;
	tex.m_height = height;
	tex.m_levels = info.m_total_levels;
	tex.m_layers = 1;
	tex.m_faces = 1;
	tex.m_srgb = o.label_srgb(xc.is_srgb()) && pack_format_has_srgb_variant(f.m_pack_fmt);
	tex.m_has_alpha = file_xc.get_swizzled_has_alpha(o.m_swizzle[0], o.m_swizzle[1], o.m_swizzle[2], o.m_swizzle[3]);
	tex.m_subresources.resize(info.m_total_levels);

	basisu::vector<basist::image_mip_level_dst> dst(info.m_total_levels);
	for (uint32_t k = 0; k < info.m_total_levels; k++)
	{
		uint8_vec& data = tex.m_subresources[tex.get_index(0, 0, k)];
		if (!data.try_resize(info.m_levels[k].m_size_in_bytes))
		{
			error_printf("%s: out of memory\n", in.m_filename.c_str());
			return false;
		}
		dst[k].m_pData = data.data();
		dst[k].m_size_in_blocks_or_pixels = info.m_levels[k].m_size_in_blocks_or_pixels;
	}

	interval_timer tm;
	tm.start();
	if (!xc.transcode_mip_chain(p, dst.data(), info.m_total_levels))
	{
		error_printf("%s: transcoding the %s mip chain failed\n", in.m_filename.c_str(), f.m_pName);
		return false;
	}
	const double transcode_secs = tm.get_elapsed_secs();

	std::string written_desc;
	if (!write_packed(o, in, out, container, tex, written_desc))
		return false;

	if (!o.m_quiet)
		printf("Wrote %s (%s, %ux%u, %u level%s%s)%s\n", written_desc.c_str(), f.m_pName, width, height, info.m_total_levels, (info.m_total_levels == 1) ? "" : "s",
			output_has_srgb_label(tex.m_srgb, f.m_pack_fmt, container) ? ", sRGB" : "", o.m_verbose ? string_format(" in %.3f secs", transcode_secs).c_str() : "");
	return true;
}

// Warn about CLI options and option combinations that are silently ignored or contradictory for the resolved container/formats/mode.
// Purely diagnostic (never modifies options).
static void warn_ignored_options(const image_cli_options& o, image_container container, const basisu::vector<uint32_t>& formats)
{
	auto append_opt = [](std::string& dst, const char* pName)
	{
		if (!pName || !pName[0])
			return;
		if (dst.size())
			dst += ", ";
		dst += pName;
	};

	if (o.m_info)
	{
		if (o.m_output_file.size() || o.m_output_path.size())
		{
			std::string out_opts;
			if (o.m_output_file.size()) append_opt(out_opts, "-output_file");
			if (o.m_output_path.size()) append_opt(out_opts, "-output_path");
			warning_printf("%s ignored with -info (no files are written)\n", out_opts.c_str());
		}

		std::string info_ignored;
		if (o.m_srgb >= 0)
		{
			const bool info_uses_srgb = o.m_mipmap && (o.m_mip_srgb < 0) && (o.m_mip_srgb_channels < 0) && !o.m_mip_renorm;
			if (!info_uses_srgb)
				append_opt(info_ignored, o.m_srgb ? "-srgb" : "-linear");
		}
		if (o.m_ktx2_no_zstd_given) append_opt(info_ignored, "-ktx2_no_zstandard");
		if (o.m_ktx2_zstd_level_given) append_opt(info_ignored, "-ktx2_zstandard_level");
		if (o.m_decode_flags & basist::cDecodeFlagsHighQuality) append_opt(info_ignored, "-higher_quality_transcoding");
		if (o.m_full_etc2_explicit) append_opt(info_ignored, (o.m_decode_flags & basist::cDecodeFlagsNoFullETC2Encoder) ? "-no_full_etc2_transcoding" : "-full_etc2_transcoding");
		if (o.m_decode_flags & basist::cDecodeFlagsBC7ExactOpaqueAlpha) append_opt(info_ignored, "-bc7_exact_opaque_alpha_transcoding");
		if (o.m_swizzle_given) append_opt(info_ignored, "-swizzle");
		if (o.m_y_flip) append_opt(info_ignored, "-y_flip");
		if (o.m_via_rgba32) append_opt(info_ignored, "-via_rgba32");
		if (o.m_libjpeg_method != basist::libjpeg_decode_method::cAuto) append_opt(info_ignored, "-libjpeg_method");
		if (o.m_verbose_explicit && !o.m_debug) append_opt(info_ignored, "-verbose");
		if (o.m_max_threads_given) append_opt(info_ignored, "-max_threads");
		if (!o.m_multithreading) append_opt(info_ignored, "-no_multithreading");
		if (info_ignored.size())
			warning_printf("Option(s) ignored with -info: %s\n", info_ignored.c_str());
		return;
	}

	// ---- KTX2 Zstd options
	if (container != cContainerKTX2)
	{
		std::string zstd_opts;
		if (o.m_ktx2_no_zstd_given) append_opt(zstd_opts, "-ktx2_no_zstandard");
		if (o.m_ktx2_zstd_level_given) append_opt(zstd_opts, "-ktx2_zstandard_level");
		if (zstd_opts.size())
			warning_printf("%s ignored for .%s output (KTX2 only)\n", zstd_opts.c_str(), container_name(container));
	}
	else if (!o.m_ktx2_zstd && o.m_ktx2_zstd_level_given)
		warning_printf("-ktx2_zstandard_level %d is ignored because -ktx2_no_zstandard is set\n", o.m_ktx2_zstd_level);

	// ---- Format-specific transcode flags
	bool has_bc7 = false, has_etc2 = false, has_hq_target = false, any_srgb_label = false;
	const bool full_etc2 = (o.m_decode_flags & basist::cDecodeFlagsNoFullETC2Encoder) == 0;
	for (uint32_t fi : formats)
	{
		const dds_output_format pf = g_formats[fi].m_pack_fmt;
		if (pf == cDDSFmtBC7)
			has_bc7 = true;
		if ((pf == cDDSFmtETC2_RGB) || (pf == cDDSFmtETC2_RGBA))
			has_etc2 = true;
		if ((pf == cDDSFmtBC1) || (pf == cDDSFmtBC2) || (pf == cDDSFmtBC3) || (pf == cDDSFmtBC7) ||
			(pf == cDDSFmtETC2_RGBA) || (pf == cDDSFmtEAC_R11) || (pf == cDDSFmtEAC_RG11) ||
			((pf == cDDSFmtETC2_RGB) && full_etc2))
			has_hq_target = true;
		if (output_has_srgb_label(true, pf, container))
			any_srgb_label = true;
	}

	if ((o.m_decode_flags & basist::cDecodeFlagsBC7ExactOpaqueAlpha) && !has_bc7)
		warning_printf("-bc7_exact_opaque_alpha_transcoding has no effect because BC7 is not among the selected output format(s)\n");

	if (o.m_full_etc2_explicit && !has_etc2)
		warning_printf("%s has no effect because neither ETC2_RGB nor ETC2_RGBA is among the selected output format(s)\n",
			(o.m_decode_flags & basist::cDecodeFlagsNoFullETC2Encoder) ? "-no_full_etc2_transcoding" : "-full_etc2_transcoding");

	if ((o.m_decode_flags & basist::cDecodeFlagsHighQuality) && !has_hq_target)
		warning_printf("-higher_quality_transcoding has no effect on the selected output format(s) (applies to BC1, BC2, BC3, BC7, full ETC2, and EAC)\n");

	// ---- Explicit -srgb / -linear when no selected format carries a color space label and mip colorspace doesn't use it
	const bool drives_mip_colorspace = o.m_mipmap && (o.m_mip_srgb < 0) && (o.m_mip_srgb_channels < 0) && !o.m_mip_renorm;
	if (!any_srgb_label && !drives_mip_colorspace)
	{
		if (o.m_srgb == 1)
		{
			if (container == cContainerASTC)
				warning_printf("-srgb has no effect: .astc files have no color space label\n");
			else
				warning_printf("-srgb has no effect: none of the selected output format(s) have an sRGB variant in .%s (writing UNORM)\n", container_name(container));
		}
		else if ((o.m_srgb == 0) && (container == cContainerASTC))
			warning_printf("-linear has no effect: .astc files have no color space label\n");
	}

	// ---- -libjpeg_method conflicts
	if (o.m_libjpeg_method != basist::libjpeg_decode_method::cAuto)
	{
		if (!basist::is_image_input_supported(basist::image_format::cJPEG, basist::jpeg_decoder::cLibJPEG))
			warning_printf("-libjpeg_method is ignored because libjpeg isn't compiled into this build\n");
		else if (o.m_jpeg_decoder == basist::jpeg_decoder::cWuffs)
			warning_printf("-libjpeg_method is ignored because -jpeg_decoder wuffs is selected\n");
	}

	// ---- -mip_renorm + explicit sRGB mip filtering on R/G/B
	if (o.m_mipmap && o.m_mip_renorm)
	{
		const int explicit_mask = (o.m_mip_srgb_channels >= 0) ? o.m_mip_srgb_channels : o.m_mip_srgb;
		if ((explicit_mask >= 0) && ((explicit_mask & 7) != 0))
			warning_printf("-mip_renorm (normal maps) with sRGB mip filtering on R/G/B applies sRGB gamma to normal XYZ channels; use -mip_linear (or -mip_srgb_channels a) instead\n");
	}

	// ---- Threading / logging conflicts
	if (o.m_max_threads_given && !o.m_multithreading && (o.m_max_threads > 1))
		warning_printf("-max_threads %u is ignored because -no_multithreading is set\n", o.m_max_threads);

	if (o.m_quiet && o.m_verbose_explicit && !o.m_debug)
		warning_printf("-verbose has no effect when -quiet is set (remove -quiet for timings, or use -debug for settings and pool logs)\n");
}

int run_cli(int argc, const char** argv)
{
	image_cli_options o;
	const int pstatus = parse_cli(argc, argv, o);
	if (pstatus < 0)
		return EXIT_SUCCESS;
	if (!pstatus)
		return EXIT_FAILURE;

	if (o.m_inputs.empty())
	{
		error_printf("No input files (list them on the command line, with -file, or in an @listfile)\n");
		return EXIT_FAILURE;
	}

	if (o.m_debug)
		enable_debug_printf(true);

	if (o.m_div4_replicate_given && o.m_div4_point_given)
	{
		error_printf("-ensure_divisible_by_4_replicate and -ensure_divisible_by_4_point can't be used together: give only one of them\n");
		return EXIT_FAILURE;
	}

	if ((o.m_mip_srgb_channels >= 0) && (o.m_mip_srgb >= 0) && (o.m_mip_srgb_channels != o.m_mip_srgb))
	{
		error_printf("-mip_srgb_channels conflicts with %s: give only one of them\n", o.m_mip_srgb ? "-mip_srgb (= rgb)" : "-mip_linear (= none)");
		return EXIT_FAILURE;
	}

	if (o.m_mip_opts_given && !o.m_mipmap)
		warning_printf("-mip_smallest, -mip_max_levels, -mip_srgb, -mip_linear, -mip_srgb_channels, -mip_renorm and -mip_filter have no effect without -mipmap\n");
	const bool libjpeg_method_already_warned = (o.m_libjpeg_method != basist::libjpeg_decode_method::cAuto) &&
		(!basist::is_image_input_supported(basist::image_format::cJPEG, basist::jpeg_decoder::cLibJPEG) || (o.m_jpeg_decoder == basist::jpeg_decoder::cWuffs));
	if (!o.m_info && !libjpeg_method_already_warned && (o.chain() || o.m_y_flip) && (o.m_libjpeg_method != basist::libjpeg_decode_method::cAuto) && !o.m_quiet)
		printf("Note: -libjpeg_method doesn't apply with -mipmap, -ensure_divisible_by_4_* or -y_flip: the whole image is decoded once\n");

	const image_container container = resolve_container(o);
	// -output_file's extension vs the container: the same messages as basisu_pack.
	if (o.m_output_file.size() && !o.m_info)
	{
		const std::string ext = string_get_extension(o.m_output_file);
		const image_container ext_c = parse_container(lower(ext.c_str()).c_str());
		// Checked first, so no "writing ... anyway" warning comes before this error.
		if ((container == cContainerASTC) && (ext_c != cContainerASTC))
		{
			error_printf("-output_file for the .astc container must end in .astc (it's the base name of the per-image files)\n");
			return EXIT_FAILURE;
		}
		if (o.m_container == cContainerInvalid)
		{
			if (ext.empty())
				warning_printf("-output_file \"%s\" has no extension; writing KTX2 data (use -container to pick another)\n", o.m_output_file.c_str());
			else if (ext_c == cContainerInvalid)
				warning_printf("-output_file extension \".%s\" isn't a texture container (.ktx2 .ktx .dds .astc); writing KTX2 data (use -container to pick another)\n", ext.c_str());
		}
		else if ((ext_c != cContainerInvalid) && (ext_c != o.m_container))
			warning_printf("-output_file extension \".%s\" doesn't match -container %s; writing %s data anyway\n", ext.c_str(), container_name(o.m_container), container_name(o.m_container));

		if (o.m_output_path.size())
			warning_printf("-output_path \"%s\" is ignored because -output_file is given; writing \"%s\" (put the directory in the -output_file path instead)\n",
				o.m_output_path.c_str(), o.m_output_file.c_str());
	}

	// Explicit -format: every one must fit the container (an error, as basisu_pack). Default (every format): the ones the container can't hold are left out.
	basisu::vector<uint32_t> formats;
	if (o.m_formats.size())
	{
		for (int fi : o.m_formats)
		{
			if (!container_holds(container, g_formats[fi].m_pack_fmt))
			{
				error_printf("%s can't be written to a .%s file (see -help formats for which formats each container holds)\n", g_formats[fi].m_pName, container_name(container));
				return EXIT_FAILURE;
			}
			formats.push_back((uint32_t)fi);
		}
	}
	else
	{
		for (uint32_t i = 0; i < NUM_FORMATS; i++)
			if (container_holds(container, g_formats[i].m_pack_fmt))
				formats.push_back(i);
	}

	if (o.m_output_file.size() && !o.m_info && ((o.m_inputs.size() != 1) || (formats.size() != 1)))
	{
		error_printf("-output_file names exactly one output file: use it with one input and one -format, or use -output_path\n");
		return EXIT_FAILURE;
	}

	if (o.m_output_path.size() && o.m_output_file.empty() && !o.m_info && !check_output_path_dir(o.m_output_path))
		return EXIT_FAILURE;

	warn_ignored_options(o, container, formats);

	// Threads (as basisu_unpack): every hardware thread up to -max_threads, or 1 with -no_multithreading. The tool installs the transcoder's
	// global job pool; the transcodes opt in with cDecodeFlagsAllowJobPool. Outputs are transcoded one after another (one opt-in transcode
	// per pool at a time).
	uint32_t threads = 1;
#if defined(__wasi__) && !BASISU_WASI_THREADS
	// Single threaded WASI build (as basisu_unpack): job_pool can't create threads.
	o.m_multithreading = false;
#endif
	if (!o.m_info && o.m_multithreading)
		threads = clamp<uint32_t>(get_num_hardware_threads(), 1, o.m_max_threads);
	std::unique_ptr<job_pool> pJob_pool;
	std::unique_ptr<transcoder_job_pool_adapter> pPool_adapter;
	std::unique_ptr<transcoder_job_pool_scope> pPool_scope;
	if (!o.m_info && (threads > 1))
	{
		pJob_pool.reset(new job_pool(threads));
		pPool_adapter.reset(new transcoder_job_pool_adapter(*pJob_pool));
		pPool_scope.reset(new transcoder_job_pool_scope(pPool_adapter.get()));
	}

	if (o.m_debug)
	{
		printf("Settings:\n  Container: %s%s\n", container_name(container), (o.m_container != cContainerInvalid) ? "" : (o.m_info ? " (default)" : " (default or -output_file's extension)"));
		printf("  Formats:");
		for (uint32_t f : formats)
			printf(" %s", g_formats[f].m_pName);
		printf("%s\n", o.m_formats.size() ? "" : " (every format the container holds)");
		printf("  Label: %s\n  JPEG decoder: %s\n  libjpeg method: %s\n  Decode flags: 0x%X\n  Swizzle (sources of R,G,B,A): %c%c%c%c\n  Y flip: %s\n  Via RGBA32: %s\n  Threads: %u\n", (o.m_srgb < 0) ? "the image's" : (o.m_srgb ? "sRGB" : "linear"),
			decoder_name(o.m_jpeg_decoder), libjpeg_method_name(o.m_libjpeg_method), o.m_decode_flags,
			"rgba01"[(o.m_swizzle[0] >= 0) ? o.m_swizzle[0] : 0], "rgba01"[(o.m_swizzle[1] >= 0) ? o.m_swizzle[1] : 1],
			"rgba01"[(o.m_swizzle[2] >= 0) ? o.m_swizzle[2] : 2], "rgba01"[(o.m_swizzle[3] >= 0) ? o.m_swizzle[3] : 3], o.m_y_flip ? "yes" : "no", o.m_via_rgba32 ? "yes" : "no", threads);
#if BASISU_SUPPORT_SSE
		printf("  SIMD: %s (encoder SSE 4.1: %u, transcoder: %s)%s\n", g_use_simd_if_available ? "allowed" : "disabled",
			(uint32_t)g_cpu_supports_sse41, basist::basisu_transcoder_get_simd_kind(), o.m_no_simd ? " (-no_simd)" : "");
#else
		printf("  SIMD: %s (transcoder: %s)%s\n", g_use_simd_if_available ? "allowed" : "disabled",
			basist::basisu_transcoder_get_simd_kind(), o.m_no_simd ? " (-no_simd)" : "");
#endif
		if (o.chain())
		{
			// The sRGB mask can depend on each image's label (then -info -mipmap prints it per image).
			const basist::image_mip_params mp_s = o.mip_params(basist::transcoder_texture_format::cTFRGBA32, 0, true);
			const basist::image_mip_params mp = o.mip_params(basist::transcoder_texture_format::cTFRGBA32, 0, false);
			const std::string mask = (mp_s.m_srgb_mask == mp.m_srgb_mask) ? string_format("%u", mp.m_srgb_mask) : string_format("%u if the image is sRGB, else %u", mp_s.m_srgb_mask, mp.m_srgb_mask);
			printf("  Mip chain: %s, smallest %u, max levels %u, sRGB mask %s, filter %s, fix-up %s, mip 0 divisible by 4: %s\n", o.m_mipmap ? "on" : "level 0 only",
				mp.m_smallest_dimension, mp.m_max_levels, mask.c_str(), (mp.m_filter == basist::image_mip_filter::cCR4) ? "cr4" : "box",
				(mp.m_fixup == basist::image_mip_fixup::cNormalizeXYZ) ? "renormalize" : "none",
				(o.m_div4 == basist::image_mip0_div4_mode::cReplicate) ? "replicate" : ((o.m_div4 == basist::image_mip0_div4_mode::cPointResample) ? "point" : "no"));
		}
	}

	// 1. Read and describe every input, and name every output, before anything is written.
	basisu::vector<planned_input> plan(o.m_inputs.size());
	uint32_t failed = 0;
	for (uint32_t i = 0; i < o.m_inputs.size(); i++)
	{
		planned_input& in = plan[i];
		in.m_filename = o.m_inputs[i];

		if (!format_from_extension(in.m_filename, in.m_fmt))
		{
			error_printf("%s: unsupported file extension (expected .jpg, .jpeg, .jfif, .png, .webp, .jxl, .qoi, .tga, .bmp or .gif)\n", in.m_filename.c_str());
			failed++;
			continue;
		}
		if (!basist::is_image_input_supported(in.m_fmt, o.m_jpeg_decoder))
		{
			error_printf("%s: %s input isn't compiled into this build\n", in.m_filename.c_str(), image_format_name(in.m_fmt));
			failed++;
			continue;
		}
		if (!read_file_to_vec(in.m_filename.c_str(), in.m_data))
		{
			error_printf("Failed reading file \"%s\"\n", in.m_filename.c_str());
			failed++;
			continue;
		}
		if (in.m_data.size() > UINT32_MAX)
		{
			error_printf("%s: file too large\n", in.m_filename.c_str());
			failed++;
			continue;
		}
		if (!basist::get_image_info(in.m_data.data(), (uint32_t)in.m_data.size(), in.m_fmt, in.m_info, o.m_jpeg_decoder))
		{
			const uint32_t max_dim = (in.m_fmt == basist::image_format::cJXL) ? (uint32_t)(BASISU_IMAGE_TRANSCODER_MAX_JXL_DIMENSION) : basist::BASISU_MAX_SUPPORTED_TEXTURE_DIMENSION;
			error_printf("%s: the %s decoder can't read this image (unsupported or invalid, or larger than %ux%u)\n", in.m_filename.c_str(),
				image_format_name(in.m_fmt), max_dim, max_dim);
			failed++;
			continue;
		}

		// -info with a chain: its levels (needs an initialized transcoder; arithmetic only, nothing is decoded).
		if (o.m_info)
		{
			print_info(in);
			if (o.chain() && !in.m_info.m_is_hdr)
			{
				basist::image_transcoder xc;
				if (xc.init(in.m_data.data(), (uint32_t)in.m_data.size(), in.m_fmt, o.m_jpeg_decoder))
					print_chain_info(o, xc);
			}
			basisu::uint8_vec().swap(in.m_data);
			continue;
		}

		// .astc with a mip chain writes one file per level: the overwrite guard (phase 2) needs the level count.
		uint32_t astc_levels = 1;
		if ((container == cContainerASTC) && o.m_mipmap && !in.m_info.m_is_hdr)
		{
			basist::image_transcoder xc;
			basist::image_mip_chain_info ci;
			if (!xc.init(in.m_data.data(), (uint32_t)in.m_data.size(), in.m_fmt, o.m_jpeg_decoder) ||
				!xc.get_mip_chain_info(o.mip_params(basist::transcoder_texture_format::cTFRGBA32, 0, xc.is_srgb()), ci))
			{
				error_printf("%s: the mip chain isn't available\n", in.m_filename.c_str());
				basisu::uint8_vec().swap(in.m_data);
				failed++;
				continue;
			}
			astc_levels = ci.m_total_levels;
		}

		// Only the info is kept until the writes (phase 3 reads the file again), so a long input list doesn't hold every file in memory.
		basisu::uint8_vec().swap(in.m_data);

		// HDR JPEG XL: every target is unsupported for now. Reported here, before anything is transcoded or written.
		if (in.m_info.m_is_hdr)
		{
			error_printf("%s: HDR JPEG XL isn't supported yet (only LDR JPEG XL images can be transcoded)\n", in.m_filename.c_str());
			failed++;
			continue;
		}

		// Level 0's size: with a divisible-by-4 option, rounded up to multiples of 4 (PVRTC1 needs it to be a power of 2).
		uint32_t w0 = in.m_info.m_width, h0 = in.m_info.m_height;
		if (o.m_div4 != basist::image_mip0_div4_mode::cNone)
		{
			w0 = (w0 + 3) & ~3U;
			h0 = (h0 + 3) & ~3U;
		}

		std::string drive, dir, base, ext;
		string_split_path(in.m_filename.c_str(), &drive, &dir, &base, &ext);
		const std::string out_dir = o.m_output_path.size() ? o.m_output_path : (drive + dir);

		bool input_failed = false;
		for (uint32_t f : formats)
		{
			const image_out_format& fo = g_formats[f];

			if (dds_output_format_is_pvrtc1(fo.m_pack_fmt) && (!is_pow2(w0) || !is_pow2(h0)))
			{
				if (o.m_formats.size())
				{
					error_printf("%s: %s needs power-of-2 dimensions (the image is %ux%u)\n", in.m_filename.c_str(), fo.m_pName, w0, h0);
					input_failed = true;
					break;
				}
				if (!o.m_quiet)
					printf("%s: skipping %s (needs power-of-2 dimensions, the image is %ux%u)\n", in.m_filename.c_str(), fo.m_pName, w0, h0);
				continue;
			}

			planned_output po;
			po.m_format = f;
			if (o.m_output_file.size())
			{
				po.m_filename = o.m_output_file;
				const std::string e = string_get_extension(o.m_output_file);
				po.m_base = e.size() ? o.m_output_file.substr(0, o.m_output_file.size() - e.size() - 1) : o.m_output_file;
				if (container == cContainerASTC)
					po.m_filename = po.m_base + ".astc";
			}
			else
			{
				string_combine_path(po.m_base, out_dir.c_str(), (base + "_" + lower(fo.m_pName)).c_str());
				po.m_filename = po.m_base + "." + container_name(container);
			}
			if (astc_levels > 1)
			{
				packed_texture t;
				t.m_levels = astc_levels;
				t.m_layers = t.m_faces = 1;
				for (uint32_t l = 0; l < astc_levels; l++)
					po.m_files.push_back(astc_file_name(po.m_base, t, 0, 0, l));
			}
			else
				po.m_files.push_back(po.m_filename);
			in.m_outputs.push_back(po);
		}

		if (input_failed)
		{
			in.m_outputs.clear();
			failed++;
			continue;
		}

		if (in.m_outputs.empty() && !o.m_quiet)
			printf("%s: no output format applies to this image\n", in.m_filename.c_str());

		in.m_ok = true;
	}

	if (o.m_info)
	{
		pPool_scope.reset();
		pPool_adapter.reset();
		pJob_pool.reset();
		if (o.m_debug)
			enable_debug_printf(false);
		if (failed)
			error_printf("%u of %u inputs failed\n", failed, o.m_inputs.size_u32());
		return failed ? EXIT_FAILURE : EXIT_SUCCESS;
	}

	// 2. The overwrite guard (as basisu_unpack): no output may be an input, and no two outputs may be the same file.
	{
		// The inputs plus the @listfiles: no output may overwrite any of them.
		basisu::vector<std::string> protected_files(o.m_inputs);
		for (const std::string& l : o.m_listfiles)
			protected_files.push_back(l);
		const file_registry inputs(protected_files);
		file_registry outputs;
		int owner = 0;
		for (planned_input& in : plan)
		{
			for (const planned_output& out : in.m_outputs)
			{
				for (const std::string& fn : out.m_files)
				{
					if (!check_output_not_input(fn, inputs, protected_files))
						return EXIT_FAILURE;
					if (outputs.find(fn) >= 0)
					{
						error_printf("Two outputs would be written to the same file \"%s\" (inputs with the same name? use separate -output_path runs)\n", fn.c_str());
						return EXIT_FAILURE;
					}
					outputs.add(fn, owner++);
				}
			}
		}
	}

	// 3. Transcode and write.
	for (planned_input& in : plan)
	{
		if (!in.m_ok || in.m_outputs.empty())
			continue;

		// The file is read again: it must still be the image phase 1 checked.
		basist::image_transcoder xc;
		const bool read_ok = read_file_to_vec(in.m_filename.c_str(), in.m_data) && (in.m_data.size() <= UINT32_MAX) &&
			xc.init(in.m_data.data(), (uint32_t)in.m_data.size(), in.m_fmt, o.m_jpeg_decoder) && xc.start_transcoding();
		if (!read_ok || (xc.get_width() != in.m_info.m_width) || (xc.get_height() != in.m_info.m_height) || xc.is_hdr())
		{
			if (read_ok)
				error_printf("%s: the file changed after it was checked (now %ux%u%s)\n", in.m_filename.c_str(), xc.get_width(), xc.get_height(), xc.is_hdr() ? ", HDR" : "");
			else
				error_printf("%s: reading the image again failed (did the file change?)\n", in.m_filename.c_str());
			failed++;
			xc.clear();
			basisu::uint8_vec().swap(in.m_data);
			continue;
		}
		in.m_info = xc.get_info();

		if (!o.m_quiet)
			print_info(in);

		// Premultiplied alpha is written as stored, but the container writers can't record it yet: their headers say straight alpha. Only
		// outputs that keep the image's alpha matter (a format with alpha, -swizzle's alpha the file's A), not opaque ones (e.g. BC1).
		// Low-priority TODO (owner: unlikely to be used): set KTX2 DFD KHR_DF_FLAG_ALPHA_PREMULTIPLIED (1, KTX2 spec 3.10.3) and DDS DX10
		// miscFlags2 & 7 = DDS_ALPHA_MODE_PREMULTIPLIED (2; the writer writes 0, unknown); see write_packed(). Until then, this warning.
		const bool alpha_kept = (((o.m_swizzle[3] < 0) ? 3 : o.m_swizzle[3]) == 3) && in.m_info.m_has_alpha;
		if (in.m_info.m_alpha_premultiplied && alpha_kept)
		{
			for (const planned_output& out : in.m_outputs)
			{
				if (basist::basis_transcoder_format_has_alpha(g_formats[out.m_format].m_tf))
				{
					warning_printf("%s: the alpha is premultiplied, but the output files can't record that yet (their headers say straight alpha)\n", in.m_filename.c_str());
					break;
				}
			}
		}

		// -mip_renorm means a normal map: warn if this image's outputs get an sRGB label (the default follows the image). Without -mipmap the
		// "no effect" warning covers it.
		if (o.m_mipmap && o.m_mip_renorm && o.label_srgb(xc.is_srgb()))
		{
			for (const planned_output& out : in.m_outputs)
			{
				if (output_has_srgb_label(true, g_formats[out.m_format].m_pack_fmt, container))
				{
					warning_printf("-mip_renorm (normal maps): %s's outputs are labeled sRGB; normal maps should use -linear\n", in.m_filename.c_str());
					break;
				}
			}
		}

		// -via_rgba32: decode the file to plain RGBA32 through the image API (identity swizzle, no flip: -swizzle and -y_flip apply once, below),
		// then transcode every output from those raw pixels (init_rgba32(), the file's sRGB flag carried over). The output must equal the direct path's.
		basist::image_transcoder raw_xc;
		basisu::uint8_vec raw_pixels;
		if (o.m_via_rgba32)
		{
			const uint64_t num_pixels = (uint64_t)in.m_info.m_width * in.m_info.m_height;
			uint32_t flags = 0;
			if (basist::basisu_transcoder_get_job_pool())
				flags |= basist::cDecodeFlagsAllowJobPool;
			if (((num_pixels * 4) > (uint64_t)SIZE_MAX) || !raw_pixels.try_resize((size_t)(num_pixels * 4)))
			{
				error_printf("%s: out of memory\n", in.m_filename.c_str());
				failed++;
				xc.clear();
				basisu::uint8_vec().swap(in.m_data);
				continue;
			}
			if (!xc.transcode_image_level(raw_pixels.data(), (uint32_t)num_pixels, basist::transcoder_texture_format::cTFRGBA32, flags, 0, 0,
					basist::cImageSwizzleDefault, basist::cImageSwizzleDefault, basist::cImageSwizzleDefault, basist::cImageSwizzleDefault, o.m_libjpeg_method, false) ||
				!raw_xc.init_rgba32(raw_pixels.data(), in.m_info.m_width, in.m_info.m_height, 0, in.m_info.m_is_srgb) || !raw_xc.start_transcoding())
			{
				error_printf("%s: decoding to RGBA32 (-via_rgba32) failed\n", in.m_filename.c_str());
				failed++;
				xc.clear();
				basisu::uint8_vec().swap(in.m_data);
				continue;
			}
			if (o.m_debug)
				printf("-via_rgba32: decoded %ux%u to RGBA32; raw alpha %s (the file reports %s)\n", in.m_info.m_width, in.m_info.m_height,
					raw_xc.get_has_alpha() ? "yes" : "no", xc.get_has_alpha() ? "yes" : "no");
		}

		// The first failure ends this input (a decode error fails every format the same way).
		for (const planned_output& out : in.m_outputs)
		{
			if (!write_one(o, in, out, container, o.m_via_rgba32 ? raw_xc : xc, xc))
			{
				failed++;
				break;
			}
		}

		raw_xc.clear();
		basisu::uint8_vec().swap(raw_pixels);
		xc.clear();
		basisu::uint8_vec().swap(in.m_data);
	}

	pPool_scope.reset();
	pPool_adapter.reset();
	pJob_pool.reset();

	if (o.m_debug)
		enable_debug_printf(false);

	if (failed)
	{
		error_printf("%u of %u inputs failed\n", failed, o.m_inputs.size_u32());
		return EXIT_FAILURE;
	}
	return EXIT_SUCCESS;
}

//-----------------------------------------------------------------------------------

// Pre-scan argv for -no_simd / -no_sse before basisu_encoder_init() (same as basisu_tool.cpp).
// Walks g_image_opts so option arguments (e.g. -file -no_simd) aren't mistaken for the flag, and stops at "--", -help, or -version.
static bool prescan_no_simd(int argc, const char** argv)
{
	for (int i = 1; i < argc; )
	{
		const char* pArg = argv[i];
		if ((strcmp(pArg, "--") == 0) || opt_match(pArg, "-help") || opt_match(pArg, "-help_all") || opt_match(pArg, "-help-all") || opt_match(pArg, "-h") || (strcmp(pArg, "-?") == 0) || opt_match(pArg, "-version"))
			break;
		if (opt_match(pArg, "-no_simd") || opt_match(pArg, "-no_sse"))
			return true;
		if (pArg[0] == '-')
		{
			uint32_t num_args = 0;
			bool found = false;
			for (const image_opt_def& def : g_image_opts)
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
	// The banner prints even with -quiet (as the other tools), and names the decoders compiled in.
	printf("Basis Universal Image Transcoder (basisu_image) v" BASISU_IMAGE_TOOL_VERSION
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
	const std::string jpeg_ver(basist::get_image_libjpeg_version()), jxl_ver(basist::get_image_libjxl_version());
	printf("Decoders: Wuffs (JPEG, PNG%s, QOI, TGA, BMP, GIF)%s%s\n",
#if BASISU_SUPPORT_WEBP
		", WebP",
#else
		"",
#endif
		jpeg_ver.size() ? (", " + jpeg_ver + " (JPEG)").c_str() : "", jxl_ver.size() ? (", " + jxl_ver + " (JPEG XL)").c_str() : "");

	// -no_simd (alias -no_sse) disables all optional SIMD code paths in both the encoder and the transcoder (see basisu_encoder_init()).
	const bool no_simd_flag = prescan_no_simd(argc, argv);
	basisu_encoder_init(false, false, !no_simd_flag);

	if (argc < 2)
	{
		print_usage_short();
		return EXIT_FAILURE;
	}

	return run_cli(argc, argv);
}

// Address sanitizer detection, for the startup note (same as the other tools).
#undef BASISU_IMAGE_USING_ASAN
#if !defined(__wasi__)
	#if defined(__has_feature)
		#if __has_feature(address_sanitizer)
			#define BASISU_IMAGE_USING_ASAN 1
		#endif
	#endif
	#if defined(__SANITIZE_ADDRESS__)	// gcc, MSVC /fsanitize=address
		#undef BASISU_IMAGE_USING_ASAN
		#define BASISU_IMAGE_USING_ASAN 1
	#endif
#endif
#ifndef BASISU_IMAGE_USING_ASAN
	#define BASISU_IMAGE_USING_ASAN 0
#endif

int main(int argc, const char** argv)
{
#ifdef _WIN32
	// Paths and messages are UTF-8 (basisu.manifest sets the process code page to UTF-8 on Windows 10 1903+).
	SetConsoleOutputCP(CP_UTF8);
#endif

	basisu_print_debug_build_banner(); // first line of Debug builds: "DEBUG build (assertions enabled)"
#if BASISU_IMAGE_USING_ASAN
	printf("Address sanitizer enabled\n");
#endif

	return main_internal(argc, argv);
}
