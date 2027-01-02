// File: api_test.h - basisu_api_test: a transcoder API regression tool.
// It generates its inputs in-process with the encoder, then checks the transcoder APIs (.basis, KTX2, the C API and DDS) against each other,
// against the source images, and against the API's error handling rules. --full also checks goldens of the files tracked in test_files/.
#pragma once

#include "../encoder/basisu_comp.h"
#include "../encoder/basisu_gpu_texture.h"
#include "../encoder/basisu_wasm_transcoder_api.h"
#include "../transcoder/basisu_transcoder.h"
#include <atomic>
#include <string>
#include <vector>

namespace at
{
	using basist::transcoder_texture_format;
	using basist::basis_tex_format;
	typedef basisu::uint8_vec bytes;

	// ---- Cases and reporting (api_test_main.cpp)
	// Case ids are "<group>/<input>/..." (a few have no input part). They are stable: --case reruns one, and DESIGN.md documents them.
	enum class tier { cQuick, cFull, cExtended };	// cExtended: --full plus the nightly heavy parts (see DESIGN.md)

	struct options
	{
		tier m_tier = tier::cQuick;	// --full: more inputs, targets and mutations; --extended: --full plus the heavy parts
		bool m_list = false;		// --list: print the case ids only
		bool m_verbose = false;		// -v, --v, --verbose
		bool m_quiet = false;		// -q, --q, --quiet: omit the startup notice banner
		std::string m_filter;		// --filter: run only cases whose id contains this
		std::string m_groups;		// --group: ",a,b," (exact group names), empty = all
		std::string m_case;			// --case: run only the case with exactly this id
		uint32_t m_seed = 1;		// --seed: the corrupt/<input>/mut_<k> mutants
		std::string m_golden;		// --golden: the goldens file (default: test_files/api_test_goldens.txt, searched for)
		bool m_golden_write = false;	// --golden-write: rewrite m_golden from this run's outputs
		std::string m_golden_dump;	// --golden-dump: write golden_psnr.txt and the reference RGBA32 images to this directory (implies --full)
		std::string m_golden_ref;	// --golden-ref: measure against the reference build's RGBA32 images in this directory (its --golden-dump)
		std::string m_ktx2_files;	// --ktx2-files: the BC1-5/BC7 KTX2 test file folder (else BASISU_KTX2_TEST_FILES), see at_ktx2bc.cpp

		bool full() const { return m_tier >= tier::cFull; }
		bool extended() const { return m_tier >= tier::cExtended; }
	};
	extern options g_opts;

	// Starts a case. Returns false if the case shouldn't run (filtered out, or --list). Every case_begin() that returns true needs a case_end().
	bool case_begin(const char* pFmt, ...);
	void case_fail(const char* pFmt, ...);	// records a failure of the current case (prints one FAIL line)
	// A mismatch against a hash or count recorded from the reference build (SSE/x64 without FMA contraction). In an x87 or FMA-contraction build
	// (fp_variant()), whose float math legitimately rounds differently (normal builds disable FMA contraction via -ffp-contract=off / /fp:precise,
	// enforced by simd/no_fp_contraction except under --golden-dump), it's an expected output difference: one
	// "DIFF (expected, <variant>)" line, not a failure (the case still passes; SUMMARY counts it in expected_diffs). Its quality is checked against
	// the reference build instead: --golden-dump writes per-image PSNRs that api_test/compare_golden_dumps.py compares (more than 0.1 dB below the
	// reference, 0.25 dB for x87, is a failure). In a reference build it's a failure, exactly like case_fail().
	void case_expected_diff(const char* pFmt, ...);
	// "x87" (32-bit x86 with x87 float math), "fma" (the compiler fuses a * b + c, e.g. intentional FMA --golden-dump builds),
	// or nullptr for the reference float math. Detected at compile time (x87) and with a runtime probe (FMA contraction).
	const char* fp_variant();
	// Runtime IEEE-754 FMA-contraction probe (tests both float32 and float64 a * b + c without constant folding).
	bool fma_contraction_detected(float* pF32 = nullptr, double* pF64 = nullptr);
	void case_skip(const char* pWhy);		// marks the current case as skipped
	void case_end();
	bool case_failed();					// true if the current case has failed so far
	bool group_enabled(const char* pGroup);	// false if --group/--case excludes every case of this group
	void setup_fail(const char* pFmt, ...);	// a failure outside of any case (e.g. an encode failed): exit code 2
	void vlog(const char* pFmt, ...);		// printed with -v only

	// Caller errors (BASIST_ASSERT_CALLER_ERROR(), Debug builds of the test's own transcoder and C API, see at_assert_hook.h) are recorded
	// instead of asserting. A misuse case calls expect_caller_error() right after its one misuse call: Debug needs min_count..max_count records
	// (normally exactly one), the first from function pFunc (as __func__ names it) in source file pFile (e.g. "basisu_transcoder.cpp"); "a|b"
	// accepts either name. Release: none. Any other record fails the case at case_end() (or, outside a case, the run).
	struct caller_error_record { std::string m_file; int m_line; std::string m_func; };
	std::vector<caller_error_record> take_caller_errors();
	bool caller_errors_pending();	// true if there are caller-error records (case_end() fails them)
	void expect_caller_error(const char* pFile, const char* pFunc, uint32_t min_count = 1, uint32_t max_count = 1);

	// Release builds (NDEBUG) compile the asserts out: no caller-error records.
#ifdef NDEBUG
	const bool g_release = true;
#else
	const bool g_release = false;
#endif

	uint64_t fnv1a64(const void* p, size_t n, uint64_t h = 0xCBF29CE484222325ull);
	std::string self_exe();		// this executable's path
	uint32_t total_failed();	// failed cases so far, +1 after a setup error
	uint64_t own_transcoder_config_fingerprint();	// at_transcoder.cpp: basist::get_build_config_fingerprint() of the test's own transcoder build
	bool hdrimage_internal_set_initialized(bool on);	// at_transcoder.cpp: toggles basist::g_transcoder_initialized for uninitialized-guard tests
	bool idct_internal_parity_check(uint32_t num_iters, std::string& err_msg);	// at_transcoder.cpp: grid_weight_dct SIMD vs scalar parity across all valid grids
	uint32_t mip_internal_simd_kind();	// at_transcoder.cpp: 0 none, 1 SSE 4.1 / WASM SIMD, 2 AArch64 NEON
	bool transcoder_internal_set_simd(bool on);	// at_transcoder.cpp: toggles runtime transcoder SIMD switch
	bool transcoder_internal_astc_dec_simd_active();	// at_transcoder.cpp: true when the XUASTC LDR ASTC decoder SIMD backend is active
	uint64_t transcoder_internal_astc_dec_simd_calls(basist::astc_dec_simd_kernel_id id);	// at_transcoder.cpp: per-kernel ASTC decoder SIMD dispatch hook counter
	uint64_t transcoder_internal_astc_dec_simd_total_calls();	// at_transcoder.cpp: total ASTC decoder SIMD dispatch hook calls across all kernels
	void transcoder_internal_reset_astc_dec_simd_calls();	// at_transcoder.cpp
	bool astc_dec_internal_arithmetic_and_tables_check(bool full_interp_sweep, std::string& err_msg);	// at_transcoder.cpp: upsample table + exhaustive interpolation identity check
	uint64_t transcoder_internal_bc1_simd_calls();	// at_transcoder.cpp: BC1 SIMD dispatch hook counter
	void transcoder_internal_reset_bc1_simd_calls();	// at_transcoder.cpp
	uint64_t transcoder_internal_bc4_simd_calls();	// at_transcoder.cpp: BC4 SIMD dispatch hook counter
	void transcoder_internal_reset_bc4_simd_calls();	// at_transcoder.cpp
	uint64_t transcoder_internal_bc7f_simd_calls(basist::bc7f::bc7f_simd_kernel_id id);	// at_transcoder.cpp: per-kernel BC7F SIMD dispatch hook counter
	uint64_t transcoder_internal_bc7f_simd_total_calls();	// at_transcoder.cpp: total BC7F SIMD dispatch hook calls across all kernels
	void transcoder_internal_reset_bc7f_simd_calls();	// at_transcoder.cpp
	uint64_t transcoder_internal_idct_simd_calls(basist::idct_simd_kernel_id id);	// at_transcoder.cpp: per-kernel XUASTC weight-grid IDCT SIMD dispatch hook counter
	uint64_t transcoder_internal_idct_simd_total_calls();	// at_transcoder.cpp
	void transcoder_internal_reset_idct_simd_calls();	// at_transcoder.cpp
	uint64_t transcoder_internal_xbc7_idct_simd_calls(basist::xbc7_idct_simd_kernel_id id);	// at_transcoder.cpp: per-kernel XUBC7 4x4 fixed-point IDCT SIMD dispatch hook counter
	void transcoder_internal_reset_xbc7_idct_simd_calls();	// at_transcoder.cpp
	uint64_t transcoder_internal_deblock_simd_calls(bool is_banded, bool is_inplace);	// at_transcoder.cpp: XUASTC deblock SIMD dispatch hook counter
	uint64_t transcoder_internal_deblock_row_simd_calls(bool is_vert);	// at_transcoder.cpp: XUASTC deblock leaf ISA row SIMD hook counter
	void transcoder_internal_reset_deblock_simd_calls();	// at_transcoder.cpp
	uint32_t deblock_internal_expected_backend();	// at_transcoder.cpp: expected basist::deblock_simd_backend when SIMD is enabled
	bool deblock_internal_guard_check(bool full_mode, std::string& err_msg);	// at_transcoder.cpp: direct deblock SIMD row/band guard-byte + alignment check
	uint32_t astc_pack_internal_simd_backend();	// at_transcoder.cpp: 0 none, 1 SSE 4.1, 2 WASM SIMD128, 3 ARM64 NEON
	uint64_t transcoder_internal_astc_pack_simd_calls(basist::astc_pack_simd_kernel_id id);	// at_transcoder.cpp: per-kernel astc_pack SIMD dispatch hook counter
	uint64_t transcoder_internal_astc_pack_simd_total_calls();	// at_transcoder.cpp
	void transcoder_internal_reset_astc_pack_simd_calls();	// at_transcoder.cpp
	uint64_t transcoder_internal_mip_simd_calls(basist::mip_simd_kernel_id id);	// at_transcoder.cpp: per-kernel mip box/CR4 SIMD dispatch hook counter
	uint64_t transcoder_internal_mip_simd_total_calls();	// at_transcoder.cpp
	void transcoder_internal_reset_mip_simd_calls();	// at_transcoder.cpp
	uint64_t transcoder_internal_hdr_mip_simd_calls(basist::hdr_mip_simd_kernel_id id);	// at_transcoder.cpp: per-kernel HDR mip box SIMD dispatch hook counter
	uint64_t transcoder_internal_hdr_mip_simd_total_calls();	// at_transcoder.cpp
	void transcoder_internal_reset_hdr_mip_simd_calls();	// at_transcoder.cpp
	uint64_t transcoder_internal_etc1f_simd_calls(basist::etc1f::etc1f_simd_kernel_id id);	// at_transcoder.cpp: per-kernel etc1f SIMD dispatch hook counter
	uint64_t transcoder_internal_etc1f_simd_total_calls();	// at_transcoder.cpp
	void transcoder_internal_reset_etc1f_simd_calls();	// at_transcoder.cpp
	uint64_t transcoder_internal_eac_simd_calls(basist::eac_simd_kernel_id id);	// at_transcoder.cpp: per-kernel EAC SIMD dispatch hook counter
	uint64_t transcoder_internal_eac_simd_total_calls();	// at_transcoder.cpp
	void transcoder_internal_reset_eac_simd_calls();	// at_transcoder.cpp
	uint64_t transcoder_internal_bc7_astc_simd_calls(basist::bc7f::bc7_astc_simd_kernel_id id);	// at_transcoder.cpp: per-kernel BC7->ASTC SIMD dispatch hook counter
	uint64_t transcoder_internal_bc7_astc_simd_total_calls();	// at_transcoder.cpp
	void transcoder_internal_reset_bc7_astc_simd_calls();	// at_transcoder.cpp
	bool eac_internal_simd_expected();	// at_transcoder.cpp: true when EAC SIMD backend (SSE 4.1 / WASM SIMD / NEON, little-endian) is compiled & available
	uint64_t transcoder_internal_etc2f_simd_calls(basist::etc2f::etc2f_simd_kernel_id id);	// at_transcoder.cpp: per-kernel etc2f SIMD dispatch hook counter
	uint64_t transcoder_internal_etc2f_simd_total_calls();	// at_transcoder.cpp
	void transcoder_internal_reset_etc2f_simd_calls();	// at_transcoder.cpp
	bool etc1f_internal_verify_eval_oracle(std::string& err_msg);	// at_transcoder.cpp: independent decoded-palette SSE & selector-packing oracle for eval_and_pack_subblock_rgb / eval_subblock_gray_sse
	uint64_t encoder_internal_cppspmd_simd_calls(uint32_t kernel_id);	// at_kernels_sse.cpp: 0..6 ETC1S cppspmd SSE4.1 kernels
	void encoder_internal_reset_cppspmd_simd_calls();	// at_kernels_sse.cpp
	bool mip_box_internal_exact_check(uint32_t num_rand, std::string& err_msg);	// at_transcoder.cpp: direct mip_linear_2x2_x4() + mip_downsample() SIMD vs scalar exactness
	bool mip_cr4_internal_exact_check(uint32_t num_rand, std::string& err_msg);	// at_transcoder.cpp: direct mip_cr4_*_simd() + mip_downsample_cr4() SIMD vs scalar exactness
	bool hdr_mip_box_internal_exact_check(bool full_mode, bool allow_x87_1ulp, uint64_t& out_mip_hash, bool& out_x87_diff, std::string& err_msg);	// at_transcoder.cpp: direct hdrimgxc::downsample() SIMD vs scalar exactness + deterministic hash
	bool xbc7_idct_internal_parity_check(uint32_t num_iters, std::string& err_msg);	// at_transcoder.cpp: direct XUBC7 4x4 fixed16_16 IDCT + weight epilogue SIMD vs scalar parity check
	bool transcoder_internal_verify_init_tables(std::string& err_msg);	// at_transcoder.cpp: brute-force oracle & exact SHA-256 verification of BC7 mode 5/6, BC1, and ASTC single-color init LUTs

	// ---- Inputs (at_inputs.cpp)
	enum class container { cBasis, cKTX2, cDDS };

	struct input
	{
		std::string m_name;			// unique, e.g. "etc1s_61x37.ktx2"
		std::string m_content;		// the .basis and .ktx2 of one encode share it: their outputs must be identical
		std::string m_dds_source;	// DDS: m_content of the KTX2 it was made from (its passthrough target must match that file's output)
		container m_kind = container::cKTX2;
		basis_tex_format m_fmt = basis_tex_format::cETC1S;	// the encoded format (DDS: the source KTX2's)
		bool m_hdr = false, m_zstd = false, m_video = false;
		bool m_thread_input = false;	// big enough that the threaded transcodes must queue tasks
		// XUASTC / ASTC LDR: the encode wrote DeblockFilterID (read from its KTX2 file: ktx2_transcoder::get_deblocking_filter_index(); the .basis
		// file of the same encode carries the same key, and both containers deblock by default exactly when it's set).
		bool m_deblock_key = false;
		int m_source = -1;			// index into g_sources of level 0 / layer 0 / face 0 (or frame 0), -1 = none
		bytes m_data;
	};

	struct source_image
	{
		basisu::image m_ldr;
		basisu::imagef m_hdr;
	};

	extern std::vector<input> g_inputs;
	extern std::vector<input> g_ll_inputs;	// --quick only: .basis inputs for the low-level classes g_inputs has no input for
	extern std::vector<input> g_ext_inputs;	// --extended only: the 128x128 seed files of the corrupt/<input>/xmut_<k> mutants (no other group uses them)
	extern std::vector<source_image> g_sources;

	void build_inputs();
	const input* find_input(const char* pName);	// in g_inputs or g_ll_inputs

	// ---- One input opened through every API that reads its container (at_api.cpp)
	enum class api { cBasis, cKTX2, cKTX2State, cCAPI, cCAPIState, cDDS, cDDSCAPI };
	const char* api_name(api a);

	struct xcode
	{
		uint32_t m_level = 0, m_layer = 0, m_face = 0;
		transcoder_texture_format m_fmt = transcoder_texture_format::cTFRGBA32;
		uint32_t m_flags = 0, m_pitch = 0, m_rows = 0;
		int m_c0 = -1, m_c1 = -1;	// channel0/channel1 (BC4, BC5, EAC R11, EAC RG11), passed to every API (-1 = auto (the default))
	};

	class opened
	{
	public:
		explicit opened(const input& in);
		~opened();
		opened(const opened&) = delete;
		opened& operator=(const opened&) = delete;

		bool ok() const { return m_ok; }
		const std::vector<api>& apis() const { return m_apis; }
		uint32_t levels() const { return m_levels; }
		uint32_t layers() const { return m_layers; }	// >= 1
		uint32_t faces() const { return m_faces; }
		bool dims(uint32_t level, uint32_t layer, uint32_t face, uint32_t& w, uint32_t& h) const;
		bool supported(transcoder_texture_format fmt) const;	// basis_is_format_supported(), or the DDS query

		bool transcode(api a, const xcode& x, void* pOut, uint32_t out_units);

		const input& m_in;
		basist::basisu_transcoder m_basis;
		basist::ktx2_transcoder m_ktx2;
		basist::ktx2_transcoder_state m_ktx2_state;
		basist::dds_transcoder m_dds;
		uint64_t m_capi = 0, m_capi_state = 0;
		uint64_t m_dds_capi = 0;	// bt_dds_open() handle (DDS inputs)

	private:
		bool m_ok = false;
		std::vector<api> m_apis;
		uint32_t m_levels = 0, m_layers = 1, m_faces = 1;
	};

	// The default output size of a w x h image in fmt, in blocks or pixels (what transcode_image_level() takes).
	uint32_t out_units(transcoder_texture_format fmt, uint32_t w, uint32_t h);
	uint32_t unit_bytes(transcoder_texture_format fmt);
	// True if fmt is PVRTC1 and the image isn't a power of 2 (ETC1S/UASTC LDR 4x4: its 4x4 block grid): a quiet false, not an error.
	bool pvrtc1_npot(transcoder_texture_format fmt, basis_tex_format src_fmt, uint32_t w, uint32_t h);
	inline bool is_pvrtc1(transcoder_texture_format fmt) { return (fmt == transcoder_texture_format::cTFPVRTC1_4_RGB) || (fmt == transcoder_texture_format::cTFPVRTC1_4_RGBA); }
	inline uint64_t capi_ptr(const void* p) { return (uint64_t)(uintptr_t)p; }

	// An output buffer with guard bytes after the payload. All of it starts as one fill byte.
	struct guarded
	{
		enum { cGuardBytes = 64 };
		bytes m_buf;
		size_t m_size = 0;
		uint8_t m_fill = 0;

		void init(size_t payload_bytes, uint8_t fill) { m_size = payload_bytes; m_fill = fill; m_buf.resize(payload_bytes + cGuardBytes); memset(m_buf.data(), fill, m_buf.size()); }
		uint8_t* data() { return m_buf.data(); }
		bool guard_ok() const { return range_is_fill(m_size, m_buf.size()); }
		bool untouched() const { return range_is_fill(0, m_buf.size()); }
		bytes payload() const { bytes b(m_size); if (m_size) memcpy(b.data(), m_buf.data(), m_size); return b; }
		bool range_is_fill(size_t a, size_t b) const { for (size_t i = a; i < b; i++) if (m_buf[i] != m_fill) return false; return true; }
	};

	// Transcodes x into a fresh guarded buffer of out_units units. Returns the API's result. Fails the case if the guard bytes were written.
	bool run(opened& o, api a, const xcode& x, uint32_t out_units, bytes& out, uint8_t fill = 0xCD);

	// ---- Shared check helpers (at_checks.cpp)
	const char* fmt_name(transcoder_texture_format fmt);
	bool same(const bytes& a, const bytes& b);
	bool level0(opened& o, transcoder_texture_format fmt, bytes& out, api a);	// level 0 / layer 0 / face 0, default layout
	// A success must write every byte: a and b are the same transcode into buffers prefilled with different bytes (first n bytes compared).
	void expect_all_written(const char* pWhat, const bytes& a, const bytes& b, size_t n);
	// A BC3 output (other targets: no check) whose color half could decode as a BC1 3 color block fails the case.
	void expect_bc3_four_color(const char* pWhat, transcoder_texture_format fmt, const bytes& out);

	// ---- ETC1 validity (at_etc1valid.cpp): cTFETC1_RGB output (other targets: no check) whose blocks aren't all plain ETC1 (an ETC2 T, H or
	// planar block, basisu::get_etc2_rgb_block_mode()) fails the case, naming the file, API, flags, level/layer/face (-1: unknown) and block coordinates.
	// (etc2f, the full ETC2 RGB encoder, may only reach cTFETC2_RGB and ETC2 RGBA's color half; the etc1 group also checks cTFETC2_RGB's invariants.)
	struct etc1_ctx { std::string m_file; const char* m_pAPI; const char* m_pSource; uint32_t m_flags; int m_level, m_layer, m_face; };
	const char* etc1_source_name(const input& in);
	// A w x h image's blocks at a row pitch of pitch blocks (0: tight), in size bytes.
	void expect_etc1_valid(const etc1_ctx& c, transcoder_texture_format fmt, const void* pBlocks, size_t size, uint32_t w, uint32_t h, uint32_t pitch = 0);
	void expect_etc1_valid(opened& o, api a, const xcode& x, const void* pBlocks, size_t size);	// run()'s transcodes
	void check_etc1_valid();	// group etc1
	void report_etc1_valid();	// the ETC1VALID summary lines, and (--golden-write) the mode goldens file

	// ---- Threading (at_checks.cpp, at_lowlevel.cpp): a job pool adapter that counts the tasks queued into it (the test hook that proves a threaded
	// transcode really used the pool), and the job pool thread counts of the ETC1S HQ chroma filter checks.
	class counting_pool : public basisu::transcoder_job_pool_adapter
	{
	public:
		explicit counting_pool(basisu::job_pool& jp) : transcoder_job_pool_adapter(jp) { }
		virtual void queue_task(job_group_handle h, job_task_func_ptr pTask, void* pData, uint32_t task_index) noexcept override
		{
			m_tasks++;
			transcoder_job_pool_adapter::queue_task(h, pTask, pData, task_index);
		}
		std::atomic<uint64_t> m_tasks{ 0 };
	};
	static const uint32_t g_chroma_thread_counts[] = { 1, 2, 3, 4, 8, 16 };
	const uint32_t NUM_CHROMA_THREAD_COUNTS = sizeof(g_chroma_thread_counts) / sizeof(g_chroma_thread_counts[0]);

	// The ETC1S HQ chroma filter re-encoders' availability in the test's own transcoder build (the transcoder's own guards: BASISD_SUPPORT_BC7_MODE5,
	// BASISD_ETC1S_CHROMA_FILTER_BC1/ASTC/ETC2). RGBA32 needs no re-encoder.
#if (!defined(BASISD_SUPPORT_BC7_MODE5) || BASISD_SUPPORT_BC7_MODE5)
	#define AT_HQ_BC7 1
#else
	#define AT_HQ_BC7 0
#endif
#if (!defined(BASISD_SUPPORT_UASTC) || BASISD_SUPPORT_UASTC) && (!defined(BASISD_SUPPORT_DXT1) || BASISD_SUPPORT_DXT1)
	#define AT_HQ_BC1 1
#else
	#define AT_HQ_BC1 0
#endif
#if BASISD_SUPPORT_XUASTC && (!defined(BASISD_SUPPORT_ASTC) || BASISD_SUPPORT_ASTC)
	#define AT_HQ_ASTC 1
#else
	#define AT_HQ_ASTC 0
#endif
#if BASISD_SUPPORT_XUASTC && (!defined(BASISD_SUPPORT_FULL_ETC2_ENCODER) || BASISD_SUPPORT_FULL_ETC2_ENCODER)
	#define AT_HQ_ETC2 1
#else
	#define AT_HQ_ETC2 0
#endif

	// Is a golden row's target compiled out of the test's own transcoder build on purpose (so its rows can't be used, and that's no regression)? Only
	// ETC2 RGBA from ETC1S with BASISD_SUPPORT_ETC2_EAC_A8=0 (ETC2 RGB stays supported there).
	inline bool golden_target_compiled_out(transcoder_texture_format fmt, bool etc1s)
	{
#if defined(BASISD_SUPPORT_ETC2_EAC_A8) && (BASISD_SUPPORT_ETC2_EAC_A8 == 0)
		return (etc1s) && (fmt == transcoder_texture_format::cTFETC2_RGBA);
#else
		BASISU_NOTE_UNUSED(fmt);
		BASISU_NOTE_UNUSED(etc1s);
		return false;
#endif
	}

	// Is ETC1S -> fmt chroma filtered with cDecodeFlagsETC1SHighQualityChromaFiltering (transcode_image_level(); has_alpha: the file has alpha slices, whose ASTC output isn't)?
	inline bool chroma_target_filtered(transcoder_texture_format fmt, bool has_alpha)
	{
		switch (fmt)
		{
		case transcoder_texture_format::cTFBC7_RGBA: return AT_HQ_BC7 != 0;
		case transcoder_texture_format::cTFBC1_RGB: case transcoder_texture_format::cTFBC3_RGBA: return AT_HQ_BC1 != 0;
		case transcoder_texture_format::cTFASTC_LDR_4x4_RGBA: return (AT_HQ_ASTC != 0) && (!has_alpha);
		case transcoder_texture_format::cTFETC2_RGBA: return AT_HQ_ETC2 != 0;
		case transcoder_texture_format::cTFETC2_RGB: return AT_HQ_ETC2 != 0;	// its color slice (the alpha slice, from cDecodeFlagsTranscodeAlphaDataToOpaqueFormats, never is)
		case transcoder_texture_format::cTFRGBA32: return true;
		default: return false;
		}
	}

	// The number of job pool tasks (bands) the ETC1S HQ chroma filter pass of one num_blocks_x x num_blocks_y slice queues with a threads-thread pool,
	// 0 if it's filtered serially: the documented banding (see BASISU_ETC1S_CHROMA_FILTER_MIN_BLOCKS_PER_BAND and transcoder_job_pool in
	// basisu_transcoder.h), so the tests check the exact task count. Follows the build's macros.
	inline uint32_t chroma_filter_bands(uint32_t num_blocks_x, uint32_t num_blocks_y, uint32_t threads)
	{
		if ((threads <= 1) || (((uint64_t)num_blocks_x * num_blocks_y) <= (uint64_t)BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS))
			return 0;
		const uint32_t target_bands = basisu::minimum<uint32_t>(threads, 1024U) * 4U;
		const uint64_t min_rows = ((uint64_t)(BASISU_ETC1S_CHROMA_FILTER_MIN_BLOCKS_PER_BAND) + num_blocks_x - 1) / basisu::maximum<uint32_t>(num_blocks_x, 1U);
		const uint32_t rows = basisu::maximum<uint32_t>((num_blocks_y + target_bands - 1) / target_bands, (uint32_t)basisu::minimum<uint64_t>(min_rows, num_blocks_y), 1U);
		return (rows >= num_blocks_y) ? 0 : ((num_blocks_y + rows - 1) / rows);
	}
	// The threading inputs are sized to give 2+ bands at the default band size (1024 blocks) or a smaller one; a larger override may make them serial.
	const bool g_chroma_default_banding = (BASISU_ETC1S_CHROMA_FILTER_MIN_BLOCKS_PER_BAND) <= 1024;

	// The number of job pool tasks (bands) basisu_rt_encode_image() / basisu_rt_encode_image_etc1_rgb_a() queue for a num_blocks_x x num_blocks_y image with a
	// threads-thread pool and rt_encode_params::m_allow_job_pool, 0 if encoded serially: the documented banding (BASISU_RT_ENCODE_MIN_THREADED_BLOCKS
	// and BASISU_RT_ENCODE_MIN_BLOCKS_PER_BAND, otherwise the same split as chroma_filter_bands()). Follows the build's macros.
	inline uint32_t rt_encode_bands(uint32_t num_blocks_x, uint32_t num_blocks_y, uint32_t threads)
	{
		if ((threads <= 1) || (((uint64_t)num_blocks_x * num_blocks_y) <= (uint64_t)BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS))
			return 0;
		const uint64_t min_threaded_blocks = (uint64_t)(BASISU_RT_ENCODE_MIN_THREADED_BLOCKS);
		if (((uint64_t)num_blocks_x * num_blocks_y) < min_threaded_blocks)
			return 0;
		const uint32_t target_bands = basisu::minimum<uint32_t>(threads, 1024U) * 4U;
		const uint64_t min_rows = ((uint64_t)(BASISU_RT_ENCODE_MIN_BLOCKS_PER_BAND) + num_blocks_x - 1) / basisu::maximum<uint32_t>(num_blocks_x, 1U);
		const uint32_t rows = basisu::maximum<uint32_t>((num_blocks_y + target_bands - 1) / target_bands, (uint32_t)basisu::minimum<uint64_t>(min_rows, num_blocks_y), 1U);
		return (rows >= num_blocks_y) ? 0 : ((num_blocks_y + rows - 1) / rows);
	}
	// The rtenc threading images give 2+ bands at the default limits or smaller ones.
	const bool g_rt_default_banding = ((BASISU_RT_ENCODE_MIN_THREADED_BLOCKS) <= 1024) && ((BASISU_RT_ENCODE_MIN_BLOCKS_PER_BAND) <= 64);

#if BASISD_SUPPORT_IMAGE_DECODER_WUFFS || BASISD_SUPPORT_IMAGE_DECODER_LIBJPEG
	// The steps per multithreaded streaming buffer before the "at least 2" check: threads x BASISU_IMAGE_TRANSCODER_STREAM_STEPS_PER_THREAD within the
	// byte budget, and with 4+ threads at most max(2 x threads, ceil(total_steps / 4)). KEEP IN SYNC with libjpeg_transcode() in basisu_image_transcoder.inl.
	inline uint64_t image_stream_buf_steps(uint32_t threads, uint64_t step_bytes, uint64_t total_steps)
	{
		uint64_t buf_steps = basisu::minimum<uint64_t>((uint64_t)threads * (uint64_t)(BASISU_IMAGE_TRANSCODER_STREAM_STEPS_PER_THREAD),
			((uint64_t)(BASISU_IMAGE_TRANSCODER_MAX_STREAM_BYTES) / 2) / step_bytes);
		if (threads >= 4)
			buf_steps = basisu::minimum<uint64_t>(buf_steps, basisu::maximum<uint64_t>((uint64_t)threads * 2, (total_steps + 3) / 4));
		return buf_steps;
	}
	// The number of job pool tasks a libjpeg_decode_method::cStreaming transcode (image_transcoder, libjpeg) of a width x height JPEG with num_comps (1 or 3)
	// decoded components queues to an rt_encode block format with cDecodeFlagsAllowJobPool and a threads-thread global pool: one task per step when
	// multithreaded, 0 when it streams on the calling thread. *pGroups (optional): its job pool groups (one per row buffer), 0 when single threaded.
	// KEEP IN SYNC with libjpeg_transcode() in basisu_image_transcoder.inl. Follows the build's macros (api_test sets small ones target-wide).
	inline uint32_t image_stream_tasks(uint32_t width, uint32_t height, uint32_t num_comps, uint32_t threads, uint32_t* pGroups = nullptr)
	{
		if (pGroups)
			*pGroups = 0;
		const uint32_t nbx = (width + 3) / 4, nby = (height + 3) / 4;
		if ((threads <= 1) || (((uint64_t)nbx * nby) <= (uint64_t)BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS))
			return 0;
		const uint64_t step_block_rows = basisu::minimum<uint64_t>(basisu::maximum<uint64_t>(((uint64_t)(BASISU_IMAGE_TRANSCODER_STREAM_MIN_BLOCKS_PER_STEP) + nbx - 1) / nbx, 1), nby);
		const uint64_t step_rows = step_block_rows * 4;
		if (height <= step_rows)
			return 0;
		const uint64_t step_bytes = step_rows * width * num_comps;
		const uint64_t total_steps = (nby + step_block_rows - 1) / step_block_rows;
		const uint64_t buf_steps = image_stream_buf_steps(threads, step_bytes, total_steps);
		if (buf_steps < 2)
			return 0;
		const uint64_t buf_rows = basisu::minimum<uint64_t>(buf_steps * step_rows, (uint64_t)((height + 3) & ~3U));
		if (pGroups)
			*pGroups = (uint32_t)((height + buf_rows - 1) / buf_rows);
		return (uint32_t)((height + step_rows - 1) / step_rows);
	}

	// Whether libjpeg_decode_method::cAuto streams (true) or takes the groups path (false) for the same transcode as image_stream_tasks(): an rt_encode
	// block format with cDecodeFlagsAllowJobPool and a threads-thread global pool. It takes groups when the job pool is used (2+ threads, more than
	// BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS blocks) and the image fits one step, or one multithreaded streaming buffer with fewer than twice as
	// many steps as groups' rt_encode bands (rt_encode_bands() of the whole image, 1 if serial); it streams when a step is over a quarter of the byte
	// budget (fewer than 2 per buffer). KEEP IN SYNC with libjpeg_transcode() in basisu_image_transcoder.inl.
	inline bool image_auto_streams(uint32_t width, uint32_t height, uint32_t num_comps, uint32_t threads)
	{
		const uint32_t nbx = (width + 3) / 4, nby = (height + 3) / 4;
		if ((threads <= 1) || (((uint64_t)nbx * nby) <= (uint64_t)BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS))
			return true;
		const uint64_t step_block_rows = basisu::minimum<uint64_t>(basisu::maximum<uint64_t>(((uint64_t)(BASISU_IMAGE_TRANSCODER_STREAM_MIN_BLOCKS_PER_STEP) + nbx - 1) / nbx, 1), nby);
		const uint64_t step_rows = step_block_rows * 4;
		if (height <= step_rows)
			return false;
		const uint64_t height4 = (height + 3) & ~3U;
		const uint64_t step_bytes = step_rows * width * num_comps;
		const uint64_t total_steps = (nby + step_block_rows - 1) / step_block_rows;
		const uint64_t buf_steps = image_stream_buf_steps(threads, step_bytes, total_steps);
		if (buf_steps < 2)
			return true;
		if (basisu::minimum<uint64_t>(buf_steps * step_rows, height4) < height4)
			return true;
		// One buffer: groups, unless the image has at least twice as many steps as groups' rt_encode bands of the whole image (1 if serial).
		const uint64_t group_bands = basisu::maximum<uint32_t>(rt_encode_bands(nbx, nby, threads), 1U);
		return total_steps >= 2 * group_bands;
	}
#endif

	// The source kinds of hdr_bands(): which low-level transcoder an opt-in threaded ASTC HDR transcode runs (mirrors astc_hdr_band_kind in basisu_transcoder.cpp).
	enum hdr_band_kind
	{
		cHDRBandUASTC4x4,	// UASTC HDR 4x4: BASISU_UASTC_HDR_4X4_MIN_BLOCKS_PER_BAND
		cHDRBandStd4x4,		// standard ASTC HDR 4x4 (KTX2): BASISU_UASTC_HDR_4X4_MIN_BLOCKS_PER_BAND
		cHDRBand6x6,		// ASTC HDR 6x6: BASISU_ASTC_HDR_6X6_MIN_BLOCKS_PER_BAND
		cHDRBandStdWxH,		// standard ASTC HDR at the other 12 block sizes (KTX2): BASISU_ASTC_HDR_WXH_SMALL_MIN_BLOCKS_PER_BAND (under 32 texels: 5x4, 5x5,
							// 6x5) or BASISU_ASTC_HDR_WXH_MIN_BLOCKS_PER_BAND (8x5-12x12)
		cHDRBandImage		// not a source kind: hdr_image_transcoder's encodes (at_hdrimage.cpp adds BASISU_HDR_IMAGE_MIN_THREADED_BLOCKS): BASISU_HDR_IMAGE_MIN_BLOCKS_PER_BAND
	};

	// The band minimum (source blocks) of hdr_bands(): BASISU_UASTC_HDR_4X4_MIN_BLOCKS_PER_BAND for both 4x4 kinds, BASISU_ASTC_HDR_6X6_MIN_BLOCKS_PER_BAND
	// for 6x6, and for WxH BASISU_ASTC_HDR_WXH_SMALL_MIN_BLOCKS_PER_BAND when the block has fewer than 32 texels, else BASISU_ASTC_HDR_WXH_MIN_BLOCKS_PER_BAND.
	// KEEP IN SYNC with astc_hdr_min_blocks_per_band() in basisu_transcoder.cpp. Follows the build's macros.
	inline uint64_t hdr_min_blocks_per_band(hdr_band_kind kind, uint32_t src_block_width, uint32_t src_block_height)
	{
		if ((kind == cHDRBandUASTC4x4) || (kind == cHDRBandStd4x4))
			return (uint64_t)(BASISU_UASTC_HDR_4X4_MIN_BLOCKS_PER_BAND);
		if (kind == cHDRBandStdWxH)
			return ((src_block_width * src_block_height) < 32) ? (uint64_t)(BASISU_ASTC_HDR_WXH_SMALL_MIN_BLOCKS_PER_BAND) : (uint64_t)(BASISU_ASTC_HDR_WXH_MIN_BLOCKS_PER_BAND);
		if (kind == cHDRBandImage)
			return (uint64_t)(BASISU_HDR_IMAGE_MIN_BLOCKS_PER_BAND);
		return (uint64_t)(BASISU_ASTC_HDR_6X6_MIN_BLOCKS_PER_BAND);
	}

	// The number of job pool tasks (bands) an opt-in threaded ASTC HDR transcode of the given kind, with src_block_width x src_block_height source blocks, of
	// a num_blocks_x x num_blocks_y (source blocks) level queues with a threads-thread pool to a threaded target (BC6H, RGB_9E5, RGBA_HALF, RGB_HALF), 0 if
	// transcoded serially: the documented banding (the minimum from hdr_min_blocks_per_band(); the same split as chroma_filter_bands(); BC6H rounds the rows
	// per band up to a multiple of 4/gcd(src_block_height,4): 4x4 1, 6x6 2). KEEP IN SYNC with astc_hdr_block_rows_per_band() in basisu_transcoder.cpp.
	// Follows the build's macros.
	inline uint32_t hdr_bands(hdr_band_kind kind, uint32_t src_block_width, uint32_t src_block_height, uint32_t num_blocks_x, uint32_t num_blocks_y, uint32_t threads, bool bc6h)
	{
		if ((threads <= 1) || (((uint64_t)num_blocks_x * num_blocks_y) <= (uint64_t)BASISU_XUASTC_LDR_MIN_THREADED_TRANSCODE_BLOCKS))
			return 0;
		const uint64_t min_blocks = hdr_min_blocks_per_band(kind, src_block_width, src_block_height);
		const uint32_t target_bands = basisu::minimum<uint32_t>(threads, 1024U) * 4U;
		const uint64_t min_rows = (min_blocks + num_blocks_x - 1) / basisu::maximum<uint32_t>(num_blocks_x, 1U);
		uint64_t rows = basisu::maximum<uint64_t>((num_blocks_y + target_bands - 1) / target_bands, basisu::minimum<uint64_t>(min_rows, num_blocks_y), 1U);
		// The least number of source block rows whose texel height is a multiple of 4 (BC6H), else 1.
		const uint64_t m = (!bc6h) ? 1 : (((src_block_height & 3) == 0) ? 1 : (((src_block_height & 1) == 0) ? 2 : 4));
		rows = ((rows + m - 1) / m) * m;
		return (rows >= num_blocks_y) ? 0 : (uint32_t)((num_blocks_y + rows - 1) / rows);
	}
	// The HDR threading inputs give 2+ bands at the default band sizes or smaller ones; larger overrides may make them serial.
	const bool g_hdr_default_banding = ((BASISU_UASTC_HDR_4X4_MIN_BLOCKS_PER_BAND) <= 2048) && ((BASISU_ASTC_HDR_6X6_MIN_BLOCKS_PER_BAND) <= 512);
	// The same for the standard ASTC HDR WxH threading inputs (at_ktx2astchdrwxh.cpp), gated separately so WxH overrides don't disable the 4x4/6x6 checks.
	const bool g_hdr_wxh_default_banding = ((BASISU_ASTC_HDR_WXH_MIN_BLOCKS_PER_BAND) <= 128) && ((BASISU_ASTC_HDR_WXH_SMALL_MIN_BLOCKS_PER_BAND) <= 256);

	// ---- Check groups (at_checks.cpp, at_lowlevel.cpp, at_golden.cpp)
	void check_supported();
	void check_quality();
	void check_threading();
	void check_layout();
	void check_quiet_queries();
	void check_misuse();
	void check_stale_state();
	void check_corrupt();
	void check_lowlevel();
	void check_rt_encode();	// at_rtenc.cpp: group rtenc, basist::basisu_rt_encode_image()
	void check_bc7_opaque();	// at_bc7opaque.cpp: group bc7, bc7f's cPackBC7FlagExactOpaqueAlpha
	void check_ktx2_bc();		// at_ktx2bc.cpp: group ktx2bc, standard BC1-5/BC7 KTX2 files vs. their DDS twins (needs --ktx2-files)
	void check_ktx2_astc_hdr();	// at_ktx2astchdr.cpp: group astchdr4x4, standard ASTC HDR 4x4 KTX2 (cASTC_HDR_4x4) and the UASTC HDR 4x4 routing requirement
	// at_ktx2astchdr.cpp: turns a UASTC HDR 4x4 KTX2 (DFD model 167) into its standard ASTC HDR 4x4 twin (model 162, qualifiers SIGNED|FLOAT, sampleLower
	// -1.0f: KTX-Software's 44-byte DFD), same blocks. False (unchanged or partly changed) if f isn't one.
	bool astc_hdr4x4_dfd_flip(bytes& f);
	void check_ktx2_astc_hdr_wxh();	// at_ktx2astchdrwxh.cpp: group astchdr, standard ASTC HDR KTX2 at the other 12 block sizes (cASTC_HDR_5x4-cASTC_HDR_12x12)
	// at_ktx2bc.cpp: the KTX2 test file folder (--ktx2-files, else BASISU_KTX2_TEST_FILES; empty if neither), and the '/' separated paths (relative to dir)
	// of every .ktx2 file under dir/rel, recursively.
	std::string ktx2_files_dir();
	void list_ktx2_files(const std::string& dir, const std::string& rel, std::vector<std::string>& out);
	void check_level_count();	// at_checks.cpp: group levelcount, KTX2 3.7 levelCount <= the full mip chain (ktx2_transcoder::init())
	void check_ktx2_strict();	// at_checks.cpp: group ktx2strict, the KTX 2.0 layout/size/SGD/DFD rules of ktx2_transcoder::init() (crafted files), a failed init() clears
	void check_kvd_strict();	// at_checks.cpp: group kvdstrict, KTX2 3.11 key/value data: trailing bytes and duplicate keys rejected
	void check_kvd_write();		// at_checks.cpp: group kvdwrite, the encoder's key/values: sorted, identical duplicates once, conflicts/bad keys fail
	void check_simd();			// at_checks.cpp: group simd, after the normal startup the transcoder uses the SIMD path this build has (basisu_transcoder_get_simd_kind())
	void check_locale();		// at_checks.cpp: group locale, LDRUpconversionMultiplier read/written the same in the "C" and a comma decimal locale
	void check_mips();			// at_checks.cpp: group mips, supplied mipmap levels get level 0's source processing (C++ API)
	void check_resample();		// at_checks.cpp: group resample, source resampling with m_resample_filter / m_resample_filter_scale (C++ API)
	void check_div4();			// at_div4.cpp: group div4, basis_compressor_params::m_ensure_div4_mode cReplicate (pad to a width/height divisible by 4)
	void check_div4resize();	// at_div4.cpp: group div4resize, m_ensure_div4_mode cResize (resample to a width/height divisible by 4)
	void check_orient();		// at_orient.cpp: group orient, Y flipped KTX2 files record KTXorientation "ru" (none for cubemaps)
	void check_astc4x4();	// at_astc4x4.cpp: group astc4x4, ASTC LDR 4x4 output from every XUASTC LDR / ASTC LDR block size
	void check_astc_lrdo();	// at_astclrdo.cpp: group astclrdo, the LRDO level drives plain ASTC LDR's LZ-RDO stage through every encoder API
	void check_channels();	// at_channels.cpp: group channels, channel0/channel1 of BC4/BC5/EAC R11/RG11 from the Basis-family codecs (.basis/.ktx2)
	void check_etc1s_defaults();	// at_etc1sdef.cpp: group etc1sdef, ETC1S default codebook settings (quality -1, no cluster counts = quality 128)
	void check_image();	// at_image.cpp: group image, the optional JPEG/PNG/WebP image input (image_transcoder; skipped without the image decoder macros)
	void check_hdr_image();	// at_hdrimage.cpp: group hdrimage, the HDR image API (hdr_image_transcoder; skipped with BASISD_SUPPORT_HDR_IMAGE_INPUT=0)
	void check_util();		// at_util.cpp: group util, small encoder library helpers (is_valid_utf8(), file IDs/path keys/file_registry, get_path_status())
	void check_metrics();	// at_metrics.cpp: group metrics, fast LDR PSNR & PSNR-HVS/HVS-M vs. dual oracles across all backends (0-ULP on IEEE-754 float32; Win32 x86/x87/FMA aware)
	void check_golden();	// --full: hashes of the tracked test_files against the goldens file
	std::string test_files_dir();	// at_golden.cpp: the test_files directory with the tracked files, empty if not found
	// --golden-dump (at_golden.cpp): golden_dump_add() collects "<key> <psnr>" lines (keys: a case id, spaces replaced), golden_dump_write() writes them
	// to <dir>/golden_psnr.txt at the end of the run.
	void golden_dump_add(const std::string& key, double psnr, double worst_block_psnr, uint32_t pixels);
	void golden_dump_write();
} // namespace at
