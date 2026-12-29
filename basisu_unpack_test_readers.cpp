// basisu_unpack_test_readers.cpp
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
// Self test: the container readers vs basisu_pack's writers (in-memory corpus), reader hardening and limits, key/value data, vendor
// workarounds, the non-standard ETC/ATC DDS conventions (plan section 30).
#include "basisu_unpack_test.h"

void build_astc_pools(basisu::rand& rng, astc_block_pool& pool)
{
	pool.m_ldr.resize(14);
	pool.m_hdr.resize(14);
	for (uint32_t s = 0; s < 14; s++)
	{
		uint32_t bw = 0, bh = 0;
		astc_helpers::get_astc_block_size_by_index(s, bw, bh);
		const uint32_t idx = (uint32_t)get_astc_unpack_format(bw, bh) - (uint32_t)unpack_format::cASTC_4x4;
		uint32_t attempts = 0;
		while (((pool.m_ldr[idx].size() < 32 * 16) || (pool.m_hdr[idx].size() < 32 * 16)) && (attempts++ < 2000000))
		{
			uint8_t blk[16];
			for (uint32_t i = 0; i < 4; i++)
			{
				const uint32_t r = rng.urand32();
				memcpy(blk + i * 4, &r, 4);
			}
			astc_helpers::log_astc_block lb;
			if (!astc_helpers::unpack_block(blk, lb, bw, bh))
				continue;
			bool hdr = lb.m_solid_color_flag_hdr;
			if (!lb.m_solid_color_flag_ldr && !lb.m_solid_color_flag_hdr)
				for (uint32_t p = 0; p < lb.m_num_partitions; p++)
					hdr = hdr || astc_helpers::is_cem_hdr(lb.m_color_endpoint_modes[p]);
			uint8_vec& dst = hdr ? pool.m_hdr[idx] : pool.m_ldr[idx];
			if (dst.size() < 32 * 16)
				dst.append(blk, 16);
		}
	}
}

// The unpack_format of a basisu_pack format.
unpack_format packed_to_unpack_format(dds_output_format f)
{
	switch (f)
	{
	case cDDSFmtBC1: return unpack_format::cBC1;
	case cDDSFmtBC2: return unpack_format::cBC2;
	case cDDSFmtBC3: return unpack_format::cBC3;
	case cDDSFmtBC4: return unpack_format::cBC4;
	case cDDSFmtBC5: return unpack_format::cBC5;
	case cDDSFmtBC7: return unpack_format::cBC7;
	case cDDSFmtBC6H: return unpack_format::cBC6H_UF16;
	case cDDSFmtETC1: return unpack_format::cETC1;
	case cDDSFmtETC2_RGB: return unpack_format::cETC2_RGB;
	case cDDSFmtETC2_RGBA: return unpack_format::cETC2_RGBA;
	case cDDSFmtEAC_R11: return unpack_format::cEAC_R11;
	case cDDSFmtEAC_RG11: return unpack_format::cEAC_RG11;
	case cDDSFmtPVRTC1_RGB: return unpack_format::cPVRTC1_4_RGB;
	case cDDSFmtPVRTC1_RGBA: return unpack_format::cPVRTC1_4_RGBA;
	case cDDSFmtASTC_HDR_4x4: return unpack_format::cASTC_4x4;
	case cDDSFmtASTC_HDR_6x6: return unpack_format::cASTC_6x6;
	default: break;
	}
	if (dds_output_format_is_astc(f))
	{
		uint32_t bw = 0, bh = 0;
		dds_output_format_block_dims(f, bw, bh);
		return get_astc_unpack_format(bw, bh);
	}
	return unpack_format::cUncompressed;
}

// A packed texture of random but decodable data: every block is one gpu_image/unpack_packed_subresource() decodes the same way ours does
// (BC1 in 4-color mode, BC7 not reserved, ETC1 in individual mode, ASTC from the valid-block pools with each HDR image's first block HDR).
void make_random_packed(basisu::rand& rng, const astc_block_pool& pool, dds_output_format fmt, uint32_t w, uint32_t h, uint32_t levels, uint32_t layers,
	uint32_t faces, bool srgb, packed_texture& tex)
{
	tex = packed_texture();
	tex.m_format = fmt;
	tex.m_width = w;
	tex.m_height = h;
	tex.m_levels = levels;
	tex.m_layers = layers;
	tex.m_faces = faces;
	tex.m_srgb = srgb && dds_output_format_has_srgb_variant(fmt);
	tex.m_hdr = dds_output_format_is_hdr(fmt) || dds_output_format_is_astc_hdr(fmt) || (fmt == cDDSFmtRGBA16F) || (fmt == cDDSFmtRGB16F) ||
		(fmt == cDDSFmtRGBA32F) || (fmt == cDDSFmtRGB32F) || (fmt == cDDSFmtRGB9E5);
	tex.m_subresources.resize((size_t)layers * faces * levels);

	const unpack_format uf = packed_to_unpack_format(fmt);
	uint32_t bw = 1, bh = 1;
	dds_output_format_block_dims(fmt, bw, bh);
	const bool astc = unpack_format_is_astc(uf);
	const bool astc_hdr = dds_output_format_is_astc_hdr(fmt);
	const uint32_t astc_idx = astc ? ((uint32_t)uf - (uint32_t)unpack_format::cASTC_4x4) : 0;

	for (uint32_t layer = 0; layer < layers; layer++)
		for (uint32_t face = 0; face < faces; face++)
			for (uint32_t level = 0; level < levels; level++)
			{
				const uint32_t lw = tex.get_level_width(level), lh = tex.get_level_height(level);
				uint64_t size;
				if (dds_output_format_is_block_compressed(fmt))
				{
					uint32_t bx = (lw + bw - 1) / bw, by = (lh + bh - 1) / bh;
					if (dds_output_format_is_pvrtc1(fmt))
					{
						bx = maximum<uint32_t>(bx, 2);
						by = maximum<uint32_t>(by, 2);
					}
					size = (uint64_t)bx * by * dds_output_format_bytes(fmt);
				}
				else
					size = (uint64_t)lw * lh * dds_output_format_bytes(fmt);

				uint8_vec& d = tex.m_subresources[tex.get_index(layer, face, level)];
				d.resize((size_t)size);
				for (size_t i = 0; i < d.size(); i++)
					d[i] = (uint8_t)rng.urand32();

				const uint32_t bpb = dds_output_format_bytes(fmt);
				for (size_t b = 0; dds_output_format_is_block_compressed(fmt) && (b < d.size() / bpb); b++)
				{
					uint8_t* pB = &d[b * bpb];
					if (fmt == cDDSFmtBC1)
					{
						uint32_t c0 = pB[0] | (pB[1] << 8), c1 = pB[2] | (pB[3] << 8);
						if (c0 == c1)
							c0 = (c1 == 0xFFFF) ? 0xFFFE : c1 + 1;
						if (c0 < c1)
							std::swap(c0, c1);
						if (c0 == c1)
							c1--;
						pB[0] = (uint8_t)c0; pB[1] = (uint8_t)(c0 >> 8); pB[2] = (uint8_t)c1; pB[3] = (uint8_t)(c1 >> 8);
					}
					else if ((fmt == cDDSFmtBC7) && !pB[0])
						pB[0] = 0x20;
					else if (fmt == cDDSFmtETC1)
						pB[3] &= ~2;
					else if ((fmt == cDDSFmtBC6H) && ((pB[0] & 3) == 3) && ((pB[0] & 0x1F) >= 0x13) && (((pB[0] & 0x1F) & 3) == 3))
						pB[0] &= ~0x10;		// not a reserved mode (10011, 10111, 11011, 11111)
					else if (astc)
					{
						const bool want_hdr = astc_hdr && (b == 0);
						const uint8_vec& src = (want_hdr || (astc_hdr && (rng.urand32() & 1))) ? pool.m_hdr[astc_idx] : pool.m_ldr[astc_idx];
						const uint32_t pick = rng.urand32() % (src.size_u32() / 16);
						memcpy(pB, &src[pick * 16], 16);
					}
				}
			}
}

// Our decode of one image vs unpack_packed_subresource()'s. Returns the number of differing values.
uint32_t compare_with_packed(const unpacked_image& img, const packed_texture& tex, uint32_t layer, uint32_t face, uint32_t level, bool astc_srgb, std::string& err)
{
	image ldr;
	imagef hdr;
	if (!unpack_packed_subresource(tex, layer, face, level, astc_srgb, ldr, hdr, err))
		return 1;
	uint32_t bad = 0;
	const bool is_hdr = dds_output_format_is_hdr(tex.m_format) || dds_output_format_is_astc_hdr(tex.m_format) || (hdr.get_width() > 0);
	if ((img.m_width != tex.get_level_width(level)) || (img.m_height != tex.get_level_height(level)))
		return 1;
	for (uint32_t y = 0; y < img.m_height; y++)
	{
		for (uint32_t x = 0; x < img.m_width; x++)
		{
			for (uint32_t c = 0; c < 4; c++)
			{
				if (is_hdr)
				{
					// HDR ASTC: the reference keeps the decoded alpha; ours too (ASTC can store alpha in either profile: m_alpha_stored is true).
					if (img.m_kind != unpacked_kind::cFloat)
						return 1;
					if (!same_float(img.m_float(x, y)[c], hdr(x, y)[c]))
						bad++;
				}
				else if (img.m_kind == unpacked_kind::cLDR8)
				{
					// PVRTC1 RGB decodes opaque (the reference keeps the decoded alpha of random endpoints).
					const bool opaque_rgb = (c == 3) && (tex.m_format == cDDSFmtPVRTC1_RGB) && (img.m_channels == channel_set::cRGB);
					if (opaque_rgb ? (img.m_ldr(x, y)[c] != 255) : (img.m_ldr(x, y)[c] != ldr(x, y)[c]))
						bad++;
				}
				else if (img.m_kind == unpacked_kind::cUNorm16)
				{
					// EAC 11-bit: back to 8 bits as basisu does.
					const uint32_t v = img.get_u16_ptr(x, y)[c];
					const uint32_t n = img.m_channel_bits[c];
					uint32_t v8;
					if ((n >= 1) && (n < 16))
					{
						const uint64_t max_n = (1u << n) - 1u, vn = ((uint64_t)v * max_n * 2 + 65535) / (65535 * 2);
						v8 = (uint32_t)((vn * 255 * 2 + max_n) / (max_n * 2));
					}
					else
						v8 = (v * 255 * 2 + 65535) / (65535 * 2);
					if (v8 != ldr(x, y)[c])
						bad++;
				}
				else
					return 1;
			}
		}
	}
	return bad;
}

// A KTX2 without supercompression rewritten with ZLIB (scheme 3) levels: everything up to the end of the DFD and key/value data is kept (the source
// has no supercompression global data), the compressed levels are appended after it smallest first with no padding (KTX 2.0 sections 2 and 3.13:
// supercompressed levels have no mipPadding), and the index and scheme are updated.
bool ktx2_to_zlib(const uint8_vec& src, uint8_vec& dst)
{
	if (src.size() < 80)
		return false;
	const auto rd32 = [&src](uint32_t ofs) { return src[ofs] | (src[ofs + 1] << 8) | (src[ofs + 2] << 16) | ((uint32_t)src[ofs + 3] << 24); };
	const uint32_t levels = maximum<uint32_t>(rd32(40), 1);
	const uint64_t meta_end = rd32(60) ? ((uint64_t)rd32(56) + rd32(60)) : ((uint64_t)rd32(48) + rd32(52));
	if ((meta_end > src.size()) || ((80 + (uint64_t)levels * 24) > src.size()))
		return false;
	dst.resize(0);
	dst.append(src.data(), (size_t)meta_end);
	dst[44] = 3;
	for (int l = (int)levels - 1; l >= 0; l--)
	{
		uint64_t o = 0, len = 0;
		memcpy(&o, &src[80 + l * 24], 8);
		memcpy(&len, &src[88 + l * 24], 8);
		size_t comp_size = 0;
		void* pComp = buminiz::tdefl_compress_mem_to_heap(&src[(size_t)o], (size_t)len, &comp_size, (int)buminiz::TDEFL_WRITE_ZLIB_HEADER | 128);
		if (!pComp)
			return false;
		const uint64_t new_ofs = dst.size();
		dst.append(static_cast<const uint8_t*>(pComp), comp_size);
		buminiz::mz_free(pComp);
		const uint64_t c = comp_size;
		memcpy(&dst[80 + l * 24], &new_ofs, 8);
		memcpy(&dst[88 + l * 24], &c, 8);
		memcpy(&dst[96 + l * 24], &len, 8);
	}
	return true;
}

// A little-endian KTX1 rewritten big-endian: the header, imageSize words and uncompressed components (by glTypeSize, packed words whole).
bool ktx1_to_big_endian(const uint8_vec& src, uint8_vec& dst, std::string& err)
{
	texture_file_reader r;
	texture_file_params params;
	if (!r.init(src.data(), src.size(), params, err))
		return false;
	dst = src;
	auto swap32 = [&](size_t ofs) { std::swap(dst[ofs], dst[ofs + 3]); std::swap(dst[ofs + 1], dst[ofs + 2]); };
	for (uint32_t i = 12; i < 64; i += 4)
		swap32(i);
	const texture_file_info& info = r.get_info();
	for (uint32_t level = 0; level < info.m_levels; level++)
	{
		const metadata_list m = r.get_image_metadata(0, 0, level);
		int64_t ofs = 0;
		m.get_integer((uint32_t)m.find("ktx1.image.level_imageSize_offset"), ofs);
		swap32((size_t)ofs);
	}
	if (info.m_format == unpack_format::cUncompressed)
	{
		const uint32_t unit = info.m_layout.m_packed ? info.m_layout.m_bytes_per_pixel : info.m_layout.m_fields[0].m_bits / 8u;
		for (uint32_t i = 0; (unit > 1) && (i < r.get_num_images()); i++)
		{
			const texture_file_image im = r.get_image(i);
			for (uint32_t y = 0; y < im.m_height; y++)
			{
				const size_t row = (size_t)im.m_offset + (size_t)y * im.m_row_pitch;
				for (size_t b = 0; b + unit <= (size_t)im.m_width * info.m_layout.m_bytes_per_pixel; b += unit)
					for (uint32_t j = 0; j < unit / 2; j++)
						std::swap(dst[row + b + j], dst[row + b + unit - 1 - j]);
			}
		}
	}
	return true;
}

// A PVR v3 file of a packed texture (formats with a PVR pixel format or channel descriptor), optionally with a reversed-endian header.
bool make_pvr(const packed_texture& tex, bool big_endian, uint8_vec& out)
{
	uint64_t pf = 0;
	uint32_t channel_type = 0;
	switch (tex.m_format)
	{
	case cDDSFmtBC1: pf = 7; break;
	case cDDSFmtBC2: pf = 9; break;
	case cDDSFmtBC3: pf = 11; break;
	case cDDSFmtBC4: pf = 12; break;
	case cDDSFmtBC5: pf = 13; break;
	case cDDSFmtBC6H: pf = 14; channel_type = 13; break;
	case cDDSFmtBC7: pf = 15; break;
	case cDDSFmtETC1: pf = 6; break;
	case cDDSFmtETC2_RGB: pf = 22; break;
	case cDDSFmtETC2_RGBA: pf = 23; break;
	case cDDSFmtEAC_R11: pf = 25; break;
	case cDDSFmtEAC_RG11: pf = 26; break;
	case cDDSFmtPVRTC1_RGB: pf = 2; break;
	case cDDSFmtPVRTC1_RGBA: pf = 3; break;
	case cDDSFmtRGB9E5: pf = 19; channel_type = 13; break;
	case cDDSFmtA8B8G8R8: pf = ((uint64_t)0x08080808 << 32) | 0x61626772; break;					// "rgba" 8,8,8,8
	case cDDSFmtR8G8: pf = ((uint64_t)0x00000808 << 32) | 0x00006772; break;						// "rg" 8,8
	case cDDSFmtRGBA16F: pf = ((uint64_t)0x10101010 << 32) | 0x61626772; channel_type = 12; break;	// "rgba" 16 x4, SFLOAT
	case cDDSFmtRGB32F: pf = ((uint64_t)0x00202020 << 32) | 0x00626772; channel_type = 12; break;	// "rgb" 32 x3, SFLOAT
	case cDDSFmtR5G6B5: pf = ((uint64_t)0x00050605 << 32) | 0x00626772; break;						// "rgb" 5,6,5
	case cDDSFmtB5G6R5: pf = ((uint64_t)0x00050605 << 32) | 0x00726762; break;						// "bgr" 5,6,5
	case cDDSFmtR4G4B4A4: pf = ((uint64_t)0x04040404 << 32) | 0x61626772; break;					// "rgba" 4,4,4,4
	default:
		if (dds_output_format_is_astc(tex.m_format))
		{
			const uint32_t idx = (uint32_t)packed_to_unpack_format(tex.m_format) - (uint32_t)unpack_format::cASTC_4x4;
			static const uint32_t s_gl_order[14] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13 };
			pf = 27 + s_gl_order[idx];
			channel_type = dds_output_format_is_astc_hdr(tex.m_format) ? 12 : 0;
			break;
		}
		return false;
	}
	auto put32 = [&](uint32_t v)
	{
		for (uint32_t i = 0; i < 4; i++)
			out.push_back((uint8_t)(big_endian ? (v >> (24 - 8 * i)) : (v >> (8 * i))));
	};
	out.resize(0);
	put32(0x03525650);
	put32(0);
	if (big_endian)
	{
		put32((uint32_t)(pf >> 32));
		put32((uint32_t)pf);
	}
	else
	{
		put32((uint32_t)pf);
		put32((uint32_t)(pf >> 32));
	}
	put32(tex.m_srgb ? 1 : 0);
	put32(channel_type);
	put32(tex.m_height);
	put32(tex.m_width);
	put32(1);
	put32(tex.m_layers);
	put32(tex.m_faces);
	put32(tex.m_levels);
	// One metadata record: orientation (key 3), 3 bytes.
	put32(15);
	put32(0x03525650);
	put32(3);
	put32(3);
	out.push_back(0);
	out.push_back(1);
	out.push_back(0);
	for (uint32_t level = 0; level < tex.m_levels; level++)
		for (uint32_t layer = 0; layer < tex.m_layers; layer++)
			for (uint32_t face = 0; face < tex.m_faces; face++)
			{
				const uint8_vec& d = tex.m_subresources[tex.get_index(layer, face, level)];
				const size_t start = out.size();
				out.append(d);
				// Big-endian data: uncompressed components swap too (block data never does).
				if (big_endian && !dds_output_format_is_block_compressed(tex.m_format))
				{
					const uint32_t unit = (tex.m_format == cDDSFmtRGBA16F) ? 2 : (((tex.m_format == cDDSFmtRGB32F) || (tex.m_format == cDDSFmtRGB9E5)) ? 4 : (((tex.m_format == cDDSFmtR5G6B5) || (tex.m_format == cDDSFmtB5G6R5) || (tex.m_format == cDDSFmtR4G4B4A4)) ? 2 : 1));
					for (size_t b = start; unit > 1 && b + unit <= out.size(); b += unit)
						for (uint32_t j = 0; j < unit / 2; j++)
							std::swap(out[b + j], out[b + unit - 1 - j]);
				}
			}
	return true;
}

// Builds the corpus: every basisu_pack format in every container its writers support, in several shapes, plus ZLIB KTX2, big-endian KTX1 and
// PVR v3 (both byte orders) versions. Used by -test and as the default -reader_fuzz corpus.
void build_reader_corpus(basisu::rand& rng, basisu::vector<packed_texture>& texs, basisu::vector<reader_test_file>& files)
{
	astc_block_pool pool;
	build_astc_pools(rng, pool);

	struct shape { uint32_t w, h, levels, layers, faces; };
	static const shape s_shapes[] = { { 13, 9, 1, 1, 1 }, { 16, 16, 5, 1, 1 }, { 8, 8, 4, 3, 1 }, { 8, 8, 4, 1, 6 }, { 4, 4, 3, 2, 6 }, { 1, 1, 1, 1, 1 } };

	for (int fi = 0; fi < (int)cDDSFmtTotal; fi++)
	{
		const dds_output_format fmt = (dds_output_format)fi;
		for (uint32_t si = 0; si < BASISU_ARRAY_SIZE(s_shapes); si++)
		{
			shape sh = s_shapes[si];
			if (dds_output_format_is_pvrtc1(fmt) && (si == 0))
			{
				sh.w = 16;
				sh.h = 8;
			}
			packed_texture tex;
			const bool srgb = (si & 1) != 0;
			make_random_packed(rng, pool, fmt, sh.w, sh.h, sh.levels, sh.layers, sh.faces, srgb, tex);
			const int ti = (int)texs.size();
			texs.push_back(tex);
			const std::string base = string_format("%s_%ux%u_m%u_l%u_f%u", get_dds_output_format_string(fmt), sh.w, sh.h, sh.levels, sh.layers, sh.faces);

			std::string err;
			reader_test_file f;
			f.m_tex_index = ti;
			if (dds_output_format_is_dds_writable(fmt) && write_dds_from_packed(f.m_data, tex, err))
			{
				f.m_name = base + ".dds";
				files.push_back(f);
			}
			if (write_ktx1_from_packed(f.m_data, tex, err))
			{
				f.m_name = base + ".ktx";
				files.push_back(f);
				uint8_vec be;
				if (ktx1_to_big_endian(f.m_data, be, err))
				{
					reader_test_file b = f;
					b.m_name = base + "_be.ktx";
					b.m_data.swap(be);
					files.push_back(b);
				}
			}
			for (uint32_t z = 0; z < 2; z++)
			{
				ktx2_write_params kp;
				kp.m_zstd = (z == 1);
#if !BASISD_SUPPORT_KTX2_ZSTD
				if (kp.m_zstd)
					continue;
#endif
				if (ktx2_supports_format(fmt) && write_ktx2_from_packed(f.m_data, tex, kp, err))
				{
					f.m_name = base + (z ? "_zstd.ktx2" : ".ktx2");
					files.push_back(f);
					uint8_vec zl;
					if (!z && ktx2_to_zlib(f.m_data, zl))
					{
						reader_test_file zf = f;
						zf.m_name = base + "_zlib.ktx2";
						zf.m_data.swap(zl);
						files.push_back(zf);
					}
				}
			}
			for (uint32_t be = 0; be < 2; be++)
			{
				if (make_pvr(tex, be != 0, f.m_data))
				{
					f.m_name = base + (be ? "_be.pvr" : ".pvr");
					files.push_back(f);
				}
			}
			if (dds_output_format_is_astc(fmt))
			{
				// .astc: one file per image; one per texture is enough here (the last image).
				const uint32_t layer = tex.m_layers - 1, face = tex.m_faces - 1, level = tex.m_levels - 1;
				uint32_t bw = 0, bh = 0;
				dds_output_format_block_dims(fmt, bw, bh);
				const uint32_t lw = tex.get_level_width(level), lh = tex.get_level_height(level);
				reader_test_file a;
				a.m_tex_index = ti;
				a.m_astc_single = true;
				a.m_layer = layer;
				a.m_face = face;
				a.m_level = level;
				const uint8_t hdr[16] = { 0x13, 0xAB, 0xA1, 0x5C, (uint8_t)bw, (uint8_t)bh, 1, (uint8_t)lw, (uint8_t)(lw >> 8), (uint8_t)(lw >> 16),
					(uint8_t)lh, (uint8_t)(lh >> 8), (uint8_t)(lh >> 16), 1, 0, 0 };
				a.m_data.append(hdr, 16);
				a.m_data.append(tex.m_subresources[tex.get_index(layer, face, level)]);
				a.m_name = base + ".astc";
				files.push_back(a);
			}
		}
	}
}

void test_readers(basisu::rand& rng)
{
	test_begin_group("readers vs basisu_pack writers");

	basisu::vector<packed_texture> texs;
	basisu::vector<reader_test_file> files;
	build_reader_corpus(rng, texs, files);

	uint32_t counts[8] = { 0 }, images = 0;
	for (const reader_test_file& f : files)
	{
		const packed_texture& tex = texs[f.m_tex_index];
		texture_file_reader r;
		texture_file_params params;
		std::string err;
		if (!r.init(f.m_data.data(), f.m_data.size(), params, err))
		{
			check(false, "%s: init failed: %s", f.m_name.c_str(), err.c_str());
			continue;
		}
		const texture_file_info& info = r.get_info();
		counts[(uint32_t)info.m_container]++;

		// Structure.
		if (f.m_astc_single)
			check((info.m_width == tex.get_level_width(f.m_level)) && (info.m_height == tex.get_level_height(f.m_level)) && (info.m_levels == 1), "%s: structure", f.m_name.c_str());
		else
		{
			check((info.m_width == tex.m_width) && (info.m_height == tex.m_height) && (info.m_levels == tex.m_levels) && (info.m_layers == tex.m_layers) &&
				(info.m_faces == tex.m_faces), "%s: structure %ux%u l%u a%u f%u", f.m_name.c_str(), info.m_width, info.m_height, info.m_levels, info.m_layers, info.m_faces);
			// The writers label sRGB only when the texture is sRGB (and the container has the variant).
			check(!info.m_srgb || tex.m_srgb || info.m_srgb_is_guess, "%s: sRGB label without an sRGB texture", f.m_name.c_str());
		}
		check(!r.get_warnings().size(), "%s: unexpected warning: %s", f.m_name.c_str(), r.get_warnings().size() ? r.get_warnings()[0].c_str() : "");

		for (uint32_t i = 0; i < r.get_num_images(); i++)
		{
			const texture_file_image im = r.get_image(i);
			unpacked_image img;
			if (!reader_decode_image(r, i, img, err))
			{
				check(false, "%s image %u: %s", f.m_name.c_str(), i, err.c_str());
				continue;
			}
			const uint32_t layer = f.m_astc_single ? f.m_layer : im.m_layer, face = f.m_astc_single ? f.m_face : im.m_face, level = f.m_astc_single ? f.m_level : im.m_level;
			const uint32_t bad = compare_with_packed(img, tex, layer, face, level, info.m_srgb, err);
			check(!bad && !img.m_num_invalid_blocks, "%s layer %u face %u level %u: %u values differ from unpack_packed_subresource(), %u invalid blocks %s", f.m_name.c_str(),
				layer, face, level, bad, img.m_num_invalid_blocks, err.c_str());
			images++;
		}

		// Truncation at every structure boundary and at a few random points: init fails, or succeeds and every image still decodes.
		basisu::vector<uint64_t> cuts;
		for (const texture_file_struct_note& n : r.get_structure())
		{
			cuts.push_back(n.m_offset);
			cuts.push_back(n.m_offset + n.m_size - 1);
		}
		for (uint32_t k = 0; k < 4; k++)
			cuts.push_back(rng.urand32() % f.m_data.size());
		for (uint64_t cut : cuts)
		{
			if (cut >= f.m_data.size())
				continue;
			texture_file_reader t;
			if (t.init(f.m_data.data(), (size_t)cut, params, err))
			{
				bool ok = true;
				for (uint32_t i = 0; ok && (i < t.get_num_images()); i++)
				{
					unpacked_image img;
					ok = reader_decode_image(t, i, img, err);
				}
				check(ok, "%s cut at %llu: init succeeded but an image failed: %s", f.m_name.c_str(), (unsigned long long)cut, err.c_str());
			}
		}
	}

	char note[160];
	snprintf(note, sizeof(note), "(%u files: DDS %u, KTX1 %u, KTX2 %u, .astc %u, PVR %u; %u images)", files.size_u32(), counts[(int)texture_container::cDDS],
		counts[(int)texture_container::cKTX1], counts[(int)texture_container::cKTX2], counts[(int)texture_container::cASTC], counts[(int)texture_container::cPVR], images);
	test_end_group(note);
}

// In-memory files for the reader hardening tests (and the -reader_fuzz key/value mutation mode).
void append_le32(uint8_vec& v, uint32_t x)
{
	for (uint32_t i = 0; i < 4; i++)
		v.push_back((uint8_t)(x >> (8 * i)));
}

// One KTX1/KTX2 key/value entry: keyAndValueByteSize, key, NUL, value, padding to 4.
void append_kv(uint8_vec& kvd, const std::string& key, const std::string& value)
{
	append_le32(kvd, (uint32_t)(key.size() + 1 + value.size()));
	kvd.append((const uint8_t*)key.c_str(), key.size() + 1);
	kvd.append((const uint8_t*)value.data(), value.size());
	while (kvd.size() & 3)
		kvd.push_back(0);
}

// The reviewer's KVD shapes (U2a review B1): n entries, all with key "k" (same) or keys "k0", "k1", ... (distinct), no values.
uint8_vec make_kvd(uint32_t n, bool same)
{
	uint8_vec kvd;
	for (uint32_t i = 0; i < n; i++)
		append_kv(kvd, same ? std::string("k") : string_format("k%u", i), "");
	return kvd;
}

// A 1x1 RGBA8 KTX1 with the given key/value data (glType, glFormat and glInternalFormat overridable, data = imageSize + pixel bytes).
uint8_vec make_ktx1(const uint8_vec& kvd, uint32_t gl_type, uint32_t gl_format, uint32_t gl_internal, uint32_t w,
	uint32_t h, const uint8_vec* pData)
{
	static const uint8_t s_id[12] = { 0xAB, 0x4B, 0x54, 0x58, 0x20, 0x31, 0x31, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A };
	uint8_vec f;
	f.append(s_id, 12);
	const uint32_t hdr[13] = { 0x04030201, gl_type, 1, gl_format, gl_internal, gl_format, w, h, 0, 0, 1, 1, kvd.size_u32() };
	for (uint32_t v : hdr)
		append_le32(f, v);
	f.append(kvd);
	const uint8_vec px = pData ? *pData : uint8_vec{ 0x10, 0x20, 0x30, 0x40 };
	append_le32(f, px.size_u32());
	f.append(px);
	while (f.size() & 3)
		f.push_back(0);
	return f;
}

// A 1x1 R8G8B8A8_UNORM KTX2: header, level index, DFD (a basic block, padded to dfd_len), the key/value data, one level.
uint8_vec make_ktx2(const uint8_vec& kvd, uint32_t level_count, uint32_t dfd_len)
{
	static const uint8_t s_id[12] = { 0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32, 0x30, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A };
	// One level index entry whatever levelCount says (a huge levelCount must be rejected before the index is read).
	const uint32_t dfd_ofs = 80 + 24, kvd_ofs = dfd_ofs + dfd_len;
	const uint32_t data_ofs = (kvd_ofs + kvd.size_u32() + 3) & ~3u;
	uint8_vec f;
	f.append(s_id, 12);
	const uint32_t hdr[11] = { 37, 1, 1, 1, 0, 0, 1, level_count, 0, dfd_ofs, dfd_len };
	for (uint32_t v : hdr)
		append_le32(f, v);
	append_le32(f, kvd.size() ? kvd_ofs : 0);
	append_le32(f, kvd.size_u32());
	for (uint32_t i = 0; i < 4; i++)
		append_le32(f, 0);		// sgd offset/length (u64)
	const uint32_t index[6] = { data_ofs, 0, 4, 0, 4, 0 };
	for (uint32_t v : index)
		append_le32(f, v);
	// DFD: dfdTotalSize, then the basic block: vendor/type 0, version 2 + blockSize 24, RGBSDA / BT709 / linear, 1x1 texels, bytesPlane0 4.
	append_le32(f, dfd_len);
	const uint32_t dfd[6] = { 0, 2u | (24u << 16), 1u | (1u << 8) | (1u << 16), 0, 4, 0 };
	for (uint32_t v : dfd)
		append_le32(f, v);
	// A longer DFD: the rest is filled with whole (vendor 1, empty) descriptor blocks, each at most 65532 bytes, when it can be (a multiple of 4, at
	// least 8 bytes: KTX 2.0 section 3.10.5), else zeros (a malformed DFD).
	if ((dfd_len > 28) && (((dfd_len - 28) % 4) == 0) && ((dfd_len - 28) >= 8))
	{
		uint32_t rem = dfd_len - 28;
		while (rem)
		{
			uint32_t size = minimum<uint32_t>(rem, 65532);
			if ((rem - size) && ((rem - size) < 8))
				size -= 8;
			append_le32(f, 1);					// vendorId 1, descriptorType 0
			append_le32(f, size << 16);			// versionNumber 0, descriptorBlockSize
			f.resize(f.size() + size - 8);
			rem -= size;
		}
	}
	f.resize(kvd_ofs);
	f.append(kvd);
	f.resize(data_ofs);
	const uint8_t px[4] = { 0x10, 0x20, 0x30, 0x40 };
	f.append(px, 4);
	return f;
}

// An RGBA8 PVR v3 (faces faces of 1x1, face i filled with i) with the given metadata records.
uint8_vec make_pvr_meta(const uint8_vec& meta, uint32_t faces)
{
	uint8_vec f;
	const uint32_t hdr[13] = { 0x03525650, 0, 0x61626772, 0x08080808, 0, 0, 1, 1, 1, 1, faces, 1, meta.size_u32() };
	for (uint32_t v : hdr)
		append_le32(f, v);
	f.append(meta);
	for (uint32_t i = 0; i < faces; i++)
		for (uint32_t c = 0; c < 4; c++)
			f.push_back((uint8_t)i);
	return f;
}

void append_pvr_record(uint8_vec& meta, uint32_t key, const uint8_vec& data)
{
	append_le32(meta, 0x03525650);
	append_le32(meta, key);
	append_le32(meta, data.size_u32());
	meta.append(data);
}

// A DX10 DDS of 1x1 R8_UNORM images, arraySize n (U2a review S1's shape).
uint8_vec make_dds_array(uint32_t n)
{
	uint8_vec f;
	append_le32(f, 0x20534444);
	const uint32_t h[31] = { 124, 0x1007, 1, 1, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 32, 4, 0x30315844, 0, 0, 0, 0, 0, 0x1000, 0, 0, 0, 0 };
	for (uint32_t v : h)
		append_le32(f, v);
	const uint32_t x[5] = { 61, 3, 0, n, 0 };
	for (uint32_t v : x)
		append_le32(f, v);
	const size_t ofs = f.size();
	f.resize(ofs + n);
	memset(&f[ofs], 0x80, n);
	return f;
}

bool has_warning(const texture_file_reader& r, const char* pText)
{
	for (const std::string& w : r.get_warnings())
		if (strstr(w.c_str(), pText))
			return true;
	return false;
}

// A workaround warning (plan sections 27/30: always printed) containing pText.
bool has_workaround_warning(const texture_file_reader& r, const char* pText)
{
	for (uint32_t i = 0; i < r.get_warnings().size(); i++)
		if (r.is_workaround_warning(i) && strstr(r.get_warnings()[i].c_str(), pText))
			return true;
	return false;
}

// Reader hardening (U2a review B1/S1/S2/S5, plan sections 27 and 28): crafted files parse in linear time with memory bounded by a small
// multiple of the file size, key/value limits and policies, PVR metadata keys, the vendor workarounds.
void test_reader_hardening()
{
	test_begin_group("reader hardening, limits");
	std::string err;
	// Optimized builds: 100 ms. Debug and sanitizer builds (several times slower, and often run on shared machines): 1 s. Both are far below
	// the quadratic behavior these files caught (seconds to minutes).
#if defined(__SANITIZE_ADDRESS__)
	const double budget_ms = 1000.0;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(undefined_behavior_sanitizer)
	const double budget_ms = 1000.0;
#elif defined(NDEBUG)
	const double budget_ms = 100.0;
#else
	const double budget_ms = 1000.0;
#endif
#elif defined(NDEBUG)
	const double budget_ms = 100.0;
#else
	const double budget_ms = 1000.0;
#endif

	// Timing and memory: each file must parse in well under budget_ms and the reader's memory stay within 4x the file size + 64 KB.
	auto timed = [&](const char* pName, const uint8_vec& f, uint32_t max_kv, texture_file_reader& r) -> bool
	{
		texture_file_params params;
		params.m_max_key_value_bytes = max_kv;
		uint8_vec owned(f);		// the reader keeps views into the file: give it a copy that lives as long as it does
		interval_timer tm;
		tm.start();
		const bool ok = r.init(std::move(owned), params, err);
		const double ms = tm.get_elapsed_ms();
		check(ms < budget_ms, "%s: parsing took %.1f ms (budget %.0f ms)", pName, ms, budget_ms);
		check(r.get_memory_used() <= f.size() * 4 + 65536, "%s: reader memory %zu bytes for a %zu byte file", pName, r.get_memory_used(), f.size());
		return ok;
	};

	// The two largest floods: the full file is timed against the same flood at 1/10 the size, parsed in the same process, so the check doesn't
	// depend on the machine's speed or load (a loaded box or RISC-V under Debug+SAN takes seconds). Linear parsing takes about 10x as long,
	// the quadratic behavior these files caught about 100x (measured: 10-25x, cache effects included). Fail above 40x (with a 5 ms floor on the
	// small time, so timer noise on fast builds can't trip it), or above a hard 300 s. Each size is parsed twice and the faster run counts. The
	// group note prints the times.
	std::string scaling_note;
	auto timed_scaling = [&](const char* pName, const uint8_vec& f_small, const uint8_vec& f, uint32_t max_kv, texture_file_reader& r) -> bool
	{
		texture_file_params params;
		params.m_max_key_value_bytes = max_kv;
		auto parse_ms = [&](const uint8_vec& file, texture_file_reader& rr, bool& ok) -> double
		{
			double best = 1e30;
			for (uint32_t k = 0; k < 2; k++)
			{
				uint8_vec owned(file);
				interval_timer tm;
				tm.start();
				ok = rr.init(std::move(owned), params, err);
				best = minimum(best, tm.get_elapsed_ms());
			}
			return best;
		};
		bool ok_small = false, ok = false;
		texture_file_reader small;
		const double t_small = parse_ms(f_small, small, ok_small);
		const double t = parse_ms(f, r, ok);
		check(ok_small && (t <= 40.0 * maximum(t_small, 5.0)) && (t < 300000.0), "%s: parsing took %.1f ms, %.1f ms at 1/10 the size (linear: about 10x; "
			"allowed: 40x, with a 5 ms floor)", pName, t, t_small);
		check(r.get_memory_used() <= f.size() * 4 + 65536, "%s: reader memory %zu bytes for a %zu byte file", pName, r.get_memory_used(), f.size());
		scaling_note += string_format("%s%s %.1f ms (1/10: %.1f ms)", scaling_note.size() ? ", " : "(parse time vs 1/10 the size: ", pName, t, t_small);
		return ok;
	};

	{
		// The reviewer's 64 KB file of 8000 identical keys (27 s and 2.5 GB before the fix): one duplicate warning, the first entry used.
		texture_file_reader r;
		check(timed("KTX1 8000 equal keys", make_ktx1(make_kvd(8000, true)), 0, r), "KTX1 8000 equal keys: %s", err.c_str());
		check(r.get_num_key_values() == 8000, "KTX1 8000 equal keys: %u entries", r.get_num_key_values());
		uint32_t dups = 0;
		for (const std::string& w : r.get_warnings())
			dups += strstr(w.c_str(), "appears 8000 times") ? 1 : 0;
		check((dups == 1) && (r.get_warnings().size() == 1), "KTX1 8000 equal keys: %u duplicate warnings, %u warnings", dups, r.get_warnings().size_u32());
		check(r.find_key_value("k") == 0, "KTX1 equal keys: find_key_value() returns the first");
		check(r.get_structure().size() < 64, "KTX1 equal keys: %u structure notes", r.get_structure().size_u32());
	}
	{
		// The reviewer's 2.4 MB file of 200,000 distinct keys (22 s before): over the default 128 KB limit, so skipped (plan section 28)...
		const uint8_vec f = make_ktx1(make_kvd(200000, false));
		texture_file_reader r;
		check(timed("KTX1 200k distinct keys", f, 0, r), "KTX1 200k distinct keys: %s", err.c_str());
		check(!r.get_num_key_values() && has_warning(r, "over the 131072 byte limit"), "KTX1 200k keys: not skipped by the limit");
		// ...and with the limit raised it's over the entry cap: skipped with a warning, still linear.
		texture_file_reader r2;
		check(timed("KTX1 200k distinct keys, 64 MB limit", f, 64u << 20, r2), "KTX1 200k distinct keys, raised limit: %s", err.c_str());
		check(!r2.get_num_key_values() && has_warning(r2, "key/value entries"), "KTX1 200k keys, raised limit: entry cap not applied");
		// 60,000 distinct keys (720 KB) parsed and sorted for duplicates with the limit raised. KTX1: KTX2 allows at most
		// basist::BASISU_MAX_KEY_VALUE_ENTRIES (4096) entries, checked below.
		texture_file_reader r3;
		check(timed_scaling("KTX1 60k distinct keys", make_ktx1(make_kvd(6000, false)), make_ktx1(make_kvd(60000, false)), 1u << 20, r3),
			"KTX1 60k distinct keys: %s", err.c_str());
		check((r3.get_num_key_values() == 60000) && !r3.get_warnings().size() && (r3.find_key_value("k59999") == 59999), "KTX1 60k distinct keys: %u entries",
			r3.get_num_key_values());
		// KTX2: exactly basist::BASISU_MAX_KEY_VALUE_ENTRIES distinct keys parse (all kept); one more is a malformed file (owner 2026-11-26), with the
		// default byte limit and with the entries not kept (over an 8 byte limit).
		const uint32_t cap = basist::BASISU_MAX_KEY_VALUE_ENTRIES;
		texture_file_reader r4;
		check(timed("KTX2 keys at the entry cap", make_ktx2(make_kvd(cap, false)), 0, r4) && (r4.get_num_key_values() == cap) && !r4.get_warnings().size() &&
			(r4.find_key_value(string_format("k%u", cap - 1).c_str()) == (int)(cap - 1)), "KTX2 %u keys (the entry cap): %s, %u entries", cap, err.c_str(),
			r4.get_num_key_values());
		const std::string cap_err = string_format("KTX2: more than %u key/value entries", cap);
		for (uint32_t max_kv : { 0u, 8u })
		{
			texture_file_reader r5;
			check(!timed("KTX2 keys over the entry cap", make_ktx2(make_kvd(cap + 1, false)), max_kv, r5) && (err.find(cap_err) != std::string::npos),
				"KTX2 %u keys (over the entry cap, byte limit %u): accepted, or the wrong error: %s", cap + 1, max_kv, err.c_str());
		}
	}
	{
		// The limit: exactly at it parsed, one byte over skipped (images still decode), and the override.
		uint8_vec kvd;
		append_kv(kvd, "KTXorientation", std::string("S=r,T=u", 8));
		append_kv(kvd, "pad", std::string(1000, 'x'));
		const uint32_t len = kvd.size_u32();
		texture_file_reader r;
		check(timed("KTX1 KVD at the limit", make_ktx1(kvd), len, r) && (r.get_num_key_values() == 2), "KTX1 KVD at the limit");
		check(r.get_info().m_color.m_orientation == "ru", "KTX1 orientation \"S=r,T=u\" read as \"%s\"", r.get_info().m_color.m_orientation.c_str());
		const int k = r.find_key_value("KTXorientation");
		check((k == 0) && (r.get_key_value(0).m_value_size == 8) && !memcmp(r.get_key_value(0).m_pValue, "S=r,T=u", 8), "KTX1 raw orientation value");
		texture_file_reader r2;
		check(timed("KTX1 KVD over the limit", make_ktx1(kvd), len - 1, r2) && !r2.get_num_key_values() && has_warning(r2, "-max_kvd_bytes") &&
			r2.get_info().m_color.m_orientation.empty(), "KTX1 KVD one byte over the limit: not skipped");
		texture_image_data d;
		check(r2.get_image_data(0, d, err) && (d.m_size == 4) && (d.m_pData[0] == 0x10), "KTX1 skipped KVD: image data %s", err.c_str());
		texture_file_reader r3;
		check(timed("KTX2 KVD under the default limit", make_ktx2(kvd), 0, r3) && (r3.get_num_key_values() == 2) && (r3.get_info().m_color.m_orientation == "ru"),
			"KTX2 KVD under the default limit (either orientation spelling is read)");
	}
	{
		// PVR metadata record flood: 100,000 12-byte records (1.2 MB) parsed with the limit raised, skipped with the default.
		uint8_vec meta, meta_small;
		for (uint32_t i = 0; i < 100000; i++)
		{
			append_pvr_record(meta, 1000 + (i & 7), uint8_vec());
			if (i < 10000)
				append_pvr_record(meta_small, 1000 + (i & 7), uint8_vec());
		}
		const uint8_vec f = make_pvr_meta(meta);
		texture_file_reader r;
		check(timed_scaling("PVR 100k metadata records", make_pvr_meta(meta_small), f, 2u << 20, r), "PVR 100k metadata records: %s", err.c_str());
		check(r.get_metadata().get_count() < 200, "PVR 100k metadata records: %u metadata items", r.get_metadata().get_count());
		const int n = r.get_metadata().find("pvr.numMetaData");
		int64_t num = 0;
		check((n >= 0) && r.get_metadata().get_integer((uint32_t)n, num) && (num == 100000), "PVR records counted: %lld", (long long)num);
		texture_file_reader r2;
		check(timed("PVR 100k metadata records, default limit", f, 0, r2) && has_warning(r2, "over the 131072 byte limit"), "PVR metadata over the limit");
	}
	{
		// KTX2: a huge level count (rejected before anything is allocated), a 2 MB DFD (only the basic block is read).
		texture_file_reader r;
		check(!timed("KTX2 huge levelCount", make_ktx2(uint8_vec(), 0x7FFFFFFF), 0, r), "KTX2 huge levelCount accepted");
		// KTX2 3.7: levelCount above the full mip chain (1x1: 1 level) is an error.
		texture_file_reader r1;
		check(!timed("KTX2 1x1 with 2 levels", make_ktx2(uint8_vec(), 2), 0, r1) && (err.find("more than the full chain (1)") != std::string::npos),
			"KTX2 1x1 with levelCount 2 accepted, or the wrong error: %s", err.c_str());
		texture_file_reader r2;
		check(timed("KTX2 2 MB DFD", make_ktx2(uint8_vec(), 1, 2u << 20), 0, r2), "KTX2 2 MB DFD: %s", err.c_str());
	}
	{
		// KTX 2.0 rules the KTX2 reader enforces as errors (owner 2026-11-26, batch ktx2-init-strict: "We do not accept malformed files"; the same
		// rules as ktx2_transcoder::init()). Each case is make_ktx2()'s valid 1x1 R8G8B8A8_UNORM file (header, 1 level index entry, the 28 byte DFD
		// at 104, no key/value data, the 4-byte level at 132, the file ends there) with one rule broken; the unmodified file is the control.
		const auto wr32 = [](uint8_vec& f, size_t ofs, uint32_t v) { for (uint32_t i = 0; i < 4; i++) f[ofs + i] = (uint8_t)(v >> (i * 8)); };
		const auto wr64 = [&wr32](uint8_vec& f, size_t ofs, uint64_t v) { wr32(f, ofs, (uint32_t)v); wr32(f, ofs + 4, (uint32_t)(v >> 32)); };
		const uint8_vec base = make_ktx2(uint8_vec());
		texture_file_reader r0;
		check((base.size() == 136) && timed("KTX2 strict: control", base, 0, r0) && !r0.get_warnings().size(), "KTX2 strict: the control file: %s", err.c_str());

		// A 1x1 BC1_RGB_UNORM_BLOCK (vkFormat 131) twin: DFD color model BC1A (128), 4x4 texel blocks, bytesPlane0 8, an 8-byte level at 136
		// (after 4 bytes of mipPadding: lcm(8, 4) = 8).
		uint8_vec bc1 = base;
		wr32(bc1, 12, 131);
		wr32(bc1, 104 + 12, 128u | (1u << 8) | (1u << 16));
		wr32(bc1, 104 + 16, 3u | (3u << 8));
		wr32(bc1, 104 + 20, 8);
		bc1.resize(144);
		memset(&bc1[132], 0, 12);
		wr64(bc1, 80, 136);
		wr64(bc1, 88, 8);
		wr64(bc1, 96, 8);
		texture_file_reader r1;
		check(timed("KTX2 strict: BC1 control", bc1, 0, r1), "KTX2 strict: the BC1 control file: %s", err.c_str());

		struct sc { const char* m_pName; uint8_vec m_f; const char* m_pErr; };
		std::vector<sc> cases;
		{
			uint8_vec f = base;
			f.resize(140);
			wr64(f, 88, 8);
			wr64(f, 96, 8);
			cases.push_back({ "padded byteLength", f, "KTX2: level 0 is 8 bytes, it must be exactly 4 (KTX 2.0 section 3.9.7)" });
		}
		{
			uint8_vec f = base;
			wr64(f, 96, 8);
			cases.push_back({ "uncompressedByteLength != byteLength", f, "uncompressedByteLength 8 differs from byteLength 4 without supercompression (KTX 2.0 section 3.9.7)" });
		}
		{
			// A 6-face cubemap level holding 3 faces' data (12 of 24 bytes; byteLength and uncompressedByteLength say 12).
			uint8_vec f = base;
			wr32(f, 36, 6);
			f.resize(144);
			wr64(f, 88, 12);
			wr64(f, 96, 12);
			cases.push_back({ "cubemap level with 3 faces", f, "KTX2: level 0 is 12 bytes, it must be exactly 24 (KTX 2.0 section 3.9.7)" });
		}
		{
			// 4 zero bytes between the level index and the DFD (the DFD at 108, the level moved to 136): KTX 2.0 section 2, the DFD directly follows the
			// level index (Khronos' ktx validate: error-3021).
			uint8_vec f = base;
			const uint8_t z4[4] = { 0, 0, 0, 0 };
			f.insert(104, z4, 4);
			wr32(f, 48, 108);
			wr64(f, 80, 136);
			cases.push_back({ "gap before the DFD", f, "KTX2: the DFD (offset 108) doesn't directly follow the level index, which ends at 104 (KTX 2.0 section 2" });
		}
		{
			uint8_vec f = base;
			wr64(f, 64, 132);
			wr64(f, 72, 4);
			cases.push_back({ "SGD with scheme 0", f, "KTX2: 4 bytes of supercompression global data with supercompressionScheme 0, which has none (KTX 2.0 section 3.9.6" });
		}
		{
			uint8_vec f = base;
			wr64(f, 64, 8);
			cases.push_back({ "SGD offset without a length", f, "KTX2: sgdByteOffset is 8 but sgdByteLength is 0 (KTX 2.0 section 3.9.5" });
		}
		{
			uint8_vec f = base;
			wr64(f, 80, 128);		// inside the DFD (104..132)
			cases.push_back({ "level overlaps the DFD", f, "KTX2: level 0 (offset 128) overlaps the DFD, key/value data or a smaller level" });
		}
		{
			uint8_vec f = base;
			const uint8_t z4[4] = { 0, 0, 0, 0 };
			f.insert(132, z4, 4);
			wr64(f, 80, 136);
			cases.push_back({ "gap before the level", f, "KTX2: 4 unexpected bytes before level 0 (only mipPadding may come before a level" });
		}
		{
			uint8_vec f = base;
			const uint8_t z1[1] = { 0 };
			f.insert(132, z1, 1);
			wr64(f, 80, 133);
			cases.push_back({ "unaligned level", f, "KTX2: level 0 offset 133 isn't a multiple of 4, lcm(texel block size, 4) (KTX 2.0 section 3.13.2)" });
		}
		{
			uint8_vec f = base;
			wr32(f, 16, 4);			// typeSize 4 (R8G8B8A8: 1, the size of one component)
			cases.push_back({ "typeSize 4 for RGBA8", f, "KTX2: typeSize is 4, vkFormat 37 (R8G8B8A8_UNORM) needs 1 (KTX 2.0 section 3.3)" });
			uint8_vec g = bc1;
			wr32(g, 16, 2);			// _BLOCK formats: 1
			cases.push_back({ "typeSize 2 for BC1", g, "KTX2: typeSize is 2, vkFormat 131 (BC1_RGB_UNORM_BLOCK) needs 1 (KTX 2.0 section 3.3)" });
		}
		{
			uint8_vec f = bc1;
			wr32(f, 40, 0);
			cases.push_back({ "levelCount 0 for BC1", f, "KTX2: levelCount is 0 with a block-compressed format (KTX 2.0 section 3.7: not allowed)" });
			uint8_vec g = bc1;
			g[134] = 1;
			cases.push_back({ "non-zero mipPadding", g, "KTX2: level 0's mipPadding isn't 0-filled (KTX 2.0 section 3.13.2)" });
			uint8_vec h = bc1;
			wr64(h, 80, 132);		// the level 4 bytes early: not a multiple of 8
			h.resize(140);
			cases.push_back({ "BC1 level on a 4-byte boundary", h, "KTX2: level 0 offset 132 isn't a multiple of 8, lcm(texel block size, 4) (KTX 2.0 section 3.13.2)" });
		}
		{
			uint8_vec f = base;
			wr32(f, 104 + 20, 0);
			cases.push_back({ "bytesPlane0 0 without supercompression", f, "KTX2: the DFD's bytesPlane0 is 0 in a file without supercompression (KTX 2.0 section 3.10.1" });
		}
		{
			uint8_vec f = base;
			wr32(f, 12, 43);		// R8G8B8A8_SRGB with the DFD's linear transfer function
			cases.push_back({ "sRGB vkFormat, linear DFD", f, "KTX2: sRGB vkFormat 43 with DFD transferFunction 1 (KTX 2.0 section 3.10.1: it must be 2, sRGB)" });
		}
		{
			uint8_vec f = base;
			wr32(f, 36, 6);
			wr32(f, 20, 2);			// 2x1 faces
			cases.push_back({ "non-square cubemap", f, "KTX2: cubemap faces aren't square (2x1; KTX 2.0 section 3.4)" });
		}
		{
			uint8_vec f = base;
			wr32(f, 28, 1);
			cases.push_back({ "pixelDepth 1", f, "KTX2: 3D textures (pixelDepth 1) aren't supported" });
			uint8_vec g = base;
			wr32(g, 36, 3);
			cases.push_back({ "faceCount 3", g, "KTX2: 3 faces (only 1 or 6, a full cubemap, are supported)" });
		}
		{
			uint8_vec f = base;
			wr32(f, 104 + 8, 2u | (40u << 16));		// descriptorBlockSize 40 > the 24 bytes left
			cases.push_back({ "DFD block size", f, "KTX2: the DFD's first block isn't a valid Khronos basic descriptor block" });
		}
		for (const sc& c : cases)
		{
			texture_file_reader r;
			check(!timed(c.m_pName, c.m_f, 0, r) && (err.find(c.m_pErr) != std::string::npos), "KTX2 strict, %s: accepted, or the wrong error: %s", c.m_pName,
				err.c_str());
		}
		// Accepted: bytes after level 0 (owner 2026-11-26: Khronos' ktx validate accepts them), with the trailing-bytes warning; the image reads as before.
		{
			uint8_vec f = base;
			f.resize(140);
			texture_file_reader r;
			check(timed("KTX2 strict: trailing bytes", f, 0, r) && has_warning(r, "4 trailing bytes after the image data"),
				"KTX2 strict, trailing bytes: rejected, or no trailing-bytes warning: %s", err.c_str());
		}

		// KTX2 ZLIB (supercompressionScheme = 3) negative tests:
		// (1) Invalid RFC 1951 symbol 286 payload (73 1C 03 00 wrapped in valid zlib header + Adler-32) in a 1x1 R8_UNORM KTX2 (uncompressedByteLength = 1).
		//     Previously triggered a 3-byte heap-buffer-overflow past the 1-byte level buffer in tinfl_decompress(); must fail cleanly with zero SAN hits.
		// (2) Valid ZLIB KTX2 with a 1-bit flip in the trailing Adler-32 checksum; must be rejected cleanly via TINFL_FLAG_COMPUTE_ADLER32.
		{
			// Control: valid 1x1 R8_UNORM (vkFormat 9, bytesPlane0 1, 1-byte level = 0x41) rewritten with ZLIB supercompression.
			uint8_vec r8_raw = base;
			wr32(r8_raw, 12, 9);			// VK_FORMAT_R8_UNORM
			wr32(r8_raw, 104 + 20, 1);		// DFD bytesPlane0 = 1
			wr64(r8_raw, 88, 1);			// byteLength = 1
			wr64(r8_raw, 96, 1);			// uncompressedByteLength = 1
			r8_raw.resize(133);
			r8_raw[132] = 0x41;				// 'A'

			uint8_vec r8_zlib;
			check(ktx2_to_zlib(r8_raw, r8_zlib), "KTX2 ZLIB R8_UNORM control: ktx2_to_zlib failed");
			{
				texture_file_reader r_ctrl;
				texture_image_data d_ctrl;
				std::string e_ctrl;
				const bool ctrl_ok = timed("KTX2 ZLIB R8 control", r8_zlib, 0, r_ctrl) &&
					r_ctrl.get_image_data(0, d_ctrl, e_ctrl) && (d_ctrl.m_size == 1) && (d_ctrl.m_pData[0] == 0x41);
				check(ctrl_ok, "KTX2 ZLIB R8_UNORM control failed: %s / %s", err.c_str(), e_ctrl.c_str());

				texture_unpacker u_ctrl;
				unpacked_image img_ctrl;
				check(u_ctrl.init(r8_zlib.data(), r8_zlib.size(), unpack_params(), e_ctrl) && u_ctrl.unpack(0, 0, 0, img_ctrl, e_ctrl) &&
					(img_ctrl.m_width == 1) && (img_ctrl.m_height == 1) && (img_ctrl.m_kind == unpacked_kind::cLDR8) && (img_ctrl.m_ldr(0, 0)[0] == 0x41),
					"KTX2 ZLIB R8_UNORM control unpack failed: %s", e_ctrl.c_str());
			}

			// (1) Malformed deflate stream 73 1C 03 00 wrapped in valid zlib header (78 01) + Adler-32 of 'A' (00 42 00 42).
			{
				static const uint8_t s_bad_zlib[10] = { 0x78, 0x01, 0x73, 0x1C, 0x03, 0x00, 0x00, 0x42, 0x00, 0x42 };
				uint8_vec bad_sym = r8_raw;
				wr32(bad_sym, 44, 3);					// supercompressionScheme = 3 (ZLIB)
				bad_sym.resize(132);					// end of DFD; supercompressed levels have no mipPadding
				bad_sym.append(s_bad_zlib, sizeof(s_bad_zlib));
				wr64(bad_sym, 80, 132);					// byteOffset
				wr64(bad_sym, 88, sizeof(s_bad_zlib));	// byteLength
				wr64(bad_sym, 96, 1);					// uncompressedByteLength = 1

				texture_file_reader r_bad;
				texture_image_data d_bad;
				std::string e_bad;
				const bool read_ok = timed("KTX2 ZLIB invalid deflate sym 286", bad_sym, 0, r_bad) &&
					r_bad.get_image_data(0, d_bad, e_bad);
				check(!read_ok && ((err.find("ZLIB decompression failed") != std::string::npos) || (e_bad.find("ZLIB decompression failed") != std::string::npos)),
					"KTX2 ZLIB invalid deflate sym 286: accepted or wrong error (%s / %s)", err.c_str(), e_bad.c_str());

				texture_unpacker u_bad;
				unpacked_image img_bad;
				std::string ue_bad;
				const bool unpack_ok = u_bad.init(bad_sym.data(), bad_sym.size(), unpack_params(), ue_bad) &&
					u_bad.unpack(0, 0, 0, img_bad, ue_bad);
				check(!unpack_ok && (ue_bad.find("ZLIB decompression failed") != std::string::npos),
					"KTX2 ZLIB invalid deflate sym 286: texture_unpacker accepted malformed stream or wrong error (%s)", ue_bad.c_str());
			}

			// (2) Valid ZLIB KTX2 with a 1-bit flip in the trailing Adler-32 checksum (both 1x1 R8_UNORM and 1x1 RGBA8).
			uint8_vec rgba_zlib;
			check(ktx2_to_zlib(base, rgba_zlib), "KTX2 ZLIB RGBA8 control: ktx2_to_zlib failed");
			for (int k = 0; k < 2; k++)
			{
				uint8_vec flipped = (k == 0) ? r8_zlib : rgba_zlib;
				flipped[flipped.size() - 1] ^= 0x01; // flip 1 bit in trailing Adler-32 checksum

				texture_file_reader r_chk;
				texture_image_data d_chk;
				std::string e_chk;
				const bool read_ok = timed((k == 0) ? "KTX2 ZLIB R8 bad Adler-32" : "KTX2 ZLIB RGBA8 bad Adler-32", flipped, 0, r_chk) &&
					r_chk.get_image_data(0, d_chk, e_chk);
				check(!read_ok && ((err.find("ZLIB decompression failed") != std::string::npos) || (e_chk.find("ZLIB decompression failed") != std::string::npos)),
					"KTX2 ZLIB bad Adler-32 (%s): accepted or wrong error (%s / %s)", (k == 0) ? "R8" : "RGBA8", err.c_str(), e_chk.c_str());

				texture_unpacker u_chk;
				unpacked_image img_chk;
				std::string ue_chk;
				const bool unpack_ok = u_chk.init(flipped.data(), flipped.size(), unpack_params(), ue_chk) &&
					u_chk.unpack(0, 0, 0, img_chk, ue_chk);
				check(!unpack_ok && (ue_chk.find("ZLIB decompression failed") != std::string::npos),
					"KTX2 ZLIB bad Adler-32 (%s): texture_unpacker accepted corrupt Adler-32 or wrong error (%s)", (k == 0) ? "R8" : "RGBA8", ue_chk.c_str());
			}

			// (3)-(6) Additional KTX2 ZLIB negative vectors: CINFO = 8 header, truncated ZLIB stream,
			// wrong uncompressedByteLength (both too-large and too-small payload), and raw non-ZLIB payload.
			auto check_ktx2_zlib_reject = [&](const char* pLabel, const uint8_vec& ktx2_bytes) {
				texture_file_reader r_neg;
				texture_image_data d_neg;
				std::string e_neg;
				const bool read_ok = timed(pLabel, ktx2_bytes, 0, r_neg) && r_neg.get_image_data(0, d_neg, e_neg);
				check(!read_ok && ((err.find("ZLIB decompression failed") != std::string::npos) || (e_neg.find("ZLIB decompression failed") != std::string::npos)),
					"%s: reader accepted or wrong error (%s / %s)", pLabel, err.c_str(), e_neg.c_str());

				texture_unpacker u_neg;
				unpacked_image img_neg;
				std::string ue_neg;
				const bool unpack_ok = u_neg.init(ktx2_bytes.data(), ktx2_bytes.size(), unpack_params(), ue_neg) &&
					u_neg.unpack(0, 0, 0, img_neg, ue_neg);
				check(!unpack_ok && (ue_neg.find("ZLIB decompression failed") != std::string::npos),
					"%s: texture_unpacker accepted or wrong error (%s)", pLabel, ue_neg.c_str());
			};

			uint64_t r8_z_ofs = 0, r8_z_len = 0, rgba_z_ofs = 0, rgba_z_len = 0;
			memcpy(&r8_z_ofs, &r8_zlib[80], 8);
			memcpy(&r8_z_len, &r8_zlib[88], 8);
			memcpy(&rgba_z_ofs, &rgba_zlib[80], 8);
			memcpy(&rgba_z_len, &rgba_zlib[88], 8);

			// (3) CINFO = 8 header (0x88, 0x1C has valid FCHECK: (0x88*256 + 0x1C) % 31 == 0, FDICT = 0, CM = 8).
			{
				uint8_vec cinfo8 = r8_zlib;
				cinfo8[(size_t)r8_z_ofs + 0] = 0x88U;
				cinfo8[(size_t)r8_z_ofs + 1] = 0x1CU;
				check_ktx2_zlib_reject("KTX2 ZLIB CINFO=8 header", cinfo8);
			}

			// (4) Truncated ZLIB stream (drop trailing 3 bytes of the ZLIB payload).
			{
				uint8_vec trunc_z = r8_zlib;
				const uint64_t new_len = (r8_z_len > 3) ? (r8_z_len - 3) : 1;
				trunc_z.resize((size_t)(r8_z_ofs + new_len));
				wr64(trunc_z, 88, new_len);
				check_ktx2_zlib_reject("KTX2 ZLIB truncated stream", trunc_z);
			}

			// (5a) Wrong uncompressedByteLength: 1-byte ZLIB payload placed in a 1x1 RGBA8 KTX2 expecting 4 bytes.
			{
				uint8_vec short_payload = base;
				wr32(short_payload, 44, 3); // supercompressionScheme = 3 (ZLIB)
				short_payload.resize(132);
				short_payload.append(r8_zlib.data() + (size_t)r8_z_ofs, (size_t)r8_z_len);
				wr64(short_payload, 80, 132);
				wr64(short_payload, 88, r8_z_len);
				wr64(short_payload, 96, 4); // uncompressedByteLength = 4 (RGBA8), payload decompresses to 1
				check_ktx2_zlib_reject("KTX2 ZLIB wrong uncompressedByteLength (short payload)", short_payload);
			}

			// (5b) Wrong uncompressedByteLength: 4-byte ZLIB payload placed in a 1x1 R8_UNORM KTX2 expecting 1 byte.
			{
				uint8_vec long_payload = r8_raw;
				wr32(long_payload, 44, 3); // supercompressionScheme = 3 (ZLIB)
				long_payload.resize(132);
				long_payload.append(rgba_zlib.data() + (size_t)rgba_z_ofs, (size_t)rgba_z_len);
				wr64(long_payload, 80, 132);
				wr64(long_payload, 88, rgba_z_len);
				wr64(long_payload, 96, 1); // uncompressedByteLength = 1 (R8), payload decompresses to 4
				check_ktx2_zlib_reject("KTX2 ZLIB wrong uncompressedByteLength (long payload)", long_payload);
			}

			// (6) Raw non-ZLIB payload (raw deflate stream for 'A' without a zlib header).
			{
				static const uint8_t s_raw_deflate_a[3] = { 0x73, 0x04, 0x00 };
				uint8_vec raw_no_zlib = r8_raw;
				wr32(raw_no_zlib, 44, 3); // supercompressionScheme = 3 (ZLIB)
				raw_no_zlib.resize(132);
				raw_no_zlib.append(s_raw_deflate_a, sizeof(s_raw_deflate_a));
				wr64(raw_no_zlib, 80, 132);
				wr64(raw_no_zlib, 88, sizeof(s_raw_deflate_a));
				wr64(raw_no_zlib, 96, 1);
				check_ktx2_zlib_reject("KTX2 ZLIB raw non-ZLIB payload", raw_no_zlib);
			}
		}
	}
	{
		// KTX2 key/value data (owner 2026-11-15, like ktx2_transcoder::read_key_values()): stray bytes after the last entry and its padding, a
		// lone 4 byte length, a missing final padding, a 1-byte entry and a duplicate key are errors, also over the -max_kvd_bytes limit and the
		// entry cap, where the entries aren't kept. (KTX1 keeps them as warnings: the 8000 equal keys above.)
		uint8_vec good;
		append_kv(good, "KTXwriter", "abc");		// 13 bytes + 3 padding
		append_kv(good, "kk", "x");					// 4 bytes: ends exactly at the KVD end
		texture_file_reader r0;
		check(timed("KTX2 valid KVD", make_ktx2(good), 0, r0) && (r0.get_num_key_values() == 2) && !r0.get_warnings().size(), "KTX2 valid KVD: %s",
			err.c_str());
		struct bad_kvd { const char* m_pName; uint8_vec m_kvd; const char* m_pErr; uint32_t m_max_kv; };
		basisu::vector<bad_kvd> bads;
		for (uint32_t n = 1; n <= 3; n++)
		{
			uint8_vec k(good);
			for (uint32_t i = 0; i < n; i++)
				k.push_back(0);
			bads.push_back({ "KTX2 KVD stray bytes", k, (n == 1) ? "KTX2: 1 stray byte at the end" : ((n == 2) ? "KTX2: 2 stray bytes" : "KTX2: 3 stray bytes"), 0 });
		}
		for (uint32_t len : { 0u, 8u, 0xFFFFFFFFu })
		{
			uint8_vec k(good);
			append_le32(k, len);
			bads.push_back({ "KTX2 KVD lone length", k, "KTX2: 4 stray bytes at the end", 0 });
		}
		{
			// keyAndValueByteLength 1: only the NUL (an empty key, no value), alone or before a valid entry.
			uint8_vec k;
			append_le32(k, 1);
			k.push_back(0);
			while (k.size() & 3)
				k.push_back(0);
			bads.push_back({ "KTX2 KVD 1-byte entry", k, "is 1 byte (an empty key and no value)", 0 });
			append_kv(k, "KTXwriter", "abc");
			bads.push_back({ "KTX2 KVD 1-byte entry, then a valid one", k, "is 1 byte (an empty key and no value)", 0 });
		}
		{
			uint8_vec k;
			append_le32(k, 13);
			k.append((const uint8_t*)"KTXwriter\0abc", 13);	// no padding after the last (only) entry
			bads.push_back({ "KTX2 KVD no final padding", k, "isn't padded", 0 });
			// KTX2 section 3.11.3: valuePadding "Contains between 0 and 3 bytes of value 0x00". good's first entry ("KTXwriter\0abc", 13 bytes) is
			// padded by KVD bytes 17-19 (file offsets 149-151: the KVD starts at 132).
			for (uint32_t i = 17; i < 20; i++)
			{
				uint8_vec k2(good);
				k2[i] = (uint8_t)(0x10 + i);
				static const char* const s_pad_errs[3] = { "has a non-zero padding byte (0x21 at offset 149)", "has a non-zero padding byte (0x22 at offset 150)",
					"has a non-zero padding byte (0x23 at offset 151)" };
				bads.push_back({ "KTX2 KVD non-zero padding", k2, s_pad_errs[i - 17], 0 });
			}
			// The LAST entry's padding: last_padded's "kk\0xy" (5 bytes, KVD bytes 24-28) is padded by KVD bytes 29-31 (file offsets 161-163).
			// Its zero-padded form opens (the control after this list).
			for (uint32_t i = 29; i < 32; i++)
			{
				uint8_vec k4;
				append_kv(k4, "KTXwriter", "abc");
				append_kv(k4, "kk", "xy");
				k4[i] = 0x5A;
				static const char* const s_last_errs[3] = { "has a non-zero padding byte (0x5A at offset 161)", "has a non-zero padding byte (0x5A at offset 162)",
					"has a non-zero padding byte (0x5A at offset 163)" };
				bads.push_back({ "KTX2 KVD non-zero padding after the last entry", k4, s_last_errs[i - 29], 0 });
			}
			// The same over the -max_kvd_bytes limit (entries not kept, still checked).
			uint8_vec k3(good);
			k3[19] = 0xFF;
			bads.push_back({ "KTX2 KVD over the limit, non-zero padding", k3, "has a non-zero padding byte (0xFF at offset 151)", 8 });
		}
		{
			uint8_vec k;
			append_kv(k, "a", "1");
			append_kv(k, "b", "2");
			append_kv(k, "a", "3");
			bads.push_back({ "KTX2 KVD duplicate key", k, "appears 2 times", 0 });
		}
		{
			uint8_vec k;
			append_kv(k, "", "x");
			append_kv(k, "", "y");
			bads.push_back({ "KTX2 KVD two empty keys", k, "has an empty key", 0 });		// rejected for the empty key, before the duplicate check
			// KTX2 section 3.11.1: a key is at least 1 byte, so an empty key with a value is malformed, alone or after a valid entry.
			uint8_vec e1, e2;
			append_kv(e1, "", "x");
			bads.push_back({ "KTX2 KVD empty key with a value", e1, "KTX2: the key/value entry at offset 132 has an empty key", 0 });
			append_kv(e2, "KTXwriter", "abc");
			append_kv(e2, "", "xyz");
			bads.push_back({ "KTX2 KVD empty key after a valid entry", e2, "has an empty key", 0 });
			uint8_vec k2;
			append_kv(k2, std::string("a\0x", 3), "1");		// key "a": a key ends at its first NUL
			append_kv(k2, std::string("a\0y", 3), "2");
			bads.push_back({ "KTX2 KVD keys equal up to an embedded NUL", k2, "key \"a\" appears 2 times", 0 });
		}
		{
			// Over the -max_kvd_bytes limit (8 bytes here): the entries aren't kept, but the key/value data is still checked.
			uint8_vec k(good);
			k.push_back(0);
			bads.push_back({ "KTX2 KVD over the limit, stray byte", k, "KTX2: 1 stray byte at the end", 8 });
			uint8_vec k2(good);
			append_kv(k2, "kk", "y");
			bads.push_back({ "KTX2 KVD over the limit, duplicate key", k2, "key \"kk\" appears 2 times", 8 });
			uint8_vec k3(good);
			append_le32(k3, 1);
			k3.push_back(0);
			while (k3.size() & 3)
				k3.push_back(0);
			bads.push_back({ "KTX2 KVD over the limit, 1-byte entry", k3, "is 1 byte", 8 });
			// Over the KTX2 entry cap (basist::BASISU_MAX_KEY_VALUE_ENTRIES; the limit raised to 64 MB): the cap error comes first, at the
			// entry after the cap, before the later duplicate or stray bytes are reached.
			static_assert(basist::BASISU_MAX_KEY_VALUE_ENTRIES == 4096, "update the expected error text below");
			uint8_vec k4(make_kvd(basist::BASISU_MAX_KEY_VALUE_ENTRIES + 1, false));
			append_kv(k4, "k5", "again");
			bads.push_back({ "KTX2 KVD over the entry cap, duplicate key", k4, "KTX2: more than 4096 key/value entries", 64u << 20 });
			uint8_vec k5(make_kvd(basist::BASISU_MAX_KEY_VALUE_ENTRIES + 1, false));
			k5.push_back(0);
			k5.push_back(0);
			bads.push_back({ "KTX2 KVD over the entry cap, stray bytes", k5, "KTX2: more than 4096 key/value entries", 64u << 20 });
		}
		for (const bad_kvd& b : bads)
		{
			texture_file_reader r;
			check(!timed(b.m_pName, make_ktx2(b.m_kvd), b.m_max_kv, r) && (err.find(b.m_pErr) != std::string::npos), "%s (%u bytes): accepted, or the wrong "
				"error: %s", b.m_pName, b.m_kvd.size_u32(), err.c_str());
		}
		// Control for the last entry's padding: zero-padded, it opens.
		{
			uint8_vec last_padded;
			append_kv(last_padded, "KTXwriter", "abc");
			append_kv(last_padded, "kk", "xy");
			texture_file_reader rl;
			check(timed("KTX2 KVD zero padding after the last entry", make_ktx2(last_padded), 0, rl) && (rl.get_num_key_values() == 2),
				"KTX2 KVD zero padding after the last entry: %s", err.c_str());
		}
		// Controls for the limits: the same valid key/value data opens with a warning, its entries not kept.
		texture_file_reader r1;
		check(timed("KTX2 valid KVD over the limit", make_ktx2(good), 8, r1) && !r1.get_num_key_values() && has_warning(r1, "checked for errors, but not kept"),
			"KTX2 valid KVD over the limit: %s", err.c_str());
		// KTX1 (no KTX2-style cap): over the reader's 65536-entry cap the key/value data is skipped with a warning.
		texture_file_reader r2;
		check(timed("KTX1 valid KVD over the entry cap", make_ktx1(make_kvd(65537, false)), 64u << 20, r2) && !r2.get_num_key_values() &&
			has_warning(r2, "more than 65536 key/value entries"), "KTX1 valid KVD over the entry cap: %s", err.c_str());
		// Over the entry cap the entries aren't listed either: no per-entry structure notes (the first 32 were listed before the cap was hit).
		bool entry_notes = false;
		for (const texture_file_struct_note& sn : r2.get_structure())
			entry_notes = entry_notes || (sn.m_what.find("key/value \"") != std::string::npos) || (sn.m_what.find("key/value entries") != std::string::npos);
		check(r2.is_valid() && !entry_notes, "KTX1 valid KVD over the entry cap: per-entry notes listed");

		// kvdByteOffset/kvdByteLength (like ktx2_transcoder::read_key_values()): length 0 needs offset 0, and the data can't start inside the
		// 80 byte header. make_ktx2() puts the KVD offset at byte 56 and its length at byte 60 (the valid KVD is at 104 + 28 = 132).
		const auto patch_kvd = [](uint8_vec f, uint32_t kvd_ofs, uint32_t kvd_len)
		{
			for (uint32_t i = 0; i < 4; i++)
			{
				f[56 + i] = (uint8_t)(kvd_ofs >> (i * 8));
				f[60 + i] = (uint8_t)(kvd_len >> (i * 8));
			}
			return f;
		};
		struct bad_ofs { const char* m_pName; uint8_vec m_file; const char* m_pErr; };
		const uint8_vec no_kvd(make_ktx2(uint8_vec())), with_kvd(make_ktx2(good));
		const uint32_t good_len = good.size_u32();
		const bad_ofs bad_ofss[] =
		{
			{ "KTX2 KVD length 0, offset kept", patch_kvd(no_kvd, 132, 0), "kvdByteOffset is 132 but kvdByteLength is 0" },
			{ "KTX2 KVD length 0, offset 1", patch_kvd(no_kvd, 1, 0), "kvdByteOffset is 1 but kvdByteLength is 0" },
			{ "KTX2 KVD length 0, offset past the file", patch_kvd(no_kvd, 0xFFFFFFFFu, 0), "but kvdByteLength is 0" },
			// (These two also break section 3.10.4, which the DFD check finds first, as ktx2_transcoder::init() does.)
			{ "KTX2 KVD offset 0", patch_kvd(with_kvd, 0, good_len), "dfdTotalSize is 28, but kvdByteOffset - dfdByteOffset is 4294967192" },
			{ "KTX2 KVD offset 79", patch_kvd(with_kvd, 79, good_len), "dfdTotalSize is 28, but kvdByteOffset - dfdByteOffset is 4294967271" },
		};
		for (const bad_ofs& b : bad_ofss)
		{
			texture_file_reader r;
			check(!timed(b.m_pName, b.m_file, 0, r) && (err.find(b.m_pErr) != std::string::npos), "%s: accepted, or the wrong error: %s", b.m_pName,
				err.c_str());
		}
		// Controls: offset 0 with length 0 (no key/value data), and the valid KVD at its own offset (132, past the header).
		texture_file_reader r3, r4;
		check(timed("KTX2 no KVD, offset 0", patch_kvd(no_kvd, 0, 0), 0, r3) && !r3.get_num_key_values() && !r3.get_warnings().size(),
			"KTX2 no KVD, offset 0: %s", err.c_str());
		check(timed("KTX2 valid KVD at offset 132", patch_kvd(with_kvd, 132, good_len), 0, r4) && (r4.get_num_key_values() == 2),
			"KTX2 valid KVD at offset 132: %s", err.c_str());

		// Key/value data with entries at an unaligned offset is malformed: valuePadding goes to a FILE offset that's a multiple of 4 (KTX2 section
		// 3.11.3), and kvdByteLength must also equal the sum of 4 + keyAndValueByteLength rounded up to 4 (section 3.11); with the first entry at an
		// unaligned offset the two paddings differ, so one of them fails (section 3.10.5's 4-byte DFD blocks normally keep the KVD aligned). No
		// alignment rule of its own. A 29 byte DFD puts the KVD at file offset 133. One entry "KTXwriter\0abc" (13 bytes) ends at 150:
		// file-relative padding is 2 bytes (to 152, breaking the formula: 4 + 16 = 20, not 19), KVD-relative padding 3 (to 153, which leaves 1
		// stray byte by file-relative padding). (The reviewer's bc1_unaligned_filepad/_kvdpad.)
		uint8_vec filepad, kvdpad;
		append_le32(filepad, 13);
		filepad.append((const uint8_t*)"KTXwriter\0abc", 13);
		kvdpad = filepad;
		filepad.resize(filepad.size() + 2);
		kvdpad.resize(kvdpad.size() + 3);
		// A 29 byte DFD can't be whole descriptor blocks (KTX 2.0 section 3.10.5: their sizes are multiples of 4), so the DFD check rejects these files
		// first (the key/value data right after a valid DFD is always 4-byte aligned).
		texture_file_reader r5, r6;
		check(!timed("KTX2 unaligned KVD, file-relative padding", make_ktx2(filepad, 1, 29), 0, r5) &&
			(err.find("KTX2: the DFD's descriptor blocks don't fill dfdTotalSize (29 bytes) exactly") != std::string::npos),
			"KTX2 unaligned KVD, file-relative padding: accepted, or the wrong error: %s", err.c_str());
		check(!timed("KTX2 unaligned KVD, KVD-relative padding", make_ktx2(kvdpad, 1, 29), 0, r6) &&
			(err.find("KTX2: the DFD's descriptor blocks don't fill dfdTotalSize (29 bytes) exactly") != std::string::npos),
			"KTX2 unaligned KVD, KVD-relative padding: accepted, or the wrong error: %s", err.c_str());
		// File-relative padding missing at the end (the 2 bytes cut to 1).
		uint8_vec short_pad(filepad);
		short_pad.pop_back();
		texture_file_reader r7;
		check(!timed("KTX2 unaligned KVD, short padding", make_ktx2(short_pad, 1, 29), 0, r7) &&
			(err.find("KTX2: the DFD's descriptor blocks don't fill dfdTotalSize (29 bytes) exactly") != std::string::npos),
			"KTX2 unaligned KVD, short padding: accepted, or the wrong error: %s", err.c_str());
		// The same three files as Basis Universal textures (vkFormat 0): that route checks the DFD's sizes (sections 3.9.2, 3.10.4) and the key/value
		// data before handing the file to the transcoder, not the descriptor blocks, so these reach the key/value data's unaligned-offset errors.
		const auto vk0 = [](uint8_vec f)
		{
			for (uint32_t i = 0; i < 4; i++)
				f[12 + i] = 0;
			return f;
		};
		texture_file_reader r5b, r6b, r7b;
		check(!timed("KTX2 Basis texture, unaligned KVD, file-relative padding", vk0(make_ktx2(filepad, 1, 29)), 0, r5b) &&
			(err.find("KTX2: kvdByteLength 19 doesn't match its entries (20 bytes by KTX2 section 3.11): the key/value data starts at offset 133, not a "
			"multiple of 4") != std::string::npos), "KTX2 Basis texture, unaligned KVD, file-relative padding: accepted, or the wrong error: %s", err.c_str());
		check(!timed("KTX2 Basis texture, unaligned KVD, KVD-relative padding", vk0(make_ktx2(kvdpad, 1, 29)), 0, r6b) &&
			(err.find("KTX2: 1 stray byte at the end of the key/value data") != std::string::npos),
			"KTX2 Basis texture, unaligned KVD, KVD-relative padding: accepted, or the wrong error: %s", err.c_str());
		check(!timed("KTX2 Basis texture, unaligned KVD, short padding", vk0(make_ktx2(short_pad, 1, 29)), 0, r7b) &&
			(err.find("isn't padded to a 4-byte file offset") != std::string::npos),
			"KTX2 Basis texture, unaligned KVD, short padding: accepted, or the wrong error: %s", err.c_str());
		// KTX 2.0 section 3.10.5 / KDF: a basic descriptor block is 24 + 16 * samples bytes. A 32 byte DFD whose basic block says 28 bytes fills
		// dfdTotalSize exactly, but isn't a whole number of samples.
		{
			uint8_vec f = make_ktx2(uint8_vec(), 1, 32);
			for (uint32_t i = 0; i < 4; i++)
				f[104 + 8 + i] = (uint8_t)((2u | (28u << 16)) >> (i * 8));
			texture_file_reader r9b;
			check(!timed("KTX2 basic block of 28 bytes", f, 0, r9b) && (err.find("KTX2: the DFD's first block isn't a valid Khronos basic descriptor block") !=
				std::string::npos), "KTX2 basic block of 28 bytes: accepted, or the wrong error: %s", err.c_str());
		}
		// Control: the same entry at an aligned offset (a 36 byte DFD, the basic block plus an 8 byte vendor block: the KVD at 140), padded by 3 bytes
		// either way, opens. (A 32 byte DFD would leave 4 bytes, too few for a descriptor block.)
		uint8_vec aligned;
		append_kv(aligned, "KTXwriter", "abc");
		texture_file_reader r8;
		check(timed("KTX2 aligned KVD after a 36 byte DFD", make_ktx2(aligned, 1, 36), 0, r8) && (r8.get_num_key_values() == 1),
			"KTX2 aligned KVD after a 36 byte DFD: %s", err.c_str());
		texture_file_reader r8b;
		check(!timed("KTX2 32 byte DFD", make_ktx2(aligned, 1, 32), 0, r8b) &&
			(err.find("KTX2: the DFD's descriptor blocks don't fill dfdTotalSize (32 bytes) exactly") != std::string::npos),
			"KTX2 32 byte DFD (4 stray bytes after the basic block): accepted, or the wrong error: %s", err.c_str());

		// KTX2 sections 3.9.2 and 3.10.4: "dfdByteLength must equal dfdTotalSize" (with or without key/value data), and with key/value data
		// dfdTotalSize must also equal kvdByteOffset - dfdByteOffset (as ktx2_transcoder::init() and xuastc-dec check them). make_ktx2() writes
		// dfdTotalSize (the DFD's first word, at file offset 104) and dfdByteLength (header offset 52) as the DFD length, 28.
		const auto patch_dfd = [](uint8_vec f, uint32_t total, uint32_t dfd_len)
		{
			for (uint32_t i = 0; i < 4; i++)
			{
				f[104 + i] = (uint8_t)(total >> (i * 8));
				f[52 + i] = (uint8_t)(dfd_len >> (i * 8));
			}
			return f;
		};
		texture_file_reader r9, r10, r11, r12, r13;
		// dfdTotalSize 32, dfdByteLength 28: malformed, with and without key/value data.
		check(!timed("KTX2 dfdTotalSize != dfdByteLength", patch_dfd(with_kvd, 32, 28), 0, r9) &&
			(err.find("KTX2: dfdTotalSize is 32, but dfdByteLength is 28 (KTX2 sections 3.9.2 and 3.10.4") != std::string::npos),
			"KTX2 dfdTotalSize != dfdByteLength: accepted, or the wrong error: %s", err.c_str());
		check(!timed("KTX2 dfdTotalSize != dfdByteLength, no KVD", patch_dfd(no_kvd, 32, 28), 0, r10) &&
			(err.find("KTX2: dfdTotalSize is 32, but dfdByteLength is 28") != std::string::npos),
			"KTX2 dfdTotalSize != dfdByteLength, no KVD: accepted, or the wrong error: %s", err.c_str());
		// Both 32 (equal), but the key/value data starts 28 bytes after the DFD: section 3.10.4's gap rule fails.
		check(!timed("KTX2 dfdTotalSize != kvdByteOffset - dfdByteOffset", patch_dfd(with_kvd, 32, 32), 0, r11) &&
			(err.find("KTX2: dfdTotalSize is 32, but kvdByteOffset - dfdByteOffset is 28 (KTX2 section 3.10.4") != std::string::npos),
			"KTX2 dfdTotalSize != kvdByteOffset - dfdByteOffset: accepted, or the wrong error: %s", err.c_str());
		// Controls: both 28 (the files as built) open, with and without key/value data. Without key/value data the gap rule isn't checked
		// (kvdByteOffset is 0, section 3.9.3), but both 32 is still malformed: the 4 bytes after the basic block aren't a descriptor block (section 3.10.5).
		check(timed("KTX2 dfdTotalSize == dfdByteLength", patch_dfd(with_kvd, 28, 28), 0, r12) && (r12.get_num_key_values() == 2),
			"KTX2 dfdTotalSize == dfdByteLength: %s", err.c_str());
		check(!timed("KTX2 dfdTotalSize == dfdByteLength 32, no KVD", patch_dfd(no_kvd, 32, 32), 0, r13) &&
			(err.find("KTX2: the DFD's descriptor blocks don't fill dfdTotalSize (32 bytes) exactly") != std::string::npos),
			"KTX2 dfdTotalSize == dfdByteLength 32, no KVD: accepted, or the wrong error: %s", err.c_str());

		// A Basis Universal texture (vkFormat 0, header byte 12) is the transcoder's, but the same DFD size checks run first, so a malformed one
		// gets its specific error (as ktx2_transcoder::init() also rejects it), not "read it with the transcoder".
		const auto basis_vk = [](uint8_vec f)
		{
			for (uint32_t i = 0; i < 4; i++)
				f[12 + i] = 0;
			return f;
		};
		texture_file_reader r14, r15, r16;
		check(!timed("KTX2 Basis texture, dfdTotalSize != dfdByteLength", basis_vk(patch_dfd(with_kvd, 32, 28)), 0, r14) &&
			(err.find("KTX2: dfdTotalSize is 32, but dfdByteLength is 28") != std::string::npos),
			"KTX2 Basis texture, dfdTotalSize != dfdByteLength: the wrong error: %s", err.c_str());
		check(!timed("KTX2 Basis texture, dfdTotalSize != kvdByteOffset - dfdByteOffset", basis_vk(patch_dfd(with_kvd, 32, 32)), 0, r15) &&
			(err.find("KTX2: dfdTotalSize is 32, but kvdByteOffset - dfdByteOffset is 28") != std::string::npos),
			"KTX2 Basis texture, dfdTotalSize != kvdByteOffset - dfdByteOffset: the wrong error: %s", err.c_str());
		// Control: a well-formed one is routed to the transcoder.
		check(!timed("KTX2 Basis texture, valid DFD", basis_vk(with_kvd), 0, r16) && (err.find("read it with the transcoder") != std::string::npos),
			"KTX2 Basis texture, valid DFD: the wrong error: %s", err.c_str());
	}
	{
		// KTX1 keeps its lenient key/value rules: a 1-byte entry (an empty key, no value) is accepted and listed (no warning), 1-3 stray
		// bytes after the last entry are accepted with a warning, and non-zero padding bytes are accepted.
		uint8_vec one;
		append_kv(one, "", "");			// keyAndValueByteSize 1, 3 padding bytes
		append_kv(one, "KTXwriter", "abc");
		texture_file_reader r;
		check(timed("KTX1 1-byte entry", make_ktx1(one), 0, r) && (r.get_num_key_values() == 2) && (r.find_key_value("KTXwriter") == 1),
			"KTX1 1-byte entry: %s", err.c_str());
		for (uint32_t n = 1; n <= 3; n++)
		{
			uint8_vec k;
			append_kv(k, "KTXwriter", "abc");
			for (uint32_t i = 0; i < n; i++)
				k.push_back(0);
			texture_file_reader r2;
			const std::string w = string_format("KTX1: %u stray byte%s at the end of the key/value data", n, (n == 1) ? "" : "s");
			check(timed("KTX1 KVD stray bytes", make_ktx1(k), 0, r2) && (r2.get_num_key_values() == 1) && has_warning(r2, w.c_str()),
				"KTX1 KVD %u stray bytes: rejected, or no warning: %s", n, err.c_str());
		}
		uint8_vec pad;
		append_kv(pad, "KTXwriter", "abc");		// 13 bytes + 3 padding bytes (KVD bytes 17-19)
		pad[18] = 0xEE;
		texture_file_reader r3;
		check(timed("KTX1 KVD non-zero padding", make_ktx1(pad), 0, r3) && (r3.get_num_key_values() == 1), "KTX1 KVD non-zero padding: %s", err.c_str());
	}
	{
		// DDS with 4 million 1x1 array layers (S1: 852 MB of bookkeeping per 16 MB before): per-level storage only.
		const uint8_vec f = make_dds_array(4u << 20);
		texture_file_reader r;
		check(timed("DDS 4M array layers", f, 0, r) && (r.get_num_images() == (4u << 20)), "DDS 4M layers: %s", err.c_str());
		check(r.get_memory_used() < 65536, "DDS 4M layers: %zu bytes of bookkeeping", r.get_memory_used());
		const texture_file_image im = r.get_image((4u << 20) - 1);
		check((im.m_layer == (4u << 20) - 1) && (im.m_offset == 148 + (4u << 20) - 1) && (im.m_size == 1), "DDS last layer at %llu", (unsigned long long)im.m_offset);
#ifdef NDEBUG
		// A bad index is a caller error (asserts in Debug): an empty image / a failure.
		check(!r.get_image(4u << 20).m_size, "get_image() out of range");
		texture_image_data d;
		check(!r.get_image_data(4u << 20, d, err), "get_image_data() out of range");
#endif
	}
	if (scaling_note.size())
		scaling_note += ")";
	test_end_group(scaling_note.c_str());

	test_begin_group("reader metadata, vendor workarounds");
	{
		// PVR cube face order (key 2): honored. File face i holds the face named by letter i; face i's bytes are i.
		uint8_vec meta;
		append_pvr_record(meta, 2, uint8_vec{ 'Z', 'z', 'X', 'x', 'Y', 'y' });
		texture_file_reader r;
		check(timed("PVR face order", make_pvr_meta(meta, 6), 0, r) && has_warning(r, "ZzXxYy"), "PVR face order: %s", err.c_str());
		static const uint8_t s_expect[6] = { 2, 3, 4, 5, 0, 1 };	// +X is file face 2, ...
		for (uint32_t face = 0; r.is_valid() && (face < 6); face++)
		{
			texture_image_data d;
			check(r.get_image_data(0, face, 0, d, err) && (d.m_pData[0] == s_expect[face]), "PVR face order: face %u", face);
		}
		uint8_vec bad;
		append_pvr_record(bad, 2, uint8_vec{ 'X', 'X', 'Y', 'y', 'Z', 'z' });
		texture_file_reader r2;
		check(!timed("PVR bad face order", make_pvr_meta(bad, 6), 0, r2) && strstr(err.c_str(), "face order"), "PVR bad face order: %s", err.c_str());

		// Per-channel types (key 6): mixed rejected, uniform accepted.
		uint8_vec mixed, same;
		uint8_vec types_mixed, types_same;
		const uint32_t tm[4] = { 0, 0, 0, 12 }, ts[4] = { 0, 0, 0, 0 };
		for (uint32_t i = 0; i < 4; i++)
		{
			append_le32(types_mixed, tm[i]);
			append_le32(types_same, ts[i]);
		}
		append_pvr_record(mixed, 6, types_mixed);
		append_pvr_record(same, 6, types_same);
		texture_file_reader r3, r4;
		check(!timed("PVR mixed channel types", make_pvr_meta(mixed), 0, r3) && strstr(err.c_str(), "mixed per-channel types"), "PVR mixed types: %s", err.c_str());
		check(timed("PVR uniform channel types", make_pvr_meta(same), 0, r4), "PVR uniform types: %s", err.c_str());
	}
	{
		// PVRTexTool's KTX1 packed formats with glType UNSIGNED_BYTE: the workaround (packed-size imageSize, too small for the spec reading) reads
		// GL's packed type with a warning; a spec-valid file always reads literally, including 1-pixel-wide ones whose 4-byte-aligned rows are
		// the same size either way (U2a review verification).
		struct packed_case { uint32_t m_format, m_internal, m_w, m_h; uncompressed_format m_literal, m_packed; };
		static const packed_case s_cases[] =
		{
			{ 0x1908, 0x8056, 2, 1, uncompressed_format::cR8G8B8A8_UNORM, uncompressed_format::cR4G4B4A4_PACK16 },
			{ 0x1908, 0x8056, 1, 4, uncompressed_format::cR8G8B8A8_UNORM, uncompressed_format::cR4G4B4A4_PACK16 },
			{ 0x1908, 0x8056, 4, 1, uncompressed_format::cR8G8B8A8_UNORM, uncompressed_format::cR4G4B4A4_PACK16 },
			{ 0x1908, 0x8056, 2, 3, uncompressed_format::cR8G8B8A8_UNORM, uncompressed_format::cR4G4B4A4_PACK16 },
			{ 0x1907, 0x8D62, 1, 4, uncompressed_format::cR8G8B8_UNORM, uncompressed_format::cR5G6B5_PACK16 },
			{ 0x1907, 0x8D62, 4, 1, uncompressed_format::cR8G8B8_UNORM, uncompressed_format::cR5G6B5_PACK16 },
			{ 0x1907, 0x8D62, 2, 3, uncompressed_format::cR8G8B8_UNORM, uncompressed_format::cR5G6B5_PACK16 },
			{ 0x1908, 0x8057, 2, 3, uncompressed_format::cR8G8B8A8_UNORM, uncompressed_format::cR5G5B5A1_PACK16 }
		};
		for (const packed_case& pc : s_cases)
		{
			const uint32_t lit_row = (pc.m_w * get_uncompressed_layout(pc.m_literal).m_bytes_per_pixel + 3) & ~3u, packed_row = (pc.m_w * 2 + 3) & ~3u;
			for (uint32_t packed = 0; packed < 2; packed++)
			{
				if (packed && (lit_row == packed_row))
					continue;	// 1 pixel wide: no packed-only size exists, the file is spec-valid either way
				uint8_vec px((packed ? packed_row : lit_row) * pc.m_h);
				for (uint32_t i = 0; i < px.size(); i++)
					px[i] = (uint8_t)(i * 37 + 11);
				texture_file_reader r;
				const bool ok = timed("KTX1 packed internal format", make_ktx1(uint8_vec(), 0x1401, pc.m_format, pc.m_internal, pc.m_w, pc.m_h, &px), 0, r);
				const bool warned = has_workaround_warning(r, "PVRTexTool");
				check(ok && (r.get_info().m_layout.m_format == (packed ? pc.m_packed : pc.m_literal)) && (warned == (packed != 0)),
					"KTX1 internal 0x%X %ux%u %s data: %s, layout %s, warning %u", pc.m_internal, pc.m_w, pc.m_h, packed ? "packed" : "8-bit", err.c_str(),
					r.get_info().m_layout.m_pName ? r.get_info().m_layout.m_pName : "-", warned);
			}
		}
	}
	{
		// DX9 10:10:10:2 masks: decoded as D3DX/DirectXTex intend (R from the field the B mask names), with a warning; both mask sets.
		for (uint32_t k = 0; k < 2; k++)
		{
			uint8_vec f;
			append_le32(f, 0x20534444);
			const uint32_t rm = k ? 0x3FF00000 : 0x3FF, bm = k ? 0x3FF : 0x3FF00000;
			const uint32_t h[31] = { 124, 0x1007, 1, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 32, 0x41, 0, 32, rm, 0xFFC00, bm, 0xC0000000, 0x1000, 0, 0, 0, 0 };
			for (uint32_t v : h)
				append_le32(f, v);
			append_le32(f, 0xC0000000u | (1023u << (k ? 0 : 20)));		// the B-mask field full, the R-mask field 0
			texture_file_reader r;
			unpacked_image img;
			const bool ok = timed("DDS 10:10:10:2", f, 0, r) && has_workaround_warning(r, "D3DX") && reader_decode_image(r, 0, img, err);
			check(ok && (img.get_pixel_float(0, 0)[0] == 1.0f) && (img.get_pixel_float(0, 0)[2] == 0.0f), "DDS 10:10:10:2 masks set %u: %s", k, err.c_str());
		}
	}
	{
		// KTX1 PVRTexTool workaround overflow guard: crafted huge num_array must not wrap level0_size() mod 2^64 into a false workaround warning.
		static const uint8_t s_id[12] = { 0xAB, 0x4B, 0x54, 0x58, 0x20, 0x31, 0x31, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A };
		uint8_vec f;
		f.append(s_id, 12);
		const uint32_t hdr[13] = { 0x04030201u, 0x1401u, 1u, 0x1908u, 0x8056u, 0x1908u, 65536u, 32769u, 0u, 4294836228u, 1u, 1u, 0u };
		for (uint32_t v : hdr)
			append_le32(f, v);
		append_le32(f, 524288u);
		texture_file_reader r;
		const bool ok = timed("KTX1 huge array overflow guard", f, 0, r);
		check(!ok && !has_workaround_warning(r, "PVRTexTool"), "KTX1 huge array overflow guard: ok=%d, warnings=%u", (int)ok, r.get_warnings().size_u32());
	}
	{
		// PVR v3 uncompressed channel descriptor hardening: reject NUL channel with non-zero bits, non-zero lane after (0,0), and 4th lane on 3-chan floats.
		struct bad_pvr { const char* m_pName; uint32_t m_lo, m_hi, m_ctype; };
		static const bad_pvr s_bads[] =
		{
			{ "PVR NUL channel with non-zero bits", 0x00006772u, 0x08080808u, 0u },
			{ "PVR non-zero lane after terminator", 0x61006772u, 0x08000808u, 0u },
			{ "PVR bgr10/11/11 with extra 4th lane", 0x00726762u, 0x630B0B0Au, 12u },
		};
		for (const bad_pvr& b : s_bads)
		{
			uint8_vec f;
			const uint32_t hdr[13] = { 0x03525650u, 0u, b.m_lo, b.m_hi, 0u, b.m_ctype, 1u, 1u, 1u, 1u, 1u, 1u, 0u };
			for (uint32_t v : hdr)
				append_le32(f, v);
			append_le32(f, 0u);
			texture_file_reader r;
			check(!timed(b.m_pName, f, 0, r), "%s: malformed PVR header was accepted", b.m_pName);
		}
	}
	{
		// Big-endian PVR v3 RGB9E5 (pf_hi == 0, pf_lo == 19) must byte-swap its packed 32-bit texels to match little-endian.
		const uint32_t px_val = 0x7A484210u; // distinct R, G, B, shared-exponent bytes
		auto make_pvr_rgb9e5 = [&](bool be) -> uint8_vec
		{
			uint8_vec f;
			const uint32_t hdr[13] = { 0x03525650u, 0u, be ? 0u : 19u, be ? 19u : 0u, 0u, 13u, 1u, 1u, 1u, 1u, 1u, 1u, 0u };
			auto put32 = [&](uint32_t v)
			{
				if (be)
				{
					f.push_back((uint8_t)(v >> 24)); f.push_back((uint8_t)(v >> 16));
					f.push_back((uint8_t)(v >> 8));  f.push_back((uint8_t)(v & 0xFF));
				}
				else
					append_le32(f, v);
			};
			for (uint32_t v : hdr)
				put32(v);
			put32(px_val);
			return f;
		};
		texture_file_reader r_le, r_be;
		unpacked_image img_le, img_be;
		const bool ok = timed("PVR RGB9E5 LE", make_pvr_rgb9e5(false), 0, r_le) && reader_decode_image(r_le, 0, img_le, err) &&
			timed("PVR RGB9E5 BE", make_pvr_rgb9e5(true), 0, r_be) && reader_decode_image(r_be, 0, img_be, err);
		const vec4F le_px = ok ? img_le.get_pixel_float(0, 0) : vec4F(0.0f);
		const vec4F be_px = ok ? img_be.get_pixel_float(0, 0) : vec4F(1.0f);
		check(ok && (r_be.get_info().m_layout.m_swap_size == 4) && (le_px[0] == be_px[0]) && (le_px[1] == be_px[1]) && (le_px[2] == be_px[2]),
			"PVR BE RGB9E5 swap mismatch: ok=%d swap=%u LE=(%g,%g,%g) BE=(%g,%g,%g): %s",
			(int)ok, r_be.get_info().m_layout.m_swap_size, le_px[0], le_px[1], le_px[2], be_px[0], be_px[1], be_px[2], err.c_str());
	}
	test_end_group();

	// -info and -debug name every format code: the readers' tables and basisu_format_names.h's mustn't drift apart.
	test_begin_group("format code names");
	{
		std::string missing;
		const uint32_t n = find_unnamed_reader_format_codes(missing);
		check(!n, "%u format codes the readers decode have no name: %s", n, missing.c_str());
	}
	test_end_group();
}

void put_le32(uint8_vec& v, size_t ofs, uint32_t x)
{
	for (uint32_t i = 0; i < 4; i++)
		v[ofs + i] = (uint8_t)(x >> (8 * i));
}

// A DDS with a Compressonator-style header (as its CLI 4.6 writes it: dwFlags 0x81007 / 0xA1007, linear size, dwDepth 1, DDPF_FOURCC alone).
uint8_vec make_cmp_dds(uint32_t fourcc, uint32_t w, uint32_t h, uint32_t levels, const uint8_vec& data, uint32_t level0_size)
{
	uint8_vec f(128);
	put_le32(f, 0, 0x20534444);
	put_le32(f, 4, 124);
	put_le32(f, 8, (levels > 1) ? 0xA1007 : 0x81007);
	put_le32(f, 12, h);
	put_le32(f, 16, w);
	put_le32(f, 20, level0_size);
	put_le32(f, 24, 1);
	put_le32(f, 28, levels);
	put_le32(f, 76, 32);
	put_le32(f, 80, 4);
	put_le32(f, 84, fourcc);
	put_le32(f, 108, (levels > 1) ? 0x401008 : 0x1000);
	f.append(data);
	return f;
}

// A DDS with etcpak's ETC header (3d716e15: FourCC 0 and the rest of the header one DWORD early, see recognize_nonstandard_dds()).
uint8_vec make_etcpak_dds(uint32_t w, uint32_t h, uint32_t levels, uint32_t bytes_per_block, const uint8_vec& data)
{
	uint8_vec f(128);
	put_le32(f, 0, 0x20534444);
	put_le32(f, 4, 124);
	put_le32(f, 8, (levels > 1) ? 0x21007 : 0x1007);
	put_le32(f, 12, h);
	put_le32(f, 16, w);
	put_le32(f, 20, (w * h / 2) * ((bytes_per_block == 16) ? 2 : 1));
	put_le32(f, 28, levels);
	put_le32(f, 76, 32);
	put_le32(f, 80, 4);
	put_le32(f, 104, (levels > 1) ? 0x401008 : 0x1000);
	put_le32(f, 124, 3);
	f.append(data);
	return f;
}

// The non-standard DDS warning, flagged as a workaround warning (always printed, on stdout, even with -quiet).
bool has_nonstd_warning(const texture_unpacker& u)
{
	for (uint32_t i = 0; i < u.get_warnings().size(); i++)
		if ((u.get_warnings()[i].find("non-standard DDS") != std::string::npos) && u.is_workaround_warning(i))
			return true;
	return false;
}

std::string read_text_file(const std::string& fn)
{
	uint8_vec d;
	if (!read_file_to_vec(fn.c_str(), d))
		return std::string();
	return std::string(reinterpret_cast<const char*>(d.data()), d.size());
}

void test_nonstandard_dds(basisu::rand& rng)
{
	test_begin_group("non-standard ETC/ATC DDS (plan 30)");
	bool capture_skipped = false;
	const uint32_t W = 32, H = 16, LEVELS = 3;

	// Random block data for every level (every 8/16-byte pattern is a valid ETC2/EAC/ATC block); the reference is unpack_image_data() of the
	// same blocks with the expected format.
	auto make_levels = [&](uint32_t bpb, uint32_t levels, basisu::vector<uint8_vec>& lv, uint8_vec& all)
	{
		lv.resize(levels);
		all.resize(0);
		for (uint32_t l = 0; l < levels; l++)
		{
			const uint32_t lw = maximum<uint32_t>(W >> l, 1), lh = maximum<uint32_t>(H >> l, 1);
			lv[l].resize(((lw + 3) / 4) * ((lh + 3) / 4) * bpb);
			for (size_t i = 0; i < lv[l].size(); i++)
				lv[l][i] = (uint8_t)rng.urand32();
			all.append(lv[l]);
		}
	};
	auto check_decode = [&](const uint8_vec& file, const unpack_params& p, unpack_format want, const basisu::vector<uint8_vec>& lv, const char* pWhat, int want_srgb)
	{
		texture_unpacker u;
		std::string err;
		if (!u.init(file.data(), file.size(), p, err))
		{
			check(false, "%s: init failed: %s", pWhat, err.c_str());
			return;
		}
		check(u.get_format() == want, "%s: format %s, expected %s", pWhat, get_unpack_format_name(u.get_format()), get_unpack_format_name(want));
		check(has_nonstd_warning(u), "%s: no non-standard warning", pWhat);
		check(u.get_num_levels(0) == lv.size(), "%s: %u levels", pWhat, u.get_num_levels(0));
		if (want_srgb >= 0)
			check((u.get_srgb_hint() == (want_srgb != 0)) && !u.srgb_is_guess(), "%s: sRGB label", pWhat);
		for (uint32_t l = 0; (l < lv.size()) && (l < u.get_num_levels(0)); l++)
		{
			unpacked_image a, b;
			unpack_decode_options o;
			const uint32_t lw = maximum<uint32_t>(W >> l, 1), lh = maximum<uint32_t>(H >> l, 1);
			const bool ok = u.unpack(0, 0, l, a, err) && unpack_image_data(want, nullptr, lv[l].data(), lv[l].size(), lw, lh, 0, o, b, err);
			check(ok && !diff_images(a, b), "%s level %u: decode differs from the blocks' reference %s", pWhat, l, err.c_str());
		}
	};

	// Compressonator: every FourCC, 1 level and mips.
	struct cmp_case { const char* m_pFourCC; unpack_format m_fmt; uint32_t m_bpb; int m_srgb; };
	static const cmp_case s_cmp[] =
	{
		{ "ETC ", unpack_format::cETC1, 8, 0 }, { "ETC2", unpack_format::cETC2_RGB, 8, 0 }, { "ETCA", unpack_format::cETC2_RGBA, 16, 0 },
		{ "ETCP", unpack_format::cETC2_RGB_A1, 8, 0 }, { "ETCS", unpack_format::cETC2_RGB, 8, 1 }, { "ETCT", unpack_format::cETC2_RGBA, 16, 1 },
		{ "ETCU", unpack_format::cETC2_RGB_A1, 8, 1 }, { "ATC ", unpack_format::cATC_RGB, 8, 0 }, { "ATCA", unpack_format::cATC_RGBA_EXPLICIT, 16, 0 },
		{ "ATCI", unpack_format::cATC_RGBA_INTERP, 16, 0 }
	};
	for (const cmp_case& c : s_cmp)
	{
		const uint32_t fourcc = rd_le32(reinterpret_cast<const uint8_t*>(c.m_pFourCC));
		for (uint32_t levels = 1; levels <= LEVELS; levels += LEVELS - 1)
		{
			basisu::vector<uint8_vec> lv;
			uint8_vec all;
			make_levels(c.m_bpb, levels, lv, all);
			const uint8_vec f = make_cmp_dds(fourcc, W, H, levels, all, lv[0].size_u32());
			const std::string what = string_format("Compressonator '%s' %u levels", c.m_pFourCC, levels);
			check_decode(f, unpack_params(), c.m_fmt, lv, what.c_str(), c.m_srgb);
			// Near misses: another pixel format flag with DDPF_FOURCC, or a FourCC one byte off: never recognized (rejected as unsupported).
			uint8_vec g = f;
			put_le32(g, 80, 5);
			texture_unpacker u;
			std::string err;
			check(!u.init(g.data(), g.size(), unpack_params(), err), "%s with DDPF_ALPHAPIXELS too: recognized", what.c_str());
			for (uint32_t b = 0; b < 4; b++)
			{
				g = f;
				g[84 + b] ^= 0x20;		// e.g. "ETCA" -> "eTCA"
				check(!u.init(g.data(), g.size(), unpack_params(), err), "%s with FourCC byte %u changed: recognized", what.c_str(), b);
			}
		}
	}
	// Close FourCCs that aren't Compressonator's: rejected.
	for (const char* pCC : { "ETC1", "ETC3", "EAC ", "ATC2", "ETCB" })
	{
		basisu::vector<uint8_vec> lv;
		uint8_vec all;
		make_levels(16, 1, lv, all);
		const uint8_vec f = make_cmp_dds(rd_le32(reinterpret_cast<const uint8_t*>(pCC)), W, H, 1, all, lv[0].size_u32());
		texture_unpacker u;
		std::string err;
		check(!u.init(f.data(), f.size(), unpack_params(), err), "FourCC '%s' was recognized", pCC);
	}

	// etcpak: 8 and 16 bytes per block, 1 level and mips; the default codec and every override.
	for (uint32_t bpb = 8; bpb <= 16; bpb += 8)
	{
		for (uint32_t levels = 1; levels <= LEVELS; levels += LEVELS - 1)
		{
			basisu::vector<uint8_vec> lv;
			uint8_vec all;
			make_levels(bpb, levels, lv, all);
			const uint8_vec f = make_etcpak_dds(W, H, levels, bpb, all);
			const std::string what = string_format("etcpak %u-byte %u levels", bpb, levels);
			check_decode(f, unpack_params(), (bpb == 8) ? unpack_format::cETC2_RGB : unpack_format::cETC2_RGBA, lv, (what + " default").c_str(), -1);
			const unpack_format overrides8[3] = { unpack_format::cETC1, unpack_format::cETC2_RGB, unpack_format::cEAC_R11 };
			const unpack_format overrides16[2] = { unpack_format::cETC2_RGBA, unpack_format::cEAC_RG11 };
			for (uint32_t k = 0; k < ((bpb == 8) ? 3u : 2u); k++)
			{
				unpack_params p;
				p.m_etcpak_dds_format = (bpb == 8) ? overrides8[k] : overrides16[k];
				check_decode(f, p, p.m_etcpak_dds_format, lv, (what + " override " + get_unpack_format_name(p.m_etcpak_dds_format)).c_str(), -1);
				// The other size's codec fails the file.
				unpack_params q;
				q.m_etcpak_dds_format = (bpb == 8) ? unpack_format::cEAC_RG11 : unpack_format::cEAC_R11;
				texture_unpacker u;
				std::string err;
				check(!u.init(f.data(), f.size(), q, err), "%s: an override with the other block size was accepted", what.c_str());
			}

			// Near misses: each header field the pattern checks, one off. Never recognized: init fails (unsupported FourCC 0), or the file parses as
			// something else without the non-standard warning.
			struct field { uint32_t m_ofs; uint32_t m_xor; const char* m_pName; };
			static const field s_fields[] =
			{
				{ 8, 0x8, "dwFlags" }, { 8, 0x20000, "dwFlags mip bit" }, { 20, 1, "linear size" }, { 24, 1, "depth" }, { 28, 0, "mip count" },
				{ 32, 1, "reserved1[0]" }, { 72, 1, "reserved1[10]" }, { 80, 1, "pf flags" }, { 84, 1, "FourCC" }, { 88, 1, "bit count" }, { 92, 1, "R mask" },
				{ 96, 1, "G mask" }, { 100, 1, "B mask" }, { 104, 0x8, "caps in the A mask" }, { 108, 0x1000, "dwCaps" }, { 112, 1, "dwCaps2" }, { 116, 1, "dwCaps3" },
				{ 120, 1, "dwCaps4" }, { 124, 1, "dwReserved2" }, { 124, 3, "dwReserved2 0" }
			};
			for (const field& fd : s_fields)
			{
				uint8_vec g = f;
				if (fd.m_ofs == 28)
					put_le32(g, 28, (levels > 1) ? 1 : 2);		// mip count inconsistent with dwFlags / the caps
				else
					put_le32(g, fd.m_ofs, rd_le32(&g[fd.m_ofs]) ^ fd.m_xor);
				texture_unpacker u;
				std::string err;
				const bool ok = u.init(g.data(), g.size(), unpack_params(), err);
				check(!ok || !has_nonstd_warning(u), "%s: %s one off was still recognized", what.c_str(), fd.m_pName);
			}
		}
	}

	// The etcpak warning's text: malformed, why, no codec in the header, and the option with the value to try.
	{
		struct wcase { uint32_t m_bpb; unpack_format m_override; const char* m_pWant; };
		static const wcase s_w[] =
		{
			{ 8, unpack_format::cInvalid, "If it's EAC R11 (etcpak's etc2_r), use -etcpak_dds_format etc2_r" },
			{ 16, unpack_format::cInvalid, "If it's EAC RG11 (etcpak's etc2_rg), use -etcpak_dds_format etc2_rg" },
			{ 8, unpack_format::cETC1, "as requested with -etcpak_dds_format etc1" }, { 8, unpack_format::cEAC_R11, "as requested with -etcpak_dds_format etc2_r" },
			{ 16, unpack_format::cEAC_RG11, "as requested with -etcpak_dds_format etc2_rg" }
		};
		for (const wcase& c : s_w)
		{
			basisu::vector<uint8_vec> lv;
			uint8_vec all;
			make_levels(c.m_bpb, 1, lv, all);
			const uint8_vec f = make_etcpak_dds(W, H, 1, c.m_bpb, all);
			unpack_params p;
			p.m_etcpak_dds_format = c.m_override;
			texture_unpacker u;
			std::string err;
			bool found = false;
			if (u.init(f.data(), f.size(), p, err))
			{
				for (uint32_t i = 0; i < u.get_warnings().size(); i++)
				{
					const std::string& w = u.get_warnings()[i];
					found = found || (u.is_workaround_warning(i) && (w.find("non-standard DDS (malformed, from etcpak)") != std::string::npos) &&
						(w.find("assert(false)") != std::string::npos) && (w.find("only Release builds of etcpak") != std::string::npos) &&
						(w.find("header records no codec") != std::string::npos) && (w.find(c.m_pWant) != std::string::npos) &&
						(w.find("-etcpak_dds_format <etc1|etc2_rgb|etc2_r|etc2_rgba|etc2_rg>") != std::string::npos));
				}
			}
			check(found, "etcpak %u-byte warning text (wanted \"%s\"): %s", c.m_bpb, c.m_pWant, u.get_warnings().size() ? u.get_warnings()[0].c_str() : err.c_str());
		}
	}

	// The workaround warning survives a failed init (here a truncated etcpak file), for the reader and texture_unpacker.
	{
		basisu::vector<uint8_vec> lv;
		uint8_vec all;
		make_levels(8, 1, lv, all);
		uint8_vec f = make_etcpak_dds(W, H, 1, 8, all);
		f.resize(f.size() - 8);
		texture_unpacker u;
		texture_file_reader r;
		std::string err;
		const bool u_ok = u.init(f.data(), f.size(), unpack_params(), err);
		const bool r_ok = r.init(f.data(), f.size(), texture_file_params(), err);
		check(!u_ok && has_nonstd_warning(u), "truncated etcpak DDS: texture_unpacker kept no workaround warning");
		check(!r_ok && (r.get_warnings().size() == 1) && r.is_workaround_warning(0), "truncated etcpak DDS: the reader kept no workaround warning");
	}

	// The CLI: the workaround warning goes to stdout (stderr is for errors only), with and
	// without -quiet; with -quiet stdout has nothing but warning lines; stderr never has a warning. Every command, on a decodable and a failing
	// (truncated) file. Only when the temp directory is writable.
	{
		basisu::vector<uint8_vec> lv;
		uint8_vec all;
		make_levels(8, 1, lv, all);
		const uint8_vec good = make_etcpak_dds(W, H, 1, 8, all);
		uint8_vec bad = good;
		bad.resize(bad.size() - 8);
		char suffix[96];
		snprintf(suffix, sizeof(suffix), "%08x_%s", rng.urand32(), get_test_unique_tag().c_str());
		const std::string base = get_test_temp_dir() + "/basisu_unpack_selftest_quiet_" + suffix;
		const std::string good_fn = base + "_good.dds", bad_fn = base + "_bad.dds", out_fn = base + "_stdout.txt", err_fn = base + "_stderr.txt";
		if (!stream_redirect_works())
		{
			capture_skipped = true;
			test_not_run("the non-standard DDS command line checks (no stdout/stderr capture)");
		}
		else if (write_vec_to_file(good_fn.c_str(), good) && write_vec_to_file(bad_fn.c_str(), bad))
		{
			for (uint32_t quiet = 0; quiet < 2; quiet++)
			{
				// The real command line (default unpack, -info) and the devel commands, on the good file (0-3) and the truncated one (4-7).
				static const char* const s_cmds[4] = { nullptr, "-info", "-unpacker_dump", "-reader_info" };
				for (uint32_t cmd = 0; cmd < 8; cmd++)
				{
					const bool use_bad = cmd >= 4;
					const std::string tmp_dir = get_test_temp_dir();
					basisu::vector<const char*> args;
					args.push_back("basisu_unpack");
					args.push_back("-output_path");
					args.push_back(tmp_dir.c_str());
					args.push_back("-no_multithreading");
					if (quiet)
						args.push_back("-quiet");
					if (s_cmds[cmd & 3])
						args.push_back(s_cmds[cmd & 3]);
#if !BASISU_SUPPORT_FPNG
					else
						args.push_back("-qoi");
#endif
					args.push_back(use_bad ? bad_fn.c_str() : good_fn.c_str());
					int status;
					{
						stream_redirect so(stdout, out_fn.c_str()), se(stderr, err_fn.c_str());
						status = run_unpack_cli((int)args.size(), args.data());
					}
					const bool ok = (status == EXIT_SUCCESS);
					const std::string out = read_text_file(out_fn), errs = read_text_file(err_fn);
					const bool warned = out.find("Warning: non-standard DDS (malformed, from etcpak)") != std::string::npos;
					const bool counted = !use_bad || (cmd & 3) || (errs.find("1 of 1 inputs failed") != std::string::npos);
					// -quiet: stdout has the warning lines only (no status); stderr never has a warning (errors only).
					bool only_warnings = true;
					for (size_t pos = 0; pos < out.size(); )
					{
						size_t e = out.find('\n', pos);
						e = (e == std::string::npos) ? out.size() : (e + 1);
						const std::string line(out, pos, e - pos);
						if ((line != "\n") && (line != "\r\n") && (line.compare(0, 9, "Warning: ") != 0))
							only_warnings = false;
						pos = e;
					}
					const bool no_err_warning = errs.find("Warning") == std::string::npos;
					check((ok == !use_bad) && warned && counted && no_err_warning && (!quiet || only_warnings), "CLI%s command %u: status %d, stderr \"%s\", stdout \"%s\"",
						quiet ? " -quiet" : "", cmd, status, errs.c_str(), out.c_str());
				}
			}
			// The unpack commands' outputs (<name>_level_... and <name>_unpacked_level_... in the temp directory).
			std::string good_name;
			string_split_path(good_fn.c_str(), nullptr, nullptr, &good_name, nullptr);
			for (const char* pSuffix : { "_level_0_face_0_layer_0000.f32", "_unpacked_level_0_face_0_layer_0000.png", "_unpacked_level_0_face_0_layer_0000.qoi" })
				remove((get_test_temp_dir() + "/" + good_name + pSuffix).c_str());
		}
		for (const std::string& fn : { good_fn, bad_fn, out_fn, err_fn })
			remove(fn.c_str());
	}
	test_end_group(capture_skipped ? "(the CLI stdout/stderr capture checks skipped: no capture in this build, WASI)" : nullptr);
}
