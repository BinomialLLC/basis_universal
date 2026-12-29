// basisu_unpack_test.h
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
// basisu_unpack's self test (-test): the check harness and the helpers the test files share. Files: basisu_unpack_test.cpp (harness, run_self_test()),
// basisu_unpack_test_decoders.cpp, basisu_unpack_test_golden.cpp, basisu_unpack_test_writers.cpp, basisu_unpack_test_readers.cpp, basisu_unpack_test_unpacker.cpp,
// basisu_unpack_test_cli.cpp, basisu_unpack_test_astc_hdr.cpp. Every check is counted; failures print (the first 40 per group) and make the exit code 1.
#pragma once

#include "basisu_unpack_tool.h"

// ---- Harness (basisu_unpack_test.cpp)
extern uint32_t g_test_checks, g_test_failures, g_group_checks, g_group_failures;
extern const char* g_pTest_group;
#if defined(__GNUC__)
void check(bool cond, const char* pFmt, ...) __attribute__((format(printf, 2, 3)));
#else
void check(bool cond, const char* pFmt, ...);
#endif
void test_begin_group(const char* pName);
void test_end_group(const char* pNote = nullptr);
// Something this run's checks need isn't available: pWhat (and the reason) is listed as NOT RUN on the self test's final line.
void test_not_run(const char* pWhat);
bool test_decode(unpack_format fmt, const void* pData, size_t size, uint32_t w, uint32_t h, unpacked_image& img, int astc_hdr = -1,
	bool astc_srgb = false, const uncompressed_layout* pLayout = nullptr, uint32_t pitch = 0);
float ref_half_to_float(uint32_t hbits);
float ref_small_float(uint32_t v, uint32_t mant_bits);
uint32_t ref_unorm(uint32_t v, uint32_t bits, uint32_t out_max);
uint32_t ref_replicate8(uint32_t v, uint32_t n);
bool same_float(float a, float b);
// Equal, or within 4 ULPs (counted in g_near_float_count: expected x87/FMA output differences, reported separately).
bool near_float(float a, float b);
// Unique per process and call (process id, high-resolution time, a counter): temp file names of concurrent -test runs never collide (U3 review
// S4). Not drawn from the tests' fixed-seed generator.
std::string get_test_unique_tag();
extern uint32_t g_near_float_count;

// ---- Shared structures
// A pool of random valid ASTC blocks per block size: LDR-only blocks, and HDR blocks.
struct astc_block_pool
{
	basisu::vector<uint8_vec> m_ldr, m_hdr;		// [size index] 16 bytes per block
};

// One in-memory test file and the packed texture it holds.
struct reader_test_file
{
	std::string m_name;
	uint8_vec m_data;
	int m_tex_index = -1;		// into the packed texture list
	bool m_astc_single = false;	// .astc: one image (m_layer/m_face/m_level of the packed texture)
	uint32_t m_layer = 0, m_face = 0, m_level = 0;
};

// In-memory .basis / .ktx2 files made with basis_compressor.
// Redirects stdout or stderr to a file while alive (nullptr: the null device). stdout_silencer: the encoder prints some warnings
// unconditionally (e.g. the HDR rescale note), so -test silences it around basis_compressor; the -quiet test captures the CLI's output.
// WASI: wasi-libc has no dup/dup2, so nothing is redirected (stream_redirect_works() is false and the capture checks are skipped).
#if defined(__wasi__)
inline bool stream_redirect_works() { return false; }
#else
inline bool stream_redirect_works() { return true; }
#endif
struct stream_redirect
{
	FILE* m_pStream = nullptr;
	int m_saved = -1;
	explicit stream_redirect(FILE* pStream, const char* pPath = nullptr) : m_pStream(pStream)
	{
		fflush(pStream);
#if defined(__wasi__)
		(void)pPath;
#elif defined(_WIN32)
		FILE* pF = fopen(pPath ? pPath : "NUL", "w");
		if (pF)
		{
			m_saved = _dup(_fileno(pStream));
			_dup2(_fileno(pF), _fileno(pStream));
			fclose(pF);
		}
#else
		FILE* pF = fopen(pPath ? pPath : "/dev/null", "w");
		if (pF)
		{
			m_saved = dup(fileno(pStream));
			dup2(fileno(pF), fileno(pStream));
			fclose(pF);
		}
#endif
	}
	~stream_redirect()
	{
		fflush(m_pStream);
		if (m_saved >= 0)
		{
#if defined(__wasi__)
#elif defined(_WIN32)
			_dup2(m_saved, _fileno(m_pStream));
			_close(m_saved);
#else
			dup2(m_saved, fileno(m_pStream));
			close(m_saved);
#endif
		}
	}
	stream_redirect(const stream_redirect&) = delete;
	stream_redirect& operator=(const stream_redirect&) = delete;
};
struct stdout_silencer : stream_redirect
{
	stdout_silencer() : stream_redirect(stdout) {}
};

// Builds the compressor-made files used by the -test groups below and the -unpacker_fuzz corpus.
struct basis_test_files
{
	uint8_vec m_video_basis, m_video_ktx2;			// ETC1S video, 5 frames 48x32 with mips
	uint8_vec m_nonuni_uastc, m_nonuni_hdr;			// non-uniform 2D .basis: UASTC LDR 4x4 (3 images, mips), UASTC HDR 4x4 (2 images, mips)
	uint8_vec m_cube_basis;							// ETC1S cubemap with alpha, mips
	uint8_vec m_xu_basis, m_xu_ktx2;				// XUASTC LDR 12x12
	uint8_vec m_xu8x6_q40_basis;					// XUASTC LDR 8x6 at quality 40: the encoder writes DeblockFilterID; basisu_transcoder doesn't deblock it
	uint8_vec m_xu12_nodeblock_basis;				// XUASTC LDR 12x12 encoded without deblocking (no key); basisu_transcoder deblocks it
	uint8_vec m_uastc_hdr_ktx2_raw;					// UASTC HDR 4x4 KTX2 without supercompression (ktx2_transcoder only)
	uint8_vec m_hdr_scaled_basis, m_hdr_scaled_ktx2;	// UASTC HDR 4x4 with values over the half range (KTXmapRange scale != 1)
	bool m_ok = false;
	std::string m_err;
};

// ---- basisu_unpack_test_decoders.cpp
bool pixel_matches(const unpacked_image& img, uint32_t x, uint32_t y, const double* pExpected);
void test_uncompressed(basisu::rand& rng);
void test_bc4_bc5_snorm();
void build_eac_block(uint8_t* pBlk, uint32_t base, uint32_t mul, uint32_t table, const uint32_t* pSels /* row-major */);
void test_eac(basisu::rand& rng);
void build_etc_block(uint8_t* b, uint32_t r, int dr, uint32_t g, int dg, uint32_t bl, int db, uint32_t cw1, uint32_t cw2, bool diff_bit, bool flip,
	const uint32_t* pIdx);
void test_etc2_a1(basisu::rand& rng);
void test_atc_and_bc1(basisu::rand& rng);
void test_dispatch_vs_gpu_image(basisu::rand& rng);
void make_astc_void_extent(uint8_t* pBlk, bool hdr, uint16_t r, uint16_t g, uint16_t b, uint16_t a);
void test_invalid_blocks(basisu::rand& rng);
void test_astc_agreement(basisu::rand& rng);
void test_bc6h_mode11(basisu::rand& rng);
void test_small_and_validation(basisu::rand& rng);
void test_pvrtc1_2bpp();

// ---- basisu_unpack_test_golden.cpp
struct golden_result
{
	std::string m_name;
	uint32_t m_seed = 0, m_blocks = 0, m_forced = 0;
	uint64_t m_pixel_hash = 0, m_map_hash = 0;
	uint32_t m_invalid = 0;
	bool m_ok = false;				// the whole-image decode succeeded
	bool m_block_sum_ok = true;		// the per-block statuses match the whole image's invalid count
	uint32_t m_region_mismatch = 0;	// blocks whose decode alone differs from their region of the whole image
	std::string m_coverage;			// mode counts ("" for formats without modes)
	std::string m_coverage_fail;	// the counts below their minimum
};
void compute_golden_hashes(basisu::vector<golden_result>& results);
void print_golden_table(const basisu::vector<golden_result>& results);
void test_golden_hashes();

// ---- basisu_unpack_test_writers.cpp
extern uint32_t g_test_png_idat_chunks;
extern bool g_test_png_srgb;
bool test_read_png(const uint8_vec& f, uint32_t& w, uint32_t& h, uint32_t& chans, uint32_t& bits, basisu::vector<uint16_t>& samples, std::string& err);
std::string get_test_temp_dir();
void test_png_writer(basisu::rand& rng);
bool read_png_output(const unpack_output& o, uint32_t& w, uint32_t& h, uint32_t& chans, uint32_t& bits, basisu::vector<uint16_t>& samples);
void test_save_policy(basisu::rand& rng);

// ---- basisu_unpack_test_readers.cpp
void build_astc_pools(basisu::rand& rng, astc_block_pool& pool);
unpack_format packed_to_unpack_format(dds_output_format f);
void make_random_packed(basisu::rand& rng, const astc_block_pool& pool, dds_output_format fmt, uint32_t w, uint32_t h, uint32_t levels, uint32_t layers,
	uint32_t faces, bool srgb, packed_texture& tex);
uint32_t compare_with_packed(const unpacked_image& img, const packed_texture& tex, uint32_t layer, uint32_t face, uint32_t level, bool astc_srgb, std::string& err);
bool ktx2_to_zlib(const uint8_vec& src, uint8_vec& dst);
bool ktx1_to_big_endian(const uint8_vec& src, uint8_vec& dst, std::string& err);
bool make_pvr(const packed_texture& tex, bool big_endian, uint8_vec& out);
void build_reader_corpus(basisu::rand& rng, basisu::vector<packed_texture>& texs, basisu::vector<reader_test_file>& files);
void test_readers(basisu::rand& rng);
void append_le32(uint8_vec& v, uint32_t x);
void append_kv(uint8_vec& kvd, const std::string& key, const std::string& value);
uint8_vec make_kvd(uint32_t n, bool same);
uint8_vec make_ktx1(const uint8_vec& kvd, uint32_t gl_type = 0x1401, uint32_t gl_format = 0x1908, uint32_t gl_internal = 0x8058, uint32_t w = 1,
	uint32_t h = 1, const uint8_vec* pData = nullptr);
uint8_vec make_ktx2(const uint8_vec& kvd, uint32_t level_count = 1, uint32_t dfd_len = 28);
uint8_vec make_pvr_meta(const uint8_vec& meta, uint32_t faces = 1);
void append_pvr_record(uint8_vec& meta, uint32_t key, const uint8_vec& data);
uint8_vec make_dds_array(uint32_t n);
bool has_warning(const texture_file_reader& r, const char* pText);
bool has_workaround_warning(const texture_file_reader& r, const char* pText);
void test_reader_hardening();
void put_le32(uint8_vec& v, size_t ofs, uint32_t x);
uint8_vec make_cmp_dds(uint32_t fourcc, uint32_t w, uint32_t h, uint32_t levels, const uint8_vec& data, uint32_t level0_size);
uint8_vec make_etcpak_dds(uint32_t w, uint32_t h, uint32_t levels, uint32_t bytes_per_block, const uint8_vec& data);
bool has_nonstd_warning(const texture_unpacker& u);
std::string read_text_file(const std::string& fn);
void test_nonstandard_dds(basisu::rand& rng);

// ---- basisu_unpack_fuzz.cpp
bool kv_flood(basisu::rand& rng, uint8_vec& d);
void fuzz_one_unpacker(const uint8_vec& d, bool use_transcoder, uint32_t max_kv, uint64_t& parsed, uint64_t& rejected, uint64_t& decoded,
	uint64_t& decode_failed, uint64_t& saved);

// ---- basisu_unpack_test_unpacker.cpp
uint32_t diff_images(const unpacked_image& a, const unpacked_image& b);
bool unpacker_decode(const uint8_vec& d, const unpack_params& p, basisu::vector<unpacked_subresource>& out, unpack_route* pRoute, std::string& err);
unpack_params unpack_params_with_flags(uint32_t flags, bool use_transcoder = true);
void test_unpacker_routing(basisu::rand& rng);
void test_unpacker_rewrap(basisu::rand& rng);
bool make_basis_file(basist::basis_tex_format mode, basist::basis_texture_type tt, const basisu::vector<image>& ldr, const basisu::vector<imagef>& hdr, bool mips,
	uint8_vec* pBasis, uint8_vec* pKTX2, job_pool& jp, std::string& err, int quality = -1, int deblocking_mode = -1, bool ktx2_zstd = true);
image make_test_image(basisu::rand& rng, uint32_t w, uint32_t h, uint32_t seed, bool alpha);
imagef make_test_image_hdr(basisu::rand& rng, uint32_t w, uint32_t h, float peak);
void build_basis_test_files(basisu::rand& rng, basis_test_files& t);
void build_unpacker_corpus(basisu::rand& rng, basisu::vector<uint8_vec>& files);
void test_unpacker_basis(basisu::rand& rng);
bool patch_ktx2_map_range(uint8_vec& f, float scale, float offset);
void test_unpacker_map_range(basisu::rand& rng);
void test_unpacker_hardening(basisu::rand& rng);

// ---- basisu_unpack_test_astc_hdr.cpp
// A UASTC HDR 4x4 KTX2 (DFD model 167) -> its standard ASTC HDR 4x4 twin (model 162, KTX-Software's DFD), the same blocks. False if f isn't one.
bool ktx2_astc_hdr4x4_dfd_flip(uint8_vec& f);
void test_unpacker_astc_hdr_4x4();
void test_unpacker_astc_hdr_wxh();
bool make_astc_hdr_alpha_files(basisu::rand& rng, uint8_vec& astc_file, uint8_vec& ktx2_file, uint8_vec* pBlocks, std::string& err);
void test_unpacker_astc_hdr_alpha();

// ---- basisu_unpack_test_cli.cpp
basisu::vector<std::string> png_chunk_types(const uint8_vec& f);
bool has_chunk(const basisu::vector<std::string>& types, const char* pType);
uint8_vec make_dx10_dds(uint32_t dxgi, uint32_t w, uint32_t h, uint32_t bytes_per_pixel, const uint8_vec& data);
bool cli_read_png(const std::string& fn, uint32_t& w, uint32_t& h, uint32_t& chans, uint32_t& bits, basisu::vector<uint16_t>& samples,
	basisu::vector<std::string>* pChunks = nullptr);
bool file_exists(const std::string& fn);
void test_cli(basisu::rand& rng);
