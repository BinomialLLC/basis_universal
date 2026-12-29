// basisu_unpack_devel.cpp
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
// basisu_unpack's devel commands (undocumented, like basisu_pack's; the rtenc_scripts interop/corpus suites use them): -reader_info,
// -reader_dump, -to_f32, -unpacker_info, -unpacker_dump, -out_to_f32, -golden_hashes.
#include "basisu_unpack_test.h"

//-----------------------------------------------------------------------------------
// Devel options (undocumented, like basisu_pack's; the rtenc_scripts interop/corpus suites use them; the real command line is in basisu_unpack_tool.cpp):
//   -reader_info <file>     print what texture_file_reader found: the description, key/values, metadata lists (-verbose: every image's),
//                           warnings, and with -debug the raw structure (offsets, header fields, padding)
//   -reader_fuzz <seed> <iterations> [file ...]   mutate the files (or the self-test's in-memory corpus) and parse/decode every mutant
//   -reader_fuzz_kv <seed> <iterations> [file ...]   the same, key/value / metadata flood mutations only (KTX1, KTX2 and PVR files)
//   -max_kvd_bytes <n>      key/value data (KTX1/KTX2 key/values, PVR metadata) larger than n bytes is skipped (default 131072, plan section 28)
//   -dump_kvd               with -reader_info / -reader_dump: write each key/value's raw value to <base>_key<N>.txt in -output_path

void print_metadata_list(const metadata_list& list, const char* pIndent)
{
	for (uint32_t i = 0; i < list.get_count(); i++)
	{
		const metadata_type t = list.get_type(i);
		printf("%s%s (%s) = %s\n", pIndent, escape_text(list.get_name(i)).c_str(), (t == metadata_type::cString) ? "string" : ((t == metadata_type::cFloat) ? "float" : "integer"),
			escape_text(list.format_value(i)).c_str());
	}
}

// The color info lines of -reader_info / -unpacker_info.
void print_color_info(const texture_color_info& c, texture_container container)
{
	if (c.m_has_dfd)
		printf("DFD: colorModel %u, colorPrimaries %u, transferFunction %u, flags %u\n", c.m_dfd_color_model, c.m_dfd_color_primaries, c.m_dfd_transfer_function, c.m_dfd_flags);
	if (c.m_dds_alpha_mode >= 0)
		printf("DDS alpha mode: %d\n", c.m_dds_alpha_mode);
	if (container == texture_container::cPVR)
		printf("PVR colorSpace: %u\n", c.m_pvr_color_space);
	if (c.m_has_map_range)
		printf("KTXmapRange: scale %.9g, offset %.9g\n", c.m_map_range_scale, c.m_map_range_offset);
	if (c.m_has_ldr_upconversion)
		printf("LDR upconversion: multiplier %g, sRGB to linear %s\n", c.m_ldr_upconversion_multiplier, yes_no(c.m_ldr_upconversion_srgb_to_linear));
	if (c.m_has_deblock_filter_id)
		printf("DeblockFilterID: present\n");
	if (c.m_orientation.size())
		printf("Orientation: %s\n", escape_text(c.m_orientation).c_str());
	if (c.m_swizzle.size())
		printf("Swizzle: %s\n", escape_text(c.m_swizzle).c_str());
}

void print_reader_info(texture_file_reader& r, const reader_cli_options& o)
{
	const texture_file_info& info = r.get_info();
	printf("Container: %s\n", get_texture_container_name(info.m_container));
	printf("Format: %s\n", info.m_format_name.c_str());
	printf("Size: %ux%u, levels %u, layers %u%s, faces %u%s\n", info.m_width, info.m_height, info.m_levels, info.m_layers, info.m_is_array ? " (array)" : "",
		info.m_faces, info.m_is_cubemap ? " (cubemap)" : "");
	printf("sRGB label: %s%s, premultiplied: %s", yes_no(info.m_srgb), info.m_srgb_is_guess ? " (a guess: the container can't say)" : "", yes_no(info.m_premultiplied));
	if (unpack_format_is_astc(info.m_format))
		printf(", ASTC profile: %s", (info.m_astc_hdr < 0) ? "unknown (block scan)" : (info.m_astc_hdr ? "HDR" : "LDR"));
	if (info.m_big_endian)
		printf(", big-endian");
	if (info.m_supercompression)
		printf(", supercompression %u (%s)", info.m_supercompression, (info.m_supercompression == 2) ? "Zstandard" : "ZLIB");
	printf("\n");

	print_color_info(info.m_color, info.m_container);
	print_key_values(r);

	printf("Metadata (%u items):\n", r.get_metadata().get_count());
	print_metadata_list(r.get_metadata(), "  ");

	if (o.m_verbose)
	{
		for (uint32_t i = 0; i < r.get_num_images(); i++)
		{
			const texture_file_image im = r.get_image(i);
			printf("image layer %u face %u level %u: %ux%u\n", im.m_layer, im.m_face, im.m_level, im.m_width, im.m_height);
			print_metadata_list(r.get_image_metadata(im.m_layer, im.m_face, im.m_level), "  ");
		}
	}

	if (o.m_debug)
	{
		printf("Structure (%u entries):\n", r.get_structure().size_u32());
		for (const texture_file_struct_note& n : r.get_structure())
			printf("  [%llu, +%llu] %s%s%s\n", (unsigned long long)n.m_offset, (unsigned long long)n.m_size, escape_text(n.m_what).c_str(), n.m_detail.size() ? ": " : "",
				escape_text(n.m_detail).c_str());
	}
}

// Decodes one image of a reader (unpack_file_image(): the texture-wide ASTC profile). astc_srgb: -1 = the file's sRGB label.
bool reader_decode_image(texture_file_reader& r, uint32_t index, unpacked_image& img, std::string& err, int astc_srgb)
{
	unpack_decode_options opts;
	opts.m_astc_srgb = (astc_srgb >= 0) ? (astc_srgb != 0) : r.get_info().m_srgb;
	return unpack_file_image(r, index, opts, img, err);
}

bool reader_load(const char* pFilename, texture_file_reader& r, const reader_cli_options& o)
{
	uint8_vec data;
	if (!read_file_to_vec(pFilename, data))
	{
		error_printf("Failed reading \"%s\"\n", pFilename);
		return false;
	}
	std::string err;
	texture_file_params params;
	params.m_max_key_value_bytes = o.m_max_kvd_bytes;
	params.m_etcpak_dds_format = o.m_etcpak_dds_format;
	const bool ok = r.init(std::move(data), params, err);
	print_workaround_warnings(r);
	if (!ok)
	{
		// Every early failure return prints the other warnings (one may explain the failure); on success the commands print them.
		print_other_warnings(r);
		error_printf("\"%s\": %s\n", pFilename, err.c_str());
		return false;
	}
	return true;
}

// The output base path for a file: -output_path + the file's base name.
std::string reader_out_base(const char* pFilename, const reader_cli_options& o)
{
	std::string base;
	string_split_path(pFilename, nullptr, nullptr, &base, nullptr);
	if (o.m_output_path.size())
		string_combine_path(base, o.m_output_path.c_str(), base.c_str());
	return base;
}

bool reader_info_cmd(const char* pFilename, const reader_cli_options& o)
{
	texture_file_reader r;
	if (!reader_load(pFilename, r, o))
		return false;
	if (!o.m_quiet)
	{
		printf("File: \"%s\"\n", pFilename);
		print_reader_info(r, o);
	}
	// Warnings print even with -quiet (-quiet hides status output only).
	print_other_warnings(r);
	return !o.m_dump_kvd || dump_key_values(r, reader_out_base(pFilename, o), o.m_quiet);
}

// Interop devel options (rtenc_scripts/unpack_compare.py reads their output):
//   -reader_dump <file>     every image decoded (texture_file_reader + unpack_image_data(), no transcoder) as raw float RGBA into -output_path:
//                           <base>_level_L_face_F_layer_NNNN.f32 ("F32I", u32 width, u32 height, then width * height * 4 little-endian floats;
//                           cLDR8 values are v/255, cUNorm16 v/65535, float as decoded)
//   -to_f32 <in> <out.f32>  a reference image (.exr, .hdr, .png, .jpg, .tga, .qoi via basisu's loaders) as the same .f32

bool write_f32_image(const std::string& fn, const unpacked_image& img)
{
	uint8_vec out;
	out.reserve(12 + (size_t)img.m_width * img.m_height * 16);
	const uint32_t hdr[3] = { 0x49323346, img.m_width, img.m_height };	// "F32I"
	out.append(reinterpret_cast<const uint8_t*>(hdr), sizeof(hdr));
	for (uint32_t y = 0; y < img.m_height; y++)
		for (uint32_t x = 0; x < img.m_width; x++)
		{
			const vec4F p = img.get_pixel_float(x, y);
			out.append(reinterpret_cast<const uint8_t*>(&p[0]), 16);
		}
	return write_vec_to_file(fn.c_str(), out);
}

bool reader_dump_cmd(const char* pFilename, const reader_cli_options& o)
{
	texture_file_reader r;
	if (!reader_load(pFilename, r, o))
		return false;
	const std::string base = reader_out_base(pFilename, o);
	std::string err;
	int astc_hdr = 0;
	if (!r.get_astc_profile(astc_hdr, err))
	{
		print_other_warnings(r);
		error_printf("\"%s\": %s\n", pFilename, err.c_str());
		return false;
	}
	for (uint32_t i = 0; i < r.get_num_images(); i++)
	{
		const texture_file_image im = r.get_image(i);
		unpacked_image img;
		if (!reader_decode_image(r, i, img, err, o.m_astc_srgb))
		{
			print_other_warnings(r);
			error_printf("\"%s\" layer %u face %u level %u: %s\n", pFilename, im.m_layer, im.m_face, im.m_level, err.c_str());
			return false;
		}
		const std::string fn = string_format("%s_level_%u_face_%u_layer_%04u.f32", base.c_str(), im.m_level, im.m_face, im.m_layer);
		if (!write_f32_image(fn, img))
		{
			print_other_warnings(r);
			error_printf("Failed writing \"%s\"\n", fn.c_str());
			return false;
		}
		if (img.m_num_invalid_blocks)
			warning_printf("%s: %u invalid blocks\n", fn.c_str(), img.m_num_invalid_blocks);
	}
	print_other_warnings(r);
	if (o.m_quiet)
		return true;
	printf("%s: %s, %u images (ASTC profile %s)\n", pFilename, r.get_info().m_format_name.c_str(), r.get_num_images(),
		unpack_format_is_astc(r.get_info().m_format) ? (astc_hdr ? "HDR" : "LDR") : "n/a");
	return true;
}

bool to_f32_cmd(const char* pIn, const char* pOut)
{
	imagef img;
	const std::string ext = string_get_extension(pIn);
	bool ok;
	if (strcasecmp(ext.c_str(), "exr") == 0)
	{
		int n = 0;
		ok = read_exr(pIn, img, n);
	}
	else if (strcasecmp(ext.c_str(), "hdr") == 0)
		ok = load_image_hdr(pIn, img, false);
	else
	{
		image l;
		ok = load_image(pIn, l);
		if (ok)
		{
			img.resize(l.get_width(), l.get_height());
			for (uint32_t y = 0; y < l.get_height(); y++)
				for (uint32_t x = 0; x < l.get_width(); x++)
					for (uint32_t c = 0; c < 4; c++)
						img(x, y)[c] = l(x, y)[c] / 255.0f;
		}
	}
	if (!ok)
	{
		error_printf("Failed loading \"%s\"\n", pIn);
		return false;
	}
	unpacked_image u;
	u.alloc(unpacked_kind::cFloat, img.get_width(), img.get_height());
	u.m_float = img;
	return write_f32_image(pOut, u);
}

//-----------------------------------------------------------------------------------
// texture_unpacker devel options (undocumented):
//   -unpacker_info <file>    texture_unpacker's description: route, format, structure (per layer when the layers differ), hints, color info,
//                            key/values, metadata (-verbose: every image's size and metadata), warnings; -debug adds the routing notes and the
//                            reader's raw structure
//   -unpacker_dump <file>    every image through texture_unpacker, as .f32 into -output_path (the -reader_dump format and names)
//   -unpacker_fuzz <seed> <iterations> [file ...]   -reader_fuzz's mutations, parsed and decoded through texture_unpacker (the default corpus
//                            adds in-memory .basis and .ktx2 files made with basis_compressor)
// Decode options for these: -no_transcoder, -transcode_no_deblocking (-transcode_disable_deblocking), -transcode_force_deblocking,
// -higher_quality_transcoding, -etc1s_hq_chroma_filtering / -no_etc1s_hq_chroma_filtering, -no_map_range, -astc_srgb / -astc_linear,
// -astc_hdr / -astc_ldr, -max_kvd_bytes <n>, -max_threads <n> (> 1: the global transcoder job pool is installed and cDecodeFlagsAllowJobPool
// passed, and unpack_all() decodes reader images in parallel), -no_multithreading (the real command line's thread options).
// -quiet / -no_status_output (all commands): no banner, info or status lines; errors (stderr) and every warning (stdout, through
// warning_printf(), the workaround warnings included) still print.

unpack_params make_unpack_params(const reader_cli_options& o)
{
	unpack_params p;
	p.m_use_transcoder = !o.m_no_transcoder;
	p.m_astc_srgb_profile = o.m_astc_srgb;
	p.m_astc_hdr = o.m_astc_hdr;
	p.m_decode_flags = o.m_decode_flags | ((o.m_max_threads > 1) ? (uint32_t)basist::cDecodeFlagsAllowJobPool : 0u);
	p.m_transcode_channel0 = o.m_transcode_channel0;
	p.m_transcode_channel1 = o.m_transcode_channel1;
	p.m_apply_map_range = !o.m_no_map_range;
	p.m_max_threads = o.m_max_threads;
	p.m_max_key_value_bytes = o.m_max_kvd_bytes;
	p.m_etcpak_dds_format = o.m_etcpak_dds_format;
	return p;
}

void print_unpacker_notes(const texture_unpacker& u)
{
	for (const std::string& n : u.get_notes())
		printf("Note: %s\n", escape_text(n).c_str());
}

bool unpacker_load(const char* pFilename, texture_unpacker& u, const reader_cli_options& o)
{
	uint8_vec data;
	if (!read_file_to_vec(pFilename, data))
	{
		error_printf("Failed reading \"%s\"\n", pFilename);
		return false;
	}
	std::string err;
	const bool ok = u.init(std::move(data), make_unpack_params(o), err);
	print_workaround_warnings(u);
	if (!ok)
	{
		if (o.m_debug)
			print_unpacker_notes(u);
		print_other_warnings(u);
		error_printf("\"%s\": %s\n", pFilename, err.c_str());
		return false;
	}
	return true;
}

const char* unpacked_kind_name(unpacked_kind k)
{
	return (k == unpacked_kind::cLDR8) ? "LDR8" : ((k == unpacked_kind::cUNorm16) ? "UNORM16" : "float");
}

void print_unpacker_info(texture_unpacker& u, const reader_cli_options& o)
{
	const texture_unpack_info& info = u.get_info();
	printf("Container: %s\n", get_texture_container_name(info.m_container));
	printf("Route: %s%s\n", get_unpack_route_name(info.m_route), info.m_used_transcoder ? " (transcoder)" : "");
	printf("Format: %s", info.m_format_name.c_str());
	if (info.m_format != unpack_format::cInvalid)
		printf(" [%s]", (info.m_format == unpack_format::cUncompressed) ? info.m_layout.m_pName : get_unpack_format_name(info.m_format));
	if (info.m_has_basis_tex_format)
		printf(", Basis tex format %s%s", basist::basis_get_tex_format_name(info.m_basis_tex_format), info.m_basis_family ? " (Basis family)" : "");
	printf("\n");
	uint32_t c1, c2, c3;
	u.get_native_format_code(c1, c2, c3);
	printf("Native format: kind %u, code %u (0x%X), code2 %u, code3 %u\n", (uint32_t)u.get_native_format_kind(), c1, c1, c2, c3);
	printf("Size: %ux%u, levels %u, layers %u%s, faces %u%s%s%s\n", info.m_width, info.m_height, info.m_levels, info.m_layers, info.m_is_array ? " (array)" : "",
		info.m_faces, info.m_is_cubemap ? " (cubemap)" : "", info.m_is_video ? " (video)" : "", info.m_uniform ? "" : ", layers differ");
	if (!info.m_uniform)
	{
		for (uint32_t layer = 0; layer < u.get_num_layers(); layer++)
		{
			uint32_t w = 0, h = 0;
			u.get_image_size(layer, 0, w, h);
			printf("  layer %u: %ux%u, %u levels\n", layer, w, h, u.get_num_levels(layer));
		}
	}
	if (info.m_is_video)
		printf("Video: %u us per frame\n", info.m_us_per_frame);
	printf("sRGB label: %s%s, premultiplied: %s, HDR: %s, alpha: %s, Y flipped: %s", yes_no(info.m_srgb), info.m_srgb_is_guess ? " (a guess)" : "",
		yes_no(info.m_premultiplied), yes_no(info.m_hdr), yes_no(info.m_alpha), yes_no(info.m_y_flipped));
	if (info.m_astc_hdr >= 0)
		printf(", ASTC profile: %s%s, %llu invalid blocks", info.m_astc_hdr ? "HDR" : "LDR", info.m_astc_hdr ? "" : (info.m_astc_srgb ? " sRGB8" : " linear"),
			(unsigned long long)info.m_astc_invalid_blocks);
	printf("\n");
	if (info.m_used_transcoder)
		printf("Decode flags: 0x%X\n", info.m_decode_flags);
	print_color_info(info.m_color, info.m_container);
	print_key_values(u);

	printf("Metadata (%u items):\n", u.get_metadata().get_count());
	print_metadata_list(u.get_metadata(), "  ");

	if (o.m_verbose)
	{
		for (uint32_t i = 0; i < u.get_num_images(); i++)
		{
			uint32_t layer, face, level, w = 0, h = 0;
			u.get_image_coords(i, layer, face, level);
			u.get_image_size(layer, level, w, h);
			printf("image layer %u face %u level %u: %ux%u\n", layer, face, level, w, h);
			print_metadata_list(u.get_image_metadata(layer, face, level), "  ");
		}
	}

	if (o.m_debug)
	{
		print_unpacker_notes(u);
		if (u.get_reader())
		{
			printf("Structure (%u entries):\n", u.get_reader()->get_structure().size_u32());
			for (const texture_file_struct_note& n : u.get_reader()->get_structure())
				printf("  [%llu, +%llu] %s%s%s\n", (unsigned long long)n.m_offset, (unsigned long long)n.m_size, escape_text(n.m_what).c_str(), n.m_detail.size() ? ": " : "",
					escape_text(n.m_detail).c_str());
		}
	}
}

bool unpacker_info_cmd(const char* pFilename, const reader_cli_options& o)
{
	texture_unpacker u;
	if (!unpacker_load(pFilename, u, o))
		return false;
	if (!o.m_quiet)
	{
		printf("File: \"%s\"\n", pFilename);
		print_unpacker_info(u, o);
	}
	// Warnings print even with -quiet (-quiet hides status output only).
	print_other_warnings(u);
	return !o.m_dump_kvd || dump_key_values(u, reader_out_base(pFilename, o), o.m_quiet);
}

// -unpacker_dump: every image through texture_unpacker, as .f32 into -output_path (the -reader_dump format and names).
bool unpacker_dump_cmd(const char* pFilename, const reader_cli_options& o)
{
	texture_unpacker u;
	if (!unpacker_load(pFilename, u, o))
		return false;
	const std::string base = reader_out_base(pFilename, o);
	if (o.m_dump_kvd && !dump_key_values(u, base, o.m_quiet))
	{
		print_other_warnings(u);
		return false;
	}
	interval_timer tm;
	tm.start();
	basisu::vector<unpacked_subresource> images;
	std::string err;
	if (!u.unpack_all(images, err))
	{
		if (o.m_debug)
			print_unpacker_notes(u);
		print_other_warnings(u);
		error_printf("\"%s\": %s\n", pFilename, err.c_str());
		return false;
	}
	const double decode_secs = tm.get_elapsed_secs();

	uint32_t num_files = 0, invalid = 0;
	for (const unpacked_subresource& s : images)
	{
		invalid += s.m_image.m_num_invalid_blocks;
		const std::string fn = string_format("%s_level_%u_face_%u_layer_%04u.f32", base.c_str(), s.m_level, s.m_face, s.m_layer);
		if (!write_f32_image(fn, s.m_image))
		{
			print_other_warnings(u);
			error_printf("Failed writing \"%s\"\n", fn.c_str());
			return false;
		}
		num_files++;
		if (o.m_verbose)
			printf("  wrote \"%s\" (%ux%u %s)\n", fn.c_str(), s.m_image.m_width, s.m_image.m_height, unpacked_kind_name(s.m_image.m_kind));
	}
	if (o.m_debug)
	{
		print_unpacker_notes(u);
		printf("Decoded %u images in %.3f secs\n", images.size_u32(), decode_secs);
	}
	// Warnings print even with -quiet (-quiet hides status output only).
	print_other_warnings(u);
	if (invalid)
		warning_printf("%u invalid blocks (decoded with the invalid-block policy)\n", invalid);
	if (o.m_quiet)
		return true;
	const texture_unpack_info& info = u.get_info();
	printf("%s: %s %ux%u, %u levels, %u layers, %u faces, %s -> %u files\n", pFilename, info.m_format_name.c_str(), info.m_width, info.m_height, info.m_levels,
		info.m_layers, info.m_faces, get_unpack_route_name(info.m_route), num_files);
	return true;
}

// -out_to_f32 <in> <out.f32> (devel, undocumented): one of this tool's outputs (.png 8/16-bit 1-4 channels via the self test's PNG parser, .exr
// via TinyEXR, .qoi via basisu's loader) as the -reader_dump .f32 format, with the exact sample values: the rtenc_scripts suites compare the
// real command line's outputs with -unpacker_dump this way. Gray replicates to RGB; a missing alpha is 1.
bool out_to_f32_cmd(const char* pIn, const char* pOut)
{
	const std::string ext = string_get_extension(pIn);
	unpacked_image u;
	if (strcasecmp(ext.c_str(), "png") == 0)
	{
		uint8_vec f;
		uint32_t w = 0, h = 0, chans = 0, bits = 0;
		basisu::vector<uint16_t> samples;
		std::string err;
		if (!read_file_to_vec(pIn, f) || !test_read_png(f, w, h, chans, bits, samples, err))
		{
			error_printf("Failed reading PNG \"%s\" %s\n", pIn, err.c_str());
			return false;
		}
		u.alloc(unpacked_kind::cFloat, w, h);
		// v / max, as unpacked_image::get_pixel_float() (the -reader_dump values) computes it.
		const float mx = (bits == 16) ? 65535.0f : 255.0f;
		for (uint32_t y = 0; y < h; y++)
			for (uint32_t x = 0; x < w; x++)
			{
				const uint16_t* p = &samples[((size_t)y * w + x) * chans];
				vec4F& d = u.m_float(x, y);
				if (chans <= 2)
					d.set(p[0] / mx, p[0] / mx, p[0] / mx, (chans == 2) ? p[1] / mx : 1.0f);
				else
					d.set(p[0] / mx, p[1] / mx, p[2] / mx, (chans == 4) ? p[3] / mx : 1.0f);
			}
	}
	else if (strcasecmp(ext.c_str(), "exr") == 0)
	{
		imagef img;
		int n = 0;
		if (!read_exr(pIn, img, n))
		{
			error_printf("Failed reading EXR \"%s\"\n", pIn);
			return false;
		}
		u.alloc(unpacked_kind::cFloat, img.get_width(), img.get_height());
		u.m_float = img;
		if (n < 4)
			for (uint32_t y = 0; y < img.get_height(); y++)
				for (uint32_t x = 0; x < img.get_width(); x++)
					u.m_float(x, y)[3] = 1.0f;
	}
	else
		return to_f32_cmd(pIn, pOut);
	return write_f32_image(pOut, u);
}

// -golden_hashes (devel, undocumented): prints the -test golden-hash table (basisu_unpack_test_golden.cpp) to stdout as C++ source, exactly
// as it goes in the file (after the banner line), and each case's mode counts and problems to stderr. Refresh the table deliberately with
// it, after checking that every changed hash is an intended decoder change. Fails if a mode minimum or a per-block check fails.
bool golden_hashes_cmd()
{
	basisu::vector<golden_result> results;
	compute_golden_hashes(results);
	print_golden_table(results);
	fflush(stdout);
	bool ok = true;
	for (const golden_result& r : results)
	{
		const bool case_ok = r.m_block_sum_ok && !r.m_region_mismatch && r.m_coverage_fail.empty();
		if (r.m_coverage.size() || !case_ok)
			fprintf(stderr, "%s: %s%s%s%s\n", r.m_name.c_str(), r.m_coverage.c_str(),
				r.m_coverage_fail.size() ? (" (BELOW THE MINIMUM: " + r.m_coverage_fail + ")").c_str() : "",
				r.m_block_sum_ok ? "" : " (PER-BLOCK STATUSES DON'T MATCH THE INVALID COUNT)",
				r.m_region_mismatch ? string_format(" (%u BLOCKS DIFFER FROM THEIR IMAGE REGION)", r.m_region_mismatch).c_str() : "");
		ok = ok && case_ok;
	}
	return ok;
}
