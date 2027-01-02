// File: at_ktx2bc.cpp - basisu_api_test: group ktx2bc, standard BC1-5/BC7/BC6H KTX2 files (ktx2_transcoder, basisu_ktx2_bc_transcoder.inl).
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
// The test files aren't in the repo (licensing): they're the KTX-Software-written set in a separate folder (see its MANIFEST.md), given with
// --ktx2-files <dir> or the BASISU_KTX2_TEST_FILES environment variable. Without it, the 5 synthetic in-memory ktx2bc/bc6h_thread/* cases still
// run and the file-based checks make one skipped ktx2bc/files case.
//
// Every <name>.ktx2 with a <name>.dds twin (the same BC block payload) must transcode exactly like dds_transcoder does with the twin: the same
// supported targets, and byte-identical output for every target, level, layer and face at the default pitch/rows. Exceptions, by design:
// - BC1_RGB vkFormats (131/132): index 3 of a 3-color block is opaque black (the DDS twin decodes it as transparent black). RGBA32 must equal
//   the DDS RGBA32 output with alpha forced to 255; the BC1 straight copy must equal the DDS one; other targets must succeed (has_alpha differs,
//   so the encoders legitimately take other paths).
// - PVRTC1 RGBA for formats without alpha (BC1_RGB, BC4, BC5): ktx2_transcoder encodes PVRTC1 RGB, so it's compared with the DDS PVRTC1 RGB output.
// - BC6H (HDR, bc6h/): the same comparison over the HDR targets (BC6H, ASTC HDR 4x4, RGB/RGBA_HALF, RGB_9E5), plus independent checks on
//   level 0: RGBA_HALF == RGB_HALF with A = 1.0 (0x3C00), and RGB_9E5 == astc_helpers::pack_rgb9e5() of the RGB_HALF texels.
// Files in negative/ (BC4/BC5 SNORM) and BC6H SFLOAT files (bc6h/*sfloat*) must be rejected by init().
// --quick: level 0 / layer 0 / face 0 of every file; --full: every image. Plus misuse cases on one file.
#include "api_test.h"
#include "../transcoder/basisu_transcoder_internal.h"
#include "../encoder/basisu_tex_pack_containers.h"
#include "../encoder/basisu_bc7e_scalar.h"
#include <algorithm>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#if (!defined(BASISD_SUPPORT_UASTC_HDR) || BASISD_SUPPORT_UASTC_HDR) && (!defined(BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC) || BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC)
#include "../transcoder/basisu_astc_hdr_core.h"
#include <array>
#include <chrono>
#include <thread>
#endif
#ifdef _WIN32
#include <io.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

namespace at
{
	static const transcoder_texture_format RGBA32 = transcoder_texture_format::cTFRGBA32;

	// (No <filesystem>/<fstream>: with MSVC their exception classes would differ between this file and the test's _HAS_EXCEPTIONS=0 transcoder/C API
	// files, LNK warning C4743. Paths use '/'; Windows accepts it.)
	static bool read_whole_file(const std::string& path, bytes& out)
	{
		FILE* pFile = nullptr;
#ifdef _MSC_VER
		if (fopen_s(&pFile, path.c_str(), "rb") != 0)
			pFile = nullptr;
#else
		pFile = fopen(path.c_str(), "rb");
#endif
		if (!pFile)
			return false;
		bool ok = false;
		if (fseek(pFile, 0, SEEK_END) == 0)
		{
			const long n = ftell(pFile);
			if ((n > 0) && (fseek(pFile, 0, SEEK_SET) == 0))
			{
				out.resize((size_t)n);
				ok = (fread(out.data(), 1, (size_t)n, pFile) == (size_t)n);
			}
		}
		fclose(pFile);
		return ok;
	}

	// path with its extension (after the last '.' of the file name) replaced by new_ext ("" removes it).
	static std::string replace_extension(const std::string& path, const char* pNew_ext)
	{
		const size_t dot = path.rfind('.'), slash = path.find_last_of("/\\");
		const std::string base = ((dot == std::string::npos) || ((slash != std::string::npos) && (dot < slash))) ? path : path.substr(0, dot);
		return base + pNew_ext;
	}

	static std::string file_name(const std::string& path)
	{
		const size_t slash = path.find_last_of("/\\");
		return (slash == std::string::npos) ? path : path.substr(slash + 1);
	}

	static bool is_directory(const std::string& path)
	{
#ifdef _WIN32
		_finddata_t fd;
		const intptr_t h = _findfirst((path + "/*").c_str(), &fd);
		if (h == -1)
			return false;
		_findclose(h);
		return true;
#else
		struct stat st;
		return (stat(path.c_str(), &st) == 0) && S_ISDIR(st.st_mode);
#endif
	}

	// Appends the paths (relative to dir, '/' separated) of every .ktx2 file under dir/rel, recursively.
	void list_ktx2_files(const std::string& dir, const std::string& rel, std::vector<std::string>& out)
	{
		const std::string here = rel.size() ? (dir + "/" + rel) : dir;
		std::vector<std::pair<std::string, bool>> entries;	// name, is directory
#ifdef _WIN32
		_finddata_t fd;
		const intptr_t h = _findfirst((here + "/*").c_str(), &fd);
		if (h == -1)
			return;
		do
			entries.push_back(std::make_pair(std::string(fd.name), (fd.attrib & _A_SUBDIR) != 0));
		while (_findnext(h, &fd) == 0);
		_findclose(h);
#else
		DIR* pDir = opendir(here.c_str());
		if (!pDir)
			return;
		while (const dirent* pEnt = readdir(pDir))
			entries.push_back(std::make_pair(std::string(pEnt->d_name), is_directory(here + "/" + pEnt->d_name)));
		closedir(pDir);
#endif
		for (const auto& e : entries)
		{
			if ((e.first == ".") || (e.first == ".."))
				continue;
			const std::string r = rel.size() ? (rel + "/" + e.first) : e.first;
			if (e.second)
				list_ktx2_files(dir, r, out);
			else if ((e.first.size() > 5) && (e.first.compare(e.first.size() - 5, 5, ".ktx2") == 0))
				out.push_back(r);
		}
	}

	std::string ktx2_files_dir()
	{
		if (g_opts.m_ktx2_files.size())
			return g_opts.m_ktx2_files;
#ifdef _MSC_VER
		// MSVC deprecates getenv() (C4996, an error with /sdl).
		char* pEnv = nullptr;
		size_t len = 0;
		std::string result;
		if ((_dupenv_s(&pEnv, &len, "BASISU_KTX2_TEST_FILES") == 0) && (pEnv))
			result = pEnv;
		free(pEnv);
		return result;
#else
		const char* pEnv = getenv("BASISU_KTX2_TEST_FILES");
		return pEnv ? pEnv : "";
#endif
	}

	static bool is_bc1_rgb_vk(uint32_t vk) { return (vk == 131) || (vk == 132); }

	// One transcode of level/layer/face into a fresh buffer of the target's exact size (KTX2 or DDS). Returns the API's result.
	static bool xcode_ktx2(basist::ktx2_transcoder& k, uint32_t level, uint32_t layer, uint32_t face, transcoder_texture_format fmt, uint32_t w, uint32_t h, bytes& out, uint8_t fill, uint32_t flags = 0)
	{
		const uint32_t units = out_units(fmt, w, h);
		guarded g;
		g.init((size_t)units * unit_bytes(fmt), fill);
		const bool ok = k.transcode_image_level(level, layer, face, g.data(), units, fmt, flags);
		if (!g.guard_ok())
			case_fail("ktx2_transcoder wrote past the end of the %s output", fmt_name(fmt));
		out = g.payload();
		return ok;
	}

	static bool xcode_dds(basist::dds_transcoder& d, uint32_t level, uint32_t layer, uint32_t face, transcoder_texture_format fmt, uint32_t w, uint32_t h, bytes& out, uint8_t fill, uint32_t flags = 0)
	{
		const uint32_t units = out_units(fmt, w, h);
		guarded g;
		g.init((size_t)units * unit_bytes(fmt), fill);
		const bool ok = d.transcode_image_level(level, layer, face, g.data(), units, fmt, flags);
		if (!g.guard_ok())
			case_fail("dds_transcoder wrote past the end of the %s output", fmt_name(fmt));
		out = g.payload();
		return ok;
	}

	// BC6H, level 0 of the first image: the pixel targets checked against each other, independently of the DDS twin. RGBA_HALF = RGB_HALF with
	// A = 1.0; RGB_9E5 = astc_helpers::pack_rgb9e5() of the RGB_HALF texels (each half converted to float exactly). A wider row pitch must give
	// the same rows.
	static void check_bc6h_pixel_targets(basist::ktx2_transcoder& k)
	{
		const transcoder_texture_format RGB_HALF = transcoder_texture_format::cTFRGB_HALF, RGBA_HALF = transcoder_texture_format::cTFRGBA_HALF,
			RGB_9E5 = transcoder_texture_format::cTFRGB_9E5;
		if ((!k.is_transcode_format_supported(RGB_HALF)) || (!k.is_transcode_format_supported(RGBA_HALF)) || (!k.is_transcode_format_supported(RGB_9E5)))
		{
			case_fail("BC6H: the half / 9E5 targets aren't supported");
			return;
		}
		const uint32_t w = k.get_width(), h = k.get_height();
		bytes rgb, rgba, e5;
		if ((!xcode_ktx2(k, 0, 0, 0, RGB_HALF, w, h, rgb, 0xCD)) || (!xcode_ktx2(k, 0, 0, 0, RGBA_HALF, w, h, rgba, 0xCD)) ||
			(!xcode_ktx2(k, 0, 0, 0, RGB_9E5, w, h, e5, 0xCD)))
		{
			case_fail("BC6H: a half / 9E5 transcode failed");
			return;
		}
		for (uint32_t i = 0; i < w * h; i++)
		{
			basist::half_float t[3], a[4];
			uint32_t packed;
			memcpy(t, rgb.data() + (size_t)i * 6, 6);
			memcpy(a, rgba.data() + (size_t)i * 8, 8);
			memcpy(&packed, e5.data() + (size_t)i * 4, 4);
			if ((a[0] != t[0]) || (a[1] != t[1]) || (a[2] != t[2]) || (a[3] != 0x3C00))
			{
				case_fail("BC6H: RGBA_HALF texel %u isn't RGB_HALF with A = 1.0", i);
				return;
			}
			const uint32_t expected = astc_helpers::pack_rgb9e5(astc_helpers::half_to_float(t[0]),
				astc_helpers::half_to_float(t[1]), astc_helpers::half_to_float(t[2]));
			if (packed != expected)
			{
				case_fail("BC6H: RGB_9E5 texel %u is 0x%08X, pack_rgb9e5(RGB_HALF) is 0x%08X", i, packed, expected);
				return;
			}
		}

		// A wider pitch (in pixels) and extra rows: the image's rows are the same.
		const uint32_t pitch = w + 5, rows = h + 2;
		guarded g;
		g.init((size_t)pitch * rows * 6, 0x5A);
		if (!k.transcode_image_level(0, 0, 0, g.data(), pitch * rows, RGB_HALF, 0, pitch, rows))
		{
			case_fail("BC6H: RGB_HALF with a wider pitch failed");
			return;
		}
		if (!g.guard_ok())
			case_fail("BC6H: RGB_HALF with a wider pitch wrote past the buffer");
		const bytes wide = g.payload();
		// ktx2_bc6h_decode_repack writes up to min(pitch, ceil4(w)) pixels per row for y < h, leaving trailing pitch padding and rows [h, rows) as 0x5A.
		const uint32_t written_w = basisu::minimum<uint32_t>(pitch, ((w + 3) / 4) * 4);
		for (uint32_t y = 0; y < h; y++)
		{
			if (memcmp(wide.data() + (size_t)y * pitch * 6, rgb.data() + (size_t)y * w * 6, (size_t)w * 6))
			{
				case_fail("BC6H: RGB_HALF row %u differs with a wider pitch", y);
				return;
			}
			const size_t pad_beg = ((size_t)y * pitch + written_w) * 6;
			const size_t pad_end = ((size_t)(y + 1) * pitch) * 6;
			if ((pad_beg < pad_end) && (!g.range_is_fill(pad_beg, pad_end)))
			{
				case_fail("BC6H: RGB_HALF row %u clobbered 0x5A pitch padding", y);
				return;
			}
		}
		if (!g.range_is_fill((size_t)h * pitch * 6, (size_t)rows * pitch * 6))
		{
			case_fail("BC6H: RGB_HALF clobbered 0x5A extra rows past image height");
			return;
		}
	}

	static void check_one_file(const std::string& ktx2_path, const std::string& id)
	{
		bytes kdata, ddata;
		if (!read_whole_file(ktx2_path, kdata))
		{
			case_fail("can't read %s", ktx2_path.c_str());
			return;
		}

		const std::string dds_path = replace_extension(ktx2_path, ".dds");
		if (!read_whole_file(dds_path, ddata))
		{
			case_fail("no DDS twin: can't read %s", dds_path.c_str());
			return;
		}

		basist::ktx2_transcoder k;
		basist::dds_transcoder d;
		if ((!k.init(kdata.data(), kdata.size_u32())) || (!k.start_transcoding()))
		{
			case_fail("ktx2_transcoder init()/start_transcoding() failed");
			return;
		}
		if ((!d.init(ddata.data(), ddata.size_u32())) || (!d.start_transcoding()))
		{
			case_fail("the DDS twin didn't open");
			return;
		}

		const uint32_t vk = k.get_vk_format();
		const bool bc1_rgb = is_bc1_rgb_vk(vk);
		const bool bc6h = (k.get_basis_tex_format() == basis_tex_format::cBC6H);
		if ((!k.is_bc()) || (k.get_block_width() != 4) || (k.get_block_height() != 4) || (k.is_hdr() != bc6h))
			case_fail("format queries: is_bc %u, block %ux%u, hdr %u", (uint32_t)k.is_bc(), k.get_block_width(), k.get_block_height(), (uint32_t)k.is_hdr());
		if ((k.get_width() != d.get_width()) || (k.get_height() != d.get_height()) || (k.get_levels() != d.get_levels()) ||
			(k.get_layers() != d.get_layers()) || (k.get_faces() != d.get_faces()))
		{
			case_fail("dimensions/levels/layers/faces differ from the DDS twin");
			return;
		}
		const bool expect_alpha = !(bc1_rgb || bc6h || (k.get_basis_tex_format() == basis_tex_format::cBC4) || (k.get_basis_tex_format() == basis_tex_format::cBC5));
		if ((k.get_has_alpha() != 0) != expect_alpha)
			case_fail("get_has_alpha() is %u", (uint32_t)k.get_has_alpha());
		if (k.is_srgb() != ((vk & 1) == 0))
			case_fail("is_srgb() doesn't match the vkFormat");

		const uint32_t layers = std::max<uint32_t>(k.get_layers(), 1);
		for (uint32_t f = 0; f < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats; f++)
		{
			const transcoder_texture_format fmt = (transcoder_texture_format)f;
			const bool ks = k.is_transcode_format_supported(fmt), ds = d.is_transcode_format_supported(fmt);
			if (ks != ds)
			{
				case_fail("%s: is_transcode_format_supported() %u, DDS %u", fmt_name(fmt), (uint32_t)ks, (uint32_t)ds);
				continue;
			}
			if (ks != basis_is_format_supported(fmt, k.get_basis_tex_format()) && (!is_pvrtc1(fmt)))
				case_fail("%s: basis_is_format_supported() disagrees", fmt_name(fmt));
			if ((!ks) || (fmt == transcoder_texture_format::cTFBC7_ALT))
				continue;

			// PVRTC1 RGBA from a format without alpha: ktx2_transcoder encodes PVRTC1 RGB.
			const transcoder_texture_format dds_fmt = ((fmt == transcoder_texture_format::cTFPVRTC1_4_RGBA) && (!k.get_has_alpha())) ? transcoder_texture_format::cTFPVRTC1_4_RGB : fmt;

			const uint32_t last_level = g_opts.full() ? k.get_levels() : 1;
			for (uint32_t level = 0; level < last_level; level++)
			{
				for (uint32_t layer = 0; layer < (g_opts.full() ? layers : 1); layer++)
				{
					for (uint32_t face = 0; face < (g_opts.full() ? k.get_faces() : 1); face++)
					{
						basist::ktx2_image_level_info li;
						if (!k.get_image_level_info(li, level, layer, face))
						{
							case_fail("get_image_level_info(%u, %u, %u) failed", level, layer, face);
							return;
						}
						const uint32_t w = li.m_orig_width, h = li.m_orig_height;
						if (is_pvrtc1(fmt) && ((!basisu::is_pow2(w)) || (!basisu::is_pow2(h))))
							continue;

						bytes ko, ko2, dd;
						const bool kok = xcode_ktx2(k, level, layer, face, fmt, w, h, ko, 0xCD);
						const bool kok2 = xcode_ktx2(k, level, layer, face, fmt, w, h, ko2, 0x00);
						const bool dok = xcode_dds(d, level, layer, face, dds_fmt, w, h, dd, 0xCD);
						if ((!kok) || (!kok2) || (!dok))
						{
							case_fail("%s level %u layer %u face %u: transcode failed (ktx2 %u/%u, dds %u)", fmt_name(fmt), level, layer, face, (uint32_t)kok, (uint32_t)kok2, (uint32_t)dok);
							continue;
						}
						if (!same(ko, ko2))
						{
							case_fail("%s level %u layer %u face %u: output depends on the buffer's prior contents", fmt_name(fmt), level, layer, face);
							continue;
						}

						if (bc1_rgb && (fmt != transcoder_texture_format::cTFBC1_RGB))
						{
							// BC1_RGB: index 3 is opaque black. RGBA32 == the DDS (transparent black) decode with alpha forced to 255.
							if (fmt == RGBA32)
							{
								for (size_t i = 3; i < dd.size(); i += 4)
									dd[i] = 255;
								if (!same(ko, dd))
									case_fail("RGBA32 level %u layer %u face %u: BC1_RGB decode differs from the DDS decode with alpha 255", level, layer, face);
							}
							continue;
						}

						if (!same(ko, dd))
							case_fail("%s level %u layer %u face %u: output differs from the DDS twin's", fmt_name(fmt), level, layer, face);

						if (bc6h && (fmt == transcoder_texture_format::cTFASTC_HDR_4x4_RGBA))
						{
							bytes ko_hq, ko_hq2, dd_hq;
							const bool kok_hq = xcode_ktx2(k, level, layer, face, fmt, w, h, ko_hq, 0xCD, basist::cDecodeFlagsHighQuality);
							const bool kok_hq2 = xcode_ktx2(k, level, layer, face, fmt, w, h, ko_hq2, 0x00, basist::cDecodeFlagsHighQuality);
							const bool dok_hq = xcode_dds(d, level, layer, face, dds_fmt, w, h, dd_hq, 0xCD, basist::cDecodeFlagsHighQuality);
							if ((!kok_hq) || (!kok_hq2) || (!dok_hq))
							{
								case_fail("%s HQ level %u layer %u face %u: transcode failed (ktx2 %u/%u, dds %u)", fmt_name(fmt), level, layer, face, (uint32_t)kok_hq, (uint32_t)kok_hq2, (uint32_t)dok_hq);
								continue;
							}
							if (!same(ko_hq, ko_hq2))
							{
								case_fail("%s HQ level %u layer %u face %u: output depends on the buffer's prior contents", fmt_name(fmt), level, layer, face);
								continue;
							}
							if (!same(ko_hq, dd_hq))
								case_fail("%s HQ level %u layer %u face %u: output differs from the DDS twin's", fmt_name(fmt), level, layer, face);
							// Non-trivial BC6H files must show HQ != Normal on level 0.
							if ((level == 0) && (layer == 0) && (face == 0) && (w >= 64) && (h >= 64) && (id.find("reserved") == std::string::npos) && same(ko_hq, ko))
								case_fail("%s HQ level 0: cDecodeFlagsHighQuality changes nothing on %s", fmt_name(fmt), id.c_str());
						}
					}
				}
			}
		}

		if (bc6h)
			check_bc6h_pixel_targets(k);
		(void)id;
	}

	// BC1_RGB files with real 3-color/index-3 blocks (bc1_rgb_3color/): RGBA32 of every level == the padded-size reference (oracle_L<n>.dds,
	// R8G8B8A8, index 3 = (0,0,0,255)) cropped to the level's size.
	static void check_bc1_rgb_oracles(const std::string& ktx2_path)
	{
		bytes kdata;
		basist::ktx2_transcoder k;
		if ((!read_whole_file(ktx2_path, kdata)) || (!k.init(kdata.data(), kdata.size_u32())) || (!k.start_transcoding()))
		{
			case_fail("didn't open");
			return;
		}
		for (uint32_t level = 0; level < k.get_levels(); level++)
		{
			const std::string op = replace_extension(ktx2_path, "") + ".oracle_L" + std::to_string(level) + ".dds";
			bytes odata;
			basist::dds_transcoder od;
			if ((!read_whole_file(op, odata)) || (!od.init(odata.data(), odata.size_u32())) || (!od.start_transcoding()))
			{
				case_fail("level %u: reference %s missing or unreadable", level, file_name(op).c_str());
				continue;
			}
			basist::ktx2_image_level_info li;
			if (!k.get_image_level_info(li, level, 0, 0))
			{
				case_fail("level %u: get_image_level_info() failed", level);
				continue;
			}
			const uint32_t w = li.m_orig_width, h = li.m_orig_height, pw = od.get_width();
			bytes ko, ref;
			if ((!xcode_ktx2(k, level, 0, 0, RGBA32, w, h, ko, 0xCD)) || (!xcode_dds(od, 0, 0, 0, RGBA32, od.get_width(), od.get_height(), ref, 0xCD)))
			{
				case_fail("level %u: transcode failed", level);
				continue;
			}
			for (uint32_t y = 0; y < h; y++)
				if (memcmp(ko.data() + (size_t)y * w * 4, ref.data() + (size_t)y * pw * 4, (size_t)w * 4))
				{
					case_fail("level %u: RGBA32 row %u differs from the reference", level, y);
					break;
				}
		}
	}

	// Misuse on one BC file: each a caller error (Debug: one record from the BC code or the shared output buffer check), nothing written.
	static void check_misuse_bc(const std::string& ktx2_path)
	{
		bytes kdata;
		if (!read_whole_file(ktx2_path, kdata))
			return;
		const char* pSrc = "basisu_ktx2_bc_transcoder.inl|basisu_transcoder.cpp";

		auto open = [&](basist::ktx2_transcoder& k, bool start) { return k.init(kdata.data(), kdata.size_u32()) && ((!start) || k.start_transcoding()); };

		if (case_begin("ktx2bc/misuse/before_start_transcoding"))
		{
			basist::ktx2_transcoder k;
			guarded g;
			if (!open(k, false))
				case_fail("didn't open");
			else
			{
				const uint32_t units = out_units(RGBA32, k.get_width(), k.get_height());
				g.init((size_t)units * 4, 0xA5);
				if (k.transcode_image_level(0, 0, 0, g.data(), units, RGBA32))
					case_fail("transcode before start_transcoding() succeeded");
				expect_caller_error(pSrc, "transcode_image_level");
				if (!g.untouched())
					case_fail("wrote to the output buffer");
			}
			case_end();
		}

		struct mcase { const char* m_name; transcoder_texture_format m_fmt; uint32_t m_pitch_delta; int m_pitch_less; uint32_t m_rows_less; int m_c0; const char* m_func; };
		const mcase cases[] =
		{
			{ "cropped_pitch", RGBA32, 0, 1, 0, -1, "transcode_bc_image_level" },
			{ "cropped_rows", RGBA32, 0, 0, 1, -1, "transcode_bc_image_level" },
			{ "channel0_4", transcoder_texture_format::cTFBC4_R, 0, 0, 0, 4, "transcode_bc_image_level" },
			{ "pvrtc1_padded_pitch", transcoder_texture_format::cTFPVRTC1_4_RGBA, 1, 0, 0, -1, "basis_validate_output_buffer_size|transcode_bc_image_level" },
			{ "unsupported_target", transcoder_texture_format::cTFBC6H, 0, 0, 0, -1, "transcode_bc_image_level" },
		};
		for (const mcase& mc : cases)
		{
			if (!case_begin("ktx2bc/misuse/%s", mc.m_name))
				continue;
			basist::ktx2_transcoder k;
			if (!open(k, true))
			{
				case_fail("didn't open");
				case_end();
				continue;
			}
			const uint32_t w = k.get_width(), h = k.get_height(), bx = (w + 3) / 4, by = (h + 3) / 4;
			const bool unc = basis_transcoder_format_is_uncompressed(mc.m_fmt);
			uint32_t pitch = 0, rows = 0;
			if (mc.m_pitch_less) pitch = w - 1;
			if (mc.m_rows_less) rows = h - 1;
			if (mc.m_pitch_delta) pitch = bx + mc.m_pitch_delta;
			const uint32_t units = basisu::maximum<uint32_t>(out_units(mc.m_fmt, w, h), (unc ? w * h : (bx + 1) * by));
			guarded g;
			g.init((size_t)units * 16, 0xA5);
			if (k.transcode_image_level(0, 0, 0, g.data(), units, mc.m_fmt, 0, pitch, rows, mc.m_c0, -1))
				case_fail("the misuse succeeded");
			expect_caller_error(pSrc, mc.m_func, 1, 2);
			if (!g.untouched())
				case_fail("wrote to the output buffer");
			case_end();
		}
	}

	// ---- Synthetic in-memory BC6H -> ASTC HDR 4x4 opt-in threading tests (run unconditionally, no --ktx2-files needed).
#if (!defined(BASISD_SUPPORT_UASTC_HDR) || BASISD_SUPPORT_UASTC_HDR) && (!defined(BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC) || BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC)
	static uint32_t bc6h_xrand(uint32_t& s)
	{
		s ^= s << 13;
		s ^= s >> 17;
		s ^= s << 5;
		return s;
	}

	// Expected job pool tasks (bands) queued by transcode_bc6h_to_astc_hdr_4x4() for a num_blocks_x x num_blocks_y level with a threads-thread pool.
	// KEEP IN SYNC with transcode_bc6h_to_astc_hdr_4x4() in transcoder/basisu_dds_transcoder.inl.
	static uint32_t bc6h_to_astc_hdr_bands(uint32_t num_blocks_x, uint32_t num_blocks_y, uint32_t threads)
	{
		const uint64_t total_blocks = (uint64_t)num_blocks_x * num_blocks_y;
		const uint64_t min_threaded_blocks = (uint64_t)(BASISU_BC6H_TO_ASTC_HDR_MIN_THREADED_BLOCKS);
		if ((threads <= 1) || (total_blocks <= (uint64_t)BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS) || (total_blocks < min_threaded_blocks))
			return 0;
		const uint32_t target_bands = basisu::minimum<uint32_t>(threads, 1024U) * 4U;
		const uint64_t min_rows = ((uint64_t)(BASISU_BC6H_TO_ASTC_HDR_MIN_BLOCKS_PER_BAND) + num_blocks_x - 1) / basisu::maximum<uint32_t>(num_blocks_x, 1U);
		const uint32_t rows = basisu::maximum<uint32_t>((num_blocks_y + target_bands - 1) / target_bands, (uint32_t)basisu::minimum<uint64_t>(min_rows, num_blocks_y), 1U);
		return (rows >= num_blocks_y) ? 0 : ((num_blocks_y + rows - 1) / rows);
	}

	// Deterministic pool of varied BC6H blocks (gradients, bright >65216 values up to 65504 to exercise the ASTC HDR clamp, noisy HDR, and a reserved-mode block).
	static void build_bc6h_block_pool(std::vector<std::array<uint8_t, 16>>& pool)
	{
		pool.clear();
		uint32_t seed = 0x51A7C0DEu;
		basist::astc_6x6_hdr::fast_bc6h_params bp;
		bp.m_max_2subset_pats_to_try = 1;

		for (uint32_t bi = 0; bi < 63; bi++)
		{
			basist::half_float px[16 * 3];
			for (uint32_t p = 0; p < 16; p++)
			{
				const uint32_t x = p & 3, y = p >> 2;
				for (uint32_t c = 0; c < 3; c++)
				{
					float v;
					if (bi == 0)
						v = (p == 5) ? 65504.0f : (60000.0f + (float)p * 340.0f);
					else if (bi == 1)
						v = 65504.0f;
					else
					{
						const float r = (float)(bc6h_xrand(seed) & 1023) / 1023.0f;
						const float exp_val = ((float)((bi * 7 + c * 11 + x * 3 + y * 5) % 19) - 3.0f);
						v = powf(2.0f, exp_val) * (0.25f + 1.5f * r);
						if (v > 65504.0f)
							v = 65504.0f;
					}
					px[p * 3 + c] = basist::float_to_half(v);
				}
			}
			basist::bc6h_block blk;
			basist::astc_6x6_hdr::fast_encode_bc6h(px, &blk, bp);
			std::array<uint8_t, 16> a;
			memcpy(a.data(), &blk, 16);
			pool.push_back(a);
		}

		// Reserved-mode BC6H block (low 5 bits == 0x1F): unpack_bc6h decodes to 0 cleanly.
		std::array<uint8_t, 16> reserved;
		reserved.fill(0xFF);
		pool.push_back(reserved);
	}

	struct synthetic_bc6h
	{
		uint32_t m_w = 0, m_h = 0, m_nbx = 0, m_nby = 0;
		bytes m_dds, m_ktx2_none, m_ktx2_zstd;
		bool m_has_zstd = false;
	};

	static bool build_synthetic_bc6h(const std::vector<std::array<uint8_t, 16>>& pool, uint32_t w, uint32_t h, uint32_t seed, synthetic_bc6h& out)
	{
		out = synthetic_bc6h();
		out.m_w = w;
		out.m_h = h;
		out.m_nbx = (w + 3) / 4;
		out.m_nby = (h + 3) / 4;

		basisu::packed_texture tex;
		tex.m_format = basisu::cDDSFmtBC6H;
		tex.m_width = w;
		tex.m_height = h;
		tex.m_levels = 1;
		tex.m_layers = 1;
		tex.m_faces = 1;
		tex.m_hdr = true;
		tex.m_subresources.resize(1);
		tex.m_subresources[0].resize((size_t)out.m_nbx * out.m_nby * 16);
		for (uint32_t i = 0; i < out.m_nbx * out.m_nby; i++)
			memcpy(&tex.m_subresources[0][(size_t)i * 16], pool[bc6h_xrand(seed) % pool.size()].data(), 16);

		std::string err;
		if (!basisu::write_dds_from_packed(out.m_dds, tex, err))
		{
			case_fail("ktx2bc: write_dds_from_packed(%ux%u) failed: %s", w, h, err.c_str());
			return false;
		}

		basisu::ktx2_write_params kp;
		kp.m_writer = "basisu_api_test";
		kp.m_zstd = false;
		if (!basisu::write_ktx2_from_packed(out.m_ktx2_none, tex, kp, err))
		{
			case_fail("ktx2bc: write_ktx2_from_packed(%ux%u, NONE) failed: %s", w, h, err.c_str());
			return false;
		}
#if BASISD_SUPPORT_KTX2_ZSTD
		kp.m_zstd = true;
		if (!basisu::write_ktx2_from_packed(out.m_ktx2_zstd, tex, kp, err))
		{
			case_fail("ktx2bc: write_ktx2_from_packed(%ux%u, Zstd) failed: %s", w, h, err.c_str());
			return false;
		}
		out.m_has_zstd = true;
#endif
		return true;
	}

	// Hostile contract-conforming pool: runs tasks inline inside queue_task() or LIFO inside wait_group().
	class bc6h_test_pool : public basist::transcoder_job_pool
	{
	public:
		bc6h_test_pool(uint32_t threads, bool lifo) : m_threads(threads), m_lifo(lifo) { }
		virtual uint32_t get_total_threads() const override { return m_threads; }
		virtual job_group_handle begin_group() override { m_open++; return new std::vector<task>(); }
		virtual void queue_task(job_group_handle h, job_task_func_ptr pTask, void* pData, uint32_t task_index) override
		{
			m_tasks++;
			if (m_lifo)
				static_cast<std::vector<task>*>(h)->push_back({ pTask, pData, task_index });
			else
				(*pTask)(pData, task_index);
		}
		virtual void wait_group(job_group_handle h) override
		{
			std::vector<task>* pTasks = static_cast<std::vector<task>*>(h);
			for (size_t i = pTasks->size(); i > 0; i--)
				(*(*pTasks)[i - 1].m_pTask)((*pTasks)[i - 1].m_pData, (*pTasks)[i - 1].m_index);
			delete pTasks;
			m_open--;
		}
		std::atomic<uint64_t> m_tasks{ 0 };
		std::atomic<int> m_open{ 0 };
	private:
		struct task { job_task_func_ptr m_pTask; void* m_pData; uint32_t m_index; };
		const uint32_t m_threads;
		const bool m_lifo;
	};

	// Thread-safe concurrent worker pool: each task runs on a real std::thread; the first group briefly waits for a second group so concurrent callers overlap.
	class bc6h_worker_pool : public basist::transcoder_job_pool
	{
	public:
		virtual uint32_t get_total_threads() const override { return 4; }
		virtual job_group_handle begin_group() override
		{
			const uint32_t g = ++m_groups;
			if (g >= 2)
			{
				m_overlapped = true;
			}
			else
			{
				const auto start = std::chrono::steady_clock::now();
				while ((m_groups < 2) && (!m_abort) && (std::chrono::steady_clock::now() - start < std::chrono::seconds(5)))
					std::this_thread::yield();
				if (m_groups >= 2)
					m_overlapped = true;
			}
			return new std::vector<std::thread>();
		}
		virtual void queue_task(job_group_handle h, job_task_func_ptr pTask, void* pData, uint32_t task_index) override
		{
			m_tasks++;
			static_cast<std::vector<std::thread>*>(h)->emplace_back([=] { (*pTask)(pData, task_index); });
		}
		virtual void wait_group(job_group_handle h) override
		{
			std::vector<std::thread>* pWorkers = static_cast<std::vector<std::thread>*>(h);
			for (std::thread& w : *pWorkers)
				w.join();
			delete pWorkers;
		}
		std::atomic<uint64_t> m_tasks{ 0 };
		std::atomic<uint32_t> m_groups{ 0 };
		std::atomic<bool> m_overlapped{ false };
		std::atomic<bool> m_abort{ false };
	};

	// Extract tight ASTC HDR 4x4 block rows out of a guarded (possibly padded-pitch) buffer, checking guard bytes and per-row padding.
	static bytes take_astc_blocks(const guarded& g, uint32_t nbx, uint32_t nby, uint32_t pitch_blocks, const char* pWhat)
	{
		if (!g.guard_ok())
			case_fail("%s: wrote past the end of the buffer", pWhat);
		bytes out((size_t)nbx * nby * 16);
		for (uint32_t by = 0; by < nby; by++)
		{
			memcpy(out.data() + (size_t)by * nbx * 16, g.m_buf.data() + (size_t)by * pitch_blocks * 16, (size_t)nbx * 16);
			const size_t pad_beg = ((size_t)by * pitch_blocks + nbx) * 16;
			const size_t pad_end = basisu::minimum<size_t>(((size_t)(by + 1) * pitch_blocks) * 16, g.m_size);
			if ((pad_beg < pad_end) && (!g.range_is_fill(pad_beg, pad_end)))
				case_fail("%s: wrote into the pitch padding of block row %u", pWhat, by);
		}
		return out;
	}

	template <typename T>
	static bool xcode_astc_pitched(T& tr, uint32_t nbx, uint32_t nby, uint32_t extra_pitch, uint32_t flags, uint8_t fill, bytes& out, const char* pWhat)
	{
		const uint32_t pitch = nbx + extra_pitch;
		const uint32_t units = extra_pitch ? ((nby - 1) * pitch + nbx) : (nbx * nby);
		guarded g;
		g.init((size_t)units * 16, fill);
		const bool ok = tr.transcode_image_level(0, 0, 0, g.data(), units, transcoder_texture_format::cTFASTC_HDR_4x4_RGBA, flags, extra_pitch ? pitch : 0, 0);
		if (ok)
			out = take_astc_blocks(g, nbx, nby, pitch, pWhat);
		else if (!g.guard_ok())
			case_fail("%s: wrote past the end of the buffer on failure", pWhat);
		return ok;
	}

	static void check_bc6h_astc_threading()
	{
		const transcoder_texture_format ASTC4 = transcoder_texture_format::cTFASTC_HDR_4x4_RGBA;
		const bool default_limits = ((BASISU_BC6H_TO_ASTC_HDR_MIN_THREADED_BLOCKS) == 1024) &&
			((BASISU_BC6H_TO_ASTC_HDR_MIN_BLOCKS_PER_BAND) == 64) &&
			((BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS) == 64);

		// Lazily initialized inside active case_begin() blocks so --list and filtered runs do zero work.
		std::vector<std::array<uint8_t, 16>> pool;
		auto ensure_pool = [&]() -> const std::vector<std::array<uint8_t, 16>>& {
			if (pool.empty())
				build_bc6h_block_pool(pool);
			return pool;
		};
		synthetic_bc6h npot;
		bool npot_built = false, have_npot = false;
		auto ensure_npot = [&]() -> bool {
			if (!npot_built)
			{
				npot_built = true;
				have_npot = build_synthetic_bc6h(ensure_pool(), 260, 199, 0x3003u, npot);
			}
			return have_npot;
		};

		// 1. Exact threshold boundary: 132x124 (33x31 = 1023 blocks -> 0 tasks) vs 128x128 (32x32 = 1024 blocks -> 8/16/16 tasks at 2/4/16T).
		if (case_begin("ktx2bc/bc6h_thread/threshold"))
		{
			const auto& blk_pool = ensure_pool();
			static const struct { uint32_t m_w, m_h, m_def2, m_def4, m_def16; } s_cases[] =
			{
				{ 132, 124, 0, 0, 0 },
				{ 128, 128, 8, 16, 16 }
			};
			for (const auto& sc : s_cases)
			{
				synthetic_bc6h syn;
				if (!build_synthetic_bc6h(blk_pool, sc.m_w, sc.m_h, 0x1001u + sc.m_w, syn))
					continue;
				basist::dds_transcoder d;
				basist::ktx2_transcoder kn, kz;
				if ((!d.init(syn.m_dds.data(), syn.m_dds.size_u32())) || (!d.start_transcoding()) ||
					(!kn.init(syn.m_ktx2_none.data(), syn.m_ktx2_none.size_u32())) || (!kn.start_transcoding()) ||
					(syn.m_has_zstd && ((!kz.init(syn.m_ktx2_zstd.data(), syn.m_ktx2_zstd.size_u32())) || (!kz.start_transcoding()))))
				{
					case_fail("%ux%u: init failed", sc.m_w, sc.m_h);
					continue;
				}
				bytes ser_d, ser_kn, ser_kz;
				if ((!xcode_astc_pitched(d, syn.m_nbx, syn.m_nby, 0, 0, 0xCD, ser_d, "dds serial")) ||
					(!xcode_astc_pitched(kn, syn.m_nbx, syn.m_nby, 0, 0, 0xCD, ser_kn, "ktx2 NONE serial")) ||
					(syn.m_has_zstd && (!xcode_astc_pitched(kz, syn.m_nbx, syn.m_nby, 0, 0, 0xCD, ser_kz, "ktx2 Zstd serial"))))
				{
					case_fail("%ux%u: serial transcode failed", sc.m_w, sc.m_h);
					continue;
				}
				if ((!same(ser_d, ser_kn)) || (syn.m_has_zstd && (!same(ser_d, ser_kz))))
					case_fail("%ux%u: serial DDS and KTX2 outputs differ", sc.m_w, sc.m_h);

				for (uint32_t threads : { 2U, 4U, 16U })
				{
					const uint32_t exp_bands = bc6h_to_astc_hdr_bands(syn.m_nbx, syn.m_nby, threads);
					const uint32_t def_bands = (threads == 2) ? sc.m_def2 : ((threads == 4) ? sc.m_def4 : sc.m_def16);
					if (default_limits && (exp_bands != def_bands))
						case_fail("%ux%u %uT: oracle band count %u != expected default %u", sc.m_w, sc.m_h, threads, exp_bands, def_bands);

					basisu::job_pool jp(threads);
					counting_pool cp(jp);
					basisu::transcoder_job_pool_scope pool_scope(&cp);

					auto check_one = [&](const char* pName, auto&& fn) {
						cp.m_tasks = 0;
						bytes out;
						if (!fn(out))
							case_fail("%ux%u %uT %s: transcode failed", sc.m_w, sc.m_h, threads, pName);
						else if (!same(out, ser_d))
							case_fail("%ux%u %uT %s: output differs from serial", sc.m_w, sc.m_h, threads, pName);
						const uint64_t got = cp.m_tasks.load();
						if (got != exp_bands)
							case_fail("%ux%u %uT %s: queued %u tasks, expected %u", sc.m_w, sc.m_h, threads, pName, (uint32_t)got, exp_bands);
					};

					check_one("DDS", [&](bytes& out) { return xcode_astc_pitched(d, syn.m_nbx, syn.m_nby, 0, basist::cDecodeFlagsAllowJobPool, 0x5A, out, "threshold DDS"); });
					check_one("KTX2 NONE", [&](bytes& out) { return xcode_astc_pitched(kn, syn.m_nbx, syn.m_nby, 0, basist::cDecodeFlagsAllowJobPool, 0x5A, out, "threshold KTX2 NONE"); });
					if (syn.m_has_zstd)
						check_one("KTX2 Zstd", [&](bytes& out) { return xcode_astc_pitched(kz, syn.m_nbx, syn.m_nby, 0, basist::cDecodeFlagsAllowJobPool, 0x5A, out, "threshold KTX2 Zstd"); });
				}
			}
			case_end();
		}

		// 2. Single-row wide image: 4096x4 (1024x1 blocks) -> 0 tasks (serial), byte-identical.
		if (case_begin("ktx2bc/bc6h_thread/single_row"))
		{
			synthetic_bc6h syn;
			if (build_synthetic_bc6h(ensure_pool(), 4096, 4, 0x2002u, syn))
			{
				basist::dds_transcoder d;
				basist::ktx2_transcoder kn, kz;
				if ((!d.init(syn.m_dds.data(), syn.m_dds.size_u32())) || (!d.start_transcoding()) ||
					(!kn.init(syn.m_ktx2_none.data(), syn.m_ktx2_none.size_u32())) || (!kn.start_transcoding()) ||
					(syn.m_has_zstd && ((!kz.init(syn.m_ktx2_zstd.data(), syn.m_ktx2_zstd.size_u32())) || (!kz.start_transcoding()))))
					case_fail("4096x4: init failed");
				else
				{
					bytes ser;
					if (!xcode_astc_pitched(d, syn.m_nbx, syn.m_nby, 0, 0, 0xCD, ser, "4096x4 serial"))
						case_fail("4096x4: serial failed");
					else
					{
						for (uint32_t threads : { 4U, 16U })
						{
							basisu::job_pool jp(threads);
							counting_pool cp(jp);
							basisu::transcoder_job_pool_scope pool_scope(&cp);
							bytes od, okn, okz;
							if ((!xcode_astc_pitched(d, syn.m_nbx, syn.m_nby, 0, basist::cDecodeFlagsAllowJobPool, 0x5A, od, "4096x4 DDS")) ||
								(!xcode_astc_pitched(kn, syn.m_nbx, syn.m_nby, 0, basist::cDecodeFlagsAllowJobPool, 0x5A, okn, "4096x4 KTX2 NONE")) ||
								(syn.m_has_zstd && (!xcode_astc_pitched(kz, syn.m_nbx, syn.m_nby, 0, basist::cDecodeFlagsAllowJobPool, 0x5A, okz, "4096x4 KTX2 Zstd"))))
								case_fail("4096x4 %uT: transcode failed", threads);
							if ((!same(od, ser)) || (!same(okn, ser)) || (syn.m_has_zstd && (!same(okz, ser))))
								case_fail("4096x4 %uT: output differs from serial", threads);
							if (cp.m_tasks.load() != 0)
								case_fail("4096x4 %uT: queued %u tasks, expected 0", threads, (uint32_t)cp.m_tasks.load());
						}
					}
				}
			}
			case_end();
		}

		// 3. Large NPOT (260x199 = 65x50 blocks): pools of 1/2/4/8/16T + hostile LIFO/inline, Normal & HQ, tight & padded pitch, C++ & C APIs.
		if (case_begin("ktx2bc/bc6h_thread/npot_pools"))
		{
			basist::dds_transcoder d;
			basist::ktx2_transcoder kn, kz;
			if ((!ensure_npot()) || (!d.init(npot.m_dds.data(), npot.m_dds.size_u32())) || (!d.start_transcoding()) ||
				(!kn.init(npot.m_ktx2_none.data(), npot.m_ktx2_none.size_u32())) || (!kn.start_transcoding()) ||
				(npot.m_has_zstd && ((!kz.init(npot.m_ktx2_zstd.data(), npot.m_ktx2_zstd.size_u32())) || (!kz.start_transcoding()))))
			{
				case_fail("260x199: init failed");
			}
			else
			{
				bytes serial[2];
				for (uint32_t hq = 0; hq < 2; hq++)
				{
					const uint32_t base_flags = hq ? (uint32_t)basist::cDecodeFlagsHighQuality : 0;
					bytes skn, skz;
					if ((!xcode_astc_pitched(d, npot.m_nbx, npot.m_nby, 0, base_flags, 0xCD, serial[hq], "npot serial DDS")) ||
						(!xcode_astc_pitched(kn, npot.m_nbx, npot.m_nby, 0, base_flags, 0xCD, skn, "npot serial KTX2 NONE")) ||
						(npot.m_has_zstd && (!xcode_astc_pitched(kz, npot.m_nbx, npot.m_nby, 0, base_flags, 0xCD, skz, "npot serial KTX2 Zstd"))))
						case_fail("260x199 HQ=%u: serial failed", hq);
					else if ((!same(serial[hq], skn)) || (npot.m_has_zstd && (!same(serial[hq], skz))))
						case_fail("260x199 HQ=%u: serial DDS vs KTX2 mismatch", hq);
				}
				if (same(serial[0], serial[1]))
					case_fail("260x199: cDecodeFlagsHighQuality produced identical output to Normal");

				auto check_pool = [&](const char* pName, uint32_t threads, basist::transcoder_job_pool& jp_iface, std::atomic<uint64_t>& task_counter) {
					const uint32_t exp_bands = bc6h_to_astc_hdr_bands(npot.m_nbx, npot.m_nby, threads);
					basisu::transcoder_job_pool_scope pool_scope(&jp_iface);

					// Without cDecodeFlagsAllowJobPool: must queue 0 tasks.
					task_counter = 0;
					bytes no_opt;
					if ((!xcode_astc_pitched(d, npot.m_nbx, npot.m_nby, 0, 0, 0x33, no_opt, "no opt-in DDS")) || (!same(no_opt, serial[0])) || (task_counter.load() != 0))
						case_fail("%s (%uT): non-opt-in DDS failed, differed, or queued %u tasks", pName, threads, (uint32_t)task_counter.load());

					for (uint32_t hq = 0; hq < 2; hq++)
					{
						const uint32_t flags = (hq ? (uint32_t)basist::cDecodeFlagsHighQuality : 0) | (uint32_t)basist::cDecodeFlagsAllowJobPool;
						for (uint32_t extra_pitch : { 0U, 5U })
						{
							const uint8_t fill = extra_pitch ? 0x5A : 0x3C;
							auto verify_one = [&](const char* pKind, auto&& fn) {
								task_counter = 0;
								bytes out;
								if (!fn(out))
									case_fail("%s (%uT) %s HQ=%u pad=%u: failed", pName, threads, pKind, hq, extra_pitch);
								else if (!same(out, serial[hq]))
									case_fail("%s (%uT) %s HQ=%u pad=%u: differs from serial", pName, threads, pKind, hq, extra_pitch);
								const uint64_t got = task_counter.load();
								if ((got != exp_bands) || ((threads > 1) && default_limits && (got < 2)))
									case_fail("%s (%uT) %s HQ=%u pad=%u: queued %u tasks, expected %u", pName, threads, pKind, hq, extra_pitch, (uint32_t)got, exp_bands);
							};
							verify_one("DDS", [&](bytes& out) { return xcode_astc_pitched(d, npot.m_nbx, npot.m_nby, extra_pitch, flags, fill, out, "npot DDS"); });
							verify_one("KTX2 NONE", [&](bytes& out) { return xcode_astc_pitched(kn, npot.m_nbx, npot.m_nby, extra_pitch, flags, fill, out, "npot KTX2 NONE"); });
							if (npot.m_has_zstd)
								verify_one("KTX2 Zstd", [&](bytes& out) { return xcode_astc_pitched(kz, npot.m_nbx, npot.m_nby, extra_pitch, flags, fill, out, "npot KTX2 Zstd"); });
						}
					}
				};

				for (uint32_t threads : { 1U, 2U, 4U, 8U, 16U })
				{
					basisu::job_pool jp(threads);
					counting_pool cp(jp);
					check_pool("job_pool", threads, cp, cp.m_tasks);
				}

				bc6h_test_pool inl(3, false), lifo(16, true), one(1, true);
				check_pool("inline", 3, inl, inl.m_tasks);
				check_pool("LIFO", 16, lifo, lifo.m_tasks);
				check_pool("1T_LIFO", 1, one, one.m_tasks);
				if (inl.m_open || lifo.m_open || one.m_open)
					case_fail("a job pool group was never waited on");

				// C APIs: bt_dds_transcode_image_level() & bt_ktx2_transcode_image_level() with bt_set_job_pool_threads().
				if (bt_is_job_pool_supported())
				{
					struct capi_guard
					{
						uint64_t m_dh = 0, m_kh = 0, m_kzh = 0;
						bool m_pool_set = false;
						~capi_guard()
						{
							if (m_pool_set)
							{
								bt_set_job_pool_threads(0);
								if ((bt_get_job_pool_threads() != 0) || (basist::basisu_transcoder_get_job_pool() != nullptr))
									case_fail("bt_set_job_pool_threads(0) left a job pool installed");
							}
							bt_dds_close(m_dh);
							bt_ktx2_close(m_kh);
							bt_ktx2_close(m_kzh);
						}
					} cg;

					cg.m_dh = bt_dds_open(capi_ptr(npot.m_dds.data()), npot.m_dds.size_u32());
					cg.m_kh = bt_ktx2_open(capi_ptr(npot.m_ktx2_none.data()), npot.m_ktx2_none.size_u32());
					cg.m_kzh = npot.m_has_zstd ? bt_ktx2_open(capi_ptr(npot.m_ktx2_zstd.data()), npot.m_ktx2_zstd.size_u32()) : 0;
					if ((!cg.m_dh) || (!cg.m_kh) || (!bt_ktx2_start_transcoding(cg.m_kh)) || (npot.m_has_zstd && ((!cg.m_kzh) || (!bt_ktx2_start_transcoding(cg.m_kzh)))))
						case_fail("C API open/start failed");
					else if (!bt_set_job_pool_threads(3))
						case_fail("bt_set_job_pool_threads(3) failed");
					else
					{
						cg.m_pool_set = true;
						for (uint32_t hq = 0; hq < 2; hq++)
						{
							const uint32_t flags = (hq ? (uint32_t)BT_DECODE_FLAGS_HIGH_QUALITY : 0) | (uint32_t)BT_DECODE_FLAGS_ALLOW_JOB_POOL;
							for (uint32_t extra_pitch : { 0U, 5U })
							{
								const uint32_t pitch = npot.m_nbx + extra_pitch;
								const uint32_t units_dds = pitch * npot.m_nby;
								const uint32_t units_ktx2 = extra_pitch ? ((npot.m_nby - 1) * pitch + npot.m_nbx) : (npot.m_nbx * npot.m_nby);

								guarded gd;
								gd.init((size_t)units_dds * 16, 0x6B);
								if (!bt_dds_transcode_image_level(cg.m_dh, 0, 0, 0, capi_ptr(gd.data()), units_dds, (uint32_t)ASTC4, flags, extra_pitch ? pitch : 0, 0, -1, -1))
									case_fail("bt_dds_transcode_image_level HQ=%u pad=%u failed", hq, extra_pitch);
								else if (!same(take_astc_blocks(gd, npot.m_nbx, npot.m_nby, pitch, "C API DDS"), serial[hq]))
									case_fail("bt_dds_transcode_image_level HQ=%u pad=%u differs from serial", hq, extra_pitch);

								guarded gk;
								gk.init((size_t)units_ktx2 * 16, 0x6B);
								if (!bt_ktx2_transcode_image_level(cg.m_kh, 0, 0, 0, capi_ptr(gk.data()), units_ktx2, (uint32_t)ASTC4, flags, extra_pitch ? pitch : 0, 0, -1, -1, 0))
									case_fail("bt_ktx2_transcode_image_level NONE HQ=%u pad=%u failed", hq, extra_pitch);
								else if (!same(take_astc_blocks(gk, npot.m_nbx, npot.m_nby, pitch, "C API KTX2 NONE"), serial[hq]))
									case_fail("bt_ktx2_transcode_image_level NONE HQ=%u pad=%u differs from serial", hq, extra_pitch);

								if (cg.m_kzh)
								{
									guarded gkz;
									gkz.init((size_t)units_ktx2 * 16, 0x6B);
									if (!bt_ktx2_transcode_image_level(cg.m_kzh, 0, 0, 0, capi_ptr(gkz.data()), units_ktx2, (uint32_t)ASTC4, flags, extra_pitch ? pitch : 0, 0, -1, -1, 0))
										case_fail("bt_ktx2_transcode_image_level Zstd HQ=%u pad=%u failed", hq, extra_pitch);
									else if (!same(take_astc_blocks(gkz, npot.m_nbx, npot.m_nby, pitch, "C API KTX2 Zstd"), serial[hq]))
										case_fail("bt_ktx2_transcode_image_level Zstd HQ=%u pad=%u differs from serial", hq, extra_pitch);
								}
							}
						}
					}
				}
			}
			case_end();
		}

		// 4. No-global-pool fallback (0 caller-error records), overlapping-buffer serial fallback, and non-ASTC BC6H targets queue 0 tasks.
		if (case_begin("ktx2bc/bc6h_thread/no_pool_and_non_astc"))
		{
			basist::dds_transcoder d;
			basist::ktx2_transcoder kn, kz;
			if ((!ensure_npot()) || (!d.init(npot.m_dds.data(), npot.m_dds.size_u32())) || (!d.start_transcoding()) ||
				(!kn.init(npot.m_ktx2_none.data(), npot.m_ktx2_none.size_u32())) || (!kn.start_transcoding()) ||
				(npot.m_has_zstd && ((!kz.init(npot.m_ktx2_zstd.data(), npot.m_ktx2_zstd.size_u32())) || (!kz.start_transcoding()))))
				case_fail("init failed");
			else
			{
				if (basist::basisu_transcoder_get_job_pool() != nullptr)
					case_fail("a global job pool is already installed");

				bytes ser_normal;
				for (uint32_t hq = 0; hq < 2; hq++)
				{
					const uint32_t base_flags = hq ? (uint32_t)basist::cDecodeFlagsHighQuality : 0;
					const uint32_t pool_flags = base_flags | (uint32_t)basist::cDecodeFlagsAllowJobPool;
					bytes ser, od, okn, okz;
					if ((!xcode_astc_pitched(d, npot.m_nbx, npot.m_nby, 0, base_flags, 0xCD, ser, "no_pool serial")) ||
						(!xcode_astc_pitched(d, npot.m_nbx, npot.m_nby, 0, pool_flags, 0x5A, od, "no_pool DDS")) ||
						(!xcode_astc_pitched(kn, npot.m_nbx, npot.m_nby, 0, pool_flags, 0x5A, okn, "no_pool KTX2 NONE")) ||
						(npot.m_has_zstd && (!xcode_astc_pitched(kz, npot.m_nbx, npot.m_nby, 0, pool_flags, 0x5A, okz, "no_pool KTX2 Zstd"))))
						case_fail("no-pool fallback HQ=%u failed", hq);
					else if ((!same(od, ser)) || (!same(okn, ser)) || (npot.m_has_zstd && (!same(okz, ser))))
						case_fail("no-pool fallback HQ=%u differs from serial", hq);
					if (hq == 0)
						ser_normal = ser;
				}

				// Non-ASTC BC6H targets and overlapping-buffer (in-place) DDS transcode must queue 0 tasks even with cDecodeFlagsAllowJobPool and a live pool.
				{
					basisu::job_pool jp(4);
					counting_pool cp(jp);
					basisu::transcoder_job_pool_scope pool_scope(&cp);

					static const transcoder_texture_format s_non_astc[] =
					{
						transcoder_texture_format::cTFBC6H,
						transcoder_texture_format::cTFRGB_HALF,
						transcoder_texture_format::cTFRGBA_HALF,
						transcoder_texture_format::cTFRGB_9E5
					};
					for (transcoder_texture_format fmt : s_non_astc)
					{
						cp.m_tasks = 0;
						bytes ser, od, okn, okz;
						if ((!xcode_dds(d, 0, 0, 0, fmt, npot.m_w, npot.m_h, ser, 0xCD, 0)) ||
							(!xcode_dds(d, 0, 0, 0, fmt, npot.m_w, npot.m_h, od, 0x5A, basist::cDecodeFlagsAllowJobPool)) ||
							(!xcode_ktx2(kn, 0, 0, 0, fmt, npot.m_w, npot.m_h, okn, 0x5A, basist::cDecodeFlagsAllowJobPool)) ||
							(npot.m_has_zstd && (!xcode_ktx2(kz, 0, 0, 0, fmt, npot.m_w, npot.m_h, okz, 0x5A, basist::cDecodeFlagsAllowJobPool))))
							case_fail("non-ASTC %s failed", fmt_name(fmt));
						else if ((!same(od, ser)) || (!same(okn, ser)) || (npot.m_has_zstd && (!same(okz, ser))))
							case_fail("non-ASTC %s differs from serial", fmt_name(fmt));
						if (cp.m_tasks.load() != 0)
							case_fail("non-ASTC %s queued %u tasks, expected 0", fmt_name(fmt), (uint32_t)cp.m_tasks.load());
					}

					// Overlapping source/dest (in-place DDS payload): defensive serial fallback queues 0 tasks and matches serial byte-for-byte.
					bytes dds_overlap = npot.m_dds;
					basist::dds_transcoder d_ov;
					basist::dds_transcoder::slice_desc sd;
					if ((!d_ov.init(dds_overlap.data(), dds_overlap.size_u32())) || (!d_ov.start_transcoding()) || (!d_ov.get_slice_desc(sd, 0, 0, 0)))
						case_fail("overlap: init/get_slice_desc failed");
					else
					{
						cp.m_tasks = 0;
						uint8_t* pPayload = dds_overlap.data() + (size_t)sd.m_ofs;
						if (!d_ov.transcode_image_level(0, 0, 0, pPayload, npot.m_nbx * npot.m_nby, ASTC4, basist::cDecodeFlagsAllowJobPool))
							case_fail("overlap: in-place DDS transcode failed");
						else if (cp.m_tasks.load() != 0)
							case_fail("overlap: queued %u tasks, expected 0", (uint32_t)cp.m_tasks.load());
						else if ((ser_normal.size() != (size_t)sd.m_size) || (memcmp(pPayload, ser_normal.data(), ser_normal.size()) != 0))
							case_fail("overlap: in-place DDS output differs from serial");
					}
				}
			}
			case_end();
		}

		// 5. Concurrent 2-thread callers sharing a thread-safe transcoder_job_pool (DDS separate handles + KTX2 shared handle with per-thread state).
		if (case_begin("ktx2bc/bc6h_thread/concurrent"))
		{
			basist::dds_transcoder d0, d1;
			basist::ktx2_transcoder k_shared;
			if ((!ensure_npot()) || (!d0.init(npot.m_dds.data(), npot.m_dds.size_u32())) || (!d0.start_transcoding()) ||
				(!d1.init(npot.m_dds.data(), npot.m_dds.size_u32())) || (!d1.start_transcoding()) ||
				(!k_shared.init(npot.m_ktx2_none.data(), npot.m_ktx2_none.size_u32())) || (!k_shared.start_transcoding()))
				case_fail("init failed");
			else
			{
				bytes serial[2];
				for (uint32_t hq = 0; hq < 2; hq++)
					if (!xcode_astc_pitched(d0, npot.m_nbx, npot.m_nby, 0, hq ? (uint32_t)basist::cDecodeFlagsHighQuality : 0, 0xCD, serial[hq], "concurrent serial"))
						case_fail("serial HQ=%u failed", hq);

				const uint32_t units = npot.m_nbx * npot.m_nby;
				const uint64_t exp_tasks = 4ULL * bc6h_to_astc_hdr_bands(npot.m_nbx, npot.m_nby, 4);

				auto run_concurrent = [&](const char* pName, basist::transcoder_job_pool& pool_iface, const std::atomic<uint64_t>& tasks_counter, const std::atomic<bool>* pOverlapped, std::atomic<bool>* pAbort) {
					bytes out_dds[2], out_ktx2[2];
					std::atomic<uint32_t> failed{ 0 };

					auto worker = [&](uint32_t ti) {
						basist::dds_transcoder& dd = ti ? d1 : d0;
						basist::ktx2_transcoder_state kstate;
						const uint32_t dds_flags = (ti ? (uint32_t)basist::cDecodeFlagsHighQuality : 0) | (uint32_t)basist::cDecodeFlagsAllowJobPool;
						const uint32_t ktx_flags = (ti ? 0 : (uint32_t)basist::cDecodeFlagsHighQuality) | (uint32_t)basist::cDecodeFlagsAllowJobPool;

						out_dds[ti].assign((size_t)units * 16, 0x42);
						if (!dd.transcode_image_level(0, 0, 0, out_dds[ti].data(), units, ASTC4, dds_flags))
							failed++;

						out_ktx2[ti].assign((size_t)units * 16, 0x42);
						if (!k_shared.transcode_image_level(0, 0, 0, out_ktx2[ti].data(), units, ASTC4, ktx_flags, 0, 0, -1, -1, &kstate))
							failed++;

						if (pAbort)
							*pAbort = true;
					};

					{
						basisu::transcoder_job_pool_scope pool_scope(&pool_iface);
						{
							struct thread_joiner
							{
								std::thread m_t;
								~thread_joiner() { if (m_t.joinable()) m_t.join(); }
							};
							thread_joiner j0{ std::thread(worker, 0U) };
							thread_joiner j1{ std::thread(worker, 1U) };
						}
					}

					if (failed.load())
						case_fail("%s: %u concurrent transcode(s) failed", pName, failed.load());
					if ((!same(out_dds[0], serial[0])) || (!same(out_dds[1], serial[1])) || (!same(out_ktx2[0], serial[1])) || (!same(out_ktx2[1], serial[0])))
						case_fail("%s: concurrent output differs from serial", pName);
					if (tasks_counter.load() != exp_tasks)
						case_fail("%s: queued %u tasks, expected %u", pName, (uint32_t)tasks_counter.load(), (uint32_t)exp_tasks);
					if (pOverlapped && (!pOverlapped->load()))
						case_fail("%s: concurrent groups didn't overlap", pName);
				};

				bc6h_test_pool lifo4(4, true);
				run_concurrent("LIFO4", lifo4, lifo4.m_tasks, nullptr, nullptr);
				if (lifo4.m_open)
					case_fail("LIFO4: a group was never waited on");

				bc6h_worker_pool wp;
				run_concurrent("worker_pool", wp, wp.m_tasks, &wp.m_overlapped, &wp.m_abort);
			}
			case_end();
		}
	}
#endif // (!defined(BASISD_SUPPORT_UASTC_HDR) || BASISD_SUPPORT_UASTC_HDR) && (!defined(BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC) || BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC)

#if BASISD_SUPPORT_XUASTC
	// Standalone in-memory BC7 KTX2 -> ASTC 4x4 (UNORM + SRGB, bc7f + bc7e_scalar opaque/alpha blocks, normal + HQ, plus reserved-mode BC7 block).
	// Runs unconditionally in both quick and --full (no --ktx2-files needed).
	static void check_bc7_to_astc_standalone()
	{
		if (!case_begin("ktx2bc/bc7_to_astc_standalone"))
			return;

		const transcoder_texture_format ASTC4 = transcoder_texture_format::cTFASTC_LDR_4x4_RGBA;
		const uint32_t w = 32u, h = 32u, nbx = w / 4u, nby = h / 4u;

		// Diverse 32x32 RGBA image: top half opaque (gradient, sharp edges, solid tiles, mild noise),
		// bottom half alpha (semi-transparent gradient, binary alpha, constant-channel, solid alpha).
		basisu::image src(w, h);
		uint32_t seed = 0xB7C7A57Cu;
		auto next_u32 = [&seed]() -> uint32_t {
			seed = seed * 1664525u + 1013904223u;
			return seed >> 8;
		};
		for (uint32_t y = 0; y < h; y++)
		{
			for (uint32_t x = 0; x < w; x++)
			{
				uint32_t r, g, b, a;
				if (y < 16u)
				{
					a = 255u;
					if (x < 16u)
					{
						r = (x * 16u + (next_u32() % 16u)) & 255u;
						g = (y * 16u + (next_u32() % 16u)) & 255u;
						b = (((x + y) * 8u) + (next_u32() % 12u)) & 255u;
					}
					else if (y < 8u)
					{
						const bool hi = (((x ^ y) & 4u) != 0u);
						r = hi ? 235u : 25u;
						g = hi ? 195u : 55u;
						b = hi ? 40u : 215u;
					}
					else
					{
						const uint32_t t = ((x / 4u) + (y / 4u) * 3u) & 3u;
						static const uint8_t s_sol[4][3] = { { 10, 20, 30 }, { 220, 180, 60 }, { 40, 200, 160 }, { 255, 255, 255 } };
						r = s_sol[t][0]; g = s_sol[t][1]; b = s_sol[t][2];
					}
				}
				else
				{
					const uint32_t ly = y - 16u;
					if (x < 16u)
					{
						r = (x * 16u) & 255u;
						g = (ly * 16u) & 255u;
						b = 128u + (next_u32() % 24u) - 12u;
						a = ((x + ly) * 8u) & 255u;
					}
					else if (ly < 8u)
					{
						r = 60u + ((x * 11u) & 127u);
						g = 210u - ((ly * 13u) & 127u);
						b = 90u + (next_u32() % 16u);
						a = (((x / 2u) ^ (ly / 2u)) & 1u) ? 255u : 0u;
					}
					else
					{
						const uint32_t t = ((x / 4u) + (ly / 4u)) & 3u;
						static const uint8_t s_asol[4][4] = { { 0, 0, 0, 0 }, { 180, 90, 40, 128 }, { 30, 190, 220, 200 }, { 240, 240, 240, 64 } };
						r = s_asol[t][0]; g = s_asol[t][1]; b = s_asol[t][2]; a = s_asol[t][3];
					}
				}
				src(x, y).set(r, g, b, a);
			}
		}

		// Encode 64 BC7 blocks mixing bc7f (rows 0..1 & 4..5) and bc7e_scalar (rows 2..3 & 6..7) across opaque & alpha.
		bc7e_scalar::bc7e_compress_block_init();
		bc7e_scalar::bc7e_compress_block_params bp_fast, bp_basic;
		bc7e_scalar::bc7e_compress_block_params_init_fast(&bp_fast, true);
		bp_fast.m_use_luts = false;
		bp_fast.m_opaque_settings.m_exact_opaque_alpha = true;
		bc7e_scalar::bc7e_compress_block_params_init_basic(&bp_basic, false);

		basisu::packed_texture tex;
		tex.m_format = basisu::cDDSFmtBC7;
		tex.m_width = w;
		tex.m_height = h;
		tex.m_levels = 1;
		tex.m_layers = 1;
		tex.m_faces = 1;
		tex.m_hdr = false;
		tex.m_subresources.resize(1);
		tex.m_subresources[0].resize((size_t)nbx * nby * 16u);

		for (uint32_t by = 0; by < nby; by++)
		{
			for (uint32_t bx = 0; bx < nbx; bx++)
			{
				uint8_t* pDst = &tex.m_subresources[0][((size_t)by * nbx + bx) * 16u];
				basist::color_rgba px[16];
				uint32_t px_u32[16];
				for (uint32_t py = 0; py < 4u; py++)
					for (uint32_t px_i = 0; px_i < 4u; px_i++)
					{
						const basisu::color_rgba& c = src(bx * 4u + px_i, by * 4u + py);
						px[py * 4u + px_i] = basist::color_rgba(c.r, c.g, c.b, c.a);
						const uint8_t rgba[4] = { c.r, c.g, c.b, c.a };
						memcpy(&px_u32[py * 4u + px_i], rgba, 4u);
					}
				const bool use_bc7e = ((by & 2u) != 0u);
				if (!use_bc7e)
				{
					const uint32_t fl = ((bx & 1u) != 0u) ? (uint32_t)basist::bc7f::cPackBC7FlagDefaultPartiallyAnalytical : (uint32_t)basist::bc7f::cPackBC7FlagDefault;
					basist::bc7f::fast_pack_bc7_auto_rgba(pDst, px, fl);
				}
				else
				{
					uint64_t enc_words[2] = { 0, 0 };
					bc7e_scalar::bc7e_compress_blocks(1, enc_words, px_u32, ((bx & 1u) != 0u) ? &bp_basic : &bp_fast);
					memcpy(pDst, enc_words, 16u);
				}
			}
		}

		auto check_xuastc_block = [&](const astc_helpers::log_astc_block& lb, const char* pTag, uint32_t bx, uint32_t by) -> bool {
			if (!astc_helpers::is_block_xuastc_ldr(lb))
			{
				case_fail("%s block (%u,%u): failed is_block_xuastc_ldr()", pTag, bx, by);
				return false;
			}
			if (lb.m_solid_color_flag_ldr)
				return true;
			if ((lb.m_grid_width < 3) || (lb.m_grid_height < 3))
			{
				case_fail("%s block (%u,%u): grid %ux%u violates grid_size == 1", pTag, bx, by, lb.m_grid_width, lb.m_grid_height);
				return false;
			}
			if (lb.m_uses_suboptimal_cem_encoding)
			{
				case_fail("%s block (%u,%u): m_uses_suboptimal_cem_encoding set", pTag, bx, by);
				return false;
			}
			uint32_t cem = lb.m_color_endpoint_modes[0];
			if (cem == astc_helpers::CEM_LDR_RGB_BASE_PLUS_OFFSET)
				cem = astc_helpers::CEM_LDR_RGB_DIRECT;
			else if (cem == astc_helpers::CEM_LDR_RGBA_BASE_PLUS_OFFSET)
				cem = astc_helpers::CEM_LDR_RGBA_DIRECT;
			const basisu::uint_vec& tms = basist::astc_ldr_t::get_tm_candidates(
				basist::astc_ldr_t::g_grouped_encoder_trial_modes[0],
				cem, lb.m_num_partitions - 1, lb.m_dual_plane ? (lb.m_color_component_selector + 1) : 0,
				1, basist::astc_ldr_t::calc_grid_aniso_val(lb.m_grid_width, lb.m_grid_height, 4, 4));
			for (uint32_t ti = 0; ti < tms.size(); ti++)
			{
				const auto& tm = basist::astc_ldr_t::g_encoder_trial_modes[0][tms[ti]];
				if ((tm.m_endpoint_ise_range == lb.m_endpoint_ise_range) &&
					(tm.m_weight_ise_range == lb.m_weight_ise_range) &&
					(tm.m_grid_width == lb.m_grid_width) &&
					(tm.m_grid_height == lb.m_grid_height))
					return true;
			}
			case_fail("%s block (%u,%u): config (%ux%u p=%u dp=%u ccs=%u cem=%u ep=%u w=%u) not in XUASTC 4x4 g_encoder_trial_modes[0]",
				pTag, bx, by, lb.m_grid_width, lb.m_grid_height, lb.m_num_partitions, (uint32_t)lb.m_dual_plane,
				lb.m_color_component_selector, lb.m_color_endpoint_modes[0], lb.m_endpoint_ise_range, lb.m_weight_ise_range);
			return false;
		};

		// 1. Valid BC7 KTX2 (UNORM and SRGB) -> ASTC 4x4 with flags = 0 and cDecodeFlagsHighQuality.
		for (bool srgb : { false, true })
		{
			tex.m_srgb = srgb;
			bytes ktx2_bytes;
			basisu::ktx2_write_params kp;
			kp.m_writer = "basisu_api_test";
			kp.m_zstd = false;
			std::string err;
			if (!basisu::write_ktx2_from_packed(ktx2_bytes, tex, kp, err))
			{
				case_fail("BC7 %s: write_ktx2_from_packed failed: %s", srgb ? "SRGB" : "UNORM", err.c_str());
				break;
			}

			basist::ktx2_transcoder kt;
			if ((!kt.init(ktx2_bytes.data(), ktx2_bytes.size_u32())) || (!kt.start_transcoding()))
			{
				case_fail("BC7 %s: ktx2_transcoder init/start_transcoding failed", srgb ? "SRGB" : "UNORM");
				break;
			}
			const uint32_t exp_vk = srgb ? 146u : 145u; // VK_FORMAT_BC7_SRGB_BLOCK / VK_FORMAT_BC7_UNORM_BLOCK
			if ((!kt.is_bc()) || (kt.get_basis_tex_format() != basis_tex_format::cBC7) || (kt.get_vk_format() != exp_vk))
			{
				case_fail("BC7 %s: unexpected header (is_bc=%u fmt=%u vk=%u)", srgb ? "SRGB" : "UNORM", (uint32_t)kt.is_bc(), (uint32_t)kt.get_basis_tex_format(), kt.get_vk_format());
				break;
			}
			if (!kt.is_transcode_format_supported(ASTC4))
			{
				case_skip("ASTC_LDR_4x4_RGBA is not supported in this build");
				case_end();
				return;
			}

			// Also verify DDS twin matches KTX2 byte-for-byte on UNORM.
			bytes dds_bytes;
			basist::dds_transcoder dt;
			bool have_dds = false;
			if (!srgb)
			{
				if (!basisu::write_dds_from_packed(dds_bytes, tex, err) || (!dt.init(dds_bytes.data(), dds_bytes.size_u32())) || (!dt.start_transcoding()))
				{
					case_fail("BC7 UNORM: DDS twin setup failed: %s", err.c_str());
					break;
				}
				have_dds = true;
			}

			for (uint32_t hq = 0; (hq < 2u) && (!case_failed()); hq++)
			{
				const uint32_t flags = hq ? (uint32_t)basist::cDecodeFlagsHighQuality : 0u;
				const char* pTag = srgb ? (hq ? "bc7_srgb_hq" : "bc7_srgb") : (hq ? "bc7_unorm_hq" : "bc7_unorm");
				bytes astc_out, astc_out2;
				if ((!xcode_ktx2(kt, 0, 0, 0, ASTC4, w, h, astc_out, 0xCD, flags)) ||
					(!xcode_ktx2(kt, 0, 0, 0, ASTC4, w, h, astc_out2, 0x00, flags)))
				{
					case_fail("%s: transcode to ASTC_LDR_4x4_RGBA failed", pTag);
					break;
				}
				if (!same(astc_out, astc_out2))
				{
					case_fail("%s: ASTC output depends on prefill", pTag);
					break;
				}
				if (have_dds)
				{
					bytes dds_out;
					if ((!xcode_dds(dt, 0, 0, 0, ASTC4, w, h, dds_out, 0xCD, flags)) || (!same(astc_out, dds_out)))
					{
						case_fail("%s: DDS twin output differs from KTX2", pTag);
						break;
					}
				}

				double sse = 0.0;
				for (uint32_t by = 0; (by < nby) && (!case_failed()); by++)
				{
					for (uint32_t bx = 0; (bx < nbx) && (!case_failed()); bx++)
					{
						const uint8_t* pBlk = &astc_out[((size_t)by * nbx + bx) * 16u];
						astc_helpers::log_astc_block lb;
						if (!astc_helpers::unpack_block(pBlk, lb, 4, 4) || lb.m_error_flag)
						{
							case_fail("%s block (%u,%u): unpack_block failed", pTag, bx, by);
							break;
						}
						if (!check_xuastc_block(lb, pTag, bx, by))
							break;
						uint8_t dec_px[16 * 4];
						if (!astc_helpers::decode_block(lb, dec_px, 4, 4, srgb ? astc_helpers::cDecodeModeSRGB8 : astc_helpers::cDecodeModeLDR8))
						{
							case_fail("%s block (%u,%u): decode_block failed", pTag, bx, by);
							break;
						}
						for (uint32_t py = 0; py < 4u; py++)
							for (uint32_t px_i = 0; px_i < 4u; px_i++)
							{
								const basisu::color_rgba& sc = src(bx * 4u + px_i, by * 4u + py);
								const uint8_t* pD = &dec_px[(py * 4u + px_i) * 4u];
								for (uint32_t c = 0; c < 4u; c++)
								{
									const double d = (double)sc[c] - (double)pD[c];
									sse += d * d;
								}
							}
					}
				}
				if (case_failed())
					break;
				const double psnr = (sse == 0.0) ? 99.0 : (10.0 * log10(255.0 * 255.0 * (double)(w * h * 4u) / sse));
				vlog("  bc7_to_astc_standalone %s: RGBA PSNR %.2f dB\n", pTag, psnr);
				if (psnr < 25.0)
				{
					case_fail("%s: RGBA PSNR %.2f dB is below 25 dB", pTag, psnr);
					break;
				}
			}
		}

		// 2. Patch one block's byte 0 to 0 (reserved BC7 mode): transcode to ASTC 4x4 (flags=0 & HQ) and RGBA32.
		// Must succeed with 0 Debug asserts, and the reserved block must decode to (0,0,0,0) on both RGBA32 and unpacked ASTC 4x4.
		if (!case_failed())
		{
			const uint32_t res_bx = 3u, res_by = 2u;
			const size_t res_idx = (size_t)res_by * nbx + res_bx;
			tex.m_srgb = false;
			tex.m_subresources[0][res_idx * 16u] = 0u; // reserved BC7 mode

			bytes ktx2_res, dds_res;
			basisu::ktx2_write_params kp;
			kp.m_writer = "basisu_api_test";
			kp.m_zstd = false;
			std::string err;
			basist::ktx2_transcoder kt;
			basist::dds_transcoder dt;
			if (!basisu::write_ktx2_from_packed(ktx2_res, tex, kp, err) ||
				!basisu::write_dds_from_packed(dds_res, tex, err) ||
				!kt.init(ktx2_res.data(), ktx2_res.size_u32()) || !kt.start_transcoding() ||
				!dt.init(dds_res.data(), dds_res.size_u32()) || !dt.start_transcoding())
			{
				case_fail("reserved BC7 KTX2/DDS setup failed: %s", err.c_str());
			}
			else
			{
				bytes rgba_out;
				if (!xcode_ktx2(kt, 0, 0, 0, RGBA32, w, h, rgba_out, 0xCD, 0))
					case_fail("reserved BC7: transcode to RGBA32 failed");
				else
				{
					for (uint32_t py = 0; (py < 4u) && (!case_failed()); py++)
						for (uint32_t px_i = 0; px_i < 4u; px_i++)
						{
							const uint8_t* pP = &rgba_out[((size_t)(res_by * 4u + py) * w + (res_bx * 4u + px_i)) * 4u];
							if (pP[0] || pP[1] || pP[2] || pP[3])
							{
								case_fail("reserved BC7 RGBA32 texel (%u,%u) decoded to (%u,%u,%u,%u), expected (0,0,0,0)",
									px_i, py, pP[0], pP[1], pP[2], pP[3]);
								break;
							}
						}
				}

				for (uint32_t hq = 0; (hq < 2u) && (!case_failed()); hq++)
				{
					const uint32_t flags = hq ? (uint32_t)basist::cDecodeFlagsHighQuality : 0u;
					bytes k_astc, d_astc;
					if (!xcode_ktx2(kt, 0, 0, 0, ASTC4, w, h, k_astc, 0xCD, flags))
					{
						case_fail("reserved BC7 ASTC (hq=%u): KTX2 transcode failed", hq);
						break;
					}
					if (!xcode_dds(dt, 0, 0, 0, ASTC4, w, h, d_astc, 0xCD, flags) || !same(k_astc, d_astc))
					{
						case_fail("reserved BC7 ASTC (hq=%u): DDS twin failed or differed from KTX2", hq);
						break;
					}

					for (uint32_t by = 0; (by < nby) && (!case_failed()); by++)
						for (uint32_t bx = 0; (bx < nbx) && (!case_failed()); bx++)
						{
							const uint8_t* pBlk = &k_astc[((size_t)by * nbx + bx) * 16u];
							astc_helpers::log_astc_block lb;
							uint8_t dec_px[16 * 4];
							if (!astc_helpers::unpack_block(pBlk, lb, 4, 4) || lb.m_error_flag ||
								!astc_helpers::decode_block(lb, dec_px, 4, 4, astc_helpers::cDecodeModeLDR8))
							{
								case_fail("reserved BC7 ASTC (hq=%u) block (%u,%u): unpack/decode failed", hq, bx, by);
								break;
							}
							if ((bx == res_bx) && (by == res_by))
							{
								for (uint32_t i = 0; i < 64u; i++)
									if (dec_px[i] != 0u)
									{
										case_fail("reserved BC7 ASTC (hq=%u): reserved block pixel %u channel %u decoded to %u, expected 0",
											hq, i / 4u, i & 3u, dec_px[i]);
										break;
									}
							}
						}
				}
			}
		}

		case_end();
	}
#endif // BASISD_SUPPORT_XUASTC

	void check_ktx2_bc()
	{
		if (!group_enabled("ktx2bc"))
			return;

#if BASISD_SUPPORT_XUASTC
		check_bc7_to_astc_standalone();
#endif

#if (!defined(BASISD_SUPPORT_UASTC_HDR) || BASISD_SUPPORT_UASTC_HDR) && (!defined(BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC) || BASISD_SUPPORT_ASTC_HDR_4X4_RT_ENC)
		check_bc6h_astc_threading();
#endif

		std::string dir = ktx2_files_dir();
		while ((dir.size() > 1) && ((dir.back() == '/') || (dir.back() == '\\')))
			dir.pop_back();
		if ((!dir.size()) || (!is_directory(dir)))
		{
			if (case_begin("ktx2bc/files"))
			{
				// No dir: skip. A dir given (--ktx2-files / BASISU_KTX2_TEST_FILES) that doesn't exist: fail.
				if (dir.size())
					case_fail("%s isn't a directory (--ktx2-files / BASISU_KTX2_TEST_FILES)", dir.c_str());
				else
					case_skip("no BC KTX2 test files: pass --ktx2-files <dir> or set BASISU_KTX2_TEST_FILES");
				case_end();
			}
			return;
		}

		std::vector<std::string> rels;
		list_ktx2_files(dir, "", rels);
		basisu::sort(rels.begin(), rels.end());

		std::string misuse_file, bc6h_misuse_file;
		for (const std::string& rel : rels)
		{
			// (astc_hdr_4x4/, astc_hdr_allsizes/: standard ASTC HDR files, groups astchdr4x4 / astchdr; work/, scripts/: not test files.)
			if ((rel.compare(0, 7, "to_del/") == 0) || (rel.compare(0, 13, "astc_hdr_4x4/") == 0) || (rel.compare(0, 18, "astc_hdr_allsizes/") == 0) ||
				(rel.compare(0, 5, "work/") == 0) || (rel.compare(0, 8, "scripts/") == 0))
				continue;
			const std::string p = dir + "/" + rel;

			if ((rel.compare(0, 9, "negative/") == 0) || ((rel.compare(0, 5, "bc6h/") == 0) && (rel.find("sfloat") != std::string::npos)))
			{
				// Not supported (BC4/BC5 SNORM, BC6H SFLOAT): init() must reject the file, quietly.
				if (case_begin("ktx2bc/rejected/%s", rel.c_str()))
				{
					bytes kdata;
					basist::ktx2_transcoder k;
					if (!read_whole_file(p, kdata))
						case_fail("can't read the file");
					else if (k.init(kdata.data(), kdata.size_u32()))
						case_fail("init() accepted it");
					case_end();
				}
				continue;
			}

			if (case_begin("ktx2bc/vs_dds/%s", rel.c_str()))
			{
				check_one_file(p, rel);
				case_end();
			}

			if ((rel.compare(0, 15, "bc1_rgb_3color/") == 0) && (case_begin("ktx2bc/bc1_rgb_reference/%s", rel.c_str())))
			{
				check_bc1_rgb_oracles(p);
				case_end();
			}

			if ((misuse_file.empty()) && (rel.find("bc7_") != std::string::npos) && (rel.find("128x128_nomip_unorm.ktx2") != std::string::npos))
				misuse_file = p;
			if ((bc6h_misuse_file.empty()) && (rel.compare(0, 5, "bc6h/") == 0))
				bc6h_misuse_file = p;
		}

		if (misuse_file.empty())
			setup_fail("ktx2bc: no bc7 128x128_nomip_unorm file for the misuse cases");
		else
			check_misuse_bc(misuse_file);

		// BC6H: an LDR target, ASTC HDR 6x6 (no texel -> 6x6 encoder) and a cropped pixel pitch are caller errors; nothing is written.
		if (bc6h_misuse_file.empty())
			setup_fail("ktx2bc: no bc6h/ file for the BC6H misuse cases");
		else
		{
			bytes kdata;
			if (read_whole_file(bc6h_misuse_file, kdata))
			{
				struct bcase { const char* m_name; transcoder_texture_format m_fmt; int m_pitch_less; };
				const bcase bcases[] = { { "bc6h_ldr_target", RGBA32, 0 }, { "bc6h_astc_hdr_6x6", transcoder_texture_format::cTFASTC_HDR_6x6_RGBA, 0 },
					{ "bc6h_cropped_pitch", transcoder_texture_format::cTFRGB_HALF, 1 } };
				for (const bcase& bc : bcases)
				{
					if (!case_begin("ktx2bc/misuse/%s", bc.m_name))
						continue;
					basist::ktx2_transcoder k;
					if ((!k.init(kdata.data(), kdata.size_u32())) || (!k.start_transcoding()))
						case_fail("didn't open");
					else
					{
						const uint32_t w = k.get_width(), h = k.get_height();
						const uint32_t units = basisu::maximum<uint32_t>(w * h, ((w + 5) / 6) * ((h + 5) / 6));
						guarded g;
						g.init((size_t)units * 16, 0xA5);
						if (k.transcode_image_level(0, 0, 0, g.data(), units, bc.m_fmt, 0, bc.m_pitch_less ? (w - 1) : 0, 0))
							case_fail("the misuse succeeded");
						expect_caller_error("basisu_ktx2_bc_transcoder.inl|basisu_transcoder.cpp", "transcode_bc_image_level", 1, 2);
						if (!g.untouched())
							case_fail("wrote to the output buffer");
					}
					case_end();
				}
			}
		}
	}
}
