// File: at_golden.cpp - basisu_api_test goldens (--full): the tracked files in test_files/ transcoded to every supported target, compared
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

// against test_files/api_test_goldens.txt. Encoder output differs between compilers, so only checked-in files can have goldens.
// One row per (file, target, flags): "<file> <target> <flags> <result> <hash> [<alternate hash>]". The hash is FNV-1a 64 of the outputs of
// every level/layer/face, in order (default layout, buffers prefilled with 0). An alternate hash is only for ETC2 RGBA and ETC2 RGB rows whose
// output differs with BASISD_SUPPORT_FULL_ETC2_ENCODER=0 (their etc1f color blocks match the row with cDecodeFlagsNoFullETC2Encoder added, whose
// hash is the alternate). A build with etc2f must match the primary hash; a build without it, the alternate.
// Disable FP contraction before any header includes.
#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(_MSC_VER)
#pragma fp_contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#endif

#include "api_test.h"
#include <map>
#include <math.h>
#include <thread>

using namespace basist;

// etc2f exists when the transcoder is built with XUASTC and BASISD_SUPPORT_FULL_ETC2_ENCODER (as in at_etc1valid.cpp).
#if BASISD_SUPPORT_XUASTC && (!defined(BASISD_SUPPORT_FULL_ETC2_ENCODER) || BASISD_SUPPORT_FULL_ETC2_ENCODER)
#define AT_GOLDEN_HAVE_ETC2F 1
#else
#define AT_GOLDEN_HAVE_ETC2F 0
#endif

namespace at
{
	static const char* g_golden_files[] = { "kodim01.ktx2", "kodim23.ktx2", "lake_xuastc_arith.ktx2", "lake_xuastc_zstd.ktx2", "kodim01.dds", "texarray_alpha_0.dds", "uastc_kodim23_256.ktx2",
		"alpha32_etc1s.ktx2", "alpha32_uastc.ktx2", "alpha32_xuastc4x4.ktx2", "alpha32_xuastc10x8.ktx2", "alpha32_astc4x4.ktx2", "alpha32_xubc7.ktx2", "forcealpha32_uastc.ktx2" };

	// The alpha files (32x32 with mips, real varying alpha; forcealpha32_uastc.ktx2: -force_alpha, all-255 alpha): pinned for the channel targets'
	// defaults (BC5/RG11: R,A, as files with alpha) and cDecodeFlagsTranscodeAlphaDataToOpaqueFormats (BC4/R11 and the opaque targets it reaches
	// from alpha), flags 0 and with that flag, on those targets only.
	static bool golden_alpha_file(const char* pFile) { return (!strncmp(pFile, "alpha32_", 8)) || (!strncmp(pFile, "forcealpha32_", 13)); }
	static bool golden_alpha_target(transcoder_texture_format fmt)
	{
		switch (fmt)
		{
		case transcoder_texture_format::cTFBC4_R: case transcoder_texture_format::cTFETC2_EAC_R11: case transcoder_texture_format::cTFBC5_RG:
		case transcoder_texture_format::cTFETC2_EAC_RG11: case transcoder_texture_format::cTFETC1_RGB: case transcoder_texture_format::cTFBC1_RGB:
			return true;
		default:
			return false;
		}
	}

	static bool read_file(const std::string& path, bytes& data)
	{
		return basisu::read_file_to_vec(path.c_str(), data) && data.size();
	}

	static std::string dir_of(const std::string& path)
	{
		const size_t p = path.find_last_of("/\\");
		return (p == std::string::npos) ? std::string(".") : path.substr(0, p);
	}

	// The test_files directory with the tracked files: test_files/ in ., .. or <exe dir>/.. (the first one that has them).
	std::string test_files_dir()
	{
		for (const std::string& dir : { std::string("."), std::string(".."), dir_of(self_exe()) + "/.." })
		{
			bytes data;
			if (read_file(dir + "/test_files/" + g_golden_files[0], data))
				return dir + "/test_files";
		}
		return std::string();
	}

	// Every level/layer/face of the file to fmt. Returns true if every transcode succeeded. Each one runs twice, into buffers prefilled with 0
	// and 0x32: a success must succeed again and write every byte.
	static bool hash_all(bool dds, ktx2_transcoder& k, dds_transcoder& d, transcoder_texture_format fmt, uint32_t flags, uint64_t& hash)
	{
		const uint32_t levels = dds ? d.get_levels() : k.get_levels(), layers = basisu::maximum<uint32_t>(dds ? d.get_layers() : k.get_layers(), 1);
		const uint32_t faces = dds ? d.get_faces() : k.get_faces();
		bool all_ok = true;
		hash = fnv1a64(nullptr, 0);
		for (uint32_t level = 0; level < levels; level++)
			for (uint32_t layer = 0; layer < layers; layer++)
				for (uint32_t face = 0; face < faces; face++)
				{
					ktx2_image_level_info info;
					if (!(dds ? d.get_image_level_info(info, level, layer, face) : k.get_image_level_info(info, level, layer, face)))
						return false;
					const uint32_t units = out_units(fmt, info.m_orig_width, info.m_orig_height);
					guarded g[2];
					bool ok[2];
					for (uint32_t i = 0; i < 2; i++)
					{
						g[i].init((size_t)units * unit_bytes(fmt), i ? 0x32 : 0);
						ok[i] = dds ? d.transcode_image_level(level, layer, face, g[i].data(), units, fmt, flags) :
							k.transcode_image_level(level, layer, face, g[i].data(), units, fmt, flags);
						if (!g[i].guard_ok())
							case_fail("level %u layer %u face %u: wrote past the end of the output buffer", level, layer, face);
					}
					if (ok[0] != ok[1])
						case_fail("level %u layer %u face %u: the same transcode into another buffer returned %d, then %d", level, layer, face, ok[0], ok[1]);
					else if (ok[0])
						expect_all_written("transcode_image_level()", g[0].payload(), g[1].payload(), g[0].m_size);
					all_ok = ok[0] && all_ok;
					const bytes out = g[0].payload();
					if (ok[0])
					{
						expect_bc3_four_color("transcode_image_level()", fmt, out);
						expect_etc1_valid({ "(tracked file, see the case id)", dds ? "dds" : "ktx2", dds ? "DDS" : basis_get_tex_format_name(k.get_basis_tex_format()), flags,
							(int)level, (int)layer, (int)face }, fmt, out.data(), out.size(), info.m_orig_width, info.m_orig_height);
					}
					hash = fnv1a64(out.data(), out.size(), hash);
				}
		return all_ok;
	}

	// ---- --golden-dump: per-image quality, so an x87/FMA build's expected output differences can be checked against the reference build
	// (api_test/compare_golden_dumps.py). Every level/layer/face of every golden row is decoded and compared with ONE reference image per
	// level/layer/face, the same in both builds: the reference build's RGBA32 output of the file (flags 0). The reference build writes those
	// (<dir>/<file>_L<level>_Y<layer>_F<face>.rgba: uint32 width, height, then RGBA8); a test build reads them with --golden-ref <that dir>
	// (without it, its own RGBA32 output, for a reference run). So RGBA32 rows measure how far this build's decode is from the reference
	// build's, and the other rows measure each target's re-encode against the same image in both builds.
	// Each line: "<key> <PSNR dB> <worst 4x4 block PSNR dB> <pixels>". The channels: RGBA for targets with alpha (RGB if the reference image's
	// alpha is constant), RGB without, R for the 1-channel targets, R and G for the 2-channel ones (BC5, EAC RG11).
	static std::vector<std::string> g_dump_lines;

	void golden_dump_add(const std::string& key, double psnr, double worst_block_psnr, uint32_t pixels)
	{
		if (!g_opts.m_golden_dump.size())
			return;
		std::string k = key;
		for (char& c : k)
			c = (c == ' ') ? '/' : c;
		char buf[96];
		snprintf(buf, sizeof(buf), " %.4f %.4f %u", psnr, worst_block_psnr, pixels);
		g_dump_lines.push_back(k + buf);
	}

	void golden_dump_write()
	{
		if ((!g_opts.m_golden_dump.size()) || (g_opts.m_list))
			return;
		std::string text = std::string("# basisu_api_test --golden-dump: <key> <PSNR dB> <worst 4x4 block PSNR dB> <pixels>\n# fp variant: ") +
			(fp_variant() ? fp_variant() : "reference") + "\n# reference images: " + (g_opts.m_golden_ref.size() ? g_opts.m_golden_ref : std::string("own")) + "\n";
		for (const std::string& l : g_dump_lines)
			text += l + "\n";
		const std::string path = g_opts.m_golden_dump + "/golden_psnr.txt";
		if (!basisu::write_data_to_file(path.c_str(), text.data(), text.size()))
			setup_fail("--golden-dump: can't write %s", path.c_str());
		else
			printf("Wrote %s (%u rows)\n", path.c_str(), (uint32_t)g_dump_lines.size());
	}

	static uint32_t dump_channels(transcoder_texture_format fmt, bool has_alpha, bool is_bc_or_dds, uint32_t flags,
		const basisu::image& ref, uint32_t (&img_chans)[4], uint32_t (&ref_chans)[4])
	{
		const bool alpha_to_opaque = has_alpha && ((flags & cDecodeFlagsTranscodeAlphaDataToOpaqueFormats) != 0);
		switch (fmt)
		{
		case transcoder_texture_format::cTFBC4_R: case transcoder_texture_format::cTFETC2_EAC_R11:
			img_chans[0] = 0;
			ref_chans[0] = ((!is_bc_or_dds) && alpha_to_opaque) ? 3 : 0;
			return 1;
		case transcoder_texture_format::cTFBC5_RG: case transcoder_texture_format::cTFETC2_EAC_RG11:
			img_chans[0] = 0; ref_chans[0] = 0;
			img_chans[1] = 1; ref_chans[1] = ((!is_bc_or_dds) && has_alpha) ? 3 : 1;
			return 2;
		default:
			break;
		}
		if ((!basis_transcoder_format_has_alpha(fmt)) && alpha_to_opaque)
		{
			img_chans[0] = 0; img_chans[1] = 1; img_chans[2] = 2;
			ref_chans[0] = 3; ref_chans[1] = 3; ref_chans[2] = 3;
			return 3;
		}
		for (uint32_t c = 0; c < 4; c++)
		{
			img_chans[c] = c;
			ref_chans[c] = c;
		}
		if (!basis_transcoder_format_has_alpha(fmt))
			return 3;
		// A constant alpha (e.g. an opaque image) would only inflate the PSNR.
		const uint8_t a0 = ref.get_total_pixels() ? ref(0, 0).a : 0;
		for (uint32_t y = 0; y < ref.get_height(); y++)
			for (uint32_t x = 0; x < ref.get_width(); x++)
				if (ref(x, y).a != a0)
					return 4;
		return 3;
	}

	static double psnr_of(double sse, double values)
	{
		return (sse <= 0.0) ? 99.0 : basisu::minimum(99.0, 10.0 * log10(255.0 * 255.0 / (sse / values)));
	}

	// The PSNR of img against ref over the channels, and the PSNR of the worst 4x4 block (edge blocks clipped).
	static void dump_metrics(const basisu::image& img, const basisu::image& ref, const uint32_t* pImgChans, const uint32_t* pRefChans, uint32_t num_chans, double& psnr, double& worst)
	{
		double sse = 0, worst_mse = 0;
		for (uint32_t by = 0; by < img.get_height(); by += 4)
			for (uint32_t bx = 0; bx < img.get_width(); bx += 4)
			{
				double bsse = 0;
				uint32_t n = 0;
				for (uint32_t y = by; y < basisu::minimum(by + 4, img.get_height()); y++)
					for (uint32_t x = bx; x < basisu::minimum(bx + 4, img.get_width()); x++)
						for (uint32_t i = 0; i < num_chans; i++, n++)
						{
							const double d = (double)img(x, y)[pImgChans[i]] - (double)ref(x, y)[pRefChans[i]];
							bsse += d * d;
						}
				sse += bsse;
				worst_mse = basisu::maximum(worst_mse, bsse / n);
			}
		psnr = psnr_of(sse, (double)img.get_total_pixels() * num_chans);
		worst = psnr_of(worst_mse, 1.0);
	}

	// One level/layer/face of the file to fmt, decoded to RGBA8. False if the transcode fails or the target can't be decoded to RGBA8 (HDR targets).
	static bool dump_decode(bool dds, ktx2_transcoder& k, dds_transcoder& d, transcoder_texture_format fmt, uint32_t flags, uint32_t level,
		uint32_t layer, uint32_t face, basisu::image& img)
	{
		if (basis_transcoder_format_is_hdr(fmt))
			return false;
		ktx2_image_level_info info;
		if (!(dds ? d.get_image_level_info(info, level, layer, face) : k.get_image_level_info(info, level, layer, face)))
			return false;
		const uint32_t w = info.m_orig_width, h = info.m_orig_height, units = out_units(fmt, w, h);
		bytes out((size_t)units * unit_bytes(fmt), 0);
		if (!(dds ? d.transcode_image_level(level, layer, face, out.data(), units, fmt, flags) : k.transcode_image_level(level, layer, face, out.data(), units, fmt, flags)))
			return false;
		if (basis_transcoder_format_is_uncompressed(fmt))
		{
			img.resize(w, h);
			for (uint32_t y = 0; y < h; y++)
				for (uint32_t x = 0; x < w; x++)
				{
					const uint32_t i = x + y * w;
					uint16_t v = 0;
					if (fmt != transcoder_texture_format::cTFRGBA32)
						memcpy(&v, out.data() + (size_t)i * 2, 2);
					switch (fmt)
					{
					case transcoder_texture_format::cTFRGBA32: memcpy(&img(x, y), out.data() + (size_t)i * 4, 4); break;
					case transcoder_texture_format::cTFRGB565: img(x, y).set(((v >> 11) & 31) * 255 / 31, ((v >> 5) & 63) * 255 / 63, (v & 31) * 255 / 31, 255); break;
					case transcoder_texture_format::cTFBGR565: img(x, y).set((v & 31) * 255 / 31, ((v >> 5) & 63) * 255 / 63, ((v >> 11) & 31) * 255 / 31, 255); break;
					case transcoder_texture_format::cTFRGBA4444: img(x, y).set(((v >> 12) & 15) * 17, ((v >> 8) & 15) * 17, ((v >> 4) & 15) * 17, (v & 15) * 17); break;
					default: return false;
					}
				}
			return true;
		}
		basisu::gpu_image gi(basis_get_basisu_texture_format(fmt), w, h);
		if (gi.get_size_in_bytes() != out.size())
			return false;
		memcpy(gi.get_ptr(), out.data(), out.size());
		return gi.unpack(img, false);
	}

	static std::string dump_image_name(const char* pFile, uint32_t level, uint32_t layer, uint32_t face)
	{
		char buf[256];
		snprintf(buf, sizeof(buf), "%s_L%u_Y%u_F%u.rgba", pFile, level, layer, face);
		return buf;
	}

	static void dump_write_image(const std::string& path, const basisu::image& img)
	{
		bytes data(8 + img.get_total_pixels() * 4);
		const uint32_t wh[2] = { img.get_width(), img.get_height() };
		memcpy(data.data(), wh, 8);
		memcpy(data.data() + 8, img.get_ptr(), img.get_total_pixels() * 4);
		if (!basisu::write_data_to_file(path.c_str(), data.data(), data.size()))
			setup_fail("--golden-dump: can't write %s", path.c_str());
	}

	static bool dump_read_image(const std::string& path, basisu::image& img)
	{
		bytes data;
		if (!read_file(path, data) || (data.size() < 8))
			return false;
		uint32_t wh[2];
		memcpy(wh, data.data(), 8);
		if ((uint64_t)wh[0] * wh[1] * 4 + 8 != data.size())
			return false;
		img.resize(wh[0], wh[1]);
		memcpy(img.get_ptr(), data.data() + 8, data.size() - 8);
		return true;
	}

	void check_golden()
	{
		if ((!g_opts.full()) || (!group_enabled("golden")))
			return;

		// Canonical feature check before allowing --golden-write (refuse partial-feature or filtered runs so canonical goldens are never truncated).
		if (g_opts.m_golden_write)
		{
			if ((g_opts.m_filter.size()) || (g_opts.m_case.size()))
			{
				setup_fail("--golden-write refused: cannot be combined with --filter or --case");
				return;
			}
#if defined(BASISU_SUPPORT_WEBP)
			const bool have_webp_canonical = (BASISU_SUPPORT_WEBP != 0);
#else
			const bool have_webp_canonical = true;
#endif
			if ((!BASISD_SUPPORT_XUASTC) || (!BASISD_SUPPORT_IMAGE_INPUT) || (!BASISD_SUPPORT_HDR_IMAGE_INPUT) ||
				(!BASISD_SUPPORT_IMAGE_DECODER_WUFFS) || (!have_webp_canonical) || (!AT_GOLDEN_HAVE_ETC2F))
			{
				setup_fail("--golden-write refused: partial-feature build (XUASTC=%d IMAGE_INPUT=%d HDR_IMAGE_INPUT=%d WUFFS=%d WEBP=%d FULL_ETC2=%d) cannot write canonical goldens",
					(int)BASISD_SUPPORT_XUASTC, (int)BASISD_SUPPORT_IMAGE_INPUT, (int)BASISD_SUPPORT_HDR_IMAGE_INPUT,
					(int)BASISD_SUPPORT_IMAGE_DECODER_WUFFS, (int)have_webp_canonical, (int)AT_GOLDEN_HAVE_ETC2F);
				return;
			}
		}

		const std::string data_dir = test_files_dir();
		if (!data_dir.size())
		{
			setup_fail("test_files/%s not found in ., .. or <exe dir>/..", g_golden_files[0]);
			return;
		}

		// --golden, else test_files/api_test_goldens.txt. --list needs no goldens file. A build with etc2f matches (and --golden-write writes) the
		// primary hash only, plus the cDecodeFlagsNoFullETC2Encoder twin's hash as the alternate when it differs. A build without etc2f can't
		// compute the primary of a row with an alternate: it matches the alternate (or a single-hash row's hash) and --golden-write keeps the row.
		const bool have_etc2f = (AT_GOLDEN_HAVE_ETC2F != 0);
		const std::string path = g_opts.m_golden.size() ? g_opts.m_golden : (data_dir + "/api_test_goldens.txt");
		std::map<std::string, std::string> expected;	// "<file> <target> <flags>" -> "<result> <hash> [<alternate hash>]"
		bytes text;
		const bool have_file = read_file(path, text);
		if ((!have_file) && (!g_opts.m_golden_write) && (!g_opts.m_list))
		{
			setup_fail("the goldens file %s can't be read (pass --golden <file>)", path.c_str());
			return;
		}
		const std::string all = std::string((const char*)text.data(), text.size()) + "\n";
		for (size_t a = 0, b; (have_file) && ((b = all.find('\n', a)) != std::string::npos); a = b + 1)
		{
			std::string line = all.substr(a, b - a);
			if ((line.size()) && (line.back() == '\r'))
				line.pop_back();
			if ((!line.size()) || (line[0] == '#'))
				continue;
			size_t p = line.find(' ');
			p = (p == std::string::npos) ? p : line.find(' ', p + 1);
			p = (p == std::string::npos) ? p : line.find(' ', p + 1);
			if (p == std::string::npos)
			{
				setup_fail("bad line in %s: %s", path.c_str(), line.c_str());
				return;
			}
			// (A second row for a key would silently replace the first.)
			if (!expected.emplace(line.substr(0, p), line.substr(p + 1)).second)
			{
				setup_fail("duplicate line in %s: %s", path.c_str(), line.c_str());
				return;
			}
		}

		std::string out_text = "# basisu_api_test goldens (basisu_api_test --golden-write <this file>): <file> <target> <decode flags> <result> "
			"<FNV-1a 64 of every level/layer/face> [<alternate hash>]\n";
		uint32_t used = 0, exempt = 0;
		for (const char* pFile : g_golden_files)
		{
			bytes data;
			if (!read_file(data_dir + "/" + pFile, data))
			{
				setup_fail("tracked file %s/%s can't be read", data_dir.c_str(), pFile);
				continue;
			}
			const bool dds = strstr(pFile, ".dds") != nullptr;
			ktx2_transcoder k;
			dds_transcoder d;
			if (!(dds ? (d.init(data.data(), data.size_u32()) && d.start_transcoding()) : (k.init(data.data(), data.size_u32()) && k.start_transcoding())))
			{
				setup_fail("%s: init()/start_transcoding() failed", pFile);
				continue;
			}
			// --golden-dump: the reference image of each level/layer/face (the reference build's RGBA32 output with --golden-ref, else this
			// build's own, which is also written to the dump directory for a later --golden-ref run).
			const uint32_t dump_levels = dds ? d.get_levels() : k.get_levels(), dump_layers = basisu::maximum<uint32_t>(dds ? d.get_layers() : k.get_layers(), 1);
			const uint32_t dump_faces = dds ? d.get_faces() : k.get_faces();
			std::vector<basisu::image> dump_refs;
			if (g_opts.m_golden_dump.size())
			{
				for (uint32_t level = 0; level < dump_levels; level++)
					for (uint32_t layer = 0; layer < dump_layers; layer++)
						for (uint32_t face = 0; face < dump_faces; face++)
						{
							basisu::image own, ref;
							if (!dump_decode(dds, k, d, transcoder_texture_format::cTFRGBA32, 0, level, layer, face, own))
								setup_fail("--golden-dump: %s level %u layer %u face %u: RGBA32 transcode failed", pFile, level, layer, face);
							dump_write_image(g_opts.m_golden_dump + "/" + dump_image_name(pFile, level, layer, face), own);
							if ((g_opts.m_golden_ref.size()) && ((!dump_read_image(g_opts.m_golden_ref + "/" + dump_image_name(pFile, level, layer, face), ref)) ||
								(ref.get_width() != own.get_width()) || (ref.get_height() != own.get_height())))
								setup_fail("--golden-ref: %s/%s missing or the wrong size", g_opts.m_golden_ref.c_str(), dump_image_name(pFile, level, layer, face).c_str());
							dump_refs.push_back(g_opts.m_golden_ref.size() ? ref : own);
						}
			}

			// XUASTC/ASTC also with the high quality BC7 path, without and with forced deblocking.
			std::vector<uint32_t> flag_sets = { 0 };
			const bool alpha_file = golden_alpha_file(pFile);
			if (alpha_file)
				flag_sets = { 0, cDecodeFlagsTranscodeAlphaDataToOpaqueFormats };
			else if ((!dds) && ((basis_tex_format_is_xuastc_ldr(k.get_basis_tex_format())) || (basis_tex_format_is_astc_ldr(k.get_basis_tex_format()))))
				flag_sets = { 0, cDecodeFlagsHighQuality, cDecodeFlagsNoDeblockFiltering, cDecodeFlagsForceDeblockFiltering };
			// UASTC LDR 4x4 also with the high quality path (BC1/BC3/BC4/BC5/EAC/PVRTC1, and etc2f's higher quality level for ETC2 RGBA and ETC2 RGB).
			else if ((!dds) && (k.get_basis_tex_format() == basis_tex_format::cUASTC_LDR_4x4))
				flag_sets = { 0, cDecodeFlagsHighQuality };
			// ETC1S with cDecodeFlagsETC1SHighQualityChromaFiltering (ETC1S chroma filtering: BC7, BC1, BC3, opaque ASTC 4x4, ETC2 RGBA, ETC2 RGB and RGBA32;
			// RGB565/BGR565/RGBA4444 rows equal the flag 0 rows), and with cDecodeFlagsHighQuality, which has no effect on ETC1S: every such row equals the
			// flag 0 row.
			else if ((!dds) && (k.get_basis_tex_format() == basis_tex_format::cETC1S))
				flag_sets = { 0, cDecodeFlagsHighQuality, cDecodeFlagsETC1SHighQualityChromaFiltering };

			for (uint32_t f = 0; f < (uint32_t)transcoder_texture_format::cTFTotalTextureFormats; f++)
			{
				const transcoder_texture_format fmt = (transcoder_texture_format)f;
				if (!(dds ? d.is_transcode_format_supported(fmt) : basis_is_format_supported(fmt, k.get_basis_tex_format())))
				{
					// A target compiled out on purpose: its rows are exempt from golden/all_rows_used.
					if (golden_target_compiled_out(fmt, (!dds) && (k.get_basis_tex_format() == basis_tex_format::cETC1S)))
					{
						const std::string prefix = std::string(pFile) + " " + fmt_name(fmt) + " ";
						for (const auto& e : expected)
							exempt += (e.first.compare(0, prefix.size(), prefix) == 0);
					}
					continue;
				}
				if ((alpha_file) && (!golden_alpha_target(fmt)))
					continue;
				// ETC2 RGBA and ETC2 RGB also with cDecodeFlagsNoFullETC2Encoder added to each flag set (etc1f color blocks): the same output as transcoders
				// built without etc2f, so these rows' hashes are the alternate hashes of the rows without it.
				const bool etc2_target = (fmt == transcoder_texture_format::cTFETC2_RGBA) || (fmt == transcoder_texture_format::cTFETC2_RGB);
				std::vector<uint32_t> fmt_flag_sets = flag_sets;
				if (etc2_target)
				{
					for (uint32_t flags : flag_sets)
						fmt_flag_sets.push_back(flags | cDecodeFlagsNoFullETC2Encoder);
				}

				for (uint32_t flags : fmt_flag_sets)
				{
					char key[256];
					snprintf(key, sizeof(key), "%s %s %u", pFile, fmt_name(fmt), flags);
					if (!case_begin("golden/%s/%s/%u", pFile, fmt_name(fmt), flags))
						continue;
					uint64_t hash = 0;
					const bool ok = hash_all(dds, k, d, fmt, flags, hash);
					// --golden-dump: every level/layer/face of the row against its reference image. dumped: all of them could be measured.
					bool dumped = false;
					if ((ok) && (g_opts.m_golden_dump.size()) && (dump_refs.size() == (size_t)dump_levels * dump_layers * dump_faces))
					{
						dumped = true;
						uint32_t idx = 0;
						for (uint32_t level = 0; level < dump_levels; level++)
							for (uint32_t layer = 0; layer < dump_layers; layer++)
								for (uint32_t face = 0; face < dump_faces; face++, idx++)
								{
									const basisu::image& ref = dump_refs[idx];
									basisu::image img;
									uint32_t img_chans[4], ref_chans[4];
									if ((!dump_decode(dds, k, d, fmt, flags, level, layer, face, img)) || (img.get_width() != ref.get_width()) || (img.get_height() != ref.get_height()))
									{
										dumped = false;
										continue;
									}
									const bool file_alpha = dds ? d.get_has_alpha() : k.get_has_alpha();
									const bool is_bc_or_dds = dds || basis_tex_format_is_bc(k.get_basis_tex_format());
									double psnr = 0, worst = 0;
									const uint32_t nch = dump_channels(fmt, file_alpha, is_bc_or_dds, flags, ref, img_chans, ref_chans);
									dump_metrics(img, ref, img_chans, ref_chans, nch, psnr, worst);
									char lkey[320];
									snprintf(lkey, sizeof(lkey), "golden/%s/L%u/Y%u/F%u", key, level, layer, face);
									golden_dump_add(lkey, psnr, worst, img.get_total_pixels());
								}
					}
					char got[64];
					snprintf(got, sizeof(got), "%d %016llx", ok, (unsigned long long)hash);

					// "<result> <hash> [<alternate hash>]": got must match the result and the primary hash (with etc2f), or the alternate hash (without
					// etc2f; a single-hash row's alternate is its hash), so a stale primary or a silent fallback to etc1f fails.
					auto it = expected.find(key);
					const std::string e = (it != expected.end()) ? it->second : std::string();
					const std::string primary = e.substr(0, 18);
					const std::string alt = (e.size() > 19) ? e.substr(0, 2) + e.substr(19) : e;
					const bool match = (it != expected.end()) && (have_etc2f ? (primary == got) : (alt == got));

					// ETC2 RGBA and ETC2 RGB rows without cDecodeFlagsNoFullETC2Encoder: the alternate hash (if any) must be the output with it (a build
					// without etc2f), and --golden-write writes it as the alternate.
					char twin[64] = "";
					if ((etc2_target) && (!(flags & cDecodeFlagsNoFullETC2Encoder)))
					{
						uint64_t twin_hash = 0;
						const bool twin_ok = hash_all(dds, k, d, fmt, flags | cDecodeFlagsNoFullETC2Encoder, twin_hash);
						snprintf(twin, sizeof(twin), "%d %016llx", twin_ok, (unsigned long long)twin_hash);
					}
					const bool twin_differs = (twin[0]) && (strcmp(twin, got) != 0);

					if (g_opts.m_golden_write)
						out_text += std::string(key) + " " + (((match) && (!have_etc2f)) ? e : (std::string(got) + (twin_differs ? std::string(twin + 1) : std::string()))) + "\n";
					else if (it == expected.end())
						case_fail("no golden row for \"%s\" (got %s)", key, got);
					else
					{
						used++;
						// Same result, different hash: an x87/FMA build's expected output difference (its quality is checked with --golden-dump);
						// a different result (a transcode that now fails, or succeeds) is always a failure.
						if ((!match) && (e.size() >= 1) && (got[0] == e[0]))
						{
							// With --golden-dump an expected difference must be measurable (its quality is the only check left).
							if ((fp_variant()) && (g_opts.m_golden_dump.size()) && (!dumped))
								case_fail("got %s, golden %s: an expected %s output difference that --golden-dump can't measure (e.g. an HDR target)", got, e.c_str(), fp_variant());
							else
								case_expected_diff("got %s, golden %s", got, e.c_str());
						}
						else if (!match)
							case_fail("got %s, golden %s", got, e.c_str());
						else if ((twin[0]) && (e.size() > 19) && (alt != twin))
						{
							// Same result, different hash: on an x87/FMA build the cDecodeFlagsNoFullETC2Encoder output can legitimately
							// round differently from the reference build that wrote the alternate hash (that output is checked on its own,
							// with --golden-dump quality, as the "/4096" row). case_expected_diff() fails on a reference build.
							if ((twin[0] == alt[0]) && (fp_variant()))
								case_expected_diff("the alternate hash of \"%s\" isn't the output with cDecodeFlagsNoFullETC2Encoder (%s)", key, twin);
							else
								case_fail("the alternate hash of \"%s\" isn't the output with cDecodeFlagsNoFullETC2Encoder (%s)", key, twin);
						}
					}
					case_end();
				}
			}
		}

		// Helper: verify or record a 3-token golden row "<col1> <col2> <col3>" -> "<result> <fnv1a64> [<alt_fnv1a64>]"
		auto check_golden_row = [&](const char* pKey, const char* pGot, const char* pTwin, bool dumped)
		{
			auto it = expected.find(pKey);
			const std::string e = (it != expected.end()) ? it->second : std::string();
			const std::string primary = e.substr(0, 18);
			const std::string alt = (e.size() > 19) ? e.substr(0, 2) + e.substr(19) : e;
			const bool match = (it != expected.end()) && (have_etc2f ? (primary == pGot) : (alt == pGot));
			const bool twin_differs = (pTwin && pTwin[0]) && (strcmp(pTwin, pGot) != 0);

			if (g_opts.m_golden_write)
				out_text += std::string(pKey) + " " + (((match) && (!have_etc2f)) ? e : (std::string(pGot) + (twin_differs ? std::string(pTwin + 1) : std::string()))) + "\n";
			else if (it == expected.end())
				case_fail("no golden row for \"%s\" (got %s)", pKey, pGot);
			else
			{
				used++;
				if ((!match) && (e.size() >= 1) && (pGot[0] == e[0]))
				{
					if ((fp_variant()) && (g_opts.m_golden_dump.size()) && (!dumped))
						case_fail("got %s, golden %s: an expected %s output difference that --golden-dump can't measure", pGot, e.c_str(), fp_variant());
					else
						case_expected_diff("got %s, golden %s", pGot, e.c_str());
				}
				else if (!match)
					case_fail("got %s, golden %s", pGot, e.c_str());
				else if ((pTwin && pTwin[0]) && (e.size() > 19) && (alt != pTwin))
				{
					if ((pTwin[0] == alt[0]) && (fp_variant()))
						case_expected_diff("the alternate hash of \"%s\" isn't the non-etc2f output (%s)", pKey, pTwin);
					else
						case_fail("the alternate hash of \"%s\" isn't the non-etc2f output (%s)", pKey, pTwin);
				}
			}
		};

		BASISU_NOTE_UNUSED(check_golden_row);

		auto count_exempt_prefix = [&](const std::string& prefix)
		{
			for (const auto& e : expected)
				exempt += (e.first.compare(0, prefix.size(), prefix) == 0);
		};
		BASISU_NOTE_UNUSED(count_exempt_prefix);

		auto build_thread_sweep = []() -> std::vector<uint32_t>
		{
#if (defined(__wasi__) && !BASISU_WASI_THREADS) || (defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__))
			return std::vector<uint32_t>();
#else
			uint32_t hw = std::thread::hardware_concurrency();
			if (hw < 2u)
				return std::vector<uint32_t>();
			const uint32_t max_t = basisu::minimum<uint32_t>(hw, 32u);
			std::vector<uint32_t> counts;
			static const uint32_t s_cands[] = { 1u, 2u, 3u, 4u, 8u, 16u, 32u };
			for (uint32_t c : s_cands)
				if (c <= max_t)
					counts.push_back(c);
			if (counts.empty() || (counts.back() != max_t))
				counts.push_back(max_t);
			return counts;
#endif
		};
		BASISU_NOTE_UNUSED(build_thread_sweep);

		auto decode_block_to_image = [](transcoder_texture_format fmt, const bytes& data, uint32_t w, uint32_t h, basisu::image& out_img) -> bool
		{
			if (basis_transcoder_format_is_hdr(fmt))
				return false;
			if (basis_transcoder_format_is_uncompressed(fmt))
			{
				if (fmt != transcoder_texture_format::cTFRGBA32)
					return false;
				if (data.size() < (size_t)w * h * 4u)
					return false;
				out_img.resize(w, h);
				memcpy(out_img.get_ptr(), data.data(), (size_t)w * h * 4u);
				return true;
			}
			basisu::gpu_image gi(basis_get_basisu_texture_format(fmt), w, h);
			if (gi.get_size_in_bytes() != data.size())
				return false;
			memcpy(gi.get_ptr(), data.data(), data.size());
			return gi.unpack(out_img, false);
		};
		BASISU_NOTE_UNUSED(decode_block_to_image);

		auto load_crop_ldr = [&](const char* pRelPath, uint32_t ox, uint32_t oy, uint32_t cw, uint32_t ch, basisu::image& out) -> bool
		{
			basisu::image full_img;
			if (!basisu::load_image((data_dir + "/" + pRelPath).c_str(), full_img))
				return false;
			if ((ox + cw > full_img.get_width()) || (oy + ch > full_img.get_height()))
				return false;
			out.resize(cw, ch);
			for (uint32_t y = 0; y < ch; y++)
				memcpy(&out(0, y), &full_img(ox, oy + y), (size_t)cw * 4u);
			return true;
		};
		BASISU_NOTE_UNUSED(load_crop_ldr);

		// =====================================================================
		// 1. basisu_rt_encode_image & basisu_rt_encode_image_etc1_rgb_a goldens
		// =====================================================================
#if BASISD_SUPPORT_XUASTC
		{
			enum { kGoldRT_ETC1X2 = 1000 };
			static const int s_rt_all13[13] =
			{
				(int)transcoder_texture_format::cTFBC1_RGB,
				(int)transcoder_texture_format::cTFBC2_RGBA,
				(int)transcoder_texture_format::cTFBC3_RGBA,
				(int)transcoder_texture_format::cTFBC4_R,
				(int)transcoder_texture_format::cTFBC5_RG,
				(int)transcoder_texture_format::cTFBC7_RGBA,
				(int)transcoder_texture_format::cTFETC1_RGB,
				kGoldRT_ETC1X2,
				(int)transcoder_texture_format::cTFETC2_RGB,
				(int)transcoder_texture_format::cTFETC2_RGBA,
				(int)transcoder_texture_format::cTFASTC_LDR_4x4_RGBA,
				(int)transcoder_texture_format::cTFETC2_EAC_R11,
				(int)transcoder_texture_format::cTFETC2_EAC_RG11
			};
			auto rt_target_name = [](int fid) -> const char*
			{
				return (fid == kGoldRT_ETC1X2) ? "ETC1_RGB_A" : fmt_name((transcoder_texture_format)fid);
			};
			auto rt_target_supported = [](int fid) -> bool
			{
				return basisu_rt_encode_is_format_supported((fid == kGoldRT_ETC1X2) ? transcoder_texture_format::cTFETC1_RGB : (transcoder_texture_format)fid);
			};
			auto rt_run = [](const basisu::image& src, int fid, const rt_encode_params& params, bytes& out, bytes& out2) -> bool
			{
				const uint32_t w = src.get_width(), h = src.get_height();
				const uint32_t nb = ((w + 3u) / 4u) * ((h + 3u) / 4u);
				const uint32_t bpb = (fid == kGoldRT_ETC1X2) ? 8u : basis_get_bytes_per_block_or_pixel((transcoder_texture_format)fid);
				guarded g1[2], g2[2];
				bool ok[2] = { false, false };
				for (uint32_t i = 0; i < 2; i++)
				{
					g1[i].init((size_t)nb * bpb, i ? 0x32 : 0);
					g2[i].init((fid == kGoldRT_ETC1X2) ? (size_t)nb * bpb : 0, i ? 0x32 : 0);
					if (fid == kGoldRT_ETC1X2)
						ok[i] = basisu_rt_encode_image_etc1_rgb_a(src.get_ptr(), w, h, 4, 0, g1[i].data(), nb, g2[i].data(), nb, params, 0);
					else
						ok[i] = basisu_rt_encode_image(src.get_ptr(), w, h, 4, 0, g1[i].data(), nb, (transcoder_texture_format)fid, params, 0);
					if (!g1[i].guard_ok() || !g2[i].guard_ok())
						case_fail("rt_encode wrote past the end of the output buffer");
				}
				if (ok[0] != ok[1])
					case_fail("rt_encode returned %d then %d across prefills", ok[0], ok[1]);
				else if (ok[0])
				{
					expect_all_written("basisu_rt_encode_image()", g1[0].payload(), g1[1].payload(), g1[0].m_size);
					if (fid == kGoldRT_ETC1X2)
						expect_all_written("basisu_rt_encode_image_etc1_rgb_a(A)", g2[0].payload(), g2[1].payload(), g2[0].m_size);
				}
				out = g1[0].payload();
				out2 = (fid == kGoldRT_ETC1X2) ? g2[0].payload() : bytes();
				return ok[0];
			};

			basisu::image kodim23_256x128, bicycle_128x128, bicycle_61x37;
			bool rt_imgs_ok = true;
			if (!g_opts.m_list)
			{
				rt_imgs_ok =
					load_crop_ldr("kodim23.png", 128, 128, 256, 128, kodim23_256x128) &&
					load_crop_ldr("bicycle_alpha.qoi", 100, 100, 128, 128, bicycle_128x128) &&
					load_crop_ldr("bicycle_alpha.qoi", 80, 80, 61, 37, bicycle_61x37);
				if (!rt_imgs_ok)
					setup_fail("golden/rtenc: failed loading kodim23.png or bicycle_alpha.qoi from %s", data_dir.c_str());
			}

			auto dump_rt_psnr = [&](const char* pKey, const basisu::image& src_img, const rt_encode_params& p, int fid, const bytes& out, const bytes& out2) -> bool
			{
				if (!g_opts.m_golden_dump.size())
					return false;
				// Apply swizzle to source for reference comparison
				uint8_t sw[4];
				rt_encode_resolve_swizzle(p, 4, (fid == kGoldRT_ETC1X2) ? transcoder_texture_format::cTFETC1_RGB : (transcoder_texture_format)fid, sw);
				basisu::image ref(src_img.get_width(), src_img.get_height());
				for (uint32_t y = 0; y < src_img.get_height(); y++)
					for (uint32_t x = 0; x < src_img.get_width(); x++)
					{
						uint8_t c[6] = { src_img(x, y).r, src_img(x, y).g, src_img(x, y).b, src_img(x, y).a, 0, 255 };
						ref(x, y).set(c[sw[0]], c[sw[1]], c[sw[2]], c[sw[3]]);
					}
				basisu::image dec;
				if (fid == kGoldRT_ETC1X2)
				{
					basisu::image d_rgb, d_a;
					if (!decode_block_to_image(transcoder_texture_format::cTFETC1_RGB, out, ref.get_width(), ref.get_height(), d_rgb) ||
						!decode_block_to_image(transcoder_texture_format::cTFETC1_RGB, out2, ref.get_width(), ref.get_height(), d_a))
						return false;
					dec = d_rgb;
					for (uint32_t y = 0; y < dec.get_height(); y++)
						for (uint32_t x = 0; x < dec.get_width(); x++)
							dec(x, y).a = d_a(x, y).g;
				}
				else
				{
					if (!decode_block_to_image((transcoder_texture_format)fid, out, ref.get_width(), ref.get_height(), dec))
						return false;
				}
				uint32_t img_ch[4] = { 0, 1, 2, 3 }, ref_ch[4] = { 0, 1, 2, 3 };
				uint32_t nch = 4;
				if (fid != kGoldRT_ETC1X2)
					nch = dump_channels((transcoder_texture_format)fid, true, true, 0, ref, img_ch, ref_ch);
				double psnr = 0, worst = 0;
				dump_metrics(dec, ref, img_ch, ref_ch, nch, psnr, worst);
				golden_dump_add(std::string("golden/") + pKey, psnr, worst, dec.get_total_pixels());
				return true;
			};

			auto run_rt_golden = [&](const char* pImgTag, const basisu::image& src_img, int fid, const char* pVarTag, const rt_encode_params& params)
			{
				char key[256];
				snprintf(key, sizeof(key), "rtenc:%s %s %s", pImgTag, rt_target_name(fid), pVarTag);
				if (!rt_target_supported(fid))
				{
					if (expected.count(key))
						exempt++;
					return;
				}
				if (!case_begin("golden/rtenc/%s/%s/%s", pImgTag, rt_target_name(fid), pVarTag))
					return;
				if (!rt_imgs_ok)
				{
					case_fail("source image not loaded");
					case_end();
					return;
				}
				bytes out, out2;
				const bool ok = rt_run(src_img, fid, params, out, out2);
				uint64_t h = fnv1a64(out.data(), out.size());
				if (fid == kGoldRT_ETC1X2)
					h = fnv1a64(out2.data(), out2.size(), h);
				char got[64];
				snprintf(got, sizeof(got), "%d %016llx", ok, (unsigned long long)h);

				char twin[64] = "";
				const bool etc2_full_row = ((fid == (int)transcoder_texture_format::cTFETC2_RGB) || (fid == (int)transcoder_texture_format::cTFETC2_RGBA)) && params.m_full_etc2;
				if (etc2_full_row)
				{
					rt_encode_params p_nf = params;
					p_nf.m_full_etc2 = false;
					bytes t_out, t_out2;
					const bool t_ok = rt_run(src_img, fid, p_nf, t_out, t_out2);
					const uint64_t th = fnv1a64(t_out.data(), t_out.size());
					snprintf(twin, sizeof(twin), "%d %016llx", t_ok, (unsigned long long)th);
				}

				const bool dumped = ok && dump_rt_psnr(key, src_img, params, fid, out, out2);
				check_golden_row(key, got, twin, dumped);
				case_end();
			};

			// All 13 targets default on kodim23_256x128 and bicycle_128x128
			rt_encode_params p_def;
			for (int fid : s_rt_all13)
				run_rt_golden("kodim23_256x128", kodim23_256x128, fid, "def", p_def);
			for (int fid : s_rt_all13)
				run_rt_golden("bicycle_128x128", bicycle_128x128, fid, "def", p_def);

			// HQ on the 8 formats where HQ differs (bicycle_128x128)
			rt_encode_params p_hq;
			p_hq.set_high_quality(true);
			static const int s_rt_hq8[8] =
			{
				(int)transcoder_texture_format::cTFBC1_RGB,
				(int)transcoder_texture_format::cTFBC2_RGBA,
				(int)transcoder_texture_format::cTFBC3_RGBA,
				(int)transcoder_texture_format::cTFBC7_RGBA,
				(int)transcoder_texture_format::cTFETC2_RGB,
				(int)transcoder_texture_format::cTFETC2_RGBA,
				(int)transcoder_texture_format::cTFETC2_EAC_R11,
				(int)transcoder_texture_format::cTFETC2_EAC_RG11
			};
			for (int fid : s_rt_hq8)
				run_rt_golden("bicycle_128x128", bicycle_128x128, fid, "hq", p_hq);

			// Special modes: BC7 exact opaque, m_full_etc2=false, swizzle BGRA & constants, non-div4 61x37
			{
				rt_encode_params p_eoa;
				p_eoa.m_bc7_exact_opaque_alpha = true;
				run_rt_golden("bicycle_128x128", bicycle_128x128, (int)transcoder_texture_format::cTFBC7_RGBA, "exact_opaque", p_eoa);

				rt_encode_params p_nf;
				p_nf.m_full_etc2 = false;
				run_rt_golden("bicycle_128x128", bicycle_128x128, (int)transcoder_texture_format::cTFETC2_RGB, "nofull_etc2", p_nf);
				run_rt_golden("bicycle_128x128", bicycle_128x128, (int)transcoder_texture_format::cTFETC2_RGBA, "nofull_etc2", p_nf);

				// Use color kodim23_256x128 for BGRA swizzle so R<->B swap is genuinely non-trivial (bicycle_128x128 is grayscale).
				rt_encode_params p_bgra;
				p_bgra.m_swizzle[0] = 2; p_bgra.m_swizzle[1] = 1; p_bgra.m_swizzle[2] = 0; p_bgra.m_swizzle[3] = 3;
				run_rt_golden("kodim23_256x128", kodim23_256x128, (int)transcoder_texture_format::cTFBC7_RGBA, "swiz_bgra", p_bgra);
				run_rt_golden("kodim23_256x128", kodim23_256x128, kGoldRT_ETC1X2, "swiz_bgra", p_bgra);
				if (case_begin("golden/rtenc/kodim23_256x128/swiz_bgra_differs"))
				{
					if (!rt_imgs_ok)
						case_fail("source images not loaded");
					else
					{
						for (int fid : { (int)transcoder_texture_format::cTFBC7_RGBA, (int)kGoldRT_ETC1X2 })
						{
							if (!rt_target_supported(fid))
								continue;
							bytes d1, d2, s1, s2;
							const bool ok_d = rt_run(kodim23_256x128, fid, p_def, d1, d2);
							const bool ok_s = rt_run(kodim23_256x128, fid, p_bgra, s1, s2);
							if (!ok_d || !ok_s || (same(d1, s1) && same(d2, s2)))
								case_fail("%s swiz_bgra output unexpectedly equals default!", rt_target_name(fid));
						}
					}
					case_end();
				}

				rt_encode_params p_const;
				p_const.m_swizzle[0] = 0; p_const.m_swizzle[1] = 3; p_const.m_swizzle[2] = 4; p_const.m_swizzle[3] = 5;
				run_rt_golden("bicycle_128x128", bicycle_128x128, (int)transcoder_texture_format::cTFBC5_RG, "swiz_ra01", p_const);
				run_rt_golden("bicycle_128x128", bicycle_128x128, (int)transcoder_texture_format::cTFETC2_EAC_RG11, "swiz_ra01", p_const);

				static const int s_np2_fmts[6] =
				{
					(int)transcoder_texture_format::cTFBC1_RGB,
					(int)transcoder_texture_format::cTFBC7_RGBA,
					(int)transcoder_texture_format::cTFASTC_LDR_4x4_RGBA,
					(int)transcoder_texture_format::cTFETC2_RGBA,
					kGoldRT_ETC1X2,
					(int)transcoder_texture_format::cTFETC2_EAC_RG11
				};
				for (int fid : s_np2_fmts)
					run_rt_golden("bicycle_61x37", bicycle_61x37, fid, "def", p_def);
			}

			// ST-vs-MT multi-thread-count sweep (1, 2, 3, 4, 8, ... up to default hardware threads)
			if (case_begin("golden/rtenc/mt_thread_sweep"))
			{
				const std::vector<uint32_t> sweep = build_thread_sweep();
				static const int s_mt_fmts[6] =
				{
					(int)transcoder_texture_format::cTFBC1_RGB,
					(int)transcoder_texture_format::cTFBC7_RGBA,
					(int)transcoder_texture_format::cTFASTC_LDR_4x4_RGBA,
					(int)transcoder_texture_format::cTFETC2_RGBA,
					(int)transcoder_texture_format::cTFETC2_EAC_RG11,
					kGoldRT_ETC1X2
				};
				if (sweep.empty())
					case_skip("single-threaded");
				else if (!rt_imgs_ok)
					case_fail("source images not loaded");
				else
				{
					// Collect ST baselines on kodim23_256x128 (2048 blocks) and verify against golden table
					std::vector<bytes> st1(6), st2(6);
					for (uint32_t i = 0; i < 6; i++)
					{
						if (!rt_target_supported(s_mt_fmts[i]))
							continue;
						rt_encode_params p_st;
						p_st.m_allow_job_pool = false;
						if (!rt_run(kodim23_256x128, s_mt_fmts[i], p_st, st1[i], st2[i]))
							case_fail("%s ST encode failed", rt_target_name(s_mt_fmts[i]));
						else if (!g_opts.m_golden_write)
						{
							uint64_t h = fnv1a64(st1[i].data(), st1[i].size());
							if (s_mt_fmts[i] == kGoldRT_ETC1X2)
								h = fnv1a64(st2[i].data(), st2[i].size(), h);
							char key[256], got[64];
							snprintf(key, sizeof(key), "rtenc:kodim23_256x128 %s def", rt_target_name(s_mt_fmts[i]));
							snprintf(got, sizeof(got), "1 %016llx", (unsigned long long)h);
							auto it = expected.find(key);
							if (it != expected.end())
							{
								const std::string& e = it->second;
								const std::string ref_s = have_etc2f ? e.substr(0, 18) : ((e.size() > 19) ? e.substr(0, 2) + e.substr(19) : e);
								if (ref_s != got)
									case_expected_diff("%s ST hash %s differs from golden %s", rt_target_name(s_mt_fmts[i]), got, ref_s.c_str());
							}
						}
					}
					for (uint32_t t : sweep)
					{
						basisu::job_pool jp(t);
						counting_pool cp(jp);
						basisu::transcoder_job_pool_scope scope(&cp);
						rt_encode_params p_mt;
						p_mt.m_allow_job_pool = true;
						const uint32_t exp_bands = rt_encode_bands(64, 32, t);
						const bool rt_can_band = (t >= 2u) && (2048ULL > (uint64_t)BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS) && g_rt_default_banding && (exp_bands >= 2u);
						for (uint32_t i = 0; i < 6; i++)
						{
							if (!rt_target_supported(s_mt_fmts[i]))
								continue;
							cp.m_tasks.store(0);
							bytes m1, m2;
							const bool ok = rt_run(kodim23_256x128, s_mt_fmts[i], p_mt, m1, m2);
							const uint64_t tasks = cp.m_tasks.load();
							if (!ok || !same(st1[i], m1) || !same(st2[i], m2))
								case_fail("%s with %u threads differs from ST (ok=%d)", rt_target_name(s_mt_fmts[i]), t, ok);
							if (rt_can_band && (tasks < 2u || tasks != (uint64_t)exp_bands * 2u))
							{
								// Note: rt_run runs twice (two prefills) -> 2 * exp_bands tasks
								case_fail("%s with %u threads queued %llu tasks, expected %u", rt_target_name(s_mt_fmts[i]), t, (unsigned long long)tasks, exp_bands * 2u);
							}
						}
					}
				}
				case_end();
			}
		}
#else
		count_exempt_prefix("rtenc:");
#endif

		// =====================================================================
		// 2. basist::image_transcoder goldens (Wuffs real files + raw RGBA32)
		// =====================================================================
#if BASISD_SUPPORT_IMAGE_INPUT
		{
			auto make_normal_map_64 = []() -> basisu::image
			{
				basisu::image img(64, 64);
				for (uint32_t y = 0; y < 64u; y++)
				{
					for (uint32_t x = 0; x < 64u; x++)
					{
						const float u = (static_cast<float>(x) + 0.5f) / 32.0f - 1.0f;
						const float v = (static_cast<float>(y) + 0.5f) / 32.0f - 1.0f;
						float nx = u * 0.72f, ny = v * 0.72f;
						if (fabsf(u) + fabsf(v) < 0.55f)
						{
							nx = (u >= 0.0f) ? 0.45f : -0.45f;
							ny = (v >= 0.0f) ? 0.45f : -0.45f;
						}
						const float nz2 = basisu::clamp<float>(1.0f - nx * nx - ny * ny, 0.04f, 1.0f);
						const float nz = sqrtf(nz2);
						const float inv_l = 1.0f / sqrtf(nx * nx + ny * ny + nz * nz);
						auto f2u8 = [](float val) -> uint8_t
						{
							const float c = basisu::clamp<float>(val, 0.0f, 255.0f);
							return static_cast<uint8_t>(static_cast<int>(c + 0.5f));
						};
						img(x, y).set(
							f2u8((nx * inv_l * 0.5f + 0.5f) * 255.0f),
							f2u8((ny * inv_l * 0.5f + 0.5f) * 255.0f),
							f2u8((nz * inv_l * 0.5f + 0.5f) * 255.0f),
							static_cast<uint8_t>((x * 3u + y * 5u) & 255u));
					}
				}
				return img;
			};

			auto imgtc_level_run = [](const image_transcoder& tc, transcoder_texture_format fmt, uint32_t flags,
				int sr, int sg, int sb, int sa, bool y_flip, bytes& out) -> bool
			{
				const uint32_t w = tc.get_width(), h = tc.get_height();
				const uint32_t units = out_units(fmt, w, h);
				const size_t sz = (size_t)units * unit_bytes(fmt);
				guarded g[2];
				bool ok[2] = { false, false };
				for (uint32_t i = 0; i < 2; i++)
				{
					g[i].init(sz, i ? 0x32 : 0);
					ok[i] = tc.transcode_image_level(g[i].data(), units, fmt, flags, 0, 0, sr, sg, sb, sa, libjpeg_decode_method::cAuto, y_flip);
					if (!g[i].guard_ok())
						case_fail("image_transcoder::transcode_image_level wrote past buffer");
				}
				if (ok[0] != ok[1])
					case_fail("image_transcoder::transcode_image_level returned %d then %d across prefills", ok[0], ok[1]);
				else if (ok[0])
					expect_all_written("image_transcoder::transcode_image_level()", g[0].payload(), g[1].payload(), g[0].m_size);
				out = g[0].payload();
				return ok[0];
			};

			auto imgtc_mip_run = [](const image_transcoder& tc, const image_mip_params& mp, bytes& out_concat,
				image_mip_chain_info* pOutInfo = nullptr, std::vector<bytes>* pOutLevels = nullptr) -> bool
			{
				image_mip_chain_info info;
				if (!tc.get_mip_chain_info(mp, info) || !info.m_total_levels)
					return false;
				std::vector<guarded> g[2];
				bool ok[2] = { false, false };
				for (uint32_t pass = 0; pass < 2; pass++)
				{
					g[pass].resize(info.m_total_levels);
					image_mip_level_dst dsts[cImageMaxMipLevels];
					for (uint32_t k = 0; k < info.m_total_levels; k++)
					{
						g[pass][k].init(info.m_levels[k].m_size_in_bytes, pass ? 0x32 : 0);
						dsts[k].m_pData = g[pass][k].data();
						dsts[k].m_size_in_blocks_or_pixels = info.m_levels[k].m_size_in_blocks_or_pixels;
						dsts[k].m_row_pitch_in_blocks_or_pixels = 0;
					}
					ok[pass] = tc.transcode_mip_chain(mp, dsts, info.m_total_levels);
					for (uint32_t k = 0; k < info.m_total_levels; k++)
						if (!g[pass][k].guard_ok())
							case_fail("image_transcoder::transcode_mip_chain level %u wrote past buffer", k);
				}
				if (ok[0] != ok[1])
					case_fail("image_transcoder::transcode_mip_chain returned %d then %d across prefills", ok[0], ok[1]);
				out_concat.clear();
				if (pOutLevels)
					pOutLevels->clear();
				for (uint32_t k = 0; k < info.m_total_levels; k++)
				{
					const bytes b0 = g[0][k].payload(), b1 = g[1][k].payload();
					if (ok[0])
						expect_all_written("image_transcoder::transcode_mip_chain()", b0, b1, b0.size());
					if (b0.size())
						out_concat.insert(out_concat.size(), b0.data(), b0.size());
					if (pOutLevels)
						pOutLevels->push_back(b0);
				}
				if (pOutInfo)
					*pOutInfo = info;
				return ok[0];
			};

			auto dump_imgtc_level_psnr = [&](const char* pKey, const image_transcoder& tc, transcoder_texture_format fmt, uint32_t flags,
				int sr, int sg, int sb, int sa, bool y_flip, const bytes& lvl_bytes) -> bool
			{
				if (!g_opts.m_golden_dump.size())
					return false;
				const uint32_t w = tc.get_width(), h = tc.get_height();
				bytes ref_rgba;
				if (!imgtc_level_run(tc, transcoder_texture_format::cTFRGBA32, 0, sr, sg, sb, sa, y_flip, ref_rgba) || (ref_rgba.size() < (size_t)w * h * 4u))
					return false;
				basisu::image own_ref(w, h), ref_img, dec;
				memcpy(own_ref.get_ptr(), ref_rgba.data(), (size_t)w * h * 4u);

				std::string safe = pKey;
				for (char& c : safe)
					if ((c == ' ') || (c == ':') || (c == '/'))
						c = '_';
				const std::string ref_fname = safe + ".rgba";
				dump_write_image(g_opts.m_golden_dump + "/" + ref_fname, own_ref);
				if (g_opts.m_golden_ref.size())
				{
					if (!dump_read_image(g_opts.m_golden_ref + "/" + ref_fname, ref_img) || (ref_img.get_width() != w) || (ref_img.get_height() != h))
					{
						setup_fail("--golden-ref: %s/%s missing or wrong size", g_opts.m_golden_ref.c_str(), ref_fname.c_str());
						return false;
					}
				}
				else
					ref_img = own_ref;

				if (!decode_block_to_image(fmt, lvl_bytes, w, h, dec))
					return false;
				uint32_t img_ch[4], ref_ch[4];
				const uint32_t nch = dump_channels(fmt, true, true, flags, ref_img, img_ch, ref_ch);
				double psnr = 0, worst = 0;
				dump_metrics(dec, ref_img, img_ch, ref_ch, nch, psnr, worst);
				golden_dump_add(std::string("golden/") + pKey, psnr, worst, dec.get_total_pixels());
				return true;
			};

			auto dump_imgtc_mip_psnr = [&](const char* pKey, const image_transcoder& tc, const image_mip_params& mp,
				const image_mip_chain_info& info, const std::vector<bytes>& levels) -> bool
			{
				if (!g_opts.m_golden_dump.size() || (levels.size() != info.m_total_levels))
					return false;
				image_mip_params rmp = mp;
				rmp.m_fmt = transcoder_texture_format::cTFRGBA32;
				rmp.m_decode_flags = 0;
				bytes dummy_concat;
				image_mip_chain_info ref_info;
				std::vector<bytes> ref_levels;
				if (!imgtc_mip_run(tc, rmp, dummy_concat, &ref_info, &ref_levels) || (ref_levels.size() != info.m_total_levels))
					return false;

				std::string safe = pKey;
				for (char& c : safe)
					if ((c == ' ') || (c == ':') || (c == '/'))
						c = '_';

				bool all_dumped = true;
				for (uint32_t k = 0; k < info.m_total_levels; k++)
				{
					const uint32_t lw = info.m_levels[k].m_width, lh = info.m_levels[k].m_height;
					if (ref_levels[k].size() < (size_t)lw * lh * 4u)
					{
						all_dumped = false;
						continue;
					}
					basisu::image own_ref(lw, lh), ref_img, dec;
					memcpy(own_ref.get_ptr(), ref_levels[k].data(), (size_t)lw * lh * 4u);
					char lfn[320];
					snprintf(lfn, sizeof(lfn), "%s_L%u.rgba", safe.c_str(), k);
					dump_write_image(g_opts.m_golden_dump + "/" + lfn, own_ref);
					if (g_opts.m_golden_ref.size())
					{
						if (!dump_read_image(g_opts.m_golden_ref + "/" + lfn, ref_img) || (ref_img.get_width() != lw) || (ref_img.get_height() != lh))
						{
							setup_fail("--golden-ref: %s/%s missing or wrong size", g_opts.m_golden_ref.c_str(), lfn);
							return false;
						}
					}
					else
						ref_img = own_ref;

					if (!decode_block_to_image(mp.m_fmt, levels[k], lw, lh, dec))
					{
						all_dumped = false;
						continue;
					}
					uint32_t img_ch[4], ref_ch[4];
					const uint32_t nch = dump_channels(mp.m_fmt, true, true, mp.m_decode_flags, ref_img, img_ch, ref_ch);
					double psnr = 0, worst = 0;
					dump_metrics(dec, ref_img, img_ch, ref_ch, nch, psnr, worst);
					char lkey[320];
					snprintf(lkey, sizeof(lkey), "golden/%s/L%u", pKey, k);
					golden_dump_add(lkey, psnr, worst, dec.get_total_pixels());
				}
				return all_dumped;
			};

			auto run_imgtc_level_golden = [&](const char* pSrcTag, const image_transcoder& tc, bool tc_ok, transcoder_texture_format fmt,
				const char* pVarTag, uint32_t flags, int sr, int sg, int sb, int sa, bool y_flip)
			{
				char key[256];
				snprintf(key, sizeof(key), "imgtc:%s %s %s", pSrcTag, fmt_name(fmt), pVarTag);
				if (tc_ok && !tc.is_transcode_format_supported(fmt))
				{
					if (expected.count(key))
						exempt++;
					return;
				}
				if (!case_begin("golden/imgtc/%s/%s/%s", pSrcTag, fmt_name(fmt), pVarTag))
					return;
				if (!tc_ok)
				{
					case_fail("image_transcoder init failed");
					case_end();
					return;
				}
				bytes out;
				const bool ok = imgtc_level_run(tc, fmt, flags, sr, sg, sb, sa, y_flip, out);
				char got[64];
				snprintf(got, sizeof(got), "%d %016llx", ok, (unsigned long long)fnv1a64(out.data(), out.size()));
				char twin[64] = "";
				const bool etc2_full_row = ((fmt == transcoder_texture_format::cTFETC2_RGB) || (fmt == transcoder_texture_format::cTFETC2_RGBA)) && ((flags & cDecodeFlagsNoFullETC2Encoder) == 0);
				if (etc2_full_row)
				{
					bytes t_out;
					const bool t_ok = imgtc_level_run(tc, fmt, flags | cDecodeFlagsNoFullETC2Encoder, sr, sg, sb, sa, y_flip, t_out);
					snprintf(twin, sizeof(twin), "%d %016llx", t_ok, (unsigned long long)fnv1a64(t_out.data(), t_out.size()));
				}
				const bool dumped = ok && dump_imgtc_level_psnr(key, tc, fmt, flags, sr, sg, sb, sa, y_flip, out);
				check_golden_row(key, got, twin, dumped);
				case_end();
			};

			auto run_imgtc_mip_golden = [&](const char* pSrcTag, const image_transcoder& tc, bool tc_ok, const char* pVarTag, const image_mip_params& mp)
			{
				char key[256];
				snprintf(key, sizeof(key), "imgtc:%s %s %s", pSrcTag, fmt_name(mp.m_fmt), pVarTag);
				if (tc_ok && !tc.is_transcode_format_supported(mp.m_fmt))
				{
					if (expected.count(key))
						exempt++;
					return;
				}
				if (!case_begin("golden/imgtc/%s/%s/%s", pSrcTag, fmt_name(mp.m_fmt), pVarTag))
					return;
				if (!tc_ok)
				{
					case_fail("image_transcoder init failed");
					case_end();
					return;
				}
				bytes concat;
				image_mip_chain_info info;
				std::vector<bytes> levels;
				const bool ok = imgtc_mip_run(tc, mp, concat, &info, g_opts.m_golden_dump.size() ? &levels : nullptr);
				char got[64];
				snprintf(got, sizeof(got), "%d %016llx", ok, (unsigned long long)fnv1a64(concat.data(), concat.size()));
				char twin[64] = "";
				const bool etc2_full_row = ((mp.m_fmt == transcoder_texture_format::cTFETC2_RGB) || (mp.m_fmt == transcoder_texture_format::cTFETC2_RGBA)) && ((mp.m_decode_flags & cDecodeFlagsNoFullETC2Encoder) == 0);
				if (etc2_full_row)
				{
					image_mip_params tmp = mp;
					tmp.m_decode_flags |= cDecodeFlagsNoFullETC2Encoder;
					bytes t_concat;
					const bool t_ok = imgtc_mip_run(tc, tmp, t_concat);
					snprintf(twin, sizeof(twin), "%d %016llx", t_ok, (unsigned long long)fnv1a64(t_concat.data(), t_concat.size()));
				}
				const bool dumped = ok && dump_imgtc_mip_psnr(key, tc, mp, info, levels);
				check_golden_row(key, got, twin, dumped);
				case_end();
			};

			// 2A. Raw init_rgba32() goldens (always available when BASISD_SUPPORT_IMAGE_INPUT=1)
			{
				basisu::image raw_bicy, raw_k23, raw_norm;
				image_transcoder tc_bicy, tc_k23, tc_norm;
				bool raw_ok = false;
				if (!g_opts.m_list)
				{
					raw_norm = make_normal_map_64();
					raw_ok = load_crop_ldr("bicycle_alpha.qoi", 100, 100, 128, 128, raw_bicy) &&
						load_crop_ldr("kodim23.png", 128, 128, 128, 128, raw_k23) &&
						tc_bicy.init_rgba32(raw_bicy.get_ptr(), raw_bicy.get_width(), raw_bicy.get_height(), 0, true) && tc_bicy.start_transcoding() &&
						tc_k23.init_rgba32(raw_k23.get_ptr(), raw_k23.get_width(), raw_k23.get_height(), 0, true) && tc_k23.start_transcoding() &&
						tc_norm.init_rgba32(raw_norm.get_ptr(), raw_norm.get_width(), raw_norm.get_height(), 0, false) && tc_norm.start_transcoding();
					if (!raw_ok)
						setup_fail("golden/imgtc/raw: init_rgba32 setup failed");
				}
				run_imgtc_level_golden("raw/bicycle_128x128", tc_bicy, raw_ok, transcoder_texture_format::cTFBC7_RGBA, "def", 0, -1, -1, -1, -1, false);
				run_imgtc_level_golden("raw/kodim23_128x128", tc_k23, raw_ok, transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, "yflip_bgra", 0, 2, 1, 0, 3, true);
				if (case_begin("golden/imgtc/raw/kodim23_128x128/yflip_bgra_differs"))
				{
					if (!raw_ok)
						case_fail("init_rgba32 setup failed");
					else if (tc_k23.is_transcode_format_supported(transcoder_texture_format::cTFASTC_LDR_4x4_RGBA))
					{
						bytes b_id, b_bgra;
						const bool ok1 = imgtc_level_run(tc_k23, transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, 0, -1, -1, -1, -1, true, b_id);
						const bool ok2 = imgtc_level_run(tc_k23, transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, 0, 2, 1, 0, 3, true, b_bgra);
						if (!ok1 || !ok2 || same(b_id, b_bgra))
							case_fail("yflip_bgra output unexpectedly equals yflip with identity swizzle!");
					}
					case_end();
				}
				run_imgtc_level_golden("raw/bicycle_128x128", tc_bicy, raw_ok, transcoder_texture_format::cTFETC2_RGBA, "hq", cDecodeFlagsHighQuality, -1, -1, -1, -1, false);
				run_imgtc_level_golden("raw/bicycle_128x128", tc_bicy, raw_ok, transcoder_texture_format::cTFPVRTC1_4_RGBA, "def", 0, -1, -1, -1, -1, false);

				image_mip_params mp_nb;
				mp_nb.m_fmt = transcoder_texture_format::cTFRGBA32;
				mp_nb.m_filter = image_mip_filter::cBox;
				mp_nb.m_srgb_mask = cImageMipSRGBMaskNone;
				mp_nb.m_fixup = image_mip_fixup::cNormalizeXYZ;
				run_imgtc_mip_golden("raw/normal_64x64", tc_norm, raw_ok, "mip_norm_box", mp_nb);
				mp_nb.m_fmt = transcoder_texture_format::cTFBC7_RGBA;
				mp_nb.m_filter = image_mip_filter::cCR4;
				run_imgtc_mip_golden("raw/normal_64x64", tc_norm, raw_ok, "mip_norm_cr4", mp_nb);
			}

			// 2B. Wuffs real-file goldens across PNG, JPEG (pinned to cWuffs!), WebP (lossy & lossless), QOI, TGA, BMP, GIF
#if BASISD_SUPPORT_IMAGE_DECODER_WUFFS
			{
				struct wuffs_file_spec
				{
					const char* tag;
					const char* rel_path;
					image_format fmt;
					bool is_pot;
					bool is_webp;
				};
				static const wuffs_file_spec s_wuffs_files[] =
				{
					{ "file/png_32x32_rgba",        "image_input/k23_32x32_rgba.png",         image_format::cPNG,  true,  false },
					{ "file/png_61x37_rgba",        "image_input/k23_61x37_rgba.png",         image_format::cPNG,  false, false },
					{ "file/png_61x37_gray",        "image_input/k23_61x37_gray.png",         image_format::cPNG,  false, false },
					{ "file/jpg_64x48_wuffs",       "image_input/k23_64x48.jpg",              image_format::cJPEG, false, false },
					{ "file/jpg_64x48_prog_wuffs",  "image_input/k23_64x48_prog.jpg",         image_format::cJPEG, false, false },
					{ "file/jpg_64x48_gray_wuffs",  "image_input/k23_64x48_gray.jpg",         image_format::cJPEG, false, false },
					{ "file/jpg_256x128_wuffs",     "image_input/k23_256x128.jpg",            image_format::cJPEG, true,  false },
					{ "file/webp_64x48_lossy_a",    "image_input/k23_64x48_lossy_alpha.webp", image_format::cWebP, false, true  },
					{ "file/webp_64x48_lossless_a", "image_input/k23_64x48_lossless_alpha.webp", image_format::cWebP, false, true },
					{ "file/qoi_61x37_rgba",        "image_input/k23_61x37_rgba.qoi",         image_format::cQOI,  false, false },
					{ "file/tga_61x37_rgba_rle",    "image_input/k23_61x37_rgba_rle.tga",     image_format::cTGA,  false, false },
					{ "file/bmp_61x37_rgba",        "image_input/k23_61x37_rgba.bmp",         image_format::cBMP,  false, false },
					{ "file/gif_32x32_anim",        "image_input/k23_32x32_anim.gif",         image_format::cGIF,  true,  false },
					{ "file/gif_61x37_pal_trns",    "image_input/k23_61x37_pal_trns.gif",     image_format::cGIF,  false, false }
				};

				bytes jpg256_bytes;
				image_transcoder tc_jpg256;
				bool jpg256_ok = false;

				for (const auto& wf : s_wuffs_files)
				{
#if defined(BASISU_SUPPORT_WEBP) && !BASISU_SUPPORT_WEBP
					if (wf.is_webp)
					{
						count_exempt_prefix(std::string("imgtc:") + wf.tag + " ");
						continue;
					}
#endif
					bytes fbytes;
					image_transcoder tc;
					bool ok = false;
					if (!g_opts.m_list)
					{
						// Always pin JPEG to jpeg_decoder::cWuffs so libjpeg/Wuffs IDCT differences never affect goldens!
						ok = read_file(data_dir + "/" + wf.rel_path, fbytes) &&
							tc.init(fbytes.data(), fbytes.size_u32(), wf.fmt, jpeg_decoder::cWuffs) &&
							tc.start_transcoding();
						if (!ok)
							setup_fail("golden/imgtc: failed loading/init %s", wf.rel_path);
						if (strcmp(wf.tag, "file/jpg_256x128_wuffs") == 0)
						{
							jpg256_bytes = fbytes;
							jpg256_ok = ok && tc_jpg256.init(jpg256_bytes.data(), jpg256_bytes.size_u32(), image_format::cJPEG, jpeg_decoder::cWuffs) && tc_jpg256.start_transcoding();
						}
					}

					// Every tracked file: exact Wuffs RGBA32 decode + BC7 + ASTC 4x4 + ETC2 RGBA (+ PVRTC1 on small POT)
					run_imgtc_level_golden(wf.tag, tc, ok, transcoder_texture_format::cTFRGBA32, "def", 0, -1, -1, -1, -1, false);
					run_imgtc_level_golden(wf.tag, tc, ok, transcoder_texture_format::cTFBC7_RGBA, "def", 0, -1, -1, -1, -1, false);
					run_imgtc_level_golden(wf.tag, tc, ok, transcoder_texture_format::cTFASTC_LDR_4x4_RGBA, "def", 0, -1, -1, -1, -1, false);
					run_imgtc_level_golden(wf.tag, tc, ok, transcoder_texture_format::cTFETC2_RGBA, "def", 0, -1, -1, -1, -1, false);
					if (wf.is_pot && (strcmp(wf.tag, "file/jpg_256x128_wuffs") != 0))
						run_imgtc_level_golden(wf.tag, tc, ok, transcoder_texture_format::cTFPVRTC1_4_RGBA, "def", 0, -1, -1, -1, -1, false);

					// Single-level y_flip & swizzle variants on representative files
					if (strcmp(wf.tag, "file/png_61x37_rgba") == 0)
					{
						run_imgtc_level_golden(wf.tag, tc, ok, transcoder_texture_format::cTFBC7_RGBA, "yflip", 0, -1, -1, -1, -1, true);
						run_imgtc_level_golden(wf.tag, tc, ok, transcoder_texture_format::cTFETC2_RGBA, "swiz_bgra", 0, 2, 1, 0, 3, false);
						// Mip chains: cCR4 sRGB & linear + div4 cReplicate & cPointResample
						image_mip_params mp;
						mp.m_fmt = transcoder_texture_format::cTFRGBA32;
						mp.m_filter = image_mip_filter::cCR4;
						mp.m_srgb_mask = cImageMipSRGBMaskRGB;
						run_imgtc_mip_golden(wf.tag, tc, ok, "mip_cr4_srgb", mp);
						mp.m_srgb_mask = cImageMipSRGBMaskNone;
						run_imgtc_mip_golden(wf.tag, tc, ok, "mip_cr4_lin", mp);
						mp.m_filter = image_mip_filter::cBox;
						mp.m_srgb_mask = cImageMipSRGBMaskRGB;
						mp.m_div4_mode = image_mip0_div4_mode::cReplicate;
						mp.m_fmt = transcoder_texture_format::cTFBC7_RGBA;
						run_imgtc_mip_golden(wf.tag, tc, ok, "mip_div4_rep", mp);
						mp.m_div4_mode = image_mip0_div4_mode::cPointResample;
						mp.m_fmt = transcoder_texture_format::cTFASTC_LDR_4x4_RGBA;
						run_imgtc_mip_golden(wf.tag, tc, ok, "mip_div4_pt", mp);
					}
					else if (strcmp(wf.tag, "file/jpg_64x48_wuffs") == 0)
					{
						image_mip_params mp;
						mp.m_fmt = transcoder_texture_format::cTFRGBA32;
						mp.m_filter = image_mip_filter::cBox;
						mp.m_srgb_mask = cImageMipSRGBMaskRGB;
						run_imgtc_mip_golden(wf.tag, tc, ok, "mip_box_srgb", mp);
						mp.m_srgb_mask = cImageMipSRGBMaskNone;
						run_imgtc_mip_golden(wf.tag, tc, ok, "mip_box_lin", mp);
						mp.m_fmt = transcoder_texture_format::cTFBC7_RGBA;
						mp.m_filter = image_mip_filter::cCR4;
						mp.m_srgb_mask = cImageMipSRGBMaskRGB;
						run_imgtc_mip_golden(wf.tag, tc, ok, "mip_cr4_srgb", mp);
					}
					else if (strcmp(wf.tag, "file/webp_64x48_lossy_a") == 0)
					{
						image_mip_params mp;
						mp.m_fmt = transcoder_texture_format::cTFBC7_RGBA;
						mp.m_y_flip = true;
						mp.m_swizzle[0] = 2; mp.m_swizzle[1] = 1; mp.m_swizzle[2] = 0; mp.m_swizzle[3] = 3;
						mp.m_filter = image_mip_filter::cBox;
						mp.m_srgb_mask = cImageMipSRGBMaskRGB;
						run_imgtc_mip_golden(wf.tag, tc, ok, "mip_yflip_bgra", mp);
					}
					else if (strcmp(wf.tag, "file/webp_64x48_lossless_a") == 0)
					{
						image_mip_params mp;
						mp.m_fmt = transcoder_texture_format::cTFETC2_RGBA;
						mp.m_filter = image_mip_filter::cBox;
						mp.m_srgb_mask = cImageMipSRGBMaskRGB;
						run_imgtc_mip_golden(wf.tag, tc, ok, "mip_box_srgb", mp);
					}
					else if (strcmp(wf.tag, "file/qoi_61x37_rgba") == 0)
					{
						image_mip_params mp;
						mp.m_fmt = transcoder_texture_format::cTFRGBA32;
						mp.m_div4_mode = image_mip0_div4_mode::cPointResample;
						mp.m_y_flip = true;
						run_imgtc_mip_golden(wf.tag, tc, ok, "mip_div4_pt_yflip", mp);
					}
				}

				// ST-vs-MT multi-thread-count sweep on Wuffs 256x128 JPEG (2048 blocks)
				if (case_begin("golden/imgtc/mt_thread_sweep"))
				{
					const std::vector<uint32_t> sweep = build_thread_sweep();
					static const transcoder_texture_format s_mt_ifmts[3] =
					{
						transcoder_texture_format::cTFBC7_RGBA,
						transcoder_texture_format::cTFASTC_LDR_4x4_RGBA,
						transcoder_texture_format::cTFETC2_RGBA
					};
					if (sweep.empty())
						case_skip("single-threaded");
					else if (!jpg256_ok)
						case_fail("k23_256x128.jpg init failed");
					else
					{
						bytes st_lvl[3], st_mip_bc7, st_mip_astc;
						for (uint32_t i = 0; i < 3; i++)
							if (tc_jpg256.is_transcode_format_supported(s_mt_ifmts[i]) && !imgtc_level_run(tc_jpg256, s_mt_ifmts[i], 0, -1, -1, -1, -1, false, st_lvl[i]))
								case_fail("%s ST level failed", fmt_name(s_mt_ifmts[i]));

						image_mip_params mp0, mp1;
						mp0.m_fmt = transcoder_texture_format::cTFBC7_RGBA;
						mp0.m_filter = image_mip_filter::cBox;
						mp0.m_srgb_mask = cImageMipSRGBMaskRGB;
						mp1.m_fmt = transcoder_texture_format::cTFASTC_LDR_4x4_RGBA;
						mp1.m_filter = image_mip_filter::cCR4;
						mp1.m_srgb_mask = cImageMipSRGBMaskNone;
						const bool have_mp0 = tc_jpg256.is_transcode_format_supported(mp0.m_fmt);
						const bool have_mp1 = tc_jpg256.is_transcode_format_supported(mp1.m_fmt);
						if ((have_mp0 && !imgtc_mip_run(tc_jpg256, mp0, st_mip_bc7)) || (have_mp1 && !imgtc_mip_run(tc_jpg256, mp1, st_mip_astc)))
							case_fail("ST mip chain failed");

						for (uint32_t t : sweep)
						{
							basisu::job_pool jp(t);
							counting_pool cp(jp);
							basisu::transcoder_job_pool_scope scope(&cp);
							const bool imgtc_can_band = (t >= 2u) && (2048ULL > (uint64_t)BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS) && g_rt_default_banding && (rt_encode_bands(64, 32, t) >= 2u);
							for (uint32_t i = 0; i < 3; i++)
							{
								if (!tc_jpg256.is_transcode_format_supported(s_mt_ifmts[i]))
									continue;
								cp.m_tasks.store(0);
								bytes cur;
								const bool ok = imgtc_level_run(tc_jpg256, s_mt_ifmts[i], cDecodeFlagsAllowJobPool, -1, -1, -1, -1, false, cur);
								if (!ok || !same(st_lvl[i], cur))
									case_fail("level %s t=%u differs from ST", fmt_name(s_mt_ifmts[i]), t);
								if (imgtc_can_band && (cp.m_tasks.load() < 2u))
									case_fail("level %s t=%u queued %llu tasks (< 2)", fmt_name(s_mt_ifmts[i]), t, (unsigned long long)cp.m_tasks.load());
							}
							if (have_mp0)
							{
								image_mip_params m0 = mp0;
								m0.m_decode_flags = cDecodeFlagsAllowJobPool;
								bytes c0;
								cp.m_tasks.store(0);
								const bool ok0 = imgtc_mip_run(tc_jpg256, m0, c0);
								const uint64_t q0 = cp.m_tasks.load();
								if (!ok0 || !same(st_mip_bc7, c0))
									case_fail("mip BC7 t=%u differs from ST", t);
								if (imgtc_can_band && (q0 < 2u))
									case_fail("mip BC7 t=%u queued %llu tasks (< 2)", t, (unsigned long long)q0);
							}
							if (have_mp1)
							{
								image_mip_params m1 = mp1;
								m1.m_decode_flags = cDecodeFlagsAllowJobPool;
								bytes c1;
								cp.m_tasks.store(0);
								const bool ok1 = imgtc_mip_run(tc_jpg256, m1, c1);
								const uint64_t q1 = cp.m_tasks.load();
								if (!ok1 || !same(st_mip_astc, c1))
									case_fail("mip ASTC t=%u differs from ST", t);
								if (imgtc_can_band && (q1 < 2u))
									case_fail("mip ASTC t=%u queued %llu tasks (< 2)", t, (unsigned long long)q1);
							}
						}
					}
					case_end();
				}
			}
#else
			count_exempt_prefix("imgtc:file/");
#endif
		}
#else
		count_exempt_prefix("imgtc:");
#endif

		// =====================================================================
		// 3. basist::hdr_image_transcoder goldens (real memorial.exr + synthetic)
		// =====================================================================
#if BASISD_SUPPORT_HDR_IMAGE_INPUT
		{
			auto hdrimg_mip_run = [](const hdr_image_transcoder& tc, const hdr_image_mip_params& mp, bytes& out_concat) -> bool
			{
				image_mip_chain_info info;
				if (!tc.get_mip_chain_info(mp, info) || !info.m_total_levels)
					return false;
				std::vector<guarded> g[2];
				bool ok[2] = { false, false };
				for (uint32_t pass = 0; pass < 2; pass++)
				{
					g[pass].resize(info.m_total_levels);
					image_mip_level_dst dsts[cImageMaxMipLevels];
					for (uint32_t k = 0; k < info.m_total_levels; k++)
					{
						g[pass][k].init(info.m_levels[k].m_size_in_bytes, pass ? 0x32 : 0);
						dsts[k].m_pData = g[pass][k].data();
						dsts[k].m_size_in_blocks_or_pixels = info.m_levels[k].m_size_in_blocks_or_pixels;
						dsts[k].m_row_pitch_in_blocks_or_pixels = 0;
					}
					ok[pass] = tc.transcode_mip_chain(mp, dsts, info.m_total_levels);
					for (uint32_t k = 0; k < info.m_total_levels; k++)
						if (!g[pass][k].guard_ok())
							case_fail("hdr_image_transcoder::transcode_mip_chain level %u wrote past buffer", k);
				}
				if (ok[0] != ok[1])
					case_fail("hdr_image_transcoder::transcode_mip_chain returned %d then %d across prefills", ok[0], ok[1]);
				out_concat.clear();
				for (uint32_t k = 0; k < info.m_total_levels; k++)
				{
					const bytes b0 = g[0][k].payload(), b1 = g[1][k].payload();
					if (ok[0])
						expect_all_written("hdr_image_transcoder::transcode_mip_chain()", b0, b1, b0.size());
					if (b0.size())
						out_concat.insert(out_concat.size(), b0.data(), b0.size());
				}
				return ok[0];
			};

			std::vector<float> exr_256x128, exr_61x37, synth_f32_64;
			std::vector<half_float> synth_half_64;
			hdr_image_transcoder htc_exr256, htc_exr61, htc_syn_f32, htc_syn_half;
			bool hdr_ok = false;

			if (!g_opts.m_list)
			{
				basisu::imagef exr_full;
				int n_chans = 0;
				const bool exr_loaded = basisu::read_exr((data_dir + "/memorial.exr").c_str(), exr_full, n_chans) &&
					(exr_full.get_width() >= 384u) && (exr_full.get_height() >= 384u);
				if (!exr_loaded)
					setup_fail("golden/hdrimg: failed reading test_files/memorial.exr");
				else
				{
					exr_256x128.resize(256u * 128u * 3u);
					for (uint32_t y = 0; y < 128u; y++)
						for (uint32_t x = 0; x < 256u; x++)
						{
							const basisu::vec4F& p = exr_full(128u + x, 256u + y);
							const size_t o = ((size_t)y * 256u + x) * 3u;
							exr_256x128[o + 0] = p[0]; exr_256x128[o + 1] = p[1]; exr_256x128[o + 2] = p[2];
						}
					exr_61x37.resize(61u * 37u * 3u);
					for (uint32_t y = 0; y < 37u; y++)
						for (uint32_t x = 0; x < 61u; x++)
						{
							const basisu::vec4F& p = exr_full(200u + x, 300u + y);
							const size_t o = ((size_t)y * 61u + x) * 3u;
							exr_61x37[o + 0] = p[0]; exr_61x37[o + 1] = p[1]; exr_61x37[o + 2] = p[2];
						}

					// Deterministic synthetic 64x64 HDR image (pure + - * / sqrtf, zero libm transcendentals, plus sanitize edge pixels)
					synth_f32_64.resize(64u * 64u * 3u);
					synth_half_64.resize(64u * 64u * 3u);
					for (uint32_t y = 0; y < 64u; y++)
					{
						for (uint32_t x = 0; x < 64u; x++)
						{
							const float fx = static_cast<float>(x) / 63.0f;
							const float fy = static_cast<float>(y) / 63.0f;
							const float dx = static_cast<float>(x) - 24.5f;
							const float dy = static_cast<float>(y) - 20.5f;
							const float r2 = dx * dx + dy * dy;
							const float glow = 32.0f / (1.0f + r2 * 0.06f);
							float r = 0.02f + fx * 1.8f + glow * 1.2f;
							float g = 0.03f + fy * 1.1f + glow * 0.7f;
							float b = 0.05f + (1.0f - fx) * 0.9f + glow * 0.4f;
							if ((x == 0u) && (y == 0u)) { r = -2.0f; g = -0.0f; b = 70000.0f; }
							else if ((x == 1u) && (y == 0u))
							{
								uint32_t qnan = 0x7FC00000u, pinf = 0x7F800000u;
								memcpy(&r, &qnan, 4); memcpy(&g, &pinf, 4); b = 65216.0f;
							}
							const size_t o = ((size_t)y * 64u + x) * 3u;
							synth_f32_64[o + 0] = r; synth_f32_64[o + 1] = g; synth_f32_64[o + 2] = b;
							const float sr = (r > 0.0f) ? basisu::minimum(r, 65504.0f) : 0.0f;
							const float sg = (g > 0.0f) ? basisu::minimum(g, 65504.0f) : 0.0f;
							const float sb = (b > 0.0f) ? basisu::minimum(b, 65504.0f) : 0.0f;
							synth_half_64[o + 0] = float_to_half(sr);
							synth_half_64[o + 1] = float_to_half(sg);
							synth_half_64[o + 2] = float_to_half(sb);
						}
					}

					hdr_ok =
						htc_exr256.init_float32(exr_256x128.data(), 256u, 128u, 3u, 0u) &&
						htc_exr61.init_float32(exr_61x37.data(), 61u, 37u, 3u, 0u) &&
						htc_syn_f32.init_float32(synth_f32_64.data(), 64u, 64u, 3u, 0u) &&
						htc_syn_half.init_half(synth_half_64.data(), 64u, 64u, 3u, 0u);
					if (!hdr_ok)
						setup_fail("golden/hdrimg: hdr_image_transcoder init failed");
				}
			}

			auto run_hdr_golden = [&](const char* pSrcTag, const hdr_image_transcoder& tc, const char* pVarTag, const hdr_image_mip_params& mp)
			{
				char key[256];
				snprintf(key, sizeof(key), "hdrimg:%s %s %s", pSrcTag, fmt_name(mp.m_fmt), pVarTag);
				if (!case_begin("golden/hdrimg/%s/%s/%s", pSrcTag, fmt_name(mp.m_fmt), pVarTag))
					return;
				if (!hdr_ok)
				{
					case_fail("hdr_image_transcoder not initialized");
					case_end();
					return;
				}
				bytes concat;
				const bool ok = hdrimg_mip_run(tc, mp, concat);
				char got[64];
				snprintf(got, sizeof(got), "%d %016llx", ok, (unsigned long long)fnv1a64(concat.data(), concat.size()));
				check_golden_row(key, got, "", false);
				case_end();
			};

			// Real memorial.exr 256x128 crop: BC6H (def+HQ), ASTC_HDR_4x4 (def+HQ), RGBA_HALF, RGB_HALF, RGB_9E5
			{
				hdr_image_mip_params mp;
				mp.m_fmt = transcoder_texture_format::cTFBC6H;
				run_hdr_golden("memorial_256x128", htc_exr256, "mip_def", mp);
				mp.m_decode_flags = cDecodeFlagsHighQuality;
				run_hdr_golden("memorial_256x128", htc_exr256, "mip_hq", mp);

				mp.clear();
				mp.m_fmt = transcoder_texture_format::cTFASTC_HDR_4x4_RGBA;
				run_hdr_golden("memorial_256x128", htc_exr256, "mip_def", mp);
				mp.m_decode_flags = cDecodeFlagsHighQuality;
				run_hdr_golden("memorial_256x128", htc_exr256, "mip_hq", mp);

				mp.clear();
				mp.m_fmt = transcoder_texture_format::cTFRGBA_HALF;
				run_hdr_golden("memorial_256x128", htc_exr256, "mip_def", mp);
				mp.m_fmt = transcoder_texture_format::cTFRGB_HALF;
				run_hdr_golden("memorial_256x128", htc_exr256, "mip_def", mp);
				mp.m_fmt = transcoder_texture_format::cTFRGB_9E5;
				run_hdr_golden("memorial_256x128", htc_exr256, "mip_def", mp);
			}

			// Real memorial.exr 61x37 crop: y_flip + div4 cReplicate & cPointResample
			{
				hdr_image_mip_params mp;
				mp.m_y_flip = true;
				mp.m_div4_mode = image_mip0_div4_mode::cReplicate;
				mp.m_fmt = transcoder_texture_format::cTFBC6H;
				run_hdr_golden("memorial_61x37", htc_exr61, "mip_yflip_rep", mp);
				mp.m_fmt = transcoder_texture_format::cTFASTC_HDR_4x4_RGBA;
				run_hdr_golden("memorial_61x37", htc_exr61, "mip_yflip_rep", mp);

				mp.m_div4_mode = image_mip0_div4_mode::cPointResample;
				mp.m_fmt = transcoder_texture_format::cTFBC6H;
				run_hdr_golden("memorial_61x37", htc_exr61, "mip_yflip_pt", mp);
				mp.m_fmt = transcoder_texture_format::cTFRGBA_HALF;
				run_hdr_golden("memorial_61x37", htc_exr61, "mip_yflip_pt", mp);
			}

			// Synthetic float32 + half-float 64x64: BC6H (def+HQ), ASTC_HDR_4x4 (def+HQ), RGBA_HALF, RGB_9E5
			{
				hdr_image_mip_params mp;
				mp.m_fmt = transcoder_texture_format::cTFBC6H;
				run_hdr_golden("synth_f32_64", htc_syn_f32, "mip_def", mp);
				mp.m_decode_flags = cDecodeFlagsHighQuality;
				run_hdr_golden("synth_f32_64", htc_syn_f32, "mip_hq", mp);
				mp.clear();
				mp.m_fmt = transcoder_texture_format::cTFASTC_HDR_4x4_RGBA;
				run_hdr_golden("synth_f32_64", htc_syn_f32, "mip_def", mp);
				mp.m_decode_flags = cDecodeFlagsHighQuality;
				run_hdr_golden("synth_f32_64", htc_syn_f32, "mip_hq", mp);
				mp.clear();
				mp.m_y_flip = true;
				mp.m_fmt = transcoder_texture_format::cTFRGB_9E5;
				run_hdr_golden("synth_f32_64", htc_syn_f32, "mip_yflip", mp);

				mp.clear();
				mp.m_fmt = transcoder_texture_format::cTFBC6H;
				run_hdr_golden("synth_half_64", htc_syn_half, "mip_def", mp);
				mp.m_fmt = transcoder_texture_format::cTFASTC_HDR_4x4_RGBA;
				run_hdr_golden("synth_half_64", htc_syn_half, "mip_def", mp);
				mp.m_fmt = transcoder_texture_format::cTFRGBA_HALF;
				run_hdr_golden("synth_half_64", htc_syn_half, "mip_def", mp);
			}

			// ST-vs-MT multi-thread-count sweep on memorial_256x128 (2048 blocks)
			if (case_begin("golden/hdrimg/mt_thread_sweep"))
			{
				const std::vector<uint32_t> sweep = build_thread_sweep();
				static const transcoder_texture_format s_mt_hfmts[3] =
				{
					transcoder_texture_format::cTFBC6H,
					transcoder_texture_format::cTFASTC_HDR_4x4_RGBA,
					transcoder_texture_format::cTFRGBA_HALF
				};
				if (sweep.empty())
					case_skip("single-threaded");
				else if (!hdr_ok)
					case_fail("hdr_image_transcoder not initialized");
				else
				{
					bytes st_out[3];
					for (uint32_t i = 0; i < 3; i++)
					{
						hdr_image_mip_params mp;
						mp.m_fmt = s_mt_hfmts[i];
						if (!hdrimg_mip_run(htc_exr256, mp, st_out[i]))
							case_fail("%s ST mip chain failed", fmt_name(s_mt_hfmts[i]));
					}
					for (uint32_t t : sweep)
					{
						basisu::job_pool jp(t);
						counting_pool cp(jp);
						basisu::transcoder_job_pool_scope scope(&cp);
						const uint32_t exp_hdr_bands = (2048ULL >= (uint64_t)BASISU_HDR_IMAGE_MIN_THREADED_BLOCKS) ? hdr_bands(cHDRBandImage, 4, 4, 64, 32, t, false) : 0u;
						const bool hdr_can_band = (t >= 2u) && (2048ULL > (uint64_t)BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS) && (exp_hdr_bands >= 2u);
						for (uint32_t i = 0; i < 3; i++)
						{
							hdr_image_mip_params mp;
							mp.m_fmt = s_mt_hfmts[i];
							mp.m_decode_flags = cDecodeFlagsAllowJobPool;
							cp.m_tasks.store(0);
							bytes cur;
							const bool ok = hdrimg_mip_run(htc_exr256, mp, cur);
							if (!ok || !same(st_out[i], cur))
								case_fail("%s t=%u differs from ST", fmt_name(s_mt_hfmts[i]), t);
							if (hdr_can_band && (cp.m_tasks.load() < 2u))
								case_fail("%s t=%u queued %llu tasks (< 2)", fmt_name(s_mt_hfmts[i]), t, (unsigned long long)cp.m_tasks.load());
						}
					}
				}
				case_end();
			}
		}
#else
		count_exempt_prefix("hdrimg:");
#endif

		// Every row must still be produced (a file or target that disappeared is a regression too).
		if ((!g_opts.m_golden_write) && (!g_opts.m_filter.size()) && (!g_opts.m_case.size()) && (case_begin("golden/all_rows_used")))
		{
			if (used + exempt != expected.size())
				case_fail("%u of the %u rows in %s were used (%u exempt: compiled out)", used, (uint32_t)expected.size(), path.c_str(), exempt);
			case_end();
		}

		// Only when every other check passed and no golden rows were exempt (a failed check is exit code 1, as always).
		if (g_opts.m_golden_write)
		{
			if (exempt > 0)
				setup_fail("--golden-write refused: %u golden rows were exempt (partial-feature build); not writing %s", exempt, path.c_str());
			if (total_failed())
				printf("Not writing %s: a check failed\n", path.c_str());
			else if (!basisu::write_data_to_file(path.c_str(), out_text.data(), out_text.size()))
				setup_fail("can't write %s", path.c_str());
			else
				printf("Wrote %s\n", path.c_str());
		}
	}
} // namespace at
