// basisu_unpack_test_decoders.cpp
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
// Self test: the format tables, the uncompressed layouts, the block decoders (new ones vs spec references, the rest vs gpu_image), the
// invalid-block policy, the ASTC decoder agreement, BC6H mode 11, tiny images and input validation, PVRTC1 2bpp.
#include "basisu_unpack_test.h"

struct layout_vector
{
	uncompressed_format m_fmt;
	uint32_t m_swap;
	uint8_t m_bytes[16];
	double m_expected[4];		// cLDR8 / cUNorm16: integers; cFloat: values
};

static const layout_vector g_layout_vectors[] =
{
	{ uncompressed_format::cR8G8B8A8_UNORM,  0, { 10, 20, 30, 40 }, { 10, 20, 30, 40 } },
	{ uncompressed_format::cB8G8R8A8_UNORM,  0, { 10, 20, 30, 40 }, { 30, 20, 10, 40 } },
	{ uncompressed_format::cB8G8R8X8_UNORM,  0, { 10, 20, 30, 40 }, { 30, 20, 10, 255 } },
	{ uncompressed_format::cR8G8B8X8_UNORM,  0, { 10, 20, 30, 40 }, { 10, 20, 30, 255 } },
	{ uncompressed_format::cB8G8R8_UNORM,    0, { 1, 2, 3 }, { 3, 2, 1, 255 } },
	{ uncompressed_format::cL8_UNORM,        0, { 77 }, { 77, 77, 77, 255 } },
	{ uncompressed_format::cA8_UNORM,        0, { 77 }, { 0, 0, 0, 77 } },
	{ uncompressed_format::cL8A8_UNORM,      0, { 5, 6 }, { 5, 5, 5, 6 } },
	{ uncompressed_format::cR8_UNORM,        0, { 9 }, { 9, 0, 0, 255 } },
	{ uncompressed_format::cR8G8_UNORM,      0, { 9, 8 }, { 9, 8, 0, 255 } },
	{ uncompressed_format::cR5G6B5_PACK16,   0, { 0x00, 0xF8 }, { 255, 0, 0, 255 } },
	{ uncompressed_format::cR5G6B5_PACK16,   0, { 0xE0, 0x07 }, { 0, 255, 0, 255 } },
	{ uncompressed_format::cR5G6B5_PACK16,   0, { 0x1F, 0x00 }, { 0, 0, 255, 255 } },
	{ uncompressed_format::cB5G6R5_PACK16,   0, { 0x1F, 0x00 }, { 255, 0, 0, 255 } },
	{ uncompressed_format::cA4R4G4B4_PACK16, 0, { 0x21, 0x43 }, { 51, 34, 17, 68 } },
	{ uncompressed_format::cR4G4B4A4_PACK16, 0, { 0x21, 0x43 }, { 68, 51, 34, 17 } },
	{ uncompressed_format::cA4B4G4R4_PACK16, 0, { 0x21, 0x43 }, { 17, 34, 51, 68 } },
	{ uncompressed_format::cB4G4R4A4_PACK16, 0, { 0x21, 0x43 }, { 34, 51, 68, 17 } },
	{ uncompressed_format::cX4R4G4B4_PACK16, 0, { 0x21, 0x43 }, { 51, 34, 17, 255 } },
	{ uncompressed_format::cA1R5G5B5_PACK16, 0, { 0x00, 0x80 }, { 0, 0, 0, 255 } },
	{ uncompressed_format::cA1R5G5B5_PACK16, 0, { 0xFF, 0x7F }, { 255, 255, 255, 0 } },
	{ uncompressed_format::cA1R5G5B5_PACK16, 0, { 0x00, 0x7C }, { 255, 0, 0, 0 } },
	{ uncompressed_format::cX1R5G5B5_PACK16, 0, { 0x00, 0x80 }, { 0, 0, 0, 255 } },
	{ uncompressed_format::cA1B5G5R5_PACK16, 0, { 0x1F, 0x00 }, { 255, 0, 0, 0 } },
	{ uncompressed_format::cR5G5B5A1_PACK16, 0, { 0x01, 0x00 }, { 0, 0, 0, 255 } },
	{ uncompressed_format::cR5G5B5A1_PACK16, 0, { 0x00, 0xF8 }, { 255, 0, 0, 0 } },
	{ uncompressed_format::cB5G5R5A1_PACK16, 0, { 0x00, 0xF8 }, { 0, 0, 255, 0 } },
	{ uncompressed_format::cR3G3B2_PACK8,    0, { 0xE0 }, { 255, 0, 0, 255 } },
	{ uncompressed_format::cR3G3B2_PACK8,    0, { 0x03 }, { 0, 0, 255, 255 } },
	{ uncompressed_format::cR3G3B2_PACK8,    0, { 0x24 }, { 36, 36, 0, 255 } },
	{ uncompressed_format::cB2G3R3_PACK8,    0, { 0x07 }, { 255, 0, 0, 255 } },
	{ uncompressed_format::cB2G3R3_PACK8,    0, { 0xC0 }, { 0, 0, 255, 255 } },
	{ uncompressed_format::cR8G8B8A8_PACK32, 0, { 0x44, 0x33, 0x22, 0x11 }, { 0x11, 0x22, 0x33, 0x44 } },
	{ uncompressed_format::cB8G8R8A8_PACK32, 0, { 0x44, 0x33, 0x22, 0x11 }, { 0x33, 0x22, 0x11, 0x44 } },
	{ uncompressed_format::cA8B8G8R8_PACK32, 0, { 1, 2, 3, 4 }, { 1, 2, 3, 4 } },
	{ uncompressed_format::cA8R8G8B8_PACK32, 0, { 1, 2, 3, 4 }, { 3, 2, 1, 4 } },
	{ uncompressed_format::cA2B10G10R10_PACK32, 0, { 0xFF, 0x03, 0, 0 }, { 65535, 0, 0, 0 } },
	{ uncompressed_format::cA2B10G10R10_PACK32, 0, { 0, 0, 0, 0xC0 }, { 0, 0, 0, 65535 } },
	{ uncompressed_format::cA2B10G10R10_PACK32, 0, { 0, 0, 0, 0x40 }, { 0, 0, 0, 21845 } },
	{ uncompressed_format::cA2R10G10B10_PACK32, 0, { 0xFF, 0x03, 0, 0 }, { 0, 0, 65535, 0 } },
	{ uncompressed_format::cR10G10B10A2_PACK32, 0, { 0, 0, 0xC0, 0xFF }, { 65535, 0, 0, 0 } },
	{ uncompressed_format::cB10G10R10A2_PACK32, 0, { 0x03, 0, 0xC0, 0xFF }, { 0, 0, 65535, 65535 } },
	{ uncompressed_format::cR8G8B8A8_SNORM,  0, { 0x80, 0x81, 0x7F, 0x00 }, { -1.0, -1.0, 1.0, 0.0 } },
	{ uncompressed_format::cR8_SNORM,        0, { 0xC0 }, { -64.0 / 127.0, 0, 0, 1 } },
	{ uncompressed_format::cB8G8R8_SNORM,    0, { 0x7F, 0x00, 0x80 }, { -1.0, 0.0, 1.0, 1.0 } },
	{ uncompressed_format::cR16_SNORM,       0, { 0x00, 0x80 }, { -1.0, 0, 0, 1 } },
	{ uncompressed_format::cR16_SNORM,       0, { 0xFF, 0x7F }, { 1.0, 0, 0, 1 } },
	{ uncompressed_format::cR16_SNORM,       0, { 0x01, 0x80 }, { -1.0, 0, 0, 1 } },
	{ uncompressed_format::cR16_UNORM,       0, { 0x34, 0x12 }, { 0x1234, 0, 0, 65535 } },
	{ uncompressed_format::cL16_UNORM,       0, { 0xFF, 0xFF }, { 65535, 65535, 65535, 65535 } },
	{ uncompressed_format::cA16_UNORM,       0, { 0x34, 0x12 }, { 0, 0, 0, 0x1234 } },
	{ uncompressed_format::cR16G16B16A16_SFLOAT, 0, { 0x00, 0x3C, 0x00, 0xC0, 0x00, 0x00, 0x00, 0x7C }, { 1.0, -2.0, 0.0, INFINITY } },
	{ uncompressed_format::cR32_SFLOAT,      0, { 0, 0, 0x80, 0x3F }, { 1.0, 0, 0, 1 } },
	{ uncompressed_format::cB10G11R11_UFLOAT_PACK32, 0, { 0xC0, 0x03, 0x20, 0x70 }, { 1.0, 2.0, 0.5, 1.0 } },
	{ uncompressed_format::cE5B9G9R9_UFLOAT_PACK32,  0, { 0x00, 0x01, 0x01, 0x80 }, { 1.0, 0.5, 0.0, 1.0 } },
	// Packed rows again with a distinct value in every field (catches a wrong bit position in the table; the random pass derives its packing from
	// the table, so it can't).
	{ uncompressed_format::cR5G6B5_PACK16, 0, { 0x1C, 0x1D }, { 24, 162, 231, 255 } },
	{ uncompressed_format::cB5G6R5_PACK16, 0, { 0x03, 0xE5 }, { 24, 162, 231, 255 } },
	{ uncompressed_format::cR5G5B5A1_PACK16, 0, { 0x78, 0x1C }, { 24, 140, 231, 0 } },
	{ uncompressed_format::cB5G5R5A1_PACK16, 0, { 0x46, 0xE4 }, { 24, 140, 231, 0 } },
	{ uncompressed_format::cA1B5G5R5_PACK16, 0, { 0x23, 0x72 }, { 24, 140, 231, 0 } },
	{ uncompressed_format::cA1R5G5B5_PACK16, 0, { 0x3C, 0x0E }, { 24, 140, 231, 0 } },
	{ uncompressed_format::cX1R5G5B5_PACK16, 0, { 0x3C, 0x8E }, { 24, 140, 231, 255 } },
	{ uncompressed_format::cR3G3B2_PACK8, 0, { 0xCF }, { 219, 109, 255, 255 } },
	{ uncompressed_format::cB2G3R3_PACK8, 0, { 0xDE }, { 219, 109, 255, 255 } },
	{ uncompressed_format::cA2B10G10R10_PACK32, 0, { 0x7B, 0x80, 0x0C, 0xA0 }, { 7880, 51249, 32800, 43690 } },
	{ uncompressed_format::cA2R10G10B10_PACK32, 0, { 0x00, 0x82, 0xBC, 0x87 }, { 7880, 51249, 32800, 43690 } },
	{ uncompressed_format::cR10G10B10A2_PACK32, 0, { 0x02, 0x08, 0xF2, 0x1E }, { 7880, 51249, 32800, 43690 } },
	{ uncompressed_format::cB10G10R10A2_PACK32, 0, { 0xEE, 0x01, 0x32, 0x80 }, { 7880, 51249, 32800, 43690 } },
	// Big-endian (KTX1 files of the opposite endianness): swapped by glTypeSize, or the packed word size.
	{ uncompressed_format::cR16_UNORM,       2, { 0x12, 0x34 }, { 0x1234, 0, 0, 65535 } },
	{ uncompressed_format::cR5G6B5_PACK16,   2, { 0xF8, 0x00 }, { 255, 0, 0, 255 } },
	{ uncompressed_format::cR32_SFLOAT,      4, { 0x3F, 0x80, 0, 0 }, { 1.0, 0, 0, 1 } },
	{ uncompressed_format::cA8B8G8R8_PACK32, 4, { 4, 3, 2, 1 }, { 1, 2, 3, 4 } },
	{ uncompressed_format::cR16G16B16A16_SFLOAT, 2, { 0x3C, 0x00, 0xC0, 0x00, 0, 0, 0x7C, 0x00 }, { 1.0, -2.0, 0.0, INFINITY } },
	{ uncompressed_format::cR8G8B8A8_UNORM,  1, { 10, 20, 30, 40 }, { 10, 20, 30, 40 } },
	{ uncompressed_format::cE5B9G9R9_UFLOAT_PACK32, 4, { 0x80, 0x01, 0x01, 0x00 }, { 1.0, 0.5, 0.0, 1.0 } },
	{ uncompressed_format::cR16G16_SNORM,    2, { 0x80, 0x00, 0x7F, 0xFF }, { -1.0, 1.0, 0.0, 1.0 } }
};

// Compares pixel (x, y) of img with expected values (integers for cLDR8/cUNorm16, floats for cFloat).
bool pixel_matches(const unpacked_image& img, uint32_t x, uint32_t y, const double* pExpected)
{
	for (uint32_t c = 0; c < 4; c++)
	{
		switch (img.m_kind)
		{
		case unpacked_kind::cLDR8:
			if (img.m_ldr(x, y)[c] != (uint32_t)pExpected[c])
				return false;
			break;
		case unpacked_kind::cUNorm16:
			if (img.get_u16_ptr(x, y)[c] != (uint32_t)pExpected[c])
				return false;
			break;
		default:
			if (!same_float(img.m_float(x, y)[c], (float)pExpected[c]))
				return false;
			break;
		}
	}
	return true;
}

void test_uncompressed(basisu::rand& rng)
{
	test_begin_group("uncompressed layouts");

	// 1. Hand-built pixels with known values.
	for (const layout_vector& v : g_layout_vectors)
	{
		uncompressed_layout layout = get_uncompressed_layout(v.m_fmt);
		layout.m_swap_size = v.m_swap;
		unpacked_image img;
		if (!test_decode(unpack_format::cUncompressed, v.m_bytes, layout.m_bytes_per_pixel, 1, 1, img, -1, false, &layout))
		{
			check(false, "%s: decode failed", layout.m_pName);
			continue;
		}
		const vec4F f = img.get_pixel_float(0, 0);
		check(pixel_matches(img, 0, 0, v.m_expected), "%s (swap %u): got %f %f %f %f, expected %f %f %f %f", layout.m_pName, v.m_swap,
			f[0], f[1], f[2], f[3], v.m_expected[0], v.m_expected[1], v.m_expected[2], v.m_expected[3]);
	}

	// 2. Every table row: random field values, packed by this test from the layout's description, decoded little-endian and big-endian
	// (bytes swapped by the swap unit), in a 5x3 image with padded rows; expected values from the reference conversions above.
	for (uint32_t fi = 0; fi < (uint32_t)uncompressed_format::cTotal; fi++)
	{
		const uncompressed_layout& base_layout = get_uncompressed_layout((uncompressed_format)fi);
		check(base_layout.m_format == (uncompressed_format)fi, "table row %u has format %u", fi, (uint32_t)base_layout.m_format);
		check(is_valid_uncompressed_layout(base_layout), "%s: is_valid_uncompressed_layout() failed", base_layout.m_pName);

		const uncompressed_layout_props props = get_uncompressed_layout_props(base_layout);
		const uint32_t bpp = base_layout.m_bytes_per_pixel;

		uint32_t swap_unit = 0;
		if (base_layout.m_packed)
			swap_unit = bpp;
		else
			swap_unit = base_layout.m_fields[0].m_bits / 8;

		for (uint32_t pass = 0; pass < 2; pass++)
		{
			const uint32_t swap = pass ? swap_unit : 0;
			if (pass && (swap <= 1))
				continue;

			uncompressed_layout layout = base_layout;
			layout.m_swap_size = swap;

			const uint32_t W = 5, H = 3, pitch = W * bpp + 3;
			uint8_vec data(pitch * H);
			data.set_all(0xCD);

			uint32_t raw[5 * 3][4];
			for (uint32_t y = 0; y < H; y++)
			{
				for (uint32_t x = 0; x < W; x++)
				{
					uint8_t px[16];
					memset(px, 0, sizeof(px));
					uint64_t word = 0;
					for (uint32_t i = 0; i < layout.m_num_fields; i++)
					{
						const uncompressed_field& f = layout.m_fields[i];
						uint32_t r = rng.urand32();
						if (f.m_bits < 32)
							r &= (1u << f.m_bits) - 1u;

						// Floats: keep them finite (Inf/NaN are covered by the hand-built vectors).
						if ((layout.m_kind == numeric_kind::cSFloat) && (f.m_bits == 16) && (((r >> 10) & 31) == 31))
							r &= ~(1u << 14);
						if ((layout.m_kind == numeric_kind::cSFloat) && (f.m_bits == 32) && (((r >> 23) & 255) == 255))
							r &= ~(1u << 30);
						if ((layout.m_kind == numeric_kind::cUFloat) && ((r >> (f.m_bits - 5)) == 31))
							r &= ~(1u << (f.m_bits - 1));

						raw[y * W + x][i] = r;
						if (layout.m_packed)
							word |= (uint64_t)r << f.m_bit_offset;
						else
							for (uint32_t b = 0; b < f.m_bits / 8u; b++)
								px[f.m_bit_offset / 8 + b] = (uint8_t)(r >> (8 * b));
					}
					if (layout.m_packed)
						for (uint32_t b = 0; b < bpp; b++)
							px[b] = (uint8_t)(word >> (8 * b));

					// Big-endian: reverse each swap unit.
					if (swap > 1)
						for (uint32_t b = 0; b < bpp; b += swap)
							for (uint32_t j = 0; j < swap / 2; j++)
								std::swap(px[b + j], px[b + swap - 1 - j]);

					memcpy(&data[y * pitch + x * bpp], px, bpp);
				}
			}

			unpacked_image img;
			if (!test_decode(unpack_format::cUncompressed, data.data(), data.size(), W, H, img, -1, false, &layout, pitch))
			{
				check(false, "%s: decode failed", layout.m_pName);
				continue;
			}
			check(img.m_kind == props.m_kind, "%s: kind %u, expected %u", layout.m_pName, (uint32_t)img.m_kind, (uint32_t)props.m_kind);
			check(img.m_channels == props.m_channels, "%s: channel set", layout.m_pName);
			check(img.m_alpha_stored == props.m_alpha, "%s: alpha flag", layout.m_pName);

			for (uint32_t y = 0; y < H; y++)
			{
				for (uint32_t x = 0; x < W; x++)
				{
					// Expected values: 0 for missing color, max for missing alpha; luminance replicated.
					double e[4] = { 0, 0, 0, (img.m_kind == unpacked_kind::cLDR8) ? 255.0 : ((img.m_kind == unpacked_kind::cUNorm16) ? 65535.0 : 1.0) };

					if (layout.m_kind == numeric_kind::cSharedExp)
					{
						// R 8..0, G 17..9, B 26..18, E 31..27: m * 2^(E - 15 - 9).
						uint32_t r = 0, g = 0, b = 0, ex = 0;
						for (uint32_t i = 0; i < layout.m_num_fields; i++)
						{
							const uint32_t v = raw[y * W + x][i];
							switch (layout.m_fields[i].m_channel)
							{
							case layout_channel::cR: r = v; break;
							case layout_channel::cG: g = v; break;
							case layout_channel::cB: b = v; break;
							default: ex = v; break;
							}
						}
						e[0] = ldexp((double)r, (int)ex - 24);
						e[1] = ldexp((double)g, (int)ex - 24);
						e[2] = ldexp((double)b, (int)ex - 24);
					}
					else
					{
						for (uint32_t i = 0; i < layout.m_num_fields; i++)
						{
							const uncompressed_field& f = layout.m_fields[i];
							if (f.m_channel == layout_channel::cX)
								continue;
							const uint32_t v = raw[y * W + x][i];
							double val = 0;
							switch (layout.m_kind)
							{
							case numeric_kind::cUNorm:
								// 8-bit output: bit replication (exact for 8 bits); 16-bit output: round(v * 65535 / (2^n - 1)).
								val = (img.m_kind == unpacked_kind::cLDR8) ? ref_replicate8(v, f.m_bits) : ref_unorm(v, f.m_bits, 65535);
								break;
							case numeric_kind::cSNorm:
							{
								const int32_t sv = (f.m_bits == 8) ? (int32_t)(int8_t)v : (int32_t)(int16_t)v;
								const double d = (double)sv / (double)((1 << (f.m_bits - 1)) - 1);
								val = (float)((d < -1.0) ? -1.0 : d);
								break;
							}
							case numeric_kind::cSFloat:
								if (f.m_bits == 16)
									val = ref_half_to_float(v);
								else
								{
									float fv;
									memcpy(&fv, &v, 4);
									val = fv;
								}
								break;
							case numeric_kind::cUFloat:
								val = ref_small_float(v, f.m_bits - 5);
								break;
							default:
								break;
							}

							if (f.m_channel == layout_channel::cL)
								e[0] = e[1] = e[2] = val;
							else
								e[(uint32_t)f.m_channel] = val;
						}
					}

					const vec4F got = img.get_pixel_float(x, y);
					check(pixel_matches(img, x, y, e), "%s (swap %u) pixel %u,%u: got %f %f %f %f, expected %f %f %f %f", layout.m_pName, swap, x, y,
						got[0], got[1], got[2], got[3], e[0], e[1], e[2], e[3]);
				}
			}
		}
	}

	// 3. Every 16-bit word of the 565 / 4444 / 1555 layouts against the expansions basisu_pack's -unpack_png and dds_transcoder use
	// ((v << 3) | (v >> 2), (v << 2) | (v >> 4), v * 17, 1 bit -> 0/255), so these layouts decode identically on every path.
	{
		const uncompressed_format fmts[3] = { uncompressed_format::cR5G6B5_PACK16, uncompressed_format::cA4R4G4B4_PACK16, uncompressed_format::cA1R5G5B5_PACK16 };
		uint8_vec words(65536 * 2);
		for (uint32_t i = 0; i < 65536; i++)
		{
			words[i * 2] = (uint8_t)i;
			words[i * 2 + 1] = (uint8_t)(i >> 8);
		}
		for (uint32_t f = 0; f < 3; f++)
		{
			const uncompressed_layout& layout = get_uncompressed_layout(fmts[f]);
			unpacked_image img;
			if (!test_decode(unpack_format::cUncompressed, words.data(), words.size(), 256, 256, img, -1, false, &layout))
			{
				check(false, "decode failed");
				continue;
			}
			uint32_t bad = 0;
			for (uint32_t i = 0; i < 65536; i++)
			{
				color_rgba e;
				if (f == 0)
					e.set((int)(((i >> 11) << 3) | ((i >> 11) >> 2)), (int)((((i >> 5) & 63) << 2) | (((i >> 5) & 63) >> 4)), (int)(((i & 31) << 3) | ((i & 31) >> 2)), 255);
				else if (f == 1)
					e.set((int)(((i >> 8) & 15) * 17), (int)(((i >> 4) & 15) * 17), (int)((i & 15) * 17), (int)((i >> 12) * 17));
				else
					e.set((int)((((i >> 10) & 31) << 3) | (((i >> 10) & 31) >> 2)), (int)((((i >> 5) & 31) << 3) | (((i >> 5) & 31) >> 2)),
						(int)(((i & 31) << 3) | ((i & 31) >> 2)), (i >> 15) ? 255 : 0);
				if (!(img.m_ldr(i & 255, i >> 8) == e))
					bad++;
			}
			check(!bad, "%s: %u of 65536 words decode differently from basisu's expansions", layout.m_pName, bad);
		}
	}

	// 4. Too little data fails cleanly; so does a pitch smaller than a row.
	{
		const uncompressed_layout& layout = get_uncompressed_layout(uncompressed_format::cR8G8B8A8_UNORM);
		uint8_t buf[64] = { 0 };
		unpacked_image img;
		unpack_decode_options opts;
		std::string err;
		check(!unpack_image_data(unpack_format::cUncompressed, &layout, buf, 63, 4, 4, 0, opts, img, err), "truncated data accepted");
		check(unpack_image_data(unpack_format::cUncompressed, &layout, buf, 64, 4, 4, 0, opts, img, err), "exact data rejected: %s", err.c_str());
		check(!unpack_image_data(unpack_format::cUncompressed, &layout, buf, 64, 4, 4, 15, opts, img, err), "short pitch accepted");
		opts.m_max_decoded_bytes = 63;
		check(!unpack_image_data(unpack_format::cUncompressed, &layout, buf, 64, 4, 4, 0, opts, img, err), "memory limit ignored");
	}

	test_end_group();
}

// ---- New block decoders ------------------------------------------------------------------------------------------------------------------------

void test_bc4_bc5_snorm()
{
	test_begin_group("BC4/BC5 SNORM");

	struct bc4_case { int8_t m_r0, m_r1; };
	const bc4_case cases[] = { { 100, -50 }, { -128, 127 }, { -127, -128 }, { 0, 0 }, { 127, -128 }, { -5, 20 } };

	for (const bc4_case& cs : cases)
	{
		// Texel i uses index i & 7.
		uint8_t blk[16];
		blk[0] = (uint8_t)cs.m_r0;
		blk[1] = (uint8_t)cs.m_r1;
		uint64_t idx_bits = 0;
		for (uint32_t i = 0; i < 16; i++)
			idx_bits |= (uint64_t)(i & 7) << (3 * i);
		for (uint32_t i = 0; i < 6; i++)
			blk[2 + i] = (uint8_t)(idx_bits >> (8 * i));
		// BC5's second block: the same with the endpoints swapped.
		blk[8] = blk[1];
		blk[9] = blk[0];
		memcpy(blk + 10, blk + 2, 6);

		// Hand computed: endpoints -128 -> -127, then /127; red_0 > red_1 (as stored) -> 6 interpolants, else 4 + (-1, +1).
		auto expected = [](int s0, int s1, uint32_t idx) -> double
		{
			const int r0 = (s0 == -128) ? -127 : s0, r1 = (s1 == -128) ? -127 : s1;
			if (idx == 0)
				return r0 / 127.0;
			if (idx == 1)
				return r1 / 127.0;
			if (s0 > s1)
				return ((7.0 - (idx - 1)) * r0 + (idx - 1) * (double)r1) / (7.0 * 127.0);
			if (idx == 6)
				return -1.0;
			if (idx == 7)
				return 1.0;
			return ((5.0 - (idx - 1)) * r0 + (idx - 1) * (double)r1) / (5.0 * 127.0);
		};

		unpacked_image img4, img5;
		if (!test_decode(unpack_format::cBC4_SNORM, blk, 8, 4, 4, img4) || !test_decode(unpack_format::cBC5_SNORM, blk, 16, 4, 4, img5))
		{
			check(false, "decode failed");
			continue;
		}
		check((img4.m_kind == unpacked_kind::cFloat) && img4.m_snorm && (img4.m_channels == channel_set::cR), "BC4 SNORM image properties");
		check((img5.m_kind == unpacked_kind::cFloat) && img5.m_snorm && (img5.m_channels == channel_set::cRG), "BC5 SNORM image properties");

		for (uint32_t i = 0; i < 16; i++)
		{
			const uint32_t x = i & 3, y = i >> 2;
			const float e0 = (float)expected(cs.m_r0, cs.m_r1, i & 7), e1 = (float)expected(cs.m_r1, cs.m_r0, i & 7);
			const vec4F p4 = img4.m_float(x, y), p5 = img5.m_float(x, y);
			check((fabsf(p4[0] - e0) <= 1e-6f) && (p4[1] == 0.0f) && (p4[2] == 0.0f) && (p4[3] == 1.0f),
				"BC4S r0=%d r1=%d texel %u: got %f, expected %f", cs.m_r0, cs.m_r1, i, p4[0], e0);
			check((fabsf(p5[0] - e0) <= 1e-6f) && (fabsf(p5[1] - e1) <= 1e-6f) && (p5[2] == 0.0f) && (p5[3] == 1.0f),
				"BC5S r0=%d r1=%d texel %u: got %f %f, expected %f %f", cs.m_r0, cs.m_r1, i, p5[0], p5[1], e0, e1);
		}
		// The endpoints themselves are exact.
		// volatile: x87 (-m32) keeps the division in extended precision unless it's stored as a float first.
		volatile float want = (cs.m_r0 == -128) ? -1.0f : cs.m_r0 / 127.0f;
		check(img4.m_float(0, 0)[0] == want, "BC4S endpoint 0 not exact");
	}

	test_end_group();
}

// The EAC modifier tables, from the spec (Khronos Data Format Spec table 133), independent of the library's copy.
static const int g_ref_eac_tables[16][8] =
{
	{ -3, -6, -9, -15, 2, 5, 8, 14 }, { -3, -7, -10, -13, 2, 6, 9, 12 }, { -2, -5, -8, -13, 1, 4, 7, 12 }, { -2, -4, -6, -13, 1, 3, 5, 12 },
	{ -3, -6, -8, -12, 2, 5, 7, 11 }, { -3, -7, -9, -11, 2, 6, 8, 10 }, { -4, -7, -8, -11, 3, 6, 7, 10 }, { -3, -5, -8, -11, 2, 4, 7, 10 },
	{ -2, -6, -8, -10, 1, 5, 7, 9 }, { -2, -5, -8, -10, 1, 4, 7, 9 }, { -2, -4, -8, -10, 1, 3, 7, 9 }, { -2, -5, -7, -10, 1, 4, 6, 9 },
	{ -3, -4, -7, -10, 2, 3, 6, 9 }, { -1, -2, -3, -10, 0, 1, 2, 9 }, { -4, -6, -8, -9, 3, 5, 7, 8 }, { -3, -5, -7, -9, 2, 4, 6, 8 }
};

void build_eac_block(uint8_t* pBlk, uint32_t base, uint32_t mul, uint32_t table, const uint32_t* pSels /* row-major */)
{
	pBlk[0] = (uint8_t)base;
	pBlk[1] = (uint8_t)((mul << 4) | table);
	uint64_t sels = 0;
	for (uint32_t y = 0; y < 4; y++)
		for (uint32_t x = 0; x < 4; x++)
			sels |= (uint64_t)pSels[x + y * 4] << (45 - 3 * (x * 4 + y));
	for (uint32_t i = 0; i < 6; i++)
		pBlk[2 + i] = (uint8_t)(sels >> (40 - 8 * i));
}

void test_eac(basisu::rand& rng)
{
	test_begin_group("EAC 11-bit and SNORM");

	for (uint32_t iter = 0; iter < 600; iter++)
	{
		uint32_t base = rng.urand32() & 255;
		const uint32_t mul = rng.urand32() & 15;
		const uint32_t table = rng.urand32() & 15;
		if (iter < 4)
			base = (iter & 1) ? 255 : ((iter & 2) ? 0x80 : 0);
		uint32_t sels[16];
		for (uint32_t i = 0; i < 16; i++)
			sels[i] = (i + iter) & 7;

		uint8_t blk[16];
		build_eac_block(blk, base, mul, table, sels);
		// RG11: the second channel's block has different selectors.
		uint32_t sels2[16];
		for (uint32_t i = 0; i < 16; i++)
			sels2[i] = (i * 3 + iter) & 7;
		build_eac_block(blk + 8, base ^ 0x5A, mul, table ^ 3, sels2);

		unpacked_image u1, u2, s1, s2;
		if (!test_decode(unpack_format::cEAC_R11, blk, 8, 4, 4, u1) || !test_decode(unpack_format::cEAC_RG11, blk, 16, 4, 4, u2) ||
			!test_decode(unpack_format::cEAC_R11_SNORM, blk, 8, 4, 4, s1) || !test_decode(unpack_format::cEAC_RG11_SNORM, blk, 16, 4, 4, s2))
		{
			check(false, "decode failed");
			continue;
		}

		for (uint32_t i = 0; i < 16; i++)
		{
			const uint32_t x = i & 3, y = i >> 2;
			for (uint32_t c = 0; c < 2; c++)
			{
				const uint32_t b = c ? (base ^ 0x5A) : base;
				const uint32_t t = c ? (table ^ 3) : table;
				const int m = g_ref_eac_tables[t][c ? sels2[i] : sels[i]];

				// Unsigned: base * 8 + 4 + m * mul * 8 (mul 0: + m), clamp [0, 2047]; stored as round(v * 65535 / 2047).
				int uv = (int)b * 8 + 4 + (mul ? m * (int)mul * 8 : m);
				uv = clamp<int>(uv, 0, 2047);
				const uint32_t e16 = (uint32_t)floor(uv * 65535.0 / 2047.0 + 0.5);

				// Signed: base as int8 (-128 -> -127) * 8 + m * mul * 8 (mul 0: + m), clamp [-1023, 1023], / 1023.
				int sb = (int8_t)b;
				if (sb == -128)
					sb = -127;
				int sv = sb * 8 + (mul ? m * (int)mul * 8 : m);
				sv = clamp<int>(sv, -1023, 1023);
				const float ef = (float)((double)sv / 1023.0);

				if (c == 0)
				{
					check(u1.get_u16_ptr(x, y)[0] == e16, "R11 base %u mul %u table %u texel %u: got %u, expected %u (11-bit %d)", b, mul, t, i,
						u1.get_u16_ptr(x, y)[0], e16, uv);
					check(fabsf(s1.m_float(x, y)[0] - ef) <= 1e-7f, "R11 SNORM base %u mul %u texel %u: got %f, expected %f", b, mul, i, s1.m_float(x, y)[0], ef);
				}
				check(u2.get_u16_ptr(x, y)[c] == e16, "RG11 channel %u texel %u: got %u, expected %u", c, i, u2.get_u16_ptr(x, y)[c], e16);
				check(fabsf(s2.m_float(x, y)[c] - ef) <= 1e-7f, "RG11 SNORM channel %u texel %u: got %f, expected %f", c, i, s2.m_float(x, y)[c], ef);
			}
			check((u1.get_u16_ptr(x, y)[1] == 0) && (u1.get_u16_ptr(x, y)[2] == 0) && (u1.get_u16_ptr(x, y)[3] == 65535), "R11 missing channels");
			check((s2.m_float(x, y)[2] == 0.0f) && (s2.m_float(x, y)[3] == 1.0f), "RG11 SNORM missing channels");
		}
		check((u1.m_kind == unpacked_kind::cUNorm16) && (u1.m_channel_bits[0] == 11), "R11 kind/bits");
		check(s1.m_snorm && (s1.m_kind == unpacked_kind::cFloat), "R11 SNORM kind");
	}

	test_end_group();
}

// ETC1 intensity modifier table (Khronos Data Format Spec table 130): the small (a) and large (b) modifier per table codeword.
static const int g_ref_etc1_mods[8][2] = { { 2, 8 }, { 5, 17 }, { 9, 29 }, { 13, 42 }, { 18, 60 }, { 24, 80 }, { 33, 106 }, { 47, 183 } };

// An ETC differential-layout block: 5-bit bases + 3-bit deltas, table codewords, the diff/opaque bit, flip and per-texel 2-bit indices
// (row-major; MSB of texel (x, y) at bit 16 + x * 4 + y, LSB at bit x * 4 + y of bytes 4..7 big-endian).
void build_etc_block(uint8_t* b, uint32_t r, int dr, uint32_t g, int dg, uint32_t bl, int db, uint32_t cw1, uint32_t cw2, bool diff_bit, bool flip,
	const uint32_t* pIdx)
{
	b[0] = (uint8_t)((r << 3) | ((uint32_t)dr & 7));
	b[1] = (uint8_t)((g << 3) | ((uint32_t)dg & 7));
	b[2] = (uint8_t)((bl << 3) | ((uint32_t)db & 7));
	b[3] = (uint8_t)((cw1 << 5) | (cw2 << 2) | (diff_bit ? 2 : 0) | (flip ? 1 : 0));
	uint32_t w = 0;
	for (uint32_t y = 0; y < 4; y++)
		for (uint32_t x = 0; x < 4; x++)
		{
			const uint32_t i = x * 4 + y, v = pIdx[x + y * 4];
			w |= ((v >> 1) & 1) << (16 + i);
			w |= (v & 1) << i;
		}
	b[4] = (uint8_t)(w >> 24);
	b[5] = (uint8_t)(w >> 16);
	b[6] = (uint8_t)(w >> 8);
	b[7] = (uint8_t)w;
}

void test_etc2_a1(basisu::rand& rng)
{
	test_begin_group("ETC2 RGB8A1");

	uint32_t mode_counts[5] = { 0, 0, 0, 0, 0 };

	for (uint32_t iter = 0; iter < 400; iter++)
	{
		uint32_t idx[16];
		for (uint32_t i = 0; i < 16; i++)
			idx[i] = rng.urand32() & 3;
		const uint32_t cw1 = rng.urand32() & 7;
		const uint32_t cw2 = rng.urand32() & 7;
		const bool flip = (rng.urand32() & 1) != 0;

		// Differential mode: bases chosen so base + delta stays in [0, 31].
		const uint32_t r = 4 + (rng.urand32() % 24);
		const uint32_t g = 4 + (rng.urand32() % 24);
		const uint32_t bl = 4 + (rng.urand32() % 24);
		const int dr = (int)(rng.urand32() & 7) - 4;
		const int dg = (int)(rng.urand32() & 7) - 4;
		const int db = (int)(rng.urand32() & 7) - 4;

		for (uint32_t opaque = 0; opaque < 2; opaque++)
		{
			uint8_t blk[8];
			build_etc_block(blk, r, dr, g, dg, bl, db, cw1, cw2, opaque != 0, flip, idx);

			unpacked_image img;
			if (!test_decode(unpack_format::cETC2_RGB_A1, blk, 8, 4, 4, img))
			{
				check(false, "decode failed");
				continue;
			}
			check(get_etc2_rgb_block_mode(blk) == (opaque ? etc2_rgb_block_mode::cDifferential : etc2_rgb_block_mode::cIndividual), "test block mode");
			mode_counts[1]++;

			for (uint32_t y = 0; y < 4; y++)
			{
				for (uint32_t x = 0; x < 4; x++)
				{
					const bool second = flip ? (y >= 2) : (x >= 2);
					const int base5[3] = { (int)r + (second ? dr : 0), (int)g + (second ? dg : 0), (int)bl + (second ? db : 0) };
					const uint32_t cw = second ? cw2 : cw1;
					const uint32_t v = idx[x + y * 4];

					// Opaque: ETC1 modifiers 00 +a, 01 +b, 10 -a, 11 -b. Non-opaque: 00 -> 0 (the base color), 01 +b, 10 transparent black, 11 -b.
					int mod;
					if (opaque)
						mod = (v == 0) ? g_ref_etc1_mods[cw][0] : ((v == 1) ? g_ref_etc1_mods[cw][1] : ((v == 2) ? -g_ref_etc1_mods[cw][0] : -g_ref_etc1_mods[cw][1]));
					else
						mod = (v == 0) ? 0 : ((v == 1) ? g_ref_etc1_mods[cw][1] : -g_ref_etc1_mods[cw][1]);

					color_rgba e;
					if (!opaque && (v == 2))
						e.set(0, 0, 0, 0);
					else
					{
						int c[3];
						for (uint32_t ch = 0; ch < 3; ch++)
							c[ch] = clamp<int>(((base5[ch] << 3) | (base5[ch] >> 2)) + mod, 0, 255);
						e.set(c[0], c[1], c[2], 255);
					}
					const color_rgba& got = img.m_ldr(x, y);
					check(got == e, "differential %s texel %u,%u idx %u: got %u %u %u %u, expected %u %u %u %u", opaque ? "opaque" : "non-opaque", x, y, v,
						got.r, got.g, got.b, got.a, e.r, e.g, e.b, e.a);
				}
			}
		}

		// T, H and planar: the overflow of R (T), G (H) or B (planar) picks the mode. Non-opaque T/H: index 2 is transparent black, the rest
		// is the ETC2 RGB decode; planar ignores the opaque bit.
		for (uint32_t m = 0; m < 3; m++)
		{
			for (uint32_t opaque = 0; opaque < 2; opaque++)
			{
				uint8_t blk[8];
				build_etc_block(blk, r, dr, g, dg, bl, db, cw1, cw2, opaque != 0, flip, idx);
				// Overflowing base + delta: 31 + 1 (T), 0 - 4 (H)... in the channel that picks the mode; the bits are then mode fields.
				const uint32_t ovf = rng.urand32() & 1;
				blk[m] = ovf ? (uint8_t)((31 << 3) | 1) : (uint8_t)((0 << 3) | 4);

				uint8_t opaque_blk[8];
				memcpy(opaque_blk, blk, 8);
				opaque_blk[3] |= 2;
				const etc2_rgb_block_mode mode = get_etc2_rgb_block_mode(opaque_blk);
				const etc2_rgb_block_mode want = (m == 0) ? etc2_rgb_block_mode::cT : ((m == 1) ? etc2_rgb_block_mode::cH : etc2_rgb_block_mode::cPlanar);
				check(mode == want, "constructed block has mode %u, wanted %u", (uint32_t)mode, (uint32_t)want);
				mode_counts[2 + m]++;

				color_rgba ref[16];
				unpack_etc2_rgb(opaque_blk, ref);

				unpacked_image img;
				if (!test_decode(unpack_format::cETC2_RGB_A1, blk, 8, 4, 4, img))
				{
					check(false, "decode failed");
					continue;
				}
				for (uint32_t y = 0; y < 4; y++)
				{
					for (uint32_t x = 0; x < 4; x++)
					{
						const uint32_t v = idx[x + y * 4];
						color_rgba e = ref[x + y * 4];
						if (!opaque && (v == 2) && (want != etc2_rgb_block_mode::cPlanar))
							e.set(0, 0, 0, 0);
						const color_rgba& got = img.m_ldr(x, y);
						check(got == e, "mode %u %s texel %u,%u: got %u %u %u %u, expected %u %u %u %u", (uint32_t)want, opaque ? "opaque" : "non-opaque", x, y,
							got.r, got.g, got.b, got.a, e.r, e.g, e.b, e.a);
					}
				}
			}
		}
	}

	char note[128];
	snprintf(note, sizeof(note), "(blocks: differential %u, T %u, H %u, planar %u)", mode_counts[1], mode_counts[2], mode_counts[3], mode_counts[4]);
	test_end_group(note);
}

void test_atc_and_bc1(basisu::rand& rng)
{
	test_begin_group("ATC explicit, BC1 RGB");

	for (uint32_t iter = 0; iter < 100; iter++)
	{
		uint8_t blk[16];
		uint32_t alphas[16];
		for (uint32_t i = 0; i < 16; i++)
			alphas[i] = (i + iter) & 15;
		for (uint32_t i = 0; i < 8; i++)
			blk[i] = (uint8_t)(alphas[i * 2] | (alphas[i * 2 + 1] << 4));
		for (uint32_t i = 8; i < 16; i++)
			blk[i] = (uint8_t)rng.urand32();

		color_rgba ref[16];
		unpack_atc(blk + 8, ref);

		unpacked_image img;
		if (!test_decode(unpack_format::cATC_RGBA_EXPLICIT, blk, 16, 4, 4, img))
		{
			check(false, "decode failed");
			continue;
		}
		for (uint32_t i = 0; i < 16; i++)
		{
			const color_rgba& got = img.m_ldr(i & 3, i >> 2);
			check((got.r == ref[i].r) && (got.g == ref[i].g) && (got.b == ref[i].b) && (got.a == alphas[i] * 17),
				"ATC explicit texel %u: got %u %u %u %u, expected %u %u %u %u", i, got.r, got.g, got.b, got.a, ref[i].r, ref[i].g, ref[i].b, alphas[i] * 17);
		}
	}

	// ATC RGB through the existing decoders (unpack_block(cATC_RGB), gpu_image::unpack()): alpha 255 for every texel in both modes (color0
	// bit 15 clear: interpolated; set: the other mode), whatever the output buffer held before.
	{
		uint32_t bad = 0, modes[2] = { 0, 0 };
		gpu_image gi(texture_format::cATC_RGB, 16, 16);
		uint8_t* pBytes = reinterpret_cast<uint8_t*>(gi.get_ptr());
		for (uint32_t b = 0; b < gi.get_total_blocks(); b++)
		{
			for (uint32_t i = 0; i < 8; i++)
				pBytes[b * 8 + i] = (uint8_t)rng.urand32();
			pBytes[b * 8 + 1] = (uint8_t)((pBytes[b * 8 + 1] & 0x7F) | ((b & 1) << 7));
			modes[b & 1]++;

			color_rgba px[16];
			for (uint32_t i = 0; i < 16; i++)
				px[i].set(1, 2, 3, 77);
			unpack_block(texture_format::cATC_RGB, &pBytes[b * 8], px, false);
			for (uint32_t i = 0; i < 16; i++)
				if (px[i].a != 255)
					bad++;
		}
		image ref;
		gi.unpack(ref, false);
		for (uint32_t y = 0; y < 16; y++)
			for (uint32_t x = 0; x < 16; x++)
				if (ref(x, y).a != 255)
					bad++;
		check(!bad && modes[0] && modes[1], "ATC RGB: %u texels with alpha != 255 from unpack_block / gpu_image::unpack", bad);
	}

	// A 3-color BC1 block (color0 <= color1) with every index 3: BC1 = transparent black, BC1 RGB (KTX2 vk 131, as ktx2_transcoder) = opaque black.
	{
		const uint8_t blk[8] = { 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
		unpacked_image a, b;
		if (test_decode(unpack_format::cBC1, blk, 8, 4, 4, a) && test_decode(unpack_format::cBC1_RGB, blk, 8, 4, 4, b))
		{
			check(a.m_ldr(1, 1) == color_rgba(0, 0, 0, 0), "BC1 index 3 of a 3-color block isn't transparent black");
			check(b.m_ldr(1, 1) == color_rgba(0, 0, 0, 255), "BC1 RGB index 3 of a 3-color block isn't opaque black");
			check(a.m_alpha_stored && !b.m_alpha_stored, "BC1 / BC1 RGB alpha flags");
		}
		else
			check(false, "decode failed");
	}

	test_end_group();
}

// ---- Existing decoders through the dispatch ----------------------------------------------------------------------------------------------------

void test_dispatch_vs_gpu_image(basisu::rand& rng)
{
	test_begin_group("dispatch vs gpu_image::unpack");

	struct pair { unpack_format m_fmt; texture_format m_tf; };
	const pair pairs[] =
	{
		{ unpack_format::cBC1, texture_format::cBC1 }, { unpack_format::cBC3, texture_format::cBC3 }, { unpack_format::cBC4, texture_format::cBC4 },
		{ unpack_format::cBC5, texture_format::cBC5 }, { unpack_format::cBC7, texture_format::cBC7 }, { unpack_format::cETC1, texture_format::cETC2_RGB },
		{ unpack_format::cETC2_RGB, texture_format::cETC2_RGB }, { unpack_format::cETC2_RGBA, texture_format::cETC2_RGBA },
		{ unpack_format::cATC_RGB, texture_format::cATC_RGB }, { unpack_format::cATC_RGBA_INTERP, texture_format::cATC_RGBA_INTERPOLATED_ALPHA },
		{ unpack_format::cPVRTC1_4_RGB, texture_format::cPVRTC1_4_RGB }, { unpack_format::cPVRTC1_4_RGBA, texture_format::cPVRTC1_4_RGBA }
	};

	for (const pair& p : pairs)
	{
		const bool pvrtc = (p.m_tf == texture_format::cPVRTC1_4_RGB) || (p.m_tf == texture_format::cPVRTC1_4_RGBA);
		const uint32_t W = pvrtc ? 16 : 13, H = pvrtc ? 8 : 9;
		gpu_image gi(p.m_tf, W, H);
		uint8_t* pBytes = reinterpret_cast<uint8_t*>(gi.get_ptr());
		for (uint32_t i = 0; i < gi.get_size_in_bytes(); i++)
			pBytes[i] = (uint8_t)rng.urand32();
		if (p.m_tf == texture_format::cBC7)
		{
			// No reserved-mode blocks (gpu_image doesn't define their pixels); every other block mode 7 (first byte 0x80), which random bytes
			// almost never pick.
			for (uint32_t i = 0; i < gi.get_size_in_bytes(); i += 16)
				pBytes[i] = ((i / 16) & 1) ? (uint8_t)(pBytes[i] | 0x40) : (uint8_t)((pBytes[i] & 0x80) | 0x80);
		}

		image ref;
		check(gi.unpack(ref, false), "%s: gpu_image::unpack failed", get_unpack_format_name(p.m_fmt));

		unpacked_image img;
		if (!test_decode(p.m_fmt, pBytes, gi.get_size_in_bytes(), W, H, img))
		{
			check(false, "%s: decode failed", get_unpack_format_name(p.m_fmt));
			continue;
		}
		uint32_t mismatches = 0;
		for (uint32_t y = 0; y < H; y++)
		{
			for (uint32_t x = 0; x < W; x++)
			{
				const color_rgba& a = img.m_ldr(x, y);
				const color_rgba& b = ref(x, y);
				// PVRTC1 RGB: opaque (alpha 255) whatever the endpoints say; gpu_image keeps the decoded alpha.
				const bool rgb_only = (p.m_fmt == unpack_format::cPVRTC1_4_RGB);
				if (rgb_only ? ((a.r != b.r) || (a.g != b.g) || (a.b != b.b) || (a.a != 255)) : !(a == b))
					mismatches++;
			}
		}
		check(!mismatches && !img.m_num_invalid_blocks, "%s: %u pixels differ, %u invalid blocks", get_unpack_format_name(p.m_fmt), mismatches, img.m_num_invalid_blocks);
	}

	// BC2 against math written here (D3D: 4-bit alpha * 17, row-major nibbles; color always 4-color with basisu's BC1 interpolation
	// (2 * c0 + c1) / 3, floor). BC6H against gpu_image::unpack_hdr(): the same bcu::unpack_bc6h() the dispatch calls, so this only checks
	// placement and cropping; test_bc6h_mode11() checks the values against independent math.
	{
		const uint32_t W = 9, H = 7, num_blocks = 3 * 2;
		uint8_vec data(num_blocks * 16);
		for (uint32_t i = 0; i < data.size(); i++)
			data[i] = (uint8_t)rng.urand32();

		unpacked_image img;
		if (test_decode(unpack_format::cBC2, data.data(), data.size(), W, H, img))
		{
			uint32_t bad = 0;
			for (uint32_t b = 0; b < num_blocks; b++)
			{
				const uint8_t* pB = &data[b * 16];
				const uint32_t c0 = pB[8] | (pB[9] << 8), c1 = pB[10] | (pB[11] << 8);
				int e[4][3];
				for (uint32_t k = 0; k < 2; k++)
				{
					const uint32_t c = k ? c1 : c0;
					e[k][0] = (int)ref_replicate8(c >> 11, 5);
					e[k][1] = (int)ref_replicate8((c >> 5) & 63, 6);
					e[k][2] = (int)ref_replicate8(c & 31, 5);
				}
				for (uint32_t ch = 0; ch < 3; ch++)
				{
					e[2][ch] = (2 * e[0][ch] + e[1][ch]) / 3;
					e[3][ch] = (e[0][ch] + 2 * e[1][ch]) / 3;
				}
				color_rgba px[16];
				for (uint32_t i = 0; i < 16; i++)
				{
					const uint32_t sel = (pB[12 + (i >> 2)] >> ((i & 3) * 2)) & 3;
					const uint32_t a4 = (pB[i >> 1] >> ((i & 1) * 4)) & 15;
					px[i].set(e[sel][0], e[sel][1], e[sel][2], (int)(a4 * 17));
				}
				for (uint32_t i = 0; i < 16; i++)
				{
					const uint32_t x = (b % 3) * 4 + (i & 3), y = (b / 3) * 4 + (i >> 2);
					if ((x < W) && (y < H) && !(img.m_ldr(x, y) == px[i]))
						bad++;
				}
			}
			check(!bad, "BC2: %u pixels differ", bad);
		}
		else
			check(false, "BC2 decode failed");

		for (uint32_t s = 0; s < 2; s++)
		{
			gpu_image gi(s ? texture_format::cBC6HSigned : texture_format::cBC6HUnsigned, W, H);
			memcpy(gi.get_ptr(), data.data(), data.size());
			imagef ref;
			gi.unpack_hdr(ref);
			unpacked_image f;
			if (test_decode(s ? unpack_format::cBC6H_SF16 : unpack_format::cBC6H_UF16, data.data(), data.size(), W, H, f))
			{
				uint32_t bad = 0;
				for (uint32_t y = 0; y < H; y++)
					for (uint32_t x = 0; x < W; x++)
						for (uint32_t c = 0; c < 4; c++)
							if (!same_float(f.m_float(x, y)[c], ref(x, y)[c]))
								bad++;
				check(!bad && f.m_hdr && (f.m_channels == channel_set::cRGB), "BC6H %s: %u values differ", s ? "SF16" : "UF16", bad);
			}
			else
				check(false, "BC6H decode failed");
		}
	}

	// ASTC: random valid blocks (LDR ones for the LDR profile) vs gpu_image, which runs the same per-block decoders on known-good data.
	// Every size: LDR (linear and sRGB profiles) and HDR.
	static const texture_format s_astc_hdr_formats[] =
	{
		texture_format::cASTC_HDR_4x4, texture_format::cASTC_HDR_5x4, texture_format::cASTC_HDR_5x5, texture_format::cASTC_HDR_6x5,
		texture_format::cASTC_HDR_6x6, texture_format::cASTC_HDR_8x5, texture_format::cASTC_HDR_8x6, texture_format::cASTC_HDR_10x5,
		texture_format::cASTC_HDR_10x6, texture_format::cASTC_HDR_8x8, texture_format::cASTC_HDR_10x8, texture_format::cASTC_HDR_10x10,
		texture_format::cASTC_HDR_12x10, texture_format::cASTC_HDR_12x12
	};
	for (uint32_t s = 0; s < astc_helpers::NUM_ASTC_BLOCK_SIZES; s++)
	{
		uint32_t bw = 0, bh = 0;
		astc_helpers::get_astc_block_size_by_index(s, bw, bh);
		const unpack_format fmt = get_astc_unpack_format(bw, bh);
		texture_format hdr_tf = texture_format::cInvalidTextureFormat;
		for (const texture_format f : s_astc_hdr_formats)
			if ((get_block_width(f) == bw) && (get_block_height(f) == bh))
				hdr_tf = f;
		check(hdr_tf != texture_format::cInvalidTextureFormat, "ASTC %ux%u: no HDR texture_format", bw, bh);

		for (uint32_t hdr = 0; hdr < ((hdr_tf != texture_format::cInvalidTextureFormat) ? 2u : 1u); hdr++)
		{
			const uint32_t W = bw * 3 - 1, H = bh * 2 - 1;
			const texture_format tf = hdr ? hdr_tf : get_astc_ldr_texture_format(bw, bh);
			gpu_image gi(tf, W, H);
			uint8_t* pBytes = reinterpret_cast<uint8_t*>(gi.get_ptr());

			// Fill each block with random patterns until one is valid (and LDR, for the LDR profile).
			for (uint32_t b = 0; b < gi.get_total_blocks(); b++)
			{
				for (uint32_t attempt = 0; attempt < 100000; attempt++)
				{
					for (uint32_t i = 0; i < 16; i++)
						pBytes[b * 16 + i] = (uint8_t)rng.urand32();
					astc_helpers::log_astc_block lb;
					if (!astc_helpers::unpack_block(&pBytes[b * 16], lb, bw, bh))
						continue;
					bool is_hdr = lb.m_solid_color_flag_hdr;
					if (!lb.m_solid_color_flag_ldr && !lb.m_solid_color_flag_hdr)
						for (uint32_t p = 0; p < lb.m_num_partitions; p++)
							is_hdr = is_hdr || astc_helpers::is_cem_hdr(lb.m_color_endpoint_modes[p]);
					if (hdr || !is_hdr)
						break;
				}
			}

			for (uint32_t srgb = 0; srgb < (hdr ? 1u : 2u); srgb++)
			{
				unpacked_image img;
				if (!test_decode(fmt, pBytes, gi.get_size_in_bytes(), W, H, img, (int)hdr, srgb != 0))
				{
					check(false, "ASTC decode failed");
					continue;
				}
				uint32_t bad = 0;
				if (hdr)
				{
					imagef ref;
					check(gi.unpack_hdr(ref), "gpu_image::unpack_hdr failed");
					for (uint32_t y = 0; y < H; y++)
						for (uint32_t x = 0; x < W; x++)
							for (uint32_t c = 0; c < 4; c++)
								if (!same_float(img.m_float(x, y)[c], ref(x, y)[c]))
									bad++;
				}
				else
				{
					image ref;
					check(gi.unpack(ref, srgb != 0), "gpu_image::unpack failed");
					for (uint32_t y = 0; y < H; y++)
						for (uint32_t x = 0; x < W; x++)
							if (!(img.m_ldr(x, y) == ref(x, y)))
								bad++;
				}
				check(!bad && !img.m_num_invalid_blocks, "ASTC %ux%u %s: %u values differ, %u invalid blocks", bw, bh, hdr ? "HDR" : (srgb ? "sRGB" : "LDR"), bad,
					img.m_num_invalid_blocks);
			}
		}
	}

	// A larger row pitch on block data: the same pixels.
	{
		const uint32_t W = 8, H = 8, tight = 2 * 16, pitch = tight + 5;
		uint8_vec tight_data(tight * 2), padded(pitch * 2);
		for (uint32_t i = 0; i < tight_data.size(); i++)
			tight_data[i] = (uint8_t)(rng.urand32() | 1);
		memcpy(&padded[0], &tight_data[0], tight);
		memcpy(&padded[pitch], &tight_data[tight], tight);
		unpacked_image a, b;
		if (test_decode(unpack_format::cBC7, tight_data.data(), tight_data.size(), W, H, a) && test_decode(unpack_format::cBC7, padded.data(), padded.size(), W, H, b, -1, false, nullptr, pitch))
		{
			bool same = true;
			for (uint32_t y = 0; y < H; y++)
				for (uint32_t x = 0; x < W; x++)
					same = same && (a.m_ldr(x, y) == b.m_ldr(x, y));
			check(same, "BC7 with a row pitch decodes differently");
		}
		else
			check(false, "decode failed");
	}

	// PVRTC1 with a block grid that isn't a power of 2 fails cleanly (pvrtc4_image would assert).
	{
		uint8_vec data(3 * 2 * 8);
		unpacked_image img;
		unpack_decode_options opts;
		std::string err;
		check(!unpack_image_data(unpack_format::cPVRTC1_4_RGBA, nullptr, data.data(), data.size(), 12, 8, 0, opts, img, err), "PVRTC1 12x8 accepted");
	}

	test_end_group();
}

// ---- Invalid-block policy ----------------------------------------------------------------------------------------------------------------------

// An ASTC void-extent block (all extents all-ones), 16-bit color values.
void make_astc_void_extent(uint8_t* pBlk, bool hdr, uint16_t r, uint16_t g, uint16_t b, uint16_t a)
{
	uint64_t lo = 0x1FCull | (hdr ? (1ull << 9) : 0) | (3ull << 10) | (0xFFFFFFFFFFFFFull << 12);
	for (uint32_t i = 0; i < 8; i++)
		pBlk[i] = (uint8_t)(lo >> (8 * i));
	const uint16_t c[4] = { r, g, b, a };
	for (uint32_t i = 0; i < 4; i++)
	{
		pBlk[8 + i * 2] = (uint8_t)c[i];
		pBlk[9 + i * 2] = (uint8_t)(c[i] >> 8);
	}
}

void test_invalid_blocks(basisu::rand& rng)
{
	test_begin_group("invalid-block policy");

	// BC7 reserved mode -> transparent black, counted.
	{
		const uint8_t blk[16] = { 0 };
		unpacked_image img;
		if (test_decode(unpack_format::cBC7, blk, 16, 4, 4, img))
			check((img.m_ldr(2, 2) == color_rgba(0, 0, 0, 0)) && (img.m_num_invalid_blocks == 1), "BC7 reserved: %u %u %u %u, %u invalid",
				img.m_ldr(2, 2).r, img.m_ldr(2, 2).g, img.m_ldr(2, 2).b, img.m_ldr(2, 2).a, img.m_num_invalid_blocks);
		else
			check(false, "decode failed");
	}

	// BC6H reserved mode (5-bit mode 10011) -> 0, counted.
	for (uint32_t s = 0; s < 2; s++)
	{
		uint8_t blk[16] = { 0x13 };
		blk[5] = 0x77;
		unpacked_image img;
		if (test_decode(s ? unpack_format::cBC6H_SF16 : unpack_format::cBC6H_UF16, blk, 16, 4, 4, img))
		{
			const vec4F& p = img.m_float(1, 1);
			check((p[0] == 0.0f) && (p[1] == 0.0f) && (p[2] == 0.0f) && (p[3] == 1.0f) && (img.m_num_invalid_blocks == 1), "BC6H reserved: %f %f %f %f, %u invalid",
				p[0], p[1], p[2], p[3], img.m_num_invalid_blocks);
		}
		else
			check(false, "decode failed");
	}

	// ASTC: an all-zero block (reserved block mode) is invalid -> magenta in both profiles.
	{
		const uint8_t blk[16] = { 0 };
		unpacked_image ldr, hdr;
		if (test_decode(unpack_format::cASTC_6x6, blk, 16, 6, 6, ldr, 0) && test_decode(unpack_format::cASTC_6x6, blk, 16, 6, 6, hdr, 1))
		{
			check((ldr.m_ldr(5, 5) == color_rgba(255, 0, 255, 255)) && (ldr.m_num_invalid_blocks == 1), "ASTC invalid block, LDR profile");
			const vec4F& p = hdr.m_float(5, 5);
			check((p[0] == 1.0f) && (p[1] == 0.0f) && (p[2] == 1.0f) && (p[3] == 1.0f) && (hdr.m_num_invalid_blocks == 1), "ASTC invalid block, HDR profile");
		}
		else
			check(false, "decode failed");
	}

	// ASTC void-extents: LDR (UNORM16 colors, 8-bit = high byte), HDR (half colors): an HDR block is invalid in the LDR profile and makes an
	// image HDR when the profile is detected (m_astc_hdr -1).
	{
		uint8_t ldr_blk[16], hdr_blk[16];
		make_astc_void_extent(ldr_blk, false, 0xFFFF, 0x8000, 0x0000, 0xFFFF);
		make_astc_void_extent(hdr_blk, true, 0x3C00, 0x4000, 0x3800, 0x3C00);

		unpacked_image a, b, c, d;
		if (test_decode(unpack_format::cASTC_4x4, ldr_blk, 16, 4, 4, a, -1) && test_decode(unpack_format::cASTC_4x4, hdr_blk, 16, 4, 4, b, 0) &&
			test_decode(unpack_format::cASTC_4x4, hdr_blk, 16, 4, 4, c, -1) && test_decode(unpack_format::cASTC_12x12, hdr_blk, 16, 12, 12, d, -1))
		{
			check((a.m_kind == unpacked_kind::cLDR8) && (a.m_ldr(0, 0) == color_rgba(255, 128, 0, 255)) && !a.m_num_invalid_blocks, "LDR void-extent");
			check((b.m_ldr(0, 0) == color_rgba(255, 0, 255, 255)) && (b.m_num_invalid_blocks == 1), "HDR void-extent in the LDR profile isn't the error color");
			check((c.m_kind == unpacked_kind::cFloat) && (c.m_float(3, 3)[0] == 1.0f) && (c.m_float(3, 3)[1] == 2.0f) && (c.m_float(3, 3)[2] == 0.5f) &&
				c.m_alpha_stored && (c.m_channels == channel_set::cRGB), "HDR void-extent, detected profile (4x4)");
			check((d.m_kind == unpacked_kind::cFloat) && (d.m_float(11, 11)[1] == 2.0f), "HDR void-extent, detected profile (12x12)");
		}
		else
			check(false, "decode failed");

		astc_scan_result sr;
		uint8_t two[32];
		memcpy(two, ldr_blk, 16);
		memcpy(two + 16, hdr_blk, 16);
		scan_astc_blocks(two, 2, 4, 4, sr);
		check((sr.m_num_blocks == 2) && (sr.m_num_hdr == 1) && (sr.m_num_invalid == 0), "scan_astc_blocks counts");
	}

	// An HDR block whose HDR endpoint mode is on a partition no texel maps to: still an HDR block (owner: any HDR endpoint mode or an HDR
	// void-extent makes a block HDR; some hardware supports only the LDR profile). In the LDR profile it fails as a whole block (magenta),
	// though the spec would decode it, and the scan's LDR-profile invalid count (invalid + HDR blocks) equals the decode's; in the HDR
	// profile it decodes. The texture_unpacker route: a .astc forced to LDR goes per block with 1 invalid block.
	{
		basisu::rand frng(0xA5C7B10C);
		uint8_t blk[16] = { 0 };
		bool found = false;
		for (uint32_t iter = 0; (iter < 20000000) && !found; iter++)
		{
			for (uint32_t i = 0; i < 4; i++)
			{
				const uint32_t r = frng.urand32();
				blk[i * 4 + 0] = (uint8_t)r;
				blk[i * 4 + 1] = (uint8_t)(r >> 8);
				blk[i * 4 + 2] = (uint8_t)(r >> 16);
				blk[i * 4 + 3] = (uint8_t)(r >> 24);
			}
			astc_helpers::log_astc_block lb;
			if (!astc_helpers::unpack_block(blk, lb, 4, 4) || lb.m_solid_color_flag_ldr || lb.m_solid_color_flag_hdr || (lb.m_num_partitions < 2))
				continue;
			bool any_hdr = false, used_hdr = false;
			for (uint32_t p = 0; p < lb.m_num_partitions; p++)
				any_hdr = any_hdr || astc_helpers::is_cem_hdr(lb.m_color_endpoint_modes[p]);
			for (uint32_t y = 0; (y < 4) && any_hdr; y++)
				for (uint32_t x = 0; x < 4; x++)
					used_hdr = used_hdr || astc_helpers::is_cem_hdr(lb.m_color_endpoint_modes[astc_helpers::compute_texel_partition(lb.m_partition_id, x, y, 0,
						lb.m_num_partitions, astc_helpers::is_small_block(4, 4))]);
			uint8_t spec_pix[16 * 4];
			found = any_hdr && !used_hdr && astc_helpers::decode_block(lb, spec_pix, 4, 4, astc_helpers::cDecodeModeLDR8);
		}
		check(found, "no 4x4 block with an HDR endpoint mode on an unused partition found");
		if (found)
		{
			check(get_astc_block_kind(blk, 4, 4) == astc_block_kind::cHDR, "unused HDR partition: get_astc_block_kind() isn't cHDR");
			astc_scan_result sr;
			scan_astc_blocks(blk, 1, 4, 4, sr);
			const uint64_t scan_ldr_invalid = sr.m_num_invalid + sr.m_num_hdr;		// texture_unpacker's LDR-profile count
			for (uint32_t srgb = 0; srgb < 2; srgb++)
			{
				unpacked_image a;
				if (!test_decode(unpack_format::cASTC_4x4, blk, 16, 4, 4, a, 0, srgb != 0))
				{
					check(false, "decode failed");
					continue;
				}
				bool all_magenta = true;
				for (uint32_t y = 0; y < 4; y++)
					for (uint32_t x = 0; x < 4; x++)
						all_magenta = all_magenta && (a.m_ldr(x, y) == color_rgba(255, 0, 255, 255));
				check(all_magenta && (a.m_num_invalid_blocks == 1) && (scan_ldr_invalid == a.m_num_invalid_blocks), "unused HDR partition, LDR profile (%s): "
					"magenta %d, %u invalid, scan %llu", srgb ? "sRGB" : "linear", all_magenta, a.m_num_invalid_blocks, (unsigned long long)scan_ldr_invalid);
			}
			unpacked_image h;
			check(test_decode(unpack_format::cASTC_4x4, blk, 16, 4, 4, h, 1) && !h.m_num_invalid_blocks && !sr.m_num_invalid,
				"unused HDR partition, HDR profile: %u invalid blocks", h.m_num_invalid_blocks);

			// texture_unpacker: an 8x4 .astc (an LDR void-extent, then this block), forced to the LDR profile.
			uint8_t ldr_blk[16];
			make_astc_void_extent(ldr_blk, false, 0xFFFF, 0x8000, 0x0000, 0xFFFF);
			uint8_vec astc_file;
			const uint8_t astc_hdr[16] = { 0x13, 0xAB, 0xA1, 0x5C, 4, 4, 1, 8, 0, 0, 4, 0, 0, 1, 0, 0 };
			astc_file.append(astc_hdr, 16);
			astc_file.append(ldr_blk, 16);
			astc_file.append(blk, 16);
			unpack_params up;
			up.m_astc_hdr = 0;
			texture_unpacker u;
			std::string err;
			unpacked_image img;
			const bool ok = u.init(astc_file.data(), astc_file.size(), up, err) && u.unpack(0, 0, 0, img, err);
			check(ok && (u.get_info().m_route == unpack_route::cReader) && (u.get_info().m_astc_invalid_blocks == 1) && (img.m_num_invalid_blocks == 1) &&
				(img.m_ldr(5, 2) == color_rgba(255, 0, 255, 255)) && (img.m_ldr(1, 1) == color_rgba(255, 128, 0, 255)),
				"unused HDR partition in an LDR .astc: route %s, scan %llu invalid, decode %u invalid: %s", get_unpack_route_name(u.get_info().m_route),
				(unsigned long long)u.get_info().m_astc_invalid_blocks, img.m_num_invalid_blocks, err.c_str());
		}
	}

	// PVRTC2 / FXT1 blocks outside the Basis subset -> magenta, counted.
	{
		const uint8_t blk[16] = { 0 };
		unpacked_image a, b;
		if (test_decode(unpack_format::cPVRTC2_4_RGBA, blk, 8, 4, 4, a) && test_decode(unpack_format::cFXT1_RGB, blk, 16, 8, 4, b))
		{
			check((a.m_ldr(0, 0) == color_rgba(255, 0, 255, 255)) && (a.m_num_invalid_blocks == 1), "PVRTC2 unsupported block");
			check((b.m_ldr(7, 3) == color_rgba(255, 0, 255, 255)) && (b.m_num_invalid_blocks == 1), "FXT1 unsupported block");
		}
		else
			check(false, "decode failed");
	}

	// Fuzz: random bytes in every block format (and both ASTC profiles) decode without asserting or crashing. The ASan/UBSan Debug build is
	// where this matters (asserts enabled).
	uint32_t total_invalid = 0, total_images = 0;
	for (uint32_t fi = (uint32_t)unpack_format::cBC1; fi < (uint32_t)unpack_format::cUncompressed; fi++)
	{
		const unpack_format fmt = (unpack_format)fi;
		const unpack_format_info& info = get_unpack_format_info(fmt);
		const bool pvrtc = (fmt == unpack_format::cPVRTC1_4_RGB) || (fmt == unpack_format::cPVRTC1_4_RGBA) || (fmt == unpack_format::cPVRTC1_2_RGB) ||
			(fmt == unpack_format::cPVRTC1_2_RGBA);
		const uint32_t W = pvrtc ? 32 : (info.m_block_width * 5 - 1), H = pvrtc ? 16 : (info.m_block_height * 4 - 2);

		for (uint32_t mode = 0; mode < (info.m_astc ? 3u : 1u); mode++)
		{
			for (uint32_t iter = 0; iter < 8; iter++)
			{
				const size_t size = (size_t)get_unpack_image_size(fmt, nullptr, W, H);
				uint8_vec data(size);
				for (size_t i = 0; i < size; i++)
					data[i] = (uint8_t)rng.urand32();

				unpacked_image img;
				const bool ok = test_decode(fmt, data.data(), data.size(), W, H, img, (int)mode - 1, (iter & 1) != 0);
				check(ok, "%s fuzz decode failed", info.m_pName);
				total_invalid += img.m_num_invalid_blocks;
				total_images++;
			}
		}
	}

	char note[96];
	snprintf(note, sizeof(note), "(fuzz: %u images, %u invalid blocks)", total_images, total_invalid);
	test_end_group(note);
}

// ---- ASTC decoder agreement --------------------------------------------------------------------------------------------------------------------

// Random valid blocks: random bit patterns filtered through astc_helpers::unpack_block, plus random void-extents. For each, the Google
// decoder (decompress_ldr / decompress_hdr: what unpack_block / unpack_block_hdr call) and astc_helpers::decode_block must agree on
// validity and on every texel, in the LDR8, sRGB8 and HDR profiles. In every build (the Google comparisons are skipped when it's compiled
// out): get_astc_block_kind() must agree with astc_helpers' classification, and unpack_block() must give the decoder's texels on success
// and the whole block magenta on failure.
void test_astc_agreement(basisu::rand& rng)
{
	test_begin_group("ASTC Google vs astc_helpers");

#if defined(BASISU_DISABLE_ANDROID_ASTC_DECOMP) && BASISU_DISABLE_ANDROID_ASTC_DECOMP
	// basisu_astc::astc::decompress_ldr/hdr are then astc_helpers' own wrappers: comparing them with astc_helpers would be a self-comparison.
	const bool have_google = false;
#else
	const bool have_google = true;
#endif

	uint64_t num_valid = 0, num_tried = 0, num_hdr_blocks = 0, num_void = 0, num_unused_hdr_partition = 0;
	for (uint32_t s = 0; s < astc_helpers::NUM_ASTC_BLOCK_SIZES; s++)
	{
		uint32_t bw = 0, bh = 0;
		astc_helpers::get_astc_block_size_by_index(s, bw, bh);

		for (uint32_t iter = 0; iter < 20000; iter++)
		{
			uint8_t blk[16];
			for (uint32_t i = 0; i < 4; i++)
			{
				const uint32_t r = rng.urand32();
				blk[i * 4 + 0] = (uint8_t)r;
				blk[i * 4 + 1] = (uint8_t)(r >> 8);
				blk[i * 4 + 2] = (uint8_t)(r >> 16);
				blk[i * 4 + 3] = (uint8_t)(r >> 24);
			}
			// Some void-extents (random extents, colors; HDR ones may carry NaN/Inf, which both must reject).
			if ((iter % 16) == 0)
			{
				blk[0] = 0xFC;
				blk[1] = (uint8_t)((blk[1] & 0xF2) | 0x0D);	// bits 8, 10, 11 set; bit 9 (HDR) random
				num_void++;
			}
			num_tried++;

			astc_helpers::log_astc_block log_blk;
			const bool valid = astc_helpers::unpack_block(blk, log_blk, bw, bh);
			bool hdr_block = false;
			if (valid)
			{
				hdr_block = log_blk.m_solid_color_flag_hdr;
				if (!log_blk.m_solid_color_flag_ldr && !log_blk.m_solid_color_flag_hdr)
					for (uint32_t p = 0; p < log_blk.m_num_partitions; p++)
						hdr_block = hdr_block || astc_helpers::is_cem_hdr(log_blk.m_color_endpoint_modes[p]);
				num_valid++;
				num_hdr_blocks += hdr_block;
			}

			// get_astc_block_kind() (the selected decoder's classification, used for the HDR auto-detect and the scan stats) agrees with astc_helpers.
			const astc_block_kind kind = get_astc_block_kind(blk, bw, bh);
			const astc_block_kind expect_kind = !valid ? astc_block_kind::cInvalid : (hdr_block ? astc_block_kind::cHDR : astc_block_kind::cLDR);
			check(kind == expect_kind, "%ux%u: get_astc_block_kind() %d, astc_helpers %d", bw, bh, (int)kind, (int)expect_kind);

			// LDR8 and sRGB8. The LDR profile rejects an HDR block (any HDR endpoint mode, used by a texel or not, or an HDR void-extent) as a
			// whole block (owner decision: some hardware supports only the LDR profile; stricter than the spec's per-texel error color, which
			// astc_helpers::decode_block() implements, so the reference applies the rule first). Google's decoder and the reference must agree
			// on validity and on every texel; a failed block is all magenta. unpack_block() (the library wrapper: one decoder, chosen by
			// BASISU_USE_GOOGLE_ASTC_DECODER) must give the decoder's texels on success and the whole block magenta on failure, the rule included.
			for (uint32_t srgb = 0; srgb < 2; srgb++)
			{
				uint8_t g_pix[12 * 12 * 4], h_pix[12 * 12 * 4];
				const bool g_ok = basisu_astc::astc::decompress_ldr(g_pix, blk, srgb != 0, (int)bw, (int)bh);
				const bool h_raw_ok = valid && astc_helpers::decode_block(log_blk, h_pix, bw, bh, srgb ? astc_helpers::cDecodeModeSRGB8 : astc_helpers::cDecodeModeLDR8);
				const bool h_ok = h_raw_ok && !hdr_block;
				if (h_raw_ok && hdr_block)
					num_unused_hdr_partition++;		// the spec would decode it (no texel in an HDR partition); the rule rejects it
				if (have_google)
				{
					check(g_ok == h_ok, "%ux%u %s: Google valid=%d, reference valid=%d hdr=%d", bw, bh, srgb ? "sRGB8" : "LDR8", g_ok, h_ok, hdr_block);
					if (g_ok && h_ok)
						check(memcmp(g_pix, h_pix, bw * bh * 4) == 0, "%ux%u %s: texels differ", bw, bh, srgb ? "sRGB8" : "LDR8");
					else if (!g_ok)
					{
						// A failed block: the whole block is the error color (magenta).
						bool all_magenta = true;
						for (uint32_t i = 0; i < bw * bh; i++)
							all_magenta = all_magenta && (g_pix[i * 4 + 0] == 255) && (g_pix[i * 4 + 1] == 0) && (g_pix[i * 4 + 2] == 255) && (g_pix[i * 4 + 3] == 255);
						check(all_magenta, "%ux%u %s: failed block isn't all error color", bw, bh, srgb ? "sRGB8" : "LDR8");
					}
				}

				// The wrapper: fails exactly the blocks the reference (with the rule) fails; texels equal decompress_ldr()'s on success (Google's,
				// or astc_helpers' own wrapper when Google is compiled out, which doesn't apply the rule itself).
				const bool w_expect_ok = g_ok && !(valid && hdr_block);
				color_rgba w_pix[12 * 12];
				const bool w_ok = unpack_block(get_astc_ldr_texture_format(bw, bh), blk, w_pix, srgb != 0);
				check(w_ok == w_expect_ok, "%ux%u %s: unpack_block()=%d, expected %d", bw, bh, srgb ? "sRGB8" : "LDR8", w_ok, w_expect_ok);
				bool w_good = true;
				for (uint32_t i = 0; i < bw * bh; i++)
					w_good = w_good && (w_ok ? ((w_pix[i].r == g_pix[i * 4 + 0]) && (w_pix[i].g == g_pix[i * 4 + 1]) && (w_pix[i].b == g_pix[i * 4 + 2]) && (w_pix[i].a == g_pix[i * 4 + 3])) :
						(w_pix[i] == color_rgba(255, 0, 255, 255)));
				check(w_good, "%ux%u %s: unpack_block() texels wrong (ok=%d)", bw, bh, srgb ? "sRGB8" : "LDR8", w_ok);
			}

			// HDR16.
			if (have_google)
			{
				float g_pix[12 * 12 * 4];
				basist::half_float h_pix[12 * 12][4];
				const bool g_ok = basisu_astc::astc::decompress_hdr(g_pix, blk, (int)bw, (int)bh);
				check(g_ok == valid, "%ux%u HDR: Google valid=%d, astc_helpers valid=%d", bw, bh, g_ok, valid);
				if (g_ok && valid)
				{
					const bool h_ok = astc_helpers::decode_block(log_blk, h_pix, bw, bh, astc_helpers::cDecodeModeHDR16);
					check(h_ok, "%ux%u: astc_helpers::decode_block failed on a valid block (HDR)", bw, bh);
					if (h_ok)
					{
						uint32_t diffs = 0;
						for (uint32_t i = 0; i < bw * bh; i++)
							for (uint32_t c = 0; c < 4; c++)
								if (!same_float(g_pix[i * 4 + c], basist::half_to_float(h_pix[i][c])))
									diffs++;
						check(!diffs, "%ux%u HDR (%s block): %u texel values differ", bw, bh, hdr_block ? "HDR" : "LDR", diffs);
					}
				}
			}
		}
	}

	char note[260];
	snprintf(note, sizeof(note), "(%llu blocks, %llu valid, %llu of them HDR, %llu void-extent attempts, %llu LDR-profile HDR blocks with no texel in an HDR partition, rejected by rule%s)",
		(unsigned long long)num_tried, (unsigned long long)num_valid, (unsigned long long)num_hdr_blocks, (unsigned long long)num_void,
		(unsigned long long)num_unused_hdr_partition, have_google ? "" : "; Google comparisons skipped: BASISU_DISABLE_ANDROID_ASTC_DECOMP=1");
	test_end_group(note);
}

// ---- PNG writer and save helpers ---------------------------------------------------------------------------------------------------------------

// BC6H UF16 mode 11 (5-bit mode 00011: one region, 10-bit endpoints, no transform) against the D3D11 functional spec's math written here:
// unquantize(x) = 0 / 0xFFFF / ((x << 16) + 0x8000) >> 10, interpolation ((64 - w) * e0 + w * e1 + 32) >> 6 with the 4-bit weights, then
// (v * 31) >> 6 is the half's bit pattern. The texel 0 index has 3 bits (anchor), the others 4.
void test_bc6h_mode11(basisu::rand& rng)
{
	test_begin_group("BC6H UF16 mode 11 (spec math)");

	static const int s_weights4[16] = { 0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64 };
	for (uint32_t iter = 0; iter < 300; iter++)
	{
		uint32_t e[2][3];
		for (uint32_t i = 0; i < 2; i++)
			for (uint32_t ch = 0; ch < 3; ch++)
				e[i][ch] = rng.urand32() & 1023;
		if (iter == 0)
		{
			e[0][0] = 0;
			e[1][0] = 1023;
		}
		uint32_t idx[16];
		for (uint32_t i = 0; i < 16; i++)
			idx[i] = rng.urand32() & ((i == 0) ? 7 : 15);

		// Pack: mode bits 0..4 = 00011 (read LSB first: bits 0 and 1 set), rw gw bw rx gx bx (10 bits each), then the indices from bit 65.
		uint8_t blk[16] = { 0 };
		uint32_t bit = 0;
		auto put = [&](uint32_t v, uint32_t n) { for (uint32_t i = 0; i < n; i++, bit++) if ((v >> i) & 1) blk[bit >> 3] |= (uint8_t)(1 << (bit & 7)); };
		put(3, 5);
		for (uint32_t i = 0; i < 2; i++)
			for (uint32_t ch = 0; ch < 3; ch++)
				put(e[i][ch], 10);
		for (uint32_t i = 0; i < 16; i++)
			put(idx[i], (i == 0) ? 3 : 4);

		unpacked_image img;
		if (!test_decode(unpack_format::cBC6H_UF16, blk, 16, 4, 4, img))
		{
			check(false, "decode failed");
			continue;
		}
		check(!img.m_num_invalid_blocks, "mode 11 block counted invalid");
		for (uint32_t i = 0; i < 16; i++)
		{
			for (uint32_t ch = 0; ch < 3; ch++)
			{
				int uq[2];
				for (uint32_t k = 0; k < 2; k++)
				{
					const uint32_t x = e[k][ch];
					uq[k] = (x == 0) ? 0 : ((x == 1023) ? 0xFFFF : (int)(((x << 16) + 0x8000) >> 10));
				}
				const int wgt = s_weights4[idx[i]];
				const int v = ((64 - wgt) * uq[0] + wgt * uq[1] + 32) >> 6;
				const float expected = ref_half_to_float((uint32_t)((v * 31) >> 6));
				const float got = img.m_float(i & 3, i >> 2)[ch];
				check(got == expected, "texel %u channel %u: got %f, expected %f", i, ch, got, expected);
			}
		}
	}

	test_end_group();
}

// Every block format at tiny sizes (1x1, 2x2, 5x3, PVRTC1's minimum 2x2-block grid): decodes, right size; PVRTC1 1x1 equals gpu_image.
// Plus validate_unpack_input() / is_valid_astc_block_size() (no asserts on file-derived values), the stricter swap check and the PVRTC1
// memory budget (image + block grid).
void test_small_and_validation(basisu::rand& rng)
{
	test_begin_group("tiny images, input validation");

	const uint32_t sizes[3][2] = { { 1, 1 }, { 2, 2 }, { 5, 3 } };
	for (uint32_t fi = (uint32_t)unpack_format::cBC1; fi < (uint32_t)unpack_format::cUncompressed; fi++)
	{
		const unpack_format fmt = (unpack_format)fi;
		for (const auto& sz : sizes)
		{
			const size_t size = (size_t)get_unpack_image_size(fmt, nullptr, sz[0], sz[1]);
			uint8_vec data(size);
			for (size_t i = 0; i < size; i++)
				data[i] = (uint8_t)rng.urand32();
			unpacked_image img;
			const bool ok = test_decode(fmt, data.data(), data.size(), sz[0], sz[1], img);
			check(ok && (img.m_width == sz[0]) && (img.m_height == sz[1]), "%s %ux%u", get_unpack_format_name(fmt), sz[0], sz[1]);

			if (ok && (fmt == unpack_format::cPVRTC1_4_RGBA) && (sz[0] == 1))
			{
				check(size == 32, "PVRTC1 1x1 needs 2x2 blocks (%zu bytes)", size);
				gpu_image gi(texture_format::cPVRTC1_4_RGBA, 1, 1);
				memcpy(gi.get_ptr(), data.data(), data.size());
				image ref;
				gi.unpack(ref, false);
				check(img.m_ldr(0, 0) == ref(0, 0), "PVRTC1 1x1 vs gpu_image");
			}
		}
	}

	std::string err;
	uncompressed_layout l = get_uncompressed_layout(uncompressed_format::cR16G16_UNORM);
	check(validate_unpack_input(unpack_format::cUncompressed, &l, 4, 4, err), "valid layout rejected: %s", err.c_str());
	l.m_swap_size = 4;	// a swap unit wider than the 16-bit components
	check(!is_valid_uncompressed_layout(l) && !validate_unpack_input(unpack_format::cUncompressed, &l, 4, 4, err), "swap 4 on 16-bit components accepted");
	uncompressed_layout pk = get_uncompressed_layout(uncompressed_format::cR5G6B5_PACK16);
	pk.m_swap_size = 2;
	check(is_valid_uncompressed_layout(pk), "swap 2 on a 16-bit packed word rejected");
	check(!validate_unpack_input(unpack_format::cUncompressed, nullptr, 4, 4, err), "missing layout accepted");
	check(!validate_unpack_input((unpack_format)1000, nullptr, 4, 4, err), "bad format accepted");
	check(!validate_unpack_input(unpack_format::cBC7, nullptr, 0, 4, err), "zero width accepted");
	check(validate_unpack_input(unpack_format::cBC7, nullptr, 4, 4, err), "BC7 rejected");
	check(is_valid_astc_block_size(10, 8) && !is_valid_astc_block_size(7, 7) && !is_valid_astc_block_size(0, 0), "is_valid_astc_block_size");

	// PVRTC1 16x16: image 1024 bytes + grid 4x4 blocks * 8 = 128.
	{
		uint8_vec data(128);
		unpacked_image img;
		unpack_decode_options opts;
		opts.m_max_decoded_bytes = 1151;
		check(!unpack_image_data(unpack_format::cPVRTC1_4_RGB, nullptr, data.data(), data.size(), 16, 16, 0, opts, img, err), "PVRTC1 budget ignores the grid");
		opts.m_max_decoded_bytes = 1152;
		check(unpack_image_data(unpack_format::cPVRTC1_4_RGB, nullptr, data.data(), data.size(), 16, 16, 0, opts, img, err), "PVRTC1 budget: %s", err.c_str());
	}

	test_end_group();
}

// PVRTC1 2bpp: worked examples derived from the Khronos Data Format Specification PVRTC chapter (verified against PVRTexLib), a 16x8 image of
// 2x2 words; all four modulation modes, cross-word neighbors, stored texels and the (4,2) flag texel. Plus the RGB variant's alpha.
void test_pvrtc1_2bpp()
{
	test_begin_group("PVRTC1 2bpp (spec examples)");

	struct word { uint32_t m_mod, m_col; };
	// Word (X, Y) -> Morton index for a 2x2 grid: Y in the low bit.
	auto build = [](const word* pW /* W(0,0), W(1,0), W(0,1), W(1,1) */, uint8_t* pOut)
	{
		const uint32_t morton[4] = { 0, 2, 1, 3 };
		for (uint32_t i = 0; i < 4; i++)
		{
			uint8_t* p = pOut + morton[i] * 8;
			for (uint32_t b = 0; b < 4; b++)
			{
				p[b] = (uint8_t)(pW[i].m_mod >> (8 * b));
				p[4 + b] = (uint8_t)(pW[i].m_col >> (8 * b));
			}
		}
	};

	struct tcase { uint32_t m_mod00, m_col00, m_mod01, m_col01; uint32_t m_x, m_y; color_rgba m_expected; const char* m_pName; };
	const tcase cases[] =
	{
		{ 0xC0000000, 0x801FFC00, 0x000000C0, 0xFC1F8001, 6, 3, color_rgba(95, 63, 255, 255), "direct" },
		{ 0x90C00000, 0x801FFC01, 0x000000C0, 0xFC1F8001, 6, 3, color_rgba(109, 61, 193, 255), "interpolated HV" },
		{ 0x90C00001, 0x801FFC01, 0x000000C0, 0xFC1F8001, 6, 3, color_rgba(123, 59, 131, 255), "interpolated H" },
		{ 0x90D00001, 0x801FFC01, 0x000000C0, 0xFC1F8001, 6, 3, color_rgba(95, 63, 255, 255), "interpolated V" },
		{ 0x90D00001, 0x801FFC01, 0x00000040, 0xFC1F8000, 6, 3, color_rgba(95, 63, 255, 255), "V with a direct-mode neighbor word" },
		{ 0x90C00000, 0x801FFC01, 0x00000000, 0xFC1F8001, 6, 3, color_rgba(123, 59, 131, 255), "HV, cross-word neighbor 0" },
		{ 0x90C00000, 0x801FFC01, 0x000000C0, 0xFC1F8001, 6, 2, color_rgba(63, 63, 255, 255), "stored texel (6,2)" },
		{ 0x90C00001, 0x801FFC01, 0x000000C0, 0xFC1F8001, 4, 2, color_rgba(255, 0, 0, 255), "flag texel (4,2)" }
	};
	for (const tcase& tc : cases)
	{
		const word w[4] = { { tc.m_mod00, tc.m_col00 }, { 0, 0xFFFF83E0 }, { tc.m_mod01, tc.m_col01 }, { 0, 0x83FFC210 } };
		uint8_t data[32];
		build(w, data);
		unpacked_image img;
		if (!test_decode(unpack_format::cPVRTC1_2_RGBA, data, sizeof(data), 16, 8, img))
		{
			check(false, "decode failed");
			continue;
		}
		const color_rgba& got = img.m_ldr(tc.m_x, tc.m_y);
		check(got == tc.m_expected, "%s: texel (%u,%u) is %u %u %u %u, expected %u %u %u %u", tc.m_pName, tc.m_x, tc.m_y, got.r, got.g, got.b, got.a,
			tc.m_expected.r, tc.m_expected.g, tc.m_expected.b, tc.m_expected.a);
	}

	// Translucent colors: RGBA keeps the decoded alpha, RGB forces 255. Tiny sizes use the padded 2x2-word grid.
	{
		uint8_t data[32];
		for (uint32_t i = 0; i < 32; i++)
			data[i] = (uint8_t)(i * 37 + 11);
		for (uint32_t i = 0; i < 4; i++)
			data[i * 8 + 7] &= 0x7F;		// color B translucent
		unpacked_image a, b, c;
		if (test_decode(unpack_format::cPVRTC1_2_RGBA, data, 32, 16, 8, a) && test_decode(unpack_format::cPVRTC1_2_RGB, data, 32, 16, 8, b) &&
			test_decode(unpack_format::cPVRTC1_2_RGBA, data, 32, 3, 2, c))
		{
			bool some_translucent = false, rgb_opaque = true, same_rgb = true, crop_ok = true;
			for (uint32_t y = 0; y < 8; y++)
				for (uint32_t x = 0; x < 16; x++)
				{
					some_translucent = some_translucent || (a.m_ldr(x, y).a != 255);
					rgb_opaque = rgb_opaque && (b.m_ldr(x, y).a == 255);
					same_rgb = same_rgb && (a.m_ldr(x, y).r == b.m_ldr(x, y).r) && (a.m_ldr(x, y).g == b.m_ldr(x, y).g) && (a.m_ldr(x, y).b == b.m_ldr(x, y).b);
					if ((x < 3) && (y < 2))
						crop_ok = crop_ok && (c.m_ldr(x, y) == a.m_ldr(x, y));
				}
			check(some_translucent && rgb_opaque && same_rgb && crop_ok, "RGB/RGBA variants and cropping");
		}
		else
			check(false, "decode failed");
	}

	test_end_group();
}

// ---- Readers (U2a): in-memory files from basisu_pack's writers --------------------------------------------------------------------------------
