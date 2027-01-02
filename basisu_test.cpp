// basisu_test.cpp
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
// Low-level regression tests (a catch-all test tool, one command line switch per test).
// It only calls into the library and has no effect on it. Returns 0 if all the requested tests passed.
#define _CRT_SECURE_NO_WARNINGS (1)

#include "transcoder/basisu.h"
#include "transcoder/basisu_transcoder_internal.h"
#include "transcoder/basisu_transcoder.h"
#include "transcoder/basisu_astc_hdr_core.h"

#include <chrono>
#include "encoder/basisu_enc.h"
#include "encoder/basisu_debug_build.h"

#ifndef MINIZ_HEADER_FILE_ONLY
#define MINIZ_HEADER_FILE_ONLY
#endif
#ifndef MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#endif
#include "encoder/basisu_miniz.h"

using namespace basisu;

static void print_usage()
{
	printf("Usage: basisu_test [-no_simd] <test> [args]\n");
	printf("Options:\n");
	printf(" -no_simd (alias -no_sse): disable optional SIMD code paths in encoder and transcoder\n");
	printf("Tests:\n");
	printf(" -pack_random [seed] [iters]: for every XUASTC LDR trial mode of every ASTC block size (and solid color blocks), packs random logical blocks\n");
	printf("   with astc_helpers::pack_astc_block(), astc_helpers::pack_astc_block_xuastc_ldr(), and basist::astc_pack_block_xuastc_ldr(),\n");
	printf("   and requires identical physical blocks (default iters=64 per config)\n");
	printf(" -pack_ab <files.ktx2...>: transcodes every XUASTC LDR image level to ASTC with both packers (in this same build), and requires identical output\n");
	printf(" -arith_random [seed] [iters] [first_iter]: randomized encode/decode stress test of the XUASTC LDR arith profile's range coder: random model sets\n");
	printf("   (every alphabet size and decode_sym() path, priming), symbol streams and coder primitives, decoded with the decoder tables on/off/toggled, plus\n");
	printf("   corrupted streams. Runs iterations first_iter..first_iter + iters - 1 (default seed 1, iters 1024, first_iter 0).\n");
	printf("   Fails on any mismatch, or (>= 256 iterations) if a decode path, operation kind or edge alphabet size was never exercised.\n");
	printf("   The current seed and iteration go to stderr (\\r-separated) before each iteration, so a crash or hang leaves its iteration visible.\n");
	printf(" -arith_random_secs [seed] [secs]: -arith_random from iteration 0 until secs seconds have passed (default seed 1, secs 60)\n");
	printf(" -miniz: deterministic miniz regression test (wrapping 32 KiB ring-buffer overlap at dist 32761..32768, odd-aligned raw/zlib round-trips, pinned L1/L6 hashes, RFC 1951 invalid-symbol rejection, and mz_deflateBound/MZ_FIXED bounds)\n");
	printf(" -rand [seed] [draws]: statistical goodness-of-fit, hostile bounds, seed-reset, and cross-OS golden determinism test for basisu::rand (default seed 1, draws 200000)\n");
	printf(" -huffman [seed] [iters]: Fibonacci max-depth, single-symbol 1..16 exhaustive 16-bit pattern, and randomized Huffman encode/decode test (default seed 1, iters 1000)\n");
}

static uint64_t hash_fnv1a64(const uint8_t* pData, size_t size, uint64_t h = 0xcbf29ce484222325ull)
{
	for (size_t i = 0; i < size; i++)
	{
		h ^= pData[i];
		h *= 0x100000001b3ull;
	}
	return h;
}

// Tests both astc_helpers::pack_astc_block_xuastc_ldr() and basist::astc_pack_block_xuastc_ldr() (scalar/SIMD)
// against golden astc_helpers::pack_astc_block() on min, max, and randomized logical blocks for one config.
static uint32_t test_pack_config_both(const astc_helpers::log_astc_block& cfg_log_block, uint32_t num_iters, basisu::rand& rng)
{
	uint32_t total_failures = 0;

	for (uint32_t iter = 0; iter < num_iters; iter++)
	{
		astc_helpers::log_astc_block log_block(cfg_log_block);

		if (log_block.m_solid_color_flag_ldr)
		{
			for (uint32_t c = 0; c < 4; c++)
				log_block.m_solid_color[c] = (uint16_t)((iter == 0) ? 0 : ((iter == 1) ? 0xFFFF : rng.urand32()));
		}
		else
		{
			if (log_block.m_num_partitions > 1)
				log_block.m_partition_id = (uint16_t)((iter == 0) ? 0 : ((iter == 1) ? (astc_helpers::NUM_PARTITION_PATTERNS - 1) : (rng.urand32() & (astc_helpers::NUM_PARTITION_PATTERNS - 1))));

			const uint32_t total_endpoint_vals = log_block.m_num_partitions * astc_helpers::get_num_cem_values(log_block.m_color_endpoint_modes[0]);
			const uint32_t total_weights = (log_block.m_dual_plane ? 2u : 1u) * log_block.m_grid_width * log_block.m_grid_height;
			if ((total_endpoint_vals > astc_helpers::MAX_ENDPOINT_VALS) || (total_weights > astc_helpers::MAX_GRID_WEIGHTS))
			{
				total_failures++;
				continue;
			}

			const uint32_t num_endpoint_levels = astc_helpers::get_ise_levels(log_block.m_endpoint_ise_range);
			const uint32_t num_weight_levels = astc_helpers::get_ise_levels(log_block.m_weight_ise_range);

			for (uint32_t i = 0; i < total_endpoint_vals; i++)
				log_block.m_endpoints[i] = (uint8_t)((iter == 0) ? 0 : ((iter == 1) ? (num_endpoint_levels - 1) : (rng.urand32() % num_endpoint_levels)));

			for (uint32_t i = 0; i < total_weights; i++)
				log_block.m_weights[i] = (uint8_t)((iter == 0) ? 0 : ((iter == 1) ? (num_weight_levels - 1) : (rng.urand32() % num_weight_levels)));
		}

		astc_helpers::astc_block ref_phys_block, helper_phys_block, simd_phys_block;
		memset(&ref_phys_block, 0xCD, sizeof(ref_phys_block));
		memset(&helper_phys_block, 0x5A, sizeof(helper_phys_block));
		memset(&simd_phys_block, 0xA5, sizeof(simd_phys_block));

		const bool ref_status = astc_helpers::pack_astc_block(ref_phys_block, log_block);
		if (!ref_status)
		{
			total_failures++;
			continue;
		}

		const bool helper_status = astc_helpers::pack_astc_block_xuastc_ldr(helper_phys_block, log_block);
		const bool simd_status = basist::astc_pack_block_xuastc_ldr(simd_phys_block, log_block);
		if ((!helper_status) || (memcmp(&ref_phys_block, &helper_phys_block, sizeof(ref_phys_block)) != 0) ||
			(!simd_status) || (memcmp(&ref_phys_block, &simd_phys_block, sizeof(ref_phys_block)) != 0))
			total_failures++;
	}

	return total_failures;
}

// -pack_random: randomized XUASTC LDR ASTC packer equivalence test over all trial modes
static bool test_pack_random(uint32_t seed, uint32_t num_iters)
{
	printf("-pack_random: transcoder SIMD in use: %s\n", basist::basisu_transcoder_get_simd_kind());

	basisu::rand rng(seed);
	uint64_t total_configs = 0, total_blocks = 0, total_failures = 0;

	for (uint32_t block_size_index = 0; block_size_index < astc_helpers::cTOTAL_BLOCK_SIZES; block_size_index++)
	{
		const basisu::vector<basist::astc_ldr_t::trial_mode>& trial_modes = basist::astc_ldr_t::g_encoder_trial_modes[block_size_index];

		uint64_t block_size_failures = 0;

		for (uint32_t tm_index = 0; tm_index < trial_modes.size(); tm_index++)
		{
			const basist::astc_ldr_t::trial_mode& tm = trial_modes[tm_index];

			astc_helpers::log_astc_block cfg_log_block;
			cfg_log_block.clear();
			cfg_log_block.m_grid_width = (uint8_t)tm.m_grid_width;
			cfg_log_block.m_grid_height = (uint8_t)tm.m_grid_height;
			cfg_log_block.m_dual_plane = (tm.m_ccs_index >= 0);
			cfg_log_block.m_color_component_selector = (uint8_t)((tm.m_ccs_index >= 0) ? tm.m_ccs_index : 0);
			cfg_log_block.m_num_partitions = (uint8_t)tm.m_num_parts;
			cfg_log_block.m_endpoint_ise_range = (uint8_t)tm.m_endpoint_ise_range;
			cfg_log_block.m_weight_ise_range = (uint8_t)tm.m_weight_ise_range;

			// The decoders can also switch the direct RGB/RGBA CEMs to their base+offset variants (per block), so test those too.
			const bool has_base_ofs_variant = (tm.m_cem == astc_helpers::CEM_LDR_RGB_DIRECT) || (tm.m_cem == astc_helpers::CEM_LDR_RGBA_DIRECT);

			for (uint32_t variant = 0; variant < (has_base_ofs_variant ? 2u : 1u); variant++)
			{
				const uint32_t cem = variant ? (tm.m_cem + 1) : tm.m_cem;
				for (uint32_t i = 0; i < tm.m_num_parts; i++)
					cfg_log_block.m_color_endpoint_modes[i] = (uint8_t)cem;

				const uint32_t num_failures = test_pack_config_both(cfg_log_block, num_iters, rng);
				if ((num_failures) && ((total_failures + block_size_failures) < 16))
				{
					printf("FAILED: block size %ux%u tm_index %u (grid %ux%u cem %u ccs %i parts %u endpoint range %u weight range %u): %u failures\n",
						astc_helpers::g_astc_block_sizes[block_size_index][0], astc_helpers::g_astc_block_sizes[block_size_index][1], tm_index,
						tm.m_grid_width, tm.m_grid_height, cem, tm.m_ccs_index, tm.m_num_parts, tm.m_endpoint_ise_range, tm.m_weight_ise_range, num_failures);
				}

				block_size_failures += num_failures;
				total_configs++;
				total_blocks += num_iters;
			}
		}

		total_failures += block_size_failures;

		printf("Block size %ux%u: %u trial modes, %llu failures\n", astc_helpers::g_astc_block_sizes[block_size_index][0], astc_helpers::g_astc_block_sizes[block_size_index][1],
			trial_modes.size_u32(), (unsigned long long)block_size_failures);
	}

	// Solid color (void extent) blocks
	{
		astc_helpers::log_astc_block cfg_log_block;
		cfg_log_block.clear();
		cfg_log_block.m_solid_color_flag_ldr = true;

		const uint32_t num_failures = test_pack_config_both(cfg_log_block, num_iters * 16, rng);
		printf("Solid color: %llu failures\n", (unsigned long long)num_failures);

		total_failures += num_failures;
		total_configs++;
		total_blocks += num_iters * 16;
	}

	printf("-pack_random: %llu configs, %llu blocks, %llu failures: %s\n", (unsigned long long)total_configs, (unsigned long long)total_blocks,
		(unsigned long long)total_failures, total_failures ? "FAILED" : "PASSED");

	return !total_failures;
}

// Transcodes one XUASTC LDR image level to physical ASTC blocks via the production transcoder path (basist::astc_pack_block_xuastc_ldr()).
static bool transcode_level_to_astc(basist::ktx2_transcoder& transcoder, uint32_t level_index, uint32_t layer_index, uint32_t face_index,
	basist::transcoder_texture_format fmt, uint8_vec& blocks)
{
	basist::ktx2_image_level_info level_info;
	if (!transcoder.get_image_level_info(level_info, level_index, layer_index, face_index))
		return false;

	blocks.resize(level_info.m_total_blocks * 16);
	memset(blocks.data(), 0, blocks.size());

	return transcoder.transcode_image_level(level_index, layer_index, face_index, blocks.data(), level_info.m_total_blocks, fmt, 0);
}

// Decodes one XUASTC LDR image level to logical ASTC blocks and packs each block with the reference astc_helpers::pack_astc_block().
static bool transcode_level_to_astc_reference(const basist::ktx2_transcoder& transcoder, uint32_t level_index, uint32_t layer_index, uint32_t face_index,
	uint8_vec& blocks)
{
	basist::ktx2_image_level_info level_info;
	if (!transcoder.get_image_level_info(level_info, level_index, layer_index, face_index))
	{
		printf("-pack_ab: get_image_level_info failed (level=%u layer=%u face=%u)\n", level_index, layer_index, face_index);
		return false;
	}

	if ((uint64_t)level_info.m_num_blocks_x * level_info.m_num_blocks_y != level_info.m_total_blocks)
	{
		printf("-pack_ab: block count mismatch %ux%u != %u (level=%u layer=%u face=%u)\n",
			level_info.m_num_blocks_x, level_info.m_num_blocks_y, level_info.m_total_blocks, level_index, layer_index, face_index);
		return false;
	}

	const uint32_t image_index =
		(level_index * maximum<uint32_t>(transcoder.get_layers(), 1) * transcoder.get_faces()) +
		layer_index * transcoder.get_faces() +
		face_index;

	if ((level_index >= transcoder.get_level_index().size()) || (image_index >= transcoder.get_slice_offset_len_descs().size()))
	{
		printf("-pack_ab: level/slice index out of range (level=%u/%zu image=%u/%zu)\n",
			level_index, transcoder.get_level_index().size(), image_index, transcoder.get_slice_offset_len_descs().size());
		return false;
	}

	const basist::ktx2_slice_offset_len_desc_orig& slice_desc = transcoder.get_slice_offset_len_descs()[image_index];
	const uint64_t data_size = transcoder.get_data_size();
	const uint64_t level_ofs = transcoder.get_level_index()[level_index].m_byte_offset.get_uint64();
	const uint64_t rel_ofs = slice_desc.m_slice_byte_offset;
	if ((level_ofs > data_size) || (rel_ofs > data_size - level_ofs))
	{
		printf("-pack_ab: slice offset out of bounds (level_ofs=%llu rel_ofs=%llu data_size=%llu)\n",
			(unsigned long long)level_ofs, (unsigned long long)rel_ofs, (unsigned long long)data_size);
		return false;
	}

	const uint64_t slice_ofs = level_ofs + rel_ofs;
	if (slice_desc.m_slice_byte_length > data_size - slice_ofs)
	{
		printf("-pack_ab: slice length out of bounds (slice_ofs=%llu slice_len=%u data_size=%llu)\n",
			(unsigned long long)slice_ofs, (uint32_t)slice_desc.m_slice_byte_length, (unsigned long long)data_size);
		return false;
	}

	blocks.resize(level_info.m_total_blocks * 16);
	memset(blocks.data(), 0, blocks.size());

	struct ref_pack_state
	{
		uint32_t m_num_blocks_x;
		uint32_t m_num_blocks_y;
		uint32_t m_block_width;
		uint32_t m_block_height;
		uint8_t* m_pDst_blocks;
	};

	ref_pack_state state;
	state.m_num_blocks_x = level_info.m_num_blocks_x;
	state.m_num_blocks_y = level_info.m_num_blocks_y;
	state.m_block_width = level_info.m_block_width;
	state.m_block_height = level_info.m_block_height;
	state.m_pDst_blocks = blocks.data();

	auto init_func = [](uint32_t num_blocks_x, uint32_t num_blocks_y, uint32_t block_width, uint32_t block_height,
		bool srgb_decode_profile, float dct_q, bool has_alpha, uint32_t num_stripes, void* pData) -> bool
	{
		BASISU_NOTE_UNUSED(srgb_decode_profile);
		BASISU_NOTE_UNUSED(dct_q);
		BASISU_NOTE_UNUSED(has_alpha);
		BASISU_NOTE_UNUSED(num_stripes);

		const ref_pack_state& s = *(const ref_pack_state*)pData;
		return (num_blocks_x == s.m_num_blocks_x) && (num_blocks_y == s.m_num_blocks_y) &&
			(block_width == s.m_block_width) && (block_height == s.m_block_height);
	};

	auto block_func = [](uint32_t bx, uint32_t by, const astc_helpers::log_astc_block& log_blk,
		uint32_t stripe_index, uint32_t num_stripes, void* pData) -> bool
	{
		BASISU_NOTE_UNUSED(stripe_index);
		BASISU_NOTE_UNUSED(num_stripes);

		ref_pack_state& s = *(ref_pack_state*)pData;
		if ((bx >= s.m_num_blocks_x) || (by >= s.m_num_blocks_y))
			return false;

		astc_helpers::astc_block* pDst_block = (astc_helpers::astc_block*)(s.m_pDst_blocks + ((size_t)by * s.m_num_blocks_x + bx) * 16);
		return astc_helpers::pack_astc_block(*pDst_block, log_blk);
	};

	basist::xuastc_decoded_image decoded_image;
	return decoded_image.decode(transcoder.get_data() + slice_ofs, slice_desc.m_slice_byte_length, init_func, &state, block_func, &state, false);
}

// -pack_ab: XUASTC LDR->ASTC transcoding A/B test, reference (astc_helpers::pack_astc_block) vs. production streamlined ASTC packer, in the same build
static bool test_pack_ab(int num_files, const char* const* ppFilenames)
{
	printf("-pack_ab: transcoder SIMD in use: %s\n", basist::basisu_transcoder_get_simd_kind());

	uint64_t total_blocks = 0, total_differing_blocks = 0, total_hash = 0xcbf29ce484222325ull;
	uint32_t total_levels = 0, total_errors = 0;

	for (int file_index = 0; file_index < num_files; file_index++)
	{
		const char* pFilename = ppFilenames[file_index];

		uint8_vec file_data;
		if (!read_file_to_vec(pFilename, file_data))
		{
			printf("FAILED: can't read file %s\n", pFilename);
			total_errors++;
			continue;
		}

		basist::ktx2_transcoder transcoder;
		if ((!transcoder.init(file_data.data(), file_data.size_u32())) || (!transcoder.start_transcoding()))
		{
			printf("FAILED: can't init transcoder on file %s\n", pFilename);
			total_errors++;
			continue;
		}

		if (!transcoder.is_xuastc_ldr())
		{
			printf("Skipping non-XUASTC LDR file %s\n", pFilename);
			continue;
		}

		const basist::transcoder_texture_format fmt = basist::basis_get_transcoder_texture_format_from_xuastc_or_astc_ldr_basis_tex_format(transcoder.get_basis_tex_format());

		uint64_t file_blocks = 0, file_differing_blocks = 0, file_hash = 0xcbf29ce484222325ull;

		for (uint32_t level_index = 0; level_index < transcoder.get_levels(); level_index++)
		{
			for (uint32_t layer_index = 0; layer_index < maximum<uint32_t>(1, transcoder.get_layers()); layer_index++)
			{
				for (uint32_t face_index = 0; face_index < transcoder.get_faces(); face_index++)
				{
					uint8_vec ref_blocks, blocks;
					const bool ref_status = transcode_level_to_astc_reference(transcoder, level_index, layer_index, face_index, ref_blocks);
					const bool status = transcode_level_to_astc(transcoder, level_index, layer_index, face_index, fmt, blocks);

					if ((!ref_status) || (!status) || (ref_blocks.size() != blocks.size()))
					{
						printf("FAILED: transcode failed on file %s level %u layer %u face %u (reference status %u, streamlined status %u)\n", pFilename, level_index, layer_index, face_index, (uint32_t)ref_status, (uint32_t)status);
						total_errors++;
						continue;
					}

					const size_t num_blocks = blocks.size() / 16;
					for (size_t i = 0; i < num_blocks; i++)
					{
						if (memcmp(&ref_blocks[i * 16], &blocks[i * 16], 16) != 0)
							file_differing_blocks++;
					}

					file_blocks += num_blocks;
					file_hash = hash_fnv1a64(blocks.data(), blocks.size(), file_hash);
					total_levels++;
				}
			}
		}

		printf("%s: %llu blocks, %llu differing, hash 0x%016llX\n", pFilename, (unsigned long long)file_blocks, (unsigned long long)file_differing_blocks, (unsigned long long)file_hash);

		total_blocks += file_blocks;
		total_differing_blocks += file_differing_blocks;
		total_hash = hash_fnv1a64((const uint8_t*)&file_hash, sizeof(file_hash), total_hash);
	}

	const bool passed = (!total_errors) && (!total_differing_blocks) && (total_levels > 0);

	printf("-pack_ab: %u files, %u image levels, %llu blocks, %llu differing blocks, %u errors, total hash 0x%016llX: %s\n", num_files, total_levels,
		(unsigned long long)total_blocks, (unsigned long long)total_differing_blocks, total_errors, (unsigned long long)total_hash, passed ? "PASSED" : "FAILED");

	return passed;
}

// -arith_random: randomized encode/decode stress test of the XUASTC LDR arith profile's range coder (basist::arith: arith_enc, arith_dec and the adaptive
// data and bit models). Each iteration draws, from a seeded PRNG: a set of models (random alphabet sizes covering every arith_dec::decode_sym() path, flat,
// randomly primed or primed with the real XUASTC LDR priors, faster_update) and a stream of operations (data model symbols from varied, phase-changing
// distributions, interleaved at random with bit model bits, raw bits, put_bits(), truncated binary, Rice and gamma codes, and model resets/re-priming).
// The encoder codes the stream. Every decode then regenerates the issued operations from the same seed (nothing the generator draws depends on a decoded
// value, so the decoder stays in lockstep even after a bad decode) and compares each decoded value against the issued one, item by item: with the decoder
// tables on, off and toggled at random points, and once from a buffer followed by garbage bytes. The trailing sync word (if any) and the final state of every model
// must also match the encoder's. Then it decodes corrupted copies of the stream (bit flips, truncation, garbage, wrong models): these must only return
// in-range symbols and must never crash or hang (build with ASan/UBSan to check for out of bounds reads: every decode reads an exactly sized heap copy).
// Integer only, with its own PRNG: a seed gives the same streams (and the same total stream hash) on every compiler, platform and FP mode.

// splitmix64: the same sequence everywhere (basisu::rand uses the std:: distributions, which differ between standard libraries)
struct arith_test_rng
{
	uint64_t m_state;

	void seed(uint64_t s) { m_state = s; }

	uint64_t next64()
	{
		uint64_t z = (m_state += 0x9E3779B97F4A7C15ull);
		z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
		z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
		return z ^ (z >> 31);
	}

	uint32_t next32() { return (uint32_t)(next64() >> 32); }

	// [0, n), n >= 1
	uint32_t below(uint32_t n) { return (uint32_t)(((uint64_t)next32() * n) >> 32); }

	// [l, h]
	uint32_t range(uint32_t l, uint32_t h) { assert((h >= l) && ((h - l) < UINT32_MAX)); return l + below(h - l + 1); }

	bool chance(uint32_t percent) { return below(100) < percent; }

	bool one_in(uint32_t n) { return below(n) == 0; }
};

// The seed of one of an iteration's independent random streams
static uint64_t arith_test_seed(uint32_t seed, uint32_t iter, uint32_t stream)
{
	arith_test_rng r;
	r.seed(seed);
	r.seed(r.next64() ^ iter);
	r.seed(r.next64() ^ stream);
	return r.next64();
}

enum
{
	cATOpSym,			// arith_enc::encode(sym, data model) / arith_dec::decode_sym()
	cATOpBit,			// encode(bit, bit model) / decode_bit()
	cATOpRawBit,		// put_bit() / get_bit()
	cATOpBits,			// put_bits(val, 1..20) / get_bits()
	cATOpTruncBinary,	// put_truncated_binary(v, n) / decode_truncated_binary(n)
	cATOpRice,			// put_rice(v, m) / decode_rice(m)
	cATOpGamma,			// put_gamma(n, contexts) / decode_gamma(contexts)
	cATOpResetModel,	// data model reset(faster_update), then optionally prime() with its random prior (both sides)
	cATOpResetBitModel,	// bit model reset(), then optionally prime() with its random prior (both sides)
	cATOpXuastcRestart,	// init() the whole XUASTC LDR model set again and prime it (like a new stripe)
	cATOpTotal
};

static const char* const g_arith_test_op_names[cATOpTotal] = { "symbol", "bit model bit", "raw bit", "put_bits", "truncated binary", "rice", "gamma", "model reset", "bit model reset", "XUASTC restart" };

struct arith_test_op
{
	uint32_t m_kind;
	uint32_t m_aux;		// put_bits/rice: the bit count. Resets: bit 0 = faster_update, bit 1 = prime
	uint32_t m_index;	// data model, bit model or gamma contexts index
	uint32_t m_val;		// the issued value: what every decode must return
	uint32_t m_n;		// truncated binary: n
};

// The XUASTC LDR model set, in xuastc_ldr_prior_models order, as both coders declare it (see g_prior_hash_families in basisu_transcoder.cpp)
enum { cATXuastcDataFamilies = 14, cATXuastcBitModels = 14 };

static uint32_t arith_test_xuastc_family_size(uint32_t f)
{
	switch (f)
	{
	case 0: return 1;
	case 1: return 4;
	case 2: return astc_helpers::TOTAL_ENDPOINT_ISE_RANGES;
	case 3: return astc_helpers::TOTAL_WEIGHT_ISE_RANGES;
	case 4: return 8;
	case 5: return basist::astc_ldr_t::OTM_NUM_SUBSETS;
	case 6: return basist::astc_ldr_t::OTM_NUM_CCS;
	case 7: return basist::astc_ldr_t::OTM_NUM_GRID_SIZES;
	case 8: return basist::astc_ldr_t::OTM_NUM_GRID_ANISOS;
	case 9: return 1;
	case 10: return 1;
	case 11: return 2;
	case 12: return 1;
	default: return 4;
	}
}

static uint32_t arith_test_xuastc_num_syms(uint32_t f, uint32_t m)
{
	switch (f)
	{
	case 0: return (uint32_t)basist::astc_ldr_t::xuastc_mode::cMODE_TOTAL;
	case 1: return 256;
	case 2: return astc_helpers::get_ise_levels(astc_helpers::FIRST_VALID_ENDPOINT_ISE_RANGE + m);
	case 3: return astc_helpers::get_ise_levels(astc_helpers::FIRST_VALID_WEIGHT_ISE_RANGE + m);
	case 4: return basist::astc_ldr_t::OTM_NUM_CEMS;
	case 5: return basist::astc_ldr_t::OTM_NUM_SUBSETS;
	case 6: return basist::astc_ldr_t::OTM_NUM_CCS;
	case 7: return basist::astc_ldr_t::OTM_NUM_GRID_SIZES;
	case 8: return basist::astc_ldr_t::OTM_NUM_GRID_ANISOS;
	case 9: return 65;
	case 10: return 255;
	case 11: return m ? basist::astc_ldr_t::DCT_MEAN_LEVELS1 : basist::astc_ldr_t::DCT_MEAN_LEVELS0;
	case 12: return basist::astc_6x6_hdr::NUM_REUSE_XY_DELTAS;
	default: return basist::astc_ldr_t::cMaxConfigReuseNeighbors + 1;
	}
}

struct arith_test_model_desc
{
	uint32_t m_num_syms;		// 0 = never init()'ed (like a hybrid stripe's unused XUASTC weight models): never used
	uint32_t m_faster_update;
	uint32_t m_prior_ofs;		// UINT32_MAX = no random prior, else m_num_syms counts at arith_test_config::m_prior_counts[m_prior_ofs]
};

struct arith_test_config
{
	basisu::vector<arith_test_model_desc> m_models;	// the XUASTC LDR set (if any) comes first
	basisu::vector<uint16_t> m_prior_counts;
	uint32_t m_num_xuastc_models;					// 0 = no XUASTC LDR model set
	uint32_t m_family_ofs[cATXuastcDataFamilies];
	bool m_xuastc_primed;
	basisu::vector<uint16_t> m_bit_priors;			// c0, c1 per bit model (0, 0 = no prior). The XUASTC LDR set's 14 bit models come first, if any.
	uint32_t m_num_bit_models;
	uint32_t m_num_gamma_ctxs;
	uint32_t m_num_ops;
	uint32_t m_trailer;		// how the sync word after the operations is coded: 0 = no sync word, 1 = 2 x put_bits(16), 2 = 32 x put_bit(), 3 = 8 x put_bits(4)
};

struct arith_test_models
{
	basisu::vector<basist::arith::arith_data_model> m_data;
	basisu::vector<basist::arith::arith_bit_model> m_bits;
	basisu::vector<basist::arith::arith_gamma_contexts> m_gamma;
};

static const uint16_t g_arith_test_edge_sizes[] = { 2, 3, 4, 7, 8, 9, 10, 12, 15, 16, 17, 18, 31, 32, 33, 63, 64, 65, 127, 128, 129, 255, 256, 257, 511, 512, 513, 1023, 1024, 1025, 2047, 2048 };

// Alphabet sizes for every decode_sym() path: <= 8 symbols (count), 9..16 (one search step + count), > 16 (the decoder table, or the binary search
// with the tables off). arith_data_model::init() requires 2..ArithMaxSyms symbols.
static uint32_t arith_test_pick_num_syms(arith_test_rng& rng)
{
	const uint32_t r = rng.below(100);
	if (r < 15)
		return g_arith_test_edge_sizes[rng.below((uint32_t)(sizeof(g_arith_test_edge_sizes) / sizeof(g_arith_test_edge_sizes[0])))];
	if (r < 40)
		return rng.range(2, 8);
	if (r < 65)
		return rng.range(9, 16);
	if (r < 80)
		return rng.range(17, 64);
	if (r < 93)
		return rng.range(65, 512);
	return rng.range(513, basist::arith::ArithMaxSyms);
}

// A random valid prior for arith_data_model::prime(): n counts in [1, DMMaxCount / 4]
static void arith_test_make_prior(arith_test_rng& rng, uint32_t n, uint16_t* pCounts)
{
	const uint32_t max_count = basist::arith::DMMaxCount / 4;
	const uint32_t kind = rng.below(5);
	const uint32_t peak = rng.below(n);
	const uint32_t hi = 1u << rng.below(14);

	for (uint32_t i = 0; i < n; i++)
	{
		uint32_t c;
		switch (kind)
		{
		case 0: c = rng.range(1, hi); break;											// random
		case 1: c = (i == peak) ? max_count : 1; break;									// one symbol dominates
		case 2: c = (i == (n - 1)) ? hi : 1; break;										// the last symbol
		case 3: c = max_count >> basisu::minimum<uint32_t>(i, 13); break;				// geometric
		default: c = hi; break;															// flat, random strength
		}
		pCounts[i] = (uint16_t)basisu::clamp<uint32_t>(c, 1, max_count);
	}
}

// A symbol distribution: cumulative weights (m_cum[i] = w[0] + ... + w[i], total > 0), or a sweep 0, 1, ..., n - 1, 0, ...
struct arith_test_dist
{
	basisu::vector<uint32_t> m_cum;
	uint32_t m_sweep; // the sweep's next symbol, UINT32_MAX = not a sweep
};

static void arith_test_make_dist(arith_test_rng& rng, uint32_t n, arith_test_dist& d)
{
	static const uint32_t s_ratios[] = { 1, 3, 9, 99, 999, 9999, 999999 };

	const uint32_t max_w = 0x7FFFFFFFu / n; // the total fits in 31 bits
	const uint32_t kind = rng.below(13);
	const uint32_t ratio = s_ratios[rng.below((uint32_t)(sizeof(s_ratios) / sizeof(s_ratios[0])))];
	const uint32_t special = rng.below(n);

	d.m_cum.resize(n);
	d.m_sweep = UINT32_MAX;

	uint32_t* pW = d.m_cum.data(); // the weights, accumulated in place below
	for (uint32_t i = 0; i < n; i++)
		pW[i] = (kind == 7) || (kind == 8) || (kind == 10) || (kind == 11) ? 0 : 1;

	switch (kind)
	{
	case 1: // one symbol dominates (ratio:1 against all the others together)
	case 2: // the last symbol (decode_sym()'s last-symbol range end)
	case 3: // the first symbol
	{
		const uint32_t s = (kind == 1) ? special : ((kind == 2) ? (n - 1) : 0);
		pW[s] = (uint32_t)basisu::minimum<uint64_t>(max_w, (uint64_t)basisu::maximum<uint32_t>(n - 1, 1) * ratio);
		break;
	}
	case 4: // geometric, from the first symbol, the last, or both ends (like a DPCM residual)
	case 5:
	case 6:
	{
		const uint32_t r8 = rng.range(16, 252);
		uint32_t g = basisu::minimum<uint32_t>(max_w, 1u << 20);
		for (uint32_t i = 0; i < n; i++)
		{
			if (kind == 4)
				pW[i] = g;
			else if (kind == 5)
				pW[n - 1 - i] = g;
			else if (i <= (n >> 1))
			{
				pW[i] = g;
				pW[(n - i) % n] = g;
			}
			g = (g * r8) >> 8;
		}
		break;
	}
	case 7: // a single symbol (p = 1)
	{
		const uint32_t r = rng.below(3);
		pW[(r == 0) ? special : ((r == 1) ? 0 : (n - 1))] = 1;
		break;
	}
	case 8: // two symbols
	{
		const uint32_t a = rng.chance(50) ? 0 : special, b = rng.chance(50) ? (n - 1) : rng.below(n);
		pW[a] = rng.range(1, max_w);
		pW[b] += rng.range(1, max_w >> 1);
		break;
	}
	case 9: // random weights over a wide dynamic range
	{
		for (uint32_t i = 0; i < n; i++)
			pW[i] = rng.range(1, basisu::maximum<uint32_t>(1, basisu::minimum<uint32_t>(max_w, 1u << rng.below(21))));
		break;
	}
	case 10: // sparse: a random subset of the symbols
	{
		for (uint32_t i = 0; i < n; i++)
			pW[i] = rng.one_in(8) ? rng.range(1, 1000) : 0;
		pW[special] += 1;
		break;
	}
	case 11: // a bell around a random symbol
	{
		const uint32_t s = rng.range(1, n);
		for (uint32_t i = 0; i < n; i++)
		{
			const uint32_t dist = (i > special) ? (i - special) : (special - i);
			pW[i] = (dist < s) ? basisu::minimum<uint32_t>(max_w, (s - dist) * (s - dist)) : 0;
		}
		break;
	}
	case 12: // a sweep
		d.m_sweep = special;
		break;
	default: // uniform
		break;
	}

	uint32_t total = 0;
	for (uint32_t i = 0; i < n; i++)
	{
		total += pW[i];
		pW[i] = total;
	}
	assert(total);
}

static uint32_t arith_test_sample(arith_test_rng& rng, arith_test_dist& d)
{
	const uint32_t n = d.m_cum.size_u32();

	if (d.m_sweep != UINT32_MAX)
	{
		const uint32_t s = d.m_sweep;
		d.m_sweep = ((s + 1) == n) ? 0 : (s + 1);
		return s;
	}

	// the first symbol with m_cum[s] > t
	const uint32_t t = rng.below(d.m_cum[n - 1]);
	uint32_t lo = 0, hi = n - 1;
	while (lo < hi)
	{
		const uint32_t mid = (lo + hi) >> 1;
		if (d.m_cum[mid] > t)
			hi = mid;
		else
			lo = mid + 1;
	}
	return lo;
}

static void arith_test_make_config(arith_test_rng& rng, arith_test_config& cfg)
{
	cfg.m_models.resize(0);
	cfg.m_prior_counts.resize(0);
	cfg.m_bit_priors.resize(0);
	cfg.m_num_xuastc_models = 0;
	cfg.m_xuastc_primed = false;
	memset(cfg.m_family_ofs, 0, sizeof(cfg.m_family_ofs));

	// The real XUASTC LDR model set (25%), primed with the real priors (xuastc_ldr_prime_models()) or flat
	if (rng.chance(25))
	{
		cfg.m_xuastc_primed = rng.chance(75);

		// a hybrid stripe's decoder never init()s the raw weight DPCM and the DCT mean models
		const bool hybrid_style = rng.chance(25);

		for (uint32_t f = 0; f < cATXuastcDataFamilies; f++)
		{
			cfg.m_family_ofs[f] = cfg.m_models.size_u32();

			for (uint32_t m = 0; m < arith_test_xuastc_family_size(f); m++)
			{
				arith_test_model_desc d;
				d.m_num_syms = (hybrid_style && ((f == 3) || (f == 11))) ? 0 : arith_test_xuastc_num_syms(f, m);
				d.m_faster_update = (f == 1);
				d.m_prior_ofs = UINT32_MAX;
				cfg.m_models.push_back(d);
			}
		}

		cfg.m_num_xuastc_models = cfg.m_models.size_u32();
	}

	const uint32_t r = rng.below(100);
	const uint32_t num_random_models = cfg.m_num_xuastc_models ? rng.below(9) : ((r < 15) ? 1 : ((r < 60) ? rng.range(2, 8) : ((r < 90) ? rng.range(9, 64) : rng.range(65, 300))));

	for (uint32_t i = 0; i < num_random_models; i++)
	{
		arith_test_model_desc d;
		d.m_num_syms = arith_test_pick_num_syms(rng);
		d.m_faster_update = rng.chance(30);
		d.m_prior_ofs = UINT32_MAX;

		if (rng.chance(35))
		{
			d.m_prior_ofs = cfg.m_prior_counts.size_u32();
			cfg.m_prior_counts.resize(d.m_prior_ofs + d.m_num_syms);
			arith_test_make_prior(rng, d.m_num_syms, &cfg.m_prior_counts[d.m_prior_ofs]);
		}

		cfg.m_models.push_back(d);
	}

	const uint32_t first_bit_model = cfg.m_num_xuastc_models ? cATXuastcBitModels : 0;
	cfg.m_num_bit_models = first_bit_model + rng.range(cfg.m_num_xuastc_models ? 0 : 1, 8);
	cfg.m_bit_priors.resize(cfg.m_num_bit_models * 2);
	cfg.m_bit_priors.set_all(0);
	for (uint32_t i = first_bit_model; i < cfg.m_num_bit_models; i++)
	{
		if (rng.chance(30))
		{
			// c0, c1 >= 1, c0 + c1 < BMMaxCount
			const uint32_t c0 = rng.range(1, basist::arith::BMMaxCount - 2);
			const uint32_t c1 = rng.range(1, basist::arith::BMMaxCount - 1 - c0);
			cfg.m_bit_priors[i * 2 + 0] = (uint16_t)c0;
			cfg.m_bit_priors[i * 2 + 1] = (uint16_t)c1;
		}
	}

	cfg.m_num_gamma_ctxs = rng.range(1, 3);

	// Stream length: empty to millions of operations
	const uint32_t l = rng.below(1000);
	if (l < 30)
		cfg.m_num_ops = 0;
	else if (l < 150)
		cfg.m_num_ops = rng.range(1, 16);
	else if (l < 550)
		cfg.m_num_ops = rng.range(17, 2000);
	else if (l < 900)
		cfg.m_num_ops = rng.range(2001, 50000);
	else if (l < 990)
		cfg.m_num_ops = rng.range(50001, 400000);
	else
		cfg.m_num_ops = rng.range(400001, 4000000);

	// Varies the primitives at the end of the stream, so the decoder's last byte reads go through every renormalization path
	cfg.m_trailer = rng.below(4);
}

// The decoder side of the "wrong models" corruption: the same model count, other (random) alphabet sizes and options, no priors
static void arith_test_make_mismatched_config(arith_test_rng& rng, const arith_test_config& cfg, arith_test_config& out)
{
	out = cfg;
	out.m_num_xuastc_models = 0;
	out.m_xuastc_primed = false;
	out.m_bit_priors.set_all(0);

	for (uint32_t i = 0; i < out.m_models.size_u32(); i++)
	{
		if (out.m_models[i].m_num_syms)
		{
			out.m_models[i].m_num_syms = arith_test_pick_num_syms(rng);
			out.m_models[i].m_faster_update = rng.chance(50);
			out.m_models[i].m_prior_ofs = UINT32_MAX;
		}
	}
}

// (Re)init()s the XUASTC LDR model set and primes it with the real XUASTC LDR priors (if configured), like each stripe of both coders
static bool arith_test_init_xuastc_models(const arith_test_config& cfg, arith_test_models& m)
{
	for (uint32_t i = 0; i < cfg.m_num_xuastc_models; i++)
	{
		if (cfg.m_models[i].m_num_syms)
			m.m_data[i].init(cfg.m_models[i].m_num_syms, cfg.m_models[i].m_faster_update != 0);
		else
			m.m_data[i].clear();
	}

	for (uint32_t i = 0; i < cATXuastcBitModels; i++)
		m.m_bits[i].init();

	if (!cfg.m_xuastc_primed)
		return true;

	basist::arith::xuastc_ldr_prior_models p;
	p.m_pMode = &m.m_data[cfg.m_family_ofs[0]];
	p.m_pSolid_dpcm = &m.m_data[cfg.m_family_ofs[1]];
	p.m_pEndpoint_dpcm = &m.m_data[cfg.m_family_ofs[2]];
	p.m_pWeight_dpcm = &m.m_data[cfg.m_family_ofs[3]];
	p.m_pCEM = &m.m_data[cfg.m_family_ofs[4]];
	p.m_pSubset = &m.m_data[cfg.m_family_ofs[5]];
	p.m_pCCS = &m.m_data[cfg.m_family_ofs[6]];
	p.m_pGrid_size = &m.m_data[cfg.m_family_ofs[7]];
	p.m_pGrid_aniso = &m.m_data[cfg.m_family_ofs[8]];
	p.m_pDCT_run_len = &m.m_data[cfg.m_family_ofs[9]];
	p.m_pDCT_coeff_mag = &m.m_data[cfg.m_family_ofs[10]];
	p.m_pDCT_mean = &m.m_data[cfg.m_family_ofs[11]];
	p.m_pEndpoint_reuse_delta = &m.m_data[cfg.m_family_ofs[12]];
	p.m_pConfig_reuse = &m.m_data[cfg.m_family_ofs[13]];
	p.m_pIs_base_ofs = &m.m_bits[0];
	p.m_pUse_dpcm_endpoints = &m.m_bits[1];
	p.m_pUse_dct = &m.m_bits[2];
	p.m_pEndpoints_use_bc = &m.m_bits[6];
	p.m_pUse_part_hash = &m.m_bits[10];

	return basist::arith::xuastc_ldr_prime_models(p);
}

static bool arith_test_init_models(const arith_test_config& cfg, arith_test_models& m)
{
	m.m_data.resize(0);
	m.m_data.resize(cfg.m_models.size());
	for (uint32_t i = cfg.m_num_xuastc_models; i < cfg.m_models.size_u32(); i++)
	{
		const arith_test_model_desc& d = cfg.m_models[i];
		if (!d.m_num_syms) // an unused XUASTC LDR model, in a mismatched config
			continue;
		m.m_data[i].init(d.m_num_syms, d.m_faster_update != 0);
		if (d.m_prior_ofs != UINT32_MAX)
			m.m_data[i].prime(&cfg.m_prior_counts[d.m_prior_ofs]);
	}

	m.m_bits.resize(0);
	m.m_bits.resize(cfg.m_num_bit_models);
	for (uint32_t i = 0; i < cfg.m_num_bit_models; i++)
	{
		m.m_bits[i].init();
		if (cfg.m_bit_priors[i * 2])
			m.m_bits[i].prime(cfg.m_bit_priors[i * 2], cfg.m_bit_priors[i * 2 + 1]);
	}

	m.m_gamma.resize(0);
	m.m_gamma.resize(cfg.m_num_gamma_ctxs);

	return cfg.m_num_xuastc_models ? arith_test_init_xuastc_models(cfg, m) : true;
}

// Applies a reset operation to one side's models. Returns false if re-priming the XUASTC LDR set failed.
static bool arith_test_apply_reset(const arith_test_config& cfg, const arith_test_op& op, arith_test_models& m)
{
	if (op.m_kind == cATOpResetModel)
	{
		m.m_data[op.m_index].reset((op.m_aux & 1) != 0);
		const uint32_t prior_ofs = cfg.m_models[op.m_index].m_prior_ofs;
		if ((op.m_aux & 2) && (prior_ofs != UINT32_MAX))
			m.m_data[op.m_index].prime(&cfg.m_prior_counts[prior_ofs]);
	}
	else if (op.m_kind == cATOpResetBitModel)
	{
		m.m_bits[op.m_index].reset();
		if ((op.m_aux & 1) && (cfg.m_bit_priors[op.m_index * 2]))
			m.m_bits[op.m_index].prime(cfg.m_bit_priors[op.m_index * 2], cfg.m_bit_priors[op.m_index * 2 + 1]);
	}
	else if ((op.m_kind == cATOpXuastcRestart) && (cfg.m_num_xuastc_models))
		return arith_test_init_xuastc_models(cfg, m);
	return true;
}

static uint64_t arith_test_hash_models(const arith_test_models& m)
{
	uint64_t h = 0xcbf29ce484222325ull;
	for (uint32_t i = 0; i < m.m_data.size_u32(); i++)
		h = m.m_data[i].hash_state(h);
	for (uint32_t i = 0; i < m.m_bits.size_u32(); i++)
		h = m.m_bits[i].hash_state(h);
	for (uint32_t i = 0; i < m.m_gamma.size_u32(); i++)
	{
		for (uint32_t j = 0; j < basist::arith::cARITH_GAMMA_MAX_PREFIX_CTX; j++)
			h = m.m_gamma[i].m_ctx_prefix[j].hash_state(h);
		for (uint32_t j = 0; j < basist::arith::cARITH_GAMMA_MAX_TAIL_CTX; j++)
			h = m.m_gamma[i].m_ctx_tail[j].hash_state(h);
	}
	return h;
}

// The operation generator. The encoder and every decoder run their own copy, seeded identically, so they all see the same operations. Its draws
// never depend on decoded values.
struct arith_test_gen
{
	const arith_test_config* m_pCfg;
	arith_test_rng m_rng;
	uint32_t m_kind_cum[cATOpTotal];	// cumulative operation kind weights
	uint32_t m_switch_period, m_phase_period, m_bit_phase_period, m_fixed_put_bits;
	uint32_t m_cur_model, m_cur_bit_model;
	basisu::vector<uint32_t> m_usable;	// the data models with symbols
	basisu::vector<arith_test_dist> m_dists;	// per data model, drawn on first use
	basisu::vector<uint32_t> m_bit_p16;	// per bit model: P(1) * 65536, UINT32_MAX = not drawn yet

	void init(const arith_test_config& cfg, uint64_t seed)
	{
		static const uint32_t s_periods[] = { 1, 2, 16, 256, 4096, 0x40000000 };
		static const uint32_t s_phases[] = { 64, 1024, 16384, 262144, 0x40000000 };

		m_pCfg = &cfg;
		m_rng.seed(seed);

		m_usable.resize(0);
		for (uint32_t i = 0; i < cfg.m_models.size_u32(); i++)
			if (cfg.m_models[i].m_num_syms)
				m_usable.push_back(i);
		assert(m_usable.size());

		// 20%: data model symbols only
		const bool syms_only = m_rng.chance(20);

		uint32_t w[cATOpTotal];
		w[cATOpSym] = m_rng.range(50, 400) * 1000;
		w[cATOpBit] = syms_only ? 0 : (m_rng.below(60) * 1000);
		w[cATOpRawBit] = syms_only ? 0 : (m_rng.below(20) * 1000);
		w[cATOpBits] = syms_only ? 0 : (m_rng.below(30) * 1000);
		w[cATOpTruncBinary] = syms_only ? 0 : (m_rng.below(20) * 1000);
		w[cATOpRice] = syms_only ? 0 : (m_rng.below(10) * 1000);
		w[cATOpGamma] = syms_only ? 0 : (m_rng.below(20) * 1000);
		w[cATOpResetModel] = (syms_only || m_rng.chance(50)) ? 0 : m_rng.range(1, 300);
		w[cATOpResetBitModel] = (syms_only || m_rng.chance(50)) ? 0 : m_rng.range(1, 300);
		w[cATOpXuastcRestart] = ((!cfg.m_num_xuastc_models) || syms_only || m_rng.chance(50)) ? 0 : m_rng.range(1, 100);

		uint32_t total = 0;
		for (uint32_t i = 0; i < cATOpTotal; i++)
		{
			total += w[i];
			m_kind_cum[i] = total;
		}

		m_switch_period = s_periods[m_rng.below((uint32_t)(sizeof(s_periods) / sizeof(s_periods[0])))];
		m_phase_period = s_phases[m_rng.below((uint32_t)(sizeof(s_phases) / sizeof(s_phases[0])))];
		m_bit_phase_period = s_phases[m_rng.below((uint32_t)(sizeof(s_phases) / sizeof(s_phases[0])))];
		m_fixed_put_bits = m_rng.chance(50) ? m_rng.range(1, basist::arith::arith_enc::cMaxPutBitsLen) : 0;

		m_cur_model = m_usable[m_rng.below(m_usable.size_u32())];
		m_cur_bit_model = m_rng.below(cfg.m_num_bit_models);

		m_dists.resize(0);
		m_dists.resize(cfg.m_models.size());
		m_bit_p16.resize(cfg.m_num_bit_models);
		m_bit_p16.set_all(UINT32_MAX);
	}

	void next(arith_test_op& op)
	{
		const arith_test_config& cfg = *m_pCfg;

		const uint32_t t = m_rng.below(m_kind_cum[cATOpTotal - 1]);
		uint32_t kind = 0;
		while (m_kind_cum[kind] <= t)
			kind++;

		op.m_kind = kind;
		op.m_aux = 0;
		op.m_index = 0;
		op.m_val = 0;
		op.m_n = 0;

		switch (kind)
		{
		case cATOpSym:
		{
			if (m_rng.one_in(m_switch_period))
				m_cur_model = m_usable[m_rng.below(m_usable.size_u32())];

			const uint32_t n = cfg.m_models[m_cur_model].m_num_syms;
			arith_test_dist& d = m_dists[m_cur_model];
			if ((d.m_cum.empty()) || (m_rng.one_in(basisu::maximum<uint32_t>(m_phase_period, n * 4))))
				arith_test_make_dist(m_rng, n, d);

			op.m_index = m_cur_model;
			op.m_val = arith_test_sample(m_rng, d);
			break;
		}
		case cATOpBit:
		{
			if (m_rng.one_in(m_switch_period))
				m_cur_bit_model = m_rng.below(cfg.m_num_bit_models);

			uint32_t& p = m_bit_p16[m_cur_bit_model];
			if ((p == UINT32_MAX) || (m_rng.one_in(m_bit_phase_period)))
			{
				static const uint32_t s_probs[] = { 0, 65536, 32768, 64, 65472, 655, 64881 };
				p = m_rng.chance(30) ? m_rng.below(65537) : s_probs[m_rng.below((uint32_t)(sizeof(s_probs) / sizeof(s_probs[0])))];
			}

			op.m_index = m_cur_bit_model;
			op.m_val = (m_rng.below(65536) < p) ? 1 : 0;
			break;
		}
		case cATOpRawBit:
		{
			op.m_val = m_rng.next32() & 1;
			break;
		}
		case cATOpBits:
		{
			const uint32_t num_bits = m_fixed_put_bits ? m_fixed_put_bits : m_rng.range(1, basist::arith::arith_enc::cMaxPutBitsLen);
			const uint32_t mask = (1u << num_bits) - 1;
			const uint32_t r = m_rng.below(8);
			op.m_aux = num_bits;
			op.m_val = (r == 0) ? 0 : ((r == 1) ? mask : (m_rng.next32() & mask));
			break;
		}
		case cATOpTruncBinary:
		{
			// n in [2, 2^21): floor(log2(n)) + 1 <= 21 bits, put as up to 20 + 1 bits
			const uint32_t k = m_rng.range(1, 20);
			uint32_t n = (1u << k) | (m_rng.next32() & ((1u << k) - 1));
			if (m_rng.one_in(4))
				n = 1u << k;
			const uint32_t u = (1u << (k + 1)) - n; // the codes below u are k bits, the others k + 1
			const uint32_t r = m_rng.below(6);
			uint32_t v;
			if (r == 0)
				v = 0;
			else if (r == 1)
				v = n - 1;
			else if (r == 2)
				v = u - 1;
			else if (r == 3)
				v = basisu::minimum<uint32_t>(u, n - 1);
			else
				v = m_rng.below(n);
			op.m_n = n;
			op.m_val = v;
			break;
		}
		case cATOpRice:
		{
			// put_rice() allows quotients up to 64 (decode_rice() flags > 64 as corrupt)
			const uint32_t m = m_rng.range(1, basist::arith::arith_dec::cMaxGetBitsLen);
			const uint32_t q = m_rng.one_in(16) ? 64 : m_rng.below(1 + m_rng.below(65));
			op.m_aux = m;
			op.m_val = (q << m) | (m_rng.next32() & ((1u << m) - 1));
			break;
		}
		case cATOpGamma:
		{
			// n in [1, 2^17): put_gamma() codes up to floor(log2(n)) = 16
			const uint32_t k = m_rng.below(17);
			op.m_index = m_rng.below(cfg.m_num_gamma_ctxs);
			op.m_val = m_rng.one_in(8) ? ((2u << k) - 1) : ((1u << k) | (m_rng.next32() & ((1u << k) - 1)));
			break;
		}
		case cATOpResetModel:
		{
			op.m_index = m_usable[m_rng.below(m_usable.size_u32())];
			op.m_aux = m_rng.next32() & 3;
			break;
		}
		case cATOpResetBitModel:
		{
			op.m_index = m_rng.below(cfg.m_num_bit_models);
			op.m_aux = m_rng.next32() & 1;
			break;
		}
		default:
			break;
		}
	}
};

struct arith_test_stats
{
	uint64_t m_iters, m_ops, m_syms, m_stream_bytes, m_hash;
	uint64_t m_models, m_random_primed_models, m_xuastc_sets, m_xuastc_primed_sets, m_long_model_runs;
	uint64_t m_valid_decodes, m_valid_decoded_ops;
	uint64_t m_path_syms[4];	// decoded symbols: <= 8 symbols, 9..16, > 16 with the decoder tables, > 16 without (binary search)
	uint64_t m_kind_ops[cATOpTotal];	// decoded (and checked) values per operation kind, valid decodes
	uint64_t m_corrupt_decodes, m_corrupt_decoded_ops, m_corrupt_init_rejects;
	uint64_t m_corrupt_bits_range, m_corrupt_trunc_range, m_corrupt_gamma_zero, m_corrupt_flag_decodes;
	uint64_t m_table_toggles;	// set_use_dec_tables() switches mid-stream, valid decodes
	uint32_t m_max_ops;
	uint32_t m_failures;
	uint8_t m_size_coded[basist::arith::ArithMaxSyms + 1];	// alphabet sizes that coded at least one symbol
};

// Everything one decode needs from its iteration
struct arith_test_iter_info
{
	uint32_t m_seed, m_iter;
	uint64_t m_gen_seed;
	uint32_t m_sync_word;
	uint64_t m_enc_model_hash;
};

enum { cATTablesOn, cATTablesOff, cATTablesToggled };
static const char* const g_arith_test_table_modes[3] = { "on", "off", "toggled" };

static uint8_t* arith_test_exact_copy(const uint8_t* pData, size_t size)
{
	// exactly sized, so ASan catches any read past the end
	uint8_t* p = (uint8_t*)malloc(size ? size : 1);
	if ((p) && (size))
		memcpy(p, pData, size);
	return p;
}

// Decodes an iteration's stream from pBuf (buf_size bytes, an exactly sized heap block), regenerating the issued operations from cfg and the generator seed.
// valid: the buffer is the encoder's output (possibly followed by garbage): every decoded value, the sync word and the final state of every model must
// equal the issued/encoder's. !valid: a corrupted stream decoded with dec_cfg's models: decoded symbols must be in range, other values are only counted.
// Returns false on a failure (printed).
static bool arith_test_decode(const arith_test_iter_info& info, const char* pDesc, const arith_test_config& cfg, const arith_test_config& dec_cfg,
	uint32_t table_mode, uint64_t toggle_seed, const uint8_t* pBuf, size_t buf_size, bool valid, arith_test_stats& stats)
{
	arith_test_models models;
	if (!arith_test_init_models(dec_cfg, models))
	{
		printf("FAILED: -arith_random seed %u iteration %u, %s decode: XUASTC LDR model priming failed\n", info.m_seed, info.m_iter, pDesc);
		return false;
	}

	basist::arith::arith_dec dec;
	const bool init_status = dec.init(pBuf, buf_size);
	if (init_status != (buf_size >= basist::arith::ArithMinExpectedDataBufSize))
	{
		printf("FAILED: -arith_random seed %u iteration %u, %s decode: arith_dec::init() returned %u on a %llu byte buffer\n", info.m_seed, info.m_iter, pDesc,
			(uint32_t)init_status, (unsigned long long)buf_size);
		return false;
	}
	if (!init_status)
	{
		stats.m_corrupt_init_rejects++;
		return true;
	}

	bool tables = (table_mode != cATTablesOff);
	dec.set_use_dec_tables(tables);

	arith_test_rng toggle_rng;
	toggle_rng.seed(toggle_seed);
	static const uint32_t s_toggle_periods[] = { 2, 16, 256, 4096 };
	const uint32_t toggle_period = s_toggle_periods[toggle_rng.below(4)];

	arith_test_gen gen;
	gen.init(cfg, info.m_gen_seed);

	for (uint32_t op_index = 0; op_index < cfg.m_num_ops; op_index++)
	{
		arith_test_op op;
		gen.next(op);

		if ((table_mode == cATTablesToggled) && (toggle_rng.one_in(toggle_period)))
		{
			tables = !tables;
			dec.set_use_dec_tables(tables);
			if (valid)
				stats.m_table_toggles++;
		}

		uint32_t got = 0, num_syms = 0, path = 0;

		switch (op.m_kind)
		{
		case cATOpSym:
		{
			basist::arith::arith_data_model& dm = models.m_data[op.m_index];
			num_syms = dm.get_num_data_syms();

			// decode_sym()'s dispatch: a model has a decoder table if ArithUseDecTables and it has > ArithDecTableMinSyms symbols (arith_data_model::init()),
			// and decode_sym() uses it when the tables are on. Otherwise <= 8 symbols: the count path, <= 16: the 9..16 path, else the binary search.
			const bool has_table = basist::arith::ArithUseDecTables && (num_syms > basist::arith::ArithDecTableMinSyms);
			path = (has_table && tables) ? 2 : ((num_syms <= 8) ? 0 : ((num_syms <= 16) ? 1 : 3));

			got = dec.decode_sym(dm);

			if ((!valid) && (got >= num_syms))
			{
				printf("FAILED: -arith_random seed %u iteration %u, %s decode (tables %s): op %u: decode_sym() returned %u on a %u symbol model\n", info.m_seed,
					info.m_iter, pDesc, g_arith_test_table_modes[table_mode], op_index, got, num_syms);
				return false;
			}
			break;
		}
		case cATOpBit:
			got = dec.decode_bit(models.m_bits[op.m_index]);
			break;
		case cATOpRawBit:
			got = dec.get_bit();
			break;
		case cATOpBits:
			got = dec.get_bits(op.m_aux);
			if ((!valid) && (got >> op.m_aux))
				stats.m_corrupt_bits_range++;
			break;
		case cATOpTruncBinary:
			got = dec.decode_truncated_binary(op.m_n);
			if ((!valid) && (got >= op.m_n))
				stats.m_corrupt_trunc_range++;
			break;
		case cATOpRice:
			got = dec.decode_rice(op.m_aux);
			break;
		case cATOpGamma:
			got = dec.decode_gamma(models.m_gamma[op.m_index]);
			if ((!valid) && (!got))
				stats.m_corrupt_gamma_zero++;
			break;
		default:
			if (!arith_test_apply_reset(dec_cfg, op, models))
			{
				printf("FAILED: -arith_random seed %u iteration %u, %s decode: op %u: XUASTC LDR model priming failed\n", info.m_seed, info.m_iter, pDesc, op_index);
				return false;
			}
			if (valid)
				stats.m_kind_ops[op.m_kind]++;
			continue;
		}

		if ((valid) && (got != op.m_val))
		{
			printf("FAILED: -arith_random seed %u iteration %u, %s decode (tables %s, currently %s): op %u of %u (%s", info.m_seed, info.m_iter, pDesc,
				g_arith_test_table_modes[table_mode], tables ? "on" : "off", op_index, cfg.m_num_ops, g_arith_test_op_names[op.m_kind]);
			if (op.m_kind == cATOpSym)
				printf(", model %u, %u symbols", op.m_index, num_syms);
			else if ((op.m_kind == cATOpBits) || (op.m_kind == cATOpRice))
				printf(", %u bits", op.m_aux);
			else if (op.m_kind == cATOpTruncBinary)
				printf(", n %u", op.m_n);
			else if ((op.m_kind == cATOpBit) || (op.m_kind == cATOpGamma))
				printf(", model %u", op.m_index);
			printf("): expected %u, decoded %u\n", op.m_val, got);
			printf("  rerun just this iteration: basisu_test -arith_random %u 1 %u\n", info.m_seed, info.m_iter);
			return false;
		}

		// counted only once the value checked out
		if (valid)
		{
			stats.m_kind_ops[op.m_kind]++;
			if (op.m_kind == cATOpSym)
				stats.m_path_syms[path]++;
		}
	}

	if (valid)
	{
		uint32_t sync_word = 0;
		if (cfg.m_trailer == 1)
		{
			const uint32_t sync_hi = dec.get_bits(16);
			sync_word = (sync_hi << 16) | dec.get_bits(16);
		}
		else if (cfg.m_trailer == 2)
		{
			for (uint32_t i = 0; i < 32; i++)
				sync_word = (sync_word << 1) | dec.get_bit();
		}
		else if (cfg.m_trailer == 3)
		{
			for (uint32_t i = 0; i < 8; i++)
				sync_word = (sync_word << 4) | dec.get_bits(4);
		}
		const uint32_t expected_sync_word = cfg.m_trailer ? info.m_sync_word : 0;
		const uint64_t model_hash = arith_test_hash_models(models);

		if ((sync_word != expected_sync_word) || (model_hash != info.m_enc_model_hash) || (dec.corrupt()))
		{
			printf("FAILED: -arith_random seed %u iteration %u, %s decode (tables %s): after %u ops: sync word 0x%08X (expected 0x%08X), model state hash 0x%016llX "
				"(encoder's 0x%016llX), corrupt flag %u\n", info.m_seed, info.m_iter, pDesc, g_arith_test_table_modes[table_mode], cfg.m_num_ops, sync_word, expected_sync_word,
				(unsigned long long)model_hash, (unsigned long long)info.m_enc_model_hash, (uint32_t)dec.corrupt());
			printf("  rerun just this iteration: basisu_test -arith_random %u 1 %u\n", info.m_seed, info.m_iter);
			return false;
		}

		stats.m_valid_decodes++;
		stats.m_valid_decoded_ops += cfg.m_num_ops;
	}
	else
	{
		if (dec.corrupt())
			stats.m_corrupt_flag_decodes++;

		stats.m_corrupt_decodes++;
		stats.m_corrupt_decoded_ops += cfg.m_num_ops;
	}

	return true;
}

// One iteration: draws the models and the stream, encodes it, decodes it 4 ways (tables on, off, toggled, and with trailing garbage), then decodes corrupted copies.
static bool arith_test_iteration(uint32_t seed, uint32_t iter, arith_test_stats& stats)
{
	arith_test_rng cfg_rng;
	cfg_rng.seed(arith_test_seed(seed, iter, 0));

	arith_test_config cfg;
	arith_test_make_config(cfg_rng, cfg);

	arith_test_iter_info info;
	info.m_seed = seed;
	info.m_iter = iter;
	info.m_gen_seed = arith_test_seed(seed, iter, 1);
	info.m_sync_word = (uint32_t)arith_test_seed(seed, iter, 2);

	// Encode
	arith_test_models models;
	if (!arith_test_init_models(cfg, models))
	{
		printf("FAILED: -arith_random seed %u iteration %u: XUASTC LDR model priming failed\n", seed, iter);
		return false;
	}

	basisu::vector<uint32_t> model_syms(cfg.m_models.size());
	model_syms.set_all(0);

	basist::arith::arith_enc enc;
	enc.init(1024 + cfg.m_num_ops);

	{
		arith_test_gen gen;
		gen.init(cfg, info.m_gen_seed);

		for (uint32_t op_index = 0; op_index < cfg.m_num_ops; op_index++)
		{
			arith_test_op op;
			gen.next(op);

			switch (op.m_kind)
			{
			case cATOpSym:
				enc.encode(op.m_val, models.m_data[op.m_index]);
				model_syms[op.m_index]++;
				stats.m_size_coded[cfg.m_models[op.m_index].m_num_syms] = 1;
				break;
			case cATOpBit:
				enc.encode(op.m_val, models.m_bits[op.m_index]);
				break;
			case cATOpRawBit:
				enc.put_bit(op.m_val);
				break;
			case cATOpBits:
				enc.put_bits(op.m_val, op.m_aux);
				break;
			case cATOpTruncBinary:
				enc.put_truncated_binary(op.m_val, op.m_n);
				break;
			case cATOpRice:
				enc.put_rice(op.m_val, op.m_aux);
				break;
			case cATOpGamma:
				enc.put_gamma(op.m_val, models.m_gamma[op.m_index]);
				break;
			default:
				if (!arith_test_apply_reset(cfg, op, models))
				{
					printf("FAILED: -arith_random seed %u iteration %u: op %u: XUASTC LDR model priming failed\n", seed, iter, op_index);
					return false;
				}
				break;
			}
		}
	}

	// the sync word (if any), then flush
	if (cfg.m_trailer == 1)
	{
		enc.put_bits(info.m_sync_word >> 16, 16);
		enc.put_bits(info.m_sync_word & 0xFFFF, 16);
	}
	else if (cfg.m_trailer == 2)
	{
		for (uint32_t i = 0; i < 32; i++)
			enc.put_bit((info.m_sync_word >> (31 - i)) & 1);
	}
	else if (cfg.m_trailer == 3)
	{
		for (uint32_t i = 0; i < 8; i++)
			enc.put_bits((info.m_sync_word >> (28 - i * 4)) & 15, 4);
	}
	enc.flush();

	info.m_enc_model_hash = arith_test_hash_models(models);

	const basisu::uint8_vec& stream = enc.get_data_buf();

	stats.m_iters++;
	stats.m_ops += cfg.m_num_ops;
	stats.m_stream_bytes += stream.size();
	stats.m_hash = hash_fnv1a64(stream.data(), stream.size(), stats.m_hash);
	stats.m_max_ops = basisu::maximum(stats.m_max_ops, cfg.m_num_ops);
	stats.m_models += cfg.m_models.size();
	for (uint32_t i = 0; i < cfg.m_models.size_u32(); i++)
	{
		stats.m_syms += model_syms[i];
		if (model_syms[i] >= 65536)
			stats.m_long_model_runs++;
		if (cfg.m_models[i].m_prior_ofs != UINT32_MAX)
			stats.m_random_primed_models++;
	}
	if (cfg.m_num_xuastc_models)
	{
		stats.m_xuastc_sets++;
		if (cfg.m_xuastc_primed)
			stats.m_xuastc_primed_sets++;
	}

	arith_test_rng dec_rng;
	dec_rng.seed(arith_test_seed(seed, iter, 3));

	// Valid stream decodes: tables on, off, toggled at random points, and (random table mode) from a buffer with 1-64 garbage bytes after the stream.
	// All 4 run (and report their first mismatch) even if one fails.
	bool valid_decodes_ok = true;
	for (uint32_t pass = 0; pass < 4; pass++)
	{
		uint8_t* pBuf;
		size_t buf_size = stream.size();
		uint32_t table_mode = pass;

		if (pass < 3)
			pBuf = arith_test_exact_copy(stream.data(), buf_size);
		else
		{
			table_mode = dec_rng.below(3);
			buf_size += dec_rng.range(1, 64);
			pBuf = (uint8_t*)malloc(buf_size);
			if (pBuf)
			{
				memcpy(pBuf, stream.data(), stream.size());
				for (size_t i = stream.size(); i < buf_size; i++)
					pBuf[i] = (uint8_t)dec_rng.next32();
			}
		}

		if (!pBuf)
		{
			printf("FAILED: out of memory\n");
			return false;
		}

		const uint64_t toggle_seed = dec_rng.next64();
		const bool status = arith_test_decode(info, (pass < 3) ? "valid" : "valid + trailing garbage", cfg, cfg, table_mode, toggle_seed, pBuf, buf_size, true, stats);
		free(pBuf);

		if (!status)
			valid_decodes_ok = false;
	}

	if (!valid_decodes_ok)
		return false;

	// Robustness: decode corrupted copies (must not crash, hang, assert or read out of bounds, and decoded symbols must be in range)
	const uint32_t num_corrupt = (cfg.m_num_ops > 400000) ? 2 : 4;
	for (uint32_t c = 0; c < num_corrupt; c++)
	{
		const uint32_t kind = dec_rng.below(6);
		const size_t size = stream.size();

		basisu::uint8_vec buf;
		const arith_test_config* pDec_cfg = &cfg;
		arith_test_config mismatched_cfg;

		switch (kind)
		{
		case 0: // flip 1-8 bits
		{
			buf = stream;
			const uint32_t num_flips = dec_rng.range(1, 8);
			for (uint32_t i = 0; i < num_flips; i++)
			{
				const uint32_t bit_ofs = dec_rng.below((uint32_t)(size * 8));
				buf[bit_ofs >> 3] ^= (uint8_t)(1u << (bit_ofs & 7));
			}
			break;
		}
		case 1: // truncate (including to < 5 bytes, which arith_dec::init() must reject)
		{
			buf = stream;
			buf.resize(dec_rng.below((uint32_t)size));
			break;
		}
		case 2: // random garbage
		{
			buf.resize(dec_rng.below((uint32_t)(size * 2 + 64)));
			for (uint32_t i = 0; i < buf.size_u32(); i++)
				buf[i] = (uint8_t)dec_rng.next32();
			break;
		}
		case 3: // overwrite a run of bytes with random bytes, 0 or 0xFF
		{
			buf = stream;
			const uint32_t start = dec_rng.below((uint32_t)size);
			const uint32_t len = dec_rng.range(1, basisu::minimum<uint32_t>((uint32_t)size - start, 64));
			const uint32_t fill = dec_rng.below(3);
			for (uint32_t i = start; i < (start + len); i++)
				buf[i] = (fill == 0) ? (uint8_t)dec_rng.next32() : ((fill == 1) ? 0 : 0xFF);
			break;
		}
		case 4: // a constant buffer
		{
			static const uint8_t s_fills[] = { 0x00, 0xFF, 0x80, 0x7F };
			buf.resize(dec_rng.below((uint32_t)(size + 64)));
			if (buf.size())
				memset(buf.data(), s_fills[dec_rng.below(4)], buf.size());
			break;
		}
		default: // the valid stream, decoded with the wrong models
		{
			buf = stream;
			arith_test_make_mismatched_config(dec_rng, cfg, mismatched_cfg);
			pDec_cfg = &mismatched_cfg;
			break;
		}
		}

		uint8_t* pBuf = arith_test_exact_copy(buf.data(), buf.size());
		if (!pBuf)
		{
			printf("FAILED: out of memory\n");
			return false;
		}

		static const char* const s_corrupt_names[6] = { "corrupt (bit flips)", "corrupt (truncated)", "corrupt (garbage)", "corrupt (overwritten run)", "corrupt (constant)", "corrupt (wrong models)" };
		const uint32_t table_mode = dec_rng.below(3);
		const uint64_t toggle_seed = dec_rng.next64();
		const bool status = arith_test_decode(info, s_corrupt_names[kind], cfg, *pDec_cfg, table_mode, toggle_seed, pBuf, buf.size(), false, stats);
		free(pBuf);

		if (!status)
		{
			printf("  rerun just this iteration: basisu_test -arith_random %u 1 %u\n", seed, iter);
			return false;
		}
	}

	return true;
}

// Seconds since the first call, from a monotonic clock (the wall clock can step, e.g. under WSL)
static double arith_test_secs()
{
	static const std::chrono::steady_clock::time_point s_start = std::chrono::steady_clock::now();
	return std::chrono::duration<double>(std::chrono::steady_clock::now() - s_start).count();
}

// -arith_random / -arith_random_secs: runs iterations first_iter, first_iter + 1, ... (num_iters of them, or until max_secs have passed if max_secs > 0).
// Each iteration's seed and number go to stderr first ('\r'-separated, stderr is unbuffered), so a crash or a hang inside the coder leaves the iteration
// to rerun visible. Failure reports go to stdout, flushed per failing iteration.
static bool test_arith_random(uint32_t seed, uint32_t num_iters, uint32_t first_iter, double max_secs)
{
	arith_test_stats* pStats = (arith_test_stats*)calloc(1, sizeof(arith_test_stats));
	if (!pStats)
		return false;
	arith_test_stats& stats = *pStats;
	stats.m_hash = 0xcbf29ce484222325ull;

	const double start_secs = arith_test_secs();
	double next_progress_secs = 60.0;
	uint32_t first_failed_iter = UINT32_MAX;
	uint32_t num_run = 0;

	for (uint32_t i = 0; ; i++)
	{
		if (max_secs > 0.0)
		{
			if ((i) && ((arith_test_secs() - start_secs) >= max_secs))
				break;
		}
		else if (i >= num_iters)
			break;

		// the iteration number must not wrap
		if (((uint64_t)first_iter + i) > UINT32_MAX)
			break;

		const uint32_t iter = first_iter + i;
		num_run++;
		fprintf(stderr, "\r-arith_random: seed %u iteration %u ", seed, iter);
		fflush(stderr);
		if (!arith_test_iteration(seed, iter, stats))
		{
			// flushed now (on a new line after the stderr iteration line): the report reaches a redirected log even if a later iteration crashes or hangs
			fprintf(stderr, "\n");
			fflush(stdout);

			if (first_failed_iter == UINT32_MAX)
				first_failed_iter = iter;
			// keep going for a few more failures, then stop
			if (++stats.m_failures >= 8)
				break;
		}

		if ((max_secs > 0.0) && ((arith_test_secs() - start_secs) >= next_progress_secs))
		{
			fprintf(stderr, "\n");
			printf("-arith_random progress: %.0f secs, %llu iterations, %llu ops, %llu failures\n", arith_test_secs() - start_secs, (unsigned long long)stats.m_iters,
				(unsigned long long)stats.m_ops, (unsigned long long)stats.m_failures);
			fflush(stdout);
			next_progress_secs += 60.0;
		}
	}

	const double secs = arith_test_secs() - start_secs;
	fprintf(stderr, "\n");

	uint32_t num_sizes = 0;
	for (uint32_t i = 2; i <= basist::arith::ArithMaxSyms; i++)
		num_sizes += stats.m_size_coded[i];

	printf("Models: %llu (%llu with random priors, %llu XUASTC LDR model sets, %llu of them primed), %llu models coded >= 65536 symbols in one stream\n",
		(unsigned long long)stats.m_models, (unsigned long long)stats.m_random_primed_models, (unsigned long long)stats.m_xuastc_sets,
		(unsigned long long)stats.m_xuastc_primed_sets, (unsigned long long)stats.m_long_model_runs);
	printf("Alphabet sizes coded: %u of %u (2: %u, 8: %u, 9: %u, 16: %u, 17: %u, 2048: %u)\n", num_sizes, basist::arith::ArithMaxSyms - 1, stats.m_size_coded[2],
		stats.m_size_coded[8], stats.m_size_coded[9], stats.m_size_coded[16], stats.m_size_coded[17], stats.m_size_coded[basist::arith::ArithMaxSyms]);
	printf("Valid decodes: %llu, %llu ops, every decoded value checked against the issued one: symbols %llu, bit model bits %llu, raw bits %llu, put_bits %llu, "
		"truncated binary %llu, rice %llu, gamma %llu (and %llu model resets, %llu bit model resets, %llu XUASTC restarts replayed; %llu mid-stream decoder table toggles)\n",
		(unsigned long long)stats.m_valid_decodes, (unsigned long long)stats.m_valid_decoded_ops, (unsigned long long)stats.m_kind_ops[cATOpSym],
		(unsigned long long)stats.m_kind_ops[cATOpBit], (unsigned long long)stats.m_kind_ops[cATOpRawBit], (unsigned long long)stats.m_kind_ops[cATOpBits],
		(unsigned long long)stats.m_kind_ops[cATOpTruncBinary], (unsigned long long)stats.m_kind_ops[cATOpRice], (unsigned long long)stats.m_kind_ops[cATOpGamma],
		(unsigned long long)stats.m_kind_ops[cATOpResetModel], (unsigned long long)stats.m_kind_ops[cATOpResetBitModel], (unsigned long long)stats.m_kind_ops[cATOpXuastcRestart],
		(unsigned long long)stats.m_table_toggles);
	printf("Corrupt decodes: %llu, %llu ops, %llu rejected by init() (< 5 bytes); out of range values (allowed on corrupt input): get_bits() %llu, "
		"truncated binary %llu, gamma 0 %llu; decodes ending with the corrupt() flag set (by decode_rice()) %llu\n", (unsigned long long)stats.m_corrupt_decodes, (unsigned long long)stats.m_corrupt_decoded_ops,
		(unsigned long long)stats.m_corrupt_init_rejects, (unsigned long long)stats.m_corrupt_bits_range, (unsigned long long)stats.m_corrupt_trunc_range,
		(unsigned long long)stats.m_corrupt_gamma_zero, (unsigned long long)stats.m_corrupt_flag_decodes);
	if (first_failed_iter != UINT32_MAX)
		printf("First failing iteration: %u\n", first_failed_iter);

	// Coverage guard (runs of >= 256 iterations; single iteration reruns skip it): the run fails if it didn't exercise every decode_sym() path, the edge
	// alphabet sizes, and at least 1M checked symbols. The table path needs the decoder tables compiled in (the ArithUseDecTables profile switch).
	bool coverage_ok = true;
	const uint64_t checked_syms = stats.m_path_syms[0] + stats.m_path_syms[1] + stats.m_path_syms[2] + stats.m_path_syms[3];
	if (num_run >= 256)
	{
		static const uint16_t s_required_sizes[] = { 2, 8, 9, 16, 17, basist::arith::ArithMaxSyms };
		for (uint32_t i = 0; i < (uint32_t)(sizeof(s_required_sizes) / sizeof(s_required_sizes[0])); i++)
		{
			if (!stats.m_size_coded[s_required_sizes[i]])
			{
				printf("FAILED: -arith_random coverage: no symbols were coded with a %u symbol model\n", s_required_sizes[i]);
				coverage_ok = false;
			}
		}
		for (uint32_t i = 0; i < 4; i++)
		{
			if (!stats.m_path_syms[i])
			{
				printf("FAILED: -arith_random coverage: no symbols were decoded by decode_sym() path %u (<= 8, 9..16, > 16 table, > 16 binary search)%s\n", i,
					((i == 2) && (!basist::arith::ArithUseDecTables)) ? ": ArithUseDecTables is false in this build" : "");
				coverage_ok = false;
			}
		}
		for (uint32_t k = 0; k < cATOpTotal; k++)
		{
			if (!stats.m_kind_ops[k])
			{
				printf("FAILED: -arith_random coverage: no %s operations were decoded\n", g_arith_test_op_names[k]);
				coverage_ok = false;
			}
		}
		if ((!stats.m_table_toggles) || (!stats.m_corrupt_decodes))
		{
			printf("FAILED: -arith_random coverage: %llu mid-stream decoder table toggles, %llu corrupt stream decodes\n", (unsigned long long)stats.m_table_toggles,
				(unsigned long long)stats.m_corrupt_decodes);
			coverage_ok = false;
		}
		if (checked_syms < 1000000)
		{
			printf("FAILED: -arith_random coverage: only %llu symbols were decoded and checked\n", (unsigned long long)checked_syms);
			coverage_ok = false;
		}
	}
	else
		printf("(coverage guard skipped: fewer than 256 iterations)\n");

	const bool passed = (!stats.m_failures) && (num_run > 0) && (stats.m_iters == num_run) && (coverage_ok);

	uint64_t other_values = 0;
	for (uint32_t k = cATOpBit; k <= cATOpGamma; k++)
		other_values += stats.m_kind_ops[k];

	printf("-arith_random: seed %u, iterations %u..%u (%u), %llu ops encoded (%llu symbols), max %u ops, %llu stream bytes, stream hash 0x%016llX; "
		"decoded+checked symbols (4 decodes per stream): <= 8 syms %llu, 9..16 syms %llu, > 16 table %llu, > 16 search %llu; other decoded+checked values %llu; corrupt decodes %llu; coverage %s; "
		"%u failures, %.1f secs: %s\n", seed, first_iter, first_iter + num_run - 1, num_run, (unsigned long long)stats.m_ops, (unsigned long long)stats.m_syms,
		stats.m_max_ops, (unsigned long long)stats.m_stream_bytes, (unsigned long long)stats.m_hash, (unsigned long long)stats.m_path_syms[0],
		(unsigned long long)stats.m_path_syms[1], (unsigned long long)stats.m_path_syms[2], (unsigned long long)stats.m_path_syms[3],
		(unsigned long long)other_values, (unsigned long long)stats.m_corrupt_decodes, (num_run >= 256) ? (coverage_ok ? "OK" : "FAILED") : "not checked", stats.m_failures, secs, passed ? "PASSED" : "FAILED");

	free(pStats);
	return passed;
}

// ---- -miniz: deterministic miniz inflate/deflate regression test --------------------------------------------

namespace
{
	static const uint8_t MINIZ_GUARD_BYTE = 0xA5;
	static const size_t MINIZ_GUARD_LEN = 64;

	struct miniz_guarded_buf
	{
		uint8_vec m_storage;
		size_t m_align_ofs;
		size_t m_payload_len;

		void alloc(size_t payload_len, size_t align_ofs)
		{
			m_align_ofs = align_ofs;
			m_payload_len = payload_len;
			m_storage.resize(MINIZ_GUARD_LEN + align_ofs + payload_len + MINIZ_GUARD_LEN);
			memset(m_storage.data(), MINIZ_GUARD_BYTE, m_storage.size());
		}

		uint8_t* ptr() { return m_storage.data() + MINIZ_GUARD_LEN + m_align_ofs; }
		const uint8_t* ptr() const { return m_storage.data() + MINIZ_GUARD_LEN + m_align_ofs; }

		bool check_guards() const
		{
			const size_t lead = MINIZ_GUARD_LEN + m_align_ofs;
			for (size_t i = 0; i < lead; i++)
			{
				if (m_storage[i] != MINIZ_GUARD_BYTE)
					return false;
			}
			const size_t trail_start = lead + m_payload_len;
			for (size_t i = trail_start; i < m_storage.size(); i++)
			{
				if (m_storage[i] != MINIZ_GUARD_BYTE)
					return false;
			}
			return true;
		}
	};

	// Minimal RFC 1951 raw DEFLATE emitter (stored block + fixed-Huffman block) used to construct
	// exact wrapping ring-buffer matches at arbitrary (dist, len) pairs without relying on compressor heuristics.
	struct miniz_deflate_writer
	{
		uint8_vec m_bytes;
		uint32_t m_bit_buf = 0;
		uint32_t m_bit_cnt = 0;

		void put_bits_lsb(uint32_t val, uint32_t n)
		{
			m_bit_buf |= (val << m_bit_cnt);
			m_bit_cnt += n;
			while (m_bit_cnt >= 8)
			{
				m_bytes.push_back((uint8_t)(m_bit_buf & 0xFF));
				m_bit_buf >>= 8;
				m_bit_cnt -= 8;
			}
		}

		void put_bits_msb(uint32_t val, uint32_t n)
		{
			uint32_t rev = 0;
			for (uint32_t i = 0; i < n; i++)
				rev = (rev << 1) | ((val >> i) & 1U);
			put_bits_lsb(rev, n);
		}

		void flush_to_byte()
		{
			if (m_bit_cnt)
			{
				m_bytes.push_back((uint8_t)(m_bit_buf & 0xFF));
				m_bit_buf = 0;
				m_bit_cnt = 0;
			}
		}

		void emit_stored_block(const uint8_t* pData, size_t len, bool is_final)
		{
			size_t ofs = 0;
			while (ofs < len)
			{
				const size_t chunk = minimum<size_t>(len - ofs, 65535);
				const bool last_chunk = is_final && ((ofs + chunk) == len);
				put_bits_lsb(last_chunk ? 1U : 0U, 1);
				put_bits_lsb(0U, 2); // BTYPE = 00 (stored)
				flush_to_byte();
				const uint16_t l16 = (uint16_t)chunk;
				const uint16_t nl16 = (uint16_t)(~l16);
				m_bytes.push_back((uint8_t)(l16 & 0xFF));
				m_bytes.push_back((uint8_t)(l16 >> 8));
				m_bytes.push_back((uint8_t)(nl16 & 0xFF));
				m_bytes.push_back((uint8_t)(nl16 >> 8));
				for (size_t i = 0; i < chunk; i++)
					m_bytes.push_back(pData[ofs + i]);
				ofs += chunk;
			}
		}

		void emit_fixed_lit_len(uint32_t sym)
		{
			if (sym <= 143)
				put_bits_msb(0x30U + sym, 8);
			else if (sym <= 255)
				put_bits_msb(0x190U + (sym - 144U), 9);
			else if (sym <= 279)
				put_bits_msb(sym - 256U, 7);
			else
				put_bits_msb(0xC0U + (sym - 280U), 8);
		}

		void emit_fixed_match(uint32_t match_len, uint32_t dist)
		{
			static const uint16_t s_len_base[29] = {
				3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
				35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258
			};
			static const uint8_t s_len_extra[29] = {
				0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
				3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0
			};
			uint32_t lcode = 28;
			if (match_len < 258U)
			{
				for (uint32_t i = 0; i < 28; i++)
				{
					const uint32_t lmax = s_len_base[i] + ((1U << s_len_extra[i]) - 1U);
					if (match_len <= lmax)
					{
						lcode = i;
						break;
					}
				}
			}
			emit_fixed_lit_len(257U + lcode);
			if (s_len_extra[lcode])
				put_bits_lsb(match_len - s_len_base[lcode], s_len_extra[lcode]);

			uint32_t dcode = 0, dbase = 1, dextra = 0;
			if (dist <= 4)
			{
				dcode = dist - 1U;
				dbase = dist;
			}
			else
			{
				for (uint32_t i = 4; i < 30; i++)
				{
					const uint32_t eb = (i - 2U) >> 1U;
					const uint32_t b = 1U + ((2U + (i & 1U)) << eb);
					const uint32_t hi = b + ((1U << eb) - 1U);
					if (dist <= hi)
					{
						dcode = i;
						dbase = b;
						dextra = eb;
						break;
					}
				}
			}
			put_bits_msb(dcode, 5);
			if (dextra)
				put_bits_lsb(dist - dbase, dextra);
		}
	};

	static uint32_t miniz_lcg_next(uint32_t& state)
	{
		state = state * 1664525U + 1013904223U;
		return state;
	}

	static void fill_deterministic_miniz_payload(uint8_vec& out, size_t len, uint32_t seed)
	{
		out.resize(len);
		uint32_t st = seed;
		for (size_t i = 0; i < len; i++)
		{
			const uint32_t zone = (uint32_t)((i / 512) % 5);
			if (zone == 0)
				out[i] = (uint8_t)(miniz_lcg_next(st) >> 24);
			else if (zone == 1)
				out[i] = (uint8_t)((i * 7U + (i >> 4)) & 0xFFU);
			else if (zone == 2)
				out[i] = (uint8_t)('A' + ((i ^ (i >> 3)) & 15U));
			else if (zone == 3)
				out[i] = (uint8_t)((i & 31U) < 12U ? 0x55U : ((miniz_lcg_next(st) >> 24) & 0x3FU));
			else
				out[i] = (i >= 32763) ? out[i - 32763] : (uint8_t)(miniz_lcg_next(st) >> 24);
		}
	}

	// Decompresses raw/zlib stream via low-level tinfl_decompress() with a wrapping 32 KiB ring buffer
	// shifted to align_ofs (+0..+3) and bracketed by 0xA5 guard bands.
	static bool inflate_wrapping_tinfl(const uint8_t* pComp, size_t comp_len, bool zlib_header,
		size_t in_align_ofs, size_t dict_align_ofs, uint8_vec& out)
	{
		miniz_guarded_buf in_buf, dict_buf;
		in_buf.alloc(comp_len, in_align_ofs);
		if (comp_len)
			memcpy(in_buf.ptr(), pComp, comp_len);
		dict_buf.alloc(TINFL_LZ_DICT_SIZE, dict_align_ofs);

		buminiz::tinfl_decompressor decomp;
		tinfl_init(&decomp);

		out.resize(0);
		size_t in_ofs = 0;
		size_t dict_ofs = 0;
		const buminiz::mz_uint32 base_flags = zlib_header ? (buminiz::mz_uint32)buminiz::TINFL_FLAG_PARSE_ZLIB_HEADER : 0U;

		for (uint32_t iter = 0; iter < 65536; iter++)
		{
			size_t in_bytes = comp_len - in_ofs;
			size_t out_bytes = TINFL_LZ_DICT_SIZE - dict_ofs;
			const buminiz::tinfl_status st = buminiz::tinfl_decompress(&decomp,
				in_buf.ptr() + in_ofs, &in_bytes,
				dict_buf.ptr(), dict_buf.ptr() + dict_ofs, &out_bytes,
				base_flags);

			in_ofs += in_bytes;
			if (out_bytes)
			{
				const size_t prev = out.size();
				out.resize(prev + out_bytes);
				memcpy(out.data() + prev, dict_buf.ptr() + dict_ofs, out_bytes);
				dict_ofs = (dict_ofs + out_bytes) & (TINFL_LZ_DICT_SIZE - 1);
			}

			if (!in_buf.check_guards() || !dict_buf.check_guards())
				return false;

			if (st == buminiz::TINFL_STATUS_DONE)
				return true;
			if (st != buminiz::TINFL_STATUS_HAS_MORE_OUTPUT)
				return false;
		}
		return false;
	}

	// Decompresses raw/zlib stream via streaming mz_inflate() (first call uses MZ_NO_FLUSH so
	// TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF stays OFF and mz_inflate exercises its wrapping 32 KiB ring buffer).
	static bool inflate_wrapping_mz(const uint8_t* pComp, size_t comp_len, bool zlib_header,
		size_t in_align_ofs, size_t out_align_ofs, size_t in_chunk, size_t out_chunk, size_t expected_len, uint8_vec& out)
	{
		miniz_guarded_buf in_buf, out_buf;
		in_buf.alloc(comp_len, in_align_ofs);
		if (comp_len)
			memcpy(in_buf.ptr(), pComp, comp_len);
		const size_t out_cap = expected_len + 64;
		out_buf.alloc(out_cap, out_align_ofs);

		buminiz::mz_stream strm;
		memset(&strm, 0, sizeof(strm));
		const int wbits = zlib_header ? MZ_DEFAULT_WINDOW_BITS : -MZ_DEFAULT_WINDOW_BITS;
		if (buminiz::mz_inflateInit2(&strm, wbits) != buminiz::MZ_OK)
			return false;

		size_t in_pos = 0;
		size_t out_pos = 0;
		bool ok = false;

		for (uint32_t iter = 0; iter < 1000000; iter++)
		{
			const size_t rem_in = comp_len - in_pos;
			const size_t feed_in = in_chunk ? minimum<size_t>(rem_in, in_chunk) : rem_in;
			const size_t rem_out = out_cap - out_pos;
			const size_t feed_out = out_chunk ? minimum<size_t>(rem_out, out_chunk) : rem_out;

			strm.next_in = in_buf.ptr() + in_pos;
			strm.avail_in = (unsigned int)feed_in;
			strm.next_out = out_buf.ptr() + out_pos;
			strm.avail_out = (unsigned int)feed_out;

			// Always use MZ_NO_FLUSH while input remains (and on iter 0 so mz_inflate takes the wrapping dict path).
			const int flush = ((iter > 0) && (in_pos + feed_in == comp_len) && (feed_out == rem_out)) ? buminiz::MZ_FINISH : buminiz::MZ_NO_FLUSH;
			const int ret = buminiz::mz_inflate(&strm, flush);

			in_pos += (feed_in - strm.avail_in);
			out_pos += (feed_out - strm.avail_out);

			if (!in_buf.check_guards() || !out_buf.check_guards())
				break;

			if (ret == buminiz::MZ_STREAM_END)
			{
				ok = true;
				break;
			}
			if (ret != buminiz::MZ_OK)
				break;
		}

		buminiz::mz_inflateEnd(&strm);
		if (!ok || !in_buf.check_guards() || !out_buf.check_guards())
			return false;

		out.resize(out_pos);
		if (out_pos)
			memcpy(out.data(), out_buf.ptr(), out_pos);
		return true;
	}
	static uint8_vec wrap_raw_deflate_in_zlib(const uint8_t* pRaw, size_t raw_len, const uint8_t* pPlain, size_t plain_len)
	{
		uint8_vec z;
		z.reserve(2 + raw_len + 4);
		z.push_back(0x78);
		z.push_back(0x01);
		if (raw_len)
			z.append(pRaw, raw_len);
		const buminiz::mz_ulong adler = buminiz::mz_adler32(1U, plain_len ? pPlain : nullptr, plain_len);
		z.push_back((uint8_t)((adler >> 24) & 0xFFU));
		z.push_back((uint8_t)((adler >> 16) & 0xFFU));
		z.push_back((uint8_t)((adler >> 8) & 0xFFU));
		z.push_back((uint8_t)(adler & 0xFFU));
		return z;
	}

	static uint8_vec build_fixed_bad_lit_stream(uint32_t sym, const uint8_t* pLits, size_t lit_len)
	{
		miniz_deflate_writer w;
		w.put_bits_lsb(1U, 1); // BFINAL = 1
		w.put_bits_lsb(1U, 2); // BTYPE = 01 (fixed Huffman)
		for (size_t i = 0; i < lit_len; i++)
			w.emit_fixed_lit_len(pLits[i]);
		w.emit_fixed_lit_len(sym);
		w.put_bits_msb(0U, 5); // dist code 0 -> dist 1
		w.emit_fixed_lit_len(256U); // EOB
		w.flush_to_byte();
		return w.m_bytes;
	}

	static uint8_vec build_fixed_bad_dist_stream(uint32_t dcode)
	{
		miniz_deflate_writer w;
		w.put_bits_lsb(1U, 1); // BFINAL = 1
		w.put_bits_lsb(1U, 2); // BTYPE = 01 (fixed Huffman)
		static const uint8_t s_lits[4] = { 'A', 'B', 'C', 'D' };
		for (size_t i = 0; i < 4; i++)
			w.emit_fixed_lit_len(s_lits[i]);
		w.emit_fixed_lit_len(257U); // valid match length 3
		w.put_bits_msb(dcode, 5);   // 5-bit fixed distance code (30 or 31 invalid per RFC 1951 3.2.5)
		w.emit_fixed_lit_len(256U); // EOB
		w.flush_to_byte();
		return w.m_bytes;
	}

	// Builds a bit-exact RFC 1951 dynamic-Huffman empty block with the given HLIT (257..288) and HDIST (1..32).
	// When zero_reserved_dist is false, all Huffman trees for HLIT >= 258 and HDIST >= 2 are complete (Kraft sum == 1)
	// and assign a non-zero length to sym (hlit-1) and sym (hdist-1); when hlit == 257 or hdist == 1, a valid 1-symbol
	// tree is emitted. When zero_reserved_dist is true (for hdist >= 2), symbols 0 and 1 form a complete tree and
	// symbols 2..(hdist-1) (including reserved distance codes 30..31) have code length 0.
	// HLIT > 286 violates RFC 1951 section 3.2.7 (literal/length symbols 286..287 never occur); HDIST > 30 violates
	// RFC 1951 section 3.2.5 (only distance codes 0..29 are valid) and matches zlib inflate() parity, which rejects
	// HDIST > 30 unconditionally even when reserved codes 30..31 have code length 0.
	static uint8_vec build_dynamic_hdr_stream(uint32_t hlit, uint32_t hdist, bool zero_reserved_dist = false)
	{
		if ((hlit < 257U) || (hlit > 288U) || (hdist < 1U) || (hdist > 32U))
			return uint8_vec();

		miniz_deflate_writer w;
		w.put_bits_lsb(1U, 1); // BFINAL = 1
		w.put_bits_lsb(2U, 2); // BTYPE = 10 (dynamic Huffman)
		w.put_bits_lsb(hlit - 257U, 5);
		w.put_bits_lsb(hdist - 1U, 5);
		w.put_bits_lsb(18U - 4U, 4); // HCLEN = 18

		// Code-length alphabet (dezigzag order: 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1):
		// sym 1 -> len 1 (code 0), sym 0 -> len 2 (code 10), sym 18 -> len 2 (code 11).
		uint32_t cl_lens[18];
		memset(cl_lens, 0, sizeof(cl_lens));
		cl_lens[2] = 2;  // sym 18
		cl_lens[3] = 2;  // sym 0
		cl_lens[17] = 1; // sym 1
		for (uint32_t i = 0; i < 18; i++)
			w.put_bits_lsb(cl_lens[i], 3);

		auto emit_zeros = [&](uint32_t n) {
			while (n >= 11U)
			{
				const uint32_t k = minimum<uint32_t>(n, 138U);
				w.put_bits_msb(3U, 2); // sym 18
				w.put_bits_lsb(k - 11U, 7);
				n -= k;
			}
			for (uint32_t i = 0; i < n; i++)
				w.put_bits_msb(2U, 2); // sym 0
		};

		// Lit/len table: 256 zeros, sym 256 = len 1 (code 0); if hlit >= 258, (hlit - 258) zeros + sym (hlit - 1) = len 1 (code 1).
		emit_zeros(256U);
		w.put_bits_msb(0U, 1);
		if (hlit >= 258U)
		{
			emit_zeros(hlit - 258U);
			w.put_bits_msb(0U, 1);
		}

		// Dist table: if hdist == 1, sym 0 = len 1; otherwise complete 2-symbol tree (either sym 0 + sym (hdist-1),
		// or sym 0 + sym 1 followed by zeros when zero_reserved_dist is true).
		w.put_bits_msb(0U, 1);
		if (hdist >= 2U)
		{
			if (zero_reserved_dist)
			{
				w.put_bits_msb(0U, 1);
				emit_zeros(hdist - 2U);
			}
			else
			{
				emit_zeros(hdist - 2U);
				w.put_bits_msb(0U, 1);
			}
		}

		// Block body: EOB (sym 256 -> code 0).
		w.put_bits_msb(0U, 1);
		w.flush_to_byte();
		return w.m_bytes;
	}

	static uint8_vec build_wrap_boundary_bad_lit_stream(uint32_t sym, bool split_last_lit, uint8_vec& prefix_out)
	{
		prefix_out.resize(TINFL_LZ_DICT_SIZE);
		for (size_t i = 0; i < TINFL_LZ_DICT_SIZE; i++)
			prefix_out[i] = (uint8_t)(0x41U + (i & 31U));

		miniz_deflate_writer w;
		const size_t stored_len = split_last_lit ? (TINFL_LZ_DICT_SIZE - 1U) : (size_t)TINFL_LZ_DICT_SIZE;
		w.emit_stored_block(prefix_out.data(), stored_len, false);
		w.put_bits_lsb(1U, 1); // BFINAL = 1
		w.put_bits_lsb(1U, 2); // BTYPE = 01 (fixed Huffman)
		if (split_last_lit)
			w.emit_fixed_lit_len(prefix_out[TINFL_LZ_DICT_SIZE - 1U]);
		w.emit_fixed_lit_len(sym);  // lands at pOut_buf_cur == &m_dict[32768]
		w.put_bits_msb(0U, 5);      // dist code 0 -> dist 1
		w.emit_fixed_lit_len(256U); // EOB
		w.flush_to_byte();
		return w.m_bytes;
	}

	// Same as inflate_wrapping_tinfl, but also checks an exact-size malloc(TINFL_LZ_DICT_SIZE) dict buffer
	// so ASan places a redzone immediately after dict[32767]. Returns true if tinfl_decompress reported failure
	// cleanly with intact guards; returns false if decompression succeeded or corrupted guards.
	static bool check_wrapping_tinfl_rejects(const uint8_t* pComp, size_t comp_len, bool zlib_header)
	{
		const buminiz::mz_uint32 base_flags = zlib_header
			? (buminiz::mz_uint32)(buminiz::TINFL_FLAG_PARSE_ZLIB_HEADER | buminiz::TINFL_FLAG_COMPUTE_ADLER32)
			: 0U;

		// Pass 1: 0xA5-guarded dict buffer (catches trailing writes even without ASan).
		bool pass1_ok = false;
		{
			miniz_guarded_buf in_buf, dict_buf;
			in_buf.alloc(comp_len, 0);
			if (comp_len)
				memcpy(in_buf.ptr(), pComp, comp_len);
			dict_buf.alloc(TINFL_LZ_DICT_SIZE, 0);

			buminiz::tinfl_decompressor decomp;
			tinfl_init(&decomp);
			size_t in_ofs = 0, dict_ofs = 0;
			bool failed_cleanly = false, guards_ok = true;
			for (uint32_t iter = 0; iter < 65536; iter++)
			{
				size_t in_bytes = comp_len - in_ofs;
				size_t out_bytes = TINFL_LZ_DICT_SIZE - dict_ofs;
				const buminiz::tinfl_status st = buminiz::tinfl_decompress(&decomp,
					in_buf.ptr() + in_ofs, &in_bytes,
					dict_buf.ptr(), dict_buf.ptr() + dict_ofs, &out_bytes,
					base_flags);
				in_ofs += in_bytes;
				if (out_bytes)
					dict_ofs = (dict_ofs + out_bytes) & (TINFL_LZ_DICT_SIZE - 1);
				if (!in_buf.check_guards() || !dict_buf.check_guards())
				{
					guards_ok = false;
					break;
				}
				if (st == buminiz::TINFL_STATUS_DONE)
					break;
				if (st == buminiz::TINFL_STATUS_FAILED)
				{
					failed_cleanly = true;
					break;
				}
				if (st != buminiz::TINFL_STATUS_HAS_MORE_OUTPUT)
					break;
			}
			pass1_ok = failed_cleanly && guards_ok;
		}

		// Pass 2: exact-size heap allocation for dict (ASan redzone directly at dict + 32768).
		bool pass2_ok = false;
		{
			uint8_t* pExact_dict = (uint8_t*)malloc(TINFL_LZ_DICT_SIZE);
			if (pExact_dict)
			{
				memset(pExact_dict, MINIZ_GUARD_BYTE, TINFL_LZ_DICT_SIZE);

				buminiz::tinfl_decompressor decomp;
				tinfl_init(&decomp);
				size_t in_ofs = 0, dict_ofs = 0;
				bool failed_cleanly = false;
				for (uint32_t iter = 0; iter < 65536; iter++)
				{
					size_t in_bytes = comp_len - in_ofs;
					size_t out_bytes = TINFL_LZ_DICT_SIZE - dict_ofs;
					const buminiz::tinfl_status st = buminiz::tinfl_decompress(&decomp,
						pComp + in_ofs, &in_bytes,
						pExact_dict, pExact_dict + dict_ofs, &out_bytes,
						base_flags);
					in_ofs += in_bytes;
					if (out_bytes)
						dict_ofs = (dict_ofs + out_bytes) & (TINFL_LZ_DICT_SIZE - 1);
					if (st == buminiz::TINFL_STATUS_DONE)
						break;
					if (st == buminiz::TINFL_STATUS_FAILED)
					{
						failed_cleanly = true;
						break;
					}
					if (st != buminiz::TINFL_STATUS_HAS_MORE_OUTPUT)
						break;
				}
				free(pExact_dict);
				pass2_ok = failed_cleanly;
			}
		}
		return pass1_ok && pass2_ok;
	}

	// Verifies streaming mz_inflate() (wrapping 32 KiB inflate_state::m_dict) rejects the stream cleanly with intact guards.
	static bool check_wrapping_mz_rejects(const uint8_t* pComp, size_t comp_len, bool zlib_header, size_t out_cap)
	{
		miniz_guarded_buf in_buf, out_buf;
		in_buf.alloc(comp_len, 1);
		if (comp_len)
			memcpy(in_buf.ptr(), pComp, comp_len);
		const size_t cap = maximum<size_t>(out_cap, 1U);
		out_buf.alloc(cap, 3);

		buminiz::mz_stream strm;
		memset(&strm, 0, sizeof(strm));
		const int wbits = zlib_header ? MZ_DEFAULT_WINDOW_BITS : -MZ_DEFAULT_WINDOW_BITS;
		if (buminiz::mz_inflateInit2(&strm, wbits) != buminiz::MZ_OK)
			return false;

		size_t in_pos = 0, out_pos = 0;
		bool failed_cleanly = false;
		for (uint32_t iter = 0; iter < 1000000; iter++)
		{
			const size_t rem_in = comp_len - in_pos;
			const size_t rem_out = cap - out_pos;
			strm.next_in = in_buf.ptr() + in_pos;
			strm.avail_in = (unsigned int)rem_in;
			strm.next_out = out_buf.ptr() + out_pos;
			strm.avail_out = (unsigned int)rem_out;

			// Keep MZ_NO_FLUSH on iter 0 so mz_inflate always uses its wrapping 32 KiB inflate_state::m_dict.
			const int flush = (iter > 0 && rem_in == 0) ? buminiz::MZ_FINISH : buminiz::MZ_NO_FLUSH;
			const int ret = buminiz::mz_inflate(&strm, flush);
			in_pos += (rem_in - strm.avail_in);
			out_pos += (rem_out - strm.avail_out);

			if (!in_buf.check_guards() || !out_buf.check_guards())
				break;
			if (ret == buminiz::MZ_STREAM_END)
				break;
			if (ret == buminiz::MZ_DATA_ERROR)
			{
				failed_cleanly = true;
				break;
			}
			if (ret != buminiz::MZ_OK)
				break;
		}
		buminiz::mz_inflateEnd(&strm);
		return failed_cleanly && in_buf.check_guards() && out_buf.check_guards();
	}

	static void* miniz_canary_zalloc(void* opaque, size_t items, size_t size)
	{
		(void)opaque;
		const size_t total = items * size;
		void* p = malloc(total ? total : 1U);
		if (p && total)
			memset(p, 0xCD, total);
		return p;
	}

	static void miniz_canary_zfree(void* opaque, void* address)
	{
		(void)opaque;
		free(address);
	}

	static uint8_vec build_fixed_early_dist_stream(const uint8_t* pLits, size_t lit_len, uint32_t match_len, uint32_t dist)
	{
		miniz_deflate_writer w;
		w.put_bits_lsb(1U, 1); // BFINAL = 1
		w.put_bits_lsb(1U, 2); // BTYPE = 01 (fixed Huffman)
		for (size_t i = 0; i < lit_len; i++)
			w.emit_fixed_lit_len(pLits[i]);
		w.emit_fixed_match(match_len, dist);
		w.emit_fixed_lit_len(256U); // EOB
		w.flush_to_byte();
		return w.m_bytes;
	}

	static uint8_vec build_stored_then_match_stream(const uint8_t* pStored, size_t stored_len, uint32_t match_len, uint32_t dist,
		const uint8_t* pTail = nullptr, size_t tail_len = 0, size_t* pStored_comp_len = nullptr)
	{
		miniz_deflate_writer w;
		w.emit_stored_block(pStored, stored_len, false);
		if (pStored_comp_len)
			*pStored_comp_len = w.m_bytes.size();
		w.put_bits_lsb(1U, 1); // BFINAL = 1
		w.put_bits_lsb(1U, 2); // BTYPE = 01 (fixed Huffman)
		w.emit_fixed_match(match_len, dist);
		for (size_t i = 0; i < tail_len; i++)
			w.emit_fixed_lit_len(pTail[i]);
		w.emit_fixed_lit_len(256U); // EOB
		w.flush_to_byte();
		return w.m_bytes;
	}

	static bool check_chunked_tinfl_rejects_and_persists(const uint8_t* pComp, size_t comp_len, bool zlib_header, size_t in_chunk)
	{
		miniz_guarded_buf dict_buf;
		dict_buf.alloc(TINFL_LZ_DICT_SIZE, 0);
		memset(dict_buf.ptr(), 0xCD, TINFL_LZ_DICT_SIZE);

		buminiz::tinfl_decompressor decomp;
		tinfl_init(&decomp);
		const buminiz::mz_uint32 base_flags = zlib_header
			? (buminiz::mz_uint32)(buminiz::TINFL_FLAG_PARSE_ZLIB_HEADER | buminiz::TINFL_FLAG_COMPUTE_ADLER32)
			: 0U;

		size_t in_ofs = 0, dict_ofs = 0;
		bool failed_cleanly = false;
		for (uint32_t iter = 0; iter < 1000000; iter++)
		{
			const size_t rem_in = comp_len - in_ofs;
			const size_t feed_in = in_chunk ? minimum<size_t>(rem_in, in_chunk) : rem_in;
			const buminiz::mz_uint32 flags = base_flags | (((in_ofs + feed_in) < comp_len) ? (buminiz::mz_uint32)buminiz::TINFL_FLAG_HAS_MORE_INPUT : 0U);
			size_t in_bytes = feed_in;
			size_t out_bytes = TINFL_LZ_DICT_SIZE - dict_ofs;
			const buminiz::tinfl_status st = buminiz::tinfl_decompress(&decomp,
				pComp + in_ofs, &in_bytes,
				dict_buf.ptr(), dict_buf.ptr() + dict_ofs, &out_bytes,
				flags);
			in_ofs += in_bytes;
			if (out_bytes)
				dict_ofs = (dict_ofs + out_bytes) & (TINFL_LZ_DICT_SIZE - 1);
			if (!dict_buf.check_guards())
				return false;
			if (st == buminiz::TINFL_STATUS_FAILED)
			{
				failed_cleanly = true;
				break;
			}
			if (st == buminiz::TINFL_STATUS_DONE)
				break;
			if ((st != buminiz::TINFL_STATUS_NEEDS_MORE_INPUT) && (st != buminiz::TINFL_STATUS_HAS_MORE_OUTPUT))
				break;
			if ((st == buminiz::TINFL_STATUS_NEEDS_MORE_INPUT) && (in_ofs == comp_len) && (in_bytes == 0))
				break;
		}
		if (!failed_cleanly)
			return false;

		// Follow-up calls on the same decompressor must persist TINFL_STATUS_FAILED (FOREVER state).
		static const uint8_t s_dummy_in[4] = { 0, 0, 0, 0 };
		for (int k = 0; k < 2; k++)
		{
			size_t in_bytes = sizeof(s_dummy_in);
			size_t out_bytes = TINFL_LZ_DICT_SIZE - dict_ofs;
			const buminiz::tinfl_status st2 = buminiz::tinfl_decompress(&decomp,
				s_dummy_in, &in_bytes,
				dict_buf.ptr(), dict_buf.ptr() + dict_ofs, &out_bytes,
				base_flags | (k == 0 ? (buminiz::mz_uint32)buminiz::TINFL_FLAG_HAS_MORE_INPUT : 0U));
			if ((st2 != buminiz::TINFL_STATUS_FAILED) || (in_bytes != 0) || (out_bytes != 0) || !dict_buf.check_guards())
				return false;
		}
		return true;
	}

	static bool check_chunked_mz_rejects_and_persists(const uint8_t* pComp, size_t comp_len, bool zlib_header, size_t in_chunk, size_t out_cap)
	{
		miniz_guarded_buf out_buf;
		const size_t cap = maximum<size_t>(out_cap, 1U);
		out_buf.alloc(cap, 1);

		buminiz::mz_stream strm;
		memset(&strm, 0, sizeof(strm));
		strm.zalloc = miniz_canary_zalloc;
		strm.zfree = miniz_canary_zfree;
		const int wbits = zlib_header ? MZ_DEFAULT_WINDOW_BITS : -MZ_DEFAULT_WINDOW_BITS;
		if (buminiz::mz_inflateInit2(&strm, wbits) != buminiz::MZ_OK)
			return false;

		size_t in_pos = 0, out_pos = 0;
		bool failed_cleanly = false;
		for (uint32_t iter = 0; iter < 1000000; iter++)
		{
			const size_t rem_in = comp_len - in_pos;
			const size_t feed_in = in_chunk ? minimum<size_t>(rem_in, in_chunk) : rem_in;
			const size_t rem_out = cap - out_pos;
			strm.next_in = pComp + in_pos;
			strm.avail_in = (unsigned int)feed_in;
			strm.next_out = out_buf.ptr() + out_pos;
			strm.avail_out = (unsigned int)rem_out;

			const int flush = ((iter > 0) && (rem_in == 0)) ? buminiz::MZ_FINISH : buminiz::MZ_NO_FLUSH;
			const int ret = buminiz::mz_inflate(&strm, flush);
			in_pos += (feed_in - strm.avail_in);
			out_pos += (rem_out - strm.avail_out);
			if (!out_buf.check_guards())
				break;
			if (ret == buminiz::MZ_DATA_ERROR)
			{
				failed_cleanly = true;
				break;
			}
			if (ret == buminiz::MZ_STREAM_END)
				break;
			if (ret != buminiz::MZ_OK)
				break;
		}

		// Follow-up call on the same mz_stream must persist MZ_DATA_ERROR.
		bool persisted = false;
		if (failed_cleanly)
		{
			static const uint8_t s_dummy_in[4] = { 0, 0, 0, 0 };
			uint8_t dummy_out[16];
			strm.next_in = s_dummy_in;
			strm.avail_in = sizeof(s_dummy_in);
			strm.next_out = dummy_out;
			strm.avail_out = sizeof(dummy_out);
			persisted = (buminiz::mz_inflate(&strm, buminiz::MZ_FINISH) == buminiz::MZ_DATA_ERROR);
		}
		buminiz::mz_inflateEnd(&strm);
		return failed_cleanly && persisted && out_buf.check_guards();
	}

	static int run_canary_mz_inflate(const uint8_t* pComp, size_t comp_len, bool zlib_header, size_t first_chunk, size_t out_cap, uint8_vec& out, int* pPersist_ret = nullptr)
	{
		out.resize(0);
		if (pPersist_ret)
			*pPersist_ret = buminiz::MZ_OK;

		buminiz::mz_stream strm;
		memset(&strm, 0, sizeof(strm));
		strm.zalloc = miniz_canary_zalloc;
		strm.zfree = miniz_canary_zfree;
		const int wbits = zlib_header ? MZ_DEFAULT_WINDOW_BITS : -MZ_DEFAULT_WINDOW_BITS;
		if (buminiz::mz_inflateInit2(&strm, wbits) != buminiz::MZ_OK)
			return buminiz::MZ_MEM_ERROR;

		const size_t cap = maximum<size_t>(out_cap, 64U);
		uint8_vec tmp(cap);
		size_t in_pos = 0;
		int last_ret = buminiz::MZ_OK;
		for (uint32_t iter = 0; iter < 1000000; iter++)
		{
			const size_t rem_in = comp_len - in_pos;
			const size_t feed_in = (first_chunk && (in_pos < first_chunk)) ? (first_chunk - in_pos) : rem_in;
			strm.next_in = pComp + in_pos;
			strm.avail_in = (unsigned int)feed_in;
			strm.next_out = tmp.data();
			strm.avail_out = (unsigned int)tmp.size();

			// Keep MZ_NO_FLUSH on iter 0 so mz_inflate always exercises its wrapping 32 KiB m_dict.
			const int flush = ((iter > 0) && (rem_in == 0)) ? buminiz::MZ_FINISH : buminiz::MZ_NO_FLUSH;
			last_ret = buminiz::mz_inflate(&strm, flush);
			in_pos += (feed_in - strm.avail_in);
			const size_t produced = tmp.size() - strm.avail_out;
			if (produced)
				out.append(tmp.data(), produced);
			if (last_ret != buminiz::MZ_OK)
				break;
		}
		if (pPersist_ret && (last_ret == buminiz::MZ_DATA_ERROR))
		{
			static const uint8_t s_dummy_in[4] = { 0, 0, 0, 0 };
			strm.next_in = s_dummy_in;
			strm.avail_in = sizeof(s_dummy_in);
			strm.next_out = tmp.data();
			strm.avail_out = (unsigned int)tmp.size();
			*pPersist_ret = buminiz::mz_inflate(&strm, buminiz::MZ_FINISH);
		}
		buminiz::mz_inflateEnd(&strm);
		return last_ret;
	}

	static int miniz_collect_cb(const void* pBuf, int len, void* pUser)
	{
		uint8_vec* pOut = static_cast<uint8_vec*>(pUser);
		if (len > 0)
			pOut->append(static_cast<const uint8_t*>(pBuf), (size_t)len);
		return 1;
	}

	static int run_canary_mem_to_callback(const uint8_t* pComp, size_t comp_len, bool zlib_header, uint8_vec& out)
	{
		out.resize(0);
		// Pre-poison a 32 KiB heap block with 0xCD and free it so allocator reuse exposes uninitialized pDict reads.
		void* pPoison = malloc(TINFL_LZ_DICT_SIZE);
		if (pPoison)
		{
			memset(pPoison, 0xCD, TINFL_LZ_DICT_SIZE);
			free(pPoison);
		}
		size_t in_size = comp_len;
		const int flags = zlib_header ? (int)(buminiz::TINFL_FLAG_PARSE_ZLIB_HEADER | buminiz::TINFL_FLAG_COMPUTE_ADLER32) : 0;
		return buminiz::tinfl_decompress_mem_to_callback(pComp, &in_size, miniz_collect_cb, &out, flags);
	}

	static buminiz::tinfl_status run_canary_wrapping_tinfl(const uint8_t* pComp, size_t comp_len, bool zlib_header, size_t dict_size, size_t first_chunk,
		uint8_vec& out, buminiz::tinfl_status* pPersist_st = nullptr)
	{
		out.resize(0);
		if (pPersist_st)
			*pPersist_st = buminiz::TINFL_STATUS_DONE;

		miniz_guarded_buf dict_buf;
		dict_buf.alloc(dict_size, 0);
		memset(dict_buf.ptr(), 0xCD, dict_size);

		buminiz::tinfl_decompressor decomp;
		tinfl_init(&decomp);
		const buminiz::mz_uint32 base_flags = zlib_header
			? (buminiz::mz_uint32)(buminiz::TINFL_FLAG_PARSE_ZLIB_HEADER | buminiz::TINFL_FLAG_COMPUTE_ADLER32)
			: 0U;

		size_t in_ofs = 0, dict_ofs = 0;
		buminiz::tinfl_status last_st = buminiz::TINFL_STATUS_FAILED;
		for (uint32_t iter = 0; iter < 1000000; iter++)
		{
			const size_t rem_in = comp_len - in_ofs;
			const size_t feed_in = (first_chunk && (in_ofs < first_chunk)) ? (first_chunk - in_ofs) : rem_in;
			const buminiz::mz_uint32 flags = base_flags | (((in_ofs + feed_in) < comp_len) ? (buminiz::mz_uint32)buminiz::TINFL_FLAG_HAS_MORE_INPUT : 0U);
			size_t in_bytes = feed_in;
			size_t out_bytes = dict_size - dict_ofs;
			last_st = buminiz::tinfl_decompress(&decomp,
				pComp + in_ofs, &in_bytes,
				dict_buf.ptr(), dict_buf.ptr() + dict_ofs, &out_bytes,
				flags);
			in_ofs += in_bytes;
			if (out_bytes)
			{
				out.append(dict_buf.ptr() + dict_ofs, out_bytes);
				dict_ofs = (dict_ofs + out_bytes) & (dict_size - 1U);
			}
			if (!dict_buf.check_guards())
				return buminiz::TINFL_STATUS_BAD_PARAM;
			if ((last_st != buminiz::TINFL_STATUS_HAS_MORE_OUTPUT) && (last_st != buminiz::TINFL_STATUS_NEEDS_MORE_INPUT))
				break;
			if ((last_st == buminiz::TINFL_STATUS_NEEDS_MORE_INPUT) && (in_ofs == comp_len) && (in_bytes == 0))
				break;
		}
		if (pPersist_st && (last_st == buminiz::TINFL_STATUS_FAILED))
		{
			static const uint8_t s_dummy_in[4] = { 0, 0, 0, 0 };
			size_t in_bytes = sizeof(s_dummy_in);
			size_t out_bytes = dict_size - dict_ofs;
			*pPersist_st = buminiz::tinfl_decompress(&decomp,
				s_dummy_in, &in_bytes,
				dict_buf.ptr(), dict_buf.ptr() + dict_ofs, &out_bytes,
				base_flags);
			if ((in_bytes != 0) || (out_bytes != 0))
				*pPersist_st = buminiz::TINFL_STATUS_BAD_PARAM;
		}
		return last_st;
	}

	static bool buf_contains_byte(const uint8_vec& v, uint8_t b)
	{
		for (size_t i = 0; i < v.size(); i++)
		{
			if (v[i] == b)
				return true;
		}
		return false;
	}
} // anonymous namespace

static bool test_miniz()
{
	uint32_t failures = 0;
	uint32_t checks = 0;

	// 1. Wrapping 32 KiB ring-buffer overlap tests: exact crafted raw DEFLATE streams for dist = 32761..32768 (N-7..N)
	// and match lengths across 8-byte boundaries (8..64), plus small-distance overlap checks, at odd alignments +0..+3.
	{
		static const uint32_t s_start_offsets[] = { 0, 1, 2, 3, 7, 8, 13, 32700 };
		static const uint32_t s_dists[] = { 32761, 32762, 32763, 32764, 32765, 32766, 32767, 32768, 1, 2, 3, 7, 8, 9, 16 };
		static const uint32_t s_lens[] = { 8, 9, 10, 15, 16, 17, 23, 24, 25, 31, 32, 33, 47, 48, 64 };

		uint8_vec prefix_pool;
		fill_deterministic_miniz_payload(prefix_pool, 32768 + 32700, 0x13579BDFU);
		uint8_vec expected, decoded;

		for (size_t oi = 0; oi < sizeof(s_start_offsets) / sizeof(s_start_offsets[0]); oi++)
		{
			const uint32_t start_ofs = s_start_offsets[oi];
			const size_t prefix_len = 32768U + start_ofs;

			for (size_t di = 0; di < sizeof(s_dists) / sizeof(s_dists[0]); di++)
			{
				const uint32_t dist = s_dists[di];
				for (size_t li = 0; li < sizeof(s_lens) / sizeof(s_lens[0]); li++)
				{
					const uint32_t match_len = s_lens[li];
					// Sweep all 4 alignments deterministically across the grid; test all 4 for key cases.
					const uint32_t align_count = ((oi <= 1) && (dist >= 32761) && ((match_len == 9) || (match_len == 16) || (match_len == 32) || (match_len == 64))) ? 4U : 1U;
					const uint32_t base_align = (uint32_t)((oi + di + li) & 3U);

					miniz_deflate_writer w;
					w.emit_stored_block(prefix_pool.data(), prefix_len, false);
					w.put_bits_lsb(1U, 1); // BFINAL = 1
					w.put_bits_lsb(1U, 2); // BTYPE = 01 (fixed Huffman)
					w.emit_fixed_match(match_len, dist);
					for (uint32_t t = 0; t < 5; t++)
						w.emit_fixed_lit_len(0x41U + ((dist + match_len + t) & 31U));
					w.emit_fixed_lit_len(256U); // EOB
					w.flush_to_byte();

					expected.resize(prefix_len);
					memcpy(expected.data(), prefix_pool.data(), prefix_len);
					for (uint32_t k = 0; k < match_len; k++)
					{
						const uint8_t b = expected[expected.size() - dist];
						expected.push_back(b);
					}
					for (uint32_t t = 0; t < 5; t++)
						expected.push_back((uint8_t)(0x41U + ((dist + match_len + t) & 31U)));

					for (uint32_t ai = 0; ai < align_count; ai++)
					{
						const size_t align_ofs = (base_align + ai) & 3U;
						checks++;
						if (!inflate_wrapping_tinfl(w.m_bytes.data(), w.m_bytes.size(), false, align_ofs, (align_ofs + 1) & 3U, decoded) ||
							(decoded.size() != expected.size()) || (memcmp(decoded.data(), expected.data(), expected.size()) != 0))
						{
							if (failures < 16)
								printf("FAILED: tinfl wrapping overlap start_ofs=%u dist=%u len=%u align=%u\n", start_ofs, dist, match_len, (uint32_t)align_ofs);
							failures++;
						}
					}

					// Also verify mz_inflate() wrapping ring-buffer path on dist 32761..32768.
					if ((dist >= 32761) && ((match_len == 9) || (match_len == 16) || (match_len == 24) || (match_len == 64)))
					{
						const size_t align_ofs = (oi + di + li) & 3U;
						checks++;
						if (!inflate_wrapping_mz(w.m_bytes.data(), w.m_bytes.size(), false, align_ofs, (align_ofs + 2) & 3U, 0, 0, expected.size(), decoded) ||
							(decoded.size() != expected.size()) || (memcmp(decoded.data(), expected.data(), expected.size()) != 0))
						{
							if (failures < 16)
								printf("FAILED: mz_inflate wrapping overlap start_ofs=%u dist=%u len=%u\n", start_ofs, dist, match_len);
							failures++;
						}
					}
				}
			}
		}

		// Compressor-generated wrapping matches near dist 32761..32768 (~96 KiB payload).
		uint8_vec wrap_src;
		fill_deterministic_miniz_payload(wrap_src, 32768, 0x2468ACE1U);
		const size_t base_sz = wrap_src.size();
		wrap_src.resize(base_sz * 3);
		memcpy(wrap_src.data() + base_sz, wrap_src.data(), base_sz);
		for (size_t k = 0; k < 8; k++)
		{
			const size_t dst_pos = base_sz * 2 + k * 256;
			const size_t src_pos = dst_pos - (32761 + k);
			memcpy(wrap_src.data() + dst_pos, wrap_src.data() + src_pos, 128);
		}

		static const int s_wrap_levels[] = { 1, 6 };
		for (size_t li = 0; li < sizeof(s_wrap_levels) / sizeof(s_wrap_levels[0]); li++)
		{
			const int level = s_wrap_levels[li];
			const int flags = (int)buminiz::tdefl_create_comp_flags_from_zip_params(level, MZ_DEFAULT_WINDOW_BITS, buminiz::MZ_DEFAULT_STRATEGY);
			size_t comp_len = 0;
			void* pComp = buminiz::tdefl_compress_mem_to_heap(wrap_src.data(), wrap_src.size(), &comp_len, flags);
			checks++;
			if (!pComp || !comp_len ||
				!inflate_wrapping_mz((const uint8_t*)pComp, comp_len, true, 1, 3, 257, 509, wrap_src.size(), decoded) ||
				(decoded.size() != wrap_src.size()) || (memcmp(decoded.data(), wrap_src.data(), wrap_src.size()) != 0))
			{
				if (failures < 16)
					printf("FAILED: compressor wrapping round-trip level=%d\n", level);
				failures++;
			}
			buminiz::mz_free(pComp);
		}
	}

	// 2. Raw deflate/inflate + zlib round-trip across levels 0, 1, 6, 9, 10 at odd-aligned offsets +0..+3.
	{
		static const size_t s_sizes[] = { 0, 1, 7, 17, 1024, 40000 };
		static const int s_levels[] = { 0, 1, 6, 9, 10 };

		for (size_t si = 0; si < sizeof(s_sizes) / sizeof(s_sizes[0]); si++)
		{
			uint8_vec src;
			fill_deterministic_miniz_payload(src, s_sizes[si], 0x9E3779B9U + (uint32_t)si * 17U);

			for (size_t li = 0; li < sizeof(s_levels) / sizeof(s_levels[0]); li++)
			{
				const int level = s_levels[li];
				for (int zlib_mode = 0; zlib_mode < 2; zlib_mode++)
				{
					const bool is_zlib = (zlib_mode != 0);
					const int wbits = is_zlib ? MZ_DEFAULT_WINDOW_BITS : -MZ_DEFAULT_WINDOW_BITS;
					const int tdefl_flags = (int)buminiz::tdefl_create_comp_flags_from_zip_params(level, wbits, buminiz::MZ_DEFAULT_STRATEGY);
					const int tinfl_flags = is_zlib ? (int)buminiz::TINFL_FLAG_PARSE_ZLIB_HEADER : 0;

					uint64_t ref_comp_hash = 0;
					size_t ref_comp_len = 0;

					for (size_t align_ofs = 0; align_ofs < 4; align_ofs++)
					{
						miniz_guarded_buf in_buf, comp_buf, out_buf;
						in_buf.alloc(src.size(), align_ofs);
						if (src.size())
							memcpy(in_buf.ptr(), src.data(), src.size());

						const size_t comp_cap = (size_t)buminiz::mz_compressBound((buminiz::mz_ulong)src.size()) + 128;
						comp_buf.alloc(comp_cap, (align_ofs + 1) & 3U);

						const size_t comp_len = buminiz::tdefl_compress_mem_to_mem(comp_buf.ptr(), comp_cap, in_buf.ptr(), src.size(), tdefl_flags);
						checks++;
						if (!comp_len || !in_buf.check_guards() || !comp_buf.check_guards())
						{
							if (failures < 16)
								printf("FAILED: tdefl_compress_mem_to_mem size=%zu level=%d zlib=%d align=%zu\n", src.size(), level, zlib_mode, align_ofs);
							failures++;
							continue;
						}

						// Alignment must never change compressed bytes.
						const uint64_t comp_hash = hash_fnv1a64(comp_buf.ptr(), comp_len);
						if (align_ofs == 0)
						{
							ref_comp_hash = comp_hash;
							ref_comp_len = comp_len;
						}
						else
						{
							checks++;
							if ((comp_len != ref_comp_len) || (comp_hash != ref_comp_hash))
							{
								if (failures < 16)
									printf("FAILED: alignment-dependent deflate output size=%zu level=%d zlib=%d align=%zu\n", src.size(), level, zlib_mode, align_ofs);
								failures++;
							}
						}

						// Non-wrapping inflate at odd alignment with guard bands.
						out_buf.alloc(src.size(), (align_ofs + 2) & 3U);
						const size_t dec_len = buminiz::tinfl_decompress_mem_to_mem(out_buf.ptr(), src.size(), comp_buf.ptr(), comp_len, tinfl_flags);
						checks++;
						if ((dec_len != src.size()) || !out_buf.check_guards() || !comp_buf.check_guards() ||
							(src.size() && (memcmp(out_buf.ptr(), src.data(), src.size()) != 0)))
						{
							if (failures < 16)
								printf("FAILED: tinfl_decompress_mem_to_mem size=%zu level=%d zlib=%d align=%zu\n", src.size(), level, zlib_mode, align_ofs);
							failures++;
						}

						// Wrapping streaming mz_inflate at odd alignment on the large payload + tiny edge payloads.
						if ((align_ofs == 1) || (align_ofs == 3))
						{
							uint8_vec streamed;
							const size_t in_chunk = (src.size() > 1024) ? 131U : 7U;
							const size_t out_chunk = (src.size() > 1024) ? 251U : 11U;
							checks++;
							if (!inflate_wrapping_mz(comp_buf.ptr(), comp_len, is_zlib, align_ofs, (align_ofs + 3) & 3U, in_chunk, out_chunk, src.size(), streamed) ||
								(streamed.size() != src.size()) || (src.size() && (memcmp(streamed.data(), src.data(), src.size()) != 0)))
							{
								if (failures < 16)
									printf("FAILED: streaming mz_inflate size=%zu level=%d zlib=%d align=%zu\n", src.size(), level, zlib_mode, align_ofs);
								failures++;
							}
						}
					}
				}
			}
		}
	}

	// 3. Exact deterministic output hash check for level 1 (tdefl_compress_fast when unaligned LE is enabled)
	// and level 6 (tdefl_compress_normal). Catches silent fast-path fallback or bitstream regressions immediately.
	{
		uint8_vec det_src;
		fill_deterministic_miniz_payload(det_src, 49152, 0xCAFEBABEU);

		struct det_case
		{
			int level;
			bool is_zlib;
			size_t expected_len;
			uint64_t expected_hash;
		};

#if MINIZ_USE_UNALIGNED_LOADS_AND_STORES && MINIZ_LITTLE_ENDIAN
		// Pinned tdefl_compress_fast() output for level 1 (distinct from tdefl_compress_normal() fallback: 34333/0xBA6AFD8C46FF0CBE)
		// and tdefl_compress_normal() output for level 6 (identical across all targets).
		static const det_case s_det_cases[] = {
			{ 1, false, 30400, 0x5B10EA4329F39437ULL },
			{ 1, true,  30406, 0xA7FA67B1CD806426ULL },
			{ 6, false, 27983, 0x2EC733B7BA9D5762ULL },
			{ 6, true,  27989, 0x0BF9B9EE22C99349ULL }
		};
#else
		// Pinned tdefl_compress_normal() fallback output for level 1 (when unaligned LE fast path is compiled out)
		// and level 6 (identical across all targets).
		static const det_case s_det_cases[] = {
			{ 1, false, 34333, 0xBA6AFD8C46FF0CBEULL },
			{ 1, true,  34339, 0x54615E25B5D7ACE1ULL },
			{ 6, false, 27983, 0x2EC733B7BA9D5762ULL },
			{ 6, true,  27989, 0x0BF9B9EE22C99349ULL }
		};
#endif

		for (size_t i = 0; i < sizeof(s_det_cases) / sizeof(s_det_cases[0]); i++)
		{
			const det_case& c = s_det_cases[i];
			const int wbits = c.is_zlib ? MZ_DEFAULT_WINDOW_BITS : -MZ_DEFAULT_WINDOW_BITS;
			const int flags = (int)buminiz::tdefl_create_comp_flags_from_zip_params(c.level, wbits, buminiz::MZ_DEFAULT_STRATEGY);
			size_t comp_len = 0;
			void* pComp = buminiz::tdefl_compress_mem_to_heap(det_src.data(), det_src.size(), &comp_len, flags);
			checks++;
			if (!pComp || !comp_len)
			{
				printf("FAILED: deterministic compress level=%d zlib=%d returned null\n", c.level, c.is_zlib ? 1 : 0);
				buminiz::mz_free(pComp);
				failures++;
				continue;
			}
			const uint64_t h = hash_fnv1a64((const uint8_t*)pComp, comp_len);
			if ((comp_len != c.expected_len) || (h != c.expected_hash))
			{
				printf("FAILED: deterministic hash level=%d zlib=%d got len=%zu hash=0x%016llX (expected len=%zu hash=0x%016llX)\n",
					c.level, c.is_zlib ? 1 : 0, comp_len, (unsigned long long)h, c.expected_len, (unsigned long long)c.expected_hash);
				failures++;
			}
			buminiz::mz_free(pComp);
		}
	}

	// 4. RFC 1951 invalid-symbol rejection (sections 3.2.5-3.2.7):
	// Rejects literal/length symbols 286/287, distance codes 30/31, and dynamic-block headers with HLIT > 286 or HDIST > 30
	// across all 4 decoder paths (raw mem_to_mem, zlib mem_to_mem, mz_uncompress, and wrapping 32 KiB ring-buffer tinfl_decompress / mz_inflate),
	// verifying zero writes past exact-size output buffers (both 0xA5 guard bytes and exact-size malloc for ASan redzones).
	{
		struct invalid_vec
		{
			const char* m_pName;
			uint8_vec m_raw;
			uint8_vec m_plain;
			size_t m_out_cap;
		};

		auto make_vec = [](const uint8_t* p, size_t n) {
			uint8_vec v;
			if (n)
				v.append(p, n);
			return v;
		};

		std::vector<invalid_vec> inv_cases;
		{
			// (a) Exact P0 repro: raw deflate stream 73 1C 03 00 into a 1-byte buffer (1 literal 'A' + invalid sym 286 + dist 0 + EOB).
			static const uint8_t s_p0_raw[4] = { 0x73, 0x1C, 0x03, 0x00 };
			const uint8_t lit_a[1] = { 'A' };
			const uint8_vec built_286 = build_fixed_bad_lit_stream(286U, lit_a, 1);
			checks++;
			if ((built_286.size() != sizeof(s_p0_raw)) || (memcmp(built_286.data(), s_p0_raw, sizeof(s_p0_raw)) != 0))
			{
				printf("FAILED: fixed sym 286 vector did not match exact P0 repro 73 1C 03 00\n");
				failures++;
			}
			inv_cases.push_back({ "p0_raw_731C0300", make_vec(s_p0_raw, 4), make_vec(lit_a, 1), 1 });

			// (b) Fixed-Huffman literal/length symbols 286 and 287 (1-byte exact buffer and 4-byte fast-loop exact buffer).
			const uint8_t lits4[4] = { 'A', 'B', 'C', 'D' };
			inv_cases.push_back({ "fixed_sym287_1lit", build_fixed_bad_lit_stream(287U, lit_a, 1), make_vec(lit_a, 1), 1 });
			inv_cases.push_back({ "fixed_sym286_4lit", build_fixed_bad_lit_stream(286U, lits4, 4), make_vec(lits4, 4), 4 });
			inv_cases.push_back({ "fixed_sym287_4lit", build_fixed_bad_lit_stream(287U, lits4, 4), make_vec(lits4, 4), 4 });

			// (c) Fixed-Huffman distance codes 30 and 31 (both exact 4-byte and 7-byte buffers where unpatched miniz returned success).
			inv_cases.push_back({ "fixed_dist30_cap7", build_fixed_bad_dist_stream(30U), make_vec(lits4, 4), 7 });
			inv_cases.push_back({ "fixed_dist31_cap7", build_fixed_bad_dist_stream(31U), make_vec(lits4, 4), 7 });
			inv_cases.push_back({ "fixed_dist30_cap4", build_fixed_bad_dist_stream(30U), make_vec(lits4, 4), 4 });
			inv_cases.push_back({ "fixed_dist31_cap4", build_fixed_bad_dist_stream(31U), make_vec(lits4, 4), 4 });

			// (d) Dynamic-block headers with HLIT = 287, HLIT = 288, HDIST = 31, HDIST = 32,
			// including HDIST = 31/32 where reserved symbols 30..31 have code length 0 (still rejected for zlib parity).
			inv_cases.push_back({ "dyn_hlit287", build_dynamic_hdr_stream(287U, 30U), uint8_vec(), 16 });
			inv_cases.push_back({ "dyn_hlit288", build_dynamic_hdr_stream(288U, 30U), uint8_vec(), 16 });
			inv_cases.push_back({ "dyn_hdist31", build_dynamic_hdr_stream(286U, 31U), uint8_vec(), 16 });
			inv_cases.push_back({ "dyn_hdist32", build_dynamic_hdr_stream(286U, 32U), uint8_vec(), 16 });
			inv_cases.push_back({ "dyn_hdist31_zero", build_dynamic_hdr_stream(286U, 31U, true), uint8_vec(), 16 });
			inv_cases.push_back({ "dyn_hdist32_zero", build_dynamic_hdr_stream(286U, 32U, true), uint8_vec(), 16 });
		}

		// Controls: prove the fixed-dist and dynamic-header builders emit valid RFC 1951 streams when in-range.
		{
			const uint8_vec dist_ctrl = build_fixed_bad_dist_stream(0U);
			static const uint8_t s_dist_ctrl_exp[7] = { 'A', 'B', 'C', 'D', 'D', 'D', 'D' };
			const uint8_vec dist_ctrl_z = wrap_raw_deflate_in_zlib(dist_ctrl.data(), dist_ctrl.size(), s_dist_ctrl_exp, sizeof(s_dist_ctrl_exp));
			uint8_t out_buf[16];
			const size_t r1 = buminiz::tinfl_decompress_mem_to_mem(out_buf, sizeof(out_buf), dist_ctrl.data(), dist_ctrl.size(), 0);
			buminiz::mz_ulong zlen = sizeof(out_buf);
			const int r2 = buminiz::mz_uncompress(out_buf, &zlen, dist_ctrl_z.data(), (buminiz::mz_ulong)dist_ctrl_z.size());
			checks++;
			if ((r1 != 7) || (r2 != buminiz::MZ_OK) || (zlen != 7) || (memcmp(out_buf, s_dist_ctrl_exp, 7) != 0))
			{
				printf("FAILED: valid fixed-dist control vector failed to decode\n");
				failures++;
			}

			static const struct { uint32_t hlit; uint32_t hdist; } s_dyn_ctrls[] = {
				{ 257U, 1U },
				{ 258U, 2U },
				{ 286U, 30U }
			};
			for (size_t ci = 0; ci < sizeof(s_dyn_ctrls) / sizeof(s_dyn_ctrls[0]); ci++)
			{
				const uint8_vec dyn_ctrl = build_dynamic_hdr_stream(s_dyn_ctrls[ci].hlit, s_dyn_ctrls[ci].hdist);
				const uint8_vec dyn_ctrl_z = wrap_raw_deflate_in_zlib(dyn_ctrl.data(), dyn_ctrl.size(), nullptr, 0);
				const size_t r3 = buminiz::tinfl_decompress_mem_to_mem(out_buf, sizeof(out_buf), dyn_ctrl.data(), dyn_ctrl.size(), 0);
				zlen = sizeof(out_buf);
				const int r4 = buminiz::mz_uncompress(out_buf, &zlen, dyn_ctrl_z.data(), (buminiz::mz_ulong)dyn_ctrl_z.size());
				checks++;
				if (dyn_ctrl.empty() || (r3 != 0) || (r4 != buminiz::MZ_OK) || (zlen != 0))
				{
					printf("FAILED: valid dynamic-header (%u, %u) control vector failed to decode\n", s_dyn_ctrls[ci].hlit, s_dyn_ctrls[ci].hdist);
					failures++;
				}
			}
		}

		for (const invalid_vec& tc : inv_cases)
		{
			const uint8_vec zstream = wrap_raw_deflate_in_zlib(tc.m_raw.data(), tc.m_raw.size(), tc.m_plain.data(), tc.m_plain.size());

			// Path 1: tinfl_decompress_mem_to_mem raw (flags = 0), guarded 0xA5 buffer + exact-size malloc buffer.
			{
				miniz_guarded_buf out_g;
				out_g.alloc(tc.m_out_cap, 0);
				const size_t res_g = buminiz::tinfl_decompress_mem_to_mem(out_g.ptr(), tc.m_out_cap, tc.m_raw.data(), tc.m_raw.size(), 0);
				uint8_t* pExact = (uint8_t*)malloc(tc.m_out_cap);
				const bool exact_alloc_ok = (pExact != nullptr);
				const size_t res_e = exact_alloc_ok ? buminiz::tinfl_decompress_mem_to_mem(pExact, tc.m_out_cap, tc.m_raw.data(), tc.m_raw.size(), 0) : 0;
				free(pExact);
				checks++;
				if ((res_g != TINFL_DECOMPRESS_MEM_TO_MEM_FAILED) || !out_g.check_guards() || !exact_alloc_ok || (res_e != TINFL_DECOMPRESS_MEM_TO_MEM_FAILED))
				{
					if (failures < 16)
						printf("FAILED: raw tinfl_decompress_mem_to_mem accepted or overwrote guards on %s (res_g=%zu guards=%d res_e=%zu)\n",
							tc.m_pName, res_g, out_g.check_guards() ? 1 : 0, res_e);
					failures++;
				}
			}

			// Path 2: tinfl_decompress_mem_to_mem zlib (TINFL_FLAG_PARSE_ZLIB_HEADER), guarded + exact-size malloc buffer.
			{
				miniz_guarded_buf out_g;
				out_g.alloc(tc.m_out_cap, 0);
				const size_t res_g = buminiz::tinfl_decompress_mem_to_mem(out_g.ptr(), tc.m_out_cap, zstream.data(), zstream.size(), buminiz::TINFL_FLAG_PARSE_ZLIB_HEADER);
				uint8_t* pExact = (uint8_t*)malloc(tc.m_out_cap);
				const bool exact_alloc_ok = (pExact != nullptr);
				const size_t res_e = exact_alloc_ok ? buminiz::tinfl_decompress_mem_to_mem(pExact, tc.m_out_cap, zstream.data(), zstream.size(), buminiz::TINFL_FLAG_PARSE_ZLIB_HEADER | buminiz::TINFL_FLAG_COMPUTE_ADLER32) : 0;
				free(pExact);
				checks++;
				if ((res_g != TINFL_DECOMPRESS_MEM_TO_MEM_FAILED) || !out_g.check_guards() || !exact_alloc_ok || (res_e != TINFL_DECOMPRESS_MEM_TO_MEM_FAILED))
				{
					if (failures < 16)
						printf("FAILED: zlib tinfl_decompress_mem_to_mem accepted or overwrote guards on %s (res_g=%zu guards=%d res_e=%zu)\n",
							tc.m_pName, res_g, out_g.check_guards() ? 1 : 0, res_e);
					failures++;
				}
			}

			// Path 3: mz_uncompress (zlib + Adler-32), guarded + exact-size malloc buffer.
			{
				miniz_guarded_buf out_g;
				out_g.alloc(tc.m_out_cap, 0);
				buminiz::mz_ulong dlen_g = (buminiz::mz_ulong)tc.m_out_cap;
				const int ret_g = buminiz::mz_uncompress(out_g.ptr(), &dlen_g, zstream.data(), (buminiz::mz_ulong)zstream.size());
				uint8_t* pExact = (uint8_t*)malloc(tc.m_out_cap);
				const bool exact_alloc_ok = (pExact != nullptr);
				buminiz::mz_ulong dlen_e = (buminiz::mz_ulong)tc.m_out_cap;
				const int ret_e = exact_alloc_ok ? buminiz::mz_uncompress(pExact, &dlen_e, zstream.data(), (buminiz::mz_ulong)zstream.size()) : buminiz::MZ_OK;
				free(pExact);
				checks++;
				if ((ret_g != buminiz::MZ_DATA_ERROR) || !out_g.check_guards() || !exact_alloc_ok || (ret_e != buminiz::MZ_DATA_ERROR))
				{
					if (failures < 16)
						printf("FAILED: mz_uncompress did not return MZ_DATA_ERROR or overwrote guards on %s (ret_g=%d guards=%d ret_e=%d)\n",
							tc.m_pName, ret_g, out_g.check_guards() ? 1 : 0, ret_e);
					failures++;
				}
			}

			// Path 4a: wrapping 32 KiB ring-buffer tinfl_decompress and streaming mz_inflate on every invalid vector (raw + zlib).
			checks++;
			if (!check_wrapping_tinfl_rejects(tc.m_raw.data(), tc.m_raw.size(), false) ||
				!check_wrapping_tinfl_rejects(zstream.data(), zstream.size(), true) ||
				!check_wrapping_mz_rejects(tc.m_raw.data(), tc.m_raw.size(), false, tc.m_out_cap + 16) ||
				!check_wrapping_mz_rejects(zstream.data(), zstream.size(), true, tc.m_out_cap + 16))
			{
				if (failures < 16)
					printf("FAILED: wrapping ring-buffer path accepted or overwrote guards on %s\n", tc.m_pName);
				failures++;
			}
		}

		// Path 4b: symbol 286/287 landing directly at the 32 KiB m_dict wrap boundary (pOut_buf_cur == &m_dict[32768])
		// in both low-level wrapping tinfl_decompress() and streaming mz_inflate() (raw + zlib).
		for (uint32_t sym = 286U; sym <= 287U; sym++)
		{
			for (int split = 0; split < 2; split++)
			{
				uint8_vec prefix;
				const uint8_vec raw = build_wrap_boundary_bad_lit_stream(sym, split != 0, prefix);
				const uint8_vec zstream = wrap_raw_deflate_in_zlib(raw.data(), raw.size(), prefix.data(), prefix.size());

				checks++;
				if (!check_wrapping_tinfl_rejects(raw.data(), raw.size(), false) ||
					!check_wrapping_tinfl_rejects(zstream.data(), zstream.size(), true) ||
					!check_wrapping_mz_rejects(raw.data(), raw.size(), false, TINFL_LZ_DICT_SIZE + 64) ||
					!check_wrapping_mz_rejects(zstream.data(), zstream.size(), true, TINFL_LZ_DICT_SIZE + 64))
				{
					if (failures < 16)
						printf("FAILED: 32 KiB ring-buffer wrap-boundary sym=%u split=%d accepted or overwrote guards\n", sym, split);
					failures++;
				}
			}
		}

		// Path 4c: chunked input (1-byte and 3-byte chunks with TINFL_FLAG_HAS_MORE_INPUT / MZ_NO_FLUSH) + FOREVER state persistence
		// for states 60 (fixed_sym287), 61 (fixed_dist30), 62 (dyn_hlit287, dyn_hdist31), and 37 (early_dist).
		{
			const uint8_t lit_a[1] = { 'A' };
			std::vector<invalid_vec> chunk_cases;
			chunk_cases.push_back({ "chunk_fixed_sym287", build_fixed_bad_lit_stream(287U, lit_a, 1), make_vec(lit_a, 1), 16 });
			chunk_cases.push_back({ "chunk_fixed_dist30", build_fixed_bad_dist_stream(30U), make_vec((const uint8_t*)"ABCD", 4), 16 });
			chunk_cases.push_back({ "chunk_dyn_hlit287", build_dynamic_hdr_stream(287U, 30U), uint8_vec(), 16 });
			chunk_cases.push_back({ "chunk_dyn_hdist31", build_dynamic_hdr_stream(286U, 31U, true), uint8_vec(), 16 });
			chunk_cases.push_back({ "chunk_early_dist", build_fixed_early_dist_stream(lit_a, 1, 3U, 2U), make_vec(lit_a, 1), 16 });

			static const size_t s_chunks[] = { 1U, 3U };
			for (const invalid_vec& tc : chunk_cases)
			{
				const uint8_vec zstream = wrap_raw_deflate_in_zlib(tc.m_raw.data(), tc.m_raw.size(), tc.m_plain.data(), tc.m_plain.size());
				for (size_t ci = 0; ci < sizeof(s_chunks) / sizeof(s_chunks[0]); ci++)
				{
					const size_t chunk = s_chunks[ci];
					checks++;
					if (!check_chunked_tinfl_rejects_and_persists(tc.m_raw.data(), tc.m_raw.size(), false, chunk) ||
						!check_chunked_tinfl_rejects_and_persists(zstream.data(), zstream.size(), true, chunk) ||
						!check_chunked_mz_rejects_and_persists(tc.m_raw.data(), tc.m_raw.size(), false, chunk, tc.m_out_cap) ||
						!check_chunked_mz_rejects_and_persists(zstream.data(), zstream.size(), true, chunk, tc.m_out_cap))
					{
						if (failures < 16)
							printf("FAILED: chunked (%zu-byte) rejection or FOREVER persistence failed on %s\n", chunk, tc.m_pName);
						failures++;
					}
				}
			}
		}
	}

	// 5. mz_deflateBound / mz_compressBound regression tests (MZ_FIXED 12.5% worst-case expansion + LP64/32-bit overflow saturation).
	{
		// Deterministic PRNG buffer of incompressible bytes in [144, 255] (every literal costs 9 bits in fixed Huffman).
		const size_t max_n = 16U * 1024U * 1024U;
		uint8_vec high_lit(max_n);
		uint32_t st = 0x51A7F00DU;
		for (size_t i = 0; i < max_n; i++)
			high_lit[i] = (uint8_t)(144U + ((miniz_lcg_next(st) >> 16) % 112U));

		static const size_t s_bound_sizes[] = { 100000U, 1U * 1024U * 1024U, 16U * 1024U * 1024U };
		static const int s_bound_levels[] = { 1, 6, 10 };

		uint8_vec comp_buf, decomp_buf;
		for (size_t si = 0; si < sizeof(s_bound_sizes) / sizeof(s_bound_sizes[0]); si++)
		{
			const size_t n = s_bound_sizes[si];
			const buminiz::mz_ulong bound = buminiz::mz_compressBound((buminiz::mz_ulong)n);
#if MINIZ_USE_UNALIGNED_LOADS_AND_STORES && MINIZ_LITTLE_ENDIAN
			const uint64_t old_bound = 128ULL + ((uint64_t)n * 110ULL) / 100ULL;
#endif
			comp_buf.resize((size_t)bound);
			decomp_buf.resize(n);

			for (size_t li = 0; li < sizeof(s_bound_levels) / sizeof(s_bound_levels[0]); li++)
			{
				const int level = s_bound_levels[li];
				buminiz::mz_stream strm;
				memset(&strm, 0, sizeof(strm));
				const int init_ret = buminiz::mz_deflateInit2(&strm, level, MZ_DEFLATED, MZ_DEFAULT_WINDOW_BITS, 9, buminiz::MZ_FIXED);
				checks++;
				if (init_ret != buminiz::MZ_OK)
				{
					printf("FAILED: mz_deflateInit2(MZ_FIXED) failed N=%zu level=%d ret=%d\n", n, level, init_ret);
					failures++;
					continue;
				}
				strm.next_in = high_lit.data();
				strm.avail_in = (unsigned int)n;
				strm.next_out = comp_buf.data();
				strm.avail_out = (unsigned int)bound;
				const int def_ret = buminiz::mz_deflate(&strm, buminiz::MZ_FINISH);
				const size_t comp_size = (size_t)strm.total_out;
				buminiz::mz_deflateEnd(&strm);

				const size_t dec_len = (def_ret == buminiz::MZ_STREAM_END)
					? buminiz::tinfl_decompress_mem_to_mem(decomp_buf.data(), n, comp_buf.data(), comp_size,
						buminiz::TINFL_FLAG_PARSE_ZLIB_HEADER | buminiz::TINFL_FLAG_COMPUTE_ADLER32)
					: TINFL_DECOMPRESS_MEM_TO_MEM_FAILED;
				checks++;
				if ((def_ret != buminiz::MZ_STREAM_END) || (comp_size > (size_t)bound) || (dec_len != n) ||
					(memcmp(decomp_buf.data(), high_lit.data(), n) != 0))
				{
					printf("FAILED: MZ_FIXED exact mz_compressBound N=%zu level=%d def_ret=%d comp_size=%zu bound=%lu dec_len=%zu\n",
						n, level, def_ret, comp_size, (unsigned long)bound, dec_len);
					failures++;
				}
#if MINIZ_USE_UNALIGNED_LOADS_AND_STORES && MINIZ_LITTLE_ENDIAN
				if (level == 1)
				{
					checks++;
					if ((uint64_t)comp_size <= old_bound)
					{
						printf("FAILED: MZ_FIXED level=1 N=%zu comp_size=%zu did not exceed old +10%% bound %llu\n",
							n, comp_size, (unsigned long long)old_bound);
						failures++;
					}
				}
#endif
			}
		}

		// Raw-path case: tdefl_compress_mem_to_mem with TDEFL_FORCE_ALL_STATIC_BLOCKS into exact mz_compressBound(100000).
		{
			const size_t n = 100000U;
			const buminiz::mz_ulong bound = buminiz::mz_compressBound((buminiz::mz_ulong)n);
			comp_buf.resize((size_t)bound);
			decomp_buf.resize(n);
			const int raw_flags = 1 | (int)buminiz::TDEFL_GREEDY_PARSING_FLAG | (int)buminiz::TDEFL_FORCE_ALL_STATIC_BLOCKS;
			const size_t comp_size = buminiz::tdefl_compress_mem_to_mem(comp_buf.data(), (size_t)bound, high_lit.data(), n, raw_flags);
			const size_t dec_len = comp_size
				? buminiz::tinfl_decompress_mem_to_mem(decomp_buf.data(), n, comp_buf.data(), comp_size, 0)
				: TINFL_DECOMPRESS_MEM_TO_MEM_FAILED;
			checks++;
			if (!comp_size || (comp_size > (size_t)bound) ||
				(dec_len != n) || (memcmp(decomp_buf.data(), high_lit.data(), n) != 0))
			{
				printf("FAILED: raw TDEFL_FORCE_ALL_STATIC_BLOCKS N=%zu comp_size=%zu bound=%lu dec_len=%zu\n",
					n, comp_size, (unsigned long)bound, dec_len);
				failures++;
			}
#if MINIZ_USE_UNALIGNED_LOADS_AND_STORES && MINIZ_LITTLE_ENDIAN
			{
				const uint64_t old_bound = 128ULL + ((uint64_t)n * 110ULL) / 100ULL;
				checks++;
				if ((uint64_t)comp_size <= old_bound)
				{
					printf("FAILED: raw TDEFL_FORCE_ALL_STATIC_BLOCKS N=%zu comp_size=%zu did not exceed old +10%% bound %llu\n",
						n, comp_size, (unsigned long long)old_bound);
					failures++;
				}
			}
#endif
		}

		// Overflow/saturation and monotonicity checks across 32-bit and LP64 mz_ulong ranges.
		{
			const buminiz::mz_ulong max_ul = (buminiz::mz_ulong)(-1);
			checks++;
			if ((buminiz::mz_compressBound(max_ul) != max_ul) || (buminiz::mz_compressBound(max_ul - 1U) != max_ul))
			{
				printf("FAILED: mz_compressBound saturation check failed (max=%llu, max-1=%llu)\n",
					(unsigned long long)buminiz::mz_compressBound(max_ul),
					(unsigned long long)buminiz::mz_compressBound(max_ul - 1U));
				failures++;
			}

			const buminiz::mz_ulong near_sat = max_ul - (max_ul / 8U);
			const buminiz::mz_ulong s_edges[] = {
				0U, 1U, 7U, 128U, 31743U, 31744U, 31745U, 65535U, 65536U, 100000U,
				1U << 20, 16U << 20,
				(near_sat > 1000000U) ? (near_sat - 1000000U) : 0U,
				near_sat,
				max_ul - 1U,
				max_ul
			};
			buminiz::mz_ulong prev = 0;
			for (size_t i = 0; i < sizeof(s_edges) / sizeof(s_edges[0]); i++)
			{
				const buminiz::mz_ulong x = s_edges[i];
				const buminiz::mz_ulong b = buminiz::mz_compressBound(x);
				const buminiz::mz_ulong d = buminiz::mz_deflateBound(nullptr, x);
				checks++;
				if ((b != d) || (b < x) || ((i > 0) && (b < prev)))
				{
					printf("FAILED: mz_compressBound monotonicity/lower-bound failed at idx=%zu x=%llu b=%llu prev=%llu\n",
						i, (unsigned long long)x, (unsigned long long)b, (unsigned long long)prev);
					failures++;
				}
				prev = b;
			}
		}

		// Fast exact-bound round-trips for MZ_DEFAULT_STRATEGY and chunked MZ_NO_FLUSH + MZ_FINISH at block-boundary sizes.
		{
			static const size_t s_edge_sizes[] = { 31744U, 32769U, 58255U };
			static const int s_strats[] = { buminiz::MZ_DEFAULT_STRATEGY, buminiz::MZ_FIXED };
			static const int s_lvls[] = { 1, 6 };

			for (size_t si = 0; si < sizeof(s_edge_sizes) / sizeof(s_edge_sizes[0]); si++)
			{
				const size_t n = s_edge_sizes[si];
				const buminiz::mz_ulong bound = buminiz::mz_compressBound((buminiz::mz_ulong)n);
				comp_buf.resize((size_t)bound);
				decomp_buf.resize(n);

				for (size_t ti = 0; ti < sizeof(s_strats) / sizeof(s_strats[0]); ti++)
				{
					const int strat = s_strats[ti];
					for (size_t li = 0; li < sizeof(s_lvls) / sizeof(s_lvls[0]); li++)
					{
						const int level = s_lvls[li];
						for (int chunked = 0; chunked < 2; chunked++)
						{
							buminiz::mz_stream strm;
							memset(&strm, 0, sizeof(strm));
							if (buminiz::mz_deflateInit2(&strm, level, MZ_DEFLATED, MZ_DEFAULT_WINDOW_BITS, 9, strat) != buminiz::MZ_OK)
							{
								printf("FAILED: mz_deflateInit2(strat=%d, lvl=%d, chunked=%d, N=%zu)\n", strat, level, chunked, n);
								failures++;
								continue;
							}
							int def_ret = buminiz::MZ_OK;
							if (!chunked)
							{
								strm.next_in = high_lit.data();
								strm.avail_in = (unsigned int)n;
								strm.next_out = comp_buf.data();
								strm.avail_out = (unsigned int)bound;
								def_ret = buminiz::mz_deflate(&strm, buminiz::MZ_FINISH);
							}
							else
							{
								size_t in_pos = 0;
								strm.next_out = comp_buf.data();
								strm.avail_out = (unsigned int)bound;
								while (in_pos < n)
								{
									const size_t chunk = minimum<size_t>(n - in_pos, 4096U);
									strm.next_in = high_lit.data() + in_pos;
									strm.avail_in = (unsigned int)chunk;
									def_ret = buminiz::mz_deflate(&strm, buminiz::MZ_NO_FLUSH);
									in_pos += (chunk - strm.avail_in);
									if ((def_ret != buminiz::MZ_OK) || (strm.avail_in != 0))
										break;
								}
								if (def_ret == buminiz::MZ_OK)
								{
									strm.next_in = nullptr;
									strm.avail_in = 0;
									def_ret = buminiz::mz_deflate(&strm, buminiz::MZ_FINISH);
								}
							}
							const size_t comp_size = (size_t)strm.total_out;
							buminiz::mz_deflateEnd(&strm);

							const size_t dec_len = (def_ret == buminiz::MZ_STREAM_END)
								? buminiz::tinfl_decompress_mem_to_mem(decomp_buf.data(), n, comp_buf.data(), comp_size,
									buminiz::TINFL_FLAG_PARSE_ZLIB_HEADER | buminiz::TINFL_FLAG_COMPUTE_ADLER32)
								: TINFL_DECOMPRESS_MEM_TO_MEM_FAILED;
							checks++;
							if ((def_ret != buminiz::MZ_STREAM_END) || (comp_size > (size_t)bound) || (dec_len != n) ||
								(memcmp(decomp_buf.data(), high_lit.data(), n) != 0))
							{
								printf("FAILED: mz_deflateBound round-trip N=%zu strat=%d lvl=%d chunked=%d def_ret=%d comp_size=%zu bound=%lu dec_len=%zu\n",
									n, strat, level, chunked, def_ret, comp_size, (unsigned long)bound, dec_len);
								failures++;
							}
						}
					}
				}
			}
		}
	}

	// 6. Wrapping early-distance uninitialized-dictionary canary tests (0xCD fill) + small power-of-2 ring buffer + state-53 resume check.
	{
		const uint8_t lit_a[1] = { 0x41U };
		static const uint8_t s_hello[5] = { 'H', 'E', 'L', 'L', 'O' };

		// (a) First-token match len=3, dist=1 -> must fail cleanly with 0 bytes emitted and zero 0xCD leaked.
		const uint8_vec raw_first_match = build_fixed_early_dist_stream(nullptr, 0, 3U, 1U);
		const uint8_vec z_first_match = wrap_raw_deflate_in_zlib(raw_first_match.data(), raw_first_match.size(), nullptr, 0);

		// (b) 1 literal ('A') + match len=3, dist=2 -> must fail cleanly and never emit 0xCD (at most 1 byte 'A').
		const uint8_vec raw_1lit_dist2 = build_fixed_early_dist_stream(lit_a, 1, 3U, 2U);
		const uint8_vec z_1lit_dist2 = wrap_raw_deflate_in_zlib(raw_1lit_dist2.data(), raw_1lit_dist2.size(), lit_a, 1);

		// (c) Valid control: 1 literal ('A') + match len=3, dist=1 -> must succeed and produce "AAAA".
		const uint8_vec raw_1lit_dist1 = build_fixed_early_dist_stream(lit_a, 1, 3U, 1U);
		static const uint8_t s_aaaa[4] = { 'A', 'A', 'A', 'A' };
		const uint8_vec z_1lit_dist1 = wrap_raw_deflate_in_zlib(raw_1lit_dist1.data(), raw_1lit_dist1.size(), s_aaaa, 4);

		// (d) Stored block of 5 bytes ("HELLO") + valid dist=5 ("HELLOHEL") vs invalid dist=6.
		size_t stored5_comp_len = 0;
		const uint8_vec raw_stored5_d5 = build_stored_then_match_stream(s_hello, 5, 3U, 5U, nullptr, 0, &stored5_comp_len);
		static const uint8_t s_hellohel[8] = { 'H', 'E', 'L', 'L', 'O', 'H', 'E', 'L' };
		const uint8_vec z_stored5_d5 = wrap_raw_deflate_in_zlib(raw_stored5_d5.data(), raw_stored5_d5.size(), s_hellohel, 8);

		size_t stored5_bad_comp_len = 0;
		const uint8_vec raw_stored5_d6 = build_stored_then_match_stream(s_hello, 5, 3U, 6U, nullptr, 0, &stored5_bad_comp_len);
		const uint8_vec z_stored5_d6 = wrap_raw_deflate_in_zlib(raw_stored5_d6.data(), raw_stored5_d6.size(), s_hello, 5);

		auto verify_early_dist_reject = [&](const char* pName, const uint8_vec& raw, const uint8_vec& z, size_t max_valid_bytes, size_t split_raw) {
			uint8_vec out;
			int persist_mz = buminiz::MZ_OK;
			buminiz::tinfl_status persist_st = buminiz::TINFL_STATUS_DONE;

			// 1. Streaming raw mz_inflate (wbits=-15) with 0xCD canary zalloc
			const int r_raw = run_canary_mz_inflate(raw.data(), raw.size(), false, split_raw, 64U, out, &persist_mz);
			checks++;
			if ((r_raw != buminiz::MZ_DATA_ERROR) || (persist_mz != buminiz::MZ_DATA_ERROR) || (out.size() > max_valid_bytes) || buf_contains_byte(out, 0xCDU))
			{
				printf("FAILED: canary raw mz_inflate on %s (ret=%d persist=%d out_len=%zu leaked_cd=%d)\n",
					pName, r_raw, persist_mz, out.size(), buf_contains_byte(out, 0xCDU) ? 1 : 0);
				failures++;
			}

			// 2. Streaming zlib mz_inflate (wbits=15) with 0xCD canary zalloc
			const int r_z = run_canary_mz_inflate(z.data(), z.size(), true, split_raw ? (split_raw + 2U) : 0U, 64U, out, &persist_mz);
			checks++;
			if ((r_z != buminiz::MZ_DATA_ERROR) || (persist_mz != buminiz::MZ_DATA_ERROR) || (out.size() > max_valid_bytes) || buf_contains_byte(out, 0xCDU))
			{
				printf("FAILED: canary zlib mz_inflate on %s (ret=%d persist=%d out_len=%zu leaked_cd=%d)\n",
					pName, r_z, persist_mz, out.size(), buf_contains_byte(out, 0xCDU) ? 1 : 0);
				failures++;
			}

			// 3. tinfl_decompress_mem_to_callback (raw & zlib)
			const int cb_raw = run_canary_mem_to_callback(raw.data(), raw.size(), false, out);
			checks++;
			if ((cb_raw != 0) || (out.size() > max_valid_bytes) || buf_contains_byte(out, 0xCDU))
			{
				printf("FAILED: canary raw mem_to_callback on %s (ret=%d out_len=%zu leaked_cd=%d)\n",
					pName, cb_raw, out.size(), buf_contains_byte(out, 0xCDU) ? 1 : 0);
				failures++;
			}
			const int cb_z = run_canary_mem_to_callback(z.data(), z.size(), true, out);
			checks++;
			if ((cb_z != 0) || (out.size() > max_valid_bytes) || buf_contains_byte(out, 0xCDU))
			{
				printf("FAILED: canary zlib mem_to_callback on %s (ret=%d out_len=%zu leaked_cd=%d)\n",
					pName, cb_z, out.size(), buf_contains_byte(out, 0xCDU) ? 1 : 0);
				failures++;
			}

			// 4. Direct wrapping tinfl_decompress (32 KiB 0xCD-filled ring buffer, raw & zlib)
			const buminiz::tinfl_status st_raw = run_canary_wrapping_tinfl(raw.data(), raw.size(), false, TINFL_LZ_DICT_SIZE, split_raw, out, &persist_st);
			checks++;
			if ((st_raw != buminiz::TINFL_STATUS_FAILED) || (persist_st != buminiz::TINFL_STATUS_FAILED) || (out.size() > max_valid_bytes) || buf_contains_byte(out, 0xCDU))
			{
				printf("FAILED: canary raw wrapping tinfl on %s (st=%d persist=%d out_len=%zu leaked_cd=%d)\n",
					pName, (int)st_raw, (int)persist_st, out.size(), buf_contains_byte(out, 0xCDU) ? 1 : 0);
				failures++;
			}
			const buminiz::tinfl_status st_z = run_canary_wrapping_tinfl(z.data(), z.size(), true, TINFL_LZ_DICT_SIZE, split_raw ? (split_raw + 2U) : 0U, out, &persist_st);
			checks++;
			if ((st_z != buminiz::TINFL_STATUS_FAILED) || (persist_st != buminiz::TINFL_STATUS_FAILED) || (out.size() > max_valid_bytes) || buf_contains_byte(out, 0xCDU))
			{
				printf("FAILED: canary zlib wrapping tinfl on %s (st=%d persist=%d out_len=%zu leaked_cd=%d)\n",
					pName, (int)st_z, (int)persist_st, out.size(), buf_contains_byte(out, 0xCDU) ? 1 : 0);
				failures++;
			}
		};

		auto verify_early_dist_accept = [&](const char* pName, const uint8_vec& raw, const uint8_vec& z, const uint8_t* pExp, size_t exp_len, size_t split_raw) {
			uint8_vec out;
			const int r_raw = run_canary_mz_inflate(raw.data(), raw.size(), false, split_raw, exp_len + 64U, out);
			checks++;
			if ((r_raw != buminiz::MZ_STREAM_END) || (out.size() != exp_len) || (memcmp(out.data(), pExp, exp_len) != 0))
			{
				printf("FAILED: canary control raw mz_inflate on %s (ret=%d out_len=%zu exp=%zu)\n", pName, r_raw, out.size(), exp_len);
				failures++;
			}
			const int r_z = run_canary_mz_inflate(z.data(), z.size(), true, split_raw ? (split_raw + 2U) : 0U, exp_len + 64U, out);
			checks++;
			if ((r_z != buminiz::MZ_STREAM_END) || (out.size() != exp_len) || (memcmp(out.data(), pExp, exp_len) != 0))
			{
				printf("FAILED: canary control zlib mz_inflate on %s (ret=%d out_len=%zu exp=%zu)\n", pName, r_z, out.size(), exp_len);
				failures++;
			}
			const int cb_raw = run_canary_mem_to_callback(raw.data(), raw.size(), false, out);
			checks++;
			if ((cb_raw != 1) || (out.size() != exp_len) || (memcmp(out.data(), pExp, exp_len) != 0))
			{
				printf("FAILED: canary control raw mem_to_callback on %s (ret=%d out_len=%zu exp=%zu)\n", pName, cb_raw, out.size(), exp_len);
				failures++;
			}
			const int cb_z = run_canary_mem_to_callback(z.data(), z.size(), true, out);
			checks++;
			if ((cb_z != 1) || (out.size() != exp_len) || (memcmp(out.data(), pExp, exp_len) != 0))
			{
				printf("FAILED: canary control zlib mem_to_callback on %s (ret=%d out_len=%zu exp=%zu)\n", pName, cb_z, out.size(), exp_len);
				failures++;
			}
			const buminiz::tinfl_status st_raw = run_canary_wrapping_tinfl(raw.data(), raw.size(), false, TINFL_LZ_DICT_SIZE, split_raw, out);
			checks++;
			if ((st_raw != buminiz::TINFL_STATUS_DONE) || (out.size() != exp_len) || (memcmp(out.data(), pExp, exp_len) != 0))
			{
				printf("FAILED: canary control raw wrapping tinfl on %s (st=%d out_len=%zu exp=%zu)\n", pName, (int)st_raw, out.size(), exp_len);
				failures++;
			}
			const buminiz::tinfl_status st_z = run_canary_wrapping_tinfl(z.data(), z.size(), true, TINFL_LZ_DICT_SIZE, split_raw ? (split_raw + 2U) : 0U, out);
			checks++;
			if ((st_z != buminiz::TINFL_STATUS_DONE) || (out.size() != exp_len) || (memcmp(out.data(), pExp, exp_len) != 0))
			{
				printf("FAILED: canary control zlib wrapping tinfl on %s (st=%d out_len=%zu exp=%zu)\n", pName, (int)st_z, out.size(), exp_len);
				failures++;
			}
		};

		verify_early_dist_reject("first_match_d1", raw_first_match, z_first_match, 0U, 0U);
		verify_early_dist_reject("1lit_d2", raw_1lit_dist2, z_1lit_dist2, 1U, 0U);
		verify_early_dist_accept("1lit_d1_ctrl", raw_1lit_dist1, z_1lit_dist1, s_aaaa, 4U, 0U);
		verify_early_dist_accept("stored5_d5_ctrl", raw_stored5_d5, z_stored5_d5, s_hellohel, 8U, 0U);
		verify_early_dist_accept("stored5_d5_split_ctrl", raw_stored5_d5, z_stored5_d5, s_hellohel, 8U, stored5_comp_len);
		verify_early_dist_reject("stored5_d6", raw_stored5_d6, z_stored5_d6, 5U, 0U);
		verify_early_dist_reject("stored5_d6_split", raw_stored5_d6, z_stored5_d6, 5U, stored5_bad_comp_len);

		// (e) Multi-call crossing 32 KiB boundary (33 KiB stored prefix + dist=32768 back-reference after wrap).
		{
			const size_t prefix_len = 33U * 1024U;
			uint8_vec prefix(prefix_len);
			for (size_t i = 0; i < prefix_len; i++)
				prefix[i] = (uint8_t)(0x20U + ((i * 13U + (i >> 5)) % 95U)); // printable ASCII, never 0xCD
			static const uint8_t s_tail[4] = { 'Z', '9', '!', '?' };
			size_t stored33k_comp_len = 0;
			const uint8_vec raw_33k = build_stored_then_match_stream(prefix.data(), prefix_len, 16U, 32768U, s_tail, 4U, &stored33k_comp_len);
			uint8_vec exp_33k = prefix;
			for (size_t k = 0; k < 16U; k++)
			{
				const uint8_t b = exp_33k[exp_33k.size() - 32768U];
				exp_33k.push_back(b);
			}
			exp_33k.append(s_tail, 4U);
			const uint8_vec z_33k = wrap_raw_deflate_in_zlib(raw_33k.data(), raw_33k.size(), exp_33k.data(), exp_33k.size());
			verify_early_dist_accept("wrap_33k_d32768_ctrl", raw_33k, z_33k, exp_33k.data(), exp_33k.size(), stored33k_comp_len);
		}

		// (f) Smaller 4 KiB power-of-2 ring buffer: dist > 4096 after > 4096 bytes emitted, plus valid dist == 4096 control,
		// and the zero-output-size state-53 resume check (state 63 FOREVER).
		{
			const size_t ring_sz = 4096U;
			const size_t p4100_len = 4100U;
			uint8_vec p4100(p4100_len);
			for (size_t i = 0; i < p4100_len; i++)
				p4100[i] = (uint8_t)('A' + (i % 26U));

			const uint8_vec raw_4k_bad = build_stored_then_match_stream(p4100.data(), p4100_len, 3U, 4097U);
			uint8_vec out;
			buminiz::tinfl_status persist_st = buminiz::TINFL_STATUS_DONE;
			const buminiz::tinfl_status st_bad = run_canary_wrapping_tinfl(raw_4k_bad.data(), raw_4k_bad.size(), false, ring_sz, 0U, out, &persist_st);
			checks++;
			if ((st_bad != buminiz::TINFL_STATUS_FAILED) || (persist_st != buminiz::TINFL_STATUS_FAILED) || (out.size() > p4100_len) || buf_contains_byte(out, 0xCDU))
			{
				printf("FAILED: 4 KiB ring buffer dist=4097 after 4100 bytes (st=%d persist=%d out_len=%zu)\n", (int)st_bad, (int)persist_st, out.size());
				failures++;
			}

			const uint8_vec raw_4k_ok = build_stored_then_match_stream(p4100.data(), p4100_len, 8U, 4096U);
			uint8_vec exp_4k_ok = p4100;
			for (size_t k = 0; k < 8U; k++)
			{
				const uint8_t b = exp_4k_ok[exp_4k_ok.size() - 4096U];
				exp_4k_ok.push_back(b);
			}
			const buminiz::tinfl_status st_ok = run_canary_wrapping_tinfl(raw_4k_ok.data(), raw_4k_ok.size(), false, ring_sz, 0U, out);
			checks++;
			if ((st_ok != buminiz::TINFL_STATUS_DONE) || (out.size() != exp_4k_ok.size()) || (memcmp(out.data(), exp_4k_ok.data(), exp_4k_ok.size()) != 0))
			{
				printf("FAILED: 4 KiB ring buffer valid dist=4096 control (st=%d out_len=%zu exp=%zu)\n", (int)st_ok, out.size(), exp_4k_ok.size());
				failures++;
			}

			// Zero-output-size state-53 resume case: emit 8192 bytes (exact 2 laps of 4 KiB ring -> dict_ofs == 0, m_dict_written == 8192),
			// then call tinfl_decompress with *pOut_buf_size == 0 (out_buf_size_mask == (size_t)-1) on match dist=5000 (invalid for 4 KiB ring)
			// vs dist=4096 (valid control), then resume with the 4 KiB ring buffer.
			const size_t p8192_len = 8192U;
			uint8_vec p8192(p8192_len);
			for (size_t i = 0; i < p8192_len; i++)
				p8192[i] = (uint8_t)('a' + ((i * 7U + (i >> 3)) % 26U));

			for (int ctrl = 0; ctrl < 2; ctrl++)
			{
				const uint32_t match_dist = ctrl ? 4096U : 5000U;
				size_t stored8k_comp_len = 0;
				const uint8_vec stream = build_stored_then_match_stream(p8192.data(), p8192_len, 4U, match_dist, nullptr, 0, &stored8k_comp_len);

				miniz_guarded_buf dict_buf;
				dict_buf.alloc(ring_sz, 0);
				memset(dict_buf.ptr(), 0xCD, ring_sz);
				buminiz::tinfl_decompressor decomp;
				tinfl_init(&decomp);

				size_t in_ofs = 0, dict_ofs = 0;
				uint8_vec produced;
				buminiz::tinfl_status st = buminiz::TINFL_STATUS_DONE;
				// Phase 1: feed exactly the 8192-byte stored block with TINFL_FLAG_HAS_MORE_INPUT.
				while (in_ofs < stored8k_comp_len || produced.size() < p8192_len)
				{
					size_t in_bytes = stored8k_comp_len - in_ofs;
					size_t out_bytes = ring_sz - dict_ofs;
					st = buminiz::tinfl_decompress(&decomp,
						stream.data() + in_ofs, &in_bytes,
						dict_buf.ptr(), dict_buf.ptr() + dict_ofs, &out_bytes,
						buminiz::TINFL_FLAG_HAS_MORE_INPUT);
					in_ofs += in_bytes;
					if (out_bytes)
					{
						produced.append(dict_buf.ptr() + dict_ofs, out_bytes);
						dict_ofs = (dict_ofs + out_bytes) & (ring_sz - 1U);
					}
					if ((st != buminiz::TINFL_STATUS_HAS_MORE_OUTPUT) && (st != buminiz::TINFL_STATUS_NEEDS_MORE_INPUT))
						break;
					if ((st == buminiz::TINFL_STATUS_NEEDS_MORE_INPUT) && (in_ofs == stored8k_comp_len))
						break;
				}
				checks++;
				if ((st != buminiz::TINFL_STATUS_NEEDS_MORE_INPUT) || (dict_ofs != 0) || (produced.size() != p8192_len))
				{
					printf("FAILED: state-53 setup (ctrl=%d st=%d dict_ofs=%zu produced=%zu)\n", ctrl, (int)st, dict_ofs, produced.size());
					failures++;
					continue;
				}

				// Phase 2: pass remaining fixed match block with out_bytes == 0 (pOut_buf_next == pOut_buf_start -> out_buf_size_mask == (size_t)-1).
				size_t in_bytes = stream.size() - in_ofs;
				size_t out_bytes = 0;
				st = buminiz::tinfl_decompress(&decomp,
					stream.data() + in_ofs, &in_bytes,
					dict_buf.ptr(), dict_buf.ptr(), &out_bytes,
					0U);
				in_ofs += in_bytes;
				checks++;
				if ((st != buminiz::TINFL_STATUS_HAS_MORE_OUTPUT) || (out_bytes != 0))
				{
					printf("FAILED: state-53 zero-out suspend (ctrl=%d st=%d out_bytes=%zu)\n", ctrl, (int)st, out_bytes);
					failures++;
					continue;
				}

				// Phase 3: resume with the 4 KiB ring buffer.
				in_bytes = stream.size() - in_ofs;
				out_bytes = ring_sz;
				st = buminiz::tinfl_decompress(&decomp,
					stream.data() + in_ofs, &in_bytes,
					dict_buf.ptr(), dict_buf.ptr(), &out_bytes,
					0U);
				if (!ctrl)
				{
					// Must fail at state 63 with 0 bytes emitted, and persist TINFL_STATUS_FAILED on follow-up call.
					size_t p_in = 0, p_out = ring_sz;
					const buminiz::tinfl_status st_persist = buminiz::tinfl_decompress(&decomp,
						stream.data() + stream.size(), &p_in,
						dict_buf.ptr(), dict_buf.ptr(), &p_out,
						0U);
					checks++;
					if ((st != buminiz::TINFL_STATUS_FAILED) || (out_bytes != 0) ||
						(st_persist != buminiz::TINFL_STATUS_FAILED) || (p_out != 0) || !dict_buf.check_guards())
					{
						printf("FAILED: state-53->63 resume reject (st=%d out=%zu persist=%d p_out=%zu)\n",
							(int)st, out_bytes, (int)st_persist, p_out);
						failures++;
					}
				}
				else
				{
					uint8_vec exp_ctrl = p8192;
					for (size_t k = 0; k < 4U; k++)
					{
						const uint8_t b = exp_ctrl[exp_ctrl.size() - 4096U];
						exp_ctrl.push_back(b);
					}
					if (out_bytes)
						produced.append(dict_buf.ptr(), out_bytes);
					checks++;
					if ((st != buminiz::TINFL_STATUS_DONE) || (produced.size() != exp_ctrl.size()) ||
						(memcmp(produced.data(), exp_ctrl.data(), exp_ctrl.size()) != 0) || !dict_buf.check_guards())
					{
						printf("FAILED: state-53 resume valid dist=4096 control (st=%d produced=%zu exp=%zu)\n",
							(int)st, produced.size(), exp_ctrl.size());
						failures++;
					}
				}
			}
		}
	}

	// 7. Unconditional zlib CINFO > 7 rejection (RFC 1950 section 2.2) across both non-wrapping and wrapping paths.
	{
		static const uint8_t s_msg[13] = { 'H', 'e', 'l', 'l', 'o', ',', ' ', 'm', 'i', 'n', 'i', 'z', '!' };
		miniz_deflate_writer w;
		w.emit_stored_block(s_msg, sizeof(s_msg), true);
		const uint8_vec valid_z = wrap_raw_deflate_in_zlib(w.m_bytes.data(), w.m_bytes.size(), s_msg, sizeof(s_msg));

		// Valid CINFO = 7 control (0x78, 0x01)
		{
			uint8_t out_buf[32];
			const size_t r_mem = buminiz::tinfl_decompress_mem_to_mem(out_buf, sizeof(out_buf), valid_z.data(), valid_z.size(),
				buminiz::TINFL_FLAG_PARSE_ZLIB_HEADER | buminiz::TINFL_FLAG_COMPUTE_ADLER32);
			buminiz::mz_ulong zlen = sizeof(out_buf);
			const int r_unc = buminiz::mz_uncompress(out_buf, &zlen, valid_z.data(), (buminiz::mz_ulong)valid_z.size());
			uint8_vec s_out;
			const int r_mz = run_canary_mz_inflate(valid_z.data(), valid_z.size(), true, 0U, sizeof(out_buf), s_out);
			checks++;
			if ((r_mem != sizeof(s_msg)) || (r_unc != buminiz::MZ_OK) || (zlen != sizeof(s_msg)) ||
				(r_mz != buminiz::MZ_STREAM_END) || (s_out.size() != sizeof(s_msg)) ||
				(memcmp(s_out.data(), s_msg, sizeof(s_msg)) != 0))
			{
				printf("FAILED: CINFO=7 valid control failed\n");
				failures++;
			}
		}

		// Invalid CINFO = 8 (0x88, 0x1C -> (0x88*256 + 0x1C) == 34844 == 1124*31) and CINFO = 15 (0xF8, 0x00 -> (0xF8*256 + 0x00) == 63488 == 2048*31).
		static const struct { const char* name; uint8_t cmf; uint8_t flg; } s_bad_cinfo[] = {
			{ "CINFO=8",  0x88U, 0x1CU },
			{ "CINFO=15", 0xF8U, 0x00U }
		};
		for (size_t bi = 0; bi < sizeof(s_bad_cinfo) / sizeof(s_bad_cinfo[0]); bi++)
		{
			// Verify test vector integrity so rejection can only be triggered by CINFO > 7 (not FCHECK, FDICT, or CM).
			checks++;
			if ((((uint32_t)s_bad_cinfo[bi].cmf * 256U + (uint32_t)s_bad_cinfo[bi].flg) % 31U != 0U) ||
				((s_bad_cinfo[bi].flg & 32U) != 0U) ||
				((s_bad_cinfo[bi].cmf & 15U) != 8U) ||
				((s_bad_cinfo[bi].cmf >> 4) <= 7U))
			{
				printf("FAILED: %s test vector header is malformed (cmf=0x%02X flg=0x%02X)\n",
					s_bad_cinfo[bi].name, s_bad_cinfo[bi].cmf, s_bad_cinfo[bi].flg);
				failures++;
			}

			uint8_vec bad_z = valid_z;
			bad_z[0] = s_bad_cinfo[bi].cmf;
			bad_z[1] = s_bad_cinfo[bi].flg;

			uint8_t out_buf[32];
			const size_t r_mem1 = buminiz::tinfl_decompress_mem_to_mem(out_buf, sizeof(out_buf), bad_z.data(), bad_z.size(), buminiz::TINFL_FLAG_PARSE_ZLIB_HEADER);
			const size_t r_mem2 = buminiz::tinfl_decompress_mem_to_mem(out_buf, sizeof(out_buf), bad_z.data(), bad_z.size(), buminiz::TINFL_FLAG_PARSE_ZLIB_HEADER | buminiz::TINFL_FLAG_COMPUTE_ADLER32);
			buminiz::mz_ulong zlen = sizeof(out_buf);
			const int r_unc = buminiz::mz_uncompress(out_buf, &zlen, bad_z.data(), (buminiz::mz_ulong)bad_z.size());
			uint8_vec s_out;
			int persist_mz = buminiz::MZ_OK;
			const int r_mz = run_canary_mz_inflate(bad_z.data(), bad_z.size(), true, 0U, sizeof(out_buf), s_out, &persist_mz);
			buminiz::tinfl_status persist_st = buminiz::TINFL_STATUS_DONE;
			const buminiz::tinfl_status r_wrap = run_canary_wrapping_tinfl(bad_z.data(), bad_z.size(), true, TINFL_LZ_DICT_SIZE, 0U, s_out, &persist_st);
			const int r_cb = run_canary_mem_to_callback(bad_z.data(), bad_z.size(), true, s_out);

			checks++;
			if ((r_mem1 != TINFL_DECOMPRESS_MEM_TO_MEM_FAILED) || (r_mem2 != TINFL_DECOMPRESS_MEM_TO_MEM_FAILED) ||
				(r_unc != buminiz::MZ_DATA_ERROR) || (r_mz != buminiz::MZ_DATA_ERROR) || (persist_mz != buminiz::MZ_DATA_ERROR) ||
				(r_wrap != buminiz::TINFL_STATUS_FAILED) || (persist_st != buminiz::TINFL_STATUS_FAILED) || (r_cb != 0))
			{
				printf("FAILED: %s was not rejected across all paths (mem1=%zu mem2=%zu unc=%d mz=%d wrap=%d cb=%d)\n",
					s_bad_cinfo[bi].name, r_mem1, r_mem2, r_unc, r_mz, (int)r_wrap, r_cb);
				failures++;
			}
		}
	}

	printf("-miniz: %u checks, %u failures: %s\n", checks, failures, failures ? "FAILED" : "PASSED");
	return !failures;
}

static uint64_t rand_fnv1a_u32(uint64_t h, uint32_t v)
{
	uint8_t b[4] = { (uint8_t)(v & 0xFFu), (uint8_t)((v >> 8) & 0xFFu), (uint8_t)((v >> 16) & 0xFFu), (uint8_t)((v >> 24) & 0xFFu) };
	return hash_fnv1a64(b, 4, h);
}

static uint32_t rand_float_to_u32(float f)
{
	uint32_t u = 0;
	memcpy(&u, &f, sizeof(u));
	return u;
}

static double rand_chi2_zscore(double chi2, uint32_t df)
{
	// Wilson-Hilferty cube-root approximation to standard normal z-score for chi^2(df)
	const double k = (double)df;
	const double c = 2.0 / (9.0 * k);
	return (cbrt(chi2 / k) - (1.0 - c)) / sqrt(c);
}

static bool test_rand(uint32_t seed, uint32_t num_draws)
{
	uint32_t failures = 0;
	auto fail = [&](const char* msg)
	{
		fprintf(stderr, "test_rand FAIL: %s\n", msg);
		failures++;
	};

	const uint32_t N = maximum<uint32_t>(num_draws, 10000u);
	printf("test_rand: seed=%u draws=%u\n", seed, N);

	// 1. Hostile bounds & edge cases
	{
		basisu::rand r(seed);

		if (r.irand(0, 0) != 0 || r.irand(-7, -7) != -7 || r.irand(INT_MIN, INT_MIN) != INT_MIN || r.irand(INT_MAX, INT_MAX) != INT_MAX)
			fail("irand(x, x) != x");

		bool saw_neg = false, saw_pos = false;
		for (uint32_t i = 0; i < 4096; i++)
		{
			int v = r.irand(INT_MIN, INT_MAX);
			if (v < 0) saw_neg = true;
			if (v > 0) saw_pos = true;
			int v2 = r.irand(INT_MIN, INT_MAX - 1);
			if (v2 == INT_MAX) { fail("irand(INT_MIN, INT_MAX-1) returned INT_MAX"); break; }
		}
		if (!saw_neg || !saw_pos)
			fail("irand(INT_MIN, INT_MAX) failed to span both signs");

		for (uint32_t i = 0; i < 4096; i++)
		{
			if (r.iprob(0)) { fail("iprob(0) returned true"); break; }
			if (!r.iprob(100)) { fail("iprob(100) returned false"); break; }
		}

		const float eq_vals[] = { 0.0f, -0.0f, 1.0f, -123.5f, FLT_MAX, -FLT_MAX };
		for (float v : eq_vals)
		{
			if (r.frand(v, v) != v) { fail("frand(v, v) != v"); break; }
		}

		const struct { float l, h; } frand_ranges[] = {
			{ 0.0f, 1.0f },
			{ -100.0f, 100.0f },
			{ -FLT_MAX, FLT_MAX },
			{ -2e38f, 2e38f },
			{ std::nextafterf(1.0f, 0.0f), 1.0f },
			{ -1.0f, std::nextafterf(-1.0f, 0.0f) },
			{ 0.0f, FLT_TRUE_MIN },
			{ -FLT_TRUE_MIN, FLT_TRUE_MIN },
			{ 0.0f, 4.0f * FLT_TRUE_MIN }
		};
		for (const auto& rg : frand_ranges)
		{
			for (uint32_t i = 0; i < 4096; i++)
			{
				float x = r.frand(rg.l, rg.h);
				if (!std::isfinite(x) || !(x >= rg.l) || !(x < rg.h))
				{
					fprintf(stderr, "test_rand FAIL: frand(%.9g, %.9g) out of range: %.9g\n", rg.l, rg.h, x);
					failures++;
					break;
				}
			}
		}

		for (uint32_t i = 0; i < 1024; i++)
		{
			float g0 = r.gaussian(3.25f, 0.0f);
			if (g0 != 3.25f) { fail("gaussian(3.25f, 0.0f) != 3.25f"); break; }
			float g = r.gaussian(-5.0f, 2.5f);
			if (!std::isfinite(g)) { fail("gaussian returned non-finite"); break; }
		}
	}

	// 2. Seed reset & constructor equivalence (incl. mid-pair gaussian spare reset)
	{
		basisu::rand a(seed + 17u);
		basisu::rand b;
		b.seed(seed + 17u);
		for (uint32_t i = 0; i < 256; i++)
		{
			if (a.urand32() != b.urand32()) { fail("rand(s) != seed(s) on urand32"); break; }
		}
		(void)a.gaussian(0.0f, 1.0f); // leaves m_has_spare == true
		a.seed(seed + 99u);
		b.seed(seed + 99u);
		for (uint32_t i = 0; i < 256; i++)
		{
			if (rand_float_to_u32(a.gaussian(0.0f, 1.0f)) != rand_float_to_u32(b.gaussian(0.0f, 1.0f)))
			{
				fail("seed() failed to reset gaussian spare state");
				break;
			}
		}
	}

	// 3. Statistical goodness-of-fit: irand chi-squared across diverse ranges
	{
		basisu::rand r(seed ^ 0x13579BDFu);
		const uint32_t ks[] = { 2, 3, 7, 16, 36, 97, 100, 1000 };
		for (uint32_t k : ks)
		{
			basisu::vector<uint32_t> hist(k);
			for (uint32_t i = 0; i < N; i++)
			{
				int v = r.irand(0, (int)k - 1);
				if (v < 0 || v >= (int)k) { fail("irand out of [0, k-1]"); break; }
				hist[(uint32_t)v]++;
			}
			const double expected = (double)N / (double)k;
			double chi2 = 0.0;
			for (uint32_t j = 0; j < k; j++)
			{
				double d = (double)hist[j] - expected;
				chi2 += (d * d) / expected;
			}
			double z = rand_chi2_zscore(chi2, k - 1);
			if (fabs(z) > 4.5)
			{
				fprintf(stderr, "test_rand FAIL: irand(0,%u) chi2=%.2f df=%u z=%.2f\n", k - 1, chi2, k - 1, z);
				failures++;
			}
		}
	}

	// 4. Statistical: urand32 bit frequencies, bit() serial pairs & runs, byte() 256-bin chi2
	{
		basisu::rand r(seed ^ 0x2468ACE0u);
		uint32_t bit_counts[32] = { 0 };
		for (uint32_t i = 0; i < N; i++)
		{
			uint32_t v = r.urand32();
			for (uint32_t b = 0; b < 32; b++)
				bit_counts[b] += (v >> b) & 1u;
		}
		const double bit_sd = sqrt(0.25 * (double)N);
		for (uint32_t b = 0; b < 32; b++)
		{
			double z = ((double)bit_counts[b] - 0.5 * (double)N) / bit_sd;
			if (fabs(z) > 4.5)
			{
				fprintf(stderr, "test_rand FAIL: urand32 bit %u count=%u z=%.2f\n", b, bit_counts[b], z);
				failures++;
			}
		}

		uint32_t pair_hist[4] = { 0, 0, 0, 0 };
		uint32_t ones = 0, runs = 1;
		bool prev = r.bit();
		if (prev) ones++;
		for (uint32_t i = 1; i < N; i++)
		{
			bool cur = r.bit();
			if (cur) ones++;
			if (cur != prev) runs++;
			if ((i & 1u) == 1u)
				pair_hist[((uint32_t)prev << 1) | (uint32_t)cur]++;
			prev = cur;
		}
		const double pair_exp = (double)(N / 2) * 0.25;
		double pair_chi2 = 0.0;
		for (int p = 0; p < 4; p++)
		{
			double d = (double)pair_hist[p] - pair_exp;
			pair_chi2 += (d * d) / pair_exp;
		}
		const double ones_z = ((double)ones - 0.5 * (double)N) / sqrt(0.25 * (double)N);
		const double runs_z = ((double)runs - (0.5 * (double)N + 0.5)) / sqrt(0.25 * (double)(N - 1));
		if (fabs(ones_z) > 4.5 || fabs(rand_chi2_zscore(pair_chi2, 3)) > 4.5 || fabs(runs_z) > 4.5)
		{
			fprintf(stderr, "test_rand FAIL: bit() ones_z=%.2f pair_chi2=%.2f runs_z=%.2f\n", ones_z, pair_chi2, runs_z);
			failures++;
		}

		uint32_t byte_hist[256] = { 0 };
		for (uint32_t i = 0; i < N; i++)
			byte_hist[r.byte()]++;
		const double byte_exp = (double)N / 256.0;
		double byte_chi2 = 0.0;
		for (int j = 0; j < 256; j++)
		{
			double d = (double)byte_hist[j] - byte_exp;
			byte_chi2 += (d * d) / byte_exp;
		}
		if (fabs(rand_chi2_zscore(byte_chi2, 255)) > 4.5)
		{
			fprintf(stderr, "test_rand FAIL: byte() chi2=%.2f\n", byte_chi2);
			failures++;
		}
	}

	// 5. Statistical: frand(0, 1) moments + 100-bin chi-squared
	{
		basisu::rand r(seed ^ 0x55AA33CCu);
		uint32_t bins[100] = { 0 };
		double sum = 0.0, sum2 = 0.0;
		for (uint32_t i = 0; i < N; i++)
		{
			float x = r.frand(0.0f, 1.0f);
			if (!(x >= 0.0f && x < 1.0f)) { fail("frand(0,1) out of bounds"); break; }
			uint32_t bi = (uint32_t)(x * 100.0f);
			if (bi >= 100u) bi = 99u;
			bins[bi]++;
			sum += (double)x;
			sum2 += (double)x * (double)x;
		}
		const double mean = sum / (double)N;
		const double var = sum2 / (double)N - mean * mean;
		const double exp_bin = (double)N / 100.0;
		double chi2 = 0.0;
		for (int j = 0; j < 100; j++)
		{
			double d = (double)bins[j] - exp_bin;
			chi2 += (d * d) / exp_bin;
		}
		const double mean_se = sqrt((1.0 / 12.0) / (double)N);
		if (fabs(mean - 0.5) > 5.0 * mean_se || fabs(var - (1.0 / 12.0)) > 0.005 || fabs(rand_chi2_zscore(chi2, 99)) > 4.5)
		{
			fprintf(stderr, "test_rand FAIL: frand(0,1) mean=%.6f var=%.6f chi2=%.2f\n", mean, var, chi2);
			failures++;
		}
	}

	// 6. Statistical: gaussian(0, 1) moments (mean, stddev, skewness, excess kurtosis) & quantiles
	{
		basisu::rand r(seed ^ 0xCAFEBABEu);
		double m1 = 0.0, m2 = 0.0, m3 = 0.0, m4 = 0.0;
		uint32_t q1 = 0, q2 = 0, q3 = 0;
		for (uint32_t i = 0; i < N; i++)
		{
			double x = (double)r.gaussian(0.0f, 1.0f);
			double ax = fabs(x);
			if (ax <= 1.0) q1++;
			if (ax <= 2.0) q2++;
			if (ax <= 3.0) q3++;
			double x2 = x * x;
			m1 += x;
			m2 += x2;
			m3 += x2 * x;
			m4 += x2 * x2;
		}
		const double mean = m1 / (double)N;
		const double var = m2 / (double)N - mean * mean;
		const double sd = sqrt(var);
		const double skew = (m3 / (double)N - 3.0 * mean * var - mean * mean * mean) / (var * sd);
		const double ex_kurt = (m4 / (double)N - 4.0 * mean * (m3 / (double)N) + 6.0 * mean * mean * (m2 / (double)N) - 3.0 * mean * mean * mean * mean) / (var * var) - 3.0;
		const double f1 = (double)q1 / (double)N;
		const double f2 = (double)q2 / (double)N;
		const double f3 = (double)q3 / (double)N;
		const double k_sigma = 6.0;
		const double mean_lim = maximum(k_sigma / sqrt((double)N), 1e-4);
		const double sd_lim = maximum(k_sigma / sqrt(2.0 * (double)N), 1e-4);
		const double skew_lim = maximum(k_sigma * sqrt(6.0 / (double)N), 1e-4);
		const double kurt_lim = maximum(k_sigma * sqrt(24.0 / (double)N), 1e-4);
		const double p1 = 0.68268949, p2 = 0.95449974, p3 = 0.99730020;
		const double f1_lim = maximum(k_sigma * sqrt(p1 * (1.0 - p1) / (double)N), 1e-4);
		const double f2_lim = maximum(k_sigma * sqrt(p2 * (1.0 - p2) / (double)N), 1e-4);
		const double f3_lim = maximum(k_sigma * sqrt(p3 * (1.0 - p3) / (double)N), 1e-4);
		if (fabs(mean) > mean_lim || fabs(sd - 1.0) > sd_lim || fabs(skew) > skew_lim || fabs(ex_kurt) > kurt_lim ||
			fabs(f1 - p1) > f1_lim || fabs(f2 - p2) > f2_lim || fabs(f3 - p3) > f3_lim)
		{
			fprintf(stderr, "test_rand FAIL: gaussian(0,1) mean=%.5f sd=%.5f skew=%.5f ex_kurt=%.5f q=[%.4f,%.4f,%.4f]\n",
				mean, sd, skew, ex_kurt, f1, f2, f3);
			failures++;
		}
		else
		{
			printf("  gaussian(0,1): mean=%.5f sd=%.5f skew=%.5f ex_kurt=%.5f 1s=%.4f 2s=%.4f 3s=%.4f\n",
				mean, sd, skew, ex_kurt, f1, f2, f3);
		}
	}

	// 7. Cross-OS / cross-STL pinned golden determinism (matches api_test util/rand/golden)
	if (seed == 1u)
	{
		basisu::rand r(0x5EED1234u);
		uint64_t h_u32 = 0xcbf29ce484222325ull;
		uint64_t h_irand = 0xcbf29ce484222325ull;
		uint64_t h_frand = 0xcbf29ce484222325ull;
		uint64_t h_gauss = 0xcbf29ce484222325ull;

		for (int i = 0; i < 10000; i++)
			h_u32 = rand_fnv1a_u32(h_u32, r.urand32());
		for (int i = 0; i < 10000; i++)
			h_irand = rand_fnv1a_u32(h_irand, (uint32_t)r.irand(-1000, 1000));
		for (int i = 0; i < 1000; i++)
			h_irand = rand_fnv1a_u32(h_irand, (uint32_t)r.irand(INT_MIN, INT_MAX));
		for (int i = 0; i < 10000; i++)
			h_frand = rand_fnv1a_u32(h_frand, rand_float_to_u32(r.frand(-10.0f, 25.0f)));
		for (int i = 0; i < 1000; i++)
			h_frand = rand_fnv1a_u32(h_frand, rand_float_to_u32(r.frand(-FLT_MAX, FLT_MAX)));
		for (int i = 0; i < 10000; i++)
			h_gauss = rand_fnv1a_u32(h_gauss, rand_float_to_u32(r.gaussian(0.0f, 1.0f)));
		for (int i = 0; i < 1000; i++)
			h_gauss = rand_fnv1a_u32(h_gauss, rand_float_to_u32(r.gaussian(-3.5f, 2.25f)));

		const uint64_t exp_u32 = 0x96F40C1C74FEF53AULL;
		const uint64_t exp_irand = 0xABD55BBD10A05E20ULL;
		const uint64_t exp_frand = 0x1AB9C416F19C84E4ULL;
		const uint64_t exp_gauss = 0x8EF6BF7ACF9189CBULL;

#if (defined(__i386__) && !defined(__SSE2_MATH__)) || (defined(_M_IX86) && (!defined(_M_IX86_FP) || (_M_IX86_FP < 2))) || (defined(FLT_EVAL_METHOD) && (FLT_EVAL_METHOD == 2))
		const bool is_x87_fp = true;
#else
		const bool is_x87_fp = false;
#endif
		const bool is_fma_fp = basisu::check_fp_environment().m_fma_contract;

		if (h_u32 != exp_u32 || h_irand != exp_irand || h_frand != exp_frand)
		{
			fprintf(stderr, "test_rand FAIL: golden hash mismatch u32=%016llX irand=%016llX frand=%016llX gauss=%016llX\n",
				(unsigned long long)h_u32, (unsigned long long)h_irand, (unsigned long long)h_frand, (unsigned long long)h_gauss);
			failures++;
		}
		else if (h_gauss != exp_gauss)
		{
			if (is_x87_fp || is_fma_fp)
			{
				printf("  golden hashes: 3/4 EXACT MATCH (u32/irand/frand); gaussian differs as expected under %s (got %016llX, ref %016llX)\n",
					is_x87_fp ? "x87" : "FMA contraction", (unsigned long long)h_gauss, (unsigned long long)exp_gauss);
			}
			else
			{
				fprintf(stderr, "test_rand FAIL: golden gaussian hash mismatch gauss=%016llX expected=%016llX\n",
					(unsigned long long)h_gauss, (unsigned long long)exp_gauss);
				failures++;
			}
		}
		else
		{
			printf("  golden hashes: 4/4 EXACT MATCH (u32/irand/frand/gaussian)\n");
		}
	}

	printf("test_rand: %s (failures=%u)\n", failures ? "FAILED" : "PASSED", failures);
	return !failures;
}

int main(int argc, const char** argv)
{
	basisu_print_debug_build_banner(); // first line of Debug builds: "DEBUG build (assertions enabled)" (encoder/basisu_debug_build.h)

	bool no_simd_flag = false;
	basisu::vector<const char*> filtered_args;
	filtered_args.push_back(argv[0]);
	for (int i = 1; i < argc; i++)
	{
		const char* a = argv[i];
		if ((strcasecmp(a, "-no_simd") == 0) || (strcasecmp(a, "--no_simd") == 0) ||
			(strcasecmp(a, "-no_sse") == 0) || (strcasecmp(a, "--no_sse") == 0))
		{
			no_simd_flag = true;
			continue;
		}
		filtered_args.push_back(a);
	}

	argc = (int)filtered_args.size();
	argv = filtered_args.data();

	if (argc < 2)
	{
		print_usage();
		return EXIT_FAILURE;
	}

	basisu_encoder_init(false, false, !no_simd_flag);

	bool status = false;

	if (strcmp(argv[1], "-pack_random") == 0)
	{
		const uint32_t seed = (argc > 2) ? (uint32_t)atoi(argv[2]) : 1;
		const uint32_t num_iters = (argc > 3) ? (uint32_t)atoi(argv[3]) : 64;
		status = test_pack_random(seed, maximum<uint32_t>(num_iters, 2));
	}
	else if (strcmp(argv[1], "-pack_ab") == 0)
	{
		if (argc < 3)
		{
			print_usage();
			return EXIT_FAILURE;
		}
		status = test_pack_ab(argc - 2, argv + 2);
	}
	else if (strcmp(argv[1], "-arith_random") == 0)
	{
		// strtoul, not atoi: seeds and iteration numbers are full 32-bit values
		const uint32_t seed = (argc > 2) ? (uint32_t)strtoul(argv[2], nullptr, 10) : 1;
		const uint32_t num_iters = (argc > 3) ? (uint32_t)strtoul(argv[3], nullptr, 10) : 1024;
		const uint32_t first_iter = (argc > 4) ? (uint32_t)strtoul(argv[4], nullptr, 10) : 0;
		status = test_arith_random(seed, maximum<uint32_t>(num_iters, 1), first_iter, 0.0);
	}
	else if (strcmp(argv[1], "-arith_random_secs") == 0)
	{
		const uint32_t seed = (argc > 2) ? (uint32_t)strtoul(argv[2], nullptr, 10) : 1;
		const double secs = (argc > 3) ? atof(argv[3]) : 60.0;
		status = test_arith_random(seed, 0, 0, maximum<double>(secs, .001));
	}
	else if (strcmp(argv[1], "-miniz") == 0)
	{
		status = test_miniz();
	}
	else if (strcmp(argv[1], "-rand") == 0)
	{
		const uint32_t seed = (argc > 2) ? (uint32_t)strtoul(argv[2], nullptr, 10) : 1u;
		const uint32_t draws = (argc > 3) ? (uint32_t)strtoul(argv[3], nullptr, 10) : 200000u;
		status = test_rand(seed, draws);
	}
	else if (strcmp(argv[1], "-huffman") == 0)
	{
		const int seed = (argc > 2) ? atoi(argv[2]) : 1;
		const uint32_t num_iters = (argc > 3) ? (uint32_t)strtoul(argv[3], nullptr, 10) : 1000u;
		status = basisu::huffman_test(seed, num_iters);
		printf("test_huffman (seed=%d, iters=%u): %s\n", seed, num_iters, status ? "PASSED" : "FAILED");
	}
	else
	{
		printf("Unknown test: %s\n", argv[1]);
		print_usage();
		return EXIT_FAILURE;
	}

	return status ? EXIT_SUCCESS : EXIT_FAILURE;
}
