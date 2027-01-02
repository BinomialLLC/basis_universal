// basisu_unpack_fuzz.cpp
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
// The devel fuzzers (-reader_fuzz, -reader_fuzz_kv, -unpacker_fuzz): mutate files (or the self test's in-memory corpus) and parse/decode
// every mutant; corrupt input must never crash, hang or assert.
#include "basisu_unpack_test.h"

// -reader_fuzz key/value mode: splices a generated key/value block into the file's key/value region (KTX1: appended to the region; KTX2: a
// new region at the end of the file; PVR: appended to the metadata). Returns false for other containers.
bool kv_flood(basisu::rand& rng, uint8_vec& d)
{
	const texture_container c = detect_texture_container(d.data(), d.size());
	const bool pvr = (c == texture_container::cPVR);
	if (((c != texture_container::cKTX1) && (c != texture_container::cKTX2) && !pvr) || (d.size() < 80))
		return false;
	const bool be = ((c == texture_container::cKTX1) && (rd_le32(&d[12]) == 0x01020304)) || (pvr && (rd_le32(&d[0]) == 0x50565203));
	auto put32 = [be](uint8_t* p, uint32_t v) { for (uint32_t i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (be ? (24 - 8 * i) : (8 * i))); };
	auto get32 = [be](const uint8_t* p) { const uint32_t v = rd_le32(p); return be ? ((v >> 24) | ((v >> 8) & 0xFF00) | ((v << 8) & 0xFF0000) | (v << 24)) : v; };
	auto app32 = [&](uint8_vec& v, uint32_t x) { v.resize(v.size() + 4); put32(&v[v.size() - 4], x); };

	uint8_vec b;
	// One random draw per statement: the two operands of % are unsequenced, so compilers can draw them in different orders. This keeps
	// MSVC's order (it draws the right operand, the range choice, first).
	const uint32_t n_range = (rng.urand32() & 1) ? 20000 : 64;
	const uint32_t n = 1 + (rng.urand32() % n_range);
	const uint32_t pattern = rng.urand32() % 4;
	for (uint32_t i = 0; i < n; i++)
	{
		if (pattern == 3)
		{
			b.push_back((uint8_t)rng.urand32());		// garbage
			continue;
		}
		if (pvr)
		{
			// FourCC (mostly Imagination's), key (mostly the known ones), size, data.
			app32(b, (rng.urand32() & 3) ? 0x03525650 : rng.urand32());
			app32(b, (rng.urand32() & 1) ? (rng.urand32() % 8) : rng.urand32());
			const uint32_t size = (pattern == 2) && !(rng.urand32() % 64) ? rng.urand32() : (rng.urand32() % 24);
			app32(b, size);
			for (uint32_t k = 0; (k < size) && (k < 24); k++)
				b.push_back((uint8_t)((rng.urand32() & 1) ? "XxYyZz"[rng.urand32() % 6] : rng.urand32()));
			continue;
		}
		const std::string key = (pattern == 0) ? std::string("KTXorientation") : string_format("k%u", rng.urand32() % ((pattern == 1) ? 0xFFFFFFFF : 16));
		const uint32_t vlen = rng.urand32() % 8;
		const uint32_t size = (pattern == 2) && !(rng.urand32() % 64) ? rng.urand32() : (uint32_t)(key.size() + 1 + vlen);
		app32(b, size);
		b.append((const uint8_t*)key.c_str(), key.size() + 1);
		for (uint32_t k = 0; k < vlen; k++)
			b.push_back((uint8_t)rng.urand32());
		while (b.size() & 3)
			b.push_back(0);
	}

	if (c == texture_container::cKTX1)
	{
		const uint32_t kvd = get32(&d[60]);
		if ((uint64_t)kvd + 64 > d.size())
			return false;
		d.insert(64 + kvd, b.data(), b.size());
		put32(&d[60], kvd + b.size_u32());
	}
	else if (c == texture_container::cKTX2)
	{
		put32(&d[56], d.size_u32());
		put32(&d[60], b.size_u32());
		d.append(b);
	}
	else
	{
		const uint32_t meta = get32(&d[48]);
		if ((uint64_t)meta + 52 > d.size())
			return false;
		d.insert(52 + meta, b.data(), b.size());
		put32(&d[48], meta + b.size_u32());
	}
	return true;
}

// Mutation fuzzing (-reader_fuzz): truncation at structure boundaries and random points, bit flips, "size lies" (32-bit header fields
// overwritten with extreme values) and key/value / metadata floods (kv_flood()). Every mutant must parse cleanly or fail with a message;
// when it parses, every image must decode (or fail cleanly) and the first one must go through the output policy. Run it in sanitizer and
// Debug builds (asserts on).
uint64_t g_fuzz_misdetections;

// One mutant through texture_unpacker (-unpacker_fuzz): parse, then every image's raw data, metadata and decode (budgeted), the first one through
// the output policy. Counts like reader_fuzz().
void fuzz_one_unpacker(const uint8_vec& d, bool use_transcoder, uint32_t max_kv, uint64_t& parsed, uint64_t& rejected, uint64_t& decoded,
	uint64_t& decode_failed, uint64_t& saved)
{
	texture_unpacker u;
	unpack_params p;
	p.m_use_transcoder = use_transcoder;
	p.m_max_decoded_bytes = 64ull << 20;
	p.m_max_key_value_bytes = max_kv;
	std::string err;
	if (!u.init(d.data(), d.size(), p, err))
	{
		rejected++;
		return;
	}
	parsed++;
	// Plan section 30: a file recognized as a non-standard DDS must match the recognized pattern exactly (an independent re-check of the
	// header): a mutant that no longer matches must never be recognized as one (or as another format).
	if (has_nonstd_warning(u) && (d.size() >= 128))
	{
		const uint8_t* pH = d.data();
		const uint32_t fourcc = rd_le32(pH + 84), mips = rd_le32(pH + 28);
		static const char* s_cmp[] = { "ETC ", "ETC2", "ETCA", "ETCP", "ETCS", "ETCT", "ETCU", "ATC ", "ATCA", "ATCI" };
		bool ok = false;
		if (rd_le32(pH + 80) == 4)
		{
			for (const char* pCC : s_cmp)
				ok = ok || (fourcc == rd_le32(reinterpret_cast<const uint8_t*>(pCC)));
			if (!fourcc)
			{
				bool m = (rd_le32(pH + 4) == 124) && !rd_le32(pH + 24) && (mips >= 1) && (rd_le32(pH + 8) == ((mips == 1) ? 0x1007u : 0x21007u)) &&
					(rd_le32(pH + 76) == 32) && (rd_le32(pH + 104) == ((mips == 1) ? 0x1000u : 0x401008u)) && (rd_le32(pH + 124) == 3);
				for (uint32_t o = 32; o < 76; o += 4)
					m = m && !rd_le32(pH + o);
				for (uint32_t o = 88; o < 104; o += 4)
					m = m && !rd_le32(pH + o);
				for (uint32_t o = 108; o < 124; o += 4)
					m = m && !rd_le32(pH + o);
				const uint64_t half = ((uint64_t)rd_le32(pH + 16) * rd_le32(pH + 12)) / 2;
				ok = m && ((rd_le32(pH + 20) == half) || (rd_le32(pH + 20) == half * 2));
			}
		}
		if (!ok)
		{
			g_fuzz_misdetections++;
			printf("MISDETECTION: a file that doesn't match a section 30 pattern was recognized as non-standard DDS (%s)\n", u.get_format_name().c_str());
		}
	}
	for (uint32_t k = 0; k < u.get_num_key_values(); k++)
		u.get_key_value(k);
	const uint32_t n = minimum<uint32_t>(u.get_num_images(), 4096);
	for (uint32_t i = 0; i < n; i++)
	{
		uint32_t layer, face, level;
		u.get_image_coords(i, layer, face, level);
		u.get_image_metadata(layer, face, level);
		texture_image_data td;
		u.get_image_data(layer, face, level, td, err);
		unpacked_image img;
		if (!u.unpack(layer, face, level, img, err))
		{
			decode_failed++;
			continue;
		}
		decoded++;
		if (i == 0)
		{
			basisu::vector<unpack_output> outs;
			unpack_save_options so;
			if (build_unpacked_outputs(img, so, outs, nullptr, err))
				saved++;
		}
	}
}

bool reader_fuzz(uint32_t seed, uint32_t iterations, const basisu::vector<std::string>& filenames, bool kv_only, bool use_unpacker)
{
	basisu::rand rng(seed);
	basisu::vector<uint8_vec> corpus;
	for (const std::string& fn : filenames)
	{
		uint8_vec d;
		if (!read_file_to_vec(fn.c_str(), d))
		{
			error_printf("Failed reading \"%s\"\n", fn.c_str());
			return false;
		}
		corpus.push_back(d);
	}
	if (!corpus.size())
	{
		basisu::vector<packed_texture> texs;
		basisu::vector<reader_test_file> files;
		build_reader_corpus(rng, texs, files);
		for (const reader_test_file& f : files)
			corpus.push_back(f.m_data);
		if (use_unpacker)
			build_unpacker_corpus(rng, corpus);
	}
	printf("%s: seed %u, %u iterations, %u corpus files\n", use_unpacker ? "unpacker_fuzz" : "reader_fuzz", seed, iterations, corpus.size_u32());

	uint64_t parsed = 0, rejected = 0, decoded = 0, decode_failed = 0, saved = 0;
	texture_file_params params;
	params.m_max_decoded_bytes = 64ull << 20;
	for (uint32_t it = 0; it < iterations; it++)
	{
		const uint32_t ci = rng.urand32() % corpus.size_u32();
		uint8_vec d = corpus[ci];
		if (!d.size())
			continue;

		const uint32_t kind = kv_only ? 4 : (rng.urand32() % 5);
		texture_file_params p = params;
		if (kind == 4)
		{
			// Key/value and metadata floods (U2a review B1/N12): a generated region of many small entries, equal or distinct keys, size lies
			// and garbage, spliced into a KTX1 / KTX2 key/value region or a PVR metadata region; half the time with the limit raised so the
			// parser runs on all of it.
			if (!kv_flood(rng, d))
				continue;
			p.m_max_key_value_bytes = (rng.urand32() & 1) ? (64u << 20) : 0;
		}
		else if (kind == 0)
		{
			// Truncate: at a structure boundary of the original, or anywhere.
			texture_file_reader orig;
			std::string e;
			uint64_t cut = rng.urand32() % d.size();
			if (orig.init(corpus[ci].data(), corpus[ci].size(), params, e) && orig.get_structure().size() && (rng.urand32() & 1))
			{
				const texture_file_struct_note& n = orig.get_structure()[rng.urand32() % orig.get_structure().size_u32()];
				const uint32_t which = rng.urand32() % 3;
				cut = (which == 0) ? n.m_offset : ((which == 1) ? (n.m_offset + n.m_size) : (n.m_offset + n.m_size / 2));
			}
			if (cut < d.size())
				d.resize((size_t)cut);
		}
		else if (kind == 1)
		{
			// Bit flips, mostly in the first 256 bytes (headers, indexes, tables).
			const uint32_t n = 1 + (rng.urand32() % 8);
			for (uint32_t i = 0; i < n; i++)
			{
				const uint32_t span = (rng.urand32() & 3) ? minimum<uint32_t>(d.size_u32(), 256) : d.size_u32();
				const uint32_t pos = rng.urand32() % span;
				const uint32_t bit = rng.urand32() & 7;
				d[pos] ^= (uint8_t)(1u << bit);
			}
		}
		else if (kind == 2)
		{
			// Size lies: an aligned 32-bit word in the first 160 bytes gets an extreme value.
			const uint32_t words = minimum<uint32_t>(d.size_u32(), 160) / 4;
			if (words)
			{
				const uint32_t pos = (rng.urand32() % words) * 4;
				uint32_t v = rd_le32(&d[pos]);
				const uint32_t which = rng.urand32() % 7;
				const uint32_t rnd = rng.urand32();
				switch (which)
				{
				case 0: v = 0; break;
				case 1: v = 1; break;
				case 2: v = 0xFFFFFFFF; break;
				case 3: v = 0x7FFFFFFF; break;
				case 4: v = v * 2 + 1; break;
				case 5: v = v + 1; break;
				default: v = rnd; break;
				}
				for (uint32_t i = 0; i < 4; i++)
					d[pos + i] = (uint8_t)(v >> (8 * i));
			}
		}
		else
		{
			// Random bytes anywhere (data corruption).
			const uint32_t n = 1 + (rng.urand32() % 32);
			for (uint32_t i = 0; i < n; i++)
			{
				const uint32_t pos = rng.urand32() % d.size_u32();
				d[pos] = (uint8_t)rng.urand32();
			}
		}

		if (use_unpacker)
		{
			const bool use_transcoder = (rng.urand32() & 3) != 0;
			fuzz_one_unpacker(d, use_transcoder, p.m_max_key_value_bytes, parsed, rejected, decoded, decode_failed, saved);
			continue;
		}

		texture_file_reader r;
		std::string err;
		if (!r.init(d.data(), d.size(), p, err))
		{
			rejected++;
			continue;
		}
		parsed++;
		int astc_hdr = 0;
		if (!r.get_astc_profile(astc_hdr, err))
		{
			decode_failed++;
			continue;
		}
		for (uint32_t i = 0; i < r.get_num_images(); i++)
		{
			const texture_file_image im = r.get_image(i);
			texture_image_data td;
			if (!r.get_image_data(im.m_layer, im.m_face, im.m_level, td, err))
			{
				decode_failed++;
				continue;
			}
			unpack_decode_options opts;
			opts.m_astc_hdr = astc_hdr;
			opts.m_max_decoded_bytes = 64ull << 20;
			unpacked_image img;
			if (!unpack_image_data(td.m_format, (td.m_format == unpack_format::cUncompressed) ? &td.m_layout : nullptr, td.m_pData, td.m_size, td.m_width, td.m_height,
				td.m_row_pitch, opts, img, err))
			{
				decode_failed++;
				continue;
			}
			decoded++;
			r.get_image_metadata(im.m_layer, im.m_face, im.m_level);
			if (i == 0)
			{
				basisu::vector<unpack_output> outs;
				unpack_save_options so;
				if (build_unpacked_outputs(img, so, outs, nullptr, err))
					saved++;
			}
		}
	}
	printf("%s: %llu parsed, %llu rejected; images: %llu decoded, %llu failed cleanly; %llu output sets built; %llu section 30 misdetections\n",
		use_unpacker ? "unpacker_fuzz" : "reader_fuzz", (unsigned long long)parsed, (unsigned long long)rejected, (unsigned long long)decoded,
		(unsigned long long)decode_failed, (unsigned long long)saved, (unsigned long long)g_fuzz_misdetections);
	return !g_fuzz_misdetections;
}

// ---- texture_unpacker (U2b) ----------------------------------------------------------------------------------------------------------------------
