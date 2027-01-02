// basisu_unpack_test_writers.cpp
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
// Self test: the PNG writer (with an independent PNG parser the other tests and -out_to_f32 use) and the output policy in memory.
#include "basisu_unpack_test.h"
#if BASISU_SUPPORT_FPNG
#include "encoder/fpng2.h"
#endif

// A minimal PNG reader for the round trips (non-interlaced, 8/16-bit gray/gray+alpha/RGB/RGBA): checks the signature, every chunk's CRC
// and that only IHDR, IDAT and IEND are present, inflates with miniz and undoes the filters. samples: one uint16_t per sample.
uint32_t g_test_png_idat_chunks;	// IDAT chunks in the last PNG test_read_png() read
bool g_test_png_srgb;				// the last PNG had a valid sRGB chunk (one byte, intent 0, after IHDR and before IDAT)

bool test_read_png(const uint8_vec& f, uint32_t& w, uint32_t& h, uint32_t& chans, uint32_t& bits, basisu::vector<uint16_t>& samples, std::string& err)
{
	g_test_png_idat_chunks = 0;
	g_test_png_srgb = false;
	static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
	if ((f.size() < 8) || memcmp(f.data(), sig, 8))
	{
		err = "bad signature";
		return false;
	}
	auto be32 = [&](size_t o) { return ((uint32_t)f[o] << 24) | ((uint32_t)f[o + 1] << 16) | ((uint32_t)f[o + 2] << 8) | f[o + 3]; };

	uint8_vec idat;
	size_t ofs = 8;
	bool got_ihdr = false, got_iend = false;
	uint32_t color_type = 0;
	while (ofs + 12 <= f.size())
	{
		const uint32_t len = be32(ofs);
		if (ofs + 12 + len > f.size())
		{
			err = "truncated chunk";
			return false;
		}
		const char type[5] = { (char)f[ofs + 4], (char)f[ofs + 5], (char)f[ofs + 6], (char)f[ofs + 7], 0 };
		const uint32_t crc = (uint32_t)buminiz::mz_crc32(MZ_CRC32_INIT, &f[ofs + 4], 4 + (size_t)len);
		if (crc != be32(ofs + 8 + len))
		{
			err = std::string("bad CRC in ") + type;
			return false;
		}
		const uint8_t* pD = &f[ofs + 8];
		if (!strcmp(type, "IHDR"))
		{
			w = be32(ofs + 8);
			h = be32(ofs + 12);
			bits = pD[8];
			color_type = pD[9];
			if (pD[10] || pD[11] || pD[12])
			{
				err = "unexpected compression/filter/interlace";
				return false;
			}
			got_ihdr = true;
		}
		else if (!strcmp(type, "IDAT"))
		{
			idat.append(pD, len);
			g_test_png_idat_chunks++;
		}
		else if (!strcmp(type, "IEND"))
			got_iend = true;
		else if (!strcmp(type, "sRGB") && got_ihdr && !g_test_png_idat_chunks && !g_test_png_srgb && (len == 1) && (pD[0] == 0))
			g_test_png_srgb = true;
		else
		{
			err = std::string("unexpected chunk ") + type;
			return false;
		}
		ofs += 12 + len;
	}
	if (!got_ihdr || !got_iend || (ofs != f.size()))
	{
		err = "missing IHDR/IEND or trailing bytes";
		return false;
	}
	switch (color_type)
	{
	case 0: chans = 1; break;
	case 4: chans = 2; break;
	case 2: chans = 3; break;
	case 6: chans = 4; break;
	default: err = "bad color type"; return false;
	}

	size_t raw_size = 0;
	void* pRaw = buminiz::tinfl_decompress_mem_to_heap(idat.data(), idat.size(), &raw_size, buminiz::TINFL_FLAG_PARSE_ZLIB_HEADER | buminiz::TINFL_FLAG_COMPUTE_ADLER32);
	if (!pRaw)
	{
		err = "inflate failed";
		return false;
	}
	const uint32_t bpp = chans * bits / 8;
	const size_t row_bytes = (size_t)w * bpp;
	if (raw_size != (row_bytes + 1) * h)
	{
		buminiz::mz_free(pRaw);
		err = "bad decompressed size";
		return false;
	}

	const uint8_t* pR = static_cast<const uint8_t*>(pRaw);
	uint8_vec prev(row_bytes), cur(row_bytes);
	prev.set_all(0);
	samples.resize((size_t)w * h * chans);
	for (uint32_t y = 0; y < h; y++)
	{
		const uint8_t ft = pR[y * (row_bytes + 1)];
		const uint8_t* pF = pR + y * (row_bytes + 1) + 1;
		for (size_t i = 0; i < row_bytes; i++)
		{
			const int a = (i >= bpp) ? cur[i - bpp] : 0, b = prev[i], c = (i >= bpp) ? prev[i - bpp] : 0;
			int pred = 0;
			switch (ft)
			{
			case 0: break;
			case 1: pred = a; break;
			case 2: pred = b; break;
			case 3: pred = (a + b) / 2; break;
			case 4:
			{
				const int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
				pred = ((pa <= pb) && (pa <= pc)) ? a : ((pb <= pc) ? b : c);
				break;
			}
			default:
				buminiz::mz_free(pRaw);
				err = "bad filter type";
				return false;
			}
			cur[i] = (uint8_t)(pF[i] + pred);
		}
		for (uint32_t i = 0; i < w * chans; i++)
			samples[(size_t)y * w * chans + i] = (bits == 16) ? (uint16_t)((cur[i * 2] << 8) | cur[i * 2 + 1]) : cur[i];
		prev.swap(cur);
	}
	buminiz::mz_free(pRaw);
	return true;
}

std::string get_test_temp_dir()
{
#ifdef _WIN32
	const char* pDirs[2] = { getenv("TEMP"), getenv("TMP") };
#else
	const char* pDirs[2] = { getenv("TMPDIR"), "/tmp" };
#endif
	for (const char* p : pDirs)
		if (p && *p)
			return std::string(p);
	return ".";
}

void test_png_writer(basisu::rand& rng)
{
	test_begin_group("PNG writer round trips");

	const png_writer_mode saved_mode = get_default_png_writer_mode();
#if !BASISU_SUPPORT_FPNG
	check(saved_mode == png_writer_mode::cMiniz, "default PNG writer mode should be cMiniz when BASISU_SUPPORT_FPNG=0");
	{
		const uint8_t px[4] = { 1, 2, 3, 255 };
		uint8_vec png;
		std::string err;
		const bool ok = write_png_to_memory(png, px, 1, 1, 4, 8, err, false);
		check(!ok && (err == "write_png_to_memory: PNG writing requires BASISU_SUPPORT_FPNG=1"), "write_png_to_memory fails cleanly when BASISU_SUPPORT_FPNG=0: %s", err.c_str());
	}

	// Verify save_png() miniz fallback round-trip when BASISU_SUPPORT_FPNG=0.
	{
		char suffix[96];
		snprintf(suffix, sizeof(suffix), "%08x_%s", rng.urand32(), get_test_unique_tag().c_str());
		const std::string base = get_test_temp_dir() + "/basisu_unpack_selftest_miniz_" + suffix;
		const std::string probe_name = base + "_probe.bin";
		uint8_vec probe(4);
		const bool writable = write_vec_to_file(probe_name.c_str(), probe);
		remove(probe_name.c_str());
		if (writable)
		{
			const std::string sp_fn = base + ".png";
			image src_img(17, 13);
			for (uint32_t y = 0; y < 13; y++)
				for (uint32_t x = 0; x < 17; x++)
					src_img(x, y).set((x * 13 + y * 7) & 255, (x * 5 + y * 19) & 255, (x * 23 + y * 3) & 255, ((x + y) & 1) ? 255 : 128);
			const bool sok = save_png(sp_fn.c_str(), src_img);
			image dec;
			const bool lok = sok && load_png(sp_fn.c_str(), dec);
			remove(sp_fn.c_str());
			uint32_t bad = 0;
			if (lok && (dec.get_width() == 17) && (dec.get_height() == 13))
			{
				for (uint32_t y = 0; y < 13; y++)
					for (uint32_t x = 0; x < 17; x++)
						if (dec(x, y) != src_img(x, y))
							bad++;
			}
			else
				bad = 1;
			check(sok && lok && !bad, "save_png miniz fallback round-trip (save=%d load=%d bad=%u)", (int)sok, (int)lok, bad);
		}
		else
			test_not_run("save_png miniz fallback round-trip (the temp directory isn't writable)");
	}
	test_not_run("write_png_to_memory fpng2 round trips (BASISU_SUPPORT_FPNG=0)");
	test_end_group("(BASISU_SUPPORT_FPNG=0)");
#else
	check(saved_mode == png_writer_mode::cFPNG_Fast, "default PNG writer mode should be cFPNG_Fast");

	const png_writer_mode modes[2] = { png_writer_mode::cFPNG_Fast, png_writer_mode::cFPNG_Slower };
	const char* mode_names[2] = { "fpng_fast", "fpng_slower" };

	const uint32_t sizes[3][2] = { { 1, 1 }, { 7, 5 }, { 67, 33 } };
	for (uint32_t mi = 0; mi < 2; mi++)
	{
		set_default_png_writer_mode(modes[mi]);
		check(get_default_png_writer_mode() == modes[mi], "set_default_png_writer_mode(%s)", mode_names[mi]);
		for (uint32_t bits = 8; bits <= 16; bits += 8)
		{
			for (uint32_t chans = 1; chans <= 4; chans++)
			{
				for (const auto& sz : sizes)
				{
					const uint32_t w = sz[0], h = sz[1];
					basisu::vector<uint16_t> src((size_t)w * h * chans);
					uint8_vec src8(src.size());
					for (size_t i = 0; i < src.size(); i++)
					{
						// Smooth gradients plus noise, so every filter type gets picked somewhere.
						const uint32_t r = rng.urand32();
						const uint32_t x = (uint32_t)((i / chans) % w), y = (uint32_t)((i / chans) / w);
						uint32_t v = (x * 37 + y * 11 + (uint32_t)(i % chans) * 50) + (((r & 7) == 0) ? (r >> 16) : 0);
						v = (bits == 8) ? (v & 0xFF) : ((v * 251) & 0xFFFF);
						src[i] = (uint16_t)v;
						src8[i] = (uint8_t)v;
					}

					for (uint32_t srgb = 0; srgb < 2; srgb++)
					{
						uint8_vec png;
						std::string err;
						const bool ok = write_png_to_memory(png, (bits == 8) ? (const void*)src8.data() : (const void*)src.data(), w, h, chans, bits, err, srgb != 0);
						check(ok, "write [%s] %u-bit %u-channel %ux%u srgb=%u: %s", mode_names[mi], bits, chans, w, h, srgb, err.c_str());
						if (!ok)
							continue;

						uint32_t rw = 0, rh = 0, rc = 0, rb = 0;
						basisu::vector<uint16_t> back;
						const bool rok = test_read_png(png, rw, rh, rc, rb, back, err);
						check(rok && (rw == w) && (rh == h) && (rc == chans) && (rb == bits) && (g_test_png_srgb == (srgb != 0)),
							"read back [%s] %u-bit %u-channel %ux%u srgb=%u (got=%d): %s", mode_names[mi], bits, chans, w, h, srgb, (int)g_test_png_srgb, err.c_str());
						if (rok && (back.size() == src.size()))
							check(memcmp(back.data(), src.data(), src.size() * 2) == 0, "[%s] %u-bit %u-channel %ux%u srgb=%u: samples differ", mode_names[mi], bits, chans, w, h, srgb);

						// basisu's own PNG loader (RGBA8; 16-bit samples come back as 8 bits) must accept it too.
						image li;
						const bool lok = load_png(png.data(), png.size(), li, "selftest.png");
						check(lok && (li.get_width() == w) && (li.get_height() == h), "load_png [%s] of %u-bit %u-channel %ux%u srgb=%u", mode_names[mi], bits, chans, w, h, srgb);
						if (lok && (li.get_width() == w) && (li.get_height() == h))
						{
							uint32_t bad = 0;
							for (uint32_t y = 0; y < h; y++)
							{
								for (uint32_t x = 0; x < w; x++)
								{
									const uint16_t* s = &src[((size_t)y * w + x) * chans];
									uint32_t e[4];
									if (chans <= 2)
										e[0] = e[1] = e[2] = s[0];
									else
									{
										e[0] = s[0];
										e[1] = s[1];
										e[2] = s[2];
									}
									e[3] = (chans == 2) ? s[1] : ((chans == 4) ? s[3] : ((bits == 8) ? 255 : 65535));
									for (uint32_t c = 0; c < 4; c++)
									{
										const int e8 = (bits == 8) ? (int)e[c] : (int)(e[c] >> 8);
										if (abs((int)li(x, y)[c] - e8) > ((bits == 8) ? 0 : 1))
											bad++;
									}
								}
							}
							check(!bad, "load_png [%s] of %u-bit %u-channel %ux%u srgb=%u: %u samples differ", mode_names[mi], bits, chans, w, h, srgb, bad);
						}
					}
				}
			}
		}
	}

	// fpng2 SIMD determinism: level 0 (portable scalar) vs level 3 (max supported SIMD) must produce 100% bit-identical PNG bytes.
	// When SIMD is disabled (-no_simd / basisu_encoder_init(..., false)), run level 0 only so we never execute SIMD instructions
	// (while preserving the shared rng stream for downstream self-test phases).
	{
		const uint32_t saved_simd_level = fpng2::fpng_get_simd_level();
		const uint32_t w = 131, h = 65;
		for (uint32_t mi = 0; mi < 2; mi++)
		{
			set_default_png_writer_mode(modes[mi]);
			for (uint32_t bits = 8; bits <= 16; bits += 8)
			{
				for (uint32_t chans = 1; chans <= 4; chans++)
				{
					basisu::vector<uint16_t> src16((size_t)w * h * chans);
					uint8_vec src8(src16.size());
					for (size_t i = 0; i < src16.size(); i++)
					{
						const uint32_t r = rng.urand32();
						const uint32_t x = (uint32_t)((i / chans) % w), y = (uint32_t)((i / chans) / w);
						uint32_t v = (x * 19 + y * 29 + (uint32_t)(i % chans) * 41) + (((r & 3) == 0) ? (r >> 16) : 0);
						src8[i] = (uint8_t)(v & 0xFF);
						src16[i] = (uint16_t)((v * 257) & 0xFFFF);
					}
					const void* pSrc = (bits == 8) ? (const void*)src8.data() : (const void*)src16.data();

					uint8_vec png0, png3;
					std::string err0, err3;
					fpng2::fpng_set_simd_level(0);
					const bool ok0 = write_png_to_memory(png0, pSrc, w, h, chans, bits, err0, true);
					if (g_use_simd_if_available)
					{
						fpng2::fpng_set_simd_level(3);
						const bool ok3 = write_png_to_memory(png3, pSrc, w, h, chans, bits, err3, true);
						check(ok0 && ok3 && (png0.size() == png3.size()) && !png0.empty() && (memcmp(png0.data(), png3.data(), png0.size()) == 0),
							"fpng2 SIMD level 0 vs 3 bit-identity [%s] %u-bit %u-ch %ux%u (sz0=%zu sz3=%zu)", mode_names[mi], bits, chans, w, h, png0.size(), png3.size());
					}
					else
					{
						check(ok0 && !png0.empty(), "fpng2 scalar encode [%s] %u-bit %u-ch %ux%u (sz0=%zu)", mode_names[mi], bits, chans, w, h, png0.size());
					}
				}
			}
		}
		fpng2::fpng_set_simd_level(saved_simd_level);
	}

	// Verify write_png_to_memory() still succeeds cleanly via fpng2 when default mode is set to cMiniz.
	{
		set_default_png_writer_mode(png_writer_mode::cMiniz);
		check(get_default_png_writer_mode() == png_writer_mode::cMiniz, "set_default_png_writer_mode(miniz)");
		const uint8_t px[16] = { 10, 20, 30, 255, 40, 50, 60, 128, 70, 80, 90, 64, 100, 110, 120, 0 };
		uint8_vec png;
		std::string err;
		uint32_t rw = 0, rh = 0, rc = 0, rb = 0;
		basisu::vector<uint16_t> back;
		const bool ok = write_png_to_memory(png, px, 2, 2, 4, 8, err, true) && test_read_png(png, rw, rh, rc, rb, back, err);
		uint32_t bad = 0;
		if (ok && (rw == 2) && (rh == 2) && (rc == 4) && (rb == 8) && g_test_png_srgb && (back.size() == 16))
		{
			for (size_t i = 0; i < 16; i++)
				if (back[i] != px[i])
					bad++;
		}
		else
			bad = 1;
		check(ok && !bad, "write_png_to_memory with cMiniz mode still encodes cleanly via fpng2 (bad=%u, err=%s)", bad, err.c_str());
	}

	set_default_png_writer_mode(saved_mode);
	test_end_group();
#endif
}

// Decodes an in-memory PNG output with the test reader.
bool read_png_output(const unpack_output& o, uint32_t& w, uint32_t& h, uint32_t& chans, uint32_t& bits, basisu::vector<uint16_t>& samples)
{
	std::string err;
	if (o.m_exr || !test_read_png(o.m_data, w, h, chans, bits, samples, err))
	{
		printf("    (PNG output%s: %s)\n", o.m_suffix.c_str(), o.m_exr ? "is EXR" : err.c_str());
		return false;
	}
	return true;
}

// The output policy, on memory buffers (build_unpacked_outputs()), so it needs no writable directory (e.g. WASI without a preopened
// /tmp). One file round trip at the end (save_unpacked_image(), EXR storage) runs only when the temp directory is writable.
void test_save_policy(basisu::rand& rng)
{
	test_begin_group("output policy (in memory)");

	basisu::vector<unpack_output> outs;
	unpack_save_result r;
	auto build = [&](const unpacked_image& img, const unpack_save_options& o) -> bool
	{
		std::string err;
		const bool ok = build_unpacked_outputs(img, o, outs, &r, err);
		if (!ok)
			printf("    (build failed: %s)\n", err.c_str());
		return ok;
	};
	uint32_t w, h, c, b;
	basisu::vector<uint16_t> s;

	// LDR8 RGBA: alpha written only when some alpha isn't 255 (or forced); m_alpha 0 drops it.
	{
		unpacked_image img;
		img.alloc(unpacked_kind::cLDR8, 3, 2);
		img.m_channels = channel_set::cRGBA;
		img.m_alpha_stored = true;
		for (uint32_t y = 0; y < 2; y++)
			for (uint32_t x = 0; x < 3; x++)
				img.m_ldr(x, y).set(x * 10, y * 20, 7, 255);

		unpack_save_options o;
		check(build(img, o) && (outs.size() == 1) && (r.m_num_chans == 3) && !r.m_wrote_alpha && (r.m_png_bits == 8) && !outs[0].m_exr &&
			outs[0].m_suffix.empty(), "opaque RGBA -> RGB");
		o.m_alpha = 1;
		check(build(img, o) && (r.m_num_chans == 4) && r.m_wrote_alpha, "forced alpha -> RGBA");
		o.m_alpha = -1;
		img.m_ldr(2, 1).a = 254;
		check(build(img, o) && (r.m_num_chans == 4), "translucent RGBA -> RGBA");
		if (read_png_output(outs[0], w, h, c, b, s))
			check((w == 3) && (h == 2) && (c == 4) && (s[(1 * 3 + 2) * 4 + 3] == 254) && (s[(1 * 3 + 2) * 4 + 0] == 20), "RGBA PNG contents");
		else
			check(false, "read back failed");

		o.m_alpha = 0;
		check(build(img, o) && (r.m_num_chans == 3), "m_alpha 0 -> RGB");

		// Swizzle rrr1: gray, no alpha.
		o.m_alpha = -1;
		memcpy(o.m_swizzle, "rrr1", 4);
		check(build(img, o) && (r.m_num_chans == 1), "swizzle rrr1 -> gray");

		// y flip.
		memcpy(o.m_swizzle, "rgba", 4);
		o.m_y_flip = true;
		if (build(img, o) && read_png_output(outs[0], w, h, c, b, s))
			check((s[(0 * 3 + 2) * 4 + 3] == 254) && (s[(0 * 3 + 1) * 4 + 1] == 20), "y flip");
		else
			check(false, "y flip");
		o.m_y_flip = false;

		// Split alpha: _rgb (RGB) + _a (gray); with m_alpha 0: one output, no suffix.
		o.m_split_alpha = true;
		check(build(img, o) && (outs.size() == 2) && (r.m_num_chans == 3), "split alpha");
		if (outs.size() == 2)
		{
			check((outs[0].m_suffix == "_rgb") && (outs[1].m_suffix == "_a"), "split alpha suffixes");
			if (read_png_output(outs[1], w, h, c, b, s))
				check((c == 1) && (s[1 * 3 + 2] == 254) && (s[0] == 255), "split alpha contents");
		}
		o.m_alpha = 0;
		check(build(img, o) && (outs.size() == 1) && outs[0].m_suffix.empty() && (r.m_num_chans == 3), "split alpha with m_alpha 0");
	}

	// Luminance -> gray; LA -> gray + alpha.
	{
		unpacked_image img;
		img.alloc(unpacked_kind::cLDR8, 2, 2);
		img.m_channels = channel_set::cLA;
		img.m_alpha_stored = true;
		for (uint32_t i = 0; i < 4; i++)
			img.m_ldr(i & 1, i >> 1).set(i * 40, i * 40, i * 40, 100);
		unpack_save_options o;
		check(build(img, o) && (r.m_num_chans == 2), "LA -> gray + alpha");
		img.m_channels = channel_set::cL;
		img.m_alpha_stored = false;
		// The default writes the decoded alpha when it isn't opaque, whatever the image is labelled (its non-opaque texels counted for the caller).
		check(build(img, o) && (r.m_num_chans == 2) && r.m_wrote_alpha && (r.m_alpha_non_opaque_texels == 4), "L labelled opaque, alpha 100 -> gray + alpha");
		for (uint32_t i = 0; i < 4; i++)
			img.m_ldr(i & 1, i >> 1).a = 255;
		check(build(img, o) && (r.m_num_chans == 1) && !r.m_wrote_alpha && !r.m_alpha_non_opaque_texels, "L -> gray");
		img.m_ldr(1, 1).a = 254;
		check(build(img, o) && (r.m_num_chans == 2) && (r.m_alpha_non_opaque_texels == 1), "L, one alpha 254 -> gray + alpha");
		o.m_alpha = 0;
		check(build(img, o) && (r.m_num_chans == 1) && !r.m_alpha_non_opaque_texels, "L, one alpha 254, m_alpha 0 -> gray");

		// Split alpha decided per file (m_split_alpha_file, unpacked_image_has_alpha_to_write()): an image labelled opaque with opaque alpha has
		// no alpha to write and gets no _a output on its own, but does when the caller says another image of the file has some (all 255).
		o.m_alpha = -1;
		o.m_split_alpha = true;
		check(unpacked_image_has_alpha_to_write(img, o), "has alpha to write: one alpha 254");
		img.m_ldr(1, 1).a = 255;
		check(!unpacked_image_has_alpha_to_write(img, o), "has alpha to write: opaque, labelled opaque");
		check(build(img, o) && (outs.size() == 1) && (outs[0].m_suffix == "_rgb"), "split alpha, opaque image alone -> _rgb only");
		o.m_split_alpha_file = true;
		bool all255 = build(img, o) && (outs.size() == 2) && (outs[1].m_suffix == "_a") && read_png_output(outs[1], w, h, c, b, s) && (c == 1) && (s.size() == 4);
		for (uint32_t i = 0; all255 && (i < s.size()); i++)
			all255 = (s[i] == 255);
		check(all255, "split alpha, opaque image, m_split_alpha_file -> _rgb + _a (all 255)");
		o.m_alpha = 0;
		check(!unpacked_image_has_alpha_to_write(img, o) && build(img, o) && (outs.size() == 1) && outs[0].m_suffix.empty(), "m_split_alpha_file with m_alpha 0 -> one output");
		o.m_alpha = 1;
		o.m_split_alpha_file = false;
		check(unpacked_image_has_alpha_to_write(img, o), "has alpha to write: m_alpha 1");
		o.m_alpha = -1;
		img.m_alpha_stored = true;
		check(unpacked_image_has_alpha_to_write(img, o), "has alpha to write: labelled with alpha");
		img.m_alpha_stored = false;
		memcpy(o.m_swizzle, "rgb1", 4);
		check(!unpacked_image_has_alpha_to_write(img, o), "has alpha to write: swizzle rgb1");
		memcpy(o.m_swizzle, "rgbr", 4);
		check(unpacked_image_has_alpha_to_write(img, o), "has alpha to write: swizzle rgbr");
	}

	// HDR (float) labelled without alpha (basisu's HDR formats, ASTC HDR): the decoded alpha is still written when it isn't exactly 1.0 (values
	// above 1, negative and NaN count), and always with m_alpha 1 (-force_alpha); never with m_alpha 0.
	{
		unpacked_image img;
		img.alloc(unpacked_kind::cFloat, 4, 1);
		img.m_channels = channel_set::cRGB;
		img.m_alpha_stored = false;
		img.m_hdr = true;
		for (uint32_t i = 0; i < 4; i++)
			img.m_channel_bits[i] = 16;
		for (uint32_t x = 0; x < 4; x++)
			img.m_float(x, 0).set(2.0f + x, 0.5f, 8.0f, 1.0f);
		unpack_save_options o;
		check(build(img, o) && outs[0].m_exr && (outs[0].m_exr_chans == 3) && !r.m_wrote_alpha && !r.m_alpha_non_opaque_texels, "HDR, alpha all 1.0 -> RGB EXR");
		o.m_alpha = 1;
		check(build(img, o) && (outs[0].m_exr_chans == 4) && r.m_wrote_alpha && !r.m_alpha_non_opaque_texels && (outs[0].m_exr_image(3, 0)[3] == 1.0f),
			"HDR, alpha all 1.0, m_alpha 1 -> RGBA EXR, alpha 1.0");
		const float alphas[4] = { 0.25f, 3.5f, -1.0f, 1.0f };
		for (uint32_t x = 0; x < 4; x++)
			img.m_float(x, 0)[3] = alphas[x];
		for (int a = -1; a <= 1; a++)
		{
			o.m_alpha = a;
			const bool ok = build(img, o) && (outs.size() == 1);
			if (a == 0)
				check(ok && (outs[0].m_exr_chans == 3) && !r.m_wrote_alpha && !r.m_alpha_non_opaque_texels, "HDR alpha, m_alpha 0 -> RGB");
			else
			{
				bool same = ok && (outs[0].m_exr_chans == 4) && r.m_wrote_alpha && (r.m_alpha_non_opaque_texels == 3);
				for (uint32_t x = 0; same && (x < 4); x++)
					same = (outs[0].m_exr_image(x, 0)[3] == alphas[x]) && (outs[0].m_exr_image(x, 0)[0] == 2.0f + x);
				check(same, "HDR alpha (0.25, 3.5, -1, 1), m_alpha %d -> RGBA EXR with the decoded alpha", a);
			}
		}
		img.m_float(0, 0)[3] = std::numeric_limits<float>::quiet_NaN();
		o.m_alpha = -1;
		check(build(img, o) && (outs[0].m_exr_chans == 4) && (r.m_alpha_non_opaque_texels == 3), "HDR alpha with a NaN -> RGBA, NaN counted");
		o.m_split_alpha = true;
		check(build(img, o) && (outs.size() == 2) && (outs[0].m_suffix == "_rgb") && (outs[0].m_exr_chans == 3) && (outs[1].m_exr_chans == 1) &&
			(outs[1].m_exr_image(1, 0)[0] == 3.5f) && (r.m_alpha_non_opaque_texels == 3), "HDR alpha, split -> _rgb + _a");
		// Labelled with alpha (e.g. RGBA half): the same output and count (the label doesn't matter).
		img.m_alpha_stored = true;
		o.m_split_alpha = false;
		check(build(img, o) && (outs[0].m_exr_chans == 4) && (r.m_alpha_non_opaque_texels == 3), "HDR alpha labelled stored -> RGBA, counted");
		// Alpha from a swizzle (here '0'): written, not counted (the count is the decoded alpha's).
		memcpy(o.m_swizzle, "rgb0", 4);
		check(build(img, o) && (outs[0].m_exr_chans == 4) && !r.m_alpha_non_opaque_texels, "HDR, swizzle rgb0 -> RGBA, not counted");
	}

	// SNORM (plan section 12): m_signed_out alone decides (m_type and m_png_bits don't apply). EXR keeps the true values; png8/png16 map
	// x * 0.5 + 0.5, rounded half up. cClamp (API only) maps negatives to 0.
	{
		unpacked_image img;
		img.alloc(unpacked_kind::cFloat, 5, 1);
		img.m_channels = channel_set::cR;
		img.m_snorm = true;
		const float vals[5] = { -1.0f, 0.0f, 1.0f, 0.25f, -0.5f };
		for (uint32_t x = 0; x < 5; x++)
			img.m_float(x, 0).set(vals[x], 0.0f, 0.0f, 1.0f);

		unpack_save_options o;
		o.m_type = unpack_output_type::cPNG;	// ignored for SNORM data
		o.m_png_bits = 16;						// ignored for SNORM data
		check(build(img, o) && r.m_exr && outs[0].m_exr && (outs[0].m_exr_chans == 3) && (outs[0].m_exr_image(0, 0)[0] == -1.0f) &&
			(outs[0].m_exr_image(3, 0)[0] == 0.25f), "SNORM default: EXR with the signed values");

		o.m_signed_out = unpack_signed_out::cPNG8;
		if (build(img, o) && read_png_output(outs[0], w, h, c, b, s))
			check(r.m_signed_mapped && (b == 8) && (c == 3) && (s[0] == 0) && (s[3] == 128) && (s[6] == 255) && (s[9] == 159) && (s[12] == 64) && (s[4] == 128),
				"SNORM png8 bias: %u %u %u %u %u (G %u)", s[0], s[3], s[6], s[9], s[12], s[4]);
		else
			check(false, "SNORM png8");

		o.m_signed_out = unpack_signed_out::cPNG16;
		o.m_png_bits = 8;	// ignored for SNORM data
		if (build(img, o) && read_png_output(outs[0], w, h, c, b, s))
			check((b == 16) && (s[0] == 0) && (s[3] == 32768) && (s[6] == 65535) && (s[9] == 40959) && (s[12] == 16384) && (s[4] == 32768),
				"SNORM png16 bias: %u %u %u %u %u (G %u)", s[0], s[3], s[6], s[9], s[12], s[4]);
		else
			check(false, "SNORM png16");

		o.m_signed_png = unpack_signed_png::cClamp;
		o.m_signed_out = unpack_signed_out::cPNG8;
		if (build(img, o) && read_png_output(outs[0], w, h, c, b, s))
			check((s[0] == 0) && (s[3] == 0) && (s[6] == 255) && (s[9] == 64) && (s[12] == 0), "SNORM png8 clamp: %u %u %u %u %u", s[0], s[3], s[6], s[9], s[12]);
		else
			check(false, "SNORM clamp");

		// 16-bit SNORM data from the decoder: every png16 sample is round((v / 32767) * 0.5 + 0.5) * 65535), computed here exactly from the
		// decoded float (whose x * 0.5 + 0.5 is exact in double).
		uint8_vec raw(256 * 2);
		const int16_t svals[8] = { -32768, -32767, -16384, -1, 0, 1, 16383, 32767 };
		for (uint32_t i = 0; i < 256; i++)
		{
			const int16_t v = (i < 8) ? svals[i] : (int16_t)(rng.urand32() & 0xFFFF);
			raw[i * 2] = (uint8_t)v;
			raw[i * 2 + 1] = (uint8_t)((uint16_t)v >> 8);
		}
		unpacked_image s16;
		const uncompressed_layout& layout = get_uncompressed_layout(uncompressed_format::cR16_SNORM);
		unpack_save_options o16;
		o16.m_signed_out = unpack_signed_out::cPNG16;
		if (test_decode(unpack_format::cUncompressed, raw.data(), raw.size(), 256, 1, s16, -1, false, &layout) && build(s16, o16) &&
			read_png_output(outs[0], w, h, c, b, s))
		{
			uint32_t bad = 0;
			for (uint32_t i = 0; i < 256; i++)
			{
				const double x = (double)s16.m_float(i, 0)[0];
				const uint32_t e = (uint32_t)floor((x * 0.5 + 0.5) * 65535.0 + 0.5);
				if (s[i * 3] != e)
					bad++;
			}
			check(!bad && (s[0] == 0) && (s[4 * 3] == 32768) && (s[7 * 3] == 65535), "R16 SNORM png16: %u samples differ", bad);
		}
		else
			check(false, "R16 SNORM png16");
	}

	// HDR float: EXR in memory (half by default, float32 for float32 sources) and PNG (clamped, 16-bit).
	{
		unpacked_image img;
		img.alloc(unpacked_kind::cFloat, 2, 2);
		img.m_channels = channel_set::cRGBA;
		img.m_alpha_stored = true;
		img.m_hdr = true;
		for (uint32_t i = 0; i < 4; i++)
			img.m_channel_bits[i] = 16;
		img.m_float(0, 0).set(3.0f, 0.5f, 1.0f / 3.0f, 0.5f);
		img.m_float(1, 1).set(-2.0f, 100.0f, 0.0f, 1.0f);

		unpack_save_options o;
		check(build(img, o) && r.m_exr && !r.m_exr_float32 && (outs[0].m_exr_chans == 4) && (outs[0].m_exr_image(0, 0)[2] == 1.0f / 3.0f), "HDR EXR output");
		img.m_float32 = true;
		check(build(img, o) && r.m_exr_float32 && outs[0].m_exr_float32, "float32 EXR output");
		o.m_split_alpha = true;
		check(build(img, o) && (outs.size() == 2) && (outs[1].m_exr_chans == 1) && (outs[1].m_exr_image(0, 0)[0] == 0.5f), "split EXR alpha");
		o.m_split_alpha = false;

		o.m_type = unpack_output_type::cPNG;
		if (build(img, o) && read_png_output(outs[0], w, h, c, b, s))
			check(r.m_clamped && (b == 16) && (c == 4) && (s[0] == 65535) && (s[1] == 32768) && (s[12] == 0) && (s[13] == 65535), "HDR to PNG clamp");
		else
			check(false, "HDR PNG");
	}

	// EAC R11 to an 8-bit PNG matches basisu's 8-bit EAC decoder ((v * 255 + 1023) / 2047, what -unpack_png writes) bit for bit, and every
	// 11-bit value goes 11 -> 16 -> 8 bits as (v * 255 + 1023) / 2047.
	{
		uint32_t bad = 0;
		for (uint32_t iter = 0; iter < 32; iter++)
		{
			uint8_t blk[8];
			for (uint32_t i = 0; i < 8; i++)
				blk[i] = (uint8_t)rng.urand32();
			color_rgba ref[16];
			for (uint32_t i = 0; i < 16; i++)
				ref[i].set(0, 0, 0, 255);
			unpack_block(texture_format::cETC2_R11_EAC, blk, ref, false);

			unpacked_image img;
			unpack_save_options o;
			o.m_png_bits = 8;
			if (test_decode(unpack_format::cEAC_R11, blk, 8, 4, 4, img) && build(img, o) && read_png_output(outs[0], w, h, c, b, s) && (b == 8) && (c == 3))
			{
				for (uint32_t i = 0; i < 16; i++)
					if (s[i * 3] != ref[i].r)
						bad++;
			}
			else
				bad++;
		}
		check(!bad, "EAC R11 8-bit PNG vs unpack_block(cETC2_R11_EAC): %u mismatches", bad);

		unpacked_image img;
		img.alloc(unpacked_kind::cUNorm16, 2048, 1);
		img.m_channels = channel_set::cR;
		img.m_channel_bits[0] = 11;
		for (uint32_t v = 0; v < 2048; v++)
			img.get_u16_ptr(v, 0)[0] = (uint16_t)((v * 65535 * 2 + 2047) / (2047 * 2));
		unpack_save_options o;
		o.m_png_bits = 8;
		bad = 0;
		if (build(img, o) && read_png_output(outs[0], w, h, c, b, s))
		{
			for (uint32_t v = 0; v < 2048; v++)
				if (s[v * 3] != (v * 255 + 1023) / 2047)
					bad++;
		}
		else
			bad++;
		check(!bad, "11-bit -> 16 -> 8 bit: %u mismatches", bad);

		o.m_png_bits = 0;
		if (build(img, o) && read_png_output(outs[0], w, h, c, b, s))
			check((b == 16) && (s[2047 * 3] == 65535) && (s[1 * 3] == 32), "EAC 16-bit PNG");
		else
			check(false, "EAC 16-bit");
	}

	// Files: save_unpacked_image() and the EXR sample types, only when the temp directory is writable.
	char suffix[96];
	snprintf(suffix, sizeof(suffix), "%08x_%s", rng.urand32(), get_test_unique_tag().c_str());
	const std::string base = get_test_temp_dir() + "/basisu_unpack_selftest_" + suffix;
	const std::string probe_name = base + "_probe.bin";
	uint8_vec probe(4);
	const bool writable = write_vec_to_file(probe_name.c_str(), probe);
	remove(probe_name.c_str());
	if (writable)
	{
		unpacked_image img;
		img.alloc(unpacked_kind::cFloat, 2, 1);
		img.m_channels = channel_set::cRGB;
		img.m_hdr = true;
		img.m_float(0, 0).set(1.0f / 3.0f, -2.0f, 3.0f, 1.0f);
		img.m_float(1, 0).set(0.0f, 0.0f, 0.0f, 0.25f);
		img.m_alpha_stored = true;

		for (uint32_t f32 = 0; f32 < 2; f32++)
		{
			unpack_save_options o;
			o.m_exr_float = (int)f32;
			std::string err;
			imagef back;
			int n = 0;
			if (save_unpacked_image(base, img, o, &r, err) && (r.m_files.size() == 1) && read_exr(r.m_files[0].c_str(), back, n))
				check((n == 4) && (back(0, 0)[1] == -2.0f) && (back(1, 0)[3] == 0.25f) &&
					(f32 ? (back(0, 0)[0] == 1.0f / 3.0f) : ((back(0, 0)[0] != 1.0f / 3.0f) && (fabsf(back(0, 0)[0] - 1.0f / 3.0f) < 1e-3f))),
					"EXR file %s", f32 ? "float32" : "half");
			else
				check(false, "EXR file save/read: %s", err.c_str());
			for (uint32_t i = 0; i < r.m_files.size(); i++)
				remove(r.m_files[i].c_str());
		}

		// A PNG through the file path, read back.
		unpacked_image l;
		l.alloc(unpacked_kind::cLDR8, 3, 3);
		l.m_channels = channel_set::cRGB;
		l.m_ldr(1, 2).set(9, 8, 7, 255);
		unpack_save_options o;
		std::string err;
		uint8_vec f;
		if (save_unpacked_image(base, l, o, &r, err) && (r.m_files.size() == 1) && (r.m_files[0] == base + ".png") && read_file_to_vec(r.m_files[0].c_str(), f))
		{
			check(test_read_png(f, w, h, c, b, s, err) && (c == 3) && (s[(2 * 3 + 1) * 3] == 9), "PNG file contents");
			remove(r.m_files[0].c_str());
		}
		else
			check(false, "PNG file save: %s", err.c_str());

		// save_png() round-trips for Grayscale, RGB, and RGBA across all 3 PNG writer modes, verified with Wuffs load_png().
		{
			const png_writer_mode saved_mode = get_default_png_writer_mode();
			const png_writer_mode modes[3] = { png_writer_mode::cFPNG_Fast, png_writer_mode::cFPNG_Slower, png_writer_mode::cMiniz };
			const char* mode_names[3] = { "fpng_fast", "fpng_slower", "miniz" };

			const uint32_t sw = 37, sh = 23;
			image src_img(sw, sh);
			for (uint32_t y = 0; y < sh; y++)
				for (uint32_t x = 0; x < sw; x++)
					src_img(x, y).set((x * 13 + y * 7) & 255, (x * 5 + y * 19) & 255, (x * 23 + y * 3) & 255, ((x + y) & 1) ? 255 : (uint8_t)((x * 7 + y * 11) & 254));

			const std::string sp_fn = base + "_save_png.png";
			for (uint32_t mi = 0; mi < 3; mi++)
			{
				set_default_png_writer_mode(modes[mi]);

				// 1. Grayscale (cImageSaveGrayscale, channel 1 = G)
				{
					image dec;
					const bool ok = save_png(sp_fn.c_str(), src_img, cImageSaveGrayscale, 1) && load_png(sp_fn.c_str(), dec);
					remove(sp_fn.c_str());
					uint32_t bad = 0;
					if (ok && (dec.get_width() == sw) && (dec.get_height() == sh))
					{
						for (uint32_t y = 0; y < sh; y++)
							for (uint32_t x = 0; x < sw; x++)
							{
								const uint8_t g = src_img(x, y).g;
								if ((dec(x, y).r != g) || (dec(x, y).g != g) || (dec(x, y).b != g) || (dec(x, y).a != 255))
									bad++;
							}
					}
					else
						bad = 1;
					check(ok && !bad, "save_png [%s] Grayscale round-trip (bad=%u)", mode_names[mi], bad);
				}

				// 2. RGB (cImageSaveIgnoreAlpha)
				{
					image dec;
					const bool ok = save_png(sp_fn.c_str(), src_img, cImageSaveIgnoreAlpha) && load_png(sp_fn.c_str(), dec);
					remove(sp_fn.c_str());
					uint32_t bad = 0;
					if (ok && (dec.get_width() == sw) && (dec.get_height() == sh))
					{
						for (uint32_t y = 0; y < sh; y++)
							for (uint32_t x = 0; x < sw; x++)
							{
								const color_rgba& p = src_img(x, y);
								if ((dec(x, y).r != p.r) || (dec(x, y).g != p.g) || (dec(x, y).b != p.b) || (dec(x, y).a != 255))
									bad++;
							}
					}
					else
						bad = 1;
					check(ok && !bad, "save_png [%s] RGB round-trip (bad=%u)", mode_names[mi], bad);
				}

				// 3. RGBA (default flags, translucent pixels present)
				{
					image dec;
					const bool ok = save_png(sp_fn.c_str(), src_img) && load_png(sp_fn.c_str(), dec);
					remove(sp_fn.c_str());
					uint32_t bad = 0;
					if (ok && (dec.get_width() == sw) && (dec.get_height() == sh))
					{
						for (uint32_t y = 0; y < sh; y++)
							for (uint32_t x = 0; x < sw; x++)
							{
								if (dec(x, y) != src_img(x, y))
									bad++;
							}
					}
					else
						bad = 1;
					check(ok && !bad, "save_png [%s] RGBA round-trip (bad=%u)", mode_names[mi], bad);
				}
			}
			set_default_png_writer_mode(saved_mode);
		}
		test_end_group();
	}
	else
	{
		test_not_run("the writers' file round trips (the temp directory isn't writable)");
		test_end_group("(file round trips skipped: the temp directory isn't writable)");
	}
}
