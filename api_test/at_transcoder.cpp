// File: at_transcoder.cpp - basisu_api_test's own build of the transcoder, with the assert hook (at_assert_hook.h). It's compiled with the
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

// basisu_encoder library's definitions (CMakeLists.txt BASISU_LIB_DEFS, mirrored in basisu_api_test.vcxproj), and it replaces the library's
// copy at link time: the linker takes every transcoder symbol from here, so the library's basisu_transcoder object is never pulled in.
#include "at_assert_hook.h"

// The image transcoder's libjpeg streaming group size (a behavior-only macro, not in the build fingerprint): the minimum, so group image's "@libjpeg"
// inputs stream in many groups of rows (at_image.cpp). Normally set target-wide (CMakeLists.txt, basisu_api_test.vcxproj) with the streaming
// method's test constants; this is a fallback.
#ifndef BASISU_IMAGE_TRANSCODER_MAX_GROUP_BYTES
#define BASISU_IMAGE_TRANSCODER_MAX_GROUP_BYTES 4096
#endif

#include "../transcoder/basisu_transcoder.h"
#include <atomic>
#include <string>

static_assert(((basist::get_build_config_fingerprint() >> 26) & 1ull) == (uint64_t)(BASISD_TRANSCODER_NEON), "bit 26 must match BASISD_TRANSCODER_NEON");
static_assert(((basist::get_build_config_fingerprint() >> 28) & 1ull) == (uint64_t)(BASISU_DEBUG_CHECKS), "bit 28 must match BASISU_DEBUG_CHECKS");

namespace at
{
	// This build's basist::get_build_config_fingerprint(), seen like an encoder library TU sees it (the header only, before the .cpp's
	// defaults): main() compares it with the library's, basisu::get_lib_transcoder_config_fingerprint().
	uint64_t own_transcoder_config_fingerprint()
	{
		constexpr uint64_t k = basist::get_build_config_fingerprint(); // evaluated here, with this TU's configuration
		return k;
	}

	static std::atomic<uint64_t> g_bc1_simd_dispatch_calls{ 0 };
	static std::atomic<uint64_t> g_bc4_simd_dispatch_calls{ 0 };
	static std::atomic<uint64_t> g_bc7f_simd_kernel_calls[basist::bc7f::cBC7FSimdKernelCount];
	static std::atomic<uint64_t> g_idct_simd_kernel_calls[basist::cIdctSimd_Count];
	static std::atomic<uint64_t> g_xbc7_idct_simd_kernel_calls[basist::cXbc7IdctSimd_Count];
	// 0: serial OOP, 1: serial IP, 2: banded OOP, 3: banded IP
	static std::atomic<uint64_t> g_deblock_simd_dispatch_calls[4];
	// 0: horiz seam row, 1: vert seams row (leaf ISA row kernels)
	static std::atomic<uint64_t> g_deblock_row_simd_dispatch_calls[2];
	static std::atomic<uint64_t> g_astc_dec_simd_kernel_calls[basist::cASTCDecKernelCount];
	static std::atomic<uint64_t> g_astc_pack_simd_kernel_calls[basist::cASTCPackSimd_Count];
	static std::atomic<uint64_t> g_mip_simd_kernel_calls[basist::cMipSimd_Count];
	static std::atomic<uint64_t> g_hdr_mip_simd_kernel_calls[basist::cHdrMipSimd_Count];
	static std::atomic<uint64_t> g_etc1f_simd_kernel_calls[basist::etc1f::cETC1FSimd_Count];
	static std::atomic<uint64_t> g_eac_simd_kernel_calls[basist::cEACSimd_Count];
	static std::atomic<uint64_t> g_etc2f_simd_kernel_calls[basist::etc2f::cETC2FSimd_Count];
	static std::atomic<uint64_t> g_bc7_astc_simd_kernel_calls[basist::bc7f::cBC7ASTCSimd_Count];

	uint64_t transcoder_internal_bc1_simd_calls() { return g_bc1_simd_dispatch_calls.load(std::memory_order_relaxed); }
	void transcoder_internal_reset_bc1_simd_calls() { g_bc1_simd_dispatch_calls.store(0, std::memory_order_relaxed); }
	uint64_t transcoder_internal_bc4_simd_calls() { return g_bc4_simd_dispatch_calls.load(std::memory_order_relaxed); }
	void transcoder_internal_reset_bc4_simd_calls() { g_bc4_simd_dispatch_calls.store(0, std::memory_order_relaxed); }
	uint64_t transcoder_internal_bc7f_simd_calls(basist::bc7f::bc7f_simd_kernel_id id)
	{
		return ((uint32_t)id < (uint32_t)basist::bc7f::cBC7FSimdKernelCount) ? g_bc7f_simd_kernel_calls[(uint32_t)id].load(std::memory_order_relaxed) : 0;
	}
	uint64_t transcoder_internal_bc7f_simd_total_calls()
	{
		uint64_t total = 0;
		for (uint32_t i = 0; i < (uint32_t)basist::bc7f::cBC7FSimdKernelCount; i++)
			total += g_bc7f_simd_kernel_calls[i].load(std::memory_order_relaxed);
		return total;
	}
	void transcoder_internal_reset_bc7f_simd_calls()
	{
		for (uint32_t i = 0; i < (uint32_t)basist::bc7f::cBC7FSimdKernelCount; i++)
			g_bc7f_simd_kernel_calls[i].store(0, std::memory_order_relaxed);
	}
	uint64_t transcoder_internal_idct_simd_calls(basist::idct_simd_kernel_id id)
	{
		return ((uint32_t)id < (uint32_t)basist::cIdctSimd_Count) ? g_idct_simd_kernel_calls[(uint32_t)id].load(std::memory_order_relaxed) : 0;
	}
	uint64_t transcoder_internal_idct_simd_total_calls()
	{
		uint64_t total = 0;
		for (uint32_t i = 0; i < (uint32_t)basist::cIdctSimd_Count; i++)
			total += g_idct_simd_kernel_calls[i].load(std::memory_order_relaxed);
		return total;
	}
	void transcoder_internal_reset_idct_simd_calls()
	{
		for (uint32_t i = 0; i < (uint32_t)basist::cIdctSimd_Count; i++)
			g_idct_simd_kernel_calls[i].store(0, std::memory_order_relaxed);
	}
	uint64_t transcoder_internal_xbc7_idct_simd_calls(basist::xbc7_idct_simd_kernel_id id)
	{
		return ((uint32_t)id < (uint32_t)basist::cXbc7IdctSimd_Count) ? g_xbc7_idct_simd_kernel_calls[(uint32_t)id].load(std::memory_order_relaxed) : 0;
	}
	void transcoder_internal_reset_xbc7_idct_simd_calls()
	{
		for (uint32_t i = 0; i < (uint32_t)basist::cXbc7IdctSimd_Count; i++)
			g_xbc7_idct_simd_kernel_calls[i].store(0, std::memory_order_relaxed);
	}
	uint64_t transcoder_internal_deblock_simd_calls(bool is_banded, bool is_inplace)
	{
		const uint32_t idx = (is_banded ? 2u : 0u) | (is_inplace ? 1u : 0u);
		return g_deblock_simd_dispatch_calls[idx].load(std::memory_order_relaxed);
	}
	uint64_t transcoder_internal_deblock_row_simd_calls(bool is_vert)
	{
		return g_deblock_row_simd_dispatch_calls[is_vert ? 1u : 0u].load(std::memory_order_relaxed);
	}
	void transcoder_internal_reset_deblock_simd_calls()
	{
		for (uint32_t i = 0; i < 4u; i++)
			g_deblock_simd_dispatch_calls[i].store(0, std::memory_order_relaxed);
		for (uint32_t i = 0; i < 2u; i++)
			g_deblock_row_simd_dispatch_calls[i].store(0, std::memory_order_relaxed);
	}
	uint64_t transcoder_internal_astc_dec_simd_calls(basist::astc_dec_simd_kernel_id id)
	{
		return ((uint32_t)id < (uint32_t)basist::cASTCDecKernelCount) ? g_astc_dec_simd_kernel_calls[(uint32_t)id].load(std::memory_order_relaxed) : 0;
	}
	uint64_t transcoder_internal_astc_dec_simd_total_calls()
	{
		uint64_t total = 0;
		for (uint32_t i = 0; i < (uint32_t)basist::cASTCDecKernelCount; i++)
			total += g_astc_dec_simd_kernel_calls[i].load(std::memory_order_relaxed);
		return total;
	}
	void transcoder_internal_reset_astc_dec_simd_calls()
	{
		for (uint32_t i = 0; i < (uint32_t)basist::cASTCDecKernelCount; i++)
			g_astc_dec_simd_kernel_calls[i].store(0, std::memory_order_relaxed);
	}
	uint64_t transcoder_internal_astc_pack_simd_calls(basist::astc_pack_simd_kernel_id id)
	{
		return ((uint32_t)id < (uint32_t)basist::cASTCPackSimd_Count) ? g_astc_pack_simd_kernel_calls[(uint32_t)id].load(std::memory_order_relaxed) : 0;
	}
	uint64_t transcoder_internal_astc_pack_simd_total_calls()
	{
		uint64_t total = 0;
		for (uint32_t i = 0; i < (uint32_t)basist::cASTCPackSimd_Count; i++)
			total += g_astc_pack_simd_kernel_calls[i].load(std::memory_order_relaxed);
		return total;
	}
	void transcoder_internal_reset_astc_pack_simd_calls()
	{
		for (uint32_t i = 0; i < (uint32_t)basist::cASTCPackSimd_Count; i++)
			g_astc_pack_simd_kernel_calls[i].store(0, std::memory_order_relaxed);
	}
	uint64_t transcoder_internal_mip_simd_calls(basist::mip_simd_kernel_id id)
	{
		return ((uint32_t)id < (uint32_t)basist::cMipSimd_Count) ? g_mip_simd_kernel_calls[(uint32_t)id].load(std::memory_order_relaxed) : 0;
	}
	uint64_t transcoder_internal_mip_simd_total_calls()
	{
		uint64_t total = 0;
		for (uint32_t i = 0; i < (uint32_t)basist::cMipSimd_Count; i++)
			total += g_mip_simd_kernel_calls[i].load(std::memory_order_relaxed);
		return total;
	}
	void transcoder_internal_reset_mip_simd_calls()
	{
		for (uint32_t i = 0; i < (uint32_t)basist::cMipSimd_Count; i++)
			g_mip_simd_kernel_calls[i].store(0, std::memory_order_relaxed);
	}
	uint64_t transcoder_internal_hdr_mip_simd_calls(basist::hdr_mip_simd_kernel_id id)
	{
		return ((uint32_t)id < (uint32_t)basist::cHdrMipSimd_Count) ? g_hdr_mip_simd_kernel_calls[(uint32_t)id].load(std::memory_order_relaxed) : 0;
	}
	uint64_t transcoder_internal_hdr_mip_simd_total_calls()
	{
		uint64_t total = 0;
		for (uint32_t i = 0; i < (uint32_t)basist::cHdrMipSimd_Count; i++)
			total += g_hdr_mip_simd_kernel_calls[i].load(std::memory_order_relaxed);
		return total;
	}
	void transcoder_internal_reset_hdr_mip_simd_calls()
	{
		for (uint32_t i = 0; i < (uint32_t)basist::cHdrMipSimd_Count; i++)
			g_hdr_mip_simd_kernel_calls[i].store(0, std::memory_order_relaxed);
	}
	uint64_t transcoder_internal_etc1f_simd_calls(basist::etc1f::etc1f_simd_kernel_id id)
	{
		return ((uint32_t)id < (uint32_t)basist::etc1f::cETC1FSimd_Count) ? g_etc1f_simd_kernel_calls[(uint32_t)id].load(std::memory_order_relaxed) : 0;
	}
	uint64_t transcoder_internal_etc1f_simd_total_calls()
	{
		uint64_t total = 0;
		for (uint32_t i = 0; i < (uint32_t)basist::etc1f::cETC1FSimd_Count; i++)
			total += g_etc1f_simd_kernel_calls[i].load(std::memory_order_relaxed);
		return total;
	}
	void transcoder_internal_reset_etc1f_simd_calls()
	{
		for (uint32_t i = 0; i < (uint32_t)basist::etc1f::cETC1FSimd_Count; i++)
			g_etc1f_simd_kernel_calls[i].store(0, std::memory_order_relaxed);
	}
	uint64_t transcoder_internal_eac_simd_calls(basist::eac_simd_kernel_id id)
	{
		return ((uint32_t)id < (uint32_t)basist::cEACSimd_Count) ? g_eac_simd_kernel_calls[(uint32_t)id].load(std::memory_order_relaxed) : 0;
	}
	uint64_t transcoder_internal_eac_simd_total_calls()
	{
		uint64_t total = 0;
		for (uint32_t i = 0; i < (uint32_t)basist::cEACSimd_Count; i++)
			total += g_eac_simd_kernel_calls[i].load(std::memory_order_relaxed);
		return total;
	}
	void transcoder_internal_reset_eac_simd_calls()
	{
		for (uint32_t i = 0; i < (uint32_t)basist::cEACSimd_Count; i++)
			g_eac_simd_kernel_calls[i].store(0, std::memory_order_relaxed);
	}
	uint64_t transcoder_internal_etc2f_simd_calls(basist::etc2f::etc2f_simd_kernel_id id)
	{
		return ((uint32_t)id < (uint32_t)basist::etc2f::cETC2FSimd_Count) ? g_etc2f_simd_kernel_calls[(uint32_t)id].load(std::memory_order_relaxed) : 0;
	}
	uint64_t transcoder_internal_etc2f_simd_total_calls()
	{
		uint64_t total = 0;
		for (uint32_t i = 0; i < (uint32_t)basist::etc2f::cETC2FSimd_Count; i++)
			total += g_etc2f_simd_kernel_calls[i].load(std::memory_order_relaxed);
		return total;
	}
	void transcoder_internal_reset_etc2f_simd_calls()
	{
		for (uint32_t i = 0; i < (uint32_t)basist::etc2f::cETC2FSimd_Count; i++)
			g_etc2f_simd_kernel_calls[i].store(0, std::memory_order_relaxed);
	}
	uint64_t transcoder_internal_bc7_astc_simd_calls(basist::bc7f::bc7_astc_simd_kernel_id id)
	{
		return ((uint32_t)id < (uint32_t)basist::bc7f::cBC7ASTCSimd_Count) ? g_bc7_astc_simd_kernel_calls[(uint32_t)id].load(std::memory_order_relaxed) : 0;
	}
	uint64_t transcoder_internal_bc7_astc_simd_total_calls()
	{
		uint64_t total = 0;
		for (uint32_t i = 0; i < (uint32_t)basist::bc7f::cBC7ASTCSimd_Count; i++)
			total += g_bc7_astc_simd_kernel_calls[i].load(std::memory_order_relaxed);
		return total;
	}
	void transcoder_internal_reset_bc7_astc_simd_calls()
	{
		for (uint32_t i = 0; i < (uint32_t)basist::bc7f::cBC7ASTCSimd_Count; i++)
			g_bc7_astc_simd_kernel_calls[i].store(0, std::memory_order_relaxed);
	}
}

#define BASIST_BC1_SIMD_DISPATCH_HOOK() (::at::g_bc1_simd_dispatch_calls.fetch_add(1, std::memory_order_relaxed))
#define BASIST_BC4_SIMD_DISPATCH_HOOK() (::at::g_bc4_simd_dispatch_calls.fetch_add(1, std::memory_order_relaxed))
#define BASIST_BC7F_SIMD_DISPATCH_HOOK(kernel_id) (::at::g_bc7f_simd_kernel_calls[(uint32_t)(kernel_id)].fetch_add(1, std::memory_order_relaxed))
#define BASIST_IDCT_SIMD_DISPATCH_HOOK(kernel_id) (::at::g_idct_simd_kernel_calls[(uint32_t)(kernel_id)].fetch_add(1, std::memory_order_relaxed))
#define BASIST_XBC7_IDCT_SIMD_DISPATCH_HOOK(kernel_id) (::at::g_xbc7_idct_simd_kernel_calls[(uint32_t)(kernel_id)].fetch_add(1, std::memory_order_relaxed))
#define BASIST_DEBLOCK_SIMD_DISPATCH_HOOK(is_banded, is_inplace) (::at::g_deblock_simd_dispatch_calls[((is_banded) ? 2u : 0u) | ((is_inplace) ? 1u : 0u)].fetch_add(1, std::memory_order_relaxed))
#define BASIST_DEBLOCK_ROW_SIMD_DISPATCH_HOOK(is_vert) (::at::g_deblock_row_simd_dispatch_calls[(is_vert) ? 1u : 0u].fetch_add(1, std::memory_order_relaxed))
#define BASIST_ASTC_DEC_SIMD_DISPATCH_HOOK(kernel_id) (::at::g_astc_dec_simd_kernel_calls[(uint32_t)(kernel_id)].fetch_add(1, std::memory_order_relaxed))
#define BASIST_ASTC_PACK_SIMD_DISPATCH_HOOK(kernel_id) (::at::g_astc_pack_simd_kernel_calls[(uint32_t)(kernel_id)].fetch_add(1, std::memory_order_relaxed))
#define BASIST_MIP_SIMD_DISPATCH_HOOK(kernel_id) (::at::g_mip_simd_kernel_calls[(uint32_t)(kernel_id)].fetch_add(1, std::memory_order_relaxed))
#define BASIST_HDR_MIP_SIMD_DISPATCH_HOOK(kernel_id) (::at::g_hdr_mip_simd_kernel_calls[(uint32_t)(kernel_id)].fetch_add(1, std::memory_order_relaxed))
#define BASIST_ETC1F_SIMD_DISPATCH_HOOK(kernel_id) (::at::g_etc1f_simd_kernel_calls[(uint32_t)(kernel_id)].fetch_add(1, std::memory_order_relaxed))
#define BASIST_EAC_SIMD_DISPATCH_HOOK(kernel_id) (::at::g_eac_simd_kernel_calls[(uint32_t)(kernel_id)].fetch_add(1, std::memory_order_relaxed))
#define BASIST_ETC2F_SIMD_DISPATCH_HOOK(kernel_id) (::at::g_etc2f_simd_kernel_calls[(uint32_t)(kernel_id)].fetch_add(1, std::memory_order_relaxed))
#define BASIST_BC7_ASTC_SIMD_DISPATCH_HOOK(kernel_id) (::at::g_bc7_astc_simd_kernel_calls[(uint32_t)(kernel_id)].fetch_add(1, std::memory_order_relaxed))

#include "../transcoder/basisu_transcoder.cpp"

namespace at
{
	// The SIMD paths this build has: 0 none, 1 SSE 4.1 / WASM SIMD, 2 AArch64 NEON (all honor basisu_transcoder_init(bool use_simd_if_available)).
	// Used by simd/* (at_checks.cpp) and image/mip/* (at_image.cpp).
	uint32_t mip_internal_simd_kind()
	{
#if BASISD_TRANSCODER_SSE
		return 1;
#elif BASISD_TRANSCODER_NEON
		return 2;
#else
		return 0;
#endif
	}

	uint32_t astc_pack_internal_simd_backend()
	{
#if BASISD_TRANSCODER_SSE41
		return 1;
#elif BASISD_TRANSCODER_WASM_SIMD
		return 2;
#elif BASISD_TRANSCODER_NEON
		return 3;
#else
		return 0;
#endif
	}

	// Sets the transcoder's runtime SIMD switch (SSE 4.1, WASM SIMD, or NEON; no effect without BASISD_TRANSCODER_SIMD) and returns its previous value.
	bool transcoder_internal_set_simd(bool on)
	{
#if BASISD_TRANSCODER_SIMD
		const bool prev = basist::g_transcoder_use_simd;
		basist::g_transcoder_use_simd = on && basist::basisu_transcoder_is_simd_available();
		return prev;
#else
		(void)on;
		return false;
#endif
	}

	// Returns true when the XUASTC LDR ASTC decoder SIMD backend (SSE 4.1 / WASM SIMD / NEON) is genuinely active.
	bool transcoder_internal_astc_dec_simd_active()
	{
#if BASISD_SUPPORT_XUASTC
		return basist::get_astc_dec_simd_backend() != basist::cASTCDecScalar;
#else
		return false;
#endif
	}

	// Returns true when EAC SIMD kernels (SSE 4.1 / WASM SIMD / NEON, little-endian) are compiled in and supported (independent of BASISD_SUPPORT_XUASTC).
	bool eac_internal_simd_expected()
	{
#if BASISD_TRANSCODER_SIMD && !BASISD_IS_BIG_ENDIAN
		return basist::basisu_transcoder_is_simd_available();
#else
		return false;
#endif
	}

#if BASISD_SUPPORT_XUASTC
#if defined(_MSC_VER)
#define AT_ASTC_DEC_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define AT_ASTC_DEC_NOINLINE __attribute__((noinline))
#else
#define AT_ASTC_DEC_NOINLINE
#endif

#if BASISD_TRANSCODER_SSE
	static AT_ASTC_DEC_NOINLINE bool astc_dec_check_interp_sse41(const uint8_t* pEndpoints, uint32_t num_ep, std::string& err_msg)
	{
		alignas(16) uint8_t w_bytes[80];
		memset(w_bytes, 0, sizeof(w_bytes));
		for (uint32_t w = 0; w <= 64U; w++)
			w_bytes[w] = (uint8_t)w;

		__m128i w_lo[5], w_hi[5];
		for (uint32_t c = 0; c < 5U; c++)
		{
			const __m128i vw = _mm_loadu_si128(reinterpret_cast<const __m128i*>(w_bytes + c * 16U));
			w_lo[c] = basist::astc_dec_zext_lo_u8_u16_sse41(vw);
			w_hi[c] = basist::astc_dec_zext_hi_u8_u16_sse41(vw);
		}

		alignas(16) uint8_t got[16];
		char msg_buf[256];

		for (int dm = 0; dm < 2; dm++)
		{
			const bool is_srgb = (dm != 0);
			for (uint32_t li = 0; li < num_ep; li++)
			{
				const uint32_t le = pEndpoints[li];
				const uint32_t le16 = is_srgb ? ((le << 8) | 0x80U) : ((le << 8) | le);
				const __m128i le64 = _mm_set1_epi16((short)((int)le << 6));

				for (uint32_t hi = 0; hi < num_ep; hi++)
				{
					const uint32_t he = pEndpoints[hi];
					const uint32_t he16 = is_srgb ? ((he << 8) | 0x80U) : ((he << 8) | he);
					const __m128i diff = _mm_set1_epi16((short)((int)he - (int)le));

					for (uint32_t c = 0; c < 5U; c++)
					{
						const uint32_t w_base = c * 16U;
						const uint32_t cnt = (c < 4U) ? 16U : 1U;
						const __m128i p_lo = _mm_add_epi16(le64, _mm_mullo_epi16(diff, w_lo[c]));
						const __m128i p_hi = _mm_add_epi16(le64, _mm_mullo_epi16(diff, w_hi[c]));
						const __m128i res = basist::astc_dec_finish_interp_sse41(p_lo, p_hi, is_srgb);
						_mm_storeu_si128(reinterpret_cast<__m128i*>(got), res);

						for (uint32_t k = 0; k < cnt; k++)
						{
							const uint32_t w = w_base + k;
							const uint8_t want = (uint8_t)(astc_helpers::weight_interpolate(le16, he16, w) >> 8);
							if (got[k] != want)
							{
								snprintf(msg_buf, sizeof(msg_buf), "astc_dec SSE4.1 interp mismatch: mode=%s le=%u he=%u w=%u got=%u want=%u",
									is_srgb ? "SRGB8" : "LDR8", le, he, w, (uint32_t)got[k], (uint32_t)want);
								err_msg = msg_buf;
								return false;
							}
						}
					}
				}
			}

			// Also verify multi-subset channel interpolation helper directly across all 4 subset slots.
			static const uint8_t s_sub_ep[4][2] = { { 0u, 255u }, { 255u, 0u }, { 73u, 189u }, { 199u, 42u } };
			const __m128i le_tab = _mm_setr_epi8((char)s_sub_ep[0][0], (char)s_sub_ep[1][0], (char)s_sub_ep[2][0], (char)s_sub_ep[3][0], 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
			const __m128i he_tab = _mm_setr_epi8((char)s_sub_ep[0][1], (char)s_sub_ep[1][1], (char)s_sub_ep[2][1], (char)s_sub_ep[3][1], 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0);
			const __m128i vsub = _mm_setr_epi8(0, 1, 2, 3, 1, 2, 3, 0, 2, 3, 0, 1, 3, 0, 1, 2);
			alignas(16) uint8_t sub_idx[16];
			_mm_storeu_si128(reinterpret_cast<__m128i*>(sub_idx), vsub);

			for (uint32_t c = 0; c < 5U; c++)
			{
				const uint32_t w_base = c * 16U;
				const uint32_t cnt = (c < 4U) ? 16U : 1U;
				const __m128i res = basist::astc_dec_interp_chan_multi_sse41(vsub, le_tab, he_tab, w_lo[c], w_hi[c], is_srgb);
				_mm_storeu_si128(reinterpret_cast<__m128i*>(got), res);
				for (uint32_t k = 0; k < cnt; k++)
				{
					const uint32_t s = sub_idx[k];
					const uint32_t le = s_sub_ep[s][0], he = s_sub_ep[s][1];
					const uint32_t le16 = is_srgb ? ((le << 8) | 0x80U) : ((le << 8) | le);
					const uint32_t he16 = is_srgb ? ((he << 8) | 0x80U) : ((he << 8) | he);
					const uint8_t want = (uint8_t)(astc_helpers::weight_interpolate(le16, he16, w_base + k) >> 8);
					if (got[k] != want)
					{
						snprintf(msg_buf, sizeof(msg_buf), "astc_dec SSE4.1 multi-subset interp mismatch: mode=%s sub=%u w=%u got=%u want=%u",
							is_srgb ? "SRGB8" : "LDR8", s, w_base + k, (uint32_t)got[k], (uint32_t)want);
						err_msg = msg_buf;
						return false;
					}
				}
			}
		}

		return true;
	}
#elif BASISD_TRANSCODER_NEON
	static AT_ASTC_DEC_NOINLINE bool astc_dec_check_interp_neon(const uint8_t* pEndpoints, uint32_t num_ep, std::string& err_msg)
	{
		alignas(16) uint8_t w_bytes[80];
		memset(w_bytes, 0, sizeof(w_bytes));
		for (uint32_t w = 0; w <= 64U; w++)
			w_bytes[w] = (uint8_t)w;

		const uint8x16_t v64 = vdupq_n_u8(64);
		uint8x16_t vw[5], vinvw[5];
		for (uint32_t c = 0; c < 5U; c++)
		{
			vw[c] = vld1q_u8(w_bytes + c * 16U);
			vinvw[c] = vsubq_u8(v64, vw[c]);
		}

		alignas(16) uint8_t got[16];
		char msg_buf[256];

		for (int dm = 0; dm < 2; dm++)
		{
			const bool is_srgb = (dm != 0);
			for (uint32_t li = 0; li < num_ep; li++)
			{
				const uint32_t le = pEndpoints[li];
				const uint32_t le16 = is_srgb ? ((le << 8) | 0x80U) : ((le << 8) | le);
				const uint8x16_t vle = vdupq_n_u8((uint8_t)le);

				for (uint32_t hi = 0; hi < num_ep; hi++)
				{
					const uint32_t he = pEndpoints[hi];
					const uint32_t he16 = is_srgb ? ((he << 8) | 0x80U) : ((he << 8) | he);
					const uint8x16_t vhe = vdupq_n_u8((uint8_t)he);

					for (uint32_t c = 0; c < 5U; c++)
					{
						const uint32_t w_base = c * 16U;
						const uint32_t cnt = (c < 4U) ? 16U : 1U;
						const uint8x16_t res = basist::astc_dec_interp_chan_neon(vle, vhe, vw[c], vinvw[c], is_srgb);
						vst1q_u8(got, res);

						for (uint32_t k = 0; k < cnt; k++)
						{
							const uint32_t w = w_base + k;
							const uint8_t want = (uint8_t)(astc_helpers::weight_interpolate(le16, he16, w) >> 8);
							if (got[k] != want)
							{
								snprintf(msg_buf, sizeof(msg_buf), "astc_dec NEON interp mismatch: mode=%s le=%u he=%u w=%u got=%u want=%u",
									is_srgb ? "SRGB8" : "LDR8", le, he, w, (uint32_t)got[k], (uint32_t)want);
								err_msg = msg_buf;
								return false;
							}
						}
					}
				}
			}
		}

		return true;
	}
#endif

	static bool astc_dec_check_interp_scalar_identities(const uint8_t* pEndpoints, uint32_t num_ep, std::string& err_msg)
	{
		char msg_buf[256];
		for (int dm = 0; dm < 2; dm++)
		{
			const bool is_srgb = (dm != 0);
			for (uint32_t li = 0; li < num_ep; li++)
			{
				const uint32_t le = pEndpoints[li];
				const uint32_t le16 = is_srgb ? ((le << 8) | 0x80U) : ((le << 8) | le);
				for (uint32_t hi = 0; hi < num_ep; hi++)
				{
					const uint32_t he = pEndpoints[hi];
					const uint32_t he16 = is_srgb ? ((he << 8) | 0x80U) : ((he << 8) | he);
					for (uint32_t w = 0; w <= 64U; w++)
					{
						const uint32_t P = le * (64U - w) + he * w;
						const uint8_t got = is_srgb
							? (uint8_t)((P + 32U) >> 6)
							: (uint8_t)((P + ((P + 32U) >> 8)) >> 6);
						const uint8_t want = (uint8_t)(astc_helpers::weight_interpolate(le16, he16, w) >> 8);
						if (got != want)
						{
							snprintf(msg_buf, sizeof(msg_buf), "astc_dec scalar interp identity mismatch: mode=%s le=%u he=%u w=%u got=%u want=%u",
								is_srgb ? "SRGB8" : "LDR8", le, he, w, (uint32_t)got, (uint32_t)want);
							err_msg = msg_buf;
							return false;
						}
					}
				}
			}
		}
		return true;
	}
#undef AT_ASTC_DEC_NOINLINE
#endif

	// P2-2: Deterministic upsample-table, weight-dequant-table, bilinear-weight, and exhaustive endpoint-interpolation
	// validation (runs on BOTH scalar-only and SIMD builds; full_interp_sweep=true checks all 256*256*65*2 = 8,519,680 tuples).
	bool astc_dec_internal_arithmetic_and_tables_check(bool full_interp_sweep, std::string& err_msg)
	{
#if BASISD_SUPPORT_XUASTC
		char msg_buf[256];
		static const uint32_t s_dims[6] = { 4U, 5U, 6U, 8U, 10U, 12U };

		struct ref_1d_t
		{
			uint8_t m_j[16];
			uint8_t m_j1[16];
			uint8_t m_f[16];
		};
		ref_1d_t ref_1d[6][13];
		memset(ref_1d, 0, sizeof(ref_1d));

		// Part A1: Validate 1D upsampling recurrence and every entry of g_astc_dec_upsample_1d[6][13].
		for (uint32_t di = 0; di < 6U; di++)
		{
			const uint32_t dim = s_dims[di];
#if BASISD_TRANSCODER_SIMD
			if (basist::astc_dec_dim_to_idx(dim) != (int)di)
			{
				snprintf(msg_buf, sizeof(msg_buf), "astc_dec_dim_to_idx(%u) = %d, expected %u", dim, basist::astc_dec_dim_to_idx(dim), di);
				err_msg = msg_buf;
				return false;
			}
#endif
			const uint32_t scale = (1024U + dim / 2U) / (dim - 1U);
			for (uint32_t gdim = 0; gdim <= 12U; gdim++)
			{
				if ((gdim >= 2U) && (gdim <= dim))
				{
					const uint32_t gInc = scale * (gdim - 1U);
					uint32_t gU = 32U;
					for (uint32_t t = 0; t < dim; t++)
					{
						const uint32_t g = gU >> 6;
						gU += gInc;
						const uint32_t j = g >> 4;
						const uint32_t f = g & 15U;
						if (j >= gdim)
						{
							snprintf(msg_buf, sizeof(msg_buf), "upsample 1D recurrence OOB j=%u >= gdim=%u (dim=%u t=%u)", j, gdim, dim, t);
							err_msg = msg_buf;
							return false;
						}
						if ((f != 0U) && ((j + 1U) >= gdim))
						{
							snprintf(msg_buf, sizeof(msg_buf), "upsample 1D recurrence OOB j+1=%u >= gdim=%u with f=%u (dim=%u t=%u)", j + 1U, gdim, f, dim, t);
							err_msg = msg_buf;
							return false;
						}
						const uint32_t j1 = f ? (j + 1U) : j;
						ref_1d[di][gdim].m_j[t] = (uint8_t)j;
						ref_1d[di][gdim].m_j1[t] = (uint8_t)j1;
						ref_1d[di][gdim].m_f[t] = (uint8_t)f;
					}
				}

#if BASISD_TRANSCODER_SIMD
				const basist::astc_dec_upsample_1d_t& tab = basist::g_astc_dec_upsample_1d[di][gdim];
				for (uint32_t t = 0; t < 16U; t++)
				{
					if ((tab.m_j[t] != ref_1d[di][gdim].m_j[t]) ||
						(tab.m_j1[t] != ref_1d[di][gdim].m_j1[t]) ||
						(tab.m_f[t] != ref_1d[di][gdim].m_f[t]))
					{
						snprintf(msg_buf, sizeof(msg_buf), "g_astc_dec_upsample_1d[%u][%u] lane %u mismatch (got j=%u j1=%u f=%u, want j=%u j1=%u f=%u)",
							di, gdim, t, (uint32_t)tab.m_j[t], (uint32_t)tab.m_j1[t], (uint32_t)tab.m_f[t],
							(uint32_t)ref_1d[di][gdim].m_j[t], (uint32_t)ref_1d[di][gdim].m_j1[t], (uint32_t)ref_1d[di][gdim].m_f[t]);
						err_msg = msg_buf;
						return false;
					}
				}
#endif
			}
		}

		// Part A2: Validate 2D bilinear weights against scalar recurrence for every supported (bx, by) x (wx, wy).
		for (uint32_t bxi = 0; bxi < 6U; bxi++)
		{
			const uint32_t bx = s_dims[bxi];
			for (uint32_t byi = 0; byi < 6U; byi++)
			{
				const uint32_t by = s_dims[byi];
				for (uint32_t wx = 2U; wx <= bx; wx++)
				{
					for (uint32_t wy = 2U; wy <= by; wy++)
					{
						if (wx * wy > astc_helpers::MAX_GRID_WEIGHTS)
							continue;
						const ref_1d_t& ux = ref_1d[bxi][wx];
						const ref_1d_t& uy = ref_1d[byi][wy];
						for (uint32_t y = 0; y < by; y++)
						{
							const uint32_t jY = uy.m_j[y], jY1 = uy.m_j1[y], fY = uy.m_f[y];
							for (uint32_t x = 0; x < bx; x++)
							{
								const uint32_t jX = ux.m_j[x], jX1 = ux.m_j1[x], fX = ux.m_f[x];
								const uint32_t w11 = (fX * fY + 8U) >> 4;
								const uint32_t w10 = fY - w11;
								const uint32_t w01 = fX - w11;
								const uint32_t w00 = 16U - fX - fY + w11;

								const uint32_t w00_simd = (fY == 0U) ? (16U - fX) : (16U - (w01 + fY));
								const uint32_t w01_simd = (fY == 0U) ? fX : w01;
								const uint32_t w10_simd = (fY == 0U) ? 0U : w10;
								const uint32_t w11_simd = (fY == 0U) ? 0U : w11;

								const bool tap_bounds_ok =
									(jX < wx) && (jY < wy) && (jX1 < wx) && (jY1 < wy) &&
									((w01 == 0U && w11 == 0U) || (jX1 == jX + 1U)) &&
									((w10 == 0U && w11 == 0U) || (jY1 == jY + 1U));
								if ((w00_simd != w00) || (w01_simd != w01) || (w10_simd != w10) || (w11_simd != w11) ||
									((w00 + w01 + w10 + w11) != 16U) || !tap_bounds_ok)
								{
									snprintf(msg_buf, sizeof(msg_buf), "bilinear weight/tap invariant failed on %ux%u<-%ux%u at (%u,%u)", bx, by, wx, wy, x, y);
									err_msg = msg_buf;
									return false;
								}
							}
						}
					}
				}
			}
		}

#if BASISD_TRANSCODER_SIMD
		// Part A3: Validate weight dequantization table g_astc_dec_weight_dequant[12][32] against scalar dequant tables.
		for (uint32_t r = 0; r <= astc_helpers::LAST_VALID_WEIGHT_ISE_RANGE; r++)
		{
			const astc_helpers::dequant_table& tab = astc_helpers::g_dequant_tables.get_weight_tab(r);
			const uint32_t n = tab.m_ISE_to_val.size_u32();
			if ((n == 0U) || (n > 32U))
			{
				snprintf(msg_buf, sizeof(msg_buf), "weight dequant table range %u unexpected size %u", r, n);
				err_msg = msg_buf;
				return false;
			}
			for (uint32_t i = 0; i < 32U; i++)
			{
				const uint8_t want = (i < n) ? tab.m_ISE_to_val[i] : 0U;
				if (basist::g_astc_dec_weight_dequant[r][i] != want)
				{
					snprintf(msg_buf, sizeof(msg_buf), "g_astc_dec_weight_dequant[%u][%u] = %u, expected %u",
						r, i, (uint32_t)basist::g_astc_dec_weight_dequant[r][i], (uint32_t)want);
					err_msg = msg_buf;
					return false;
				}
			}
		}
#endif

		// Part B: Deterministic endpoint interpolation validation (full_interp_sweep = all 256 x 256 x 65 x 2 = 8,519,680 cases).
		uint8_t ep_list[256];
		uint32_t num_ep = 0;
		if (full_interp_sweep)
		{
			for (uint32_t i = 0; i < 256U; i++)
				ep_list[num_ep++] = (uint8_t)i;
		}
		else
		{
			// Dense deterministic boundary + stride subset for Debug --quick (88 x 88 x 65 x 2 = 1,006,720 cases).
			for (uint32_t i = 0; i < 256U; i++)
			{
				if ((i < 16U) || (i >= 240U) || ((i & 3U) == 0U))
					ep_list[num_ep++] = (uint8_t)i;
			}
		}

#if BASISD_TRANSCODER_SSE
		if (basist::basisu_transcoder_is_simd_available())
		{
			if (!astc_dec_check_interp_sse41(ep_list, num_ep, err_msg))
				return false;
		}
		else
#elif BASISD_TRANSCODER_NEON
		if (basist::basisu_transcoder_is_simd_available())
		{
			if (!astc_dec_check_interp_neon(ep_list, num_ep, err_msg))
				return false;
		}
		else
#endif
		{
			if (!astc_dec_check_interp_scalar_identities(ep_list, num_ep, err_msg))
				return false;
		}

		return true;
#else
		(void)full_interp_sweep;
		(void)err_msg;
		return true;
#endif
	}

	// simd/idct_all_grids (at_checks.cpp): exercises grid_weight_dct across every valid (grid_w, grid_h) pair
	// (2..12 x 2..12, grid_w * grid_h <= 64), both single-plane and dual-plane (both planes, verifying the other
	// plane's 0xA5 sentinel and trailing bytes are unclobbered), clamping edges (<= 0 and >= 64 / index 64),
	// and sparse/dense random DCT coefficients across ISE ranges 0..11, comparing SIMD ON vs SIMD OFF across both
	// decode_block_weights_simd() and decode_block_weights().
	bool idct_internal_parity_check(uint32_t num_iters, std::string& err_msg)
	{
#if BASISD_SUPPORT_XUASTC
		using namespace basist::astc_ldr_t;

		const bool simd_active = (mip_internal_simd_kind() != 0) && basist::basisu_transcoder_is_simd_available();
		struct simd_restore_guard
		{
			bool m_prev;
			simd_restore_guard() : m_prev(transcoder_internal_set_simd(false)) { }
			~simd_restore_guard() { transcoder_internal_set_simd(m_prev); }
		} guard;

		grid_weight_dct dct;

		// Verify O(1) LUT on default-constructed (uninitialized) instance, full 0..(MAX_BLOCK_DIM+1) + UINT32_MAX bounds,
		// exact parity with m_grid_dim_key_vals across all 14 ASTC block sizes, and re-init invalidation (12x12 -> 4x4 -> 12x12).
		{
			const uint32_t oob_dim = astc_helpers::MAX_BLOCK_DIM + 1;
			if (dct.find_grid_dim_val(0, 0) || dct.find_grid_dim_val(4, 4) ||
				dct.find_grid_dim_val(oob_dim, oob_dim) || dct.find_grid_dim_val(UINT32_MAX, 2) || dct.find_grid_dim_val(2, UINT32_MAX))
			{
				err_msg = "Uninitialized grid_weight_dct::find_grid_dim_val() returned non-null";
				return false;
			}

			auto verify_lut_parity = [&](uint32_t bw, uint32_t bh) -> bool
			{
				dct.init(bw, bh);
				size_t expected_count = 0;
				for (uint32_t gh = 0; gh <= oob_dim; gh++)
				{
					for (uint32_t gw = 0; gw <= oob_dim; gw++)
					{
						const bool expect_valid = (gw >= 2u) && (gw <= bw) && (gh >= 2u) && (gh <= bh) && ((gw * gh) <= astc_helpers::MAX_GRID_WEIGHTS);
						if (expect_valid)
							expected_count++;
						const grid_dim_value* pLut = dct.find_grid_dim_val(gw, gh);
						auto it = dct.m_grid_dim_key_vals.find(grid_dim_key((int)gw, (int)gh));
						const grid_dim_value* pMap = (it == dct.m_grid_dim_key_vals.end()) ? nullptr : &it->second;
						if (pLut != pMap)
						{
							err_msg = "grid_weight_dct::find_grid_dim_val() disagreed with m_grid_dim_key_vals";
							return false;
						}
						if ((pLut != nullptr) != expect_valid)
						{
							err_msg = "grid_weight_dct::find_grid_dim_val() unexpected null/non-null for grid dim";
							return false;
						}
					}
				}
				if (dct.m_grid_dim_key_vals.size() != expected_count)
				{
					err_msg = "grid_weight_dct::m_grid_dim_key_vals size mismatch";
					return false;
				}
				if (dct.find_grid_dim_val(UINT32_MAX, 4) != nullptr || dct.find_grid_dim_val(4, UINT32_MAX) != nullptr)
				{
					err_msg = "grid_weight_dct::find_grid_dim_val() failed UINT32_MAX bounds check";
					return false;
				}
				return true;
			};

			// Sweep all 14 ASTC block sizes (including non-square blocks like 10x5, 12x10).
			static_assert(astc_helpers::NUM_ASTC_BLOCK_SIZES == astc_helpers::cTOTAL_BLOCK_SIZES, "block size table count mismatch");
			for (uint32_t i = 0; i < astc_helpers::cTOTAL_BLOCK_SIZES; i++)
			{
				if (!verify_lut_parity(astc_helpers::g_astc_block_sizes[i][0], astc_helpers::g_astc_block_sizes[i][1]))
					return false;
			}
			if (!verify_lut_parity(12, 12))
				return false;
			if (!dct.find_grid_dim_val(8, 8) || dct.find_grid_dim_val(9, 9) != nullptr)
			{
				err_msg = "grid_weight_dct(12,12) LUT unexpected 8x8/9x9 result";
				return false;
			}
			// Re-init smaller block size: stale larger-grid entries (e.g. 8x8) must become nullptr.
			if (!verify_lut_parity(4, 4))
				return false;
			if (dct.find_grid_dim_val(8, 8) != nullptr || dct.find_grid_dim_val(6, 4) != nullptr || !dct.find_grid_dim_val(4, 4))
			{
				err_msg = "grid_weight_dct re-init (12,12)->(4,4) left stale or missing LUT entries";
				return false;
			}
			// Re-init back to 12x12 for the remainder of the parity test.
			if (!verify_lut_parity(12, 12))
				return false;
		}

		uint32_t rng = 0x9E3779B9u ^ (num_iters * 2654435761u);
		auto next_u32 = [&rng]() -> uint32_t { rng = rng * 1664525u + 1013904223u; return rng; };

		char msg_buf[256];
		fvec dct_work;
		uint64_t idct_off[basist::cIdctSimd_Count] = {};
		uint64_t idct_on[basist::cIdctSimd_Count] = {};
		auto add_idct_calls = [](uint64_t dst[basist::cIdctSimd_Count])
		{
			for (uint32_t k = 0; k < (uint32_t)basist::cIdctSimd_Count; k++)
				dst[k] += transcoder_internal_idct_simd_calls((basist::idct_simd_kernel_id)k);
		};

		// Part A0: Deterministic checks for idct_weight_index_scalar() (.5f ties, -0.0f, clamping, NaN),
		// raw float idct_2d_scalar() (num_coeffs = 0, 1, 2, 3, dense, -0.0f canonicalization to +0.0f, no tail spill),
		// and idct_2d_scalar_weight_indices(), plus 0-bit memcmp parity vs idct_2d_sse41/neon() & idct_2d_*_weight_indices() when SIMD is active.
		{
			uint32_t neg_zero_bits = 0x80000000u;
			uint32_t qnan_bits = 0x7FC00000u;
			float neg_zero = 0.0f, qnan = 0.0f;
			memcpy(&neg_zero, &neg_zero_bits, sizeof(float));
			memcpy(&qnan, &qnan_bits, sizeof(float));

			struct weight_idx_case { float v; float mean; uint32_t expected; };
			const weight_idx_case cases[] = {
				{ neg_zero, 0.0f, 0u },
				{ neg_zero, neg_zero, 0u },
				{ -0.5f, 0.0f, 0u },
				{ 0.5f, 0.0f, 1u },
				{ 1.5f, 0.0f, 2u },
				{ 2.5f, 0.0f, 3u },
				{ 3.5f, 0.0f, 4u },
				{ 0.5f, 31.0f, 32u },
				{ 0.5f, 32.0f, 33u },
				{ -0.5f, 32.0f, 32u },
				{ -0.500001f, 32.0f, 31u },
				{ 63.5f, 0.0f, 64u },
				{ 64.5f, 0.0f, 64u },
				{ -1.5f, 0.0f, 0u },
				{ -100000.0f, 32.0f, 0u },
				{ 100000.0f, 32.0f, 64u },
			};
			for (uint32_t ci = 0; ci < BASISU_ARRAY_SIZE(cases); ci++)
			{
				const uint32_t got = idct_weight_index_scalar(cases[ci].v, cases[ci].mean);
				if (got != cases[ci].expected)
				{
					snprintf(msg_buf, sizeof(msg_buf), "idct_weight_index_scalar case %u got %u expected %u", ci, got, cases[ci].expected);
					err_msg = msg_buf;
					return false;
				}
			}
			// Out-of-range / NaN UB-free checks
			if ((idct_weight_index_scalar(qnan, 32.0f) != 0u) || (idct_weight_index_scalar(-1e30f, 0.0f) != 0u) || (idct_weight_index_scalar(1e30f, 0.0f) != 64u))
			{
				err_msg = "idct_weight_index_scalar out-of-range/NaN clamp check failed";
				return false;
			}

#if BASISD_TRANSCODER_SIMD
			if (simd_active)
			{
				uint8_t ident_tab[65];
				for (uint32_t i = 0; i < 65u; i++)
					ident_tab[i] = (uint8_t)i;

				const float tie_vals[] = {
					neg_zero, -0.5f, 0.5f, 1.5f, 2.5f, 3.5f, 31.5f, 32.5f,
					-32.5f, -32.0f, -31.5f, -0.500001f, 31.499998f, 32.0f, 63.5f, 64.5f
				};
				const float test_means[] = { 0.0f, 32.0f, 64.0f, neg_zero };
				for (uint32_t mi = 0; mi < BASISU_ARRAY_SIZE(test_means); mi++)
				{
					uint8_t sc_out[16], simd_out[16];
					for (uint32_t i = 0; i < 16u; i++)
						sc_out[i] = (uint8_t)idct_weight_index_scalar(tie_vals[i], test_means[mi]);

					transcoder_internal_reset_idct_simd_calls();
#if BASISD_TRANSCODER_SSE
					idct_final_weights_sse41(tie_vals, 16u, test_means[mi], ident_tab, 65u, simd_out, 16u, 1u);
#else
					idct_final_weights_neon(tie_vals, 16u, test_means[mi], ident_tab, 65u, simd_out, 16u, 1u);
#endif
					add_idct_calls(idct_on);

					if (memcmp(sc_out, simd_out, 16u) != 0)
					{
						snprintf(msg_buf, sizeof(msg_buf), "idct_weight_index_scalar vs idct_final_weights mismatch on tie/neg_zero mean_idx=%u", mi);
						err_msg = msg_buf;
						return false;
					}
				}
			}
#endif

			// Raw float idct_2d_scalar() and idct_2d_scalar_weight_indices() across every valid grid and num_coeffs = 0, 1, 2, 3, dense (including -0.0f)
			for (uint32_t grid_h = 2; grid_h <= 12; grid_h++)
			{
				for (uint32_t grid_w = 2; grid_w <= 12; grid_w++)
				{
					const uint32_t total = grid_w * grid_h;
					if (total > astc_helpers::MAX_GRID_WEIGHTS)
						continue;

					const uint32_t col_recip = idct_div_small_recip(grid_w);
					const uint32_t nc_cases[] = { 0u, 1u, 2u, 3u, basisu::minimum<uint32_t>(total - 1u, 8u) };

					for (uint32_t nci = 0; nci < BASISU_ARRAY_SIZE(nc_cases); nci++)
					{
						const uint32_t nc = nc_cases[nci];
						if (nc >= total)
							continue;

						uint8_t c_idx[64];
						float c_val[64];
						for (uint32_t i = 0; i < nc; i++)
						{
							c_idx[i] = (uint8_t)(1u + i);
							if ((nci == 1u) && (i == 0u) && ((grid_w & 1u) != 0u))
							{
								// For odd grid_w (e.g. 3, 5, 7, 9, 11), v=1 has exact 0.0f at center col; negative val produces -0.0f before 0.0f + (...) canonicalization.
								c_val[i] = -7.5f;
							}
							else if ((nci == 1u) && (i == 0u))
							{
								c_val[i] = neg_zero;
							}
							else
							{
								c_val[i] = ((i & 1u) ? -1.0f : 1.0f) * (3.25f + (float)i * 2.5f);
							}
						}

						const uint32_t sentinel_u32 = 0xA5A5A5A5u;
						float flt_sc[astc_helpers::MAX_GRID_WEIGHTS + 8];
						for (uint32_t i = 0; i < BASISU_ARRAY_SIZE(flt_sc); i++)
							memcpy(&flt_sc[i], &sentinel_u32, sizeof(float));

						idct_2d_scalar(c_idx, c_val, nc, flt_sc, (uint32_t)BASISU_ARRAY_SIZE(flt_sc), grid_h, grid_w);

						// Verify +0.0f canonicalization (never -0.0f) and zero spill past total
						for (uint32_t i = 0; i < total; i++)
						{
							uint32_t bits = 0;
							memcpy(&bits, &flt_sc[i], sizeof(uint32_t));
							if (bits == 0x80000000u)
							{
								snprintf(msg_buf, sizeof(msg_buf), "idct_2d_scalar emitted -0.0f at %u on %ux%u nc=%u", i, grid_w, grid_h, nc);
								err_msg = msg_buf;
								return false;
							}
						}
						for (uint32_t i = total; i < BASISU_ARRAY_SIZE(flt_sc); i++)
						{
							uint32_t bits = 0;
							memcpy(&bits, &flt_sc[i], sizeof(uint32_t));
							if (bits != sentinel_u32)
							{
								snprintf(msg_buf, sizeof(msg_buf), "idct_2d_scalar spilled past total at %u on %ux%u nc=%u", i, grid_w, grid_h, nc);
								err_msg = msg_buf;
								return false;
							}
						}

						const float mean_w = (nci == 0u) ? 31.5f : 32.0f;
						uint8_t idx_sc[astc_helpers::MAX_GRID_WEIGHTS + 8];
						memset(idx_sc, 0xA5, sizeof(idx_sc));
						idct_2d_scalar_weight_indices(c_idx, c_val, nc, mean_w, idx_sc, (uint32_t)sizeof(idx_sc), grid_h, grid_w, col_recip);

						for (uint32_t i = 0; i < total; i++)
						{
							const uint8_t exp_idx = (uint8_t)idct_weight_index_scalar(flt_sc[i], mean_w);
							if (idx_sc[i] != exp_idx)
							{
								snprintf(msg_buf, sizeof(msg_buf), "idct_2d_scalar_weight_indices mismatch vs idct_2d_scalar at %u on %ux%u nc=%u (%u != %u)",
									i, grid_w, grid_h, nc, (uint32_t)idx_sc[i], (uint32_t)exp_idx);
								err_msg = msg_buf;
								return false;
							}
						}
						for (uint32_t i = total; i < sizeof(idx_sc); i++)
						{
							if (idx_sc[i] != 0xA5u)
							{
								snprintf(msg_buf, sizeof(msg_buf), "idct_2d_scalar_weight_indices spilled past total at %u on %ux%u nc=%u", i, grid_w, grid_h, nc);
								err_msg = msg_buf;
								return false;
							}
						}

#if BASISD_TRANSCODER_SIMD
						if (simd_active)
						{
							float flt_simd[astc_helpers::MAX_GRID_WEIGHTS + 8];
							uint8_t idx_simd[astc_helpers::MAX_GRID_WEIGHTS + 8];
							memset(flt_simd, 0x5A, sizeof(flt_simd));
							memset(idx_simd, 0x5A, sizeof(idx_simd));

							transcoder_internal_reset_idct_simd_calls();
#if BASISD_TRANSCODER_SSE
							idct_2d_sse41(c_idx, c_val, nc, flt_simd, (uint32_t)BASISU_ARRAY_SIZE(flt_simd), grid_h, grid_w);
							idct_2d_sse41_weight_indices(c_idx, c_val, nc, mean_w, idx_simd, (uint32_t)sizeof(idx_simd), grid_h, grid_w, col_recip);
#else
							idct_2d_neon(c_idx, c_val, nc, flt_simd, (uint32_t)BASISU_ARRAY_SIZE(flt_simd), grid_h, grid_w);
							idct_2d_neon_weight_indices(c_idx, c_val, nc, mean_w, idx_simd, (uint32_t)sizeof(idx_simd), grid_h, grid_w, col_recip);
#endif
							add_idct_calls(idct_on);

							if (memcmp(flt_sc, flt_simd, total * sizeof(float)) != 0)
							{
								snprintf(msg_buf, sizeof(msg_buf), "raw float idct_2d_scalar != idct_2d_simd (0-bit memcmp) on %ux%u nc=%u", grid_w, grid_h, nc);
								err_msg = msg_buf;
								return false;
							}
							if (memcmp(idx_sc, idx_simd, total) != 0)
							{
								snprintf(msg_buf, sizeof(msg_buf), "idct_2d_scalar_weight_indices != idct_2d_simd_weight_indices on %ux%u nc=%u", grid_w, grid_h, nc);
								err_msg = msg_buf;
								return false;
							}
						}
#endif
					}
				}
			}
		}

#if BASISD_TRANSCODER_SIMD
		// Part A0b: Direct out-of-int32-range / Inf / NaN parity for idct_weight_indices_sse41() / idct_weight_indices_neon()
		// vs idct_weight_index_scalar() (regression test for corrupt/fuzzed streams producing huge or non-finite floats).
		if (simd_active)
		{
			const float qnan = std::numeric_limits<float>::quiet_NaN();
			const float pinf = std::numeric_limits<float>::infinity();
			const float ninf = -std::numeric_limits<float>::infinity();
			struct edge_case_t { float v; float mean; uint8_t expected; };
			const edge_case_t edge_cases[12] = {
				{ qnan,             0.0f,  0u },
				{ -1e30f,           0.0f,  0u },
				{  1e30f,           0.0f, 64u },
				{  pinf,            0.0f, 64u },
				{  ninf,            0.0f,  0u },
				{  2147483648.0f,   0.0f, 64u },
				{ -2147483648.0f,   0.0f,  0u },
				{  1e30f,          32.0f, 64u },
				{ -1e30f,          32.0f,  0u },
				{  qnan,           32.0f,  0u },
				{  63.4f,           0.0f, 63u },
				{  63.5f,           0.0f, 64u }
			};
			for (uint32_t base = 0; base < 12u; base += 4u)
			{
				const float vs[4] = { edge_cases[base + 0u].v, edge_cases[base + 1u].v, edge_cases[base + 2u].v, edge_cases[base + 3u].v };
				const float ms[4] = { edge_cases[base + 0u].mean, edge_cases[base + 1u].mean, edge_cases[base + 2u].mean, edge_cases[base + 3u].mean };
#if BASISD_TRANSCODER_SSE
				const uint32_t packed = (uint32_t)_mm_cvtsi128_si32(
					idct_weight_indices_sse41(_mm_loadu_ps(vs), _mm_loadu_ps(ms), _mm_set1_ps(0.5f)));
#elif BASISD_TRANSCODER_NEON
				const uint32_t packed = idct_weight_indices_neon(vld1q_f32(vs), vld1q_f32(ms), vdupq_n_f32(0.5f));
#else
				uint32_t packed = 0u;
				for (uint32_t lane = 0; lane < 4u; lane++)
					packed |= ((uint32_t)idct_weight_index_scalar(vs[lane], ms[lane])) << (lane * 8u);
#endif
				for (uint32_t lane = 0; lane < 4u; lane++)
				{
					const uint32_t sc = idct_weight_index_scalar(vs[lane], ms[lane]);
					const uint32_t got = (packed >> (lane * 8u)) & 0xFFu;
					const uint32_t exp = edge_cases[base + lane].expected;
					if ((sc != exp) || (got != sc))
					{
						snprintf(msg_buf, sizeof(msg_buf), "idct_weight_indices edge mismatch case=%u (simd=%u scalar=%u expected=%u)",
							base + lane, got, sc, exp);
						err_msg = msg_buf;
						return false;
					}
				}
			}
		}

		// Part A: Direct exact parity for idct_lookup_weights_* and idct_final_weights_* across all valid grids,
		// all ISE ranges 0..11, edge indices (<= 0, exact 0, 1..63, exact 64, >= 64), and stride 1 / stride 2 (plane 0 & 1).
		if (simd_active)
		{
			for (uint32_t grid_h = 2; grid_h <= 12; grid_h++)
			{
				for (uint32_t grid_w = 2; grid_w <= 12; grid_w++)
				{
					const uint32_t total = grid_w * grid_h;
					if (total > astc_helpers::MAX_GRID_WEIGHTS)
						continue;

					// Sweep all 12 ISE ranges on boundary and composite odd/tail grid totals (2..12 x 2..12: 4, 9, 15, 25, 35, 64).
					const bool sweep_all_ise = (total == 4u) || (total == 9u) || (total == 15u) || (total == 25u) || (total == 35u) || (total == 64u);
					const uint32_t ise_start = sweep_all_ise ? 0u : ((grid_w * 7u + grid_h) % 12u);
					const uint32_t ise_end = sweep_all_ise ? 12u : (ise_start + 1u);

					for (uint32_t ise = ise_start; ise < ise_end; ise++)
					{
						const auto& quant_tab = astc_helpers::g_dequant_tables.get_weight_tab(ise).m_val_to_ise;

						uint8_t indices[astc_helpers::MAX_GRID_WEIGHTS + 16];
						memset(indices, 0, sizeof(indices));
						static const uint8_t s_edge_idx[] = { 0, 64, 1, 63, 15, 16, 31, 32, 47, 48, 64, 0 };
						for (uint32_t i = 0; i < total; i++)
							indices[i] = (i < BASISU_ARRAY_SIZE(s_edge_idx)) ? s_edge_idx[i] : (uint8_t)(next_u32() % 65u);

						basisu::vector<float> flts(total);
						const float mean_w = 32.0f;
						static const float s_edge_flt[] = { -100.0f, -32.6f, -32.4f, -32.0f, 31.6f, 32.0f, 32.4f, 100.0f, -5000.0f, 5000.0f };
						for (uint32_t i = 0; i < total; i++)
						{
							if (i < BASISU_ARRAY_SIZE(s_edge_flt))
								flts[i] = s_edge_flt[i];
							else
								flts[i] = ((float)(int)(next_u32() % 160u) - 80.0f) + 0.125f;
						}

						const uint32_t max_cfg = (total * 2u <= astc_helpers::MAX_GRID_WEIGHTS) ? 3u : 1u;
						for (uint32_t cfg = 0; cfg < max_cfg; cfg++)
						{
							const uint32_t stride = (cfg == 0u) ? 1u : 2u;
							const uint32_t plane = (cfg == 2u) ? 1u : 0u;

							uint8_t dst_lu[astc_helpers::MAX_GRID_WEIGHTS];
							uint8_t dst_fw[astc_helpers::MAX_GRID_WEIGHTS];
							uint8_t ref_lu[astc_helpers::MAX_GRID_WEIGHTS];
							uint8_t ref_fw[astc_helpers::MAX_GRID_WEIGHTS];
							memset(dst_lu, 0xA5, sizeof(dst_lu));
							memset(dst_fw, 0xA5, sizeof(dst_fw));
							memset(ref_lu, 0xA5, sizeof(ref_lu));
							memset(ref_fw, 0xA5, sizeof(ref_fw));

							for (uint32_t i = 0; i < total; i++)
							{
								ref_lu[i * stride + plane] = quant_tab[indices[i]];
								ref_fw[i * stride + plane] = quant_tab[basisu::clamp((int)(mean_w + flts[i] + 0.5f), 0, 64)];
							}

							transcoder_internal_reset_idct_simd_calls();
#if BASISD_TRANSCODER_SSE
							idct_lookup_weights_sse41(indices, (uint32_t)sizeof(indices), total, quant_tab.data(), quant_tab.size_u32(),
								dst_lu + plane, (uint32_t)sizeof(dst_lu) - plane, stride);
							idct_final_weights_sse41(flts.data(), total, mean_w, quant_tab.data(), quant_tab.size_u32(),
								dst_fw + plane, (uint32_t)sizeof(dst_fw) - plane, stride);
#else
							idct_lookup_weights_neon(indices, (uint32_t)sizeof(indices), total, quant_tab.data(), quant_tab.size_u32(),
								dst_lu + plane, (uint32_t)sizeof(dst_lu) - plane, stride);
							idct_final_weights_neon(flts.data(), total, mean_w, quant_tab.data(), quant_tab.size_u32(),
								dst_fw + plane, (uint32_t)sizeof(dst_fw) - plane, stride);
#endif
							add_idct_calls(idct_on);

							if (memcmp(dst_lu, ref_lu, sizeof(dst_lu)) != 0)
							{
								snprintf(msg_buf, sizeof(msg_buf), "idct_lookup_weights mismatch on %ux%u ise=%u stride=%u plane=%u", grid_w, grid_h, ise, stride, plane);
								err_msg = msg_buf;
								return false;
							}
							if (memcmp(dst_fw, ref_fw, sizeof(dst_fw)) != 0)
							{
								snprintf(msg_buf, sizeof(msg_buf), "idct_final_weights mismatch on %ux%u ise=%u stride=%u plane=%u", grid_w, grid_h, ise, stride, plane);
								err_msg = msg_buf;
								return false;
							}
						}
					}
				}
			}
		}
#endif

		// Part B: Full grid_weight_dct sweep across every valid (grid_w, grid_h) pair, dual-plane & single-plane,
		// edge clamps (<= 0, >= 64), deterministic num_coeffs = 0 (DC-only), EOB-only, 1, 2, 3, and random sparse/dense
		// nonzero DCT coefficients across ISE ranges 0..11.
		const uint32_t total_iters = num_iters + 7u;
		for (uint32_t grid_h = 2; grid_h <= 12; grid_h++)
		{
			for (uint32_t grid_w = 2; grid_w <= 12; grid_w++)
			{
				const uint32_t total = grid_w * grid_h;
				if (total > astc_helpers::MAX_GRID_WEIGHTS)
					continue;

				const uint32_t max_cfg = (total * 2u <= astc_helpers::MAX_GRID_WEIGHTS) ? 3u : 1u;
				for (uint32_t cfg = 0; cfg < max_cfg; cfg++)
				{
					const bool dual_plane = (cfg != 0u);
					const uint32_t plane_index = (cfg == 2u) ? 1u : 0u;
					const uint32_t num_planes = dual_plane ? 2u : 1u;

					for (uint32_t iter = 0; iter < total_iters; iter++)
					{
						const uint32_t ise_range = (grid_w * 3u + grid_h * 5u + cfg + iter) % 12u;
						const uint32_t num_dc = grid_weight_dct::get_num_weight_dc_levels(ise_range);
						const float q = (iter == 0u) ? 95.0f : ((iter == 1u) ? 50.0f : ((iter < 7u) ? 75.0f : (30.0f + (float)(next_u32() % 71u))));

						astc_helpers::log_astc_block base_blk;
						base_blk.clear();
						base_blk.m_grid_width = (uint8_t)grid_w;
						base_blk.m_grid_height = (uint8_t)grid_h;
						base_blk.m_dual_plane = dual_plane;
						base_blk.m_weight_ise_range = (uint8_t)ise_range;
						base_blk.m_endpoint_ise_range = astc_helpers::BISE_256_LEVELS;
						base_blk.m_color_component_selector = 3;
						base_blk.m_num_partitions = 1;
						base_blk.m_color_endpoint_modes[0] = astc_helpers::CEM_LDR_RGBA_DIRECT;
						base_blk.m_endpoints[0] = 0;   base_blk.m_endpoints[1] = 255;
						base_blk.m_endpoints[2] = 0;   base_blk.m_endpoints[3] = 255;
						base_blk.m_endpoints[4] = 0;   base_blk.m_endpoints[5] = 255;
						base_blk.m_endpoints[6] = 0;   base_blk.m_endpoints[7] = 255;
						memset(base_blk.m_weights, 0xA5, sizeof(base_blk.m_weights));

						dct_syms syms;
						syms.clear();
						syms.m_num_dc_levels = num_dc;

						if (iter == 0u)
						{
							// Force both <= 0 clamping and >= 64 clamping (index-64 path)
							syms.m_dc_sym = 0u;
							syms.m_coeffs.push_back(dct_syms::coeff(0, 60));
							if (total > 2u)
								syms.m_coeffs.push_back(dct_syms::coeff(0, -60));
							if (total > 3u)
								syms.m_coeffs.push_back(dct_syms::coeff(0, 45));
						}
						else if (iter == 1u)
						{
							// High mean weight (64.0) with strong AC swing: hits exact 64, > 64 clamp, and interior values
							syms.m_dc_sym = num_dc - 1u;
							const uint32_t n_ac = basisu::minimum<uint32_t>(total - 1u, 6u);
							for (uint32_t k = 0; k < n_ac; k++)
							{
								const int16_t cv = (k & 1u) ? (int16_t)-50 : (int16_t)50;
								syms.m_coeffs.push_back(dct_syms::coeff(0, cv));
							}
						}
						else if (iter == 2u)
						{
							// Deterministic num_coeffs == 0 (DC-only, syms.m_coeffs.empty() fast path)
							syms.m_dc_sym = num_dc / 2u;
						}
						else if (iter == 3u)
						{
							// Deterministic EOB-only (!syms.m_coeffs.empty() with 0 nonzero coeffs -> fused num_coeffs == 0 path)
							syms.m_dc_sym = num_dc / 2u;
							syms.m_coeffs.push_back(dct_syms::coeff((uint16_t)(total - 1u), INT16_MAX));
						}
						else if (iter == 4u)
						{
							// Deterministic num_coeffs == 1
							syms.m_dc_sym = num_dc / 2u;
							syms.m_coeffs.push_back(dct_syms::coeff(0, 17));
						}
						else if (iter == 5u)
						{
							// Deterministic num_coeffs == 2
							syms.m_dc_sym = num_dc / 2u;
							syms.m_coeffs.push_back(dct_syms::coeff(0, -19));
							if (total > 2u)
								syms.m_coeffs.push_back(dct_syms::coeff(0, 11));
						}
						else if (iter == 6u)
						{
							// Deterministic num_coeffs == 3 (hits idct_2d_scalar_sum_cols TWO_ROWS and non-TWO_ROWS)
							syms.m_dc_sym = num_dc / 2u;
							syms.m_coeffs.push_back(dct_syms::coeff(0, 13));
							if (total > 2u)
								syms.m_coeffs.push_back(dct_syms::coeff(0, -9));
							if (total > 3u)
								syms.m_coeffs.push_back(dct_syms::coeff(0, 7));
						}
						else
						{
							syms.m_dc_sym = next_u32() % num_dc;
							const bool dense = ((iter & 1u) != 0u);
							uint32_t zig = 1u;
							uint32_t zeros = 0u;
							while (zig < total)
							{
								const bool emit = dense ? ((next_u32() % 3u) != 0u) : ((next_u32() % 7u) == 0u);
								if (emit)
								{
									const uint32_t mag_lim = ((next_u32() & 7u) == 0u) ? 40u : 12u;
									int16_t cv = (int16_t)(1u + (next_u32() % mag_lim));
									if (next_u32() & 1u)
										cv = (int16_t)(-cv);
									syms.m_coeffs.push_back(dct_syms::coeff((uint16_t)zeros, cv));
									zeros = 0u;
								}
								else
								{
									zeros++;
								}
								zig++;
							}
						}

						astc_helpers::log_astc_block blk_scalar(base_blk);

						transcoder_internal_reset_idct_simd_calls();
						transcoder_internal_set_simd(false);
						const bool ok_sc = dct.decode_block_weights(q, plane_index, blk_scalar, dct_work, syms);
						add_idct_calls(idct_off);

						if (!ok_sc)
						{
							snprintf(msg_buf, sizeof(msg_buf), "scalar decode failed on %ux%u dual=%u plane=%u ise=%u iter=%u",
								grid_w, grid_h, (uint32_t)dual_plane, plane_index, ise_range, iter);
							err_msg = msg_buf;
							return false;
						}

						// Verify scalar sentinel 0xA5 on the other plane (dual-plane) and all trailing bytes past total * num_planes
						if (dual_plane)
						{
							const uint32_t other_plane = 1u - plane_index;
							for (uint32_t i = 0; i < total; i++)
							{
								const uint32_t idx = i * 2u + other_plane;
								if (blk_scalar.m_weights[idx] != 0xA5u)
								{
									snprintf(msg_buf, sizeof(msg_buf), "scalar other-plane sentinel clobbered at %u on %ux%u plane=%u iter=%u (sc=0x%02X)",
										idx, grid_w, grid_h, plane_index, iter, (uint32_t)blk_scalar.m_weights[idx]);
									err_msg = msg_buf;
									return false;
								}
							}
						}
						for (uint32_t idx = total * num_planes; idx < astc_helpers::MAX_GRID_WEIGHTS; idx++)
						{
							if (blk_scalar.m_weights[idx] != 0xA5u)
							{
								snprintf(msg_buf, sizeof(msg_buf), "scalar tail sentinel clobbered at %u on %ux%u dual=%u plane=%u iter=%u (sc=0x%02X)",
									idx, grid_w, grid_h, (uint32_t)dual_plane, plane_index, iter, (uint32_t)blk_scalar.m_weights[idx]);
								err_msg = msg_buf;
								return false;
							}
						}

						// Verify decode_block_weights_scalar() directly matches decode_block_weights(SIMD OFF) bit-for-bit with zero SIMD hook firings.
						{
							astc_helpers::log_astc_block blk_sc_fast(base_blk);
							transcoder_internal_reset_idct_simd_calls();
							transcoder_internal_set_simd(false);
							const bool ok_sc_fast = dct.decode_block_weights_scalar(q, plane_index, blk_sc_fast, syms);
							add_idct_calls(idct_off);
							if (!ok_sc_fast || (memcmp(blk_scalar.m_weights, blk_sc_fast.m_weights, sizeof(blk_scalar.m_weights)) != 0))
							{
								snprintf(msg_buf, sizeof(msg_buf), "decode_block_weights_scalar mismatch on %ux%u dual=%u plane=%u ise=%u iter=%u",
									grid_w, grid_h, (uint32_t)dual_plane, plane_index, ise_range, iter);
								err_msg = msg_buf;
								return false;
							}
						}

#if BASISD_TRANSCODER_SIMD
						if (simd_active)
						{
							astc_helpers::log_astc_block blk_simd_fast(base_blk);
							astc_helpers::log_astc_block blk_simd_flt(base_blk);

							transcoder_internal_reset_idct_simd_calls();
							transcoder_internal_set_simd(true);
							const bool ok_fast = dct.decode_block_weights_simd(q, plane_index, blk_simd_fast, syms);
							const bool ok_flt = dct.decode_block_weights(q, plane_index, blk_simd_flt, dct_work, syms);
							add_idct_calls(idct_on);

							if (!ok_fast || !ok_flt)
							{
								snprintf(msg_buf, sizeof(msg_buf), "SIMD decode failed on %ux%u dual=%u plane=%u ise=%u iter=%u (%d,%d)",
									grid_w, grid_h, (uint32_t)dual_plane, plane_index, ise_range, iter, (int)ok_fast, (int)ok_flt);
								err_msg = msg_buf;
								return false;
							}

							// 1. decode_block_weights_simd() vs decode_block_weights(SIMD ON) must be 100% bit-for-bit identical
							if (memcmp(blk_simd_fast.m_weights, blk_simd_flt.m_weights, sizeof(blk_simd_fast.m_weights)) != 0)
							{
								snprintf(msg_buf, sizeof(msg_buf), "decode_block_weights_simd != decode_block_weights(SIMD ON) on %ux%u dual=%u plane=%u ise=%u iter=%u",
									grid_w, grid_h, (uint32_t)dual_plane, plane_index, ise_range, iter);
								err_msg = msg_buf;
								return false;
							}

							// 2. Verify SIMD sentinel 0xA5 on the other plane (dual-plane) and all trailing bytes past total * num_planes
							if (dual_plane)
							{
								const uint32_t other_plane = 1u - plane_index;
								for (uint32_t i = 0; i < total; i++)
								{
									const uint32_t idx = i * 2u + other_plane;
									if (blk_simd_fast.m_weights[idx] != 0xA5u)
									{
										snprintf(msg_buf, sizeof(msg_buf), "SIMD other-plane sentinel clobbered at %u on %ux%u plane=%u iter=%u (simd=0x%02X)",
											idx, grid_w, grid_h, plane_index, iter, (uint32_t)blk_simd_fast.m_weights[idx]);
										err_msg = msg_buf;
										return false;
									}
								}
							}
							for (uint32_t idx = total * num_planes; idx < astc_helpers::MAX_GRID_WEIGHTS; idx++)
							{
								if (blk_simd_fast.m_weights[idx] != 0xA5u)
								{
									snprintf(msg_buf, sizeof(msg_buf), "SIMD tail sentinel clobbered at %u on %ux%u dual=%u plane=%u iter=%u (simd=0x%02X)",
										idx, grid_w, grid_h, (uint32_t)dual_plane, plane_index, iter, (uint32_t)blk_simd_fast.m_weights[idx]);
									err_msg = msg_buf;
									return false;
								}
							}

							// 3. Compare SIMD ON vs SIMD OFF (scalar) bit-for-bit: must be 100% identical (0-byte diff).
							if (memcmp(blk_simd_fast.m_weights, blk_scalar.m_weights, sizeof(blk_simd_fast.m_weights)) != 0)
							{
								for (uint32_t i = 0; i < total; i++)
								{
									const uint32_t widx = i * num_planes + plane_index;
									if (blk_simd_fast.m_weights[widx] != blk_scalar.m_weights[widx])
									{
										snprintf(msg_buf, sizeof(msg_buf), "SIMD vs scalar mismatch at %u on %ux%u dual=%u plane=%u ise=%u iter=%u (simd=%u sc=%u)",
											i, grid_w, grid_h, (uint32_t)dual_plane, plane_index, ise_range, iter,
											(uint32_t)blk_simd_fast.m_weights[widx], (uint32_t)blk_scalar.m_weights[widx]);
										err_msg = msg_buf;
										return false;
									}
								}
								snprintf(msg_buf, sizeof(msg_buf), "SIMD vs scalar mismatch outside active plane on %ux%u dual=%u plane=%u ise=%u iter=%u",
									grid_w, grid_h, (uint32_t)dual_plane, plane_index, ise_range, iter);
								err_msg = msg_buf;
								return false;
							}
						}
#endif
					}
				}
			}
		}

		// Verify per-kernel IDCT SIMD dispatch hooks
		static const char* const s_idct_names[basist::cIdctSimd_Count] = {
			"Idct2D", "Idct2DWeightIndices", "LookupWeights", "FinalWeights"
		};
		for (uint32_t k = 0; k < (uint32_t)basist::cIdctSimd_Count; k++)
		{
			if (idct_off[k] != 0)
			{
				snprintf(msg_buf, sizeof(msg_buf), "IDCT SIMD hook '%s' fired %llu times during SIMD OFF / scalar pass (expected 0)",
					s_idct_names[k], (unsigned long long)idct_off[k]);
				err_msg = msg_buf;
				return false;
			}
			if (simd_active && (idct_on[k] == 0))
			{
				snprintf(msg_buf, sizeof(msg_buf), "IDCT SIMD hook '%s' never fired during SIMD ON pass (expected > 0)", s_idct_names[k]);
				err_msg = msg_buf;
				return false;
			}
		}

		return true;
#else
		(void)num_iters;
		(void)err_msg;
		return true;
#endif
	}

	bool xbc7_idct_internal_parity_check(uint32_t num_iters, std::string& err_msg)
	{
#if BASISD_SUPPORT_XUASTC
		using basist::fixed16_16;
		const bool orig_simd = basist::basisu_transcoder_is_simd_enabled();
		const bool simd_avail = basist::basisu_transcoder_is_simd_available();
		struct simd_restore_guard { bool m_orig; ~simd_restore_guard() { transcoder_internal_set_simd(m_orig); } } restore_guard{ orig_simd };

		basist::xbc7::dct2fx dct;
		if (!dct.init(4u, 4u))
		{
			err_msg = "xbc7::dct2fx::init(4,4) failed";
			return false;
		}
		basist::xbc7::fxvec ref_work;

		uint32_t rng = 0x13579BDFu ^ (num_iters * 2654435761u);
		auto next_u32 = [&rng]() -> uint32_t { rng = rng * 1664525u + 1013904223u; return rng; };

		uint64_t hooks_off[basist::cXbc7IdctSimd_Count] = {};
		uint64_t hooks_on[basist::cXbc7IdctSimd_Count] = {};
		auto add_hooks = [](uint64_t dst[basist::cXbc7IdctSimd_Count])
		{
			for (uint32_t k = 0; k < (uint32_t)basist::cXbc7IdctSimd_Count; k++)
				dst[k] += transcoder_internal_xbc7_idct_simd_calls((basist::xbc7_idct_simd_kernel_id)k);
		};

		char msg_buf[256];
		const uint32_t total_cases = 64u + num_iters * 512u;

		for (uint32_t c = 0; c < total_cases; c++)
		{
			fixed16_16 src[16];
			for (uint32_t i = 0; i < 16u; i++)
				src[i] = fixed16_16();

			if (c == 0u)
			{
				// All-zero block
			}
			else if (c < 16u)
			{
				// Single impulse at each position with alternating extreme / odd-raw values
				static const int32_t s_imp[] = {
					65536, -65536, 32768, -32768, 32767, -32767, 1, -1,
					4080 * 65536, -4080 * 65536, 2048 * 65536, -2048 * 65536,
					8191 * 65536, -8191 * 65536, 123456789, -123456789
				};
				src[c] = fixed16_16::from_raw(s_imp[c]);
			}
			else if (c < 32u)
			{
				// DC-only with exact half-integer and clamping-edge values
				static const int32_t s_dc[] = {
					0, -1, 1, -32768, 32768, -65536, 65536, -98304,
					98304, 128 * 65536, 256 * 65536, 254 * 65536, 258 * 65536,
					-256 * 65536, 4080 * 65536, -4080 * 65536
				};
				src[0] = fixed16_16::from_raw(s_dc[c - 16u]);
			}
			else if (c < 48u)
			{
				// Dense extreme sign patterns covering BOTH exact WASM i32x4 range boundaries [-2^27, 2^27-1]
				// and out-of-range Q15.16 extremes (+-8191) to exercise SIMD worst-case intermediates + guard fallback.
				const uint32_t sub = c & 3u;
				for (uint32_t i = 0; i < 16u; i++)
				{
					const bool pos = ((next_u32() & 1u) != 0u);
					int32_t v;
					if (sub == 0u)
						v = pos ? ((1 << 27) - 1) : -(1 << 27);
					else if (sub == 1u)
						v = (pos ? (2047 * 65536 + 32768) : -(2047 * 65536 + 32768)) + ((int32_t)(next_u32() % 5u) - 2);
					else if (sub == 2u)
						v = pos ? (1 << 27) : (-(1 << 27) - 1);
					else
						v = (pos ? (8191 * 65536) : -(8191 * 65536)) + ((int32_t)(next_u32() % 5u) - 2);
					src[i] = fixed16_16::from_raw(v);
				}
			}
			else if (c < 64u)
			{
				// Sparse 1..4 nonzero ACs (XUBC7-typical)
				src[0] = fixed16_16::from_int((int32_t)(next_u32() % 511u) - 255);
				const uint32_t n_ac = 1u + (c & 3u);
				for (uint32_t k = 0; k < n_ac; k++)
				{
					const uint32_t idx = 1u + (next_u32() % 15u);
					src[idx] = fixed16_16::from_raw((int32_t)(next_u32() % (4096u * 65536u)) - (2048 * 65536));
				}
			}
			else
			{
				// Random full-range Q15.16 within safe non-overflowing magnitude [-8191, +8191]
				const bool fine_small = ((c & 3u) == 0u);
				for (uint32_t i = 0; i < 16u; i++)
				{
					if (fine_small)
						src[i] = fixed16_16::from_raw((int32_t)(next_u32() % (128u * 65536u)) - (64 * 65536));
					else
						src[i] = fixed16_16::from_raw((int32_t)(next_u32() % (16382u * 65536u)) - (8191 * 65536));
				}
			}

			// 1. Direct idct_4x4 parity (SIMD OFF vs SIMD ON vs dct2fx::inverse_check), plus non-4 strides and in-place aliasing
			fixed16_16 ref_mat[16], out_scalar[16], out_simd[16];
			dct.inverse_check(src, ref_mat, ref_work);

			transcoder_internal_reset_xbc7_idct_simd_calls();
			transcoder_internal_set_simd(false);
			dct.inverse(src, out_scalar, ref_work);
			add_hooks(hooks_off);

			if (memcmp(ref_mat, out_scalar, sizeof(ref_mat)) != 0)
			{
				snprintf(msg_buf, sizeof(msg_buf), "xbc7 idct_4x4 scalar != inverse_check on case %u", c);
				err_msg = msg_buf;
				return false;
			}

			// Non-4 strides + sentinel check & in-place aliasing on scalar path unconditionally (first 64 cases)
			if (c < 64u)
			{
				const uint32_t s_stride = 5u, d_stride = 7u;
				fixed16_16 strided_src[4 * 5], strided_dst[4 * 7];
				for (uint32_t i = 0; i < 20u; i++) strided_src[i] = fixed16_16::from_raw(0x5A5A5A5A);
				for (uint32_t i = 0; i < 28u; i++) strided_dst[i] = fixed16_16::from_raw(0x5A5A5A5A);
				for (uint32_t r = 0; r < 4u; r++)
					for (uint32_t col = 0; col < 4u; col++)
						strided_src[r * s_stride + col] = src[r * 4u + col];

				transcoder_internal_reset_xbc7_idct_simd_calls();
				transcoder_internal_set_simd(false);
				basist::xbc7::idct_4x4(strided_src, s_stride, strided_dst, d_stride);
				add_hooks(hooks_off);
				for (uint32_t r = 0; r < 4u; r++)
				{
					for (uint32_t col = 0; col < d_stride; col++)
					{
						const int32_t expected = (col < 4u) ? out_scalar[r * 4u + col].v : (int32_t)0x5A5A5A5A;
						if (strided_dst[r * d_stride + col].v != expected)
						{
							snprintf(msg_buf, sizeof(msg_buf), "xbc7 idct_4x4 strided scalar mismatch/sentinel on case %u (%u,%u)", c, r, col);
							err_msg = msg_buf;
							return false;
						}
					}
				}

				fixed16_16 inplace_buf[16];
				memcpy(inplace_buf, src, sizeof(inplace_buf));
				transcoder_internal_reset_xbc7_idct_simd_calls();
				basist::xbc7::idct_4x4(inplace_buf, 4u, inplace_buf, 4u);
				add_hooks(hooks_off);
				if (memcmp(inplace_buf, out_scalar, sizeof(out_scalar)) != 0)
				{
					snprintf(msg_buf, sizeof(msg_buf), "xbc7 idct_4x4 in-place scalar mismatch on case %u", c);
					err_msg = msg_buf;
					return false;
				}
			}

			if (simd_avail)
			{
				transcoder_internal_reset_xbc7_idct_simd_calls();
				transcoder_internal_set_simd(true);
				dct.inverse(src, out_simd, ref_work);
				add_hooks(hooks_on);

				if (memcmp(out_scalar, out_simd, sizeof(out_scalar)) != 0)
				{
					for (uint32_t i = 0; i < 16u; i++)
					{
						if (out_scalar[i].v != out_simd[i].v)
						{
							snprintf(msg_buf, sizeof(msg_buf), "xbc7 idct_4x4 SIMD != scalar on case %u lane %u (scalar=%d simd=%d)",
								c, i, out_scalar[i].v, out_simd[i].v);
							err_msg = msg_buf;
							return false;
						}
					}
				}

				// Non-4 strides + sentinel check & in-place aliasing on first 64 cases
				if (c < 64u)
				{
					const uint32_t s_stride = 5u, d_stride = 7u;
					fixed16_16 strided_src[4 * 5], strided_dst[4 * 7];
					for (uint32_t i = 0; i < 20u; i++) strided_src[i] = fixed16_16::from_raw(0x5A5A5A5A);
					for (uint32_t i = 0; i < 28u; i++) strided_dst[i] = fixed16_16::from_raw(0x5A5A5A5A);
					for (uint32_t r = 0; r < 4u; r++)
						for (uint32_t col = 0; col < 4u; col++)
							strided_src[r * s_stride + col] = src[r * 4u + col];

					basist::xbc7::idct_4x4(strided_src, s_stride, strided_dst, d_stride);
					for (uint32_t r = 0; r < 4u; r++)
					{
						for (uint32_t col = 0; col < d_stride; col++)
						{
							const int32_t expected = (col < 4u) ? out_scalar[r * 4u + col].v : (int32_t)0x5A5A5A5A;
							if (strided_dst[r * d_stride + col].v != expected)
							{
								snprintf(msg_buf, sizeof(msg_buf), "xbc7 idct_4x4 strided mismatch/sentinel on case %u (%u,%u)", c, r, col);
								err_msg = msg_buf;
								return false;
							}
						}
					}

					// In-place (pSrc == pDst)
					fixed16_16 inplace_buf[16];
					memcpy(inplace_buf, src, sizeof(inplace_buf));
					basist::xbc7::idct_4x4(inplace_buf, 4u, inplace_buf, 4u);
					if (memcmp(inplace_buf, out_scalar, sizeof(out_scalar)) != 0)
					{
						snprintf(msg_buf, sizeof(msg_buf), "xbc7 idct_4x4 in-place SIMD != scalar on case %u", c);
						err_msg = msg_buf;
						return false;
					}
				}
			}

			// 2. Direct idct_4x4_to_weights parity (all 3 bit depths 2/3/4, null and non-null predictions, guard sentinels)
			int preds[16];
			for (uint32_t i = 0; i < 16u; i++)
				preds[i] = (c == 16u) ? 0 : ((c == 17u) ? 64 : (int)(next_u32() % 65u));

			const uint32_t bits_start = (c < 64u) ? 2u : (2u + (c % 3u));
			const uint32_t bits_end = (c < 64u) ? 4u : bits_start;

			for (uint32_t wb = bits_start; wb <= bits_end; wb++)
			{
				for (uint32_t use_pred = 0; use_pred < 2u; use_pred++)
				{
					const int* pPred = use_pred ? preds : nullptr;
					uint8_t w_scalar[32], w_simd[32];
					memset(w_scalar, 0xA5, sizeof(w_scalar));
					memset(w_simd, 0xA5, sizeof(w_simd));

					transcoder_internal_reset_xbc7_idct_simd_calls();
					transcoder_internal_set_simd(false);
					basist::xbc7::idct_4x4_to_weights(src, pPred, wb, w_scalar + 8);
					add_hooks(hooks_off);

					if (simd_avail)
					{
						transcoder_internal_reset_xbc7_idct_simd_calls();
						transcoder_internal_set_simd(true);
						basist::xbc7::idct_4x4_to_weights(src, pPred, wb, w_simd + 8);
						add_hooks(hooks_on);

						if (memcmp(w_scalar, w_simd, sizeof(w_scalar)) != 0)
						{
							snprintf(msg_buf, sizeof(msg_buf), "xbc7 idct_4x4_to_weights SIMD != scalar on case %u wb=%u pred=%u",
								c, wb, use_pred);
							err_msg = msg_buf;
							return false;
						}
					}
				}
			}
		}

		static const char* const s_names[basist::cXbc7IdctSimd_Count] = { "Idct4x4", "Idct4x4ToWeights" };
		for (uint32_t k = 0; k < (uint32_t)basist::cXbc7IdctSimd_Count; k++)
		{
			if (hooks_off[k] != 0)
			{
				snprintf(msg_buf, sizeof(msg_buf), "XBC7 IDCT SIMD hook '%s' fired %llu times during SIMD OFF pass (expected 0)",
					s_names[k], (unsigned long long)hooks_off[k]);
				err_msg = msg_buf;
				return false;
			}
			if (simd_avail && (hooks_on[k] == 0))
			{
				snprintf(msg_buf, sizeof(msg_buf), "XBC7 IDCT SIMD hook '%s' never fired during SIMD ON pass (expected > 0)", s_names[k]);
				err_msg = msg_buf;
				return false;
			}
		}

		return true;
#else
		(void)num_iters;
		(void)err_msg;
		return true;
#endif
	}
}

#if BASISD_SUPPORT_IMAGE_INPUT
namespace at
{
	// image/mip/simd (at_image.cpp): the mipmap chain's internals, reached through this translation unit (the transcoder's own statics).
	void mip_internal_downsample(const basist::color32* pSrc, uint32_t src_w, uint32_t src_h, basist::color32* pDst, uint32_t srgb_mask)
	{
		basist::imgxc::mip_downsample(pSrc, src_w, src_h, pDst, srgb_mask);
	}
	// image/mip/cr4 (at_image.cpp): the cr4 downsample (mip_downsample_cr4()) with exactly-sized scratch as transcode_mip_chain() allocates it
	// (for a level-0 width of src_w).
	void mip_internal_downsample_cr4(const basist::color32* pSrc, uint32_t src_w, uint32_t src_h, basist::color32* pDst, uint32_t srgb_mask)
	{
		const size_t v = ((size_t)src_w + basist::imgxc::cMipCR4PadTexels) * 4;
		basisu::vector<int16_t> v16(srgb_mask ? 0 : v);
		basisu::vector<int32_t> v32(srgb_mask ? v : 0);
		basisu::vector<uint16_t> ring(srgb_mask ? (size_t)src_w * 16 : 0);
		basist::imgxc::mip_downsample_cr4(pSrc, src_w, src_h, pDst, srgb_mask, v16.data(), v32.data(), ring.data());
	}
	void mip_internal_normalize(const basist::color32* pSrc, basist::color32* pDst, size_t num_texels, uint32_t srgb_mask)
	{
		basist::imgxc::mip_normalize(pSrc, pDst, num_texels, srgb_mask);
	}
	uint32_t mip_internal_linear16_to_srgb8(uint32_t x) { return basist::imgxc::mip_linear16_to_srgb8(x); }
	const uint16_t* mip_internal_srgb8_to_linear16() { return basist::imgxc::g_mip_srgb8_to_linear16; }
	const uint16_t* mip_internal_thresholds() { return basist::imgxc::g_mip_linear16_to_srgb8_thresh; }
}
#endif

namespace at
{
	// simd/mip_box_exact (at_checks.cpp): directly invokes basist::imgxc::mip_linear_2x2_x4() across all 64 byte positions,
	// boundary sums 0..1020, deterministic random batches, and in-place aliasing (pOut == a / pOut == b), plus end-to-end
	// mip_downsample() SIMD ON vs SIMD OFF parity on 8x2, 16x16, and odd sizes. All buffers are strictly typed (no reinterpret_cast).
	bool mip_box_internal_exact_check(uint32_t num_rand, std::string& err_msg)
	{
#if BASISD_SUPPORT_IMAGE_INPUT
		const bool simd_active = (mip_internal_simd_kind() != 0) && basist::basisu_transcoder_is_simd_available();
		struct simd_restore_guard
		{
			bool m_prev;
			simd_restore_guard() : m_prev(transcoder_internal_set_simd(false)) { }
			~simd_restore_guard() { transcoder_internal_set_simd(m_prev); }
		} guard;

		auto color32_eq = [](const basist::color32& x, const basist::color32& y) -> bool
		{
			return (x.c[0] == y.c[0]) && (x.c[1] == y.c[1]) && (x.c[2] == y.c[2]) && (x.c[3] == y.c[3]);
		};
		const basist::color32 kSentinel(0xA5, 0x5A, 0xC3, 0x3C);
		char msg_buf[256];

		uint32_t rng = 0xB0751AD1u;
		auto next8 = [&rng]() -> uint8_t { rng = rng * 1664525u + 1013904223u; return (uint8_t)(rng >> 24); };

#if BASISD_TRANSCODER_SIMD
		if (simd_active)
		{
			transcoder_internal_reset_mip_simd_calls();
			auto check_box4 = [&](const char* tag, uint32_t id, const basist::color32 a[8], const basist::color32 b[8]) -> bool
			{
				basist::color32 out_buf[8];
				for (uint32_t i = 0; i < 8u; i++)
					out_buf[i] = kSentinel;

				basist::imgxc::mip_linear_2x2_x4(a, b, out_buf + 2);

				if (!color32_eq(out_buf[0], kSentinel) || !color32_eq(out_buf[1], kSentinel) ||
					!color32_eq(out_buf[6], kSentinel) || !color32_eq(out_buf[7], kSentinel))
				{
					snprintf(msg_buf, sizeof(msg_buf), "mip_linear_2x2_x4 %s #%u clobbered guard texels", tag, id);
					err_msg = msg_buf;
					return false;
				}
				for (uint32_t k = 0; k < 4u; k++)
				{
					for (uint32_t c = 0; c < 4u; c++)
					{
						const uint32_t sum = (uint32_t)a[2u * k].c[c] + (uint32_t)a[2u * k + 1u].c[c] +
							(uint32_t)b[2u * k].c[c] + (uint32_t)b[2u * k + 1u].c[c];
						const uint8_t want = (uint8_t)((sum + 2u) >> 2);
						const uint8_t got = out_buf[2u + k].c[c];
						if (got != want)
						{
							snprintf(msg_buf, sizeof(msg_buf), "mip_linear_2x2_x4 %s #%u out[%u].c[%u]: got %u, expected %u (sum=%u)",
								tag, id, k, c, (uint32_t)got, (uint32_t)want, sum);
							err_msg = msg_buf;
							return false;
						}
					}
				}
				return true;
			};

			// 1. All 64 input byte positions: single-byte impulse (against 0) and anti-impulse (against 255).
			static const uint8_t s_imp_vals[] = { 1, 2, 3, 4, 127, 128, 254, 255 };
			static const uint8_t s_anti_vals[] = { 0, 1, 2, 3, 252, 253, 254 };
			for (uint32_t pos = 0; pos < 64u; pos++)
			{
				const uint32_t row = pos >> 5;
				const uint32_t tx = (pos >> 2) & 7u;
				const uint32_t ch = pos & 3u;
				for (uint8_t v : s_imp_vals)
				{
					basist::color32 a[8], b[8];
					for (uint32_t i = 0; i < 8u; i++) { a[i].set(0, 0, 0, 0); b[i].set(0, 0, 0, 0); }
					if (row == 0u) a[tx].c[ch] = v; else b[tx].c[ch] = v;
					if (!check_box4("pos_imp", pos * 256u + v, a, b)) return false;
				}
				for (uint8_t v : s_anti_vals)
				{
					basist::color32 a[8], b[8];
					for (uint32_t i = 0; i < 8u; i++) { a[i].set(255, 255, 255, 255); b[i].set(255, 255, 255, 255); }
					if (row == 0u) a[tx].c[ch] = v; else b[tx].c[ch] = v;
					if (!check_box4("pos_anti", pos * 256u + v, a, b)) return false;
				}
			}

			// 2. Boundary sums 0..1020 across balanced and skewed tap splits, rotated across all 4 tap positions.
			for (uint32_t s = 0; s <= 1020u; s++)
			{
				for (uint32_t mode = 0; mode < 2u; mode++)
				{
					basist::color32 a[8], b[8];
					for (uint32_t k = 0; k < 4u; k++)
					{
						for (uint32_t c = 0; c < 4u; c++)
						{
							uint8_t t[4];
							if (mode == 0u)
							{
								const uint32_t q = s / 4u, r = s & 3u;
								for (uint32_t j = 0; j < 4u; j++)
									t[j] = (uint8_t)(q + (j < r ? 1u : 0u));
							}
							else
							{
								uint32_t rem = s;
								for (uint32_t j = 0; j < 4u; j++)
								{
									const uint32_t take = basisu::minimum<uint32_t>(rem, 255u);
									t[j] = (uint8_t)take;
									rem -= take;
								}
							}
							const uint32_t rot = (s + k + c) & 3u;
							a[2u * k].c[c] = t[(0u + rot) & 3u];
							a[2u * k + 1u].c[c] = t[(1u + rot) & 3u];
							b[2u * k].c[c] = t[(2u + rot) & 3u];
							b[2u * k + 1u].c[c] = t[(3u + rot) & 3u];
						}
					}
					if (!check_box4(mode == 0u ? "sum_bal" : "sum_skew", s, a, b)) return false;
				}
			}

			// 3. Deterministic random batches + in-place aliasing (pOut == a and pOut == b).
			for (uint32_t it = 0; it < num_rand; it++)
			{
				basist::color32 a[8], b[8];
				for (uint32_t i = 0; i < 8u; i++)
				{
					if (it < 4u)
					{
						const uint8_t v = ((i + it) & 1u) ? 255u : 0u;
						a[i].set(v, (uint8_t)(255u - v), v, (uint8_t)(255u - v));
						b[i].set((uint8_t)(255u - v), v, (uint8_t)(255u - v), v);
					}
					else
					{
						a[i].set(next8(), next8(), next8(), next8());
						b[i].set(next8(), next8(), next8(), next8());
					}
				}
				if (!check_box4("rand", it, a, b)) return false;

				// In-place aliasing checks (pOut == a and pOut == b) with guard texels and untouched upper half [4..7].
				if ((it < 64u) || ((it & 7u) == 0u))
				{
					basist::color32 expected[4];
					for (uint32_t k = 0; k < 4u; k++)
						for (uint32_t c = 0; c < 4u; c++)
							expected[k].c[c] = (uint8_t)(((uint32_t)a[2u * k].c[c] + a[2u * k + 1u].c[c] + b[2u * k].c[c] + b[2u * k + 1u].c[c] + 2u) >> 2);

					for (uint32_t alias_b = 0; alias_b < 2u; alias_b++)
					{
						basist::color32 buf_a[12], buf_b[12];
						for (uint32_t i = 0; i < 12u; i++) { buf_a[i] = kSentinel; buf_b[i] = kSentinel; }
						for (uint32_t i = 0; i < 8u; i++) { buf_a[2u + i] = a[i]; buf_b[2u + i] = b[i]; }

						basist::color32* pOut = alias_b ? (buf_b + 2) : (buf_a + 2);
						basist::imgxc::mip_linear_2x2_x4(buf_a + 2, buf_b + 2, pOut);

						const basist::color32* pDstBuf = alias_b ? buf_b : buf_a;
						const basist::color32* pSrcOrig = alias_b ? b : a;
						if (!color32_eq(pDstBuf[0], kSentinel) || !color32_eq(pDstBuf[1], kSentinel) ||
							!color32_eq(pDstBuf[10], kSentinel) || !color32_eq(pDstBuf[11], kSentinel))
						{
							snprintf(msg_buf, sizeof(msg_buf), "mip_linear_2x2_x4 in-place (alias_b=%u) #%u clobbered guards", alias_b, it);
							err_msg = msg_buf;
							return false;
						}
						for (uint32_t k = 0; k < 4u; k++)
						{
							if (!color32_eq(pDstBuf[2u + k], expected[k]))
							{
								snprintf(msg_buf, sizeof(msg_buf), "mip_linear_2x2_x4 in-place (alias_b=%u) #%u mismatch at texel %u", alias_b, it, k);
								err_msg = msg_buf;
								return false;
							}
							if (!color32_eq(pDstBuf[6u + k], pSrcOrig[4u + k]))
							{
								snprintf(msg_buf, sizeof(msg_buf), "mip_linear_2x2_x4 in-place (alias_b=%u) #%u clobbered tail texel %u", alias_b, it, 4u + k);
								err_msg = msg_buf;
								return false;
							}
						}
					}
				}
			}

			if (transcoder_internal_mip_simd_calls(basist::cMipSimd_Box2x2x4) == 0)
			{
				err_msg = "direct mip_linear_2x2_x4 tests: Box2x2x4 SIMD hook never fired";
				return false;
			}
			if (transcoder_internal_mip_simd_total_calls() != transcoder_internal_mip_simd_calls(basist::cMipSimd_Box2x2x4))
			{
				err_msg = "direct mip_linear_2x2_x4 tests: unexpected CR4 SIMD hook fired";
				return false;
			}
		}
#else
		(void)num_rand;
#endif

		// 4. End-to-end mip_downsample() checks on 8x2, 16x16, and 15x13 (out-of-place & in-place),
		// covering eligible masks {0, 1, 2, 4, 8} (popcount <= 1) AND negative fallback masks {7, 15} (popcount >= 2).
		const size_t kGuard = 4u;
		static const uint32_t s_dims[][2] = { { 8u, 2u }, { 16u, 16u }, { 15u, 13u } };
		static const uint32_t s_masks[] = { 0u, 1u, 2u, 4u, 8u, 7u, 15u };
		for (uint32_t di = 0; di < BASISU_ARRAY_SIZE(s_dims); di++)
		{
			const uint32_t w = s_dims[di][0], h = s_dims[di][1];
			const uint32_t dw = basisu::maximum<uint32_t>(1u, w >> 1), dh = basisu::maximum<uint32_t>(1u, h >> 1);
			const size_t n_dst = (size_t)dw * dh;
			basisu::vector<basist::color32> src((size_t)w * h);
			for (size_t i = 0; i < src.size(); i++)
				src[i].set(next8(), next8(), next8(), next8());

			for (uint32_t mask : s_masks)
			{
				const bool mask_simd_eligible = ((mask & (mask - 1u)) == 0u);
				basisu::vector<basist::color32> dst_sc(kGuard + n_dst + kGuard, kSentinel);
				transcoder_internal_reset_mip_simd_calls();
				transcoder_internal_set_simd(false);
				basist::imgxc::mip_downsample(src.data(), w, h, dst_sc.data() + kGuard, mask);
				if (transcoder_internal_mip_simd_total_calls() != 0)
				{
					snprintf(msg_buf, sizeof(msg_buf), "mip_downsample %ux%u mask=%u SIMD OFF / scalar fired mip SIMD hook %llu times (expected 0)",
						w, h, mask, (unsigned long long)transcoder_internal_mip_simd_total_calls());
					err_msg = msg_buf;
					return false;
				}
				for (size_t g = 0; g < kGuard; g++)
				{
					if (!color32_eq(dst_sc[g], kSentinel) || !color32_eq(dst_sc[kGuard + n_dst + g], kSentinel))
					{
						snprintf(msg_buf, sizeof(msg_buf), "mip_downsample %ux%u mask=%u scalar clobbered guard texels", w, h, mask);
						err_msg = msg_buf;
						return false;
					}
				}

				// Verify exact 2x2 scalar formula on even dimensions (8x2, 16x16)
				if (((w & 1u) == 0u) && ((h & 1u) == 0u))
				{
					for (uint32_t y = 0; y < dh; y++)
					{
						for (uint32_t x = 0; x < dw; x++)
						{
							const basist::color32* r0 = src.data() + (size_t)(2u * y) * w + 2u * x;
							const basist::color32* r1 = r0 + w;
							for (uint32_t c = 0; c < 4u; c++)
							{
								uint8_t want;
								if (mask & (1u << c))
								{
									const uint16_t* T = basist::imgxc::g_mip_srgb8_to_linear16;
									const uint32_t lin = ((uint32_t)T[r0[0].c[c]] + T[r0[1].c[c]] + T[r1[0].c[c]] + T[r1[1].c[c]] + 2u) >> 2;
									want = (uint8_t)basist::imgxc::mip_linear16_to_srgb8(lin);
								}
								else
								{
									want = (uint8_t)(((uint32_t)r0[0].c[c] + r0[1].c[c] + r1[0].c[c] + r1[1].c[c] + 2u) >> 2);
								}
								if (dst_sc[kGuard + (size_t)y * dw + x].c[c] != want)
								{
									snprintf(msg_buf, sizeof(msg_buf), "mip_downsample %ux%u mask=%u scalar ref mismatch at (%u,%u) c=%u", w, h, mask, x, y, c);
									err_msg = msg_buf;
									return false;
								}
							}
						}
					}
				}

				// Scalar in-place (pDst == pSrc)
				basisu::vector<basist::color32> ip_sc(src);
				transcoder_internal_reset_mip_simd_calls();
				transcoder_internal_set_simd(false);
				basist::imgxc::mip_downsample(ip_sc.data(), w, h, ip_sc.data(), mask);
				if (transcoder_internal_mip_simd_total_calls() != 0)
				{
					snprintf(msg_buf, sizeof(msg_buf), "mip_downsample %ux%u mask=%u in-place scalar fired mip SIMD hook", w, h, mask);
					err_msg = msg_buf;
					return false;
				}
				for (size_t i = 0; i < n_dst; i++)
				{
					if (!color32_eq(ip_sc[i], dst_sc[kGuard + i]))
					{
						snprintf(msg_buf, sizeof(msg_buf), "mip_downsample %ux%u mask=%u scalar in-place mismatch at texel %zu", w, h, mask, i);
						err_msg = msg_buf;
						return false;
					}
				}

				if (simd_active)
				{
					basisu::vector<basist::color32> dst_si(kGuard + n_dst + kGuard, kSentinel);
					transcoder_internal_reset_mip_simd_calls();
					transcoder_internal_set_simd(true);
					basist::imgxc::mip_downsample(src.data(), w, h, dst_si.data() + kGuard, mask);
					const uint64_t box_hits = transcoder_internal_mip_simd_calls(basist::cMipSimd_Box2x2x4);
					const uint64_t tot_hits = transcoder_internal_mip_simd_total_calls();
					if (tot_hits != box_hits)
					{
						snprintf(msg_buf, sizeof(msg_buf), "mip_downsample %ux%u mask=%u SIMD ON fired unexpected CR4 hook", w, h, mask);
						err_msg = msg_buf;
						return false;
					}
					if (mask_simd_eligible && (box_hits == 0))
					{
						snprintf(msg_buf, sizeof(msg_buf), "mip_downsample %ux%u mask=%u SIMD ON: Box2x2x4 hook never fired (expected > 0)", w, h, mask);
						err_msg = msg_buf;
						return false;
					}
					if (!mask_simd_eligible && (box_hits != 0))
					{
						snprintf(msg_buf, sizeof(msg_buf), "mip_downsample %ux%u mask=%u SIMD ON: Box2x2x4 hook fired %llu times on popcount>=2 mask (expected 0)",
							w, h, mask, (unsigned long long)box_hits);
						err_msg = msg_buf;
						return false;
					}
					for (size_t g = 0; g < kGuard; g++)
					{
						if (!color32_eq(dst_si[g], kSentinel) || !color32_eq(dst_si[kGuard + n_dst + g], kSentinel))
						{
							snprintf(msg_buf, sizeof(msg_buf), "mip_downsample %ux%u mask=%u SIMD ON clobbered guard texels", w, h, mask);
							err_msg = msg_buf;
							return false;
						}
					}
					for (size_t i = 0; i < n_dst; i++)
					{
						if (!color32_eq(dst_sc[kGuard + i], dst_si[kGuard + i]))
						{
							snprintf(msg_buf, sizeof(msg_buf), "mip_downsample %ux%u mask=%u out-of-place mismatch at texel %zu", w, h, mask, i);
							err_msg = msg_buf;
							return false;
						}
					}

					// In-place (pDst == pSrc) with SIMD ON
					basisu::vector<basist::color32> ip_si(src);
					transcoder_internal_reset_mip_simd_calls();
					transcoder_internal_set_simd(true);
					basist::imgxc::mip_downsample(ip_si.data(), w, h, ip_si.data(), mask);
					const uint64_t ip_box_hits = transcoder_internal_mip_simd_calls(basist::cMipSimd_Box2x2x4);
					if (mask_simd_eligible && (ip_box_hits == 0))
					{
						snprintf(msg_buf, sizeof(msg_buf), "mip_downsample %ux%u mask=%u in-place SIMD ON: Box2x2x4 hook never fired", w, h, mask);
						err_msg = msg_buf;
						return false;
					}
					if (!mask_simd_eligible && (ip_box_hits != 0))
					{
						snprintf(msg_buf, sizeof(msg_buf), "mip_downsample %ux%u mask=%u in-place SIMD ON: Box2x2x4 hook fired on popcount>=2 mask", w, h, mask);
						err_msg = msg_buf;
						return false;
					}
					for (size_t i = 0; i < n_dst; i++)
					{
						if (!color32_eq(ip_si[i], dst_sc[kGuard + i]))
						{
							snprintf(msg_buf, sizeof(msg_buf), "mip_downsample %ux%u mask=%u in-place SIMD mismatch at texel %zu", w, h, mask, i);
							err_msg = msg_buf;
							return false;
						}
					}
				}
			}
		}

		return true;
#else
		(void)num_rand;
		err_msg = "BASISD_SUPPORT_IMAGE_INPUT disabled";
		return false;
#endif
	}

	// simd/mip_cr4_exact (at_checks.cpp): directly invokes mip_cr4_vert8_simd(), mip_cr4_horiz8_simd(),
	// mip_cr4_vert16_simd(), and mip_cr4_horiz16_simd() against their exact scalar reference formulas in
	// basisu_image_transcoder.inl across edge/boundary/random inputs, tail preservation with guard sentinels,
	// and all 16 sRGB masks, plus end-to-end mip_downsample_cr4() SIMD ON vs SIMD OFF parity.
	// All buffers are strictly typed (zero reinterpret_cast type punning).
	bool mip_cr4_internal_exact_check(uint32_t num_rand, std::string& err_msg)
	{
#if BASISD_SUPPORT_IMAGE_INPUT
		const bool simd_active = (mip_internal_simd_kind() != 0) && basist::basisu_transcoder_is_simd_available();
		struct simd_restore_guard
		{
			bool m_prev;
			simd_restore_guard() : m_prev(transcoder_internal_set_simd(false)) { }
			~simd_restore_guard() { transcoder_internal_set_simd(m_prev); }
		} guard;

		auto color32_eq = [](const basist::color32& x, const basist::color32& y) -> bool
		{
			return (x.c[0] == y.c[0]) && (x.c[1] == y.c[1]) && (x.c[2] == y.c[2]) && (x.c[3] == y.c[3]);
		};
		const basist::color32 kColorSentinel(0xA5, 0x5A, 0xC3, 0x3C);
		const size_t kGuard = 8u;
		char msg_buf[256];

		uint32_t rng = 0xC4451AD2u;
		auto next32 = [&rng]() -> uint32_t { rng = rng * 1664525u + 1013904223u; return rng; };
		auto next8 = [&next32]() -> uint8_t { return (uint8_t)(next32() >> 24); };

#if BASISD_TRANSCODER_SIMD
		if (simd_active)
		{
			const int16_t kI16Sentinel = 23100;
			const int32_t kI32Sentinel = 0x5A3C1234;
			auto next16 = [&next32]() -> uint16_t { return (uint16_t)(next32() >> 16); };

			// 1. Direct mip_cr4_vert8_simd(): return count, guard/tail preservation, edge extremes, per-lane impulses, random batches.
			{
				transcoder_internal_reset_mip_simd_calls();
				auto run_vert8 = [&](const char* tag, uint32_t id, const basisu::vector<uint8_t>& r0, const basisu::vector<uint8_t>& r1,
					const basisu::vector<uint8_t>& r2, const basisu::vector<uint8_t>& r3, size_t n) -> bool
				{
					basisu::vector<int16_t> out(kGuard + n + kGuard, kI16Sentinel);
					const size_t ret = basist::imgxc::mip_cr4_vert8_simd(r0.data(), r1.data(), r2.data(), r3.data(), out.data() + kGuard, n);
					const size_t want_ret = n & ~(size_t)15u;
					if (ret != want_ret)
					{
						snprintf(msg_buf, sizeof(msg_buf), "mip_cr4_vert8_simd %s #%u (n=%zu): returned %zu, expected %zu", tag, id, n, ret, want_ret);
						err_msg = msg_buf;
						return false;
					}
					for (size_t i = 0; i < kGuard; i++)
					{
						if ((out[i] != kI16Sentinel) || (out[kGuard + n + i] != kI16Sentinel))
						{
							snprintf(msg_buf, sizeof(msg_buf), "mip_cr4_vert8_simd %s #%u (n=%zu): clobbered guard at %zu", tag, id, n, i);
							err_msg = msg_buf;
							return false;
						}
					}
					for (size_t i = 0; i < ret; i++)
					{
						const int16_t want = (int16_t)(9 * ((int)r1[i] + (int)r2[i]) - ((int)r0[i] + (int)r3[i]));
						if (out[kGuard + i] != want)
						{
							snprintf(msg_buf, sizeof(msg_buf), "mip_cr4_vert8_simd %s #%u (n=%zu) i=%zu: got %d, expected %d",
								tag, id, n, i, (int)out[kGuard + i], (int)want);
							err_msg = msg_buf;
							return false;
						}
					}
					for (size_t i = ret; i < n; i++)
					{
						if (out[kGuard + i] != kI16Sentinel)
						{
							snprintf(msg_buf, sizeof(msg_buf), "mip_cr4_vert8_simd %s #%u (n=%zu): clobbered tail at %zu", tag, id, n, i);
							err_msg = msg_buf;
							return false;
						}
					}
					return true;
				};

				static const size_t s_ns[] = { 0u, 4u, 12u, 16u, 20u, 32u, 48u, 60u, 64u };
				for (size_t n : s_ns)
				{
					const size_t alloc_n = basisu::maximum<size_t>(n, 1u);
					static const uint8_t s_edges[4][4] = { { 0, 0, 0, 0 }, { 255, 255, 255, 255 }, { 0, 255, 255, 0 }, { 255, 0, 0, 255 } };
					for (uint32_t e = 0; e < 4u; e++)
					{
						basisu::vector<uint8_t> r0(alloc_n, s_edges[e][0]), r1(alloc_n, s_edges[e][1]), r2(alloc_n, s_edges[e][2]), r3(alloc_n, s_edges[e][3]);
						if (!run_vert8("edge", e, r0, r1, r2, r3, n)) return false;
					}
				}
				for (uint32_t row = 0; row < 4u; row++)
				{
					for (uint32_t lane = 0; lane < 16u; lane++)
					{
						basisu::vector<uint8_t> r0(16u, 0), r1(16u, 0), r2(16u, 0), r3(16u, 0);
						if (row == 0u) r0[lane] = 255u;
						else if (row == 1u) r1[lane] = 255u;
						else if (row == 2u) r2[lane] = 255u;
						else r3[lane] = 255u;
						if (!run_vert8("imp", row * 16u + lane, r0, r1, r2, r3, 16u)) return false;
					}
				}
				for (uint32_t it = 0; it < num_rand; it++)
				{
					const size_t n = 16u + (next32() % 49u);
					basisu::vector<uint8_t> r0(n), r1(n), r2(n), r3(n);
					for (size_t i = 0; i < n; i++) { r0[i] = next8(); r1[i] = next8(); r2[i] = next8(); r3[i] = next8(); }
					if (!run_vert8("rand", it, r0, r1, r2, r3, n)) return false;
				}
				if (transcoder_internal_mip_simd_calls(basist::cMipSimd_CR4Vert8) == 0)
				{
					err_msg = "direct mip_cr4_vert8_simd: CR4Vert8 SIMD hook never fired";
					return false;
				}
			}

			// 2. Direct mip_cr4_horiz8_simd(): return count, guard/tail preservation, extreme clamps, rounding edges, impulses, random batches.
			{
				transcoder_internal_reset_mip_simd_calls();
				auto run_horiz8 = [&](const char* tag, uint32_t id, const basisu::vector<int16_t>& vbuf, uint32_t dst_w) -> bool
				{
					basisu::vector<basist::color32> dst(kGuard + dst_w + kGuard, kColorSentinel);
					const uint32_t ret = basist::imgxc::mip_cr4_horiz8_simd(vbuf.data(), dst.data() + kGuard, dst_w);
					const uint32_t want_ret = dst_w & ~3u;
					if (ret != want_ret)
					{
						snprintf(msg_buf, sizeof(msg_buf), "mip_cr4_horiz8_simd %s #%u (dst_w=%u): returned %u, expected %u", tag, id, dst_w, ret, want_ret);
						err_msg = msg_buf;
						return false;
					}
					for (size_t i = 0; i < kGuard; i++)
					{
						if (!color32_eq(dst[i], kColorSentinel) || !color32_eq(dst[kGuard + dst_w + i], kColorSentinel))
						{
							snprintf(msg_buf, sizeof(msg_buf), "mip_cr4_horiz8_simd %s #%u (dst_w=%u): clobbered guard at %zu", tag, id, dst_w, i);
							err_msg = msg_buf;
							return false;
						}
					}
					for (uint32_t x = 0; x < ret; x++)
					{
						const int16_t* v = vbuf.data() + (size_t)x * 8u;
						for (uint32_t c = 0; c < 4u; c++)
						{
							const int32_t s = 9 * ((int32_t)v[4u + c] + (int32_t)v[8u + c]) - ((int32_t)v[c] + (int32_t)v[12u + c]) + 128;
							const uint8_t want = basist::imgxc::mip_cr4_final8(s);
							const uint8_t got = dst[kGuard + x].c[c];
							if (got != want)
							{
								snprintf(msg_buf, sizeof(msg_buf), "mip_cr4_horiz8_simd %s #%u (dst_w=%u) x=%u c=%u: got %u, expected %u (s=%d)",
									tag, id, dst_w, x, c, (uint32_t)got, (uint32_t)want, s);
								err_msg = msg_buf;
								return false;
							}
						}
					}
					for (uint32_t x = ret; x < dst_w; x++)
					{
						if (!color32_eq(dst[kGuard + x], kColorSentinel))
						{
							snprintf(msg_buf, sizeof(msg_buf), "mip_cr4_horiz8_simd %s #%u (dst_w=%u): clobbered tail at %u", tag, id, dst_w, x);
							err_msg = msg_buf;
							return false;
						}
					}
					return true;
				};

				static const uint32_t s_ws[] = { 0u, 1u, 3u, 4u, 5u, 7u, 8u, 12u, 15u, 16u };
				for (uint32_t dw : s_ws)
				{
					const size_t vlen = (size_t)(dw * 2u + 3u) * 4u;
					for (uint32_t e = 0; e < 4u; e++)
					{
						basisu::vector<int16_t> vbuf(vlen, 0);
						for (size_t t = 0; t < dw * 2u + 3u; t++)
						{
							int16_t val = 0;
							if (e == 0u) val = 0;
							else if (e == 1u) val = 4590;
							else if (e == 2u) val = (((t + 1u) & 2u) != 0u) ? (int16_t)4590 : (int16_t)-510;
							else val = (((t + 1u) & 2u) != 0u) ? (int16_t)-510 : (int16_t)4590;
							for (size_t c = 0; c < 4u; c++) vbuf[t * 4u + c] = val;
						}
						if (!run_horiz8("edge", e, vbuf, dw)) return false;
					}
				}
				{
					static const int32_t s_targets[] = { -512, -1, 0, 1, 127, 128, 129, 255, 256, 257, 32640, 32768, 65279, 65280, 65281, 65408, 65535, 65536, 83640 };
					for (uint32_t ti = 0; ti < BASISU_ARRAY_SIZE(s_targets); ti++)
					{
						const int32_t d = s_targets[ti] - 128;
						const int32_t a_sum = basisu::clamp<int32_t>((d >= 0) ? ((d + 4) / 9) : ((d - 4) / 9), -1020, 9180);
						const int32_t b_sum = 9 * a_sum - d;
						const int16_t a1 = (int16_t)(a_sum / 2), a2 = (int16_t)(a_sum - a1);
						const int16_t b1 = (int16_t)(b_sum / 2), b2 = (int16_t)(b_sum - b1);
						basisu::vector<int16_t> vbuf(44u, 0);
						for (uint32_t c = 0; c < 4u; c++)
						{
							vbuf[0u + c] = b1; vbuf[4u + c] = a1; vbuf[8u + c] = a2; vbuf[12u + c] = b2;
						}
						if (!run_horiz8("round", ti, vbuf, 4u)) return false;
					}
				}
				for (uint32_t pos = 0; pos < 40u; pos++)
				{
					basisu::vector<int16_t> vbuf(44u, 0);
					vbuf[pos] = 2048;
					if (!run_horiz8("imp_pos", pos, vbuf, 4u)) return false;
					vbuf[pos] = -510;
					if (!run_horiz8("imp_neg", pos, vbuf, 4u)) return false;
				}
				for (uint32_t it = 0; it < num_rand; it++)
				{
					const uint32_t dw = 4u + (next32() % 13u);
					basisu::vector<int16_t> vbuf((size_t)(dw * 2u + 3u) * 4u);
					for (size_t i = 0; i < vbuf.size(); i++)
						vbuf[i] = (int16_t)((int32_t)(next32() % 5101u) - 510);
					if (!run_horiz8("rand", it, vbuf, dw)) return false;
				}
				if (transcoder_internal_mip_simd_calls(basist::cMipSimd_CR4Horiz8) == 0)
				{
					err_msg = "direct mip_cr4_horiz8_simd: CR4Horiz8 SIMD hook never fired";
					return false;
				}
			}

			// 3. Direct mip_cr4_vert16_simd(): return count, guard/tail preservation, edge extremes, per-lane impulses, random batches.
			{
				transcoder_internal_reset_mip_simd_calls();
				auto run_vert16 = [&](const char* tag, uint32_t id, const basisu::vector<uint16_t>& r0, const basisu::vector<uint16_t>& r1,
					const basisu::vector<uint16_t>& r2, const basisu::vector<uint16_t>& r3, size_t n) -> bool
				{
					basisu::vector<int32_t> out(kGuard + n + kGuard, kI32Sentinel);
					const size_t ret = basist::imgxc::mip_cr4_vert16_simd(r0.data(), r1.data(), r2.data(), r3.data(), out.data() + kGuard, n);
					const size_t want_ret = n & ~(size_t)7u;
					if (ret != want_ret)
					{
						snprintf(msg_buf, sizeof(msg_buf), "mip_cr4_vert16_simd %s #%u (n=%zu): returned %zu, expected %zu", tag, id, n, ret, want_ret);
						err_msg = msg_buf;
						return false;
					}
					for (size_t i = 0; i < kGuard; i++)
					{
						if ((out[i] != kI32Sentinel) || (out[kGuard + n + i] != kI32Sentinel))
						{
							snprintf(msg_buf, sizeof(msg_buf), "mip_cr4_vert16_simd %s #%u (n=%zu): clobbered guard at %zu", tag, id, n, i);
							err_msg = msg_buf;
							return false;
						}
					}
					for (size_t i = 0; i < ret; i++)
					{
						const int32_t want = 9 * ((int32_t)r1[i] + (int32_t)r2[i]) - ((int32_t)r0[i] + (int32_t)r3[i]);
						if (out[kGuard + i] != want)
						{
							snprintf(msg_buf, sizeof(msg_buf), "mip_cr4_vert16_simd %s #%u (n=%zu) i=%zu: got %d, expected %d",
								tag, id, n, i, out[kGuard + i], want);
							err_msg = msg_buf;
							return false;
						}
					}
					for (size_t i = ret; i < n; i++)
					{
						if (out[kGuard + i] != kI32Sentinel)
						{
							snprintf(msg_buf, sizeof(msg_buf), "mip_cr4_vert16_simd %s #%u (n=%zu): clobbered tail at %zu", tag, id, n, i);
							err_msg = msg_buf;
							return false;
						}
					}
					return true;
				};

				static const size_t s_ns[] = { 0u, 4u, 7u, 8u, 12u, 16u, 24u, 28u, 32u };
				for (size_t n : s_ns)
				{
					const size_t alloc_n = basisu::maximum<size_t>(n, 1u);
					static const uint16_t s_edges[4][4] = { { 0, 0, 0, 0 }, { 65535, 65535, 65535, 65535 }, { 0, 65535, 65535, 0 }, { 65535, 0, 0, 65535 } };
					for (uint32_t e = 0; e < 4u; e++)
					{
						basisu::vector<uint16_t> r0(alloc_n, s_edges[e][0]), r1(alloc_n, s_edges[e][1]), r2(alloc_n, s_edges[e][2]), r3(alloc_n, s_edges[e][3]);
						if (!run_vert16("edge", e, r0, r1, r2, r3, n)) return false;
					}
				}
				for (uint32_t row = 0; row < 4u; row++)
				{
					for (uint32_t lane = 0; lane < 8u; lane++)
					{
						basisu::vector<uint16_t> r0(8u, 0), r1(8u, 0), r2(8u, 0), r3(8u, 0);
						if (row == 0u) r0[lane] = 65535u;
						else if (row == 1u) r1[lane] = 65535u;
						else if (row == 2u) r2[lane] = 65535u;
						else r3[lane] = 65535u;
						if (!run_vert16("imp", row * 8u + lane, r0, r1, r2, r3, 8u)) return false;
					}
				}
				for (uint32_t it = 0; it < num_rand; it++)
				{
					const size_t n = 8u + (next32() % 25u);
					basisu::vector<uint16_t> r0(n), r1(n), r2(n), r3(n);
					for (size_t i = 0; i < n; i++) { r0[i] = next16(); r1[i] = next16(); r2[i] = next16(); r3[i] = next16(); }
					if (!run_vert16("rand", it, r0, r1, r2, r3, n)) return false;
				}
				if (transcoder_internal_mip_simd_calls(basist::cMipSimd_CR4Vert16) == 0)
				{
					err_msg = "direct mip_cr4_vert16_simd: CR4Vert16 SIMD hook never fired";
					return false;
				}
			}

			// 4. Direct mip_cr4_horiz16_simd(): all 16 sRGB masks, guard/tail preservation, extreme clamps, >=32768 packing, random batches.
			{
				transcoder_internal_reset_mip_simd_calls();
				auto run_horiz16 = [&](const char* tag, uint32_t id, const basisu::vector<int32_t>& vbuf, uint32_t dst_w, uint32_t srgb_mask) -> bool
				{
					basisu::vector<basist::color32> dst(kGuard + dst_w + kGuard, kColorSentinel);
					const uint32_t ret = basist::imgxc::mip_cr4_horiz16_simd(vbuf.data(), dst.data() + kGuard, dst_w, srgb_mask);
					const uint32_t want_ret = dst_w & ~3u;
					if (ret != want_ret)
					{
						snprintf(msg_buf, sizeof(msg_buf), "mip_cr4_horiz16_simd %s #%u (dst_w=%u mask=%u): returned %u, expected %u", tag, id, dst_w, srgb_mask, ret, want_ret);
						err_msg = msg_buf;
						return false;
					}
					for (size_t i = 0; i < kGuard; i++)
					{
						if (!color32_eq(dst[i], kColorSentinel) || !color32_eq(dst[kGuard + dst_w + i], kColorSentinel))
						{
							snprintf(msg_buf, sizeof(msg_buf), "mip_cr4_horiz16_simd %s #%u (dst_w=%u mask=%u): clobbered guard at %zu", tag, id, dst_w, srgb_mask, i);
							err_msg = msg_buf;
							return false;
						}
					}
					for (uint32_t x = 0; x < ret; x++)
					{
						const int32_t* v = vbuf.data() + (size_t)x * 8u;
						for (uint32_t c = 0; c < 4u; c++)
						{
							const int32_t s = 9 * (v[4u + c] + v[8u + c]) - (v[c] + v[12u + c]) + 128;
							const bool srgb = (srgb_mask & (1U << c)) != 0;
							const uint32_t u = (s <= 0) ? 0u : basisu::minimum<uint32_t>((uint32_t)s >> 8, srgb ? 65535u : 255u);
							const uint8_t want = (uint8_t)(srgb ? basist::imgxc::mip_linear16_to_srgb8(u) : u);
							const uint8_t got = dst[kGuard + x].c[c];
							if (got != want)
							{
								snprintf(msg_buf, sizeof(msg_buf), "mip_cr4_horiz16_simd %s #%u (dst_w=%u mask=%u) x=%u c=%u: got %u, expected %u (s=%d u=%u)",
									tag, id, dst_w, srgb_mask, x, c, (uint32_t)got, (uint32_t)want, s, u);
								err_msg = msg_buf;
								return false;
							}
						}
					}
					for (uint32_t x = ret; x < dst_w; x++)
					{
						if (!color32_eq(dst[kGuard + x], kColorSentinel))
						{
							snprintf(msg_buf, sizeof(msg_buf), "mip_cr4_horiz16_simd %s #%u (dst_w=%u mask=%u): clobbered tail at %u", tag, id, dst_w, srgb_mask, x);
							err_msg = msg_buf;
							return false;
						}
					}
					return true;
				};

				static const uint32_t s_ws[] = { 0u, 1u, 3u, 4u, 5u, 8u, 12u, 15u, 16u };
				for (uint32_t mask = 0; mask < 16u; mask++)
				{
					for (uint32_t dw : s_ws)
					{
						const size_t n_tex = (size_t)dw * 2u + 3u;
						for (uint32_t e = 0; e < 4u; e++)
						{
							basisu::vector<int32_t> vbuf(n_tex * 4u, 0);
							for (size_t t = 0; t < n_tex; t++)
							{
								for (uint32_t c = 0; c < 4u; c++)
								{
									const bool srgb = (mask & (1U << c)) != 0;
									const int32_t hi = srgb ? 1179630 : 4590;
									const int32_t lo = srgb ? -131070 : -510;
									int32_t val = 0;
									if (e == 0u) val = 0;
									else if (e == 1u) val = hi;
									else if (e == 2u) val = (((t + 1u) & 2u) != 0u) ? hi : lo;
									else val = (((t + 1u) & 2u) != 0u) ? lo : hi;
									vbuf[t * 4u + c] = val;
								}
							}
							if (!run_horiz16("edge", e, vbuf, dw, mask)) return false;
						}
					}

					static const uint32_t s_u_srgb[] = { 0u, 1u, 127u, 128u, 255u, 32767u, 32768u, 32769u, 65534u, 65535u };
					static const uint32_t s_u_lin[] = { 0u, 1u, 127u, 128u, 254u, 255u, 0u, 1u, 254u, 255u };
					for (uint32_t bi = 0; bi < BASISU_ARRAY_SIZE(s_u_srgb); bi++)
					{
						basisu::vector<int32_t> vbuf(44u, 0);
						for (uint32_t c = 0; c < 4u; c++)
						{
							const bool srgb = (mask & (1U << c)) != 0;
							const int32_t u = (int32_t)(srgb ? s_u_srgb[bi] : s_u_lin[bi]);
							const int32_t d = u * 256 - 128;
							const int32_t a_sum = (d >= 0) ? ((d + 4) / 9) : ((d - 4) / 9);
							const int32_t b_sum = 9 * a_sum - d;
							vbuf[0u + c] = b_sum / 2;
							vbuf[4u + c] = a_sum / 2;
							vbuf[8u + c] = a_sum - (a_sum / 2);
							vbuf[12u + c] = b_sum - (b_sum / 2);
						}
						if (!run_horiz16("bound", bi, vbuf, 4u, mask)) return false;
					}
				}

				for (uint32_t it = 0; it < num_rand; it++)
				{
					const uint32_t mask = it & 15u;
					const uint32_t dw = 4u + (next32() % 13u);
					const size_t n_tex = (size_t)dw * 2u + 3u;
					basisu::vector<int32_t> vbuf(n_tex * 4u);
					for (size_t t = 0; t < n_tex; t++)
					{
						for (uint32_t c = 0; c < 4u; c++)
						{
							if (mask & (1U << c))
								vbuf[t * 4u + c] = (int32_t)(next32() % 1310701u) - 131070;
							else
								vbuf[t * 4u + c] = (int32_t)(next32() % 5101u) - 510;
						}
					}
					if (!run_horiz16("rand", it, vbuf, dw, mask)) return false;
				}
				if (transcoder_internal_mip_simd_calls(basist::cMipSimd_CR4Horiz16) == 0)
				{
					err_msg = "direct mip_cr4_horiz16_simd: CR4Horiz16 SIMD hook never fired";
					return false;
				}
			}
		}
#else
		(void)num_rand;
#endif

		// 5. End-to-end mip_downsample_cr4() checks on 8x2, 16x16, and 15x13 (out-of-place & in-place),
		// verifying exact per-kernel hook dispatch on SIMD ON and zero hook firings on SIMD OFF / scalar builds.
		static const uint32_t s_dims[][2] = { { 8u, 2u }, { 16u, 16u }, { 15u, 13u } };
		static const uint32_t s_masks[] = { 0u, 1u, 2u, 4u, 7u, 8u, 15u };
		for (uint32_t di = 0; di < BASISU_ARRAY_SIZE(s_dims); di++)
		{
			const uint32_t w = s_dims[di][0], h = s_dims[di][1];
			const uint32_t dw = basisu::maximum<uint32_t>(1u, w >> 1), dh = basisu::maximum<uint32_t>(1u, h >> 1);
			const size_t n_dst = (size_t)dw * dh;
			basisu::vector<basist::color32> src((size_t)w * h);
			for (size_t i = 0; i < src.size(); i++)
				src[i].set(next8(), next8(), next8(), next8());

			for (uint32_t mask : s_masks)
			{
				const size_t v = ((size_t)w + basist::imgxc::cMipCR4PadTexels) * 4u;
				basisu::vector<int16_t> v16(mask ? 0u : v);
				basisu::vector<int32_t> v32(mask ? v : 0u);
				basisu::vector<uint16_t> ring(mask ? (size_t)w * 16u : 0u);

				basisu::vector<basist::color32> dst_sc(kGuard + n_dst + kGuard, kColorSentinel);
				transcoder_internal_reset_mip_simd_calls();
				transcoder_internal_set_simd(false);
				basist::imgxc::mip_downsample_cr4(src.data(), w, h, dst_sc.data() + kGuard, mask, v16.data(), v32.data(), ring.data());
				if (transcoder_internal_mip_simd_total_calls() != 0)
				{
					snprintf(msg_buf, sizeof(msg_buf), "mip_downsample_cr4 %ux%u mask=%u SIMD OFF / scalar fired mip SIMD hook %llu times (expected 0)",
						w, h, mask, (unsigned long long)transcoder_internal_mip_simd_total_calls());
					err_msg = msg_buf;
					return false;
				}
				for (size_t g = 0; g < kGuard; g++)
				{
					if (!color32_eq(dst_sc[g], kColorSentinel) || !color32_eq(dst_sc[kGuard + n_dst + g], kColorSentinel))
					{
						snprintf(msg_buf, sizeof(msg_buf), "mip_downsample_cr4 %ux%u mask=%u scalar clobbered guard texels", w, h, mask);
						err_msg = msg_buf;
						return false;
					}
				}

				basisu::vector<basist::color32> ip_sc(src);
				transcoder_internal_reset_mip_simd_calls();
				transcoder_internal_set_simd(false);
				basist::imgxc::mip_downsample_cr4(ip_sc.data(), w, h, ip_sc.data(), mask, v16.data(), v32.data(), ring.data());
				if (transcoder_internal_mip_simd_total_calls() != 0)
				{
					snprintf(msg_buf, sizeof(msg_buf), "mip_downsample_cr4 %ux%u mask=%u scalar in-place fired mip SIMD hook", w, h, mask);
					err_msg = msg_buf;
					return false;
				}
				for (size_t i = 0; i < n_dst; i++)
				{
					if (!color32_eq(ip_sc[i], dst_sc[kGuard + i]))
					{
						snprintf(msg_buf, sizeof(msg_buf), "mip_downsample_cr4 %ux%u mask=%u scalar in-place mismatch at texel %zu", w, h, mask, i);
						err_msg = msg_buf;
						return false;
					}
				}

				if (simd_active)
				{
					basisu::vector<basist::color32> dst_si(kGuard + n_dst + kGuard, kColorSentinel);
					transcoder_internal_reset_mip_simd_calls();
					transcoder_internal_set_simd(true);
					basist::imgxc::mip_downsample_cr4(src.data(), w, h, dst_si.data() + kGuard, mask, v16.data(), v32.data(), ring.data());

					const uint64_t h_box = transcoder_internal_mip_simd_calls(basist::cMipSimd_Box2x2x4);
					const uint64_t h_v8  = transcoder_internal_mip_simd_calls(basist::cMipSimd_CR4Vert8);
					const uint64_t h_h8  = transcoder_internal_mip_simd_calls(basist::cMipSimd_CR4Horiz8);
					const uint64_t h_v16 = transcoder_internal_mip_simd_calls(basist::cMipSimd_CR4Vert16);
					const uint64_t h_h16 = transcoder_internal_mip_simd_calls(basist::cMipSimd_CR4Horiz16);
					if (h_box != 0)
					{
						snprintf(msg_buf, sizeof(msg_buf), "mip_downsample_cr4 %ux%u mask=%u unexpectedly fired Box2x2x4 hook", w, h, mask);
						err_msg = msg_buf;
						return false;
					}
					if (mask == 0u)
					{
						if ((h_v8 == 0) || (h_h8 == 0) || (h_v16 != 0) || (h_h16 != 0))
						{
							snprintf(msg_buf, sizeof(msg_buf), "mip_downsample_cr4 %ux%u mask=0 hook mismatch (v8=%llu h8=%llu v16=%llu h16=%llu)",
								w, h, (unsigned long long)h_v8, (unsigned long long)h_h8, (unsigned long long)h_v16, (unsigned long long)h_h16);
							err_msg = msg_buf;
							return false;
						}
					}
					else
					{
						if ((h_v16 == 0) || (h_h16 == 0) || (h_v8 != 0) || (h_h8 != 0))
						{
							snprintf(msg_buf, sizeof(msg_buf), "mip_downsample_cr4 %ux%u mask=%u hook mismatch (v8=%llu h8=%llu v16=%llu h16=%llu)",
								w, h, mask, (unsigned long long)h_v8, (unsigned long long)h_h8, (unsigned long long)h_v16, (unsigned long long)h_h16);
							err_msg = msg_buf;
							return false;
						}
					}
					for (size_t g = 0; g < kGuard; g++)
					{
						if (!color32_eq(dst_si[g], kColorSentinel) || !color32_eq(dst_si[kGuard + n_dst + g], kColorSentinel))
						{
							snprintf(msg_buf, sizeof(msg_buf), "mip_downsample_cr4 %ux%u mask=%u SIMD ON clobbered guard texels", w, h, mask);
							err_msg = msg_buf;
							return false;
						}
					}
					for (size_t i = 0; i < n_dst; i++)
					{
						if (!color32_eq(dst_sc[kGuard + i], dst_si[kGuard + i]))
						{
							snprintf(msg_buf, sizeof(msg_buf), "mip_downsample_cr4 %ux%u mask=%u out-of-place mismatch at texel %zu", w, h, mask, i);
							err_msg = msg_buf;
							return false;
						}
					}

					basisu::vector<basist::color32> ip_si(src);
					transcoder_internal_reset_mip_simd_calls();
					transcoder_internal_set_simd(true);
					basist::imgxc::mip_downsample_cr4(ip_si.data(), w, h, ip_si.data(), mask, v16.data(), v32.data(), ring.data());
					for (size_t i = 0; i < n_dst; i++)
					{
						if (!color32_eq(ip_si[i], dst_sc[kGuard + i]))
						{
							snprintf(msg_buf, sizeof(msg_buf), "mip_downsample_cr4 %ux%u mask=%u in-place SIMD mismatch at texel %zu", w, h, mask, i);
							err_msg = msg_buf;
							return false;
						}
					}
				}
			}
		}

		return true;
#else
		(void)num_rand;
		err_msg = "BASISD_SUPPORT_IMAGE_INPUT disabled";
		return false;
#endif
	}
}

namespace at
{
	// hdrimage/misuse (at_hdrimage.cpp) & misuse/uninit_bc_astc_guards (at_checks.cpp):
	// sets the "basisu_transcoder_init() was called" flag and returns its previous value.
	bool hdrimage_internal_set_initialized(bool on)
	{
		const bool prev = basist::g_transcoder_initialized;
		basist::g_transcoder_initialized = on;
		return prev;
	}

	// simd/popcount (at_checks.cpp): validates popcount16/32/64, *_swar, and *_hw in both
	// simulated pre-init (g_transcoder_has_popcnt=false) and active (post-init) states.
	bool popcount_internal_check(std::string& err_msg)
	{
		struct popcnt_restore_guard
		{
			bool m_prev;
			popcnt_restore_guard() : m_prev(basist::g_transcoder_has_popcnt) { }
			~popcnt_restore_guard() { basist::g_transcoder_has_popcnt = m_prev; }
		} guard;

		auto ref_pop32 = [](uint32_t x) -> uint32_t
		{
			uint32_t c = 0;
			for (; x != 0; x &= (x - 1u))
				c++;
			return c;
		};
		auto ref_pop64 = [](uint64_t x) -> uint32_t
		{
			uint32_t c = 0;
			for (; x != 0; x &= (x - 1u))
				c++;
			return c;
		};
		auto splitmix64 = [](uint64_t& state) -> uint64_t
		{
			uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
			z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
			z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
			return z ^ (z >> 31);
		};

		char buf[256];

#if BASISD_TRANSCODER_X86_CPUID
		{
			uint32_t regs[4] = { 0, 0, 0, 0 };
			basist::transcoder_cpuid(0, regs);
			bool cpuid_popcnt = false;
			if (regs[0] >= 1U)
			{
				basist::transcoder_cpuid(1, regs);
				cpuid_popcnt = (regs[2] & (1U << 23)) != 0;
			}
			if (guard.m_prev != cpuid_popcnt)
			{
				snprintf(buf, sizeof(buf), "g_transcoder_has_popcnt=%d != fresh CPUID leaf 1 ECX bit 23 (%d)", (int)guard.m_prev, (int)cpuid_popcnt);
				err_msg = buf;
				return false;
			}
		}
#endif

#if BASISD_TRANSCODER_SIMD
		{
			// POPCNT is scalar and bit-identical to SWAR: disabling transcoder SIMD must not alter has_hw_popcnt().
			const bool hw_before = basist::has_hw_popcnt();
			struct simd_restore_guard
			{
				bool m_prev;
				simd_restore_guard() : m_prev(basist::g_transcoder_use_simd) { }
				~simd_restore_guard() { basist::g_transcoder_use_simd = m_prev; }
			} simd_guard;
			basist::g_transcoder_use_simd = false;
			const bool hw_with_simd_off = basist::has_hw_popcnt();
			if (hw_with_simd_off != hw_before)
			{
				snprintf(buf, sizeof(buf), "has_hw_popcnt() changed from %d to %d when g_transcoder_use_simd=false", (int)hw_before, (int)hw_with_simd_off);
				err_msg = buf;
				return false;
			}
		}
#endif

		for (int pass = 0; pass < 2; pass++)
		{
			// pass 0: simulated pre-init (g_transcoder_has_popcnt == false); pass 1: active post-init state
			basist::g_transcoder_has_popcnt = (pass == 0) ? false : guard.m_prev;
			const bool hw = basist::has_hw_popcnt();

#if BASISD_POPCNT_MODE == 2
			if (!hw)
			{
				snprintf(buf, sizeof(buf), "pass %d: has_hw_popcnt()=false under BASISD_POPCNT_MODE==2", pass);
				err_msg = buf;
				return false;
			}
#elif BASISD_POPCNT_MODE == 1
			if (hw != basist::g_transcoder_has_popcnt)
			{
				snprintf(buf, sizeof(buf), "pass %d: has_hw_popcnt()=%d != g_transcoder_has_popcnt=%d", pass, (int)hw, (int)basist::g_transcoder_has_popcnt);
				err_msg = buf;
				return false;
			}
#else
			if (hw)
			{
				snprintf(buf, sizeof(buf), "pass %d: has_hw_popcnt()=true under BASISD_POPCNT_MODE==0", pass);
				err_msg = buf;
				return false;
			}
#endif

			// 1. Exhaustive 16-bit check: all 65,536 values + garbage upper 16 bits.
			static const uint32_t s_hi_masks[3] = { 0x00000000u, 0xABCD0000u, 0xFFFF0000u };
			for (uint32_t v = 0; v < 65536u; v++)
			{
				const uint32_t expected = ref_pop32(v);
				for (uint32_t m = 0; m < 3u; m++)
				{
					const uint32_t x = s_hi_masks[m] | v;
					const uint32_t got_swar = basist::popcount16_swar(x);
					const uint32_t got = basist::popcount16(x);
					if ((got_swar != expected) || (got != expected))
					{
						snprintf(buf, sizeof(buf), "pass %d: popcount16(0x%08X) swar=%u main=%u expected=%u", pass, x, got_swar, got, expected);
						err_msg = buf;
						return false;
					}
					if (hw)
					{
						const uint32_t got_hw = basist::popcount16_hw(x);
						if (got_hw != expected)
						{
							snprintf(buf, sizeof(buf), "pass %d: popcount16_hw(0x%08X)=%u expected=%u", pass, x, got_hw, expected);
							err_msg = buf;
							return false;
						}
					}
				}
			}

			// 2. 32-bit check: edge patterns, all single/inverted bits, and 4,096 deterministic PRNG values.
			auto check32 = [&](uint32_t x) -> bool
			{
				const uint32_t expected = ref_pop32(x);
				const uint32_t got_swar = basist::popcount32_swar(x);
				const uint32_t got = basist::popcount32(x);
				if ((got_swar != expected) || (got != expected))
				{
					snprintf(buf, sizeof(buf), "pass %d: popcount32(0x%08X) swar=%u main=%u expected=%u", pass, x, got_swar, got, expected);
					err_msg = buf;
					return false;
				}
				if (hw)
				{
					const uint32_t got_hw = basist::popcount32_hw(x);
					if (got_hw != expected)
					{
						snprintf(buf, sizeof(buf), "pass %d: popcount32_hw(0x%08X)=%u expected=%u", pass, x, got_hw, expected);
						err_msg = buf;
						return false;
					}
				}
				return true;
			};

			static const uint32_t s_edges32[] = {
				0u, UINT32_MAX, 0x55555555u, 0xAAAAAAAAu, 0x33333333u, 0xCCCCCCCCu,
				0x0F0F0F0Fu, 0xF0F0F0F0u, 0x00FF00FFu, 0xFF00FF00u, 0x0000FFFFu, 0xFFFF0000u,
				0x80000001u, 0x01010101u, 0x80808080u
			};
			for (uint32_t x : s_edges32)
				if (!check32(x)) return false;
			for (uint32_t b = 0; b < 32u; b++)
			{
				if (!check32(1u << b)) return false;
				if (!check32(~(1u << b))) return false;
			}
			uint64_t rng32 = 0x123456789ABCDEF0ULL;
			for (uint32_t i = 0; i < 4096u; i++)
			{
				if (!check32(static_cast<uint32_t>(splitmix64(rng32)))) return false;
			}

			// 3. 64-bit check: edge patterns, all single/inverted bits, and 4,096 deterministic PRNG values.
			auto check64 = [&](uint64_t x) -> bool
			{
				const uint32_t expected = ref_pop64(x);
				const uint32_t got_swar = basist::popcount64_swar(x);
				const uint32_t got = basist::popcount64(x);
				if ((got_swar != expected) || (got != expected))
				{
					snprintf(buf, sizeof(buf), "pass %d: popcount64(0x%016" PRIX64 ") swar=%u main=%u expected=%u", pass, x, got_swar, got, expected);
					err_msg = buf;
					return false;
				}
				if (hw)
				{
					const uint32_t got_hw = basist::popcount64_hw(x);
					if (got_hw != expected)
					{
						snprintf(buf, sizeof(buf), "pass %d: popcount64_hw(0x%016" PRIX64 ")=%u expected=%u", pass, x, got_hw, expected);
						err_msg = buf;
						return false;
					}
				}
				return true;
			};

			static const uint64_t s_edges64[] = {
				0ULL, UINT64_MAX, 0x5555555555555555ULL, 0xAAAAAAAAAAAAAAAAULL,
				0x3333333333333333ULL, 0xCCCCCCCCCCCCCCCCULL, 0x0F0F0F0F0F0F0F0FULL, 0xF0F0F0F0F0F0F0F0ULL,
				0x00FF00FF00FF00FFULL, 0xFF00FF00FF00FF00ULL, 0x0000FFFF0000FFFFULL, 0xFFFF0000FFFF0000ULL,
				0x00000000FFFFFFFFULL, 0xFFFFFFFF00000000ULL, 0x8000000000000001ULL,
				0x0101010101010101ULL, 0x8080808080808080ULL
			};
			for (uint64_t x : s_edges64)
				if (!check64(x)) return false;
			for (uint32_t b = 0; b < 64u; b++)
			{
				if (!check64(1ULL << b)) return false;
				if (!check64(~(1ULL << b))) return false;
			}
			uint64_t rng64 = 0xFEDCBA9876543210ULL;
			for (uint32_t i = 0; i < 4096u; i++)
			{
				if (!check64(splitmix64(rng64))) return false;
			}

			// 4. Shared hot-loop dispatcher with_popcount_ops() check across 16/32/64-bit widths (both return-value and void forms).
			const bool ops_ok = basist::with_popcount_ops([&](auto pop) -> bool
			{
				for (uint32_t v = 0; v < 65536u; v += 257u)
				{
					const uint32_t x16 = 0xABCD0000u | v;
					if (pop.pop16(x16) != ref_pop32(v))
						return false;
				}
				uint64_t r = 0xCAFEBABE12345678ULL;
				for (uint32_t i = 0; i < 256u; i++)
				{
					const uint64_t v64 = splitmix64(r);
					const uint32_t v32 = static_cast<uint32_t>(v64);
					if (pop.pop32(v32) != ref_pop32(v32))
						return false;
					if (pop.pop64(v64) != ref_pop64(v64))
						return false;
				}
				return true;
			});
			bool void_ops_ok = true;
			uint32_t void_ops_iters = 0;
			basist::with_popcount_ops([&](auto pop) -> void
			{
				for (uint32_t v = 0; v < 65536u; v += 513u)
				{
					const uint32_t x16 = 0xFACE0000u | v;
					if (pop.pop16(x16) != ref_pop32(v))
						void_ops_ok = false;
					void_ops_iters++;
				}
				uint64_t r = 0x12345678CAFEBABEULL;
				for (uint32_t i = 0; i < 128u; i++)
				{
					const uint64_t v64 = splitmix64(r);
					const uint32_t v32 = static_cast<uint32_t>(v64);
					if ((pop.pop32(v32) != ref_pop32(v32)) || (pop.pop64(v64) != ref_pop64(v64)))
						void_ops_ok = false;
					void_ops_iters++;
				}
			});
			if (!ops_ok || !void_ops_ok || (void_ops_iters == 0u))
			{
				snprintf(buf, sizeof(buf), "pass %d: with_popcount_ops() mismatch (ret=%d void=%d iters=%u)", pass, (int)ops_ok, (int)void_ops_ok, void_ops_iters);
				err_msg = buf;
				return false;
			}
		}

		return true;
	}

	// Returns the expected basist::deblock_simd_backend enum value when SIMD is enabled on this build & CPU.
	uint32_t deblock_internal_expected_backend()
	{
#if BASISD_SUPPORT_XUASTC && !BASISD_IS_BIG_ENDIAN
		if (!basist::basisu_transcoder_is_simd_available())
			return (uint32_t)basist::cDeblockScalar;
#if BASISD_TRANSCODER_WASM_SIMD
		return (uint32_t)basist::cDeblockWasmSIMD;
#elif BASISD_TRANSCODER_SSE41
		return (uint32_t)basist::cDeblockSSE41;
#elif BASISD_TRANSCODER_NEON
		return (uint32_t)basist::cDeblockNEON;
#else
		return (uint32_t)basist::cDeblockScalar;
#endif
#else
		return (uint32_t)basist::cDeblockScalar;
#endif
	}

	// simd/deblock_exact (at_checks.cpp): directly exercises deblock_horiz_seam_row_simd(), deblock_vert_seams_row_simd(),
	// deblock_band_outofplace_simd(), and deblock_band_inplace_simd() with tight 0xA5 guard bands before & after every
	// destination and scratch buffer across unaligned offsets 0..15, verifying zero OOB writes and bit-exact match vs scalar.
	bool deblock_internal_guard_check(bool full_mode, std::string& err_msg)
	{
#if BASISD_SUPPORT_XUASTC && BASISD_TRANSCODER_SIMD && !BASISD_IS_BIG_ENDIAN
		if (!basist::basisu_transcoder_is_simd_available())
			return true;

		char buf[512];
		auto splitmix64 = [](uint64_t& state) -> uint64_t {
			uint64_t z = (state += 0x9E3779B97F4A7C15ULL);
			z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
			z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
			return z ^ (z >> 31);
		};
		uint64_t rng = 0xDEB10C90A4D0001ULL;

		const size_t kGuard = 32u;
		auto check_guards = [&](const basisu::vector<uint8_t>& v, size_t start_ofs, size_t payload_bytes) -> bool
		{
			for (size_t i = 0; i < start_ofs; i++)
				if (v[i] != 0xA5u) return false;
			for (size_t i = start_ofs + payload_bytes; i < v.size(); i++)
				if (v[i] != 0xA5u) return false;
			return true;
		};

		// 1. Exhaustive rounding-domain check through actual SIMD row kernels:
		// Cover every 3-tap sum [0..765] (horizontal & vertical seams) and every 5-tap sum [0..1530] (corners).
		{
			// 3-tap: H=4, fbh=3 -> row y=2 is a horizontal seam (ly==fbh-1) with distinct rowU=row1, rowC=row2, rowD=row3.
			// Use fbw=768 so x=1..766 are all pure 3-tap horizontal-seam pixels (covering every sum 0..765).
			const uint32_t W = 770u;
			const uint32_t fbw = 768u;
			basisu::vector2D<basist::color32> src_img(W, 4u);
			for (uint32_t x = 0; x < W; x++)
			{
				const uint32_t s3 = (x >= 1u && x <= 766u) ? (x - 1u) : ((x * 137u) % 766u);
				const uint8_t a = (uint8_t)(s3 / 3u);
				const uint8_t b = (uint8_t)((s3 - a) / 2u);
				const uint8_t c = (uint8_t)(s3 - a - b);
				const uint8_t s_hi = (uint8_t)((x & 1u) ? 255u : 0u);
				const uint8_t s_lo = (uint8_t)(x & 255u);
				const uint8_t s_inv = (uint8_t)(255u - s_lo);
				src_img(x, 0).set(c, s_lo, s_hi, (uint8_t)((x * 5u) & 255u));
				src_img(x, 1).set(a, s_lo, s_hi, (uint8_t)((x * 7u) & 255u));
				src_img(x, 2).set(b, s_inv, s_lo, (uint8_t)((x * 13u + 1u) & 255u));
				src_img(x, 3).set(c, s_hi, s_inv, (uint8_t)((x * 29u + 3u) & 255u));
			}
			basisu::vector2D<basist::color32> ref_img;
			if (!basist::xuastc_deblock_filter_scalar(fbw, 3u, src_img, ref_img))
			{
				err_msg = "deblock guard check: scalar ref OOM";
				return false;
			}
			const size_t row_bytes = (size_t)W * 4u;
			basisu::vector<uint8_t> dst_row(kGuard + 15u + row_bytes + kGuard, 0xA5u);
			const size_t ofs = kGuard + 7u;
			const uint8_t* pSrc = reinterpret_cast<const uint8_t*>(src_img.get_ptr());
			basist::deblock_horiz_seam_row_simd(pSrc + row_bytes, pSrc + 2u * row_bytes, pSrc + 3u * row_bytes, dst_row.data() + ofs, W, fbw);
			if (!check_guards(dst_row, ofs, row_bytes))
			{
				err_msg = "deblock_horiz_seam_row_simd: rounding-domain check overwrote guard bytes";
				return false;
			}
			if (memcmp(dst_row.data() + ofs, reinterpret_cast<const uint8_t*>(ref_img.get_ptr()) + 2u * row_bytes, row_bytes) != 0)
			{
				err_msg = "deblock_horiz_seam_row_simd: rounding-domain mismatch vs scalar";
				return false;
			}

			// Also check deblock_vert_seams_row_simd (both OOP and IP) with guard bytes & unaligned offset.
			memcpy(dst_row.data() + ofs, pSrc + row_bytes, row_bytes);
			basist::deblock_vert_seams_row_simd(pSrc + row_bytes, dst_row.data() + ofs, W, 4u);
			basisu::vector2D<basist::color32> ref_v;
			if (!basist::xuastc_deblock_filter_scalar(4u, 3u, src_img, ref_v))
			{
				err_msg = "deblock vert guard check: scalar ref OOM";
				return false;
			}
			if (!check_guards(dst_row, ofs, row_bytes) ||
				(memcmp(dst_row.data() + ofs, reinterpret_cast<const uint8_t*>(ref_v.get_ptr()) + row_bytes, row_bytes) != 0))
			{
				err_msg = "deblock_vert_seams_row_simd (OOP): guard or pixel mismatch vs scalar";
				return false;
			}
			memcpy(dst_row.data() + ofs, pSrc + row_bytes, row_bytes);
			basist::deblock_vert_seams_row_simd(dst_row.data() + ofs, dst_row.data() + ofs, W, 4u);
			if (!check_guards(dst_row, ofs, row_bytes) ||
				(memcmp(dst_row.data() + ofs, reinterpret_cast<const uint8_t*>(ref_v.get_ptr()) + row_bytes, row_bytes) != 0))
			{
				err_msg = "deblock_vert_seams_row_simd (IP): guard or pixel mismatch vs scalar";
				return false;
			}

			// Verify every 5-tap corner sum S in [0..1530] via deblock_horiz_seam_row_simd at seam x_seam = 4
			// on row y=2 of a 8x4 image with fbw=4, fbh=3 (distinct rowU=1, rowC=2, rowD=3).
			basisu::vector2D<basist::color32> c4(8u, 4u);
			basisu::vector2D<basist::color32> cref;
			basisu::vector<uint8_t> cdst(kGuard + 8u * 4u + kGuard, 0xA5u);
			for (uint32_t s5 = 0; s5 <= 1530u; s5++)
			{
				uint32_t rem = s5;
				uint32_t hc32 = rem / 6u;
				if (rem - 2u * hc32 > 1020u)
					hc32++;
				const uint8_t hc = (uint8_t)hc32;
				rem -= 2u * hc32;
				const uint8_t hl = (uint8_t)basisu::minimum<uint32_t>(rem, 255u); rem -= hl;
				const uint8_t hr = (uint8_t)basisu::minimum<uint32_t>(rem, 255u); rem -= hr;
				const uint8_t vu = (uint8_t)basisu::minimum<uint32_t>(rem, 255u); rem -= vu;
				const uint8_t vd = (uint8_t)rem;
				if (((uint32_t)hl + 2u * (uint32_t)hc + (uint32_t)hr + (uint32_t)vu + (uint32_t)vd) != s5)
				{
					snprintf(buf, sizeof(buf), "deblock 5-tap corner test construction mismatch at sum=%u (hl=%u hc=%u hr=%u vu=%u vd=%u)",
						s5, (uint32_t)hl, (uint32_t)hc, (uint32_t)hr, (uint32_t)vu, (uint32_t)vd);
					err_msg = buf;
					return false;
				}

				memset(c4.get_ptr(), 0, (size_t)8u * 4u * 4u);
				// At (x=4, y=2): hl=(3,2), hc=(4,2), hr=(5,2), vu=(4,1), vd=(4,3)
				c4(3u, 2u).set(hl, hl, hl, hl);
				c4(4u, 2u).set(hc, hc, hc, hc);
				c4(5u, 2u).set(hr, hr, hr, hr);
				c4(4u, 1u).set(vu, vu, vu, vu);
				c4(4u, 3u).set(vd, vd, vd, vd);

				if (!basist::xuastc_deblock_filter_scalar(4u, 3u, c4, cref))
				{
					err_msg = "deblock corner rounding check: scalar ref OOM";
					return false;
				}
				const uint8_t* pC4 = reinterpret_cast<const uint8_t*>(c4.get_ptr());
				basist::deblock_horiz_seam_row_simd(pC4 + 1u * 32u, pC4 + 2u * 32u, pC4 + 3u * 32u, cdst.data() + kGuard, 8u, 4u);
				if (!check_guards(cdst, kGuard, 32u) ||
					(memcmp(cdst.data() + kGuard, reinterpret_cast<const uint8_t*>(cref.get_ptr()) + 2u * 32u, 32u) != 0))
				{
					snprintf(buf, sizeof(buf), "deblock 5-tap corner rounding mismatch at sum=%u (hl=%u hc=%u hr=%u vu=%u vd=%u)",
						s5, (uint32_t)hl, (uint32_t)hc, (uint32_t)hr, (uint32_t)vu, (uint32_t)vd);
					err_msg = buf;
					return false;
				}
			}
		}

		// 2. Band OOP + Band IP guard-byte and unaligned-offset sweep across widths & block sizes.
		static const uint32_t s_widths_quick[] = { 1u, 2u, 3u, 4u, 5u, 7u, 8u, 9u, 15u, 16u, 17u, 31u, 32u, 33u, 63u, 64u, 65u, 511u, 512u, 513u };
		static const uint32_t s_fbws[] = { 3u, 4u, 5u, 6u, 8u, 10u, 12u, 13u, 16u };
		basisu::vector<uint32_t> widths;
		if (full_mode)
		{
			for (uint32_t w = 1u; w <= 48u; w++) widths.push_back(w);
			widths.push_back(63u); widths.push_back(64u); widths.push_back(65u);
			widths.push_back(511u); widths.push_back(512u); widths.push_back(513u);
		}
		else
		{
			for (uint32_t w : s_widths_quick) widths.push_back(w);
		}

		uint32_t case_idx = 0u;
		for (uint32_t W : widths)
		{
			for (uint32_t fbw : s_fbws)
			{
				const uint32_t fbh = (fbw == 5u) ? 4u : ((fbw == 10u) ? 6u : fbw);
				const uint32_t H = (W >= 511u) ? (fbh * 2u + 1u) : ((case_idx % 3u == 0u) ? 1u : ((case_idx % 3u == 1u) ? (fbh + 1u) : (fbh * 2u + 2u)));
				const size_t align_ofs = (size_t)(case_idx & 15u);
				case_idx++;

				basisu::vector2D<basist::color32> src_img(W, H);
				uint8_t* pS = reinterpret_cast<uint8_t*>(src_img.get_ptr());
				const size_t img_bytes = (size_t)W * (size_t)H * 4u;
				for (size_t i = 0; i < img_bytes; i++)
					pS[i] = (uint8_t)(splitmix64(rng) & 255u);

				basisu::vector2D<basist::color32> ref_img;
				if (!basist::xuastc_deblock_filter_scalar(fbw, fbh, src_img, ref_img))
				{
					err_msg = "deblock guard check: scalar ref OOM";
					return false;
				}
				const uint8_t* pRef = reinterpret_cast<const uint8_t*>(ref_img.get_ptr());
				const uint32_t num_blocks_y = (H + fbh - 1u) / fbh;

				// Guarded unaligned OOP band buffer (no trailing guard on read-only src_pad so ASan traps any trailing over-read)
				basisu::vector<uint8_t> src_pad(kGuard + align_ofs + img_bytes, 0x5Au);
				memcpy(src_pad.data() + kGuard + align_ofs, pS, img_bytes);
				basisu::vector<uint8_t> dst_oop(kGuard + align_ofs + img_bytes + kGuard, 0xA5u);
				basist::deblock_band_outofplace_simd(fbw, fbh, src_pad.data() + kGuard + align_ofs, dst_oop.data() + kGuard + align_ofs, W, H, 0u, num_blocks_y);
				if (!check_guards(dst_oop, kGuard + align_ofs, img_bytes))
				{
					snprintf(buf, sizeof(buf), "deblock_band_outofplace_simd: guard byte overwritten (W=%u H=%u fbw=%u fbh=%u ofs=%zu)", W, H, fbw, fbh, align_ofs);
					err_msg = buf;
					return false;
				}
				if (memcmp(dst_oop.data() + kGuard + align_ofs, pRef, img_bytes) != 0)
				{
					snprintf(buf, sizeof(buf), "deblock_band_outofplace_simd: pixel mismatch vs scalar (W=%u H=%u fbw=%u fbh=%u ofs=%zu)", W, H, fbw, fbh, align_ofs);
					err_msg = buf;
					return false;
				}

				// Guarded unaligned IP band buffer + guarded tmp0/tmp1 scratch buffers
				const size_t row_bytes = (size_t)W * 4u;
				basisu::vector<uint8_t> dst_ip(kGuard + align_ofs + img_bytes + kGuard, 0xA5u);
				memcpy(dst_ip.data() + kGuard + align_ofs, pS, img_bytes);
				basisu::vector<uint8_t> tmp0(kGuard + align_ofs + row_bytes + kGuard, 0xA5u);
				basisu::vector<uint8_t> tmp1(kGuard + align_ofs + row_bytes + kGuard, 0xA5u);
				basist::deblock_band_inplace_simd(
					fbw, fbh,
					dst_ip.data() + kGuard + align_ofs, W, H,
					0u, num_blocks_y,
					dst_ip.data() + kGuard + align_ofs, nullptr,
					tmp0.data() + kGuard + align_ofs,
					tmp1.data() + kGuard + align_ofs);
				if (!check_guards(dst_ip, kGuard + align_ofs, img_bytes) ||
					!check_guards(tmp0, kGuard + align_ofs, row_bytes) ||
					!check_guards(tmp1, kGuard + align_ofs, row_bytes))
				{
					snprintf(buf, sizeof(buf), "deblock_band_inplace_simd: guard byte overwritten (W=%u H=%u fbw=%u fbh=%u ofs=%zu)", W, H, fbw, fbh, align_ofs);
					err_msg = buf;
					return false;
				}
				if (memcmp(dst_ip.data() + kGuard + align_ofs, pRef, img_bytes) != 0)
				{
					snprintf(buf, sizeof(buf), "deblock_band_inplace_simd: pixel mismatch vs scalar (W=%u H=%u fbw=%u fbh=%u ofs=%zu)", W, H, fbw, fbh, align_ofs);
					err_msg = buf;
					return false;
				}
			}
		}

		// 3. Multi-band by_begin > 0 check with separate guard-banded pTopHalo and pBotHalo buffers:
		// Poison all rows outside [by_begin, by_end) to 0x3C to prove the band only reads its own rows +
		// pTopHalo/pBotHalo and only writes [y_band_start, y_band_end) with zero OOB/guard overwrites.
		{
			static const uint32_t s_mb_widths[] = { 1u, 4u, 15u, 16u, 17u, 33u, 511u, 512u, 513u };
			static const uint32_t s_mb_blocks[][2] = { {3u, 3u}, {4u, 4u}, {5u, 4u}, {8u, 6u}, {12u, 12u} };
			uint32_t mb_idx = 0u;
			for (uint32_t W : s_mb_widths)
			{
				for (size_t bi = 0; bi < (sizeof(s_mb_blocks) / sizeof(s_mb_blocks[0])); bi++)
				{
					const uint32_t fbw = s_mb_blocks[bi][0];
					const uint32_t fbh = s_mb_blocks[bi][1];
					const uint32_t H = fbh * 3u + ((mb_idx & 1u) ? 1u : 0u);
					const size_t align_ofs = (size_t)(mb_idx & 15u);
					mb_idx++;

					basisu::vector2D<basist::color32> src_img(W, H);
					uint8_t* pS = reinterpret_cast<uint8_t*>(src_img.get_ptr());
					const size_t row_bytes = (size_t)W * 4u;
					const size_t img_bytes = (size_t)H * row_bytes;
					for (size_t i = 0; i < img_bytes; i++)
						pS[i] = (uint8_t)(splitmix64(rng) & 255u);

					basisu::vector2D<basist::color32> ref_img;
					if (!basist::xuastc_deblock_filter_scalar(fbw, fbh, src_img, ref_img))
					{
						err_msg = "deblock multi-band halo check: scalar ref OOM";
						return false;
					}
					const uint8_t* pRef = reinterpret_cast<const uint8_t*>(ref_img.get_ptr());

					// Filter middle band [by_begin=1, by_end=2) -> rows [fbh, 2*fbh)
					const uint32_t by_begin = 1u;
					const uint32_t by_end = 2u;
					const uint32_t y_start = by_begin * fbh;
					const uint32_t y_end = by_end * fbh;

					basisu::vector<uint8_t> dst_ip(kGuard + align_ofs + img_bytes + kGuard, 0xA5u);
					memset(dst_ip.data() + kGuard + align_ofs, 0x3Cu, img_bytes);
					memcpy(dst_ip.data() + kGuard + align_ofs + (size_t)y_start * row_bytes,
						pS + (size_t)y_start * row_bytes,
						(size_t)(y_end - y_start) * row_bytes);

					// No trailing guard on read-only halo buffers so ASan traps any trailing over-read even at unaligned offsets 0..15.
					basisu::vector<uint8_t> top_halo(kGuard + align_ofs + row_bytes, 0xA5u);
					basisu::vector<uint8_t> bot_halo(kGuard + align_ofs + row_bytes, 0xA5u);
					memcpy(top_halo.data() + kGuard + align_ofs, pS + (size_t)(y_start - 1u) * row_bytes, row_bytes);
					memcpy(bot_halo.data() + kGuard + align_ofs, pS + (size_t)y_end * row_bytes, row_bytes);

					basisu::vector<uint8_t> tmp0(kGuard + align_ofs + row_bytes + kGuard, 0xA5u);
					basisu::vector<uint8_t> tmp1(kGuard + align_ofs + row_bytes + kGuard, 0xA5u);

					basist::deblock_band_inplace_simd(
						fbw, fbh,
						dst_ip.data() + kGuard + align_ofs, W, H,
						by_begin, by_end,
						top_halo.data() + kGuard + align_ofs,
						bot_halo.data() + kGuard + align_ofs,
						tmp0.data() + kGuard + align_ofs,
						tmp1.data() + kGuard + align_ofs);

					if (!check_guards(dst_ip, kGuard + align_ofs, img_bytes) ||
						!check_guards(top_halo, kGuard + align_ofs, row_bytes) ||
						!check_guards(bot_halo, kGuard + align_ofs, row_bytes) ||
						!check_guards(tmp0, kGuard + align_ofs, row_bytes) ||
						!check_guards(tmp1, kGuard + align_ofs, row_bytes))
					{
						snprintf(buf, sizeof(buf), "deblock multi-band halo check: guard byte overwritten (W=%u H=%u blk=%ux%u ofs=%zu)", W, H, fbw, fbh, align_ofs);
						err_msg = buf;
						return false;
					}

					// Verify rows outside [y_start, y_end) remain poisoned 0x3C (no cross-band writes)
					const uint8_t* pOut = dst_ip.data() + kGuard + align_ofs;
					for (size_t i = 0; i < (size_t)y_start * row_bytes; i++)
					{
						if (pOut[i] != 0x3Cu)
						{
							snprintf(buf, sizeof(buf), "deblock multi-band halo check: wrote before band start (W=%u H=%u blk=%ux%u)", W, H, fbw, fbh);
							err_msg = buf;
							return false;
						}
					}
					for (size_t i = (size_t)y_end * row_bytes; i < img_bytes; i++)
					{
						if (pOut[i] != 0x3Cu)
						{
							snprintf(buf, sizeof(buf), "deblock multi-band halo check: wrote past band end (W=%u H=%u blk=%ux%u)", W, H, fbw, fbh);
							err_msg = buf;
							return false;
						}
					}

					// Verify band rows [y_start, y_end) match scalar reference bit-for-bit
					if (memcmp(pOut + (size_t)y_start * row_bytes, pRef + (size_t)y_start * row_bytes, (size_t)(y_end - y_start) * row_bytes) != 0)
					{
						snprintf(buf, sizeof(buf), "deblock multi-band halo check: pixel mismatch vs scalar (W=%u H=%u blk=%ux%u ofs=%zu)", W, H, fbw, fbh, align_ofs);
						err_msg = buf;
						return false;
					}
				}
			}
		}

		return true;
#else
		(void)full_mode;
		(void)err_msg;
		return true;
#endif
	}

#if BASISD_SUPPORT_XUASTC
#if defined(_MSC_VER)
#define AT_ETC1F_NOINLINE __declspec(noinline)
#elif defined(__GNUC__) || defined(__clang__)
#define AT_ETC1F_NOINLINE __attribute__((noinline))
#else
#define AT_ETC1F_NOINLINE
#endif

#if BASISD_TRANSCODER_SSE && !BASISD_IS_BIG_ENDIAN
	// Out-of-line SSE4.1 wrappers so MSVC cannot hoist SSE4.1 instructions above the runtime simd_avail check.
	static AT_ETC1F_NOINLINE uint32_t etc1f_oracle_eval_rgb_sse41(
		const basist::color_rgba sub_px[8], uint32_t flip, uint32_t sub,
		int br, int bg, int bb, uint32_t mod_tab, uint16_t& out_l, uint16_t& out_h)
	{
		alignas(16) int16_t rr[8], gg[8], bb_a[8], pp[8];
		for (uint32_t k = 0; k < 8u; k++)
		{
			rr[k] = (int16_t)sub_px[k].r;
			gg[k] = (int16_t)sub_px[k].g;
			bb_a[k] = (int16_t)sub_px[k].b;
			pp[k] = (int16_t)(2 * (int)sub_px[k].r + 3 * (int)sub_px[k].g + (int)sub_px[k].b);
		}
		return basist::etc1f::etc1f_eval_and_pack_subblock_rgb_8_sse41(
			_mm_load_si128(reinterpret_cast<const __m128i*>(rr)),
			_mm_load_si128(reinterpret_cast<const __m128i*>(gg)),
			_mm_load_si128(reinterpret_cast<const __m128i*>(bb_a)),
			_mm_load_si128(reinterpret_cast<const __m128i*>(pp)),
			flip, sub, br, bg, bb, mod_tab, out_l, out_h);
	}

	static AT_ETC1F_NOINLINE uint32_t etc1f_oracle_eval_gray_sse41(const uint8_t sub_y[8], int by8, uint32_t mod_tab)
	{
		alignas(16) int16_t y16[8];
		for (uint32_t k = 0; k < 8u; k++)
			y16[k] = (int16_t)sub_y[k];
		return basist::etc1f::etc1f_eval_subblock_gray_sse_sse41(
			_mm_load_si128(reinterpret_cast<const __m128i*>(y16)), by8, mod_tab);
	}

	static AT_ETC1F_NOINLINE void etc1f_oracle_corr_round_sse41(uint32_t kind, int R, int G, int B, int& qR, int& qG, int& qB)
	{
		switch (kind)
		{
		case 0u: basist::etc1f::etc1f_corr_round_555_sse41(R, G, B, qR, qG, qB); break;
		case 1u: basist::etc1f::etc1f_corr_round_444_sse41(R, G, B, qR, qG, qB); break;
		case 2u: basist::etc1f::etc1f_corr_round_555_luma_sse41(R, G, B, qR, qG, qB); break;
		default: basist::etc1f::etc1f_corr_round_444_luma_sse41(R, G, B, qR, qG, qB); break;
		}
	}
#elif BASISD_TRANSCODER_NEON && !BASISD_IS_BIG_ENDIAN
	static AT_ETC1F_NOINLINE uint32_t etc1f_oracle_eval_rgb_neon(
		const basist::color_rgba sub_px[8], uint32_t flip, uint32_t sub,
		int br, int bg, int bb, uint32_t mod_tab, uint16_t& out_l, uint16_t& out_h)
	{
		uint8_t rr[8], gg[8], bb_a[8];
		uint16_t pp[8];
		for (uint32_t k = 0; k < 8u; k++)
		{
			rr[k] = sub_px[k].r;
			gg[k] = sub_px[k].g;
			bb_a[k] = sub_px[k].b;
			pp[k] = (uint16_t)(2 * (int)sub_px[k].r + 3 * (int)sub_px[k].g + (int)sub_px[k].b);
		}
		return basist::etc1f::etc1f_eval_and_pack_subblock_rgb_8_neon(
			vld1_u8(rr), vld1_u8(gg), vld1_u8(bb_a), vld1q_u16(pp),
			flip, sub, br, bg, bb, mod_tab, out_l, out_h);
	}

	static AT_ETC1F_NOINLINE uint32_t etc1f_oracle_eval_gray_neon(const uint8_t sub_y[8], int by8, uint32_t mod_tab)
	{
		return basist::etc1f::etc1f_eval_subblock_gray_sse_neon(vld1_u8(sub_y), by8, mod_tab);
	}

	static AT_ETC1F_NOINLINE void etc1f_oracle_corr_round_neon(uint32_t kind, int R, int G, int B, int& qR, int& qG, int& qB)
	{
		switch (kind)
		{
		case 0u: basist::etc1f::etc1f_corr_round_555_neon(R, G, B, qR, qG, qB); break;
		case 1u: basist::etc1f::etc1f_corr_round_444_neon(R, G, B, qR, qG, qB); break;
		case 2u: basist::etc1f::etc1f_corr_round_555_luma_neon(R, G, B, qR, qG, qB); break;
		default: basist::etc1f::etc1f_corr_round_444_luma_neon(R, G, B, qR, qG, qB); break;
		}
	}
#endif
#undef AT_ETC1F_NOINLINE
#endif

	// Independent decoded-palette known-answer SSE & selector-packing oracle for etc1f::eval_and_pack_subblock_rgb()
	// and etc1f::eval_subblock_gray_sse() (and their active SIMD counterparts), catching any shared scalar+SIMD bug
	// across representative tables (incl. 0 & 7), saturated palettes, exact midpoint ties, and both flip/subblock layouts.
	bool etc1f_internal_verify_eval_oracle(std::string& err_msg)
	{
#if BASISD_SUPPORT_XUASTC
		static const int s_spec_inten[8][4] = {
			{ -8, -2, 2, 8 },
			{ -17, -5, 5, 17 },
			{ -29, -9, 9, 29 },
			{ -42, -13, 13, 42 },
			{ -60, -18, 18, 60 },
			{ -80, -24, 24, 80 },
			{ -106, -33, 33, 106 },
			{ -183, -47, 47, 183 }
		};
		static const uint32_t s_etc1_sel_to_mod[4] = { 2u, 3u, 1u, 0u }; // 0b00:+sm, 0b01:+lg, 0b10:-sm, 0b11:-lg
		using basist::color_rgba;
		auto clamp8 = [](int v) -> int { return (v < 0) ? 0 : ((v > 255) ? 255 : v); };
		auto proj231 = [](int r, int g, int b) -> uint32_t { return (uint32_t)(2 * r + 3 * g + b); };

		char buf[256];
		const bool simd_avail =
#if BASISD_TRANSCODER_SIMD
			basist::basisu_transcoder_is_simd_available();
#else
			false;
#endif
		(void)simd_avail;

		// 1. RGB eval_and_pack_subblock_rgb oracle across tables {0, 1, 3, 5, 7}, saturated & mid base colors,
		//    flip in {0, 1}, subblock in {0, 1}, exact midpoint ties, and known-answer exact-palette pixels.
		static const uint32_t s_rgb_tabs[] = { 0u, 1u, 3u, 5u, 7u };
		static const uint8_t s_rgb_bases[][3] = {
			{ 0u, 0u, 0u },       // dark saturation
			{ 17u, 0u, 255u },    // mixed dark/bright saturation
			{ 119u, 136u, 102u }, // mid-tone unsaturated
			{ 238u, 255u, 221u }, // bright saturation
			{ 255u, 255u, 255u }  // full white saturation
		};

		for (uint32_t ti = 0; ti < (uint32_t)(sizeof(s_rgb_tabs) / sizeof(s_rgb_tabs[0])); ti++)
		{
			const uint32_t mod_tab = s_rgb_tabs[ti];
			for (uint32_t bi = 0; bi < (uint32_t)(sizeof(s_rgb_bases) / sizeof(s_rgb_bases[0])); bi++)
			{
				const int br = s_rgb_bases[bi][0], bg = s_rgb_bases[bi][1], bb = s_rgb_bases[bi][2];
				int pal[4][3];
				uint32_t py[4];
				for (uint32_t p = 0; p < 4u; p++)
				{
					pal[p][0] = clamp8(br + s_spec_inten[mod_tab][p]);
					pal[p][1] = clamp8(bg + s_spec_inten[mod_tab][p]);
					pal[p][2] = clamp8(bb + s_spec_inten[mod_tab][p]);
					py[p] = proj231(pal[p][0], pal[p][1], pal[p][2]);
				}

				// Build 2 pixel patterns per (mod_tab, base):
				//   pat 0: exact palette entries (known-answer SSE == 0 when distinct, or exact tie-resolved SSE)
				//   pat 1: midpoint-tie + +/-1 bracket + saturated extremes (0, 255)
				for (uint32_t pat = 0; pat < 2u; pat++)
				{
					color_rgba px4x4[16];
					for (uint32_t i = 0; i < 16u; i++)
						px4x4[i].set(123u, 45u, 67u, 255u);

					for (uint32_t flip = 0; flip < 2u; flip++)
					{
						for (uint32_t sub = 0; sub < 2u; sub++)
						{
							// Populate the 8 pixels of (flip, sub) in row-major subblock order (rm = 0..7)
							color_rgba sub_rm[8];
							if (pat == 0u)
							{
								for (uint32_t k = 0; k < 8u; k++)
								{
									const uint32_t pi = k & 3u;
									sub_rm[k].set((uint8_t)pal[pi][0], (uint8_t)pal[pi][1], (uint8_t)pal[pi][2], 255u);
								}
							}
							else
							{
								// Place pixels right around the 3 midpoint boundaries (y01, y12, y23) plus 0 and 255 extremes.
								const int m01 = (int)((py[0] + py[1]) / 12u);
								const int m12 = (int)((py[1] + py[2]) / 12u);
								const int m23 = (int)((py[2] + py[3]) / 12u);
								// Try exact midpoint on green/blue steps so 2*proj hits exact py[i]+py[i+1] and +/-1.
								const int cands[8][3] = {
									{ clamp8(m01), clamp8(m01), clamp8(m01) },
									{ clamp8(m01), clamp8(m01), clamp8(m01 + 1) },
									{ clamp8(m12), clamp8(m12), clamp8(m12) },
									{ clamp8(m12), clamp8(m12), clamp8(m12 - 1) },
									{ clamp8(m23), clamp8(m23), clamp8(m23) },
									{ clamp8(m23), clamp8(m23), clamp8(m23 + 1) },
									{ 0, 0, 0 },
									{ 255, 255, 255 }
								};
								for (uint32_t k = 0; k < 8u; k++)
									sub_rm[k].set((uint8_t)cands[k][0], (uint8_t)cands[k][1], (uint8_t)cands[k][2], 255u);
								// Also force an exact integer midpoint tie when (py[1] + py[2]) is even (2*lp == py[1]+py[2]):
								const uint32_t t12 = py[1] + py[2];
								if ((t12 & 1u) == 0u)
								{
									const uint32_t target_p = t12 >> 1; // in [0..1530]
									const int q = (int)(target_p / 6u);
									const int rem = (int)(target_p % 6u);
									// Construct (r,g,b) with 2r+3g+b == target_p using small deltas from q
									int tr = q, tg = q, tb = q;
									if (rem == 1) tb += 1;
									else if (rem == 2) tr += 1;
									else if (rem == 3) tg += 1;
									else if (rem == 4) { tg += 1; tb += 1; }
									else if (rem == 5) { tr += 1; tg += 1; }
									if ((tr >= 0) && (tr <= 255) && (tg >= 0) && (tg <= 255) && (tb >= 0) && (tb <= 255) &&
										(proj231(tr, tg, tb) == target_p))
									{
										sub_rm[2].set((uint8_t)tr, (uint8_t)tg, (uint8_t)tb, 255u);
										if (tb > 0)
											sub_rm[3].set((uint8_t)tr, (uint8_t)tg, (uint8_t)(tb - 1), 255u);
									}
								}
							}

							// Scatter sub_rm[8] into 4x4 grid, and extract scalar column-major sub_cm[8].
							color_rgba sub_cm[8];
							uint32_t pl_cm[8];
							uint16_t valid_ofs_mask = 0u;
							if (flip)
							{
								for (uint32_t ry = 0; ry < 2u; ry++)
									for (uint32_t x = 0; x < 4u; x++)
									{
										const uint32_t y = sub * 2u + ry;
										px4x4[y * 4u + x] = sub_rm[ry * 4u + x];
										valid_ofs_mask |= (uint16_t)(1u << (x * 4u + y));
									}
								for (uint32_t x = 0; x < 4u; x++)
									for (uint32_t ry = 0; ry < 2u; ry++)
									{
										const color_rgba& c = px4x4[(sub * 2u + ry) * 4u + x];
										sub_cm[x * 2u + ry] = c;
										pl_cm[x * 2u + ry] = proj231(c.r, c.g, c.b) << 1;
									}
							}
							else
							{
								for (uint32_t y = 0; y < 4u; y++)
									for (uint32_t rx = 0; rx < 2u; rx++)
									{
										const uint32_t x = sub * 2u + rx;
										px4x4[y * 4u + x] = sub_rm[y * 2u + rx];
										valid_ofs_mask |= (uint16_t)(1u << (x * 4u + y));
									}
								for (uint32_t rx = 0; rx < 2u; rx++)
									for (uint32_t y = 0; y < 4u; y++)
									{
										const color_rgba& c = px4x4[y * 4u + (sub * 2u + rx)];
										sub_cm[rx * 4u + y] = c;
										pl_cm[rx * 4u + y] = proj231(c.r, c.g, c.b) << 1;
									}
							}

							uint16_t sc_l = 0, sc_h = 0;
							const uint32_t sc_sse = basist::etc1f::eval_and_pack_subblock_rgb(sub_cm, pl_cm, flip, sub, br, bg, bb, mod_tab, sc_l, sc_h);

							// Verify zero out-of-subblock bit leakage
							if (((sc_l & (uint16_t)(~valid_ofs_mask)) != 0u) || ((sc_h & (uint16_t)(~valid_ofs_mask)) != 0u))
							{
								snprintf(buf, sizeof(buf), "etc1f eval_rgb oracle: out-of-subblock bits set (tab=%u base=%u flip=%u sub=%u l=%04X h=%04X mask=%04X)",
									mod_tab, bi, flip, sub, (unsigned)sc_l, (unsigned)sc_h, (unsigned)valid_ofs_mask);
								err_msg = buf;
								return false;
							}

							// Independently decode every subblock pixel from (sc_l, sc_h) using GL_ETC1_RGB8_OES spec rules
							// and compare against independent nearest-2:3:1-projection spec oracle.
							uint32_t decoded_sse = 0u, oracle_sse = 0u;
							for (uint32_t y = 0; y < 4u; y++)
							{
								for (uint32_t x = 0; x < 4u; x++)
								{
									const bool in_sub = flip ? ((y >= sub * 2u) && (y < sub * 2u + 2u)) : ((x >= sub * 2u) && (x < sub * 2u + 2u));
									if (!in_sub)
										continue;
									const uint32_t ofs = x * 4u + y;
									const uint32_t sel_bits = (((uint32_t)(sc_h >> ofs) & 1u) << 1) | ((uint32_t)(sc_l >> ofs) & 1u);
									const uint32_t dec_pi = s_etc1_sel_to_mod[sel_bits];
									const color_rgba& c = px4x4[y * 4u + x];
									const int dr = (int)c.r - pal[dec_pi][0];
									const int dg = (int)c.g - pal[dec_pi][1];
									const int db = (int)c.b - pal[dec_pi][2];
									decoded_sse += (uint32_t)(dr * dr + dg * dg + db * db);

									// Independent spec nearest-of-4 in 2:3:1 projection space (ties go to higher palette entry).
									const uint32_t lp2 = proj231(c.r, c.g, c.b) * 2u;
									uint32_t want_pi = 0u;
									if (lp2 >= py[2] + py[3]) want_pi = 3u;
									else if (lp2 >= py[1] + py[2]) want_pi = 2u;
									else if (lp2 >= py[0] + py[1]) want_pi = 1u;
									else want_pi = 0u;

									const int or_r = (int)c.r - pal[want_pi][0];
									const int or_g = (int)c.g - pal[want_pi][1];
									const int or_b = (int)c.b - pal[want_pi][2];
									oracle_sse += (uint32_t)(or_r * or_r + or_g * or_g + or_b * or_b);

									if ((pal[dec_pi][0] != pal[want_pi][0]) || (pal[dec_pi][1] != pal[want_pi][1]) || (pal[dec_pi][2] != pal[want_pi][2]))
									{
										snprintf(buf, sizeof(buf), "etc1f eval_rgb oracle: decoded pixel mismatch at (%u,%u) tab=%u base=%u pat=%u flip=%u sub=%u dec_pi=%u want_pi=%u",
											x, y, mod_tab, bi, pat, flip, sub, dec_pi, want_pi);
										err_msg = buf;
										return false;
									}
								}
							}

							if ((sc_sse != decoded_sse) || (decoded_sse != oracle_sse) || ((pat == 0u) && (decoded_sse != 0u)))
							{
								snprintf(buf, sizeof(buf), "etc1f eval_rgb oracle: SSE mismatch tab=%u base=%u pat=%u flip=%u sub=%u sc=%u dec=%u oracle=%u",
									mod_tab, bi, pat, flip, sub, sc_sse, decoded_sse, oracle_sse);
								err_msg = buf;
								return false;
							}

							// Also directly verify active SIMD evaluator against the same independent decoded-palette oracle.
#if BASISD_TRANSCODER_SSE && !BASISD_IS_BIG_ENDIAN
							if (simd_avail)
							{
								const color_rgba* pSseSub = flip ? sub_rm : sub_cm;
								uint16_t si_l = 0, si_h = 0;
								const uint32_t si_sse = etc1f_oracle_eval_rgb_sse41(pSseSub, flip, sub, br, bg, bb, mod_tab, si_l, si_h);
								if ((si_sse != decoded_sse) || (si_l != sc_l) || (si_h != sc_h))
								{
									snprintf(buf, sizeof(buf), "etc1f eval_rgb SSE4.1 oracle mismatch tab=%u base=%u pat=%u flip=%u sub=%u sse=%u/%u l=%04X/%04X h=%04X/%04X",
										mod_tab, bi, pat, flip, sub, si_sse, decoded_sse, (unsigned)si_l, (unsigned)sc_l, (unsigned)si_h, (unsigned)sc_h);
									err_msg = buf;
									return false;
								}
							}
#elif BASISD_TRANSCODER_NEON && !BASISD_IS_BIG_ENDIAN
							if (simd_avail)
							{
								uint16_t si_l = 0, si_h = 0;
								const uint32_t si_sse = etc1f_oracle_eval_rgb_neon(sub_rm, flip, sub, br, bg, bb, mod_tab, si_l, si_h);
								if ((si_sse != decoded_sse) || (si_l != sc_l) || (si_h != sc_h))
								{
									snprintf(buf, sizeof(buf), "etc1f eval_rgb NEON oracle mismatch tab=%u base=%u pat=%u flip=%u sub=%u sse=%u/%u l=%04X/%04X h=%04X/%04X",
										mod_tab, bi, pat, flip, sub, si_sse, decoded_sse, (unsigned)si_l, (unsigned)sc_l, (unsigned)si_h, (unsigned)sc_h);
									err_msg = buf;
									return false;
								}
							}
#endif
						}
					}
				}
			}
		}

		// 2. Grayscale eval_subblock_gray_sse oracle across tables {0, 1, 3, 5, 7}, saturated & mid bases,
		//    exact-palette known answers (SSE == 0), and midpoint ties (+/-1).
		static const uint8_t s_gray_bases[] = { 0u, 17u, 68u, 128u, 221u, 238u, 255u };
		for (uint32_t ti = 0; ti < (uint32_t)(sizeof(s_rgb_tabs) / sizeof(s_rgb_tabs[0])); ti++)
		{
			const uint32_t mod_tab = s_rgb_tabs[ti];
			for (uint32_t bi = 0; bi < (uint32_t)(sizeof(s_gray_bases) / sizeof(s_gray_bases[0])); bi++)
			{
				const int by8 = s_gray_bases[bi];
				int gpal[4];
				for (uint32_t p = 0; p < 4u; p++)
					gpal[p] = clamp8(by8 + s_spec_inten[mod_tab][p]);

				for (uint32_t pat = 0; pat < 2u; pat++)
				{
					uint8_t sub_y[8];
					if (pat == 0u)
					{
						for (uint32_t k = 0; k < 8u; k++)
							sub_y[k] = (uint8_t)gpal[k & 3u];
					}
					else
					{
						const int t01 = (gpal[0] + gpal[1] + 1) >> 1;
						const int t12 = (gpal[1] + gpal[2] + 1) >> 1;
						const int t23 = (gpal[2] + gpal[3] + 1) >> 1;
						sub_y[0] = (uint8_t)clamp8(t01 - 1);
						sub_y[1] = (uint8_t)clamp8(t01);
						sub_y[2] = (uint8_t)clamp8(t12 - 1);
						sub_y[3] = (uint8_t)clamp8(t12);
						sub_y[4] = (uint8_t)clamp8(t23 - 1);
						sub_y[5] = (uint8_t)clamp8(t23);
						sub_y[6] = 0u;
						sub_y[7] = 255u;
					}

					uint32_t oracle_sse = 0u;
					for (uint32_t k = 0; k < 8u; k++)
					{
						int best_e = INT32_MAX;
						for (uint32_t p = 0; p < 4u; p++)
						{
							const int d = (int)sub_y[k] - gpal[p];
							if (d * d < best_e)
								best_e = d * d;
						}
						oracle_sse += (uint32_t)best_e;
					}

					const uint32_t sc_sse = basist::etc1f::eval_subblock_gray_sse(sub_y, by8, mod_tab);
					if ((sc_sse != oracle_sse) || ((pat == 0u) && (sc_sse != 0u)))
					{
						snprintf(buf, sizeof(buf), "etc1f eval_gray oracle mismatch tab=%u by8=%d pat=%u sc=%u oracle=%u",
							mod_tab, by8, pat, sc_sse, oracle_sse);
						err_msg = buf;
						return false;
					}

#if BASISD_TRANSCODER_SSE && !BASISD_IS_BIG_ENDIAN
					if (simd_avail)
					{
						const uint32_t si_sse = etc1f_oracle_eval_gray_sse41(sub_y, by8, mod_tab);
						if (si_sse != oracle_sse)
						{
							snprintf(buf, sizeof(buf), "etc1f eval_gray SSE4.1 oracle mismatch tab=%u by8=%d pat=%u si=%u oracle=%u",
								mod_tab, by8, pat, si_sse, oracle_sse);
							err_msg = buf;
							return false;
						}
					}
#elif BASISD_TRANSCODER_NEON && !BASISD_IS_BIG_ENDIAN
					if (simd_avail)
					{
						const uint32_t si_sse = etc1f_oracle_eval_gray_neon(sub_y, by8, mod_tab);
						if (si_sse != oracle_sse)
						{
							snprintf(buf, sizeof(buf), "etc1f eval_gray NEON oracle mismatch tab=%u by8=%d pat=%u si=%u oracle=%u",
								mod_tab, by8, pat, si_sse, oracle_sse);
							err_msg = buf;
							return false;
						}
					}
#endif
				}
			}
		}

		// 3. Independent decoded-block candidate/hybrid non-regression oracle for solve_rgb_flip():
		//    Verify that across skewed RGB blocks (555 diff, 444, near-diff, saturated, and subblock-hybrid cases),
		//    the independently GL_ETC1_RGB8_OES-decoded SSE of the chosen block is NEVER greater than EITHER
		//    candidate 0 (mean-centered) or candidate 1 (midrange-shifted) alone, and that c0-win, c1-win, and
		//    strict subblock-hybrid wins (chosen < min(c0, c1)) all fire cleanly.
		auto spec_decode_etc1_sse = [&](const uint8_t blk[8], const color_rgba src[16]) -> uint32_t
		{
			const bool flip = (blk[3] & 1u) != 0u;
			const bool diff = (blk[3] & 2u) != 0u;
			const uint32_t mod[2] = { (uint32_t)((blk[3] >> 5) & 7u), (uint32_t)((blk[3] >> 2) & 7u) };
			int br[2], bg[2], bb[2];
			if (diff)
			{
				const int r0 = (int)(blk[0] >> 3), g0 = (int)(blk[1] >> 3), b0 = (int)(blk[2] >> 3);
				auto sext3 = [](uint32_t v) -> int { return (v & 4u) ? ((int)v - 8) : (int)v; };
				const int r1 = r0 + sext3(blk[0] & 7u), g1 = g0 + sext3(blk[1] & 7u), b1 = b0 + sext3(blk[2] & 7u);
				br[0] = (r0 << 3) | (r0 >> 2); bg[0] = (g0 << 3) | (g0 >> 2); bb[0] = (b0 << 3) | (b0 >> 2);
				br[1] = (r1 << 3) | (r1 >> 2); bg[1] = (g1 << 3) | (g1 >> 2); bb[1] = (b1 << 3) | (b1 >> 2);
			}
			else
			{
				br[0] = (int)(blk[0] >> 4) * 17; bg[0] = (int)(blk[1] >> 4) * 17; bb[0] = (int)(blk[2] >> 4) * 17;
				br[1] = (int)(blk[0] & 15u) * 17; bg[1] = (int)(blk[1] & 15u) * 17; bb[1] = (int)(blk[2] & 15u) * 17;
			}
			const uint16_t h_word = (uint16_t)(((uint32_t)blk[4] << 8) | blk[5]);
			const uint16_t l_word = (uint16_t)(((uint32_t)blk[6] << 8) | blk[7]);
			uint32_t sse = 0u;
			for (uint32_t y = 0; y < 4u; y++)
			{
				for (uint32_t x = 0; x < 4u; x++)
				{
					const uint32_t s = flip ? (y >> 1) : (x >> 1);
					const uint32_t ofs = x * 4u + y;
					const uint32_t sel_bits = (((uint32_t)(h_word >> ofs) & 1u) << 1) | ((uint32_t)(l_word >> ofs) & 1u);
					const int d = s_spec_inten[mod[s]][s_etc1_sel_to_mod[sel_bits]];
					const int rr = clamp8(br[s] + d), gg = clamp8(bg[s] + d), bval = clamp8(bb[s] + d);
					const color_rgba& c = src[y * 4u + x];
					const int dr = (int)c.r - rr, dg = (int)c.g - gg, db = (int)c.b - bval;
					sse += (uint32_t)(dr * dr + dg * dg + db * db);
				}
			}
			return sse;
		};

		uint32_t cand_c0_wins = 0, cand_c1_wins = 0, cand_hybrid_wins = 0;
		for (uint32_t ci = 0; ci < 24u; ci++)
		{
			const uint32_t flip = ci & 1u;
			color_rgba px[16];
			for (uint32_t y = 0; y < 4u; y++)
			{
				for (uint32_t x = 0; x < 4u; x++)
				{
					const uint32_t s = flip ? (y >> 1) : (x >> 1);
					const uint32_t loc = flip ? ((y & 1u) * 4u + x) : (y * 2u + (x & 1u));
					if (ci < 8u)
					{
						// Subblock-hybrid generator: sub0 has modest 1-pixel outlier (c0 wins), sub1 has huge outlier (c1 wins)
						const int b0 = 70 + (int)(ci & 6u) * 5;
						const int b1 = b0 + ((ci & 4u) ? 90 : 8); // hits both 555 diff and 444 hybrid!
						if (s == 0u)
						{
							const int off = (loc == 0u) ? 24 : 0;
							px[y * 4u + x].set((uint8_t)clamp8(b0 + off + 10), (uint8_t)clamp8(b0 + off), (uint8_t)clamp8(b0 + off - 10), 255u);
						}
						else
						{
							const int off = (loc == 0u) ? 180 : -20;
							px[y * 4u + x].set((uint8_t)clamp8(b1 + off + 12), (uint8_t)clamp8(b1 + off), (uint8_t)clamp8(b1 + off - 12), 255u);
						}
					}
					else if (ci < 16u)
					{
						// Both subblocks strongly skewed (c1 wins)
						const int b = (s == 0u) ? 40 : (40 + (int)(ci - 8u) * 18);
						const int off = (loc == 0u) ? 200 : ((loc == 1u) ? 190 : 0);
						px[y * 4u + x].set((uint8_t)clamp8(b + off + 16), (uint8_t)clamp8(b + off), (uint8_t)clamp8(b + off - 16), 255u);
					}
					else
					{
						// 7 tightly clustered pixels + 1 moderate outlier (|mid-mean| >= 8, c0 beats c1)
						const int b = (s == 0u) ? 99 : (99 + (int)(ci - 16u) * 4);
						const int off = (loc == 0u) ? 24 : ((loc < 6u) ? -2 : 2);
						px[y * 4u + x].set((uint8_t)clamp8(b + off + 16), (uint8_t)clamp8(b + off), (uint8_t)clamp8(b + off - 16), 255u);
					}
				}
			}

			int ar[4] = {}, ag[4] = {}, ab[4] = {}, ay[4] = {}, ay2[4] = {};
			int mny[4] = { 255, 255, 255, 255 }, mxy[4] = { 0, 0, 0, 0 };
			for (uint32_t y = 0; y < 4u; y++)
				for (uint32_t x = 0; x < 4u; x++)
				{
					const uint32_t q = (y >> 1) * 2u + (x >> 1);
					const color_rgba& c = px[y * 4u + x];
					const int yv = ((int)c.r + (int)c.g + (int)c.b + 1) / 3;
					ar[q] += c.r; ag[q] += c.g; ab[q] += c.b;
					ay[q] += yv; ay2[q] += yv * yv;
					if (yv < mny[q]) mny[q] = yv;
					if (yv > mxy[q]) mxy[q] = yv;
				}
			const int sr[2] = { flip ? (ar[0] + ar[1]) : (ar[0] + ar[2]), flip ? (ar[2] + ar[3]) : (ar[1] + ar[3]) };
			const int sg[2] = { flip ? (ag[0] + ag[1]) : (ag[0] + ag[2]), flip ? (ag[2] + ag[3]) : (ag[1] + ag[3]) };
			const int sb[2] = { flip ? (ab[0] + ab[1]) : (ab[0] + ab[2]), flip ? (ab[2] + ab[3]) : (ab[1] + ab[3]) };
			const int sy[2] = { flip ? (ay[0] + ay[1]) : (ay[0] + ay[2]), flip ? (ay[2] + ay[3]) : (ay[1] + ay[3]) };
			const int sy2[2] = { flip ? (ay2[0] + ay2[1]) : (ay2[0] + ay2[2]), flip ? (ay2[2] + ay2[3]) : (ay2[1] + ay2[3]) };
			const int min_y[2] = { flip ? basisu::minimum(mny[0], mny[1]) : basisu::minimum(mny[0], mny[2]),
				flip ? basisu::minimum(mny[2], mny[3]) : basisu::minimum(mny[1], mny[3]) };
			const int max_y[2] = { flip ? basisu::maximum(mxy[0], mxy[1]) : basisu::maximum(mxy[0], mxy[2]),
				flip ? basisu::maximum(mxy[2], mxy[3]) : basisu::maximum(mxy[1], mxy[3]) };
			const float sd[2] = {
				sqrtf((float)basisu::maximum(0, 8 * sy2[0] - sy[0] * sy[0]) * (1.0f / 64.0f)),
				sqrtf((float)basisu::maximum(0, 8 * sy2[1] - sy[1] * sy[1]) * (1.0f / 64.0f))
			};
			const int m8r[2] = { (sr[0] + 4) >> 3, (sr[1] + 4) >> 3 };
			const int m8g[2] = { (sg[0] + 4) >> 3, (sg[1] + 4) >> 3 };
			const int m8b[2] = { (sb[0] + 4) >> 3, (sb[1] + 4) >> 3 };
			const int m8y[2] = { (sy[0] + 4) >> 3, (sy[1] + 4) >> 3 };

			basist::etc1f::etc1_rgb_cand c0, c1, best;
			basist::etc1f::build_rgb_cand_base(m8r, m8g, m8b, m8y, min_y, max_y, sd, c0);
			basist::etc1f::build_rgb_cand_mid(m8r, m8g, m8b, m8y, min_y, max_y, sd, c1);

			uint16_t l0 = 0, h0 = 0, l1 = 0, h1 = 0, lb = 0, hb = 0;
			basist::etc1f::pack_subblock_rgb_fast(px, flip, 0, c0.b8_r[0], c0.b8_g[0], c0.b8_b[0], c0.mod[0], l0, h0);
			basist::etc1f::pack_subblock_rgb_fast(px, flip, 1, c0.b8_r[1], c0.b8_g[1], c0.b8_b[1], c0.mod[1], l0, h0);
			basist::etc1f::pack_subblock_rgb_fast(px, flip, 0, c1.b8_r[0], c1.b8_g[0], c1.b8_b[0], c1.mod[0], l1, h1);
			basist::etc1f::pack_subblock_rgb_fast(px, flip, 1, c1.b8_r[1], c1.b8_g[1], c1.b8_b[1], c1.mod[1], l1, h1);

			const int ar_arr[4] = { flip ? 0 : sr[0], flip ? 0 : sr[1], flip ? sr[0] : 0, flip ? sr[1] : 0 };
			const int ag_arr[4] = { flip ? 0 : sg[0], flip ? 0 : sg[1], flip ? sg[0] : 0, flip ? sg[1] : 0 };
			const int ab_arr[4] = { flip ? 0 : sb[0], flip ? 0 : sb[1], flip ? sb[0] : 0, flip ? sb[1] : 0 };
			const int ay_arr[4] = { flip ? 0 : sy[0], flip ? 0 : sy[1], flip ? sy[0] : 0, flip ? sy[1] : 0 };
			const float std_luma4[4] = { flip ? 0.0f : sd[0], flip ? 0.0f : sd[1], flip ? sd[0] : 0.0f, flip ? sd[1] : 0.0f };
			basist::etc1f::solve_rgb_flip(px, flip, ar_arr, ag_arr, ab_arr, ay_arr, min_y, max_y, std_luma4, best, lb, hb);

			uint8_t blk_c0[8], blk_c1[8], blk_best[8];
			basist::etc1f::write_rgb_block_bytes(blk_c0, flip, c0, l0, h0);
			basist::etc1f::write_rgb_block_bytes(blk_c1, flip, c1, l1, h1);
			basist::etc1f::write_rgb_block_bytes(blk_best, flip, best, lb, hb);

			const uint32_t sse_c0 = spec_decode_etc1_sse(blk_c0, px);
			const uint32_t sse_c1 = spec_decode_etc1_sse(blk_c1, px);
			const uint32_t sse_best = spec_decode_etc1_sse(blk_best, px);

			if ((sse_best > sse_c0) || (sse_best > sse_c1))
			{
				snprintf(buf, sizeof(buf), "etc1f candidate non-regression failed ci=%u flip=%u: best=%u c0=%u c1=%u",
					ci, flip, sse_best, sse_c0, sse_c1);
				err_msg = buf;
				return false;
			}
			if ((sse_best < sse_c0) && (sse_best < sse_c1))
				cand_hybrid_wins++;
			else if (sse_c0 < sse_c1)
				cand_c0_wins++;
			else if (sse_c1 < sse_c0)
				cand_c1_wins++;
		}
		if ((cand_c0_wins == 0u) || (cand_c1_wins == 0u) || (cand_hybrid_wins == 0u))
		{
			snprintf(buf, sizeof(buf), "etc1f candidate oracle did not cover all outcomes (c0=%u c1=%u hybrid=%u)",
				cand_c0_wins, cand_c1_wins, cand_hybrid_wins);
			err_msg = buf;
			return false;
		}

		// 4. Direct known-answer & lowest-index tie-break checks for all 4 correlated-rounding helpers
		//    (corr_round_555, corr_round_444, corr_round_555_luma, corr_round_444_luma) across scalar + active SIMD.
		{
			static const struct
			{
				uint32_t kind; // 0=555, 1=444, 2=555_luma, 3=444_luma
				int R, G, B;
				int want_qR, want_qG, want_qB;
				bool expect_tie;
			} s_cr_cases[] = {
				// corr_round_555 (pure J, lowest-index m tie-break):
				{ 0u,  82, 115, 148,  9, 13, 17, true  }, // J=0 tie m=0 vs m=7 -> m=0 (whereas 555_luma picks m=7 (10,14,18))
				{ 0u,  72, 105, 134,  8, 12, 16, true  }, // J=32 tie m=0 vs m=3 vs m=7 -> m=0 (whereas 555_luma picks m=3 (9,13,16))
				{ 0u,  72, 105, 135,  8, 12, 16, true  }, // J=18 tie m=0 vs m=7 -> m=0 (whereas 555_luma picks m=7 (9,13,17))
				{ 0u,   0, 255, 132,  0, 31, 16, false }, // exact endpoints/saturation
				// corr_round_444 (pure J, lowest-index m tie-break):
				{ 1u,  28,  45,  54,  1,  2,  3, true  }, // J=128 tie m=0 vs m=7 -> m=0 (444_luma picks m=3 (2,3,3) with J=162)
				{ 1u,  33,  50,  67,  1,  2,  3, true  }, // J=0 tie m=0 vs m=7 -> m=0 (444_luma picks m=7 (2,3,4))
				// corr_round_555_luma (4*J + S^2, lowest-index m tie-break):
				{ 2u,  82, 115, 148, 10, 14, 18, false }, // unique cost=0 at m=7 (differs from pure-J corr_round_555!)
				{ 2u,  72, 105, 134,  9, 13, 16, false }, // unique cost=132 at m=3 (differs from pure-J corr_round_555!)
				{ 2u,  70, 103, 136,  8, 12, 16, true  }, // exact cost=144 tie m=0 vs m=7 -> lowest-index m=0
				{ 2u,  70, 103, 132,  8, 12, 16, true  }, // exact cost=192 tie m=0 vs m=3 -> lowest-index m=0
				{ 2u,   0, 255, 255,  0, 31, 31, false }, // exact endpoints/saturation
				// corr_round_444_luma (4*J + S^2, lowest-index m tie-break + worst-case cost >= 8192):
				{ 3u,  28,  45,  54,  2,  3,  3, false }, // unique cost=729 at m=3 (differs from pure-J corr_round_444!)
				{ 3u,  33,  50,  67,  2,  3,  4, false }, // unique cost=9 at m=7 (differs from pure-J corr_round_444!)
				{ 3u,  27,  44,  54,  1,  2,  3, true  }, // exact cost=921 tie m=0 vs m=3 -> lowest-index m=0
				{ 3u,  68,  68,  84,  4,  4,  5, false }, // max corner cost = 9036 (> 65535>>3)
				{ 3u,  71,  68,  84,  4,  4,  5, false }  // corner cost = 8217 (uint16 shift-wrap trap)
			};
			static const char* const s_cr_names[4] = { "corr_round_555", "corr_round_444", "corr_round_555_luma", "corr_round_444_luma" };
			for (uint32_t ci = 0; ci < (uint32_t)(sizeof(s_cr_cases) / sizeof(s_cr_cases[0])); ci++)
			{
				const auto& tc = s_cr_cases[ci];
				const bool is_444 = (tc.kind == 1u) || (tc.kind == 3u);
				const bool is_luma = (tc.kind == 2u) || (tc.kind == 3u);
				const int maxq = is_444 ? 15 : 31;
				auto q_fl = [&](int v) -> int { return (v * maxq) / 255; };
				auto exp_q = [&](int q) -> int { return is_444 ? (q * 17) : ((q << 3) | (q >> 2)); };
				const int rL = q_fl(tc.R), gL = q_fl(tc.G), bL = q_fl(tc.B);
				const int rH = (rL < maxq) ? (rL + 1) : maxq;
				const int gH = (gL < maxq) ? (gL + 1) : maxq;
				const int bH = (bL < maxq) ? (bL + 1) : maxq;
				int best_cost = INT32_MAX, best_m = 0, tie_count = 0;
				for (int m = 0; m < 8; m++)
				{
					const int eR = tc.R - exp_q((m & 1) ? rH : rL);
					const int eG = tc.G - exp_q((m & 2) ? gH : gL);
					const int eB = tc.B - exp_q((m & 4) ? bH : bL);
					const int J = (eR - eG) * (eR - eG) + (eG - eB) * (eG - eB) + (eB - eR) * (eB - eR);
					const int S = eR + eG + eB;
					const int cost = is_luma ? (4 * J + S * S) : J;
					if (cost < best_cost) { best_cost = cost; best_m = m; tie_count = 1; }
					else if (cost == best_cost) { tie_count++; }
				}
				const int ref_r = (best_m & 1) ? rH : rL;
				const int ref_g = (best_m & 2) ? gH : gL;
				const int ref_b = (best_m & 4) ? bH : bL;
				if ((ref_r != tc.want_qR) || (ref_g != tc.want_qG) || (ref_b != tc.want_qB) ||
					(tc.expect_tie && (tie_count < 2)))
				{
					snprintf(buf, sizeof(buf), "%s[%u] (%d,%d,%d): oracle self-check failed (ref=%d,%d,%d want=%d,%d,%d ties=%d)",
						s_cr_names[tc.kind], ci, tc.R, tc.G, tc.B, ref_r, ref_g, ref_b, tc.want_qR, tc.want_qG, tc.want_qB, tie_count);
					err_msg = buf;
					return false;
				}
				int sc_r = -1, sc_g = -1, sc_b = -1;
				switch (tc.kind)
				{
				case 0u: basist::etc1f::corr_round_555(tc.R, tc.G, tc.B, sc_r, sc_g, sc_b); break;
				case 1u: basist::etc1f::corr_round_444(tc.R, tc.G, tc.B, sc_r, sc_g, sc_b); break;
				case 2u: basist::etc1f::corr_round_555_luma(tc.R, tc.G, tc.B, sc_r, sc_g, sc_b); break;
				default: basist::etc1f::corr_round_444_luma(tc.R, tc.G, tc.B, sc_r, sc_g, sc_b); break;
				}
				if ((sc_r != tc.want_qR) || (sc_g != tc.want_qG) || (sc_b != tc.want_qB))
				{
					snprintf(buf, sizeof(buf), "%s[%u] scalar (%d,%d,%d) got (%d,%d,%d), want (%d,%d,%d)",
						s_cr_names[tc.kind], ci, tc.R, tc.G, tc.B, sc_r, sc_g, sc_b, tc.want_qR, tc.want_qG, tc.want_qB);
					err_msg = buf;
					return false;
				}
#if BASISD_TRANSCODER_SSE && !BASISD_IS_BIG_ENDIAN
				if (simd_avail)
				{
					int si_r = -1, si_g = -1, si_b = -1;
					etc1f_oracle_corr_round_sse41(tc.kind, tc.R, tc.G, tc.B, si_r, si_g, si_b);
					if ((si_r != tc.want_qR) || (si_g != tc.want_qG) || (si_b != tc.want_qB))
					{
						snprintf(buf, sizeof(buf), "%s[%u] SSE4.1 (%d,%d,%d) got (%d,%d,%d), want (%d,%d,%d)",
							s_cr_names[tc.kind], ci, tc.R, tc.G, tc.B, si_r, si_g, si_b, tc.want_qR, tc.want_qG, tc.want_qB);
						err_msg = buf;
						return false;
					}
				}
#elif BASISD_TRANSCODER_NEON && !BASISD_IS_BIG_ENDIAN
				if (simd_avail)
				{
					int si_r = -1, si_g = -1, si_b = -1;
					etc1f_oracle_corr_round_neon(tc.kind, tc.R, tc.G, tc.B, si_r, si_g, si_b);
					if ((si_r != tc.want_qR) || (si_g != tc.want_qG) || (si_b != tc.want_qB))
					{
						snprintf(buf, sizeof(buf), "%s[%u] NEON (%d,%d,%d) got (%d,%d,%d), want (%d,%d,%d)",
							s_cr_names[tc.kind], ci, tc.R, tc.G, tc.B, si_r, si_g, si_b, tc.want_qR, tc.want_qG, tc.want_qB);
						err_msg = buf;
						return false;
					}
				}
#endif
			}
		}

		return true;
#else
		(void)err_msg;
		return true;
#endif
	}

	// simd/hdr_mip_box_exact (at_checks.cpp): directly exercises basist::hdrimgxc::downsample() across:
	// - m_pRGB packed float32 RGB (out-of-place & in-place, multi-level chains down to 1x1, odd/even/wide sizes, order-sensitive IEEE-754 quadruples),
	// - Level 0 -> 1 float32 3-comp RGB & 4-comp RGBA (y_flip=false/true, row_pitch_in_pixels > w, NaN-poisoned alpha & row padding,
	//   unaligned caller offsets align_off=0..3 with 0xA5 guard bands, special IEEE-754 edge values: qNaN/sNaN/-NaN/+Inf/-Inf/-0.0f/subnormals/65504 boundaries),
	// - Level 0 -> 1 half_float 3-comp RGB & 4-comp RGBA (exhaustive all 65,536 uint16_t bit patterns, y_flip=false/true, pitched, unaligned, NaN-poisoned alpha/padding),
	// - Level 0 -> 1 div4 fallback (m_width != m_src_width -> 0 SIMD hooks, scalar parity),
	// - Per-kernel BASIST_HDR_MIP_SIMD_DISPATCH_HOOK assertions (0 when SIMD off or scalar build; > 0 for every kernel when SIMD active),
	// - Deterministic fixed-seed FNV-1a 64-bit hash over all raw float outputs for cross-ISA / cross-OS verification.
	bool hdr_mip_box_internal_exact_check(bool full_mode, bool allow_x87_1ulp, uint64_t& out_mip_hash, bool& out_x87_diff, std::string& err_msg)
	{
		out_mip_hash = 0xCBF29CE484222325ull;
		out_x87_diff = false;
#if BASISD_SUPPORT_HDR_IMAGE_INPUT
		const bool simd_active = (mip_internal_simd_kind() != 0) && basist::basisu_transcoder_is_simd_available();
		const bool relax_x87 = allow_x87_1ulp && simd_active;
		struct simd_restore_guard
		{
			bool m_prev;
			simd_restore_guard() : m_prev(transcoder_internal_set_simd(false)) { }
			~simd_restore_guard() { transcoder_internal_set_simd(m_prev); }
		} guard;

		auto fnv_bytes = [](uint64_t h, const void* p, size_t n) -> uint64_t
		{
			const uint8_t* b = static_cast<const uint8_t*>(p);
			for (size_t i = 0; i < n; i++)
			{
				h ^= (uint64_t)b[i];
				h *= 0x100000001B3ull;
			}
			return h;
		};

		auto f32_to_u32 = [](float f) -> uint32_t
		{
			uint32_t u;
			memcpy(&u, &f, sizeof(u));
			return u;
		};

		auto u32_to_f32 = [](uint32_t u) -> float
		{
			float f;
			memcpy(&f, &u, sizeof(f));
			return f;
		};

		uint32_t rng = 0x4D19B075u;
		auto next_u32 = [&rng]() -> uint32_t
		{
			rng ^= rng << 13;
			rng ^= rng >> 17;
			rng ^= rng << 5;
			return rng;
		};

		// Generates a finite sanitized float in [+0.0f, 65504.0f] spanning subnormals, tiny, unit, and HDR ranges.
		auto next_hdr_f32 = [&]() -> float
		{
			const uint32_t r = next_u32();
			const uint32_t cls = r & 7u;
			if (cls == 0u) return 0.0f;
			if (cls == 1u) return 65504.0f;
			if (cls == 2u) return u32_to_f32(1u + (r >> 9)); // includes subnormals & very small normals
			// Exponent in [100..142] -> [2^-27 .. 2^15]
			const uint32_t exp_bits = 100u + ((r >> 24) % 43u);
			const uint32_t mant = (r >> 3) & 0x7FFFFFu;
			const uint32_t u = (exp_bits << 23) | mant;
			return (u > 0x477FE000u) ? 65504.0f : u32_to_f32(u);
		};

		const uint32_t kGuardFloats = 8u;
		const uint32_t kGuardFloatBits = 0xA5A5A5A5u;
		const float kGuardFloatVal = u32_to_f32(kGuardFloatBits);
		char msg_buf[512];

		auto check_float_guards = [&](const char* tag, const std::vector<float>& buf, size_t payload_floats) -> bool
		{
			for (uint32_t i = 0; i < kGuardFloats; i++)
			{
				if ((f32_to_u32(buf[i]) != kGuardFloatBits) || (f32_to_u32(buf[kGuardFloats + payload_floats + i]) != kGuardFloatBits))
				{
					snprintf(msg_buf, sizeof(msg_buf), "%s: output guard float clobbered at guard index %u", tag, i);
					err_msg = msg_buf;
					return false;
				}
			}
			return true;
		};

		auto compare_float_bufs = [&](const char* tag, const float* pScalar, const float* pSimd, size_t count) -> bool
		{
			for (size_t i = 0; i < count; i++)
			{
				const uint32_t us = f32_to_u32(pScalar[i]);
				const uint32_t uv = f32_to_u32(pSimd[i]);
				if (us == uv)
					continue;
				// Reject NaN, Inf, negative, or > 65504 unconditionally (even on x87).
				if ((us > 0x477FE000u) || (uv > 0x477FE000u))
				{
					snprintf(msg_buf, sizeof(msg_buf), "%s: out-of-range float at idx %zu (scalar=0x%08x simd=0x%08x)", tag, i, us, uv);
					err_msg = msg_buf;
					return false;
				}
				const uint32_t diff = (us > uv) ? (us - uv) : (uv - us);
				if (relax_x87 && (diff <= 1u))
				{
					out_x87_diff = true;
					continue;
				}
				snprintf(msg_buf, sizeof(msg_buf), "%s: float bit mismatch at idx %zu (scalar=0x%08x %.9g vs simd=0x%08x %.9g)",
					tag, i, us, (double)pScalar[i], uv, (double)pSimd[i]);
				err_msg = msg_buf;
				return false;
			}
			return true;
		};

		// Helper: verify isolated hook firing for a single expected kernel id (or none when expect_fire == false).
		auto check_hooks = [&](const char* tag, basist::hdr_mip_simd_kernel_id expected_id, bool expect_fire) -> bool
		{
			for (uint32_t k = 0; k < (uint32_t)basist::cHdrMipSimd_Count; k++)
			{
				const uint64_t calls = transcoder_internal_hdr_mip_simd_calls((basist::hdr_mip_simd_kernel_id)k);
				if (expect_fire && (k == (uint32_t)expected_id))
				{
					if (calls == 0)
					{
						snprintf(msg_buf, sizeof(msg_buf), "%s: expected kernel %u hook > 0, got 0", tag, k);
						err_msg = msg_buf;
						return false;
					}
				}
				else if (calls != 0)
				{
					snprintf(msg_buf, sizeof(msg_buf), "%s: unexpected kernel %u hook=%llu (expected 0)", tag, k, (unsigned long long)calls);
					err_msg = msg_buf;
					return false;
				}
			}
			return true;
		};

		uint64_t scalar_hash = 0xCBF29CE484222325ull;
		uint64_t simd_hash = 0xCBF29CE484222325ull;

		// 1. IEEE-754 left-to-right order-sensitive quadruples:
		// a0 = 1.0f, a1 = 2^-24, b0 = 2^-53, b1 = 2^-53:
		//   left-to-right (((a0 + a1) + b0) + b1) * 0.25 -> 0.25f (0x3E800000)
		//   reordered (a0 + a1) + (b0 + b1) or (a0 + b0) + (a1 + b1) -> 0x3E800001!
		// Place in all 3 channels and in both even/odd output pixel slots of a 4x2 m_pRGB and L0 buffer.
		{
			const float kA0 = 1.0f;
			const float kA1 = u32_to_f32(0x33800000u); // 2^-24
			const float kB0 = u32_to_f32(0x25000000u); // 2^-53
			const float kB1 = u32_to_f32(0x25000000u); // 2^-53
			// Also a second order-sensitive quadruple scaled by 2^15 (32768.0f)
			const float kS0 = 32768.0f;
			const float kS1 = u32_to_f32(0x3B000000u); // 2^-9
			const float kT0 = u32_to_f32(0x2C800000u); // 2^-38
			const float kT1 = u32_to_f32(0x2C800000u); // 2^-38

			std::vector<float> src_rgb(4u * 2u * 3u);
			// Row 0: px0 = (kA0, kS0, kA0), px1 = (kA1, kS1, kA1), px2 = (kS0, kA0, kS0), px3 = (kS1, kA1, kS1)
			// Row 1: px0 = (kB0, kT0, kB0), px1 = (kB1, kT1, kB1), px2 = (kT0, kB0, kT0), px3 = (kT1, kB1, kT1)
			const float row0[12] = { kA0, kS0, kA0, kA1, kS1, kA1, kS0, kA0, kS0, kS1, kA1, kS1 };
			const float row1[12] = { kB0, kT0, kB0, kB1, kT1, kB1, kT0, kB0, kT0, kT1, kB1, kT1 };
			memcpy(src_rgb.data(), row0, sizeof(row0));
			memcpy(src_rgb.data() + 12, row1, sizeof(row1));

			basist::hdrimgxc::level_view lv;
			memset(&lv, 0, sizeof(lv));
			lv.m_pRGB = src_rgb.data();
			lv.m_width = 4u;
			lv.m_height = 2u;

			std::vector<float> dst_sc(kGuardFloats * 2u + 6u, kGuardFloatVal);
			std::vector<float> dst_si(kGuardFloats * 2u + 6u, kGuardFloatVal);

			transcoder_internal_set_simd(false);
			transcoder_internal_reset_hdr_mip_simd_calls();
			basist::hdrimgxc::downsample(lv, dst_sc.data() + kGuardFloats);
			if (!check_hooks("order_sensitive_rgb_off", basist::cHdrMipSimd_RGB_Box2x2x2, false)) return false;
			if (!check_float_guards("order_sensitive_rgb_off", dst_sc, 6u)) return false;

			// Sanity check strict IEEE-754 expected value (on non-x87 platforms):
			if (!relax_x87)
			{
				const uint32_t want[6] = { 0x3E800000u, 0x46000000u, 0x3E800000u, 0x46000000u, 0x3E800000u, 0x46000000u };
				for (uint32_t i = 0; i < 6u; i++)
				{
					if (f32_to_u32(dst_sc[kGuardFloats + i]) != want[i])
					{
						snprintf(msg_buf, sizeof(msg_buf), "order_sensitive_rgb scalar[%u] = 0x%08x, expected 0x%08x",
							i, f32_to_u32(dst_sc[kGuardFloats + i]), want[i]);
						err_msg = msg_buf;
						return false;
					}
				}
			}
			scalar_hash = fnv_bytes(scalar_hash, dst_sc.data() + kGuardFloats, 6u * sizeof(float));

			transcoder_internal_set_simd(true);
			transcoder_internal_reset_hdr_mip_simd_calls();
			basist::hdrimgxc::downsample(lv, dst_si.data() + kGuardFloats);
			if (!check_hooks("order_sensitive_rgb_on", basist::cHdrMipSimd_RGB_Box2x2x2, simd_active)) return false;
			if (!check_float_guards("order_sensitive_rgb_on", dst_si, 6u)) return false;
			if (!compare_float_bufs("order_sensitive_rgb", dst_sc.data() + kGuardFloats, dst_si.data() + kGuardFloats, 6u)) return false;
			simd_hash = fnv_bytes(simd_hash, dst_si.data() + kGuardFloats, 6u * sizeof(float));
		}

		// 2. m_pRGB packed float32 RGB: out-of-place & in-place (plus full multi-level chain down to 1x1)
		{
			struct sz_case { uint32_t w, h; };
			static const sz_case s_sizes[] = {
				{ 1, 1 }, { 1, 5 }, { 5, 1 }, { 2, 2 }, { 3, 3 }, { 4, 2 }, { 4, 4 },
				{ 5, 5 }, { 6, 4 }, { 7, 5 }, { 8, 6 }, { 9, 7 }, { 15, 13 }, { 16, 16 },
				{ 63, 37 }, { 257, 131 }
			};
			for (size_t si = 0; si < sizeof(s_sizes) / sizeof(s_sizes[0]); si++)
			{
				const uint32_t w = s_sizes[si].w, h = s_sizes[si].h;
				const uint32_t dw = basisu::maximum<uint32_t>(1, w >> 1);
				const uint32_t dh = basisu::maximum<uint32_t>(1, h >> 1);
				const uint32_t last_tx = w - 2u * (dw - 1u);
				const uint32_t num_2x2 = (last_tx == 2u) ? dw : (dw - 1u);
				const bool expect_simd = simd_active && (num_2x2 >= 2u) && (h >= 2u) && ((dh > 1u) || (h == 2u));

				std::vector<float> src_rgb((size_t)w * h * 3u);
				for (size_t i = 0; i < src_rgb.size(); i++)
					src_rgb[i] = next_hdr_f32();

				basist::hdrimgxc::level_view lv;
				memset(&lv, 0, sizeof(lv));
				lv.m_pRGB = src_rgb.data();
				lv.m_width = w;
				lv.m_height = h;

				const size_t dst_floats = (size_t)dw * dh * 3u;
				std::vector<float> dst_sc(kGuardFloats * 2u + dst_floats, kGuardFloatVal);
				std::vector<float> dst_si(kGuardFloats * 2u + dst_floats, kGuardFloatVal);

				char tag[64];
				snprintf(tag, sizeof(tag), "m_pRGB_oop_%ux%u", w, h);

				transcoder_internal_set_simd(false);
				transcoder_internal_reset_hdr_mip_simd_calls();
				basist::hdrimgxc::downsample(lv, dst_sc.data() + kGuardFloats);
				if (!check_hooks(tag, basist::cHdrMipSimd_RGB_Box2x2x2, false)) return false;
				if (!check_float_guards(tag, dst_sc, dst_floats)) return false;

				transcoder_internal_set_simd(true);
				transcoder_internal_reset_hdr_mip_simd_calls();
				basist::hdrimgxc::downsample(lv, dst_si.data() + kGuardFloats);
				if (!check_hooks(tag, basist::cHdrMipSimd_RGB_Box2x2x2, expect_simd)) return false;
				if (!check_float_guards(tag, dst_si, dst_floats)) return false;
				if (!compare_float_bufs(tag, dst_sc.data() + kGuardFloats, dst_si.data() + kGuardFloats, dst_floats)) return false;

				scalar_hash = fnv_bytes(scalar_hash, dst_sc.data() + kGuardFloats, dst_floats * sizeof(float));
				simd_hash = fnv_bytes(simd_hash, dst_si.data() + kGuardFloats, dst_floats * sizeof(float));

				// In-place (pDst == src.m_pRGB), multi-level chain all the way down to 1x1!
				std::vector<float> ip_sc = src_rgb;
				std::vector<float> ip_si = src_rgb;
				uint32_t cw = w, ch = h;
				while ((cw > 1u) || (ch > 1u))
				{
					const uint32_t nw = basisu::maximum<uint32_t>(1, cw >> 1);
					const uint32_t nh = basisu::maximum<uint32_t>(1, ch >> 1);
					const uint32_t clast_tx = cw - 2u * (nw - 1u);
					const uint32_t cnum_2x2 = (clast_tx == 2u) ? nw : (nw - 1u);
					const bool cexpect = simd_active && (cnum_2x2 >= 2u) && (ch >= 2u) && ((nh > 1u) || (ch == 2u));

					basist::hdrimgxc::level_view lv_sc;
					memset(&lv_sc, 0, sizeof(lv_sc));
					lv_sc.m_pRGB = ip_sc.data();
					lv_sc.m_width = cw;
					lv_sc.m_height = ch;

					basist::hdrimgxc::level_view lv_si = lv_sc;
					lv_si.m_pRGB = ip_si.data();

					snprintf(tag, sizeof(tag), "m_pRGB_ip_%ux%u", cw, ch);

					transcoder_internal_set_simd(false);
					transcoder_internal_reset_hdr_mip_simd_calls();
					basist::hdrimgxc::downsample(lv_sc, ip_sc.data());
					if (!check_hooks(tag, basist::cHdrMipSimd_RGB_Box2x2x2, false)) return false;

					transcoder_internal_set_simd(true);
					transcoder_internal_reset_hdr_mip_simd_calls();
					basist::hdrimgxc::downsample(lv_si, ip_si.data());
					if (!check_hooks(tag, basist::cHdrMipSimd_RGB_Box2x2x2, cexpect)) return false;

					const size_t nfloats = (size_t)nw * nh * 3u;
					if (!compare_float_bufs(tag, ip_sc.data(), ip_si.data(), nfloats)) return false;
					if ((cw == w) && (ch == h))
					{
						if (!compare_float_bufs("m_pRGB_ip_vs_oop", dst_sc.data() + kGuardFloats, ip_si.data(), nfloats)) return false;
					}
					scalar_hash = fnv_bytes(scalar_hash, ip_sc.data(), nfloats * sizeof(float));
					simd_hash = fnv_bytes(simd_hash, ip_si.data(), nfloats * sizeof(float));
					cw = nw;
					ch = nh;
				}
			}
		}

		// 3. Level 0 -> Level 1 float32 (3-comp RGB and 4-comp RGBA):
		//    Curated IEEE-754 edge values (NaNs, +/-Inf, -0.0f, subnormals, 65504 boundaries, 1e30f, order-sensitive),
		//    NaN-poisoned alpha & row padding, y_flip false/true, align_off 0..3 with 0xA5 guard bytes.
		{
			static const uint32_t s_f32_edges[] = {
				0x00000000u, // +0.0f
				0x80000000u, // -0.0f
				0x00000001u, // smallest +subnormal
				0x007FFFFFu, // largest +subnormal
				0x00800000u, // smallest +normal
				0x80000001u, // -subnormal
				0xBF800000u, // -1.0f
				0xC77FE000u, // -65504.0f
				0x3F800000u, // 1.0f
				0x33800000u, // 2^-24
				0x25000000u, // 2^-53
				0x477FDFFFu, // 65503.996f
				0x477FE000u, // 65504.0f
				0x477FE001u, // 65504.004f
				0x7149F2CAu, // ~1e30f
				0x7F7FFFFFu, // FLT_MAX
				0x7F800000u, // +Inf
				0xFF800000u, // -Inf
				0x7F800001u, // +sNaN
				0x7FC00000u, // +qNaN
				0x7FFFFFFFu, // +qNaN payload
				0xFF800001u, // -sNaN
				0xFFC00000u, // -qNaN
				0xFFFFFFFFu  // -qNaN all-1s
			};
			static const uint32_t s_alpha_poisons[] = { 0x7FFFFFFFu, 0x7F800001u, 0xFFFFFFFFu, 0xFF800000u };

			struct l0_case { uint32_t w, h, extra_pitch, align_off; bool y_flip; };
			static const l0_case s_l0_cases[] = {
				{ 1, 1, 0, 0, false },
				{ 2, 2, 3, 1, false },
				{ 3, 3, 2, 2, true },
				{ 4, 2, 0, 3, false },
				{ 5, 5, 4, 1, true },
				{ 6, 4, 5, 2, false },
				{ 7, 5, 7, 3, true },
				{ 16, 12, 0, 0, false },
				{ 16, 12, 7, 1, true },
				{ 61, 37, 5, 2, false },
				{ 61, 37, 9, 3, true },
				{ 257, 131, 3, 1, false }
			};

			for (uint32_t comps = 3u; comps <= 4u; comps++)
			{
				const basist::hdr_mip_simd_kernel_id kid = (comps == 3u)
					? basist::cHdrMipSimd_L0_F32_RGB_Box2x2x2
					: basist::cHdrMipSimd_L0_F32_RGBA_Box2x2x2;

				for (size_t ci = 0; ci < sizeof(s_l0_cases) / sizeof(s_l0_cases[0]); ci++)
				{
					const uint32_t w = s_l0_cases[ci].w, h = s_l0_cases[ci].h;
					const uint32_t pitch = w + s_l0_cases[ci].extra_pitch;
					const uint32_t align_off = s_l0_cases[ci].align_off;
					const bool y_flip = s_l0_cases[ci].y_flip;
					const uint32_t dw = basisu::maximum<uint32_t>(1, w >> 1);
					const uint32_t dh = basisu::maximum<uint32_t>(1, h >> 1);
					const uint32_t last_tx = w - 2u * (dw - 1u);
					const uint32_t num_2x2 = (last_tx == 2u) ? dw : (dw - 1u);
					const bool expect_simd = simd_active && (num_2x2 >= 2u) && (h >= 2u) && ((dh > 1u) || (h == 2u));

					const size_t texel_bytes = (size_t)comps * sizeof(float);
					const size_t row_bytes = (size_t)pitch * texel_bytes;
					// Exact tight payload extent (no trailing padding past last row's last pixel)
					const size_t payload_bytes = ((size_t)(h - 1u) * pitch + w) * texel_bytes;
					const size_t kSrcGuard = 16u;
					std::vector<uint8_t> raw(kSrcGuard + align_off + payload_bytes + kSrcGuard, 0xA5u);
					uint8_t* pBase = raw.data() + kSrcGuard + align_off;

					// Poison entire payload (including inter-row pitch padding & alpha) with NaN 0x7FFFFFFF first
					for (size_t off = 0; off + 4u <= payload_bytes; off += 4u)
					{
						const uint32_t poison = s_alpha_poisons[(off >> 2) & 3u];
						memcpy(pBase + off, &poison, 4u);
					}

					// Fill RGB samples: mix curated edge values, order-sensitive quadruples, and random HDR/invalid bit patterns
					for (uint32_t y = 0; y < h; y++)
					{
						for (uint32_t x = 0; x < w; x++)
						{
							uint8_t* pPx = pBase + (size_t)y * row_bytes + (size_t)x * texel_bytes;
							for (uint32_t c = 0; c < 3u; c++)
							{
								uint32_t u;
								if ((y < 2u) && (x < 4u) && (w >= 4u) && (h >= 2u))
								{
									// Order-sensitive quadruple at top-left (or bottom-left when y_flip)
									static const uint32_t kOrd[2][4] = {
										{ 0x3F800000u, 0x33800000u, 0x47000000u, 0x3B000000u },
										{ 0x25000000u, 0x25000000u, 0x2C800000u, 0x2C800000u }
									};
									u = kOrd[y][x];
								}
								else if (((x + y * 7u + c) % 5u) == 0u)
								{
									u = s_f32_edges[(x * 3u + y * 5u + c) % (sizeof(s_f32_edges) / sizeof(s_f32_edges[0]))];
								}
								else if (((x + y + c) & 7u) == 0u)
								{
									u = next_u32(); // arbitrary raw 32-bit pattern (includes NaNs/negatives/infs/subnormals)
								}
								else
								{
									u = f32_to_u32(next_hdr_f32());
								}
								memcpy(pPx + (size_t)c * 4u, &u, 4u);
							}
							if (comps == 4u)
							{
								const uint32_t ap = s_alpha_poisons[(x + y) & 3u];
								memcpy(pPx + 12u, &ap, 4u);
							}
						}
					}

					basist::hdrimgxc::level_view lv;
					memset(&lv, 0, sizeof(lv));
					lv.m_pRGB = nullptr;
					lv.m_width = w;
					lv.m_height = h;
					lv.m_pPixels = pBase;
					lv.m_src_width = w;
					lv.m_src_height = h;
					lv.m_texel_bytes = texel_bytes;
					lv.m_row_bytes = row_bytes;
					lv.m_is_half = false;
					lv.m_y_flip = y_flip;
					lv.m_replicate = false;

					const size_t dst_floats = (size_t)dw * dh * 3u;
					std::vector<float> dst_sc(kGuardFloats * 2u + dst_floats, kGuardFloatVal);
					std::vector<float> dst_si(kGuardFloats * 2u + dst_floats, kGuardFloatVal);

					char tag[96];
					snprintf(tag, sizeof(tag), "L0_f32_c%u_%ux%u_p%u_a%u_yf%u", comps, w, h, pitch, align_off, (uint32_t)y_flip);

					transcoder_internal_set_simd(false);
					transcoder_internal_reset_hdr_mip_simd_calls();
					basist::hdrimgxc::downsample(lv, dst_sc.data() + kGuardFloats);
					if (!check_hooks(tag, kid, false)) return false;
					if (!check_float_guards(tag, dst_sc, dst_floats)) return false;

					transcoder_internal_set_simd(true);
					transcoder_internal_reset_hdr_mip_simd_calls();
					basist::hdrimgxc::downsample(lv, dst_si.data() + kGuardFloats);
					if (!check_hooks(tag, kid, expect_simd)) return false;
					if (!check_float_guards(tag, dst_si, dst_floats)) return false;
					if (!compare_float_bufs(tag, dst_sc.data() + kGuardFloats, dst_si.data() + kGuardFloats, dst_floats)) return false;

					// Verify source guard bands untouched
					for (size_t i = 0; i < kSrcGuard; i++)
					{
						if ((raw[i] != 0xA5u) || (raw[kSrcGuard + align_off + payload_bytes + i] != 0xA5u))
						{
							snprintf(msg_buf, sizeof(msg_buf), "%s: source guard bytes corrupted", tag);
							err_msg = msg_buf;
							return false;
						}
					}

					scalar_hash = fnv_bytes(scalar_hash, dst_sc.data() + kGuardFloats, dst_floats * sizeof(float));
					simd_hash = fnv_bytes(simd_hash, dst_si.data() + kGuardFloats, dst_floats * sizeof(float));
				}
			}
		}

		// 4. Level 0 -> Level 1 half_float (3-comp RGB & 4-comp RGBA):
		//    4a. Exhaustive sweep of ALL 65,536 uint16_t half bit patterns through both RGB and RGBA (with NaN alpha & padding)!
		{
			// 256 x 256 = 65,536 pixels; place every uint16_t value 0..65535 into R, shifted by 17 into G, shifted by 31337 into B.
			// Use a 128x512 or 256x256 buffer? 256x256 has 65,536 pixels -> 128x128 output = 49,152 floats (super fast, <1 ms!).
			// Even better: also put each value x repeated in a 2x2 block of a 256x512 (wait: 512x256 -> 256x128 = 32768 blocks -> 512x512 -> 65536 blocks)
			// so every single one of the 65,536 half values is tested in isolation (solid 2x2) AND mixed!
			const uint32_t w = 512u, h = 512u; // 256x256 = 65,536 output 2x2 boxes!
			const uint32_t dw = 256u, dh = 256u;
			const size_t dst_floats = (size_t)dw * dh * 3u;

			for (uint32_t comps = 3u; comps <= 4u; comps++)
			{
				const basist::hdr_mip_simd_kernel_id kid = (comps == 3u)
					? basist::cHdrMipSimd_L0_F16_RGB_Box2x2x2
					: basist::cHdrMipSimd_L0_F16_RGBA_Box2x2x2;
				const uint32_t pitch = w + 3u;
				const size_t texel_bytes = (size_t)comps * sizeof(basist::half_float);
				const size_t row_bytes = (size_t)pitch * texel_bytes;
				const size_t payload_bytes = ((size_t)(h - 1u) * pitch + w) * texel_bytes;
				const uint32_t align_off = (comps == 3u) ? 1u : 3u;
				std::vector<uint8_t> raw(align_off + payload_bytes, 0xFFu); // poisons padding & alpha with 0xFFFF (neg NaN)
				uint8_t* pBase = raw.data() + align_off;

				for (uint32_t oy = 0; oy < dh; oy++)
				{
					for (uint32_t ox = 0; ox < dw; ox++)
					{
						const uint32_t idx = oy * dw + ox; // 0..65535
						const basist::half_float hR = (basist::half_float)idx;
						const basist::half_float hG = (basist::half_float)((idx * 257u + 13u) & 0xFFFFu);
						const basist::half_float hB = (basist::half_float)(0xFFFFu - idx);
						const basist::half_float hA = (idx & 1u) ? (basist::half_float)0x7FFFu : (basist::half_float)0x7C01u;
						const basist::half_float px4[4] = { hR, hG, hB, hA };
						for (uint32_t dy = 0; dy < 2u; dy++)
						{
							for (uint32_t dx = 0; dx < 2u; dx++)
							{
								uint8_t* pPx = pBase + (size_t)(oy * 2u + dy) * row_bytes + (size_t)(ox * 2u + dx) * texel_bytes;
								// Make R solid (exact single-value check for all 65,536 halfs!), G/B varied across the 2x2 taps
								basist::half_float t[4] = { px4[0], (basist::half_float)((px4[1] + dy * 7u + dx * 3u) & 0xFFFFu),
									(basist::half_float)((px4[2] ^ (dy * 0x1234u + dx * 0x4321u)) & 0xFFFFu), px4[3] };
								memcpy(pPx, t, texel_bytes);
							}
						}
					}
				}

				basist::hdrimgxc::level_view lv;
				memset(&lv, 0, sizeof(lv));
				lv.m_pRGB = nullptr;
				lv.m_width = w;
				lv.m_height = h;
				lv.m_pPixels = pBase;
				lv.m_src_width = w;
				lv.m_src_height = h;
				lv.m_texel_bytes = texel_bytes;
				lv.m_row_bytes = row_bytes;
				lv.m_is_half = true;
				lv.m_y_flip = (comps == 4u);
				lv.m_replicate = false;

				std::vector<float> dst_sc(kGuardFloats * 2u + dst_floats, kGuardFloatVal);
				std::vector<float> dst_si(kGuardFloats * 2u + dst_floats, kGuardFloatVal);

				char tag[64];
				snprintf(tag, sizeof(tag), "L0_f16_exhaustive_c%u", comps);

				transcoder_internal_set_simd(false);
				transcoder_internal_reset_hdr_mip_simd_calls();
				basist::hdrimgxc::downsample(lv, dst_sc.data() + kGuardFloats);
				if (!check_hooks(tag, kid, false)) return false;
				if (!check_float_guards(tag, dst_sc, dst_floats)) return false;

				transcoder_internal_set_simd(true);
				transcoder_internal_reset_hdr_mip_simd_calls();
				basist::hdrimgxc::downsample(lv, dst_si.data() + kGuardFloats);
				if (!check_hooks(tag, kid, simd_active)) return false;
				if (!check_float_guards(tag, dst_si, dst_floats)) return false;
				if (!compare_float_bufs(tag, dst_sc.data() + kGuardFloats, dst_si.data() + kGuardFloats, dst_floats)) return false;

				scalar_hash = fnv_bytes(scalar_hash, dst_sc.data() + kGuardFloats, dst_floats * sizeof(float));
				simd_hash = fnv_bytes(simd_hash, dst_si.data() + kGuardFloats, dst_floats * sizeof(float));
			}

			// 4b. Tight-buffer odd/even/edge sizes & all align_off 0..3 for half_float RGB & RGBA (verifies zero OOB read past 24/32 bytes!)
			struct f16_sz { uint32_t w, h, extra_pitch, align_off; bool y_flip; };
			static const f16_sz s_f16_cases[] = {
				{ 1, 1, 0, 0, false }, { 2, 2, 0, 1, true }, { 3, 3, 0, 2, false },
				{ 4, 2, 0, 3, true }, { 5, 5, 0, 1, false }, { 6, 4, 0, 2, true },
				{ 7, 5, 0, 3, false }, { 15, 13, 5, 1, true }, { 63, 37, 0, 2, false }
			};
			for (uint32_t comps = 3u; comps <= 4u; comps++)
			{
				const basist::hdr_mip_simd_kernel_id kid = (comps == 3u)
					? basist::cHdrMipSimd_L0_F16_RGB_Box2x2x2
					: basist::cHdrMipSimd_L0_F16_RGBA_Box2x2x2;
				for (size_t ci = 0; ci < sizeof(s_f16_cases) / sizeof(s_f16_cases[0]); ci++)
				{
					const uint32_t w2 = s_f16_cases[ci].w, h2 = s_f16_cases[ci].h;
					const uint32_t pitch = w2 + s_f16_cases[ci].extra_pitch;
					const uint32_t align_off = s_f16_cases[ci].align_off;
					const bool y_flip = s_f16_cases[ci].y_flip;
					const uint32_t dw2 = basisu::maximum<uint32_t>(1, w2 >> 1);
					const uint32_t dh2 = basisu::maximum<uint32_t>(1, h2 >> 1);
					const uint32_t last_tx = w2 - 2u * (dw2 - 1u);
					const uint32_t num_2x2 = (last_tx == 2u) ? dw2 : (dw2 - 1u);
					const bool expect_simd = simd_active && (num_2x2 >= 2u) && (h2 >= 2u) && ((dh2 > 1u) || (h2 == 2u));

					const size_t texel_bytes = (size_t)comps * sizeof(basist::half_float);
					const size_t row_bytes = (size_t)pitch * texel_bytes;
					const size_t payload_bytes = ((size_t)(h2 - 1u) * pitch + w2) * texel_bytes;
					// Exact tight heap allocation (ASan catches any 1-byte over-read!)
					std::vector<uint8_t> raw(align_off + payload_bytes);
					uint8_t* pBase = raw.data() + align_off;
					for (size_t i = 0; i < payload_bytes; i++)
						pBase[i] = (uint8_t)(next_u32() >> 24);

					basist::hdrimgxc::level_view lv;
					memset(&lv, 0, sizeof(lv));
					lv.m_pRGB = nullptr;
					lv.m_width = w2;
					lv.m_height = h2;
					lv.m_pPixels = pBase;
					lv.m_src_width = w2;
					lv.m_src_height = h2;
					lv.m_texel_bytes = texel_bytes;
					lv.m_row_bytes = row_bytes;
					lv.m_is_half = true;
					lv.m_y_flip = y_flip;
					lv.m_replicate = false;

					const size_t nfloats = (size_t)dw2 * dh2 * 3u;
					std::vector<float> dst_sc(kGuardFloats * 2u + nfloats, kGuardFloatVal);
					std::vector<float> dst_si(kGuardFloats * 2u + nfloats, kGuardFloatVal);

					char tag[96];
					snprintf(tag, sizeof(tag), "L0_f16_c%u_%ux%u_p%u_a%u_yf%u", comps, w2, h2, pitch, align_off, (uint32_t)y_flip);

					transcoder_internal_set_simd(false);
					transcoder_internal_reset_hdr_mip_simd_calls();
					basist::hdrimgxc::downsample(lv, dst_sc.data() + kGuardFloats);
					if (!check_hooks(tag, kid, false)) return false;
					if (!check_float_guards(tag, dst_sc, nfloats)) return false;

					transcoder_internal_set_simd(true);
					transcoder_internal_reset_hdr_mip_simd_calls();
					basist::hdrimgxc::downsample(lv, dst_si.data() + kGuardFloats);
					if (!check_hooks(tag, kid, expect_simd)) return false;
					if (!check_float_guards(tag, dst_si, nfloats)) return false;
					if (!compare_float_bufs(tag, dst_sc.data() + kGuardFloats, dst_si.data() + kGuardFloats, nfloats)) return false;

					scalar_hash = fnv_bytes(scalar_hash, dst_sc.data() + kGuardFloats, nfloats * sizeof(float));
					simd_hash = fnv_bytes(simd_hash, dst_si.data() + kGuardFloats, nfloats * sizeof(float));
				}
			}
		}

		// 5. Level 0 -> Level 1 div4 fix-up fallback (m_width != m_src_width): must stay 100% scalar (0 SIMD hooks) and match.
		{
			const uint32_t src_w = 7u, src_h = 5u, div4_w = 8u, div4_h = 8u;
			std::vector<float> src_f((size_t)src_w * src_h * 3u);
			for (size_t i = 0; i < src_f.size(); i++)
				src_f[i] = next_hdr_f32();

			for (uint32_t rep = 0; rep < 2u; rep++)
			{
				basist::hdrimgxc::level_view lv;
				memset(&lv, 0, sizeof(lv));
				lv.m_pRGB = nullptr;
				lv.m_width = div4_w;
				lv.m_height = div4_h;
				lv.m_pPixels = reinterpret_cast<const uint8_t*>(src_f.data());
				lv.m_src_width = src_w;
				lv.m_src_height = src_h;
				lv.m_texel_bytes = 12u;
				lv.m_row_bytes = (size_t)src_w * 12u;
				lv.m_is_half = false;
				lv.m_y_flip = (rep != 0);
				lv.m_replicate = (rep != 0);

				const size_t nfloats = (size_t)(div4_w >> 1) * (div4_h >> 1) * 3u;
				std::vector<float> dst_sc(nfloats, 0.0f);
				std::vector<float> dst_si(nfloats, 0.0f);

				transcoder_internal_set_simd(false);
				transcoder_internal_reset_hdr_mip_simd_calls();
				basist::hdrimgxc::downsample(lv, dst_sc.data());
				if (!check_hooks("L0_div4_off", basist::cHdrMipSimd_L0_F32_RGB_Box2x2x2, false)) return false;

				transcoder_internal_set_simd(true);
				transcoder_internal_reset_hdr_mip_simd_calls();
				basist::hdrimgxc::downsample(lv, dst_si.data());
				if (!check_hooks("L0_div4_on", basist::cHdrMipSimd_L0_F32_RGB_Box2x2x2, false)) return false;
				if (!compare_float_bufs("L0_div4", dst_sc.data(), dst_si.data(), nfloats)) return false;

				scalar_hash = fnv_bytes(scalar_hash, dst_sc.data(), nfloats * sizeof(float));
				simd_hash = fnv_bytes(simd_hash, dst_si.data(), nfloats * sizeof(float));
			}
		}

		// Verify deterministic hash matches between SIMD and scalar on all non-x87 builds
		if (!relax_x87 && (scalar_hash != simd_hash))
		{
			snprintf(msg_buf, sizeof(msg_buf), "hdr_mip_box_exact deterministic hash mismatch: scalar=0x%016llx simd=0x%016llx",
				(unsigned long long)scalar_hash, (unsigned long long)simd_hash);
			err_msg = msg_buf;
			return false;
		}
		out_mip_hash = simd_active ? simd_hash : scalar_hash;

		// 6. Tight zero-trailing-guard heap ASan checks for L0_F32_RGB & L0_F32_RGBA (0 trailing bytes past the last
		//    SIMD-read float so ASan places its redzone immediately after the final pixel on w%4==0, h%2==0).
		{
			struct tight_f32_case { uint32_t w, h, align_off; bool y_flip; };
			static const tight_f32_case s_tight_f32[] = {
				{ 4u, 2u, 0u, false },
				{ 4u, 2u, 3u, true  },
				{ 16u, 12u, 1u, false },
				{ 16u, 12u, 2u, true  }
			};
			for (uint32_t comps = 3u; comps <= 4u; comps++)
			{
				const basist::hdr_mip_simd_kernel_id kid = (comps == 3u)
					? basist::cHdrMipSimd_L0_F32_RGB_Box2x2x2
					: basist::cHdrMipSimd_L0_F32_RGBA_Box2x2x2;
				for (size_t ti = 0; ti < sizeof(s_tight_f32) / sizeof(s_tight_f32[0]); ti++)
				{
					const uint32_t tw = s_tight_f32[ti].w, th = s_tight_f32[ti].h;
					const uint32_t align_off = s_tight_f32[ti].align_off;
					const bool y_flip = s_tight_f32[ti].y_flip;
					const size_t tb = (size_t)comps * sizeof(float);
					const size_t rb = (size_t)tw * tb;
					const size_t payload_bytes = (size_t)th * rb;
					// Exact tight allocation: zero trailing guard bytes past the final float!
					std::vector<uint8_t> tight_raw(align_off + payload_bytes);
					uint8_t* pBase = tight_raw.data() + align_off;
					for (uint32_t y = 0; y < th; y++)
					{
						for (uint32_t x = 0; x < tw; x++)
						{
							uint8_t* pPx = pBase + (size_t)y * rb + (size_t)x * tb;
							for (uint32_t c = 0; c < 3u; c++)
							{
								const uint32_t u = f32_to_u32(next_hdr_f32());
								memcpy(pPx + (size_t)c * 4u, &u, 4u);
							}
							if (comps == 4u)
							{
								const uint32_t nan_a = 0x7FFFFFFFu;
								memcpy(pPx + 12u, &nan_a, 4u);
							}
						}
					}

					basist::hdrimgxc::level_view lv;
					memset(&lv, 0, sizeof(lv));
					lv.m_pRGB = nullptr;
					lv.m_width = tw;
					lv.m_height = th;
					lv.m_pPixels = pBase;
					lv.m_src_width = tw;
					lv.m_src_height = th;
					lv.m_texel_bytes = tb;
					lv.m_row_bytes = rb;
					lv.m_is_half = false;
					lv.m_y_flip = y_flip;
					lv.m_replicate = false;

					const size_t nfloats = (size_t)(tw >> 1) * (th >> 1) * 3u;
					std::vector<float> dst_sc(kGuardFloats * 2u + nfloats, kGuardFloatVal);
					std::vector<float> dst_si(kGuardFloats * 2u + nfloats, kGuardFloatVal);

					char tag[96];
					snprintf(tag, sizeof(tag), "L0_f32_tight_c%u_%ux%u_a%u_yf%u", comps, tw, th, align_off, (uint32_t)y_flip);

					transcoder_internal_set_simd(false);
					transcoder_internal_reset_hdr_mip_simd_calls();
					basist::hdrimgxc::downsample(lv, dst_sc.data() + kGuardFloats);
					if (!check_hooks(tag, kid, false)) return false;
					if (!check_float_guards(tag, dst_sc, nfloats)) return false;

					transcoder_internal_set_simd(true);
					transcoder_internal_reset_hdr_mip_simd_calls();
					basist::hdrimgxc::downsample(lv, dst_si.data() + kGuardFloats);
					if (!check_hooks(tag, kid, simd_active)) return false;
					if (!check_float_guards(tag, dst_si, nfloats)) return false;
					if (!compare_float_bufs(tag, dst_sc.data() + kGuardFloats, dst_si.data() + kGuardFloats, nfloats)) return false;
				}
			}
		}

		// 7. Single-axis div4 fallback checks: 8x5 -> 8x8 (only m_height != m_src_height) and 7x8 -> 8x8 (only m_width != m_src_width)
		//    must both stay 100% scalar (0 SIMD hooks) and match bit-for-bit.
		{
			struct div4_1axis { uint32_t sw, sh, dw4, dh4; };
			static const div4_1axis s_div4_1axis[] = {
				{ 8u, 5u, 8u, 8u },
				{ 7u, 8u, 8u, 8u }
			};
			for (size_t di = 0; di < sizeof(s_div4_1axis) / sizeof(s_div4_1axis[0]); di++)
			{
				const uint32_t sw = s_div4_1axis[di].sw, sh = s_div4_1axis[di].sh;
				const uint32_t dw4 = s_div4_1axis[di].dw4, dh4 = s_div4_1axis[di].dh4;
				std::vector<float> src_f((size_t)sw * sh * 3u);
				for (size_t i = 0; i < src_f.size(); i++)
					src_f[i] = next_hdr_f32();

				for (uint32_t rep = 0; rep < 2u; rep++)
				{
					basist::hdrimgxc::level_view lv;
					memset(&lv, 0, sizeof(lv));
					lv.m_pRGB = nullptr;
					lv.m_width = dw4;
					lv.m_height = dh4;
					lv.m_pPixels = reinterpret_cast<const uint8_t*>(src_f.data());
					lv.m_src_width = sw;
					lv.m_src_height = sh;
					lv.m_texel_bytes = 12u;
					lv.m_row_bytes = (size_t)sw * 12u;
					lv.m_is_half = false;
					lv.m_y_flip = (rep != 0);
					lv.m_replicate = (rep != 0);

					const size_t nfloats = (size_t)(dw4 >> 1) * (dh4 >> 1) * 3u;
					std::vector<float> dst_sc(nfloats, 0.0f);
					std::vector<float> dst_si(nfloats, 0.0f);

					char tag[64];
					snprintf(tag, sizeof(tag), "L0_div4_1axis_%ux%u_to_%ux%u_r%u", sw, sh, dw4, dh4, rep);

					transcoder_internal_set_simd(false);
					transcoder_internal_reset_hdr_mip_simd_calls();
					basist::hdrimgxc::downsample(lv, dst_sc.data());
					if (!check_hooks(tag, basist::cHdrMipSimd_L0_F32_RGB_Box2x2x2, false)) return false;

					transcoder_internal_set_simd(true);
					transcoder_internal_reset_hdr_mip_simd_calls();
					basist::hdrimgxc::downsample(lv, dst_si.data());
					if (!check_hooks(tag, basist::cHdrMipSimd_L0_F32_RGB_Box2x2x2, false)) return false;
					if (!compare_float_bufs(tag, dst_sc.data(), dst_si.data(), nfloats)) return false;
				}
			}
		}

		// Extra full-mode randomized stress sweep (not folded into out_mip_hash so quick & --full print the exact same cross-platform hash!)
		if (full_mode)
		{
			for (uint32_t iter = 0; iter < 16u; iter++)
			{
				const uint32_t w = 64u + (next_u32() % 193u);
				const uint32_t h = 32u + (next_u32() % 97u);
				const uint32_t dw = w >> 1, dh = h >> 1;
				const size_t nfloats = (size_t)dw * dh * 3u;
				const bool is_half = (iter & 1u) != 0;
				const uint32_t comps = (iter & 2u) ? 4u : 3u;
				const bool y_flip = (iter & 4u) != 0;
				const uint32_t pitch = w + (iter % 7u);
				const size_t tb = (size_t)comps * (is_half ? 2u : 4u);
				const size_t rb = (size_t)pitch * tb;
				const size_t bytes_len = ((size_t)(h - 1u) * pitch + w) * tb;
				std::vector<uint8_t> raw(bytes_len);
				for (size_t i = 0; i < bytes_len; i++)
					raw[i] = (uint8_t)(next_u32() >> 24);

				basist::hdrimgxc::level_view lv;
				memset(&lv, 0, sizeof(lv));
				lv.m_pPixels = raw.data();
				lv.m_width = w; lv.m_height = h;
				lv.m_src_width = w; lv.m_src_height = h;
				lv.m_texel_bytes = tb; lv.m_row_bytes = rb;
				lv.m_is_half = is_half; lv.m_y_flip = y_flip;

				std::vector<float> dst_sc(nfloats), dst_si(nfloats);
				transcoder_internal_set_simd(false);
				basist::hdrimgxc::downsample(lv, dst_sc.data());
				transcoder_internal_set_simd(true);
				basist::hdrimgxc::downsample(lv, dst_si.data());
				if (!compare_float_bufs("full_stress", dst_sc.data(), dst_si.data(), nfloats)) return false;
			}
		}

		return true;
#else
		(void)full_mode;
		(void)allow_x87_1ulp;
		(void)err_msg;
		return true;
#endif
	}
}

#if BASISD_SUPPORT_IMAGE_DECODER_LIBJXL
namespace at
{
	// image/jxl/runner (at_image.cpp): the image transcoder's JxlParallelRunner over a job pool, called directly with test init/func callbacks
	// (libjxl's typedefs spelled out, so at_image.cpp needn't include jxl/ headers).
	int jxl_internal_runner(basist::transcoder_job_pool* pPool, void* pJpegxl_opaque, int (*pInit)(void*, size_t), void (*pFunc)(void*, uint32_t, size_t), uint32_t start_range, uint32_t end_range)
	{
		basist::imgxc::jxl_runner_ctx ctx(pPool);
		return basist::imgxc::jxl_runner(&ctx, pJpegxl_opaque, pInit, pFunc, start_range, end_range);
	}

	// A nested Run on the same runner context (from inside init()): returns the inner call's code (expected JXL_PARALLEL_RET_RUNNER_ERROR, -1) via
	// *pInner, and the outer call's code.
	struct jxl_nest { basist::imgxc::jxl_runner_ctx* m_pCtx; int m_inner; };
	static int jxl_nest_init(void* p, size_t)
	{
		jxl_nest* pN = static_cast<jxl_nest*>(p);
		pN->m_inner = basist::imgxc::jxl_runner(pN->m_pCtx, nullptr, [](void*, size_t) -> int { return 0; }, [](void*, uint32_t, size_t) {}, 0, 4);
		return 0;
	}
	int jxl_internal_runner_nested(basist::transcoder_job_pool* pPool, int* pInner)
	{
		basist::imgxc::jxl_runner_ctx ctx(pPool);
		jxl_nest n = { &ctx, 12345 };
		const int outer = basist::imgxc::jxl_runner(&ctx, &n, jxl_nest_init, [](void*, uint32_t, size_t) {}, 0, 4);
		*pInner = n.m_inner;
		// After the outer call the context is free again.
		const int again = basist::imgxc::jxl_runner(&ctx, nullptr, [](void*, size_t) -> int { return 0; }, [](void*, uint32_t, size_t) {}, 0, 4);
		return (again == 0) ? outer : -100;
	}
}
#endif

namespace at
{
	// Exhaustive brute-force oracle + exact SHA-256 regression guard for the loop-inverted
	// transcoder init tables: BC7 mode 6 (777.1), BC7 mode 5 (777), BC1 single-color (5/6-bit, sel 0/1),
	// and ASTC single-color (48x48 sel 1 & 48 sel 0).
	// Keep in sync with the #if BASISU_DEBUG_CHECKS FNV-1a-64 asserts in transcoder/basisu_transcoder.cpp
	// (prepare_bc1_single_color_table callers, transcoder_init_astc, and uastc_init).
	bool transcoder_internal_verify_init_tables(std::string& err_msg)
	{
		BASISU_NOTE_UNUSED(err_msg);

#if BASISD_SUPPORT_UASTC || BASISD_SUPPORT_DXT1 || BASISD_SUPPORT_ASTC
		// Minimal self-contained FIPS 180-4 SHA-256
		struct sha256_ctx
		{
			uint32_t h[8];
			uint64_t bits;
			uint8_t buf[64];
			size_t buf_len;

			static inline uint32_t rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32u - n)); }

			void init()
			{
				h[0] = 0x6a09e667u; h[1] = 0xbb67ae85u; h[2] = 0x3c6ef372u; h[3] = 0xa54ff53au;
				h[4] = 0x510e527fu; h[5] = 0x9b05688cu; h[6] = 0x1f83d9abu; h[7] = 0x5be0cd19u;
				bits = 0;
				buf_len = 0;
			}

			void transform(const uint8_t block[64])
			{
				static const uint32_t K[64] = {
					0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
					0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
					0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
					0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
					0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
					0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
					0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
					0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u
				};
				uint32_t w[64];
				for (int i = 0; i < 16; i++)
					w[i] = ((uint32_t)block[i * 4] << 24) | ((uint32_t)block[i * 4 + 1] << 16) | ((uint32_t)block[i * 4 + 2] << 8) | block[i * 4 + 3];
				for (int i = 16; i < 64; i++)
				{
					const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
					const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
					w[i] = w[i - 16] + s0 + w[i - 7] + s1;
				}
				uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
				for (int i = 0; i < 64; i++)
				{
					const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
					const uint32_t ch = (e & f) ^ ((~e) & g);
					const uint32_t temp1 = hh + S1 + ch + K[i] + w[i];
					const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
					const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
					const uint32_t temp2 = S0 + maj;
					hh = g; g = f; f = e; e = d + temp1;
					d = c; c = b; b = a; a = temp1 + temp2;
				}
				h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
			}

			void update(const void* data, size_t len)
			{
				const uint8_t* p = static_cast<const uint8_t*>(data);
				bits += static_cast<uint64_t>(len) * 8ULL;
				while (len > 0)
				{
					const size_t take = basisu::minimum(len, static_cast<size_t>(64 - buf_len));
					memcpy(buf + buf_len, p, take);
					buf_len += take;
					p += take;
					len -= take;
					if (buf_len == 64) { transform(buf); buf_len = 0; }
				}
			}

			std::string final_hex()
			{
				buf[buf_len++] = 0x80;
				if (buf_len > 56)
				{
					memset(buf + buf_len, 0, 64 - buf_len);
					transform(buf);
					buf_len = 0;
				}
				memset(buf + buf_len, 0, 56 - buf_len);
				for (int i = 0; i < 8; i++)
					buf[56 + i] = static_cast<uint8_t>((bits >> (56 - i * 8)) & 0xFF);
				transform(buf);
				char out[65];
				for (int i = 0; i < 8; i++)
					snprintf(out + i * 8, 9, "%08x", h[i]);
				out[64] = '\0';
				return std::string(out);
			}
		};

		auto sha256_raw = [](const void* data, size_t len) -> std::string
		{
			sha256_ctx ctx;
			ctx.init();
			ctx.update(data, len);
			return ctx.final_hex();
		};
#endif

#if BASISD_SUPPORT_UASTC
		// 1. BC7 Mode 6 (777.1) & Mode 5 (777) brute-force oracle + exact SHA-256
		{
			auto sha256_update_endpoint_err = [](sha256_ctx& ctx, const basist::endpoint_err& e)
			{
				uint8_t b[4] = {
					static_cast<uint8_t>(e.m_error & 0xFF),
					static_cast<uint8_t>(e.m_error >> 8),
					e.m_lo,
					e.m_hi
				};
				ctx.update(b, 4);
			};

			basist::endpoint_err ref_m6[256][2];
			for (int c = 0; c < 256; c++)
			{
				for (uint32_t lp = 0; lp < 2; lp++)
				{
					basist::endpoint_err best;
					best.m_error = UINT16_MAX;
					best.m_lo = 0;
					best.m_hi = 0;
					for (uint32_t l = 0; l < 128; l++)
					{
						const uint32_t low = (l << 1) | lp;
						for (uint32_t h = 0; h < 128; h++)
						{
							const uint32_t high = (h << 1) | lp;
							const int k = (low * (64 - basist::g_bc7_weights4[basist::BC7ENC_MODE_6_OPTIMAL_INDEX]) +
								high * basist::g_bc7_weights4[basist::BC7ENC_MODE_6_OPTIMAL_INDEX] + 32) >> 6;
							const int err = (k - c) * (k - c);
							if (err < best.m_error)
							{
								best.m_error = static_cast<uint16_t>(err);
								best.m_lo = static_cast<uint8_t>(l);
								best.m_hi = static_cast<uint8_t>(h);
							}
						}
					}
					ref_m6[c][lp] = best;
				}
			}

			for (int c = 0; c < 256; c++)
			{
				for (int lp = 0; lp < 2; lp++)
				{
					const auto& a = basist::g_bc7_mode_6_optimal_endpoints[c][lp];
					const auto& b = ref_m6[c][lp];
					if ((a.m_error != b.m_error) || (a.m_lo != b.m_lo) || (a.m_hi != b.m_hi))
					{
						err_msg = "g_bc7_mode_6_optimal_endpoints mismatch at c=" + std::to_string(c) + " lp=" + std::to_string(lp);
						return false;
					}
				}
			}
			sha256_ctx ctx6;
			ctx6.init();
			for (int c = 0; c < 256; c++)
				for (int lp = 0; lp < 2; lp++)
					sha256_update_endpoint_err(ctx6, basist::g_bc7_mode_6_optimal_endpoints[c][lp]);
			const std::string h6 = ctx6.final_hex();
			if (h6 != "911433fec63f36bfcb129dc1de4be674dd82e444068be5f67a67d2c5cad12ae4")
			{
				err_msg = "g_bc7_mode_6_optimal_endpoints SHA-256 mismatch: got " + h6;
				return false;
			}

			basist::endpoint_err ref_m5[256];
			for (int c = 0; c < 256; c++)
			{
				basist::endpoint_err best;
				best.m_error = UINT16_MAX;
				best.m_lo = 0;
				best.m_hi = 0;
				for (uint32_t l = 0; l < 128; l++)
				{
					const uint32_t low = (l << 1) | (l >> 6);
					for (uint32_t h = 0; h < 128; h++)
					{
						const uint32_t high = (h << 1) | (h >> 6);
						const int k = (low * (64 - basist::g_bc7_weights2[basist::BC7ENC_MODE_5_OPTIMAL_INDEX]) +
							high * basist::g_bc7_weights2[basist::BC7ENC_MODE_5_OPTIMAL_INDEX] + 32) >> 6;
						const int err = (k - c) * (k - c);
						if (err < best.m_error)
						{
							best.m_error = static_cast<uint16_t>(err);
							best.m_lo = static_cast<uint8_t>(l);
							best.m_hi = static_cast<uint8_t>(h);
						}
					}
				}
				ref_m5[c] = best;
			}

			for (int c = 0; c < 256; c++)
			{
				const auto& a = basist::g_bc7_mode_5_optimal_endpoints[c];
				const auto& b = ref_m5[c];
				if ((a.m_error != b.m_error) || (a.m_lo != b.m_lo) || (a.m_hi != b.m_hi))
				{
					err_msg = "g_bc7_mode_5_optimal_endpoints mismatch at c=" + std::to_string(c);
					return false;
				}
			}
			sha256_ctx ctx5;
			ctx5.init();
			for (int c = 0; c < 256; c++)
				sha256_update_endpoint_err(ctx5, basist::g_bc7_mode_5_optimal_endpoints[c]);
			const std::string h5 = ctx5.final_hex();
			if (h5 != "98457dcaa4160c9cf925c2b9652790dd66b5968080f4e21b6b39dd14c26cc24c")
			{
				err_msg = "g_bc7_mode_5_optimal_endpoints SHA-256 mismatch: got " + h5;
				return false;
			}
		}
#endif

#if BASISD_SUPPORT_DXT1 || BASISD_SUPPORT_UASTC
		// 2. BC1 single-color tables brute-force oracle + exact SHA-256
		{
			auto ref_bc1 = [](basist::bc1_match_entry* pTable, const uint8_t* pExpand, int size0, int size1, int sel)
			{
				for (int i = 0; i < 256; i++)
				{
					if (sel == 1)
					{
						int best_e10 = 1000000;
						int best_score = 1000000000;
						for (int lo = 0; lo < size0; lo++)
						{
							for (int hi = 0; hi < size1; hi++)
							{
								const int lo_e = pExpand[lo], hi_e = pExpand[hi];
								const int spr = basisu::iabs(hi_e - lo_e);
								if (spr > 33) continue;
								const int e10 = basisu::iabs(((hi_e * 2 + lo_e) / 3) - i);
								if (e10 > best_e10) continue;
								const int e9 = basisu::iabs(((hi_e * 2 + lo_e + 1) / 3) - i);
								int nv;
								if (size1 == 32)
									nv = ((hi * 2 + lo) * 22) >> 3;
								else
								{
									const int diff = lo_e - hi_e;
									const int d4 = ((diff + 256) >> 2) - 64;
									nv = hi_e + (((80 * diff + d4 + 128 + 65536) >> 8) - 256);
								}
								const int env = basisu::iabs(nv - i);
								const int eamd = basisu::iabs(((43 * hi_e + 21 * lo_e + 32) >> 6) - i);
								const int eint = basisu::iabs(((171 * hi_e + 85 * lo_e + 128) >> 8) - i);
								const int score = (e10 * e10 + e9 * e9 + env * env + eamd * eamd + eint * eint) * 1000 + spr;
								if ((e10 < best_e10) || (score < best_score))
								{
									pTable[i].m_hi = static_cast<uint8_t>(hi);
									pTable[i].m_lo = static_cast<uint8_t>(lo);
									best_e10 = e10;
									best_score = score;
								}
							}
						}
					}
					else
					{
						int lowest_e = 256;
						for (int lo = 0; lo < size0; lo++)
						{
							for (int hi = 0; hi < size1; hi++)
							{
								const int e = basisu::iabs(pExpand[hi] - i);
								if (e < lowest_e)
								{
									pTable[i].m_hi = static_cast<uint8_t>(hi);
									pTable[i].m_lo = static_cast<uint8_t>(lo);
									lowest_e = e;
								}
							}
						}
					}
				}
			};

			uint8_t expand5[32], expand6[64];
			for (int i = 0; i < 32; i++) expand5[i] = static_cast<uint8_t>((i << 3) | (i >> 2));
			for (int i = 0; i < 64; i++) expand6[i] = static_cast<uint8_t>((i << 2) | (i >> 4));

			basist::bc1_match_entry ref5_1[256], ref5_0[256], ref6_1[256], ref6_0[256];
			ref_bc1(ref5_1, expand5, 32, 32, 1);
			ref_bc1(ref5_0, expand5, 1, 32, 0);
			ref_bc1(ref6_1, expand6, 64, 64, 1);
			ref_bc1(ref6_0, expand6, 1, 64, 0);

			if (memcmp(basist::g_bc1_match5_equals_1, ref5_1, sizeof(ref5_1)) != 0 ||
				sha256_raw(basist::g_bc1_match5_equals_1, sizeof(ref5_1)) != "c102603b0b14ad52dc26e2fdcf8bebaa029136a71ecec8582814e6f4038d2d9e")
			{
				err_msg = "g_bc1_match5_equals_1 mismatch";
				return false;
			}
			if (memcmp(basist::g_bc1_match5_equals_0, ref5_0, sizeof(ref5_0)) != 0 ||
				sha256_raw(basist::g_bc1_match5_equals_0, sizeof(ref5_0)) != "d4294c7f043c68c7406b1ac4d2ca1e7c1c332118b7f3b7cff23415e18d186b9c")
			{
				err_msg = "g_bc1_match5_equals_0 mismatch";
				return false;
			}
			if (memcmp(basist::g_bc1_match6_equals_1, ref6_1, sizeof(ref6_1)) != 0 ||
				sha256_raw(basist::g_bc1_match6_equals_1, sizeof(ref6_1)) != "8642c1f08ecfdda97c835e72a0161ae025a1956da960e1a4f9848f4c50acbac4")
			{
				err_msg = "g_bc1_match6_equals_1 mismatch";
				return false;
			}
			if (memcmp(basist::g_bc1_match6_equals_0, ref6_0, sizeof(ref6_0)) != 0 ||
				sha256_raw(basist::g_bc1_match6_equals_0, sizeof(ref6_0)) != "42f43b62073db4429e431a1b7daf9ef4ed5ced040c5ea5f7cafc115c6b4e7d03")
			{
				err_msg = "g_bc1_match6_equals_0 mismatch";
				return false;
			}
		}
#endif

#if BASISD_SUPPORT_ASTC
		// 3. ASTC 48x48 single-color tables brute-force oracle + exact SHA-256
		{
			struct astc_sc1 { uint8_t m_lo, m_hi; } ref_sc1[256];
			uint8_t ref_sc0[256];

			for (int i = 0; i < 256; i++)
			{
				int lowest_e = INT_MAX;
				for (int lo = 0; lo < 48; lo++)
				{
					for (int hi = 0; hi < 48; hi++)
					{
						const int lo_v = basist::g_ise_to_unquant[lo];
						const int hi_v = basist::g_ise_to_unquant[hi];
						const int l = lo_v | (lo_v << 8);
						const int h = hi_v | (hi_v << 8);
						const int v = ((l * (64 - 21) + (h * 21) + 32) / 64) >> 8;
						const int e = abs(v - i);
						if (e < lowest_e)
						{
							ref_sc1[i].m_hi = static_cast<uint8_t>(hi);
							ref_sc1[i].m_lo = static_cast<uint8_t>(lo);
							lowest_e = e;
						}
					}
				}
			}
			for (int i = 0; i < 256; i++)
			{
				int lowest_e = INT_MAX;
				for (int lo = 0; lo < 48; lo++)
				{
					const int e = abs(static_cast<int>(basist::g_ise_to_unquant[lo]) - i);
					if (e < lowest_e)
					{
						ref_sc0[i] = static_cast<uint8_t>(lo);
						lowest_e = e;
					}
				}
			}

			if (memcmp(basist::g_astc_single_color_encoding_1, ref_sc1, sizeof(ref_sc1)) != 0 ||
				sha256_raw(basist::g_astc_single_color_encoding_1, sizeof(ref_sc1)) != "0e9a3477615e7e9d14e31a37a3f81835deb33eb632584508ec00651d6ec7c80d")
			{
				err_msg = "g_astc_single_color_encoding_1 mismatch";
				return false;
			}
			if (memcmp(basist::g_astc_single_color_encoding_0, ref_sc0, sizeof(ref_sc0)) != 0 ||
				sha256_raw(basist::g_astc_single_color_encoding_0, sizeof(ref_sc0)) != "b29603a88e1464604cc65e23d1f9fc4553cf50f7bae4ef21ab49c58344cfe442")
			{
				err_msg = "g_astc_single_color_encoding_0 mismatch";
				return false;
			}
		}
#endif

		return true;
	}
}
